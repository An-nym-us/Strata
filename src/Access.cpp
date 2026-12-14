// Roles and what they may do. The checks a role goes through when it is saved (it is
// not built on itself, it does not allow and remove the same thing, it does not undo a
// forbid of a role it is built on); who may change the roles, access rows, record rules
// and external ids that apps ship, the rows Strata keeps of models and apps, and the
// roles the system user holds. Then what a user may do: the roles they hold (has_group),
// the rights those give on a model with allow, remove and forbid (check_access), the
// sentence of a record rule in the reader's language.
#include "AccessParts.h"
#include "Agents.h"
#include "EnvParts.h"

#include <Strata/BaseModels.h>

#include <json.hpp>

#include <algorithm>
#include <functional>
#include <iterator>
#include <map>
#include <set>
#include <tuple>

namespace Strata::Core
{
	namespace
	{
		// The checks, as methods run when the fields they watch are written (Odoo's @api.constrains).
		TMethod<void()> CheckRoles{"_check_role"};                       // res.groups: its own rule switches
		TMethod<void()> CheckBases{"_check_implied_ids"};                // res.groups: what it is built on, for it and every role built on it
		TMethod<void()> CheckBuiltOnThis{"_check_implied_by_ids"};       // res.groups: roles newly built on it
		TMethod<void()> CheckAccessRows{"_check_access_rows"};           // ir.model.access: the roles of its rows
		TMethod<void()> CheckRuleRoles{"_check_rule_roles"};             // ir.rule: the roles it is switched on for
		TMethod<void()> ComputeAccessSummary{"_compute_access_summary"}; // res.groups: what the role may do, to show
		TMethod<void()> CheckLimits{"_check_limits"};                    // res.groups.limit: it names a company, and no role that manages users
		TMethod<void()> CheckAdministrator{"_check_administrator"};      // res.users, res.groups: somebody is left who administers

		// What one role says itself, by mode ("allow", "remove", "forbid").
		std::map<std::string, std::set<FItem>> WhatRoleItselfSays(const Strata::FEnv& Env, st_id Role)
		{
			std::map<std::string, std::set<FItem>> Out;
			const FRecordset Rows = Base::Search(Env["ir.model.access"], FDomain::All({ActiveAccessRows(), FDomain{{"group_id", ST_EQ, FValue::Ref(Role)}}}));
			for (uint32_t Index = 0; Index < Rows.Num(); ++Index)
			{
				const FRecordset Row = Rows[Index];
				const std::string Mode(Row.Get("mode").AsStr());
				for (const auto& [Field, Operation] : Operations)
				{
					if (Row.Get(Field).AsBool())
					{
						Out[Mode].insert({Row.Get("model_id").AsInt(), Operation});
					}
				}
			}
			const FRecordset Group = Env["res.groups"].Browse({Role});
			for (const auto& [Field, Mode] : {std::pair{"rule_groups", "allow"}, std::pair{"remove_rule_ids", "remove"}, std::pair{"forbid_rule_ids", "forbid"}})
			{
				for (const st_id Rule : Group.Related(Field).Ids())
				{
					Out[Mode].insert({Rule, nullptr});
				}
			}
			return Out;
		}

		std::string RoleName(const Strata::FEnv& Env, st_id Role)
		{
			return "'" + std::string(Env["res.groups"].Browse({Role}).Get("name").AsStr()) + "'";
		}

		// An item as a sentence part: "create on sale.order", "the rule 'Confirmed orders'".
		std::string ItemText(const Strata::FEnv& Env, const FItem& Item)
		{
			if (!Item.Operation)
			{
				return "the rule '" + RuleSentence(Owner(Env.Raw()), Item.Target) + "'";
			}
			return std::string(Item.Operation) + " on " + std::string(Env["ir.model"].Browse({Item.Target}).Get("model").AsStr());
		}

		// Every role `Role` is built on, directly or through others, nearest first. Refuses a
		// role that would be built on itself, naming the way round.
		std::vector<st_id> BasesOf(const Strata::FEnv& Env, st_id Role)
		{
			std::vector<st_id> Found;
			std::map<st_id, st_id> ReachedFrom;
			std::vector<st_id> Todo{Role};
			for (size_t At = 0; At < Todo.size(); ++At)
			{
				for (const st_id Base : Env["res.groups"].Browse({Todo[At]}).Related("implied_ids").Ids())
				{
					if (Base == Role)
					{
						std::string Way = RoleName(Env, Role);
						for (st_id Step = Todo[At]; Step != Role; Step = ReachedFrom[Step])
						{
							Way += " <- " + RoleName(Env, Step);
						}
						throw FError("role " + RoleName(Env, Role) + " cannot be built on itself: " + Way + " <- " + RoleName(Env, Role));
					}
					if (ReachedFrom.emplace(Base, Todo[At]).second)
					{
						Found.push_back(Base);
						Todo.push_back(Base);
					}
				}
			}
			return Found;
		}

		// Refuses a line of res.groups.limit that says nothing: one without companies, or for a role its person was not given.
		void RequireLimitMeans(const FRecordset& Line)
		{
			const FRecordset Role = Line.Related("group_id"), Person = Line.Related("user_id");
			if (Line.Related("company_ids").IsEmpty())
			{
				throw FError(NSLOCTEXT("Access", "LimitWhere", "Say in which companies the role counts, or take the line away: without it the role counts in all of them."));
			}
			const std::vector<st_id> Given = Person.Related("group_ids").Ids();
			if (std::find(Given.begin(), Given.end(), Role.Id()) == Given.end())
			{ // it may come with another role, which would go on giving it everywhere
				throw FError(FLocText::Format(NSLOCTEXT("Access", "LimitNotGiven", "{0} was not given the role '{1}' itself, so this line would limit nothing: limit the role it comes with, or give it first."), std::string(Base::DisplayName(Person)), std::string(Base::DisplayName(Role))));
			}
		}

		// Refuses any of these roles that would be built on itself, that allows and removes one
		// thing, or that allows or removes what a role it is built on forbids. A forbid of the role
		// itself next to its own allow is let be: the forbid wins anyway.
		// Everything of every role is looked at, also what whoever saves one may not see.
		void CheckSaved(const Strata::FEnv& Asked, const std::vector<st_id>& Roles)
		{
			const Strata::FEnv Env = Asked.Sudo();
			for (const st_id Role : Roles)
			{
				const std::vector<st_id> Bases = BasesOf(Env, Role);
				std::map<std::string, std::set<FItem>> Own = WhatRoleItselfSays(Env, Role);
				for (const FItem& Item : Own["allow"])
				{
					if (Own["remove"].count(Item))
					{
						throw FError("role " + RoleName(Env, Role) + " both allows and removes " + ItemText(Env, Item) + "; keep one of the two");
					}
				}
				for (const st_id Base : Bases)
				{
					const std::set<FItem> Forbidden = WhatRoleItselfSays(Env, Base)["forbid"];
					for (const char* Mode : {"allow", "remove"})
					{
						for (const FItem& Item : Own[Mode])
						{
							if (Forbidden.count(Item))
							{
								throw FError("role " + RoleName(Env, Role) + " cannot " + Mode + " " + ItemText(Env, Item) + ": it is forbidden by " + RoleName(Env, Base) +
								             "; a forbid cannot be undone by a role built on it");
							}
						}
					}
				}
			}
		}

