// Who receives a saved search (ir_filters.h): what a person is given of the filters shared with them, and whom one may be
// shared with. Both ask the same of the person: their right to the model, and every field the conditions look at.
#include <base/models/ir_filters.h>
#include "access/Access.h"
#include "basics/OutsideJson.h"
#include "records/Environment.h"

#include <algorithm>

namespace Strata
{

	namespace
	{
		// How deep "any" may lead from model to model in a filter that is given to somebody.
		constexpr int DeepestLinks = 8;

		// review: whether everything a filter looks at is there for `Env`'s user: each field of each path, each model a path goes
		// through, and the conditions of "any" and "not any" on the model they lead to. What is not a condition is refused.
		bool AllShown(Core::FEnv* Env, const Core::FModelClass* Model, const nlohmann::ordered_json& Conditions, int Depth)
		{
			if (!Conditions.is_array() || Depth > DeepestLinks || !Core::IsOperationAllowed(Env, Model, ST_PERM_READ))
			{
				return false;
			}
			for (const nlohmann::ordered_json& Item : Conditions)
			{
				if (Item.is_string()) // '&', '|', '!'
				{
					continue;
				}
				if (!Item.is_array() || Item.size() != 3 || !Item[0].is_string() || !Item[1].is_string())
				{
					return false;
				}
				const Core::FModelClass* At = Model;
				const Core::FField* Field = nullptr;
				std::string_view Path = Item[0].get_ref<const std::string&>();
				for (bool bMore = true; bMore;)
				{
					At = Field ? Field->LinkedModel : At;
					if (!At)
					{
						return false; // a dot after a field that leads nowhere
					}
					if (!Core::IsOperationAllowed(Env, At, ST_PERM_READ))
					{
						return false;
					}
					const size_t Dot = Path.find('.');
					Field = At->FieldNamed(Core::FindPermanentName(Path.substr(0, Dot)));
					if (!Field || !Core::FieldShown(Env, At, *Field))
					{
						return false;
					}
					bMore = Dot != std::string_view::npos;
					Path.remove_prefix(bMore ? Dot + 1 : Path.size());
				}
				const std::string& Operator = Item[1].get_ref<const std::string&>();
				if ((Operator == "any" || Operator == "not any") && (!Field->LinkedModel || !AllShown(Env, Field->LinkedModel, Item[2], Depth + 1)))
				{
					return false;
				}
			}
			return true;
		}

		// Whether user `Uid`, by their own rights, may use a filter of `ModelName` with these conditions.
		bool MayReceive(Core::FEnv& Env, st_id Uid, std::string_view ModelName, std::string_view Domain)
		{
			const st_name Name = Core::FindPermanentName(ModelName);
			const Core::FModelClass* Model = Name ? Env.ModelRegistry->Get(Name) : nullptr;
			const nlohmann::ordered_json Conditions = Core::ReadOutsideJson(Domain);
			if (!Model || Conditions.is_discarded())
			{
				return false;
			}
			bool bMay = false;
			Core::WorkAsUser(Env, Uid, [&](Core::FEnv& Other)
			{ bMay = AllShown(&Other, Model, Conditions, 0); });
			return bMay;
		}

		bool HasAny(const std::vector<st_id>& Ids, const std::vector<st_id>& Among)
		{
			return std::any_of(Ids.begin(), Ids.end(), [&](st_id Id)
			{ return std::find(Among.begin(), Among.end(), Id) != Among.end(); });
		}
	} // namespace

	std::string FIrFilters::GetFilters_Implementation(std::string_view Model)
	{
		// access: under sudo, for the filters of this user, of nobody, or shared with them or a company they work in; each is
		// then given only if this user may use it (MayReceive), as their own rights say
		const FEnv System = Env().Sudo();
		const st_id Uid = Env().Uid();
		Core::FEnv* const Owning = Core::Owner(Env().Raw());
		std::vector<st_id> Working = Owning->Access.Companies(); // those the user works in now; none said: all of theirs
		if (Working.empty())
		{
			Working = Env().User().Related("company_ids").Ids();
		}
		// One of nobody's is for everyone, or for everyone of its company (S28).
		const FDomain Nobodys = FDomain{{"user_id", ST_EQ, FValue()}} && (FDomain{{"company_id", ST_EQ, FValue()}} || FDomain{{"company_id", ST_IN, FValue::Ids(Working)}});
		const FDomain Theirs = FDomain{{"user_id", ST_EQ, FValue::Ref(Uid)}} || Nobodys || FDomain{{"user_ids", ST_IN, FValue::Ids({Uid})}} || FDomain{{"company_id", ST_IN, FValue::Ids(Working)}};
		const FRecordset Found = Base::Search(System["ir.filters"], (FDomain{{"model_id", ST_EQ, System.Hold(Model)}} && Theirs).OrderBy("name, id"));
		nlohmann::json Out = nlohmann::json::array();
		for (const FRecordset One : Found)
		{
			const FIrFilters& Filter = Cast<FIrFilters>(One);
			if (MayReceive(*Owning, Uid, Model, Filter.Domain.Get()))
			{
				Out.push_back({{"id", One.Id()}, {"name", Filter.Name.Get()}, {"domain", Filter.Domain.Get()}, {"context", Filter.Context.Get()}, {"own", One.Related("user_id").Id() == Uid}});
				if (Out.size() >= 500) // the most a user receives, after filters they may not use are left out
				{
					break;
				}
			}
		}
		return Out.dump();
	}

	void FIrFilters::CheckShare_Implementation()
	{
		if (Env().IsSudo())
		{
			return;
		}
		const bool bSettings = Env().HasGroup("base.group_system");
		const std::vector<st_id> Mine = Env().User().Related("company_ids").Ids();
		Core::FEnv* const Owning = Core::Owner(Env().Raw());
		for (const FRecordset One : Sudo())
		{
			const FIrFilters& Filter = Cast<FIrFilters>(One);
			const st_id Company = One.Related("company_id").Id();
			if (Company && !bSettings && !HasAny({Company}, Mine))
			{
				throw FAccessError(FLocText("Base", "FilterCompany", "A filter is shared only with a company you work in."));
			}
			std::string Refused;
			for (const FRecordset Person : One.Related("user_ids"))
			{
				if (!(bSettings || HasAny(Person.Related("company_ids").Ids(), Mine)) || !MayReceive(*Owning, Person.Id(), Filter.ModelId.Get(), Filter.Domain.Get()))
				{
					Refused += (Refused.empty() ? "" : ", ") + std::string(Person.Get("name").AsStr());
				}
			}
			if (!Refused.empty())
			{
				throw FError(FLocText::Format(FLocText("Base", "FilterNotFor", "Not everybody chosen may use this filter, which looks at what they cannot see: {0}."), Refused));
			}
		}
	}

} // namespace Strata
