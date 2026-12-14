// What the files about roles and rights share with each other and nobody else: Access.cpp (what may be saved, and the
// checks themselves) and AccessPlan.cpp (what one user may do, worked out from the tables).
#pragma once

#include "Core.h"

#include <algorithm>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace Strata::Core
{
	// One thing a role can allow, remove or forbid: an operation on a model (by its
	// ir.model id), or a record rule (Operation 0, by its ir.rule id).
	struct FItem
	{
		st_id Target = 0;
		const char* Operation = nullptr;
		auto operator<=>(const FItem&) const = default;
	};

	inline constexpr std::pair<const char*, const char*> Operations[] = {{"perm_read", "read"}, {"perm_write", "write"}, {"perm_create", "create"}, {"perm_unlink", "unlink"}};

	// The access rows in force: an archived row gives and takes nothing (Odoo reads only active
	// ones), also when the context asks searches for archived records (active_test false).
	inline const FDomain& ActiveAccessRows()
	{
		static const FDomain Active{{"active", ST_EQ, true}};
		return Active;
	}

	// What one role allows and forbids, with the roles it is built on:
	//   Allow = (what its bases allow) - what it removes itself + what it allows itself
	//   Forbid = what its bases forbid + what it forbids itself (never taken away)
	// so a remove holds for the role and those built on it, and a forbid for every role built on it.
	struct FRoleRights
	{
		std::set<FItem> Allow, Forbid;
	};
	// `Memo` holds the roles worked out already, `Busy` those being worked out.
	const FRoleRights& RoleRights(const Strata::FEnv& SystemEnv, st_id Role, std::map<st_id, FRoleRights>& Memo, std::set<st_id>& Busy);
	// These roles, with every role they are built on. A remove does not take membership away.
	std::set<st_id> WithBases(const Strata::FEnv& SystemEnv, const std::vector<st_id>& Held);
	// Whether roles pass a list of them by name ("sale.group_sale_manager", "!base.group_system").
	bool PassesRoles(const Strata::FEnv& SystemEnv, const std::set<st_id>& Held, const std::vector<std::string>& Named);

	// ---- roles that count in chosen companies only (AccessCompanies.cpp) ----

	// The roles a person holds in chosen companies only, and those companies.
	using FRoleLimits = std::map<st_id, std::set<st_id>>;
	FRoleLimits RoleLimitsOf(const FRecordset& User);
	// Those of `Held` that count in the company; 0: those that count in every company.
	std::vector<st_id> RolesCountingIn(const std::vector<st_id>& Held, const FRoleLimits& Limits, st_id Company);
	// Whether one of these roles (with their bases) manages users, or may change who may do what.
	bool DecidesAccess(const Strata::FEnv& SystemEnv, const std::set<st_id>& Roles);
	// Refuses a limit on a role whose holders manage users: they do so for the whole database.
	void RequireLimitsAllowed(const Strata::FEnv& SystemEnv);

	// The company the context names to work for, whether or not it is the user's: 0 for none, nothing when it names none.
	std::optional<st_id> CompanyGiven(FEnv* Env);
	// The field that says which companies a model's records belong to: company_ids (several)
	// or company_id (one), a link to res.company. Null: its records are every company's.
	const FField* CompanyField(const FModelClass* Model);
	// What the user holds in the companies they are working in, the one the context names with them, each different set
	// of rights once; with `bParents`,
	// also in the companies those are branches of, whose shared records they see.
	std::vector<const FRights*> RightsAtWork(FEnv* Env, bool bParents = false);
	// Whether something holds in every company the user is working in.
	template <class FHolds>
	bool HoldsAtWork(FEnv* Env, const FHolds& Holds, bool bParents = false)
	{
		const FAccessPlan& Plan = PlanOf(Env);
		if (Plan.InCompany.empty())
		{
			return Holds(*Plan.Everywhere);
		}
		const std::vector<const FRights*> All = RightsAtWork(Env, bParents);
		return std::all_of(All.begin(), All.end(), [&](const FRights* Rights)
		{ return Holds(*Rights); });
	}
	// Whether the model's records are each some company's, so that the rights on them can differ from one to the next.
	bool IsOfCompanies(const FAccessPlan& Plan, const FModelClass* Model);
	// Whether what the user may do with the model differs from company to company.
	bool DiffersByCompany(const FAccessPlan& Plan, const FModelClass* Model, uint32_t Perm);
	// The rules some roles switch on, those that hold for everyone apart: one that allows must hold, and none that
	// forbids. Nothing to ask: empty.
	std::vector<FStoreTerm> TermsOfRights(FEnv* Env, FModelClass* Model, uint32_t Perm, const FRights& Rights);
	// The same where rights differ by company: each record is held to the rights in its own company (of several, in each
	// that is the user's; a company that is not theirs is asked about only where none is: otherwise a refusal would
	// tell that there is such a company), and one of no company to those in every company worked in. Without `bRules` only the
	// operation itself is asked for.
	std::vector<FStoreTerm> TermsByCompany(FEnv* Env, FModelClass* Model, uint32_t Perm, bool bRules = true);
} // namespace Strata::Core
