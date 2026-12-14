// What one user may do, worked out once from the access tables and shared by their environments until one of those
// tables changes: the operations their roles allow and forbid on each model, the record rules that hold for them, the
// fields kept from them, and how long their login lasts. Access.cpp asks this and refuses.
#include "AccessParts.h"
#include "EnvParts.h"

#include <Strata/BaseModels.h>

#include <algorithm>

namespace Strata::Core
{
	namespace
	{
		// The operations a row of ir.model.access or ir.rule is about.
		uint8_t BitsOf(const FRecordset& Row)
		{
			uint8_t Bits = 0;
			for (uint32_t Which = 0; Which < 4; ++Which)
			{
				Bits |= Row.Get(Operations[Which].first).AsBool() ? static_cast<uint8_t>(1u << Which) : uint8_t(0);
			}
			return Bits;
		}

		// Rights to nothing.
		std::shared_ptr<FRights> NoRights(FEnv* Env)
		{
			auto Rights = std::make_shared<FRights>();
			const size_t Count = Env->ModelRegistry->Models.size();
			Rights->Allow.assign(Count, 0);
			Rights->Forbid.assign(Count, 0);
			Rights->HasRecordRules.assign(Count, 0);
			Rights->Rules.resize(Count);
			Rights->Hidden.resize(Count);
			return Rights;
		}

		using FModelPlaces = std::map<st_id, uint32_t>; // the place in the registry of each model the tables name by its ir.model row

		FModelPlaces PlacesOfModels(FEnv* Env, const Strata::FEnv& SystemEnv)
		{
			FModelPlaces IndexOf;
			const FRecordset Models = Base::Search(SystemEnv["ir.model"], FDomain());
			for (uint32_t Index = 0; Index < Models.Num(); ++Index)
			{
				if (const FModelClass* Model = Env->ModelRegistry->Get(MakePermanentName(Models[Index].Get("model").AsStr())))
				{
					IndexOf[Models.Id(Index)] = Model->Abi.index;
				}
			}
			return IndexOf;
		}

		// What the roles allow and forbid, and what holds for everyone.
		void PlanOperations(FEnv* Env, const Strata::FEnv& SystemEnv, const std::vector<st_id>& Roles, const FModelPlaces& IndexOf, FRights* Plan, std::set<FItem>& AllowedItems, std::set<FItem>& Forbidden)
		{
			const size_t Count = Env->ModelRegistry->Models.size();
			std::map<st_id, FRoleRights> Memo;
			std::set<st_id> Busy;
			for (const st_id Held : Roles)
			{
				const FRoleRights& Rights = RoleRights(SystemEnv, Held, Memo, Busy);
				AllowedItems.insert(Rights.Allow.begin(), Rights.Allow.end());
				Forbidden.insert(Rights.Forbid.begin(), Rights.Forbid.end());
			}
			for (const auto& [Items, Bits] : {std::pair{&AllowedItems, &Plan->Allow}, std::pair{&Forbidden, &Plan->Forbid}})
			{
				for (const FItem& Item : *Items)
				{
					const auto Found = IndexOf.find(Item.Target);
					if (!Item.Operation || Found == IndexOf.end())
					{
						continue;
					}
					for (uint32_t Which = 0; Which < 4; ++Which)
					{
						if (Operations[Which].second == Item.Operation)
						{
							(*Bits)[Found->second] |= static_cast<uint8_t>(1u << Which);
						}
					}
				}
			}
			// Rows with no role hold for every user. A model nobody is given anything on is the administrators'.
			std::vector<uint8_t> bHasRows(Count, 0);
			const FRecordset Rows = Base::Search(SystemEnv["ir.model.access"], ActiveAccessRows());
			for (uint32_t Index = 0; Index < Rows.Num(); ++Index)
			{
				const FRecordset Row = Rows[Index];
				const auto Found = IndexOf.find(Row.Get("model_id").AsInt());
				if (Found == IndexOf.end())
				{
					continue;
				}
				bHasRows[Found->second] = 1;
				if (!Row.Related("group_id").IsEmpty())
				{
					continue;
				}
				Plan->Allow[Found->second] |= BitsOf(Row); // the table holds no such row that does anything but allow
			}
			const FRecordset Settings = SystemEnv.Ref("base.group_system", false);
			if (!Settings.IsEmpty() && Plan->Roles.count(Settings.Id()))
			{
				for (size_t Index = 0; Index < Count; ++Index)
				{
					if (!bHasRows[Index])
					{
						Plan->Allow[Index] = ST_PERM_ALL;
					}
				}
			}
		}