		// These roles and every role built on them, directly or through others: the roles whose
		// bases change when one of these gets another base.
		std::vector<st_id> WithBuiltOn(const Strata::FEnv& Env, const std::vector<st_id>& Roles)
		{
			std::vector<st_id> Found = Roles;
			std::set<st_id> Seen(Roles.begin(), Roles.end());
			for (size_t At = 0; At < Found.size(); ++At)
			{
				for (const st_id Above : Env.Sudo()["res.groups"].Browse({Found[At]}).Related("implied_by_ids").Ids())
				{
					if (Seen.insert(Above).second)
					{
						Found.push_back(Above);
					}
				}
			}
			return Found;
		}

		// The records one many2one field of these records points at, each once, in the order first met.
		std::vector<st_id> LinkedIds(const FRecordset& Records, std::string_view Field)
		{
			std::vector<st_id> Out;
			for (uint32_t Index = 0; Index < Records.Num(); ++Index)
			{
				const FValue Linked = Records[Index].Get(Field);
				if (Linked.AsBool() && std::find(Out.begin(), Out.end(), Linked.AsInt()) == Out.end())
				{
					Out.push_back(Linked.AsInt());
				}
			}
			return Out;
		}

		// Whether `Module` is the name of an app installed in the database these records are in.
		bool IsInstalledApp(const FRecordset& Records, std::string_view Module)
		{
			const std::vector<const FAppDef*>& Apps = HostEnv(Records)->ModelRegistry->Apps;
			return std::any_of(Apps.begin(), Apps.end(), [&](const FAppDef* App)
			{ return App->Name == Module; });
		}

		// The installed app whose files or code made this record (its external id's module), or "".
		// Only the system writes those ids (RequireNotAppIds), so this cannot be faked from outside.
		std::string AppThatMadeRecord(const FRecordset& Record)
		{
			const FRecordset Ids = Base::Search(Record.Env().Sudo()["ir.model.data"], FDomain{{"model", ST_EQ, Record.Model()}, {"res_id", ST_EQ, static_cast<int64_t>(Record.Id())}});
			for (uint32_t Index = 0; Index < Ids.Num(); ++Index)
			{
				const std::string Module(Ids[Index].Get("module").AsStr());
				if (IsInstalledApp(Record, Module))
				{
					return Module;
				}
			}
			return std::string();
		}

		// Runs `Save`, a create or write, and gives back what it returns. Outside the system it runs as
		// one step that `Check` then looks at, as saved: a refusal (Check throws) undoes it. The saved
		// records are checked, not the values given, so a value the save takes from elsewhere (a
		// default_<field> in the context, a default method) is checked as well.
		FRecordset SaveChecked(const FRecordset& Records, const std::function<FRecordset()>& Save, const std::function<void(const FRecordset&)>& Check)
		{
			if (IsSuperuser(Records.RawEnv()))
			{
				return Save();
			}
			FRecordset Saved;
			Records.Env().Atomic([&]
			{
				Saved = Save();
				Check(Saved);
			});
			return Saved;
		}

		// A write that `Check` looks at before (the records as they were) and after (as they are now).
		bool WriteChecked(TCall<bool(FVals)>& Self, const FVals& Vals, void (*Check)(const FRecordset&))
		{
			Check(Self);
			bool bDone = false;
			SaveChecked(Self, [&]
			{
				bDone = Self.Super(Vals);
				return FRecordset(Self);
			}, Check);
			return bDone;
		}

		// Refuses, unless the environment is the system's, any of these external ids whose module is
		// not one no app can have (IsOutsideApps: "__export__", "__import__"). Which roles and access
		// rows an app owns is read from its ids; its install loads its files onto the records they
		// name, and its upgrades delete those its files no longer list. An id made, moved or deleted
		// from outside under a name an app has, or may have once it is mounted, would make the app's
		// role editable, or have the app overwrite or delete a record that is not its own.
		void RequireNotAppIds(const FRecordset& Ids)
		{
			if (IsSuperuser(Ids.RawEnv()))
			{
				return;
			}
			for (uint32_t Index = 0; Index < Ids.Num(); ++Index)
			{
				const std::string Module(Ids[Index].Get("module").AsStr());
				if (!IsOutsideApps(Module))
				{
					throw FError("the external id '" + Module + "." + std::string(Ids[Index].Get("name").AsStr()) +
					             "' is refused: outside the system, external ids go in a module starting with '__' (such as __export__), which no app can "
					             "have; an app's ids say which records its install and upgrades write and delete");
				}
			}
		}

		// Refuses, unless the environment is the system's, to change a role an app ships in
		// any way but its users and how long their logins last, or its access rows at all: the app's files say what such a
		// role may do, and say it again at every upgrade. A role built on it is the way to change that.
		void RequireOwnRoles(const FRecordset& Roles, bool bOnlyPeople)
		{
			if (IsSuperuser(Roles.RawEnv()) || bOnlyPeople)
			{
				return;
			}
			for (uint32_t Index = 0; Index < Roles.Num(); ++Index)
			{
				const std::string App = AppThatMadeRecord(Roles[Index]);
				if (!App.empty())
				{
					throw FError("role '" + std::string(Roles[Index].Get("name").AsStr()) + "' comes with the app '" + App +
					             "': only who holds it can be changed. To change what it may do, make a new role built on it");
				}
			}
		}

		// The same for access rows: a row an app ships, or one on a role an app ships.
		void RequireOwnRows(const FRecordset& Rows)
		{
			if (IsSuperuser(Rows.RawEnv()))
			{
				return;
			}
			for (uint32_t Index = 0; Index < Rows.Num(); ++Index)
			{
				const std::string App = AppThatMadeRecord(Rows[Index]);
				if (!App.empty())
				{
					throw FError("access row '" + std::string(Rows[Index].Get("name").AsStr()) + "' comes with the app '" + App +
					             "' and cannot be changed or deleted. To change what a role may do, make a new role built on it");
				}
			}
			const std::vector<st_id> Roles = LinkedIds(Rows, "group_id");
			RequireOwnRoles(Rows.Env()["res.groups"].Browse(Roles.data(), static_cast<uint32_t>(Roles.size())), false);
		}

		// Refuses, unless the environment is the system's, a change to what a role an app ships is
		// built on that is made from the other side of the link, where RequireOwnRoles does not see
		// it: a role put under it or taken from under it through implied_by_ids (written, created,
		// copied), or a role it is built on deleted. The app's files say what its roles are built on.
		void RequireAppBasesKept(const FRecordset& Changed)
		{
			if (IsSuperuser(Changed.RawEnv()))
			{
				return;
			}
			for (uint32_t Index = 0; Index < Changed.Num(); ++Index)
			{
				const std::string App = AppThatMadeRecord(Changed[Index]);
				if (!App.empty())
				{
					throw FError("role '" + std::string(Changed[Index].Get("name").AsStr()) + "' comes with the app '" + App +
					             "': only the app says which roles it is built on. To build on it, make a new role with it in implied_ids");
				}
			}
		}

		// Every link "role R is built on role B" with B one of these, as (R, B).
		std::set<std::pair<st_id, st_id>> BuiltOnLinks(const FRecordset& Bases)
		{
			std::set<std::pair<st_id, st_id>> Links;
			for (uint32_t Index = 0; Index < Bases.Num(); ++Index)
			{
				for (const st_id Role : Bases[Index].Related("implied_by_ids").Ids())
				{
					Links.emplace(Role, Bases[Index].Id());
				}
			}
			return Links;
		}

