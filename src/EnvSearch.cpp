// The base model's search: a domain turned into what the storage is asked.
#include "Core.h"

#include "EnvParts.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <optional>
#include <random>

namespace Strata::Core
{

	namespace
	{

		std::vector<st_id> IdList(const std::string& Where, const st_value& Value)
		{
			std::vector<st_id> Ids;
			if (Value.type == ST_IDS)
			{
				Ids.assign(Value.u.ids, Value.u.ids + Value.len);
			}
			else if (Value.type == ST_INT || Value.type == ST_REF)
			{
				Ids.push_back(Value.u.i);
			}
			else if (Value.type != ST_NULL)
			{
				throw FError("searching on " + Where + " takes a record id or a list of them");
			}
			return Ids;
		}

		// The environment a search is being prepared for; none while a rule is.
		thread_local FEnv* GSearching = nullptr;
		// Whether the conditions at hand are an app's own (what a search method said), and how many of those stand
		// inside one another. Such conditions may name fields the user does not see: it is the app that asks.
		thread_local int GAppsWords = 0;

		// For the length of one search: what it is for, and that its conditions are the caller's.
		struct FSearchingFor
		{
			FEnv* Before = GSearching;
			int WordsBefore = std::exchange(GAppsWords, 0);
			explicit FSearchingFor(FEnv* Env)
			{
				GSearching = Env;
			}
			~FSearchingFor()
			{
				GSearching = Before;
				GAppsWords = WordsBefore;
			}
		};

		// The records one step below these in the tree, or above them.
		std::vector<st_id> NextInTree(FEnv* Env, FModelClass* Tree, const FField& Parent, bool bBelow, const std::vector<st_id>& From)
		{
			if (bBelow)
			{
				FStoreTerm Below;
				Below.Column = Parent.Column;
				Below.OperatorCode = ST_IN;
				Below.Ids = From;
				// access: TreeIds keeps what may be read, and the search the ids go into is narrowed by the rules
				return Env->Store().Search(Tree->Table, {Below}, FStorePage{});
			}
			std::vector<st_id> Next;
			FCache* Cache = Env->Cache(Tree);
			for (st_id Id : From)
			{
				st_value Above{};
				if (!CellGet(Env, Cache, Cache->Row(Id), Parent.Slot, &Above))
				{
					Env->Abi.error = 0; // no such record: it has nothing above it
					continue;
				}
				if (Above.type == ST_REF)
				{
					Next.push_back(Above.u.i);
				}
			}
			return Next;
		}

		// The given records with all those below them (child_of) or above them
		// (parent_of) in the tree that the model's "parent_id" makes. A user's own search goes only by way of records they
		// may read: what stands below or above a hidden one would tell that there is one.
		std::vector<st_id> TreeIds(FModelClass* Tree, uint32_t OperatorCode, const std::string& Where, const st_value& Value)
		{
			static const st_name ParentName = MakePermanentName("parent_id");
			FEnv* Env = GSearching;
			if (!Env)
			{
				throw FError("child_of and parent_of cannot be used in a rule");
			}
			const int Parent = Tree->Find(ParentName);
			if (Parent < 0 || Tree->Fields[static_cast<size_t>(Parent)].LinkedModel != Tree || !Tree->Fields[static_cast<size_t>(Parent)].Stored())
			{
				throw FError("model '" + Tree->NameText + "' has no 'parent_id' that makes a tree of its records, so child_of and parent_of cannot be used on it");
			}
			if (!GAppsWords)
			{ // what is found by the tree tells who stands below whom
				RequireRight(Env, Tree, ST_PERM_READ);
			}
			const bool bOwnWords = !GAppsWords && HasRecordRules(Env, Tree, ST_PERM_READ); // untested (without "HasRecordRules(Env, Tree, ST_PERM_READ)"): of a model without rules everything is readable: asked for nothing
			std::vector<st_id> All = IdList(Where, Value);
			if (bOwnWords)
			{
				All = ReadableOf(Env, Tree, All);
			}
			std::unordered_set<st_id> Seen(All.begin(), All.end());
			std::vector<st_id> Frontier = All;
			while (!Frontier.empty())
			{
				std::vector<st_id> Next = NextInTree(Env, Tree, Tree->Fields[static_cast<size_t>(Parent)], OperatorCode == ST_CHILD_OF, Frontier);
				if (bOwnWords)
				{
					Next = ReadableOf(Env, Tree, Next);
				}
				Frontier.clear();
				for (st_id Id : Next)
				{
					if (Seen.insert(Id).second)
					{
						Frontier.push_back(Id);
						All.push_back(Id);
					}
				}
			}
			return All;
		}