		// The fields kept for some roles: hidden unless the user's roles pass the field's list.
		void PlanHiddenFields(FEnv* Env, const Strata::FEnv& SystemEnv, FRights* Plan)
		{
			for (const auto& Model : Env->ModelRegistry->Models)
			{
				for (const FField& Field : Model->Fields)
				{
					if (Field.Groups.empty())
					{
						continue;
					}
					std::vector<uint8_t>& Hidden = Plan->Hidden[Model->Abi.index];
					Hidden.resize(Model->Fields.size(), 0);
					Hidden[Field.Slot] = PassesRoles(SystemEnv, Plan->Roles, Field.Groups) ? 0 : 1;
				}
			}
		}

		// Each declared rule by the external id of its ir.rule row.
		using FDeclaredRules = std::map<std::string, std::pair<const FModelClass*, const FRecordRuleDef*>>;

		// The rules: each ir.rule row with what its app declared under the row's external id.
		void PlanRules(FEnv* Env, const Strata::FEnv& SystemEnv, const FModelPlaces& IndexOf, FRights* Plan, const std::set<FItem>& AllowedItems, const std::set<FItem>& Forbidden)
		{
			FDeclaredRules Declared;
			for (const auto& Model : Env->ModelRegistry->Models)
			{
				for (const FModelClass::FDeclaredRule& Rule : Model->RecordRules)
				{
					Declared[Rule.Id] = {Model.get(), Rule.Definition};
				}
			}
			std::map<st_id, std::string> ExternalId;
			const FRecordset Named = Base::Search(SystemEnv["ir.model.data"], FDomain{{"model", ST_EQ, "ir.rule"}});
			for (uint32_t Index = 0; Index < Named.Num(); ++Index)
			{
				ExternalId[Named[Index].Get("res_id").AsInt()] = std::string(Named[Index].Get("module").AsStr()) + "." + std::string(Named[Index].Get("name").AsStr());
			}
			const FRecordset Rules = Base::Search(SystemEnv["ir.rule"], FDomain());
			for (uint32_t Index = 0; Index < Rules.Num(); ++Index)
			{
				const FRecordset Row = Rules[Index];
				const auto Found = IndexOf.find(Row.Get("model_id").AsInt());
				if (Found == IndexOf.end())
				{
					continue;
				}
				FRights::FRule Rule;
				Rule.Id = Row.Id();
				Rule.Perms = BitsOf(Row);
				const auto Known = Declared.find(ExternalId[Rule.Id]);
				if (Known != Declared.end() && Known->second.first->Abi.index == Found->second)
				{
					Rule.Definition = Known->second.second;
				}
				std::vector<FRights::FRule::EHow> Ways;
				if (Row.Get("global").AsBool())
				{
					Ways.push_back(FRights::FRule::Global);
				}
				else
				{
					if (AllowedItems.count({Rule.Id, nullptr}))
					{
						Ways.push_back(FRights::FRule::Allow);
					}
					if (Forbidden.count({Rule.Id, nullptr}))
					{
						Ways.push_back(FRights::FRule::Forbid);
					}
				}
				for (const FRights::FRule::EHow How : Ways)
				{
					Rule.How = How;
					Plan->Rules[Found->second].push_back(Rule);
					Plan->HasRecordRules[Found->second] |= static_cast<uint8_t>(Rule.Perms);
				}
			}
		}