		// The roles the system user holds.
		std::set<st_id> RootRoles(const FRecordset& Records)
		{
			const std::vector<st_id> Held = Records.Env().Sudo()["res.users"].Browse({1}).Related("group_ids").Ids();
			return std::set<st_id>(Held.begin(), Held.end());
		}

		// Refuses, unless the environment is the system's, to delete a role the system user holds.
		void KeepRootRoles(const FRecordset& Roles)
		{
			if (IsSuperuser(Roles.RawEnv()))
			{
				return;
			}
			for (const st_id Role : RootRoles(Roles))
			{
				if (Roles.Contains(Role))
				{
					RequireSystemForRoot(Roles.RawEnv());
				}
			}
		}

		// Runs `Save`, a create or write of roles with `Vals`, and outside the system refuses it,
		// undone, when it changed what a role an app ships is built on (implied_by_ids) or which roles
		// the system user holds (user_ids). Both are links written from the other side, where the
		// guards of the app's role and of the system user do not see them. `Before` is the roles
		// written as they were (nothing for a create); `Save` returns them as they are after.
		FRecordset SaveRoles(const FRecordset& Before, const FVals& Vals, const std::function<FRecordset()>& Save)
		{
			const bool bBases = Vals.Has("implied_by_ids"), bUsers = Vals.Has("user_ids");
			if (IsSuperuser(Before.RawEnv()) || (!bBases && !bUsers))
			{
				return Save();
			}
			const std::set<std::pair<st_id, st_id>> Was = BuiltOnLinks(Before);
			const std::set<st_id> RootHad = RootRoles(Before);
			return SaveChecked(Before, Save, [&](const FRecordset& Saved)
			{
				if (RootRoles(Saved) != RootHad)
				{
					RequireSystemForRoot(Saved.RawEnv());
				}
				const std::set<std::pair<st_id, st_id>> Now = BuiltOnLinks(Saved);
				std::vector<std::pair<st_id, st_id>> Moved;
				std::set_symmetric_difference(Was.begin(), Was.end(), Now.begin(), Now.end(), std::back_inserter(Moved));
				std::vector<st_id> Roles;
				for (const std::pair<st_id, st_id>& Link : Moved)
				{
					Roles.push_back(Link.first);
				}
				RequireAppBasesKept(Saved.Env()["res.groups"].Browse(Roles.data(), static_cast<uint32_t>(Roles.size())));
			});
		}

		// The models whose rows only the system writes, and why: Strata itself fills them, or apps
		// declare them in their code. A change from outside would make them say what is not so (an
		// ir.model renamed moves every access row and rule that names it to another model).
		constexpr std::pair<const char*, const char*> SystemKept[] = {
			{"ir.rule", "record rules are declared by apps, next to their models, and cannot be changed here; switch them on or off for a role instead"},
			{"ir.model", "ir.model is kept by Strata: a row per model, written as apps are installed and upgraded"},
			{"ir.module.module", "ir.module.module is kept by Strata: a row per app, written as apps are installed, upgraded and removed"},
			{"ir.setting", "ir.setting is kept by Strata: a setting is changed on the Settings screen, or with SetSetting() in an app's code"},
		};

		// Refuses, unless the environment is the system's, every create, write and delete of a SystemKept model.
		void RequireSystemKept(const FRecordset& Records)
		{
			if (IsSuperuser(Records.RawEnv()))
			{
				return;
			}
			for (const auto& [Model, Why] : SystemKept)
			{
				if (Records.Model() == Model)
				{
					throw FError(Why);
				}
			}
		}
	} // namespace

	const FRoleRights& RoleRights(const Strata::FEnv& SystemEnv, st_id Role, std::map<st_id, FRoleRights>& Memo, std::set<st_id>& Busy)
	{
		if (const auto Known = Memo.find(Role); Known != Memo.end())
		{
			return Known->second;
		}
		if (!Busy.insert(Role).second)
		{
			throw FError("role " + RoleName(SystemEnv, Role) + " is built on itself");
		}
		FRoleRights Out;
		for (const st_id Base : SystemEnv["res.groups"].Browse({Role}).Related("implied_ids").Ids())
		{
			const FRoleRights& Got = RoleRights(SystemEnv, Base, Memo, Busy);
			Out.Allow.insert(Got.Allow.begin(), Got.Allow.end());
			Out.Forbid.insert(Got.Forbid.begin(), Got.Forbid.end());
		}
		std::map<std::string, std::set<FItem>> Own = WhatRoleItselfSays(SystemEnv, Role);
		for (const FItem& Item : Own["remove"])
		{
			Out.Allow.erase(Item);
		}
		Out.Allow.insert(Own["allow"].begin(), Own["allow"].end());
		Out.Forbid.insert(Own["forbid"].begin(), Own["forbid"].end());
		Busy.erase(Role);
		return Memo[Role] = std::move(Out);
	}

	std::set<st_id> WithBases(const Strata::FEnv& SystemEnv, const std::vector<st_id>& Held)
	{
		std::set<st_id> Roles(Held.begin(), Held.end());
		for (const st_id Role : Held)
		{
			const std::vector<st_id> Bases = BasesOf(SystemEnv, Role);
			Roles.insert(Bases.begin(), Bases.end());
		}
		return Roles;
	}

	namespace
	{
		// Whether a write says nothing of what a role may do: only who holds it, and for how many days they stay logged in.
		bool OnlyPeople(const FVals& Vals)
		{
			const auto* Given = reinterpret_cast<const FValsObj*>(Vals.Raw());
			return Given && std::all_of(Given->Items.begin(), Given->Items.end(), [](const auto& Item)
			{
				const std::string Name = NameToText(Item.first);
				return Name == "user_ids" || Name == "session_days";
			});
		}
	} // namespace

	bool RoleOnlyAdds(const Strata::FEnv& SystemEnv, st_id Role)
	{
		std::vector<st_id> All = BasesOf(SystemEnv, Role);
		All.push_back(Role);
		const FDomain Taking = FDomain{{"share", ST_EQ, true}} || FDomain{{"forbid_rule_ids", ST_NE, FValue()}} || FDomain{{"remove_rule_ids", ST_NE, FValue()}};
		const bool bRows = !Base::Search(SystemEnv["ir.model.access"], FDomain{{"group_id", ST_IN, FValue::Ids(All)}, {"mode", ST_NE, "allow"}}).IsEmpty();
		return !bRows && Base::Search(SystemEnv["res.groups"], FDomain{{"id", ST_IN, FValue::Ids(All)}} && Taking).IsEmpty();
	}

	std::string RuleSentence(FEnv* Env, st_id Rule)
	{
		const Strata::FEnv SystemEnv(&Env->SudoAbi);
		const FRecordset Row = SystemEnv["ir.rule"].Browse({Rule}).Exists();
		std::string Stored = Row.IsEmpty() ? std::string() : std::string(Row.Get("name").AsStr());
		const FRecordset Id = Base::Search(SystemEnv["ir.model.data"], FDomain{{"model", ST_EQ, "ir.rule"}, {"res_id", ST_EQ, static_cast<int64_t>(Rule)}});
		if (Id.IsEmpty() || GLang.empty())
		{
			return Stored;
		}
		const std::string App(Id[0].Get("module").AsStr()), Key(Id[0].Get("name").AsStr());
		for (const FAppDef* Definition : Env->ModelRegistry->Apps)
		{
			if (Definition->Name != App)
			{
				continue;
			}
			for (const FModelDef& Model : Definition->Models)
			{
				for (const FRecordRuleDef& Declared : Model.RecordRules)
				{
					const size_t Comma = Declared.TextKey.find(',');
					if (NameToText(Declared.Key) != Key || Comma == std::string::npos)
					{
						continue;
					}
					const std::string* Text = TextFor(GLang, Declared.TextKey.substr(0, Comma), Declared.TextKey.substr(Comma + 1), Declared.Sentence);
					return Text ? *Text : Stored;
				}
			}
		}
		return Stored;
	}