		// The order and slice a search asks for. Without an order the model's own
		// applies; records that tie always come in id order, so pages never overlap.
		FStorePage SearchPage(FModelClass* Model, const st_domain& Domain)
		{
			FStorePage Page;
			Page.Limit = Domain.limit;
			Page.Offset = Domain.offset;
			if (Domain.norder)
			{
				for (uint32_t Index = 0; Index < Domain.norder; ++Index)
				{
					AddOrder(Model, Domain.order[Index].field, Domain.order[Index].desc != 0, Page.Order);
				}
			}
			else
			{
				Page.Order = Model->Order;
			}
			Page.Order.push_back({"id", false, {}});
			return Page;
		}

	} // namespace

	static FStoreTerm WordedByApp(FModelClass* Model, const FField& Field, uint32_t OperatorCode, const st_value& Value);

	namespace
	{

		// A condition on records by their own number.
		FStoreTerm IdTerm(FModelClass* Model, const std::string& Where, uint32_t OperatorCode, const st_value& Value)
		{
			FStoreTerm Term;
			Term.OperatorCode = OperatorCode;
			Term.Column = "id";
			if (OperatorCode == ST_CHILD_OF || OperatorCode == ST_PARENT_OF)
			{
				Term.OperatorCode = ST_IN;
				Term.Ids = TreeIds(Model, OperatorCode, Where, Value);
				return Term;
			}
			if (OperatorCode == ST_IN || OperatorCode == ST_NOT_IN)
			{
				Term.Ids = IdList(Where, Value);
			}
			else
			{
				if (Value.type != ST_INT && Value.type != ST_REF && Value.type != ST_NULL)
				{
					throw FError("searching on 'id' takes a record id");
				}
				Term.Value = FVal::From(Value);
				if (Term.Value.Type == ST_REF)
				{
					Term.Value.Type = ST_INT;
				}
			}
			return Term;
		}

		// The way from a model's records to the ones a field of it links to.
		std::shared_ptr<FStoreLink> LinkOf(const FField& Field)
		{
			auto Link = std::make_shared<FStoreLink>();
			Link->Table = Field.LinkedModel->Table;
			if (Field.Type == ST_F_MANY2ONE)
			{
				Link->Kind = FStoreLink::Parent;
				Link->Column = Field.Column;
			}
			else if (Field.Type == ST_F_ONE2MANY)
			{
				Link->Kind = FStoreLink::Children;
				Link->Column = Field.LinkedModel->Fields[static_cast<size_t>(Field.LinkedModel->Find(Field.Inverse))].Column;
			}
			else
			{
				Link->Kind = FStoreLink::Related;
				Link->RelationTable = Field.RelationTableName;
				Link->RelationColumnMine = Field.RelationColumn1;
				Link->RelationColumnOther = Field.RelationColumn2;
			}
			return Link;
		}

		// A condition on a list itself: compared with record ids, or with null or False for "has none".
		void CompareList(FStoreLink& Link, const std::string& Where, uint32_t OperatorCode, const st_value& Value)
		{
			if (OperatorCode != ST_EQ && OperatorCode != ST_NE && OperatorCode != ST_IN && OperatorCode != ST_NOT_IN)
			{
				throw FError(Where + " lists records; search it with =, !=, in or not in");
			}
			const bool bNegative = OperatorCode == ST_NE || OperatorCode == ST_NOT_IN;
			if (Value.type == ST_NULL || (Value.type == ST_BOOL && !Value.u.i))
			{
				Link.bNegate = !bNegative;
			}
			else
			{
				Link.bNegate = bNegative;
				FStoreTerm In;
				In.Column = "id";
				In.OperatorCode = ST_IN;
				In.Ids = IdList(Where, Value);
				Link.Terms.push_back(std::move(In));
			}
		}

