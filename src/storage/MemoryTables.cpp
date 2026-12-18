// The tables of a store kept in memory (MemoryTables.h): how records are followed along their links and compared.
#include "storage/MemoryTables.h"

#ifdef _WIN32
#	include <icu.h>
#else
#	include <unicode/ustring.h>
#endif

#include <algorithm>
#include <string_view>

namespace Strata::Core
{

	namespace
	{

		// A text in lower case for a caseless comparison, as PostgreSQL reads UTF-8 text for ILIKE: by ICU, for every letter.
		std::string FoldCase(std::string_view Text)
		{
			if (Text.size() > static_cast<size_t>(INT32_MAX)) // untested: a text of 2 GB
			{
				return Lower(Text);
			}
			UErrorCode Trouble = U_ZERO_ERROR;
			int32_t Units = 0;
			u_strFromUTF8WithSub(nullptr, 0, &Units, Text.data(), static_cast<int32_t>(Text.size()), 0xFFFD, nullptr, &Trouble);
			std::vector<UChar> Wide(static_cast<size_t>(std::max(Units, 1)));
			Trouble = U_ZERO_ERROR;
			u_strFromUTF8WithSub(Wide.data(), Units, nullptr, Text.data(), static_cast<int32_t>(Text.size()), 0xFFFD, nullptr, &Trouble);
			const int32_t Folded = u_strToLower(nullptr, 0, Wide.data(), Units, "und", &Trouble);
			std::vector<UChar> FoldedWide(static_cast<size_t>(std::max(Folded, 1)));
			Trouble = U_ZERO_ERROR;
			u_strToLower(FoldedWide.data(), Folded, Wide.data(), Units, "und", &Trouble);
			int32_t Bytes = 0;
			u_strToUTF8(nullptr, 0, &Bytes, FoldedWide.data(), Folded, &Trouble);
			std::string Out(static_cast<size_t>(std::max(Bytes, 1)), '\0');
			Trouble = U_ZERO_ERROR;
			u_strToUTF8(Out.data(), Bytes, nullptr, FoldedWide.data(), Folded, &Trouble);
			Out.resize(static_cast<size_t>(Bytes));
			return Out;
		}

		// The bytes of the UTF-8 character that begins at `At`: one character is what PostgreSQL's _ stands for (305).
		size_t CharacterLength(std::string_view Text, size_t At)
		{
			const unsigned char Lead = static_cast<unsigned char>(Text[At]);
			const size_t Length = Lead >= 0xF0 ? 4u : Lead >= 0xE0 ? 3u
			                                      : Lead >= 0xC0   ? 2u
			                                                       : 1u;
			return std::min(Length, Text.size() - At);
		}

		// Does the text match a pattern where % is any text, _ any one character and \ makes the next one stand for itself,
		// as PostgreSQL's LIKE reads it? A pattern ending in \ is refused before it comes here.
		bool LikePattern(std::string_view Text, std::string_view Pattern)
		{
			size_t At = 0, In = 0, Star = std::string_view::npos, Mark = 0;
			while (At < Text.size())
			{
				const bool bEscaped = In + 1 < Pattern.size() && Pattern[In] == '\\';
				if (!bEscaped && In < Pattern.size() && Pattern[In] == '%')
				{
					Star = In++;
					Mark = At;
				}
				else if (!bEscaped && In < Pattern.size() && Pattern[In] == '_')
				{
					++In;
					At += CharacterLength(Text, At);
				}
				else if (In < Pattern.size() && Pattern[In + (bEscaped ? 1 : 0)] == Text[At])
				{
					In += bEscaped ? 2 : 1;
					++At;
				}
				else if (Star != std::string_view::npos)
				{
					In = Star + 1;
					Mark += CharacterLength(Text, Mark);
					At = Mark;
				}
				else
				{
					return false;
				}
			}
			while (In < Pattern.size() && Pattern[In] == '%')
			{
				++In;
			}
			return In == Pattern.size();
		}