	// Odoo's groups list read against the roles someone holds: "a,b,!c" lets through whoever
	// holds a or b and does not hold c, and "!c" alone everyone but c's holders. A role no
	// installed app has is held by nobody, and an empty list lets nobody through.
	bool PassesRoles(const Strata::FEnv& SystemEnv, const std::set<st_id>& Held, const std::vector<std::string>& Named)
	{
		bool bAsksForOne = false;
		bool bHoldsOne = false;
		for (const std::string& Entry : Named)
		{
			const bool bNot = Entry.front() == '!';
			const std::string Name = Entry.substr(bNot ? 1 : 0);
			const std::optional<bool> bSwitch = SwitchFor(Owner(SystemEnv.Raw()), Name);
			const FRecordset Role = bSwitch ? FRecordset() : SystemEnv.Ref(Name, false);
			const bool bHolds = bSwitch ? *bSwitch : !Role.IsEmpty() && Role.Model() == "res.groups" && Held.count(Role.Id()) > 0;
			if (bNot && bHolds)
			{
				return false;
			}
			bAsksForOne = bAsksForOne || !bNot;
			bHoldsOne = bHoldsOne || bHolds; // of one asked for: holding one named with "!" has answered already
		}
		return !Named.empty() && (bHoldsOne || !bAsksForOne);
	}

	bool HoldsAny(FEnv* Env, const std::vector<st_id>& Roles)
	{
		if (Env->bAsSystem)
		{
			return true;
		}
		// A role that counts in one company worked in is enough: what it opens is checked record by record.
		return !HoldsAtWork(Env, [&](const FRights& Rights)
		{ return std::none_of(Roles.begin(), Roles.end(), [&](st_id Role)
		  { return Rights.Roles.count(Role) > 0; }); });
	}

	namespace
	{
		// What must be allowed on the record that one of `Model` belongs to (FModelClass::Through), for
		// `Perm` to be allowed on its own: reading for reading, changing for anything else.
		uint32_t ThroughPerm(uint32_t Perm)
		{
			return (Perm & ST_PERM_READ ? ST_PERM_READ : 0u) | (Perm & ~static_cast<uint32_t>(ST_PERM_READ) ? ST_PERM_WRITE : 0u);
		}
	} // namespace

	bool IsOperationAllowed(FEnv* Env, const FModelClass* Model, uint32_t Perm)
	{
		if (Env->bAsSystem)
		{
			return true;
		}
		if (Model->bByCode)
		{
			Perm &= ST_PERM_READ; // the rest is for code, under sudo
		}
		if (Env->Who.Agent)
		{ // an AI agent: what its person did not tick is not there for it, whatever they may do themselves
			Perm &= AgentMay(*Env->Who.Agent, Model);
		}
		if (const FField* Link = Model->ThroughLink())
		{
			return IsOperationAllowed(Env, Link->LinkedModel, ThroughPerm(Perm));
		}
		const auto Allows = [&](const FRights& Rights)
		{ return (Rights.Allow[Model->Abi.index] & ~Rights.Forbid[Model->Abi.index] & Perm) != 0; };
		const FAccessPlan& Plan = PlanOf(Env);
		// untested (without "!Plan.InCompany.empty()"): then every company worked in is asked for the same rights, which only takes longer
		if (!Plan.InCompany.empty() && IsOfCompanies(Plan, Model))
		{ // in one company worked in is enough: RuleTerms holds each record to the rights in its own
			return !HoldsAtWork(Env, [&](const FRights& Rights)
			{ return !Allows(Rights); });
		}
		return HoldsAtWork(Env, Allows);
	}

	bool HoldsNamed(FEnv* Env, const std::vector<std::string>& Roles)
	{
		if (Env->bAsSystem)
		{
			return true;
		}
		return HoldsAtWork(Env, [&](const FRights& Rights)
		{ return PassesRoles(Strata::FEnv(&Env->SudoAbi), Rights.Roles, Roles); });
	}

	bool KnowsModel(FEnv* Env, const FModelClass* Model)
	{
		return IsOperationAllowed(Env, Model, ST_PERM_ALL);
	}

	// Whether an AI agent may read every record a related field goes through. A person is shown the field whatever they
	// may read; of an agent its person said which records it may touch.
	static bool IsPathTicked(FEnv* Env, const FModelClass* Model, const FField& Field)
	{
		for (const st_name Step : Field.Related)
		{
			if (!IsOperationAllowed(Env, Model, ST_PERM_READ))
			{
				return false;
			}
			const FModelClass* const Next = Model->Fields[static_cast<size_t>(Model->Find(Step))].LinkedModel;
			Model = Next ? Next : Model; // the last step leads nowhere
		}
		return true;
	}

	bool FieldShown(FEnv* Env, const FModelClass* Model, const FField& Field)
	{
		if (Env->bAsSystem)
		{
			return true;
		}
		if (Field.Flags & ST_FF_SECRET)
		{
			return false;
		}
		if (IsMany(Field.Type) && Field.LinkedModel && !IsOperationAllowed(Env, Field.LinkedModel, ST_PERM_READ))
		{
			return false; // a list of records the user may read none of: there is nothing in it for them
		}
		if (Env->Who.Agent && !IsPathTicked(Env, Model, Field))
		{
			return false;
		}
		if (Field.Groups.empty())
		{
			return true;
		}
		const auto Shows = [&](const FRights& Rights)
		{
			const std::vector<uint8_t>& Hidden = Rights.Hidden[Model->Abi.index];
			return Field.Slot >= Hidden.size() || !Hidden[Field.Slot];
		};
		return HoldsAtWork(Env, Shows, true);
	}

	bool HasGroup(FEnv* Env, std::string_view Xmlid)
	{
		if (const std::optional<bool> bSwitch = SwitchFor(Env, std::string(Xmlid)))
		{
			return *bSwitch;
		}
		// speed: walks the user's roles through the cache at every call; the plan could hold the set.
		const Strata::FEnv SystemEnv(&Env->SudoAbi);
		const FRecordset Role = SystemEnv.Ref(Xmlid, false);
		// untested (without "Env->Who.Uid <= 0"; <= as <): nobody has no row, and so no roles either
		if (Role.Model() != "res.groups" || Env->Who.Uid <= 0)
		{
			return false;
		}
		const FRecordset User = SystemEnv["res.users"].Browse({Env->Who.Uid});
		const FRoleLimits Limits = RoleLimitsOf(User);
		if (Limits.empty() || Env->bPlanning) // untested (without "Env->bPlanning"; without "Limits.empty()"): nothing asks for a role while a user's access is worked out, and without limits one set of rights holds in every company
		{
			return WithBases(SystemEnv, RolesCountingIn(User.Related("group_ids").Ids(), Limits, 0)).count(Role.Id()) > 0;
		}
		return HoldsAtWork(Env, [&](const FRights& Rights)
		{ return Rights.Roles.count(Role.Id()) > 0; });
	}