		// A condition on the linked records of a field, or on what `Rest` of the path names of them.
		FStoreTerm LinkTerm(const FField& Field, const std::string& Where, std::string_view Rest, uint32_t OperatorCode, const st_value& Value)
		{
			FStoreTerm Term;
			Term.OperatorCode = OperatorCode;
			if (!Field.LinkedModel)
			{
				throw FError(Where + " refers to model '" + NameToText(Field.Comodel) + "', which is not installed");
			}
			FEnv* const Env = GSearching && !GSearching->bAsSystem ? GSearching : nullptr;
			if (Env)
			{ // asked first: what is wrong with the rest of the path would tell which fields such records have
				RequireRight(Env, Field.LinkedModel, ST_PERM_READ);
			}
			std::shared_ptr<FStoreLink> Link = LinkOf(Field);
			if (!Rest.empty())
			{ // "some linked record meets the rest of the path"
				Link->Terms.push_back(SearchTerm(Field.LinkedModel, Rest, OperatorCode, Value));
			}
			else
			{
				CompareList(*Link, Where, OperatorCode, Value);
			}
			if (Env)
			{ // a user cannot find out about linked records they may not read: those do not count
				for (FStoreTerm& Rule : RuleTerms(Env, Field.LinkedModel, ST_PERM_READ))
				{
					Link->Terms.push_back(std::move(Rule));
				}
			}
			Term.Link = std::move(Link);
			return Term;
		}

		// What a field without a value counts as when it is compared, as in Odoo: false, 0 or a text of no letters. Null:
		// the field's kind has no such value (a date, a link, a choice), and nothing is nothing.
		FVal EmptyValue(const FField& Field)
		{
			switch (Field.Type)
			{
				case ST_F_BOOL:
					return FVal::From(FValue(false).Raw);
				case ST_F_INT:
					return FVal::OfInt(0);
				case ST_F_FLOAT:
				case ST_F_MONETARY:
					return FVal::From(FValue(0.0).Raw);
				case ST_F_CHAR:
				case ST_F_TEXT:
				case ST_F_HTML:
					return FVal::From(FValue("").Raw);
				default:
					return FVal{};
			}
		}

		// The comparison `Term`, which the store asks of a value that is there, made to hold for records without one
		// as it does for the empty value: "done is false" finds what was never set, "amount is not 0" does not.
		FStoreTerm WithEmpties(FStoreTerm Term, const FVal& Empty)
		{
			const int Beside = Compare(Empty, Term.Value);
			const uint32_t Code = Term.OperatorCode;
			const bool bHolds = (Beside == 0 && (Code == ST_EQ || Code == ST_LE || Code == ST_GE)) || (Beside < 0 && (Code == ST_LT || Code == ST_LE)) || (Beside > 0 && (Code == ST_GT || Code == ST_GE));
			const bool bNotEmpty = Beside == 0 && Code == ST_NE;
			if (!bHolds && !bNotEmpty)
			{
				return Term; // the store says the same: no value is not "= 5" nor "> 5", and is "!= 5"
			}
			FStoreTerm Nothing;
			Nothing.Column = Term.Column;
			Nothing.OperatorCode = bHolds ? ST_EQ : ST_NE;
			FStoreTerm Both;
			Both.Group = bHolds ? FStoreTerm::Any : FStoreTerm::All;
			Both.Parts = {std::move(Term), std::move(Nothing)};
			return Both;
		}

		// A condition on a value the record keeps itself.
		FStoreTerm ValueTerm(FModelClass* Model, const FField& Field, const std::string& Where, uint32_t OperatorCode, const st_value& Value)
		{
			FStoreTerm Term;
			Term.OperatorCode = OperatorCode;
			if (!Field.Stored())
			{
				throw FError("searching on " + Where + " is not supported: it is not stored" +
				             (Field.Computed() ? " (declare it with .stored() to search on it)" : ""));
			}
			Term.Column = Field.Column;
			if (OperatorCode == ST_IN || OperatorCode == ST_NOT_IN)
			{
				if (Field.Type != ST_F_INT && Field.Type != ST_F_MANY2ONE)
				{
					throw FError("'in' on " + Where + " is not supported: it works on whole numbers and links");
				}
				Term.Ids = IdList(Where, Value);
			}
			else
			{
				// False stands for "has none", as Odoo writes it.
				const FVal Empty = EmptyValue(Field);
				const bool bNone = Value.type == ST_NULL || (Value.type == ST_BOOL && !Value.u.i);
				Term.Value = bNone ? Empty : Checked(Model, Field, Value);
				if (!Empty.IsNull())
				{
					return WithEmpties(std::move(Term), Empty);
				}
			}
			return Term;
		}

	} // namespace