		bool DoesValueMatch(const FVal& Have, uint32_t OperatorCode, const FVal& Want)
		{
			switch (OperatorCode)
			{
				case ST_EQ:
					return Compare(Have, Want) == 0;
				case ST_NE:
					return Compare(Have, Want) != 0;
				case ST_LT:
					return !Have.IsNull() && Compare(Have, Want) < 0;
				case ST_LE:
					return !Have.IsNull() && Compare(Have, Want) <= 0;
				case ST_GT:
					return !Have.IsNull() && Compare(Have, Want) > 0;
				case ST_GE:
					return !Have.IsNull() && Compare(Have, Want) >= 0;
				case ST_LIKE:
					return Have.IsText() && Have.StringValue.find(Want.StringValue) != std::string::npos;
				case ST_ILIKE:
					return Have.IsText() && FoldCase(Have.StringValue).find(FoldCase(Want.StringValue)) != std::string::npos;
				case ST_NOT_LIKE:
					return !(Have.IsText() && Have.StringValue.find(Want.StringValue) != std::string::npos);
				case ST_NOT_ILIKE:
					return !(Have.IsText() && FoldCase(Have.StringValue).find(FoldCase(Want.StringValue)) != std::string::npos);
				case ST_EQ_LIKE:
					return Have.IsText() && LikePattern(Have.StringValue, Want.StringValue);
				case ST_EQ_ILIKE:
					return Have.IsText() && LikePattern(FoldCase(Have.StringValue), FoldCase(Want.StringValue));
				default:
					return false;
			}
		}

		// What a record holds in a column; its number is a column too.
		FVal CellOf(st_id Id, const FMemoryRow& Row, const std::string& Column)
		{
			const auto Found = Row.find(Column);
			return Column == "id" ? FVal::OfInt(Id) : (Found == Row.end() ? FVal{} : Found->second);
		}

	} // namespace

	FMemoryRelation& FMemoryTables::Relation(const FRelSpec& RelationTable, bool& bSwapped)
	{
		auto FoundEntry = Relations.find(RelationTable.Table);
		if (FoundEntry == Relations.end())
		{
			FoundEntry = Relations.emplace(RelationTable.Table, FMemoryRelation{RelationTable.HolderColumn, RelationTable.LinkedColumn, {}}).first;
		}
		const FMemoryRelation& Have = FoundEntry->second;
		bSwapped = Have.HolderColumn != RelationTable.HolderColumn;
		if (bSwapped ? Have.HolderColumn != RelationTable.LinkedColumn || Have.LinkedColumn != RelationTable.HolderColumn : Have.LinkedColumn != RelationTable.LinkedColumn)
		{
			throw FError(RelationMismatch(RelationTable, Have.HolderColumn + ", " + Have.LinkedColumn));
		}
		return FoundEntry->second;
	}

	std::optional<FMemoryTable> FMemoryTables::TakeTable(const std::string& Name)
	{
		auto Taken = Tables.extract(Name);
		return Taken.empty() ? std::nullopt : std::optional(std::move(Taken.mapped()));
	}

	std::optional<FMemoryRelation> FMemoryTables::TakeRelation(const std::string& Name)
	{
		auto Taken = Relations.extract(Name);
		return Taken.empty() ? std::nullopt : std::optional(std::move(Taken.mapped()));
	}

	FVal FMemoryTables::CellAt(st_id Id, const FMemoryRow& Row, const FStorePath& Through, const std::string& Column)
	{
		const FMemoryRow* At = &Row;
		for (const FStoreStep& Step : Through)
		{
			const FVal Link = CellOf(Id, *At, Step.Column);
			FMemoryTable& There = Table(Step.Table);
			const auto Found = Link.IsNull() ? There.Rows.end() : There.Rows.find(Link.IntValue);
			if (Found == There.Rows.end())
			{
				return FVal{};
			}
			Id = Found->first;
			At = &Found->second;
		}
		return CellOf(Id, *At, Column);
	}

	bool FMemoryTables::MeetsConditions(st_id Id, const FMemoryRow& Row, const std::vector<FStoreTerm>& Terms)
	{
		for (const FStoreTerm& Term : Terms)
		{
			if (!MeetsOne(Id, Row, Term))
			{
				return false;
			}
		}
		return true;
	}