	namespace
	{
		// One rule as conditions for the store, with the user put in where the rule has a stand-in.
		// A rule no installed app declares chooses no record: its conditions cannot be read back.
		std::vector<FStoreTerm> RuleAsConditions(FEnv* Env, const FAccessPlan& Plan, FModelClass* Model, const FRights::FRule& Rule)
		{
			if (!Rule.Definition)
			{
				FStoreTerm Never;
				Never.Group = FStoreTerm::Any; // one of no conditions never holds
				return {Never};
			}
			std::vector<FConstraintDef::FCondition> Shaped = Rule.Definition->Domain;
			for (FConstraintDef::FCondition& Condition : Shaped)
			{
				if (Condition.Value.Type != ST_ENVREF)
				{
					continue;
				}
				const int64_t Which = Condition.Value.IntValue;
				Condition.Value = FVal{};
				Condition.Value.Type = ST_REF;
				if (Which == ST_ENVREF_COMPANIES)
				{
					Condition.Ids = WorkingIn(Env);
					if (Condition.OperatorCode == ST_PARENT_OF)
					{
						Condition.Ids = WithParents(Env, Condition.Ids);
						Condition.OperatorCode = ST_IN;
					}
					continue;
				}
				Condition.Value.IntValue = Which == ST_ENVREF_USER ? Env->Who.Uid : (Which == ST_ENVREF_PARTNER ? Plan.Partner : UserCompany(Env, Plan));
				if (Condition.Value.IntValue <= 0)
				{ // comparing with nothing would choose other records than the rule means
					throw FAccessError("the record rule '" + Rule.Definition->Sentence + "' needs your " + (Which == ST_ENVREF_PARTNER ? "contact" : "company") + ", and your user has none");
				}
			}
			const std::vector<st_term> Terms = TermsOf(Shaped);
			return StoreTerms(Model, st_domain{Terms.data(), static_cast<uint32_t>(Terms.size()), 0, 0, 0, nullptr});
		}
	} // namespace

	void RequireRight(FEnv* Env, const FModelClass* Model, uint32_t Perm)
	{
		if (Env->bAsSystem)
		{
			return;
		}
		const int Which = Perm == ST_PERM_READ ? 0 : (Perm == ST_PERM_WRITE ? 1 : (Perm == ST_PERM_CREATE ? 2 : (Perm == ST_PERM_UNLINK ? 3 : -1)));
		if (Which < 0)
		{
			throw FError("an access check names one operation: read, write, create or unlink");
		}
		if (!IsOperationAllowed(Env, Model, Perm))
		{
			throw FAccessError("you may not " + std::string(Operations[Which].second) + " " + Model->Description + " records (" + Model->NameText + ")");
		}
	}

	namespace
	{
		// Where each record of `Model` is about one field of the record it belongs to
		// (FModelClass::AboutField): the fields of that record this user may not see.
		std::vector<std::string> UnseenFields(FEnv* Env, const FModelClass* Model)
		{
			std::vector<std::string> Out;
			const FField* Link = Model->AboutField && !Env->bAsSystem ? Model->ThroughLink() : nullptr;
			for (size_t Slot = 0; Link && Slot < Link->LinkedModel->Fields.size(); ++Slot)
			{
				if (!FieldShown(Env, Link->LinkedModel, Link->LinkedModel->Fields[Slot]))
				{
					Out.push_back(NameToText(Link->LinkedModel->Fields[Slot].Name));
				}
			}
			return Out;
		}
	} // namespace

	bool HasRecordRules(FEnv* Env, const FModelClass* Model, uint32_t Perm)
	{
		if (const FField* Link = Model->ThroughLink())
		{
			// untested (always so): the rules would then be asked for where there are none, which only takes longer
			return HasRecordRules(Env, Link->LinkedModel, ThroughPerm(Perm)) || !UnseenFields(Env, Model).empty();
		}
		if (Env->bAsSystem)
		{
			return false;
		}
		const FAccessPlan& Plan = PlanOf(Env);
		return (Plan.Everywhere->HasRecordRules[Model->Abi.index] & Perm) || DiffersByCompany(Plan, Model, Perm);
	}

	namespace
	{
		// Whether the user may work in the company.
		bool MayWorkInCompany(const FAccessPlan& Plan, st_id Company)
		{
			return std::find(Plan.Companies.begin(), Plan.Companies.end(), Company) != Plan.Companies.end();
		}

		// What is said of a company that is not the user's, whether or not there is such a company.
		std::string NotYourCompanyMessage(st_id Company)
		{
			return "company " + std::to_string(Company) + " is not one of the companies you work in";
		}
	} // namespace

	st_id UserCompany(FEnv* Env, const FAccessPlan& Plan)
	{
		const std::optional<st_id> Given = CompanyGiven(Env);
		if (!Given)
		{
			return Env->Working.empty() ? Plan.Company : Env->Working.front();
		}
		if (*Given && !MayWorkInCompany(Plan, *Given))
		{
			throw FAccessError(NotYourCompanyMessage(*Given));
		}
		return *Given;
	}

	std::optional<st_id> CompanyGiven(FEnv* Env)
	{
		static const st_name Key = MakePermanentName("company_id");
		const FVal* const Set = Env->ContextValue(Key);
		if (!Set)
		{
			return std::nullopt;
		}
		return Set->Type == ST_INT || Set->Type == ST_REF ? Set->IntValue : 0;
	}

	void CheckCompanies(FEnv* Env, FCache* Cache, st_rs Records, const std::vector<uint32_t>* Slots)
	{
		const FModelClass* Model = Cache->ModelClass;
		std::vector<const FField*> Marked;
		for (const FField& Field : Model->Fields)
		{
			if (Field.bCheckCompany && Field.LinkedModel)
			{
				Marked.push_back(&Field);
			}
		}
		const FField* Own = Marked.empty() || Env->bDraft ? nullptr : CompanyField(Model); // a form being filled in is checked when it is saved
		const auto bWritten = [&](const FField* Field)
		{ return !Slots || std::find(Slots->begin(), Slots->end(), Field->Slot) != Slots->end(); };
		if (!Own || (!bWritten(Own) && std::none_of(Marked.begin(), Marked.end(), bWritten)))
		{
			return; // no link is held to companies here, or none of what was written bears on it
		}
		// speed: one look at each linked record's companies per record saved; they are in the
		// cache after the first, but a batch of new records could ask for them in one go.
		for (uint32_t Index = 0; Index < Records.n; ++Index)
		{
			// Read as the system: the question is what the records are, not what the user may see of them.
			const FRecordset Record(&Env->SudoAbi, st_rs{Records.cache, Records.rows + Index, 1, 0});
			const std::vector<st_id> Mine = Record.Related(NameToText(Own->Name)).Ids();
			for (const FField* Field : Marked)
			{
				const FField* Theirs = CompanyField(Field->LinkedModel);
				const FRecordset Linked = Theirs ? Record.Related(NameToText(Field->Name)) : FRecordset();
				for (uint32_t At = 0; Theirs && At < Linked.Num(); ++At)
				{
					const std::vector<st_id> Shared = Linked[At].Related(NameToText(Theirs->Name)).Ids();
					const bool bEveryOne = !Mine.empty() && std::all_of(Mine.begin(), Mine.end(), [&](st_id Company) { // what a company shares, its branches have too
						const std::vector<st_id> Upwards = WithParents(Env, {Company});
						return std::find_first_of(Shared.begin(), Shared.end(), Upwards.begin(), Upwards.end()) != Shared.end();
					});
					if (!Shared.empty() && !bEveryOne)
					{ // the other record's companies are not named: the user may know nothing of them
						throw FError(FLocText::Format(NSLOCTEXT("Access", "NotShared", "{0}: '{1}' is not shared with every company this record belongs to"), DeclaredText(Model, "field." + NameToText(Field->Name), Field->Label), std::string(Base::DisplayName(Linked[At]))));
					}
				}
			}
		}
	}