	// Turns one search condition on `Model` into what the store understands. `Path` is a
	// field name, "id", or a walk through relational fields ("line_ids.price").
	FStoreTerm SearchTerm(FModelClass* Model, std::string_view Path, uint32_t OperatorCode, const st_value& Value)
	{
		const size_t DotAt = Path.find('.');
		const std::string Head(Path.substr(0, DotAt));
		const std::string_view Rest = DotAt == std::string_view::npos ? std::string_view() : Path.substr(DotAt + 1);
		const std::string Where = "'" + Model->NameText + "." + Head + "'";
		FStoreTerm Term;
		Term.OperatorCode = OperatorCode;

		if (Head == "id")
		{
			if (!Rest.empty())
			{
				throw FError("'id' is a record's own number, not a link to other records");
			}
			return IdTerm(Model, Where, OperatorCode, Value);
		}
		const int FieldPosition = Model->Find(FindPermanentName(Head));
		if (FieldPosition < 0)
		{
			throw FError(NoSuchField(Model, Head));
		}
		const FField& Field = Model->Fields[static_cast<size_t>(FieldPosition)];
		if (GSearching && !GAppsWords)
		{ // a search by a field kept from the user would tell what it holds, a guess at a time
			RequireShown(GSearching, Model, Field);
		}

		if (Field.bInherited)
		{ // kept on the delegated parent record: the condition applies there
			FModelClass* ParentModelClass = Model->ModelRegistry->Get(Field.ParentModel);
			Term.Link = std::make_shared<FStoreLink>();
			Term.Link->Kind = FStoreLink::Parent;
			Term.Link->Table = ParentModelClass->Table;
			Term.Link->Column = Model->Fields[static_cast<size_t>(Model->Find(Field.ViaLink))].Column;
			Term.Link->Terms.push_back(SearchTerm(ParentModelClass, Path, OperatorCode, Value));
			return Term;
		}

		if (Field.SearchMethodId && Rest.empty())
		{
			return WordedByApp(Model, Field, OperatorCode, Value);
		}
		if (Field.Computed() && !Field.Stored())
		{
			throw FError("searching on " + Where + " is not supported: it is not stored (declare it with .stored() to search on it)");
		}
		if (Rest.empty() && (OperatorCode == ST_CHILD_OF || OperatorCode == ST_PARENT_OF))
		{
			if (Field.Type != ST_F_MANY2ONE || !Field.LinkedModel || !Field.Stored())
			{
				throw FError(Where + " is not a stored link to one record, so child_of and parent_of cannot be used on it");
			}
			Term.Column = Field.Column;
			Term.OperatorCode = ST_IN;
			Term.Ids = TreeIds(Field.LinkedModel, OperatorCode, Where, Value);
			return Term;
		}
		const bool bRelational = Field.Type == ST_F_MANY2ONE || IsMany(Field.Type);
		if (!Rest.empty() && !bRelational)
		{
			throw FError(Where + " does not refer to other records, so '" + std::string(Path) + "' cannot be searched");
		}
		if (bRelational && (!Rest.empty() || IsMany(Field.Type)))
		{
			return LinkTerm(Field, Where, Rest, OperatorCode, Value);
		}

		return ValueTerm(Model, Field, Where, OperatorCode, Value);
	}

	namespace
	{

		// A condition, or several already put together, and how deep the groups in it go.
		struct FOpenCondition
		{
			FStoreTerm Term;
			int Depth = 1;
		};

		// Puts two conditions together under an "and" or an "or".
		FOpenCondition Join(FStoreTerm::EGroup Group, FOpenCondition First, FOpenCondition Second)
		{
			FOpenCondition Entry;
			// "a or (b or c)" is one list of three: long lists stay flat however they were written.
			if (Second.Term.Group == Group && (First.Term.Group != Group || Second.Term.Parts.size() > First.Term.Parts.size()))
			{
				std::swap(First, Second);
			}
			if (First.Term.Group == Group)
			{
				Entry = std::move(First);
			}
			else
			{
				Entry.Term.Group = Group;
				Entry.Depth = First.Depth + 1;
				Entry.Term.Parts.push_back(std::move(First.Term));
			}
			if (Second.Term.Group == Group)
			{
				Entry.Depth = std::max(Entry.Depth, Second.Depth);
				for (FStoreTerm& Part : Second.Term.Parts)
				{
					Entry.Term.Parts.push_back(std::move(Part));
				}
			}
			else
			{
				Entry.Depth = std::max(Entry.Depth, Second.Depth + 1);
				Entry.Term.Parts.push_back(std::move(Second.Term));
			}
			return Entry;
		}

	} // namespace