		// The fewest days a role of the user says their login lasts unused; 0 when none does.
		int64_t LoginDaysOf(const Strata::FEnv& SystemEnv, const std::set<st_id>& Roles)
		{
			const std::vector<st_id> Held(Roles.begin(), Roles.end());
			const FRecordset Says = Base::Search(SystemEnv["res.groups"], FDomain{{"session_days", ST_GT, FValue(int64_t(0))}, {"id", ST_IN, FValue::Ids(Held)}}.OrderBy("session_days, id").Limit(1));
			return Says.IsEmpty() ? 0 : Says.Get("session_days").AsInt();
		}

		// What these roles give together.
		std::shared_ptr<const FRights> RightsOf(FEnv* Env, const Strata::FEnv& SystemEnv, const std::vector<st_id>& Roles, const FModelPlaces& IndexOf)
		{
			const std::shared_ptr<FRights> Rights = NoRights(Env);
			Rights->Roles = WithBases(SystemEnv, Roles);
			std::set<FItem> AllowedItems, Forbidden;
			PlanOperations(Env, SystemEnv, Roles, IndexOf, Rights.get(), AllowedItems, Forbidden);
			PlanHiddenFields(Env, SystemEnv, Rights.get());
			PlanRules(Env, SystemEnv, IndexOf, Rights.get(), AllowedItems, Forbidden);
			return Rights;
		}

		// What the user holds in each company, where a role of theirs counts in some only.
		void PlanCompanies(FEnv* Env, const Strata::FEnv& SystemEnv, const std::vector<st_id>& Held, const FRoleLimits& Limits, const FModelPlaces& IndexOf, FAccessPlan* Plan)
		{
			std::map<std::vector<st_id>, std::shared_ptr<const FRights>> Known{{RolesCountingIn(Held, Limits, 0), Plan->Everywhere}};
			for (const st_id Company : Base::Search(SystemEnv["res.company"], FDomain().WithArchived()).Ids())
			{
				const std::vector<st_id> Roles = RolesCountingIn(Held, Limits, Company);
				std::shared_ptr<const FRights>& Rights = Known[Roles];
				Rights = Rights ? Rights : RightsOf(Env, SystemEnv, Roles, IndexOf);
				Plan->InCompany[Company] = Rights;
			}
		}

		// Works a user's access out from the tables, under sudo: their own row, what their roles
		// allow and forbid, the access rows that hold for everyone, and the rules that hold for them.
		// A user that is gone or archived is allowed nothing.
		std::shared_ptr<FAccessPlan> BuildPlan(FEnv* Env)
		{
			// speed: about fifteen searches, and more per role held, each time an access table changes
			// and for each user; one pass over the few tables for all users at once would do.
			const Strata::FEnv SystemEnv(&Env->SudoAbi);
			auto Plan = std::make_shared<FAccessPlan>();
			Plan->ModelRegistry = Env->ModelRegistry.get();
			Plan->Everywhere = NoRights(Env);
			// The plan is everyone's who asks for this user: it must not depend on who asks first.
			const FContextScope Usual = SystemEnv.WithContext({{"active_test", true}});
			const st_id Uid = Env->Who.Uid;
			const FRecordset User = Uid > 0 ? SystemEnv["res.users"].Browse({Uid}).Exists() : SystemEnv["res.users"];
			if (User.IsEmpty() || !User.Get("active").AsBool())
			{
				return Plan;
			}
			Plan->Partner = User.Related("partner_id").IsEmpty() ? 0 : User.Related("partner_id").Id();
			Plan->Company = User.Related("company_id").IsEmpty() ? 0 : User.Related("company_id").Id();
			Plan->Companies = User.Related("company_ids").Ids();
			if (Plan->Company && std::find(Plan->Companies.begin(), Plan->Companies.end(), Plan->Company) == Plan->Companies.end())
			{
				Plan->Companies.push_back(Plan->Company);
			}

			const FModelPlaces IndexOf = PlacesOfModels(Env, SystemEnv);
			const std::vector<st_id> Held = User.Related("group_ids").Ids();
			const FRoleLimits Limits = RoleLimitsOf(User);
			Plan->Everywhere = RightsOf(Env, SystemEnv, RolesCountingIn(Held, Limits, 0), IndexOf);
			if (!Limits.empty())
			{
				PlanCompanies(Env, SystemEnv, Held, Limits, IndexOf, Plan.get());
			}
			const std::set<st_id> Roles = WithBases(SystemEnv, Held); // wherever they count
			Plan->LoginDays = LoginDaysOf(SystemEnv, Roles);
			Plan->bDecidesAccess = DecidesAccess(SystemEnv, Roles);
			return Plan;
		}
	} // namespace