	namespace
	{
		// With multi-company switched off everyone works in the company they start in, whatever
		// else is theirs: the other companies are not there (the owner, 2026-12-11).
		bool OneCompany(FEnv* Env, const FAccessPlan& Plan)
		{
			return !Env->bAsSystem && Plan.Company != 0 && SwitchFor(Env, "base.group_multi_company") == std::optional<bool>(false); // untested (without "!Env->bAsSystem"; without "Plan.Company != 0"): nobody asks it under sudo, and who has no company may work in none either way
		}
	} // namespace

	void WorkIn(FEnv* Env, const std::vector<st_id>& Companies, bool bKept)
	{
		const FAccessPlan& Plan = PlanOf(Env);
		const bool bOne = OneCompany(Env, Plan);
		std::vector<st_id> Chosen;
		for (const st_id Id : Companies)
		{
			if (bOne ? Id != Plan.Company : !MayWorkInCompany(Plan, Id))
			{
				if (!bKept)
				{
					throw FAccessError(NotYourCompanyMessage(Id));
				}
			}
			else if (std::find(Chosen.begin(), Chosen.end(), Id) == Chosen.end())
			{
				Chosen.push_back(Id);
			}
		}
		if (bKept && Chosen.empty() && Plan.Company)
		{
			Chosen.push_back(Plan.Company);
		}
		Env->SetWorking(std::move(Chosen));
	}

	std::vector<st_id> WorkingIn(FEnv* Env)
	{
		const FAccessPlan& Plan = PlanOf(Env);
		return !Env->Working.empty() ? Env->Working : OneCompany(Env, Plan) ? std::vector<st_id>{Plan.Company}
		                                                                    : Plan.Companies;
	}

	// The rules for a model whose records each belong to one of another model, through `Mine`.
	static std::vector<FStoreTerm> ThroughTerms(FEnv* Env, const FModelClass* Model, const FField& Mine, uint32_t Perm)
	{
		std::vector<FStoreTerm> Out;
		if (HasRecordRules(Env, Mine.LinkedModel, ThroughPerm(Perm))) // untested (always so): without rules the condition holds for every record, and only takes longer
		{                                                             // "the record it belongs to passes that model's rules"
			FStoreTerm Term;
			Term.Link = std::make_shared<FStoreLink>();
			Term.Link->Kind = FStoreLink::Parent; // untested: it is so from the start
			Term.Link->Table = Mine.LinkedModel->Table;
			Term.Link->Column = Mine.Column;
			Term.Link->Terms = RuleTerms(Env, Mine.LinkedModel, ThroughPerm(Perm));
			Out.push_back(std::move(Term));
		}
		// speed: the fields are gone through at every search of such records; the answer could be kept with the user's plan.
		for (const std::string& Unseen : UnseenFields(Env, Model))
		{ // "and it is about no field this user may not see" (one about no field at all passes)
			FStoreTerm Term;
			Term.Column = Model->Fields[static_cast<size_t>(Model->Find(Model->AboutField))].Column;
			Term.OperatorCode = ST_NE;
			Term.Value = FVal::OfStr(Unseen);
			Out.push_back(std::move(Term));
		}
		return Out;
	}

	// Several conditions as one: all hold.
	static FStoreTerm Together(std::vector<FStoreTerm> Parts)
	{
		FStoreTerm Out;
		Out.Group = FStoreTerm::All;
		Out.Parts = std::move(Parts);
		return Out;
	}

	std::vector<FStoreTerm> TermsOfRights(FEnv* Env, FModelClass* Model, uint32_t Perm, const FRights& Rights)
	{
		FStoreTerm Allowing, Forbidding;
		Allowing.Group = Forbidding.Group = FStoreTerm::Any;
		for (const FRights::FRule& Rule : Rights.Rules[Model->Abi.index])
		{
			if ((Rule.Perms & Perm) && Rule.How != FRights::FRule::Global)
			{
				(Rule.How == FRights::FRule::Allow ? Allowing : Forbidding).Parts.push_back(Together(RuleAsConditions(Env, PlanOf(Env), Model, Rule)));
			}
		}
		std::vector<FStoreTerm> Out;
		if (!Allowing.Parts.empty())
		{ // Odoo's: with any rule switched on for the user's roles, a record must meet one of them
			Out.push_back(std::move(Allowing));
		}
		// untested (always so): "not one of none" holds for every record
		if (!Forbidding.Parts.empty())
		{
			FStoreTerm None;
			None.Group = FStoreTerm::Not;
			None.Parts.push_back(std::move(Forbidding));
			Out.push_back(std::move(None));
		}
		return Out;
	}

	std::vector<FStoreTerm> RuleTerms(FEnv* Env, FModelClass* Model, uint32_t Perm)
	{
		std::vector<FStoreTerm> Out;
		if (!HasRecordRules(Env, Model, Perm)) // untested (never so): what follows then finds no rule, and only takes longer
		{
			return Out;
		}
		if (const FField* Mine = Model->ThroughLink())
		{
			return ThroughTerms(Env, Model, *Mine, Perm);
		}
		const FAccessPlan& Plan = PlanOf(Env);
		for (const FRights::FRule& Rule : Plan.Everywhere->Rules[Model->Abi.index])
		{
			if ((Rule.Perms & Perm) && Rule.How == FRights::FRule::Global)
			{
				Out.push_back(Together(RuleAsConditions(Env, Plan, Model, Rule)));
			}
		}
		std::vector<FStoreTerm> OfRoles = DiffersByCompany(Plan, Model, Perm) ? TermsByCompany(Env, Model, Perm) : TermsOfRights(Env, Model, Perm, *Plan.Everywhere);
		Out.insert(Out.end(), std::make_move_iterator(OfRoles.begin()), std::make_move_iterator(OfRoles.end()));
		return Out;
	}

	std::string OutOfReach(const FModelClass* Model, uint32_t Perm, const std::vector<st_id>& Ids)
	{
		if (Perm == ST_PERM_CREATE)
		{
			return "you may not create this " + Model->Description + " record: the record rules of your roles leave it out (" + Model->NameText + ")";
		}
		std::string List;
		for (size_t Index = 0; Index < Ids.size() && Index < 5; ++Index)
		{
			List += (Index ? ", " : "") + std::to_string(Ids[Index]);
		}
		const bool bOne = Ids.size() == 1;
		const char* What = Perm == ST_PERM_WRITE ? "change" : (Perm == ST_PERM_UNLINK ? "delete" : "read");
		return std::string(bOne ? "record " : "records ") + Model->NameText + "(" + List + (Ids.size() > 5 ? ", ..." : "") + ")" + (bOne ? " does" : " do") + " not exist, or you may not " + What +
		       (bOne ? " it" : " them");
	}