	bool FMemoryTables::MeetsOne(st_id Id, const FMemoryRow& Row, const FStoreTerm& Term)
	{
		if (Term.Group == FStoreTerm::All)
		{
			return MeetsConditions(Id, Row, Term.Parts);
		}
		if (Term.Group == FStoreTerm::Not)
		{
			return !MeetsConditions(Id, Row, Term.Parts);
		}
		if (Term.Group == FStoreTerm::Any)
		{
			for (const FStoreTerm& Part : Term.Parts)
			{
				if (MeetsOne(Id, Row, Part))
				{
					return true;
				}
			}
			return false;
		}
		if (Term.Link)
		{
			return IsLinkedRecordMatching(Id, Row, *Term.Link) != Term.Link->bNegate;
		}
		FVal Have;
		if (Term.Column == "id")
		{
			Have = FVal::OfInt(Id);
		}
		else
		{
			auto Found = Row.find(Term.Column);
			if (Found != Row.end())
			{
				Have = Found->second;
			}
		}
		if (Term.OperatorCode == ST_IN || Term.OperatorCode == ST_NOT_IN)
		{
			const bool bIn = !Have.IsNull() && std::find(Term.Ids.begin(), Term.Ids.end(), Have.IntValue) != Term.Ids.end();
			return bIn == (Term.OperatorCode == ST_IN);
		}
		return DoesValueMatch(Have, Term.OperatorCode, Term.Value);
	}

	// Does a record linked to this one, in the way `Link` describes, meet Link.Terms?
	bool FMemoryTables::IsLinkedRecordMatching(st_id Id, const FMemoryRow& Row, const FStoreLink& Link)
	{
		switch (Link.Kind)
		{
			case FStoreLink::Parent:
				return IsParentMatching(Row, Link);
			case FStoreLink::Children:
			case FStoreLink::Related:
				break;
		}
		return IsLinkMatching(Id, Link);
	}

	bool FMemoryTables::IsParentMatching(const FMemoryRow& Row, const FStoreLink& Link)
	{
		FMemoryTable& Other = Table(Link.Table);
		auto Found = Row.find(Link.Column);
		if (Found == Row.end() || Found->second.IsNull())
		{
			return false;
		}
		auto FoundEntry = Other.Rows.find(Found->second.IntValue);
		return FoundEntry != Other.Rows.end() && MeetsConditions(FoundEntry->first, FoundEntry->second, Link.Terms);
	}

	bool FMemoryTables::IsLinkMatching(st_id Id, const FStoreLink& Link)
	{
		// untested: no check of a table's rules looks through a link yet; outside a question nothing may be kept, as rows change
		if (!bRemembering)
		{
			return FindLinkedMatches(Link).contains(Id);
		}
		auto Kept = Remembered.find(&Link);
		// untested: reading the other table again for each row gives the same answer, only later
		if (Kept == Remembered.end())
		{
			// speed: read once for the whole question; before, the other table was read again for every row (problem 335)
			std::unordered_set<st_id> Found = FindLinkedMatches(Link);
			Kept = Remembered.emplace(&Link, std::move(Found)).first;
		}
		return Kept->second.contains(Id);
	}

	std::unordered_set<st_id> FMemoryTables::FindLinkedMatches(const FStoreLink& Link)
	{
		std::unordered_set<st_id> Found;
		if (Link.Kind == FStoreLink::Children)
		{
			for (const auto& [ChildId, ChildRow] : Table(Link.Table).Rows)
			{
				auto Parent = ChildRow.find(Link.Column);
				// A row has a cell for each column of its table; a link cleared is id 0, nobody's; a parent found is looked at once.
				// untested: as said above, each of the first three only spares work
				if (Parent != ChildRow.end() && !Parent->second.IsNull() && !Found.contains(Parent->second.IntValue) && MeetsConditions(ChildId, ChildRow, Link.Terms))
				{
					Found.insert(Parent->second.IntValue);
				}
			}
			return Found;
		}
		FMemoryTable& Other = Table(Link.Table);
		auto Rit = Relations.find(Link.RelationTable);
		if (Rit == Relations.end())
		{
			return Found;
		}
		const bool bSwapped = Rit->second.HolderColumn != Link.RelationColumnMine;
		for (const auto& [First, Second] : Rit->second.Pairs)
		{
			const st_id Holder = bSwapped ? Second : First;
			// untested: a holder found already is only looked at again
			if (Found.contains(Holder))
			{
				continue;
			}
			auto FoundEntry = Other.Rows.find(bSwapped ? First : Second);
			if (FoundEntry != Other.Rows.end() && MeetsConditions(FoundEntry->first, FoundEntry->second, Link.Terms))
			{
				Found.insert(Holder);
			}
		}
		return Found;
	}

} // namespace Strata::Core
