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

#include <algorithm>
#include <functional>
#include <map>
#include <set>

namespace Strata::Core
{
	namespace
	{
		// The checks, as methods run when the fields they watch are written (Odoo's @api.constrains).
		TMethod<void()> CheckRoles{"_check_role"};                 // res.groups: its own rule switches
		TMethod<void()> CheckBases{"_check_implied_ids"};          // res.groups: what it is built on, for it and every role built on it
		TMethod<void()> CheckBuiltOnThis{"_check_implied_by_ids"}; // res.groups: roles newly built on it
		TMethod<void()> CheckAccessRows{"_check_access_rows"};     // ir.model.access: the roles of its rows
		TMethod<void()> CheckRuleRoles{"_check_rule_roles"};       // ir.rule: the roles it is switched on for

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
			const FRecordset Ids = Base::Search(Record.Env()["ir.model.data"], FDomain{{"model", ST_EQ, Record.Model()}, {"res_id", ST_EQ, static_cast<int64_t>(Record.Id())}});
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
			const std::vector<st_id> Held = Records.Env()["res.users"].Browse({1}).Related("group_ids").Ids();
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
			{ return NameOf(Item.first) == "user_ids"; });
		}
	} // namespace

	std::string RuleSentence(FEnv* Env, st_id Rule)
	{
		const Strata::FEnv Su(&Env->SudoAbi);
		const FRecordset Row = Su["ir.rule"].Browse({Rule}).Exists();
		const std::string Stored = Row.IsEmpty() ? std::string() : std::string(Row.Get("name").AsStr());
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
					if (NameOf(Declared.Key) != Key || Comma == std::string::npos)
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

	bool HasGroup(FEnv* Env, std::string_view Xmlid)
	{
		const Strata::FEnv Su(&Env->SudoAbi);
		const FRecordset Role = Su.Ref(Xmlid, false);
		return !Role.IsEmpty() && Role.Model() == "res.groups" && MemberOf(Su, Env->Who.Uid).count(Role.Id());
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
		const auto& [Field, Operation] = Operations[Which];
		const Strata::FEnv Su(&Env->SudoAbi);
		const FRecordset Row = Base::Search(Su["ir.model"], FDomain{{"model", ST_EQ, Model->NameS}});
		std::map<st_id, FRoleRights> Memo;
		std::set<st_id> Busy;
		bool bAllowed = false, bForbidden = false;
		for (const st_id Held : Env->Who.Uid > 0 ? Su["res.users"].Browse({Env->Who.Uid}).Related("group_ids").Ids() : std::vector<st_id>())
		{
			const FRoleRights& Rights = RoleRights(Su, Held, Memo, Busy);
			const FItem Key{Row.IsEmpty() ? 0 : Row.Id(), Operation};
			bAllowed = bAllowed || Rights.Allow.count(Key);
			bForbidden = bForbidden || Rights.Forbid.count(Key);
		}
		if (!bAllowed)
		{
			const FRecordset Rows = Su["ir.model.access"];
			const FDomain ForModel = FDomain::All({InForce(), FDomain{{"model_id", ST_EQ, FValue::Ref(Row.IsEmpty() ? 0 : Row.Id())}}});
			bAllowed = !Base::Search(Rows, FDomain::All({ForModel, FDomain{{"group_id", ST_EQ, FValue()}, {"mode", ST_EQ, "allow"}, {Field, ST_EQ, true}}})).IsEmpty() ||
			           (Base::SearchCount(Rows, ForModel) == 0 && HasGroup(Env, "base.group_system"));
		}
		if (!bAllowed || bForbidden)
		{
			throw FAccessError("you may not " + std::string(Operation) + " " + Model->Description + " records (" + Model->NameS + ")");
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
				if (Known == Condition.Op)
				{
					Op = Name;
					break;
				}
			}
			Out += "(" + Quoted(NameOf(Condition.Field)) + ", '" + Op + "', " + Value(Condition) + ")";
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

	void DefineAccessMethods(FAppDef& App)
	{
		FModelBuilder(ModelDefOf(App, "res.groups"))
			.Method(CheckRoles, [](TCall<void()>& Self)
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
			return Self.Super();
		});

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

} // namespace Strata::Core