	// Throws an FAccessError unless every one of these records is there and meets the conditions.
	static void RequireMeeting(FEnv* Env, FModelClass* Model, uint32_t Perm, const std::vector<st_id>& Ids, std::vector<FStoreTerm> Terms)
	{
		FStoreTerm Among;
		Among.Column = "id";
		Among.OperatorCode = ST_IN;
		Among.Ids = Ids;
		std::sort(Among.Ids.begin(), Among.Ids.end());
		Among.Ids.erase(std::unique(Among.Ids.begin(), Among.Ids.end()), Among.Ids.end());
		const std::vector<st_id> Wanted = Among.Ids;
		Terms.push_back(std::move(Among));
		Flush(Env); // a rule may read a stored computed value
		// access: this is the check: the rules, asked of storage for exactly these records
		std::vector<st_id> Found = Env->Store().Search(Model->Table, Terms, FStorePage{});
		if (Found.size() < Wanted.size())
		{
			std::sort(Found.begin(), Found.end());
			std::vector<st_id> Missing;
			std::set_difference(Wanted.begin(), Wanted.end(), Found.begin(), Found.end(), std::back_inserter(Missing));
			throw FAccessError(OutOfReach(Model, Perm, Missing));
		}
	}

	// The name of a company is its contact's, and a user's name and address are theirs: an AI agent, which may touch neither
	// companies nor users, does not change them by way of the contact either.
	static void RequireNobodysContact(FEnv* Env, const FModelClass* Model, uint32_t Perm, const std::vector<st_id>& Ids)
	{
		if (Env->bAsSystem || !Env->Who.Agent || !(Perm & (ST_PERM_WRITE | ST_PERM_UNLINK)) || Model->NameText != "res.partner")
		{
			return;
		}
		const Strata::FEnv SystemEnv(&Env->SudoAbi);
		for (const char* Whose : {"res.company", "res.users"})
		{
			if (Base::SearchCount(SystemEnv[Whose], FDomain{{"partner_id", ST_IN, FValue::Ids(Ids)}}.WithArchived()) > 0)
			{
				throw FAccessError("the contact of a company or of a user is not changed by an AI agent");
			}
		}
	}

	void RequireRows(FEnv* Env, FModelClass* Model, uint32_t Perm, const std::vector<st_id>& Ids)
	{
		RequireNobodysContact(Env, Model, Perm, Ids);
		if (!Ids.empty() && HasRecordRules(Env, Model, Perm))
		{
			RequireMeeting(Env, Model, Perm, Ids, RuleTerms(Env, Model, Perm));
		}
	}

	bool HasCompanyRights(FEnv* Env, const FModelClass* Model, uint32_t Perm)
	{
		return !Env->bAsSystem && !Model->ThroughLink() && DiffersByCompany(PlanOf(Env), Model, Perm);
	}

	void RequireCompanyRights(FEnv* Env, FModelClass* Model, uint32_t Perm, const std::vector<st_id>& Ids)
	{
		RequireMeeting(Env, Model, Perm, Ids, TermsByCompany(Env, Model, Perm, false));
	}

	void RequireSystemForRoot(const st_env* Env)
	{
		if (!IsSuperuser(Env))
		{
			throw FError("the system user (base.user_root) is changed by the system only");
		}
	}

	void RequireAdministrator(const Strata::FEnv& Env)
	{
		if (IsSuperuser(Env.Raw()))
		{
			return;
		}
		const Strata::FEnv SystemEnv = Env.Sudo();
		const std::vector<st_id> Roles = WithBuiltOn(SystemEnv, {SystemEnv.Ref("base.group_system").Id()});
		if (Base::Search(SystemEnv["res.users"], FDomain{{"group_ids", ST_IN, FValue::Ids(Roles)}}.Limit(1)).IsEmpty())
		{
			throw FError(NSLOCTEXT("Base", "KeepAnAdministrator", "This would leave nobody to administer the database. At least one active user must hold the Settings role."));
		}
	}

	namespace
	{
		// What a role may do, as the Settings screen shows it (res.groups' access_summary): for each
		// model what the role and the roles it is built on allow, less what they forbid, and the record
		// rules switched on for it. It is the working-out a user's access is built from (RoleRights),
		// for this role alone; what holds for everyone whatever their roles is not a role's and is left out.
		std::string RoleSummary(const Strata::FEnv& SystemEnv, st_id Role)
		{
			std::map<st_id, FRoleRights> Memo;
			std::set<st_id> Busy;
			const FRoleRights Rights = RoleRights(SystemEnv, Role, Memo, Busy);
			struct FLine
			{
				uint8_t Allow = 0, Forbid = 0;
			};
			std::map<st_id, FLine> Lines;
			std::set<std::tuple<std::string, bool, std::string>> RuleLines; // by model, the allowing ones first, then by sentence
			for (const auto& [Items, bForbid] : {std::pair{&Rights.Allow, false}, std::pair{&Rights.Forbid, true}})
			{
				for (const FItem& Item : *Items)
				{
					if (!Item.Operation)
					{
						const FRecordset Rule = SystemEnv["ir.rule"].Browse({Item.Target}).Exists();
						if (!Rule.IsEmpty())
						{
							RuleLines.insert({std::string(Rule.Related("model_id").Get("name").AsStr()), bForbid, RuleSentence(Owner(SystemEnv.Raw()), Item.Target)});
						}
						continue;
					}
					for (uint32_t Which = 0; Which < 4; ++Which)
					{
						if (Operations[Which].second == Item.Operation)
						{
							(bForbid ? Lines[Item.Target].Forbid : Lines[Item.Target].Allow) |= static_cast<uint8_t>(1u << Which);
						}
					}
				}
			}
			std::map<std::pair<std::string, std::string>, nlohmann::ordered_json> ByName; // in the order of the models' names
			for (const auto& [ModelRow, Line] : Lines)
			{
				const FRecordset Model = SystemEnv["ir.model"].Browse({ModelRow}).Exists();
				if (Model.IsEmpty())
				{
					continue;
				}
				const std::string Technical(Model.Get("model").AsStr()), Label(Model.Get("name").AsStr());
				nlohmann::ordered_json One = {{"model", Technical}, {"name", Label}};
				nlohmann::ordered_json Never = nlohmann::ordered_json::array();
				for (uint32_t Which = 0; Which < 4; ++Which)
				{
					const uint8_t Bit = static_cast<uint8_t>(1u << Which);
					One[Operations[Which].second] = (Line.Allow & Bit) != 0 && (Line.Forbid & Bit) == 0;
					if (Line.Forbid & Bit)
					{
						Never.push_back(Operations[Which].second);
					}
				}
				One["never"] = std::move(Never);
				ByName[{Label, Technical}] = std::move(One);
			}
			nlohmann::ordered_json Rules = nlohmann::ordered_json::array();
			for (const auto& [Model, bForbid, Sentence] : RuleLines)
			{
				Rules.push_back({{"model", Model}, {"text", Sentence}, {"forbid", bForbid}});
			}
			nlohmann::ordered_json Models = nlohmann::ordered_json::array();
			for (auto& [Key, One] : ByName)
			{
				Models.push_back(std::move(One));
			}
			// An administrator also has every model no role is given anything on.
			const FRecordset Settings = SystemEnv.Ref("base.group_system", false);
			std::vector<st_id> Held = BasesOf(SystemEnv, Role);
			Held.push_back(Role);
			const bool bRest = !Settings.IsEmpty() && std::find(Held.begin(), Held.end(), Settings.Id()) != Held.end();
			return nlohmann::ordered_json{{"models", std::move(Models)}, {"rules", std::move(Rules)}, {"rest", bRest}}.dump();
		}
	} // namespace