	// The access tables are read again from storage: what this environment read of them before may be what changed.
	static void ReadAccessAgain(FEnv* Env)
	{
		for (auto& Cache : Env->Caches)
		{
			if (Cache && Cache->ModelClass->bAccessTable)
			{
				for (auto& Column : Cache->States)
				{
					std::fill(Column.begin(), Column.end(), uint8_t(0));
				}
				std::fill(Cache->Gone.begin(), Cache->Gone.end(), uint8_t(0));
			}
		}
	}

	const FAccessPlan& PlanOf(FEnv* Env)
	{
		FDatabase* OwningDatabase = Env->OwningDatabase;
		const uint64_t Generation = OwningDatabase->AccessGeneration.load();
		const std::string& Noted = Env->NotedNow();
		const auto Current = [&](const std::shared_ptr<const FAccessPlan>& Plan)
		{
			// untested (without "Env->bWroteAccess"): the plan would be worked out again at every question, to the same end
			return Plan && Plan->ModelRegistry == Env->ModelRegistry.get() && (Env->bWroteAccess || (Plan->Generation == Generation && Plan->Noted == Noted));
		};
		if (Current(Env->Plan))
		{
			return *Env->Plan;
		}
		const FWatch Everything(Env); // the roles are read in the middle of any read, a compute method's too
		++Env->SeenEpoch;             // what the user may read is being settled anew
		if (!Env->bWroteAccess)
		{
			const std::lock_guard Lock(OwningDatabase->PlanMu);
			const auto Known = OwningDatabase->Plans.find(Env->Who.Uid);
			if (Known != OwningDatabase->Plans.end() && Current(Known->second))
			{
				Env->Plan = Known->second;
				return *Env->Plan;
			}
		}
		if (Env->bPlanning)
		{
			throw FFault("a user's access was needed to work that same access out");
		}
		struct FPlanning
		{
			FEnv* Env;
			explicit FPlanning(FEnv* InEnv)
				: Env(InEnv)
			{
				Env->bPlanning = true;
			}
			~FPlanning()
			{
				Env->bPlanning = false;
			}
		} Planning(Env);
		ReadAccessAgain(Env);
		std::shared_ptr<FAccessPlan> Built = BuildPlan(Env);
		Built->Generation = Generation;
		Built->Noted = Noted;
		Env->Plan = Built;
		if (!Env->bWroteAccess)
		{
			const std::lock_guard Lock(OwningDatabase->PlanMu);
			OwningDatabase->Plans[Env->Who.Uid] = Env->Plan;
		}
		return *Env->Plan;
	}

	// Odoo's rule, with Strata's remove and forbid: the user may do the operation if a role they hold
	// allows it, or an active row with no role does (every user), or nobody is given anything on the
	// model and the user is an administrator (base.group_system); and no role they hold forbids it,
	// which no allow overrides, an administrator's included.
} // namespace Strata::Core