	// What was asked for, condition by condition, as the store understands it: all must hold.
	// An "and", "or" or "not" stands before the conditions it applies to, so the
	// list is read from its end: what each one applies to is then already known.
	// `bArchivedToo` is set when one of them names "active" or asks for archived records.
	static std::vector<FStoreTerm> ConditionTerms(FModelClass* Model, const st_domain& Domain, bool& bArchivedToo)
	{
		std::vector<FOpenCondition> Stack;
		static const st_name ActiveName = MakePermanentName("active");
		const auto Pop = [&Stack]()
		{
			if (Stack.empty())
			{
				throw FError("the search conditions are incomplete: an \"and\", \"or\" or \"not\" has nothing after it to apply to");
			}
			FOpenCondition Top = std::move(Stack.back());
			Stack.pop_back();
			return Top;
		};
		for (uint32_t Index = Domain.n; Index-- > 0;)
		{
			const st_term& Term = Domain.terms[Index];
			FOpenCondition Entry;
			if (Term.op == ST_AND || Term.op == ST_OR)
			{
				FOpenCondition First = Pop(), Second = Pop();
				Entry = Join(Term.op == ST_AND ? FStoreTerm::All : FStoreTerm::Any, std::move(First), std::move(Second));
			}
			else if (Term.op == ST_NOT)
			{
				FOpenCondition Part = Pop();
				Entry.Term.Group = FStoreTerm::Not;
				Entry.Depth = Part.Depth + 1;
				Entry.Term.Parts.push_back(std::move(Part.Term));
			}
			else if (Term.op == ST_TRUE || Term.op == ST_WITH_ARCHIVED)
			{
				Entry.Term.Group = FStoreTerm::All; // every one of no conditions holds
				bArchivedToo = bArchivedToo || Term.op == ST_WITH_ARCHIVED;
			}
			else
			{
				bArchivedToo = bArchivedToo || Term.field == ActiveName;
				Entry.Term = SearchTerm(Model, NameToText(Term.field), Term.op, Term.value);
			}
			if (Entry.Depth > 64)
			{
				throw FError("the search conditions are nested too deeply");
			}
			Stack.push_back(std::move(Entry));
		}
		std::vector<FStoreTerm> Terms;
		for (auto FoundEntry = Stack.rbegin(); FoundEntry != Stack.rend(); ++FoundEntry)
		{
			Terms.push_back(std::move(FoundEntry->Term));
		}
		return Terms;
	}

	// A condition on a computed field, as the app's own search method words it: with other fields.
	static FStoreTerm WordedByApp(FModelClass* Model, const FField& Field, uint32_t OperatorCode, const st_value& Value)
	{
		const std::string Where = "'" + Model->NameText + "." + NameToText(Field.Name) + "'";
		FEnv* const Env = GSearching;
		if (!Env)
		{
			throw FError("searching on " + Where + " asks a method, which a rule cannot");
		}
		if (GAppsWords == 8)
		{
			throw FError("searching on " + Where + " never ends: '" + Field.SearchMethod + "' gives a condition on the field itself");
		}
		const FWatch Everything(Env);
		const FRecordset None(Env->Raw(), st_rs{&Env->Cache(Model)->Abi, nullptr, 0, 0});
		const FValue Said = None.CallDynamic(Field.SearchMethod, {FValue(static_cast<int64_t>(OperatorCode)), FValue(Value)});
		if (Said.Raw.type != ST_PTR)
		{
			throw FError("searching on " + Where + " is not supported this way: '" + Field.SearchMethod + "' gave no conditions");
		}
		bool bArchivedToo = false; // only the conditions of the search itself decide that
		FStoreTerm Term;
		struct FWord
		{
			~FWord()
			{
				--GAppsWords;
			}
		} Word;
		++GAppsWords;
		Term.Parts = ConditionTerms(Model, *static_cast<const st_domain*>(Said.Raw.u.p), bArchivedToo);
		Term.Group = FStoreTerm::All;
		return Term;
	}

