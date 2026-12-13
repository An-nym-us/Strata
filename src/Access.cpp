// Roles and what they may do. The checks a role goes through when it is saved (it is
// not built on itself, it does not allow and remove the same thing, it does not undo a
// forbid of a role it is built on); who may change the roles, access rows, record rules
// and external ids that apps ship, the rows Strata keeps of models and apps, and the
// roles the system user holds. Then what a user may do: the roles they hold (has_group),
// the rights those give on a model with allow, remove and forbid (check_access), the
// sentence of a record rule in the reader's language, and a rule's conditions written as
// Odoo's domain_force text.
#include "Core.h"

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
		TMethod<void()> CheckAdministrator{"_check_administrator"};      // res.users, res.groups: somebody is left who administers

		// One thing a role can allow, remove or forbid: an operation on a model (by its
		// ir.model id), or a record rule (Operation 0, by its ir.rule id).
		struct FItem
		{
			st_id Target = 0;
			const char* Operation = nullptr;
			auto operator<=>(const FItem&) const = default;
		};

		constexpr std::pair<const char*, const char*> Operations[] = {{"perm_read", "read"}, {"perm_write", "write"}, {"perm_create", "create"}, {"perm_unlink", "unlink"}};

		// The access rows in force: an archived row gives and takes nothing (Odoo reads only active
		// ones), also when the context asks searches for archived records (active_test false).
		const FDomain& InForce()
		{
			static const FDomain Active{{"active", ST_EQ, true}};
			return Active;
		}

		// What one role says itself, by mode ("allow", "remove", "forbid").
		std::map<std::string, std::set<FItem>> OwnItems(const Strata::FEnv& Env, st_id Role)
		{
			std::map<std::string, std::set<FItem>> Out;
			const FRecordset Rows = Base::Search(Env["ir.model.access"], FDomain::All({InForce(), FDomain{{"group_id", ST_EQ, FValue::Ref(Role)}}}));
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

		// Refuses any of these roles that would be built on itself, that allows and removes one
		// thing, or that allows or removes what a role it is built on forbids. A forbid of the role
		// itself next to its own allow is let be: the forbid wins anyway.
		void CheckSaved(const Strata::FEnv& Env, const std::vector<st_id>& Roles)
		{
			for (const st_id Role : Roles)
			{
				const std::vector<st_id> Bases = BasesOf(Env, Role);
				std::map<std::string, std::set<FItem>> Own = OwnItems(Env, Role);
				for (const FItem& Item : Own["allow"])
				{
					if (Own["remove"].count(Item))
					{
						throw FError("role " + RoleName(Env, Role) + " both allows and removes " + ItemText(Env, Item) + "; keep one of the two");
					}
				}
				for (const st_id Base : Bases)
				{
					const std::set<FItem> Forbidden = OwnItems(Env, Base)["forbid"];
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
				for (const st_id Above : Env["res.groups"].Browse({Found[At]}).Related("implied_by_ids").Ids())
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
			const std::vector<const FAppDef*>& Apps = HostEnv(Records)->Reg->Apps;
			return std::any_of(Apps.begin(), Apps.end(), [&](const FAppDef* App)
			{ return App->Name == Module; });
		}

		// The installed app whose files or code made this record (its external id's module), or "".
		// Only the system writes those ids (RequireNotAppIds), so this cannot be faked from outside.
		std::string OwnerApp(const FRecordset& Record)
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
		// any way but its users, or its access rows at all: the app's files say what such a
		// role may do, and say it again at every upgrade. A role built on it is the way to change that.
		void RequireOwnRoles(const FRecordset& Roles, bool bOnlyUsers)
		{
			if (IsSuperuser(Roles.RawEnv()) || bOnlyUsers)
			{
				return;
			}
			for (uint32_t Index = 0; Index < Roles.Num(); ++Index)
			{
				const std::string App = OwnerApp(Roles[Index]);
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
				const std::string App = OwnerApp(Rows[Index]);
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
				const std::string App = OwnerApp(Changed[Index]);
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

		// What one role allows and forbids, with the roles it is built on:
		//   Allow = (what its bases allow) - what it removes itself + what it allows itself
		//   Forbid = what its bases forbid + what it forbids itself (never taken away)
		// so a remove holds for the role and those built on it, and a forbid for every role built on it.
		struct FRoleRights
		{
			std::set<FItem> Allow, Forbid;
		};
		const FRoleRights& RoleRights(const Strata::FEnv& Su, st_id Role, std::map<st_id, FRoleRights>& Memo, std::set<st_id>& Busy)
		{
			if (const auto Known = Memo.find(Role); Known != Memo.end())
			{
				return Known->second;
			}
			if (!Busy.insert(Role).second)
			{
				throw FError("role " + RoleName(Su, Role) + " is built on itself");
			}
			FRoleRights Out;
			for (const st_id Base : Su["res.groups"].Browse({Role}).Related("implied_ids").Ids())
			{
				const FRoleRights& Got = RoleRights(Su, Base, Memo, Busy);
				Out.Allow.insert(Got.Allow.begin(), Got.Allow.end());
				Out.Forbid.insert(Got.Forbid.begin(), Got.Forbid.end());
			}
			std::map<std::string, std::set<FItem>> Own = OwnItems(Su, Role);
			for (const FItem& Item : Own["remove"])
			{
				Out.Allow.erase(Item);
			}
			Out.Allow.insert(Own["allow"].begin(), Own["allow"].end());
			Out.Forbid.insert(Own["forbid"].begin(), Own["forbid"].end());
			Busy.erase(Role);
			return Memo[Role] = std::move(Out);
		}

		// The roles a user holds as stored (group_ids), each with every role it is built on: what
		// membership means for has_group. A remove does not take membership away.
		std::set<st_id> MemberOf(const Strata::FEnv& Su, st_id Uid)
		{
			std::set<st_id> Roles;
			if (Uid <= 0)
			{
				return Roles;
			}
			for (const st_id Held : Su["res.users"].Browse({Uid}).Related("group_ids").Ids())
			{
				Roles.insert(Held);
				for (const st_id Base : BasesOf(Su, Held))
				{
					Roles.insert(Base);
				}
			}
			return Roles;
		}

		// Whether a write names only the role's users.
		bool OnlyUsers(const FVals& Vals)
		{
			const auto* Given = reinterpret_cast<const FValsObj*>(Vals.Raw());
			return Given && std::all_of(Given->Items.begin(), Given->Items.end(), [](const auto& Item)
			{ return NameToText(Item.first) == "user_ids"; });
		}
	} // namespace

	bool RoleOnlyAdds(const Strata::FEnv& Su, st_id Role)
	{
		std::vector<st_id> All = BasesOf(Su, Role);
		All.push_back(Role);
		const FDomain Taking = FDomain{{"share", ST_EQ, true}} || FDomain{{"forbid_rule_ids", ST_NE, FValue()}} || FDomain{{"remove_rule_ids", ST_NE, FValue()}};
		const bool bRows = !Base::Search(Su["ir.model.access"], FDomain{{"group_id", ST_IN, FValue::Ids(All)}, {"mode", ST_NE, "allow"}}).IsEmpty();
		return !bRows && Base::Search(Su["res.groups"], FDomain{{"id", ST_IN, FValue::Ids(All)}} && Taking).IsEmpty();
	}

	std::string RuleSentence(FEnv* Env, st_id Rule)
	{
		const Strata::FEnv Su(&Env->SudoAbi);
		const FRecordset Row = Su["ir.rule"].Browse({Rule}).Exists();
		std::string Stored = Row.IsEmpty() ? std::string() : std::string(Row.Get("name").AsStr());
		const FRecordset Id = Base::Search(Su["ir.model.data"], FDomain{{"model", ST_EQ, "ir.rule"}, {"res_id", ST_EQ, static_cast<int64_t>(Rule)}});
		if (Id.IsEmpty() || GLang.empty())
		{
			return Stored;
		}
		const std::string App(Id[0].Get("module").AsStr()), Key(Id[0].Get("name").AsStr());
		for (const FAppDef* Def : Env->Reg->Apps)
		{
			if (Def->Name != App)
			{
				continue;
			}
			for (const FModelDef& Model : Def->Models)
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

	namespace
	{
		// Odoo's groups list read against the roles someone holds: "a,b,!c" lets through whoever
		// holds a or b and does not hold c, and "!c" alone everyone but c's holders. A role no
		// installed app has is held by nobody, and an empty list lets nobody through.
		bool PassesRoles(const Strata::FEnv& Su, const std::set<st_id>& Held, const std::vector<std::string>& Named)
		{
			bool bAsksForOne = false;
			bool bHoldsOne = false;
			for (const std::string& Entry : Named)
			{
				const bool bNot = Entry.front() == '!';
				const std::string Name = Entry.substr(bNot ? 1 : 0);
				const std::optional<bool> bSwitch = SwitchFor(Owner(Su.Raw()), Name);
				const FRecordset Role = bSwitch ? FRecordset() : Su.Ref(Name, false);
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
	} // namespace

	bool HoldsAny(FEnv* Env, const std::vector<st_id>& Roles)
	{
		if (Env->bSu)
		{
			return true;
		}
		const std::set<st_id>& Held = PlanOf(Env).Roles;
		return std::any_of(Roles.begin(), Roles.end(), [&](st_id Role)
		{ return Held.count(Role) > 0; });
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

	bool Allowed(FEnv* Env, const FModelClass* Model, uint32_t Perm)
	{
		if (Env->bSu)
		{
			return true;
		}
		if (Model->bByCode)
		{
			Perm &= ST_PERM_READ; // the rest is for code, under sudo
		}
		if (const FField* Link = Model->ThroughLink())
		{
			return Allowed(Env, Link->Co, ThroughPerm(Perm));
		}
		const FAccessPlan& Plan = PlanOf(Env);
		return (Plan.Allow[Model->Abi.index] & ~Plan.Forbid[Model->Abi.index] & Perm) != 0;
	}

	bool HoldsNamed(FEnv* Env, const std::vector<std::string>& Roles)
	{
		if (Env->bSu)
		{
			return true;
		}
		return PassesRoles(Strata::FEnv(&Env->SudoAbi), PlanOf(Env).Roles, Roles);
	}

	bool KnowsModel(FEnv* Env, const FModelClass* Model)
	{
		return Allowed(Env, Model, ST_PERM_ALL);
	}

	bool FieldShown(FEnv* Env, const FModelClass* Model, const FField& Field)
	{
		if (Env->bSu)
		{
			return true;
		}
		if (Field.Flags & ST_FF_SECRET)
		{
			return false;
		}
		if (IsMany(Field.Type) && Field.Co && !Allowed(Env, Field.Co, ST_PERM_READ))
		{
			return false; // a list of records the user may read none of: there is nothing in it for them
		}
		if (Field.Groups.empty())
		{
			return true;
		}
		const std::vector<uint8_t>& Hidden = PlanOf(Env).Hidden[Model->Abi.index];
		return Field.Slot >= Hidden.size() || !Hidden[Field.Slot];
	}

	bool HasGroup(FEnv* Env, std::string_view Xmlid)
	{
		if (const std::optional<bool> bSwitch = SwitchFor(Env, std::string(Xmlid)))
		{
			return *bSwitch;
		}
		// speed: walks the user's roles through the cache at every call; the plan could hold the set.
		const Strata::FEnv Su(&Env->SudoAbi);
		const FRecordset Role = Su.Ref(Xmlid, false);
		return !Role.IsEmpty() && Role.Model() == "res.groups" && MemberOf(Su, Env->Who.Uid).count(Role.Id());
	}

	namespace
	{
		// Works a user's access out from the tables, under sudo: their own row, what their roles
		// allow and forbid, the access rows that hold for everyone, and the rules that hold for them.
		// A user that is gone or archived is allowed nothing.
		std::shared_ptr<FAccessPlan> BuildPlan(FEnv* Env)
		{
			// speed: about fifteen searches, and more per role held, each time an access table changes
			// and for each user; one pass over the few tables for all users at once would do.
			const Strata::FEnv Su(&Env->SudoAbi);
			auto Plan = std::make_shared<FAccessPlan>();
			const size_t Count = Env->Reg->Models.size();
			Plan->Reg = Env->Reg.get();
			Plan->Allow.assign(Count, 0);
			Plan->Forbid.assign(Count, 0);
			Plan->Ruled.assign(Count, 0);
			Plan->Rules.resize(Count);
			Plan->Hidden.resize(Count);
			const st_id Uid = Env->Who.Uid;
			const FRecordset User = Uid > 0 ? Su["res.users"].Browse({Uid}).Exists() : Su["res.users"];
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

			// The place in the registry of each model the tables name by its ir.model row.
			std::map<st_id, uint32_t> IndexOf;
			const FRecordset Models = Base::Search(Su["ir.model"], FDomain());
			for (uint32_t Index = 0; Index < Models.Num(); ++Index)
			{
				if (const FModelClass* Model = Env->Reg->Get(MakePermanentName(Models[Index].Get("model").AsStr())))
				{
					IndexOf[Models.Id(Index)] = Model->Abi.index;
				}
			}
			const auto BitsOf = [](const FRecordset& Row)
			{
				uint8_t Bits = 0;
				for (uint32_t Which = 0; Which < 4; ++Which)
				{
					Bits |= Row.Get(Operations[Which].first).AsBool() ? static_cast<uint8_t>(1u << Which) : uint8_t(0);
				}
				return Bits;
			};

			std::map<st_id, FRoleRights> Memo;
			std::set<st_id> Busy;
			std::set<FItem> Allowed, Forbidden;
			for (const st_id Held : User.Related("group_ids").Ids())
			{
				const FRoleRights& Rights = RoleRights(Su, Held, Memo, Busy);
				Allowed.insert(Rights.Allow.begin(), Rights.Allow.end());
				Forbidden.insert(Rights.Forbid.begin(), Rights.Forbid.end());
			}
			for (const auto& [Items, Bits] : {std::pair{&Allowed, &Plan->Allow}, std::pair{&Forbidden, &Plan->Forbid}})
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
			const FRecordset Rows = Base::Search(Su["ir.model.access"], InForce());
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
			if (HasGroup(Env, "base.group_system"))
			{
				for (size_t Index = 0; Index < Count; ++Index)
				{
					if (!bHasRows[Index])
					{
						Plan->Allow[Index] = ST_PERM_ALL;
					}
				}
			}

			// The fields kept for some roles: hidden unless the user's roles pass the field's list.
			Plan->Roles = MemberOf(Su, Uid);
			for (const auto& Model : Env->Reg->Models)
			{
				for (const FField& Field : Model->Fields)
				{
					if (Field.Groups.empty())
					{
						continue;
					}
					std::vector<uint8_t>& Hidden = Plan->Hidden[Model->Abi.index];
					Hidden.resize(Model->Fields.size(), 0);
					Hidden[Field.Slot] = PassesRoles(Su, Plan->Roles, Field.Groups) ? 0 : 1;
				}
			}

			// The rules: each ir.rule row with what its app declared under the row's external id.
			std::map<std::string, std::pair<const FModelClass*, const FRecordRuleDef*>> Declared;
			for (const auto& Model : Env->Reg->Models)
			{
				for (const FModelClass::FDeclaredRule& Rule : Model->RecordRules)
				{
					Declared[Rule.Id] = {Model.get(), Rule.Def};
				}
			}
			std::map<st_id, std::string> ExternalId;
			const FRecordset Named = Base::Search(Su["ir.model.data"], FDomain{{"model", ST_EQ, "ir.rule"}});
			for (uint32_t Index = 0; Index < Named.Num(); ++Index)
			{
				ExternalId[Named[Index].Get("res_id").AsInt()] = std::string(Named[Index].Get("module").AsStr()) + "." + std::string(Named[Index].Get("name").AsStr());
			}
			const FRecordset Rules = Base::Search(Su["ir.rule"], FDomain());
			for (uint32_t Index = 0; Index < Rules.Num(); ++Index)
			{
				const FRecordset Row = Rules[Index];
				const auto Found = IndexOf.find(Row.Get("model_id").AsInt());
				if (Found == IndexOf.end())
				{
					continue;
				}
				FAccessPlan::FRule Rule;
				Rule.Id = Row.Id();
				Rule.Perms = BitsOf(Row);
				const auto Known = Declared.find(ExternalId[Rule.Id]);
				if (Known != Declared.end() && Known->second.first->Abi.index == Found->second)
				{
					Rule.Def = Known->second.second;
				}
				std::vector<FAccessPlan::FRule::EHow> Ways;
				if (Row.Get("global").AsBool())
				{
					Ways.push_back(FAccessPlan::FRule::Global);
				}
				else
				{
					if (Allowed.count({Rule.Id, nullptr}))
					{
						Ways.push_back(FAccessPlan::FRule::Allow);
					}
					if (Forbidden.count({Rule.Id, nullptr}))
					{
						Ways.push_back(FAccessPlan::FRule::Forbid);
					}
				}
				for (const FAccessPlan::FRule::EHow How : Ways)
				{
					Rule.How = How;
					Plan->Rules[Found->second].push_back(Rule);
					Plan->Ruled[Found->second] |= static_cast<uint8_t>(Rule.Perms);
				}
			}
			return Plan;
		}

		// One rule as conditions for the store, with the user put in where the rule has a stand-in.
		// A rule no installed app declares chooses no record: its conditions cannot be read back.
		std::vector<FStoreTerm> Compiled(FEnv* Env, const FAccessPlan& Plan, FModelClass* Model, const FAccessPlan::FRule& Rule)
		{
			if (!Rule.Def)
			{
				FStoreTerm Never;
				Never.Group = FStoreTerm::Any; // one of no conditions never holds
				return {Never};
			}
			std::vector<FConstraintDef::FCondition> Shaped = Rule.Def->Domain;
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
					if (Condition.Op == ST_PARENT_OF)
					{
						Condition.Ids = WithParents(Env, Condition.Ids);
						Condition.Op = ST_IN;
					}
					continue;
				}
				Condition.Value.IntValue = Which == ST_ENVREF_USER ? Env->Who.Uid : (Which == ST_ENVREF_PARTNER ? Plan.Partner : UserCompany(Env, Plan));
				if (Condition.Value.IntValue <= 0)
				{ // comparing with nothing would choose other records than the rule means
					throw FAccessError("the record rule '" + Rule.Def->Sentence + "' needs your " + (Which == ST_ENVREF_PARTNER ? "contact" : "company") + ", and your user has none");
				}
			}
			const std::vector<st_term> Terms = TermsOf(Shaped);
			return StoreTerms(Model, st_domain{Terms.data(), static_cast<uint32_t>(Terms.size()), 0, 0, 0, nullptr});
		}
	} // namespace

	const FAccessPlan& PlanOf(FEnv* Env)
	{
		FDatabase* Db = Env->Db;
		const uint64_t Gen = Db->AccessGen.load();
		const auto Current = [&](const std::shared_ptr<const FAccessPlan>& Plan)
		{
			return Plan && Plan->Reg == Env->Reg.get() && (Env->bWroteAccess || Plan->Gen == Gen);
		};
		if (Current(Env->Plan))
		{
			return *Env->Plan;
		}
		++Env->SeenEpoch; // what the user may read is being settled anew
		if (!Env->bWroteAccess)
		{
			const std::lock_guard Lock(Db->PlanMu);
			const auto Known = Db->Plans.find(Env->Who.Uid);
			if (Known != Db->Plans.end() && Current(Known->second))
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
		// The tables are read again from storage: what this environment read of them before may be what changed.
		for (auto& Cache : Env->Caches)
		{
			if (Cache && Cache->Cls->bAccessTable)
			{
				for (auto& Column : Cache->States)
				{
					std::fill(Column.begin(), Column.end(), uint8_t(0));
				}
				std::fill(Cache->Gone.begin(), Cache->Gone.end(), uint8_t(0));
			}
		}
		std::shared_ptr<FAccessPlan> Built = BuildPlan(Env);
		Built->Gen = Gen;
		Env->Plan = Built;
		if (!Env->bWroteAccess)
		{
			const std::lock_guard Lock(Db->PlanMu);
			Db->Plans[Env->Who.Uid] = Env->Plan;
		}
		return *Env->Plan;
	}

	// Odoo's rule, with Strata's remove and forbid: the user may do the operation if a role they hold
	// allows it, or an active row with no role does (every user), or nobody is given anything on the
	// model and the user is an administrator (base.group_system); and no role they hold forbids it,
	// which no allow overrides, an administrator's included.
	void RequireRight(FEnv* Env, const FModelClass* Model, uint32_t Perm)
	{
		if (Env->bSu)
		{
			return;
		}
		const int Which = Perm == ST_PERM_READ ? 0 : (Perm == ST_PERM_WRITE ? 1 : (Perm == ST_PERM_CREATE ? 2 : (Perm == ST_PERM_UNLINK ? 3 : -1)));
		if (Which < 0)
		{
			throw FError("an access check names one operation: read, write, create or unlink");
		}
		if (!Allowed(Env, Model, Perm))
		{
			throw FAccessError("you may not " + std::string(Operations[Which].second) + " " + Model->Description + " records (" + Model->NameS + ")");
		}
	}

	namespace
	{
		// Where each record of `Model` is about one field of the record it belongs to
		// (FModelClass::AboutField): the fields of that record this user may not see.
		std::vector<std::string> UnseenFields(FEnv* Env, const FModelClass* Model)
		{
			std::vector<std::string> Out;
			const FField* Link = Model->AboutField && !Env->bSu ? Model->ThroughLink() : nullptr;
			for (size_t Slot = 0; Link && Slot < Link->Co->Fields.size(); ++Slot)
			{
				if (!FieldShown(Env, Link->Co, Link->Co->Fields[Slot]))
				{
					Out.push_back(NameToText(Link->Co->Fields[Slot].Name));
				}
			}
			return Out;
		}
	} // namespace

	bool Ruled(FEnv* Env, const FModelClass* Model, uint32_t Perm)
	{
		if (const FField* Link = Model->ThroughLink())
		{
			// untested (always so): the rules would then be asked for where there are none, which only takes longer
			return Ruled(Env, Link->Co, ThroughPerm(Perm)) || !UnseenFields(Env, Model).empty();
		}
		return !Env->bSu && (PlanOf(Env).Ruled[Model->Abi.index] & Perm);
	}

	namespace
	{
		// Whether the user may work in the company.
		bool IsTheirs(const FAccessPlan& Plan, st_id Company)
		{
			return std::find(Plan.Companies.begin(), Plan.Companies.end(), Company) != Plan.Companies.end();
		}

		// What is said of a company that is not the user's, whether or not there is such a company.
		std::string NotTheirs(st_id Company)
		{
			return "company " + std::to_string(Company) + " is not one of the companies you work in";
		}
	} // namespace

	st_id UserCompany(FEnv* Env, const FAccessPlan& Plan)
	{
		static const st_name Key = MakePermanentName("company_id");
		const FVal* Set = Env->Ctx(Key);
		if (!Set)
		{
			return Env->Working.empty() ? Plan.Company : Env->Working.front();
		}
		const st_id Id = Set->Type == ST_INT || Set->Type == ST_REF ? Set->IntValue : 0;
		if (Id && !IsTheirs(Plan, Id))
		{
			throw FAccessError(NotTheirs(Id));
		}
		return Id;
	}

	namespace
	{
		// The field that says which companies a model's records belong to: company_ids (several)
		// or company_id (one), a link to res.company. Null: its records are every company's.
		const FField* CompanyField(const FModelClass* Model)
		{
			for (const char* Name : {"company_ids", "company_id"})
			{
				const st_name Known = FindPermanentName(Name);
				const int Slot = Known ? Model->Find(Known) : -1;
				if (Slot >= 0 && Model->Fields[static_cast<size_t>(Slot)].Co && Model->Fields[static_cast<size_t>(Slot)].Co->NameS == "res.company")
				{
					return &Model->Fields[static_cast<size_t>(Slot)];
				}
			}
			return nullptr;
		}
	} // namespace

	void CheckCompanies(FEnv* Env, FCache* Cache, st_rs Records, const std::vector<uint32_t>* Slots)
	{
		const FModelClass* Model = Cache->Cls;
		std::vector<const FField*> Marked;
		for (const FField& Field : Model->Fields)
		{
			if (Field.bCheckCompany && Field.Co)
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
				const FField* Theirs = CompanyField(Field->Co);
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
						throw FError(Field->Label + ": '" + std::string(Base::DisplayName(Linked[At])) + "' is not shared with every company this record belongs to");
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
			return !Env->bSu && Plan.Company != 0 && SwitchFor(Env, "base.group_multi_company") == std::optional<bool>(false); // untested (without "!Env->bSu"; without "Plan.Company != 0"): nobody asks it under sudo, and who has no company may work in none either way
		}
	} // namespace

	void WorkIn(FEnv* Env, const std::vector<st_id>& Companies, bool bKept)
	{
		const FAccessPlan& Plan = PlanOf(Env);
		const bool bOne = OneCompany(Env, Plan);
		std::vector<st_id> Chosen;
		for (const st_id Id : Companies)
		{
			if (bOne ? Id != Plan.Company : !IsTheirs(Plan, Id))
			{
				if (!bKept)
				{
					throw FAccessError(NotTheirs(Id));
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
		Env->Working = std::move(Chosen);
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
		if (Ruled(Env, Mine.Co, ThroughPerm(Perm))) // untested (always so): without rules the condition holds for every record, and only takes longer
		{                                           // "the record it belongs to passes that model's rules"
			FStoreTerm Term;
			Term.Link = std::make_shared<FStoreLink>();
			Term.Link->Kind = FStoreLink::Parent; // untested: it is so from the start
			Term.Link->Table = Mine.Co->Table;
			Term.Link->Column = Mine.Column;
			Term.Link->Terms = RuleTerms(Env, Mine.Co, ThroughPerm(Perm));
			Out.push_back(std::move(Term));
		}
		// speed: the fields are gone through at every search of such records; the answer could be kept with the user's plan.
		for (const std::string& Unseen : UnseenFields(Env, Model))
		{ // "and it is about no field this user may not see" (one about no field at all passes)
			FStoreTerm Term;
			Term.Column = Model->Fields[static_cast<size_t>(Model->Find(Model->AboutField))].Column;
			Term.Op = ST_NE;
			Term.Value = FVal::OfStr(Unseen);
			Out.push_back(std::move(Term));
		}
		return Out;
	}

	std::vector<FStoreTerm> RuleTerms(FEnv* Env, FModelClass* Model, uint32_t Perm)
	{
		std::vector<FStoreTerm> Out;
		if (!Ruled(Env, Model, Perm)) // untested (never so): what follows then finds no rule, and only takes longer
		{
			return Out;
		}
		if (const FField* Mine = Model->ThroughLink())
		{
			return ThroughTerms(Env, Model, *Mine, Perm);
		}
		const FAccessPlan& Plan = PlanOf(Env);
		FStoreTerm Allowed, Forbidden;
		Allowed.Group = Forbidden.Group = FStoreTerm::Any;
		for (const FAccessPlan::FRule& Rule : Plan.Rules[Model->Abi.index])
		{
			if (!(Rule.Perms & Perm))
			{
				continue;
			}
			FStoreTerm Whole;
			Whole.Group = FStoreTerm::All;
			Whole.Parts = Compiled(Env, Plan, Model, Rule);
			if (Rule.How == FAccessPlan::FRule::Global)
			{
				Out.push_back(std::move(Whole));
			}
			else
			{
				(Rule.How == FAccessPlan::FRule::Allow ? Allowed : Forbidden).Parts.push_back(std::move(Whole));
			}
		}
		if (!Allowed.Parts.empty())
		{ // Odoo's: with any rule switched on for the user's roles, a record must meet one of them
			Out.push_back(std::move(Allowed));
		}
		if (!Forbidden.Parts.empty())
		{
			FStoreTerm None;
			None.Group = FStoreTerm::Not;
			None.Parts.push_back(std::move(Forbidden));
			Out.push_back(std::move(None));
		}
		return Out;
	}

	std::string OutOfReach(const FModelClass* Model, uint32_t Perm, const std::vector<st_id>& Ids)
	{
		if (Perm == ST_PERM_CREATE)
		{
			return "you may not create this " + Model->Description + " record: the record rules of your roles leave it out (" + Model->NameS + ")";
		}
		std::string List;
		for (size_t Index = 0; Index < Ids.size() && Index < 5; ++Index)
		{
			List += (Index ? ", " : "") + std::to_string(Ids[Index]);
		}
		const bool bOne = Ids.size() == 1;
		const char* What = Perm == ST_PERM_WRITE ? "change" : (Perm == ST_PERM_UNLINK ? "delete" : "read");
		return std::string(bOne ? "record " : "records ") + Model->NameS + "(" + List + (Ids.size() > 5 ? ", ..." : "") + ")" + (bOne ? " does" : " do") + " not exist, or you may not " + What +
		       (bOne ? " it" : " them");
	}

	void RequireRows(FEnv* Env, FModelClass* Model, uint32_t Perm, const std::vector<st_id>& Ids)
	{
		if (Ids.empty() || !Ruled(Env, Model, Perm))
		{
			return;
		}
		std::vector<FStoreTerm> Terms = RuleTerms(Env, Model, Perm);
		FStoreTerm Among;
		Among.Column = "id";
		Among.Op = ST_IN;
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

	std::string DomainText(const std::vector<FConstraintDef::FCondition>& Conditions)
	{
		const auto Quoted = [](const std::string& Text)
		{
			std::string Out = "'";
			for (const char Ch : Text)
			{
				Out += Ch == '\\' || Ch == '\'' ? std::string("\\") + Ch : (Ch == '\n' ? std::string("\\n") : std::string(1, Ch));
			}
			return Out + "'";
		};
		const auto Value = [&](const FConstraintDef::FCondition& Condition) -> std::string
		{
			const FVal& Given = Condition.Value;
			switch (Given.Type)
			{
				case ST_NULL:
				case ST_IDS:
				{
					if (Given.Type == ST_NULL && Condition.Ids.empty() && Condition.Op != ST_IN && Condition.Op != ST_NOT_IN)
					{
						return "False";
					}
					std::string List = "[";
					for (const st_id Id : Condition.Ids)
					{
						List += (List.size() > 1 ? ", " : "") + std::to_string(Id);
					}
					return List + "]";
				}
				case ST_BOOL:
					return Given.IntValue ? "True" : "False";
				case ST_ENVREF:
				{
					static const char* const Names[] = {"user.id", "user.partner_id.id", "company_id", "company_ids"};
					return Given.IntValue >= ST_ENVREF_USER && Given.IntValue <= ST_ENVREF_COMPANIES ? Names[Given.IntValue - 1] : "None";
				}
				case ST_STR:
				case ST_DATE:
				case ST_DATETIME:
					return Quoted(Given.Text());
				default:
					return Given.Text();
			}
		};
		std::string Out = "[";
		for (const FConstraintDef::FCondition& Condition : Conditions)
		{
			Out += Out.size() > 1 ? ", " : "";
			switch (Condition.Op)
			{
				case ST_AND:
					Out += "'&'";
					continue;
				case ST_OR:
					Out += "'|'";
					continue;
				case ST_NOT:
					Out += "'!'";
					continue;
				case ST_TRUE:
				case ST_WITH_ARCHIVED:
					Out += "(1, '=', 1)";
					continue;
				default:
					break;
			}
			const char* Op = "?";
			for (const auto& [Name, Known] : OpNames)
			{
				if (static_cast<uint32_t>(Known) == Condition.Op)
				{
					Op = Name;
					break;
				}
			}
			Out += "(" + Quoted(NameToText(Condition.Field)) + ", '" + Op + "', " + Value(Condition) + ")";
		}
		return Out + "]";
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
		const Strata::FEnv Su = Env.Sudo();
		const std::vector<st_id> Roles = WithBuiltOn(Su, {Su.Ref("base.group_system").Id()});
		if (Base::Search(Su["res.users"], FDomain{{"group_ids", ST_IN, FValue::Ids(Roles)}}.Limit(1)).IsEmpty())
		{
			throw FError(FLocText("Base", "KeepAnAdministrator", "This would leave nobody to administer the database. At least one active user must hold the Settings role."));
		}
	}

	namespace
	{
		// What a role may do, as the Settings screen shows it (res.groups' access_summary): for each
		// model what the role and the roles it is built on allow, less what they forbid, and the record
		// rules switched on for it. It is the working-out a user's access is built from (RoleRights),
		// for this role alone; what holds for everyone whatever their roles is not a role's and is left out.
		std::string RoleSummary(const Strata::FEnv& Su, st_id Role)
		{
			std::map<st_id, FRoleRights> Memo;
			std::set<st_id> Busy;
			const FRoleRights Rights = RoleRights(Su, Role, Memo, Busy);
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
						const FRecordset Rule = Su["ir.rule"].Browse({Item.Target}).Exists();
						if (!Rule.IsEmpty())
						{
							RuleLines.insert({std::string(Rule.Related("model_id").Get("name").AsStr()), bForbid, RuleSentence(Owner(Su.Raw()), Item.Target)});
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
				const FRecordset Model = Su["ir.model"].Browse({ModelRow}).Exists();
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
			const FRecordset Settings = Su.Ref("base.group_system", false);
			std::vector<st_id> Held = BasesOf(Su, Role);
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
				const Strata::FEnv Su = Self.Env().Sudo();
				for (uint32_t Index = 0; Index < Self.Num(); ++Index)
				{
					Self[Index].Set("access_summary", FValue(RoleSummary(Su, Self.Id(Index))));
				}
			}).Method(CheckRoles, [](TCall<void()>& Self)
			{ CheckSaved(Self.Env(), Self.Ids()); })
				.Constrains("_check_role", {"rule_groups", "forbid_rule_ids", "remove_rule_ids"})
				// A new base reaches every role built on this one too: each is checked against its bases as they are now.
				// (A forbid added to the role itself is not checked against them: the forbid wins over their allows.)
				.Method(CheckBases, [](TCall<void()>& Self)
			{ CheckSaved(Self.Env(), WithBuiltOn(Self.Env(), Self.Ids())); })
				.Constrains("_check_implied_ids", {"implied_ids"})
				.Method(CheckBuiltOnThis, [](TCall<void()>& Self)
			{ CheckSaved(Self.Env(), WithBuiltOn(Self.Env(), Self.Related("implied_by_ids").Ids())); })
				.Constrains("_check_implied_by_ids", {"implied_by_ids"})
				.Method(CheckAdministrator, [](TCall<void()>& Self)
			{ RequireAdministrator(Self.Env()); })
				.Constrains("_check_administrator", {"user_ids", "implied_ids"})
				.Method(Base::Create, [](TCall<FRecordset(FVals)>& Self, FVals Vals)
			{ return SaveRoles(Self.Browse(nullptr, 0), Vals, [&]
			  { return Self.Super(Vals); }); })
				.Method(Base::Write, [](TCall<bool(FVals)>& Self, FVals Vals)
			{
				RequireOwnRoles(Self, OnlyUsers(Vals));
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
		{ CheckSaved(Self.Env(), LinkedIds(Self, "group_id")); })
			.Constrains("_check_access_rows", {"group_id", "model_id", "mode", "perm_read", "perm_write", "perm_create", "perm_unlink", "active"})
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
		// res.users: after a change of who is active or of someone's roles, an administrator is left.
		FModelBuilder(ModelDefOf(App, "res.users")).Method(CheckAdministrator, [](TCall<void()>& Self)
		{ RequireAdministrator(Self.Env()); })
			.Constrains("_check_administrator", {"active", "group_ids"});
	}

} // namespace Strata::Core
