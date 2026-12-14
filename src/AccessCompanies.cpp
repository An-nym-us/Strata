// Roles that count in chosen companies only (res.groups.limit): which of a person's roles count where, and how the
// records of a model are held each to the rights its own company gives. Where nobody's role is limited none of this is
// asked (FAccessPlan::InCompany is empty).
#include "AccessParts.h"

#include <Strata/BaseModels.h>

#include <iterator>

namespace Strata::Core
{
	FRoleLimits RoleLimitsOf(const FRecordset& User)
	{
		FRoleLimits Out;
		const FContextScope Archived = User.Env().WithContext({{"active_test", false}}); // a role goes on counting in a company put away
		const FRecordset Limits = User.Related("role_limit_ids");
		for (uint32_t Index = 0; Index < Limits.Num(); ++Index)
		{
			const std::vector<st_id> Companies = Limits[Index].Related("company_ids").Ids();
			Out[Limits[Index].Related("group_id").Id()] = std::set<st_id>(Companies.begin(), Companies.end()); // none left: it counts nowhere
		}
		return Out;
	}

	std::vector<st_id> RolesCountingIn(const std::vector<st_id>& Held, const FRoleLimits& Limits, st_id Company)
	{
		std::vector<st_id> Out;
		std::copy_if(Held.begin(), Held.end(), std::back_inserter(Out), [&](st_id Role)
		{
			const auto Limit = Limits.find(Role);
			return Limit == Limits.end() || Limit->second.count(Company) > 0;
		});
		return Out;
	}

	// Whether one of the roles may change who may do what: whoever can, could free themselves of any limit.
	static bool ChangesAccess(const Strata::FEnv& SystemEnv, const std::set<st_id>& Roles)
	{
		static const std::vector<std::string> Deciding{"res.users", "res.groups", "res.groups.limit", "ir.model.access", "ir.rule"};
		const std::vector<st_id> Held(Roles.begin(), Roles.end()); // the condition points into it
		const FDomain Theirs{{"group_id", ST_IN, FValue::Ids(Held)}}, Everybodys{{"group_id", ST_EQ, FValue()}};
		const FRecordset Rows = Base::Search(SystemEnv["ir.model.access"], (Theirs || Everybodys) && FDomain{{"mode", ST_EQ, "allow"}});
		for (uint32_t Index = 0; Index < Rows.Num(); ++Index)
		{
			const FRecordset Row = Rows[Index];
			if ((Row.Get("perm_write").AsBool() || Row.Get("perm_create").AsBool() || Row.Get("perm_unlink").AsBool()) && std::count(Deciding.begin(), Deciding.end(), Row.Related("model_id").Get("model").AsStr()))
			{
				return true;
			}
		}
		return false;
	}

	bool DecidesAccess(const Strata::FEnv& SystemEnv, const std::set<st_id>& Roles)
	{
		const FRecordset Managers = SystemEnv.Ref("base.group_erp_manager", false);
		return (!Managers.IsEmpty() && Roles.count(Managers.Id())) || ChangesAccess(SystemEnv, Roles);
	}

	// Refuses a limit of a role that another role of the same person brings along everywhere: it would limit nothing.
	static void RequireNotBroughtAlong(const Strata::FEnv& SystemEnv, const FRecordset& Person, const FRecordset& Role)
	{
		const FRoleLimits Limits = RoleLimitsOf(Person);
		const FRecordset Given = Person.Related("group_ids");
		for (uint32_t Index = 0; Index < Given.Num(); ++Index)
		{
			if (!Limits.count(Given.Id(Index)) && WithBases(SystemEnv, {Given.Id(Index)}).count(Role.Id()))
			{
				throw FError(FLocText::Format(NSLOCTEXT("Access", "LimitBrought", "{0} has the role '{1}' everywhere, as it comes with their role '{2}': limit that one too, or take the line for '{1}' away."), std::string(Base::DisplayName(Person)), std::string(Base::DisplayName(Role)), std::string(Base::DisplayName(Given[Index]))));
			}
		}
	}