	// The conditions of a search, with those that always hold for this user: archived records out of sight, the
	// record rules. All must hold.
	std::vector<FStoreTerm> SearchTerms(FEnv* Env, FModelClass* Model, const st_domain& Domain)
	{
		if (Model->bAbstract)
		{
			throw FError("model '" + Model->NameText + "' is abstract and cannot be searched");
		}
		const bool bChecked = Env && !Env->bAsSystem; // a user's search: the right to read, and the record rules
		if (bChecked)
		{
			RequireRight(Env, Model, ST_PERM_READ);
		}
		const FSearchingFor SearchingFor(Env);
		static const st_name ActiveTest = MakePermanentName("active_test");
		// Set once the conditions name "active" themselves or ask for archived records; the context can ask too.
		bool bArchivedToo = Model->ActiveSlot < 0 || !Env;
		if (const FVal* Test = Env ? Env->ContextValue(ActiveTest) : nullptr; Test && Test->Type == ST_BOOL && !Test->IntValue)
		{
			bArchivedToo = true;
		}
		std::vector<FStoreTerm> Terms = ConditionTerms(Model, Domain, bArchivedToo);
		if (!bArchivedToo)
		{ // archived records stay out of sight
			FStoreTerm Active;
			Active.Column = Model->Fields[static_cast<size_t>(Model->ActiveSlot)].Column;
			Active.OperatorCode = ST_EQ;
			Active.Value.Type = ST_BOOL;
			Active.Value.IntValue = 1;
			Terms.push_back(std::move(Active));
		}
		if (Env && !Model->OffRecords.empty())
		{ // a switched-off app's records stay out of sight, archived or not
			FStoreTerm Off;
			Off.Column = "id";
			Off.OperatorCode = ST_NOT_IN;
			Off.Ids = Model->OffRecords;
			Terms.push_back(std::move(Off));
		}
		if (bChecked)
		{
			// speed: the rules are turned into store conditions again at every search; per
			// environment they change only with the user's access or the context's company.
			for (FStoreTerm& Rule : RuleTerms(Env, Model, ST_PERM_READ))
			{
				Terms.push_back(std::move(Rule));
			}
		}
		return Terms;
	}

	st_rs STRATA_CALL BaseSearch(st_call* Call, st_domain Domain) noexcept
	{
		const FEntry Env = Enter(Call->env);
		try
		{
			FCache* Cache = CacheOf(Call->self.cache);
			FModelClass* Model = Cache->ModelClass;
			const std::vector<FStoreTerm> Terms = SearchTerms(Env, Model, Domain);
			for (uint32_t Index = 0; Index < Domain.norder; ++Index)
			{ // the order of the answer would tell it too
				if (const int FieldPosition = Model->Find(Domain.order[Index].field); FieldPosition >= 0)
				{
					RequireShown(Env, Model, Model->Fields[static_cast<size_t>(FieldPosition)], " to order by");
				}
			}
			const FStorePage Page = SearchPage(Model, Domain);
			Flush(Env); // stored computed values that are out of date are settled first
			// access: SearchTerms added the record rules
			std::vector<st_id> Ids = Env->Store().Search(Model->Table, Terms, Page);
			Env->CheckMemory(Ids.size() * (Cache->Cells.size() * (sizeof(st_cell) + 1) + 64));
			const st_rs Found = Browse(Env, Cache, Ids.data(), static_cast<uint32_t>(Ids.size()));
			MarkSeen(Env, Cache, Found);
			return Found;
		}
		catch (const std::exception& Exception)
		{
			Env->Fail(Exception);
		}
		return st_rs{};
	}

	int64_t STRATA_CALL BaseSearchCount(st_call* Call, st_domain Domain) noexcept
	{
		const FEntry Env = Enter(Call->env);
		try
		{
			FModelClass* Model = CacheOf(Call->self.cache)->ModelClass;
			const std::vector<FStoreTerm> Terms = SearchTerms(Env, Model, Domain);
			Flush(Env);
			// access: SearchTerms added the record rules
			return Env->Store().Count(Model->Table, Terms, Domain.limit);
		}
		catch (const std::exception& Exception)
		{
			Env->Fail(Exception);
		}
		return 0;
	}

	st_str STRATA_CALL BaseDisplayName(st_call* Call) noexcept
	{
		const FEntry Env = Enter(Call->env);
		try
		{
			if (Call->self.n == 0)
			{
				return st_str{"", 0};
			}
			FCache* Cache = CacheOf(Call->self.cache);
			FModelClass* Model = Cache->ModelClass;
			if (Model->RecName)
			{
				st_value Value{};
				if (!CellGet(Env, Cache, Call->self.rows[0], static_cast<uint32_t>(Model->Find(Model->RecName)), &Value))
				{
					return st_str{"", 0};
				}
				if (Value.type == ST_STR)
				{
					return st_str{Value.u.s, Value.len};
				}
			}
			const st_blob* Blob = Env->Blob(Model->NameText + "," + std::to_string(Cache->Ids[Call->self.rows[0]]));
			return st_str{Blob->data, Blob->len};
		}
		catch (const std::exception& Exception)
		{
			Env->Fail(Exception);
		}
		return st_str{"", 0};
	}

} // namespace Strata::Core
