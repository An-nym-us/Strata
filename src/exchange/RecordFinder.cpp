// Finding the records an import names (RecordFinder.h), as the person who imports may see them.
#include "exchange/RecordFinder.h"
#include "exchange/Sheets.h"

#include <Strata/BaseModels.h>

#include <charconv>

#define LOCTEXT_NAMESPACE "Exchange"

namespace Strata::Server::Exchange
{
	using namespace Strata::Core;

	namespace
	{
		// An external id written without an app is one given by an import, as in Odoo.
		std::string FullId(const std::string& Said)
		{
			return Said.find('.') == std::string::npos ? "__import__." + Said : Said;
		}

		// A name as a pattern that matches it whole, where `%`, `_` and `\` stand for themselves.
		std::string ExactPattern(const std::string& Said)
		{
			std::string Out;
			for (const char Character : Said)
			{
				if (Character == '\\' || Character == '%' || Character == '_')
				{
					Out += '\\';
				}
				Out += Character;
			}
			return Out;
		}
	} // namespace

	// Those with this name. A search by name finds parts of names too: only the whole one is meant.
	std::vector<st_id> FRecordFinder::Named(const FRecordset& All, FModelClass* Target, const std::string& Said, FPlace Place)
	{
		std::vector<st_id> Match;
		const auto Collect = [&](const FRecordset& Near)
		{
			for (uint32_t Index = 0; Index < Near.Num(); ++Index)
			{
				if (Sheets::SameWord(Base::DisplayName(Near[Index]), Said))
				{
					Match.push_back(Near.Id(Index));
				}
			}
		};
		// The whole name first, however many names hold it (F37); then the model's own name search, which an app may
		// widen (a product by its code), as before.
		if (Target->RecName)
		{
			Collect(Base::Search(All, FDomain{{NameToText(Target->RecName), ST_EQ_ILIKE, ExactPattern(Said)}}.Limit(100)));
		}
		if (Match.empty())
		{
			Collect(Base::NameSearch(All, Said, FDomain(), 100));
		}
		if (Match.size() > 1)
		{
			Problems.AddRemark(Place.Row, static_cast<int64_t>(Place.Column), FLocText::Format(LOCTEXT("SeveralMatch", "There are {0} records named '{1}'; the first one is taken"), static_cast<int64_t>(Match.size()), Said), true);
		}
		return Match;
	}

	st_id FRecordFinder::Linked(FModelClass* Target, const std::string& By, const std::string& Said, FPlace Place)
	{
		const std::pair<const FModelClass*, std::string> Key{Target, By + "|" + Said};
		if (const auto Found = Known.find(Key); Found != Known.end()) // untested: only faster
		{
			return Found->second;
		}
		const Strata::FEnv Work(Env->Raw());
		const FRecordset All = Work[std::string_view(Target->NameText)];
		std::vector<st_id> Match;
		if (By.empty())
		{
			Match = Named(All, Target, Said, Place);
		}
		else if (By == "id")
		{
			const FRecordset Meant = Work.Ref(FullId(Said), false);
			Match = Meant.IsEmpty() || Meant.Model() != Target->NameText ? Match : Meant.Exists().Ids();
		}
		else
		{
			st_id Id = 0;
			const auto [End, ErrorText] = std::from_chars(Said.data(), Said.data() + Said.size(), Id);
			Match = ErrorText == std::errc() && End == Said.data() + Said.size() && Id > 0 ? All.Browse({Id}).Exists().Ids() : Match;
		}
		if (Match.empty())
		{ // also what the person may not open: it is not said that it exists
			throw FError(FLocText::Format(LOCTEXT("NoMatch", "There is no '{0}' in {1}"), Said, DeclaredText(Target, "model", Target->Description)));
		}
		return Known[Key] = Match.front();
	}

	void FRecordFinder::RecordOfIdCell(FModelClass* Model, const std::string& By, const std::string& Said, FParsed& One, size_t Column)
	{
		if (By == ".id")
		{
			One.Update = Linked(Model, By, Said, {One.Row, Column});
			return;
		}
		const std::string Full = FullId(Said);
		const Strata::FEnv Work(Env->Raw());
		const FRecordset Had = Work.Ref(Full, false);
		if (!Had.IsEmpty() && Had.Model() == Model->NameText && !Had.Exists().IsEmpty()) // untested (without "!Had.IsEmpty()"): nothing is not there either
		{
			One.Update = Had.Id();
			return;
		}
		// One refusal in the same words for an id that is badly formed, that another record holds (of
		// another model, or one the person may not open) and that an upgrade of an installed app would
		// take for its own: it does not say that there is a record out of reach.
		const size_t DotAt = Full.find('.');
		const bool bHeld = !Had.IsEmpty() && !Had.Sudo().Exists().IsEmpty(); // untested (without "!Had.IsEmpty()"): nothing is not there either
		if (DotAt == 0 || DotAt + 1 == Full.size() || bHeld || !Base::Search(Work.Sudo()["ir.module.module"], FDomain{{"name", ST_EQ, Full.substr(0, DotAt)}}).IsEmpty())
		{
			throw FError(FLocText::Format(LOCTEXT("IdNotUsable", "The external id '{0}' cannot be used"), Said));
		}
		if (!Given.insert(Full).second)
		{
			throw FError(FLocText::Format(LOCTEXT("IdTwice", "The external id '{0}' stands twice in this file"), Said));
		}
		One.NewExternalId = Full;
	}

} // namespace Strata::Server::Exchange

#undef LOCTEXT_NAMESPACE