	void RequireLimitsAllowed(const Strata::FEnv& SystemEnv)
	{
		const FRecordset Limits = Base::Search(SystemEnv["res.groups.limit"], FDomain());
		for (uint32_t Index = 0; Index < Limits.Num(); ++Index)
		{
			const FRecordset Role = Limits[Index].Related("group_id");
			if (DecidesAccess(SystemEnv, WithBases(SystemEnv, {Role.Id()})))
			{
				throw FError(FLocText::Format(NSLOCTEXT("Access", "ManagersEverywhere", "'{0}' manages users, and does so for the whole database: it cannot count in some companies only."), std::string(Base::DisplayName(Role))));
			}
			RequireNotBroughtAlong(SystemEnv, Limits[Index].Related("user_id"), Role);
		}
	}

	const FField* CompanyField(const FModelClass* Model)
	{
		for (const char* Name : {"company_ids", "company_id"})
		{
			const st_name Known = FindPermanentName(Name);
			const int Slot = Known ? Model->Find(Known) : -1;
			if (Slot >= 0 && Model->Fields[static_cast<size_t>(Slot)].LinkedModel && Model->Fields[static_cast<size_t>(Slot)].LinkedModel->NameText == "res.company")
			{
				return &Model->Fields[static_cast<size_t>(Slot)];
			}
		}
		return nullptr;
	}

	std::vector<const FRights*> RightsAtWork(FEnv* Env, bool bParents)
	{
		const FAccessPlan& Plan = PlanOf(Env);
		std::vector<st_id> Working = WorkingIn(Env);
		if (const std::optional<st_id> Given = CompanyGiven(Env); Given && *Given)
		{ // what is done for a company is asked of the roles that count there
			Working.push_back(*Given);
		}
		std::vector<const FRights*> Out;
		for (const st_id Company : bParents ? WithParents(Env, Working) : Working)
		{
			const auto Found = Plan.InCompany.find(Company);
			const FRights* const Rights = Found == Plan.InCompany.end() ? Plan.Everywhere.get() : Found->second.get();
			// untested (always so): the same rights would be asked twice, which only takes longer
			if (std::find(Out.begin(), Out.end(), Rights) == Out.end())
			{
				Out.push_back(Rights);
			}
		}
		return Out.empty() ? std::vector<const FRights*>{Plan.Everywhere.get()} : Out;
	}

	namespace
	{
		// How a record's company is found, as a search names it: the field that says it, or what the rule that keeps the
		// model's records apart by company looks at ("order_id.company_id"). Null: the model says nothing of companies.
		st_name PathToCompany(const FAccessPlan& Plan, const FModelClass* Model)
		{
			if (Model->NameText == "res.company")
			{
				return MakePermanentName("id");
			}
			const FField* const Own = CompanyField(Model);
			if (Own && (Own->Stored() || !Own->Computed()))
			{
				return Own->Name;
			}
			for (const FRights::FRule& Rule : Plan.Everywhere->Rules[Model->Abi.index])
			{
				if (Rule.How != FRights::FRule::Global || !Rule.Definition)
				{
					continue;
				}
				for (const FConstraintDef::FCondition& Condition : Rule.Definition->Domain)
				{
					if (Condition.Value.Type == ST_ENVREF && Condition.Value.IntValue == ST_ENVREF_COMPANIES)
					{
						return Condition.Field;
					}
				}
			}
			return 0;
		}

		bool Allows(const FRights& Rights, const FModelClass* Model, uint32_t Perm)
		{
			return (Rights.Allow[Model->Abi.index] & ~Rights.Forbid[Model->Abi.index] & Perm) != 0;
		}

		// The rules for `Perm`: those of everybody are the same in every company.
		std::vector<std::pair<st_id, int>> RulesFor(const FRights& Rights, const FModelClass* Model, uint32_t Perm)
		{
			std::vector<std::pair<st_id, int>> Out;
			for (const FRights::FRule& Rule : Rights.Rules[Model->Abi.index])
			{
				// untested (without "(Rule.Perms & Perm)"; always so): a difference in another operation would be looked into for nothing
				if (Rule.Perms & Perm)
				{
					Out.emplace_back(Rule.Id, Rule.How);
				}
			}
			return Out;
		}

		// Several conditions as one: all of them, any of them, or not all of them.
		FStoreTerm Together(decltype(FStoreTerm::Group) How, std::vector<FStoreTerm> Parts)
		{
			FStoreTerm Out;
			Out.Group = How;
			Out.Parts = std::move(Parts);
			return Out;
		}