	namespace
	{
		// res.groups: what a role is checked for when it is saved or deleted, and what it may do, to show.
		void DefineRoleMethods(FAppDef& App)
		{
			FModelBuilder(ModelDefOf(App, "res.groups"))
				.Method(ComputeAccessSummary, [](TCall<void()>& Self)
			{
				const Strata::FEnv SystemEnv = Self.Env().Sudo();
				for (uint32_t Index = 0; Index < Self.Num(); ++Index)
				{
					Self[Index].Set("access_summary", FValue(RoleSummary(SystemEnv, Self.Id(Index))));
				}
			}).Method(CheckRoles, [](TCall<void()>& Self)
			{ CheckSaved(Self.Env(), Self.Ids()); })
				.Constrains("_check_role", {"rule_groups", "forbid_rule_ids", "remove_rule_ids"})
				// A new base reaches every role built on this one too: each is checked against its bases as they are now.
				// (A forbid added to the role itself is not checked against them: the forbid wins over their allows.)
				.Method(CheckBases, [](TCall<void()>& Self)
			{
				CheckSaved(Self.Env(), WithBuiltOn(Self.Env(), Self.Ids()));
				RequireLimitsAllowed(Self.Env().Sudo());
			}).Constrains("_check_implied_ids", {"implied_ids"})
				.Method(CheckBuiltOnThis, [](TCall<void()>& Self)
			{
				CheckSaved(Self.Env(), WithBuiltOn(Self.Env(), Self.Related("implied_by_ids").Ids()));
				RequireLimitsAllowed(Self.Env().Sudo());
			}).Constrains("_check_implied_by_ids", {"implied_by_ids"})
				.Method(CheckAdministrator, [](TCall<void()>& Self)
			{ RequireAdministrator(Self.Env()); })
				.Constrains("_check_administrator", {"user_ids", "implied_ids"})
				.Method(Base::Create, [](TCall<FRecordset(FVals)>& Self, FVals Vals)
			{ return SaveRoles(Self.Browse(nullptr, 0), Vals, [&]
			  { return Self.Super(Vals); }); })
				.Method(Base::Write, [](TCall<bool(FVals)>& Self, FVals Vals)
			{
				RequireOwnRoles(Self, OnlyPeople(Vals));
				bool bDone = false;
				SaveRoles(Self, Vals, [&]
				{
					bDone = Self.Super(Vals);
					return FRecordset(Self);
				});
				return bDone;
			}).Method(Base::Unlink, [](TCall<bool()>& Self)
			{
				RequireOwnRoles(Self, false);
				RequireAppBasesKept(Self.Related("implied_by_ids"));
				KeepRootRoles(Self);
				const Strata::FEnv Env = Self.Env();
				const bool bDone = Self.Super();
				RequireAdministrator(Env);
				return bDone;
			});
		}

		// The models only the system writes (SystemKept).
		void DefineSystemKept(FAppDef& App)
		{
			for (const auto& [Model, Why] : SystemKept)
			{
				FModelBuilder(ModelDefOf(App, Model))
					.Method(Base::Create, [](TCall<FRecordset(FVals)>& Self, FVals Vals)
				{
					RequireSystemKept(Self);
					return Self.Super(Vals);
				}).Method(Base::Write, [](TCall<bool(FVals)>& Self, FVals Vals)
				{
					RequireSystemKept(Self);
					return Self.Super(Vals);
				}).Method(Base::Unlink, [](TCall<bool()>& Self)
				{
					RequireSystemKept(Self);
					return Self.Super();
				});
			}
		}

		// The limits of roles to companies are asked again whenever what they rest on changes.
		void DefineLimitMethods(FAppDef& App)
		{
			FModelBuilder(ModelDefOf(App, "res.groups.limit")).Method(CheckLimits, [](TCall<void()>& Self)
			{
				for (uint32_t Index = 0; Index < Self.Num(); ++Index)
				{
					RequireLimitMeans(Self[Index]);
				}
				RequireLimitsAllowed(Self.Env().Sudo());
			}).Constrains("_check_limits", {"user_id", "group_id", "company_ids"});
			for (const auto& [Model, Roles] : {std::pair("res.users", "group_ids"), std::pair("res.groups", "user_ids")})
			{
				FModelBuilder(ModelDefOf(App, Model)).Method(CheckLimits, [](TCall<void()>& Self)
				{ RequireLimitsAllowed(Self.Env().Sudo()); })
					.Constrains("_check_limits", {Roles});
			}
		}
	} // namespace

	void DefineAccessMethods(FAppDef& App)
	{
		DefineRoleMethods(App);
		FModelBuilder(ModelDefOf(App, "ir.model.data"))
			.Method(Base::Create, [](TCall<FRecordset(FVals)>& Self, FVals Vals)
		{ return SaveChecked(Self, [&]
		  { return Self.Super(Vals); }, RequireNotAppIds); })
			.Method(Base::Write, [](TCall<bool(FVals)>& Self, FVals Vals)
		{ return WriteChecked(Self, Vals, RequireNotAppIds); })
			.Method(Base::Unlink, [](TCall<bool()>& Self)
		{
			RequireNotAppIds(Self);
			return Self.Super();
		});

		FModelBuilder(ModelDefOf(App, "ir.model.access"))
			.Method(CheckAccessRows, [](TCall<void()>& Self)
		{
			CheckSaved(Self.Env(), LinkedIds(Self, "group_id"));
			RequireLimitsAllowed(Self.Env().Sudo());
		}).Constrains("_check_access_rows", {"group_id", "model_id", "mode", "perm_read", "perm_write", "perm_create", "perm_unlink", "active"})
			.Method(Base::Create, [](TCall<FRecordset(FVals)>& Self, FVals Vals)
		{ return SaveChecked(Self, [&]
		  { return Self.Super(Vals); }, RequireOwnRows); })
			.Method(Base::Write, [](TCall<bool(FVals)>& Self, FVals Vals)
		{ return WriteChecked(Self, Vals, RequireOwnRows); })
			.Method(Base::Unlink, [](TCall<bool()>& Self)
		{
			RequireOwnRows(Self);
			return Self.Super();
		});

		FModelBuilder(ModelDefOf(App, "ir.rule"))
			.Method(CheckRuleRoles, [](TCall<void()>& Self)
		{
			std::vector<st_id> Roles;
			for (uint32_t Index = 0; Index < Self.Num(); ++Index)
			{
				for (const st_id Role : Self[Index].Related("groups").Ids())
				{
					Roles.push_back(Role);
				}
			}
			CheckSaved(Self.Env(), Roles);
		}).Constrains("_check_rule_roles", {"groups"});
		DefineSystemKept(App);
		DefineLimitMethods(App);
		// res.users: after a change of who is active or of someone's roles, an administrator is left.
		FModelBuilder(ModelDefOf(App, "res.users")).Method(CheckAdministrator, [](TCall<void()>& Self)
		{ RequireAdministrator(Self.Env()); })
			.Constrains("_check_administrator", {"active", "group_ids"});
	}

} // namespace Strata::Core