		// "The record belongs to one of these companies." One whose company cannot be told belongs to none.
		std::vector<FStoreTerm> BelongsTo(FModelClass* Model, st_name Path, const std::vector<st_id>& Companies)
		{
			const std::vector<FConstraintDef::FCondition> Conditions{{Path, ST_IN, FVal{}, Companies}};
			const std::vector<st_term> Terms = TermsOf(Conditions);
			return StoreTerms(Model, st_domain{Terms.data(), static_cast<uint32_t>(Terms.size()), 0, 0, 0, nullptr});
		}

		// What some rights ask of a record for `Perm`; nothing: every record is theirs.
		std::vector<FStoreTerm> AskedBy(FEnv* Env, FModelClass* Model, uint32_t Perm, const FRights& Rights, bool bRules)
		{
			if (!Allows(Rights, Model, Perm))
			{
				FStoreTerm Never;
				Never.Group = FStoreTerm::Any; // one of no conditions never holds
				return {Never};
			}
			return bRules ? TermsOfRights(Env, Model, Perm, Rights) : std::vector<FStoreTerm>();
		}
	} // namespace

	bool IsOfCompanies(const FAccessPlan& Plan, const FModelClass* Model)
	{
		return PathToCompany(Plan, Model) != 0;
	}

	bool DiffersByCompany(const FAccessPlan& Plan, const FModelClass* Model, uint32_t Perm)
	{
		const FRights& Usual = *Plan.Everywhere;
		return std::any_of(Plan.InCompany.begin(), Plan.InCompany.end(), [&](const auto& One)
		{ return Allows(*One.second, Model, Perm) != Allows(Usual, Model, Perm) || RulesFor(*One.second, Model, Perm) != RulesFor(Usual, Model, Perm); }); // untested (always so): where the rights are the same the records are held to the same, which only takes longer
	}

	std::vector<FStoreTerm> TermsByCompany(FEnv* Env, FModelClass* Model, uint32_t Perm, bool bRules)
	{
		const FAccessPlan& Plan = PlanOf(Env);
		const st_name Path = PathToCompany(Plan, Model);
		std::vector<FStoreTerm> Out;
		std::map<std::pair<bool, const FRights*>, std::vector<st_id>> Companies; // where the same is held; the user's own apart
		std::vector<st_id> All;
		for (const auto& [Company, Rights] : Plan.InCompany)
		{
			const bool bOwn = std::find(Plan.Companies.begin(), Plan.Companies.end(), Company) != Plan.Companies.end();
			Companies[{bOwn, Rights.get()}].push_back(Company);
			All.push_back(Company);
		}
		for (const auto& [Which, Where] : Companies)
		{
			const auto& [bOwn, Rights] = Which;
			std::vector<FStoreTerm> Asked = Path ? AskedBy(Env, Model, Perm, *Rights, bRules) : std::vector<FStoreTerm>();
			// untested (always so): of nothing asked every record is let through
			if (!Asked.empty())
			{
				std::vector<FStoreTerm> Ways{Together(FStoreTerm::Not, BelongsTo(Model, Path, Where)), Together(FStoreTerm::All, std::move(Asked))};
				if (!bOwn)
				{
					Ways.push_back(Together(FStoreTerm::All, BelongsTo(Model, Path, Plan.Companies)));
				}
				Out.push_back(Together(FStoreTerm::Any, std::move(Ways)));
			}
		}
		for (const FRights* Rights : RightsAtWork(Env))
		{ // what is no company's, or every one's
			std::vector<FStoreTerm> Asked = AskedBy(Env, Model, Perm, *Rights, bRules);
			if (!Path)
			{
				Out.insert(Out.end(), std::make_move_iterator(Asked.begin()), std::make_move_iterator(Asked.end()));
			}
			// untested (always so): of nothing asked every record is let through
			else if (!Asked.empty())
			{
				Out.push_back(Together(FStoreTerm::Any, {Together(FStoreTerm::All, BelongsTo(Model, Path, All)), Together(FStoreTerm::All, std::move(Asked))}));
			}
		}
		return Out;
	}
} // namespace Strata::Core
