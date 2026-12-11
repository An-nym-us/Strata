// Roles and what they may do. Here so far: the checks a role goes through when it
// is saved (it is not built on itself, it does not allow and remove the same thing,
// it does not undo a forbid of a role it is built on), and who may change the roles,
// access rows and record rules that apps ship.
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
		TMethod<void()> CheckRoles{"_check_role"};                 // res.groups: its own rows and what it is built on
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

		// What one role says itself, by mode ("allow", "remove", "forbid").
		std::map<std::string, std::set<FItem>> OwnItems(const Strata::FEnv& Env, st_id Role)
		{
			std::map<std::string, std::set<FItem>> Out;
			const FRecordset Rows = Base::Search(Env["ir.model.access"], FDomain{{"group_id", ST_EQ, FValue::Ref(Role)}});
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
				return "the rule '" + std::string(Env["ir.rule"].Browse({Item.Target}).Get("name").AsStr()) + "'";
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

		// The installed app whose files or code made this record (its external id's module), or "".
		std::string OwnerApp(const FRecordset& Record)
		{
			const FRecordset Ids = Base::Search(Record.Env()["ir.model.data"], FDomain{{"model", ST_EQ, Record.Model()}, {"res_id", ST_EQ, static_cast<int64_t>(Record.Id())}});
			for (uint32_t Index = 0; Index < Ids.Num(); ++Index)
			{
				const std::string_view Module = Ids[Index].Get("module").AsStr();
				for (const FAppDef* App : HostEnv(Record)->Reg->Apps)
				{
					if (App->Name == Module)
					{
						return App->Name;
					}
				}
			}
			return std::string();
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

		void RefuseRuleChange(const FRecordset& Rules)
		{
			if (!IsSuperuser(Rules.RawEnv()))
			{
				throw FError("record rules are declared by apps, next to their models, and cannot be changed here; switch them on or off for a role instead");
			}
		}

		// Whether a write names only the role's users.
		bool OnlyUsers(const FVals& Vals)
		{
			const auto* Given = reinterpret_cast<const FValsObj*>(Vals.Raw());
			return Given && std::all_of(Given->Items.begin(), Given->Items.end(), [](const auto& Item)
			{ return NameOf(Item.first) == "user_ids"; });
		}

		// The role a set of values points at, if it names one.
		FRecordset GroupGiven(const FRecordset& Records, const FVals& Vals)
		{
			const FValue Group = Vals.Get("group_id");
			return Group.AsBool() ? Records.Env()["res.groups"].Browse({Group.AsInt()}) : Records.Env()["res.groups"].Browse(nullptr, 0);
		}
	} // namespace

	bool IsSuperuser(const st_env* Env)
	{
		return Env->uid <= 1;
	}

	void DefineAccessMethods(FAppDef& App)
	{
		FModelBuilder(ModelDefOf(App, "res.groups"))
			.Method(CheckRoles, [](TCall<void()>& Self)
		{ CheckSaved(Self.Env(), Self.Ids()); })
			.Constrains("_check_role", {"implied_ids", "rule_groups", "forbid_rule_ids", "remove_rule_ids"})
			.Method(CheckBuiltOnThis, [](TCall<void()>& Self)
		{ CheckSaved(Self.Env(), Self.Related("implied_by_ids").Ids()); })
			.Constrains("_check_implied_by_ids", {"implied_by_ids"})
			.Method(Base::Write, [](TCall<bool(FVals)>& Self, FVals Vals)
		{
			RequireOwnRoles(Self, OnlyUsers(Vals));
			return Self.Super(Vals);
		}).Method(Base::Unlink, [](TCall<bool()>& Self)
		{
			RequireOwnRoles(Self, false);
			return Self.Super();
		});

		FModelBuilder(ModelDefOf(App, "ir.model.access"))
			.Method(CheckAccessRows, [](TCall<void()>& Self)
		{ CheckSaved(Self.Env(), LinkedIds(Self, "group_id")); })
			.Constrains("_check_access_rows", {"group_id", "model_id", "mode", "perm_read", "perm_write", "perm_create", "perm_unlink", "active"})
			.Method(Base::Create, [](TCall<FRecordset(FVals)>& Self, FVals Vals)
		{
			RequireOwnRoles(GroupGiven(Self, Vals), false);
			return Self.Super(Vals);
		}).Method(Base::Write, [](TCall<bool(FVals)>& Self, FVals Vals)
		{
			RequireOwnRows(Self);
			RequireOwnRoles(GroupGiven(Self, Vals), false);
			return Self.Super(Vals);
		}).Method(Base::Unlink, [](TCall<bool()>& Self)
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
		}).Constrains("_check_rule_roles", {"groups"})
			.Method(Base::Create, [](TCall<FRecordset(FVals)>& Self, FVals Vals)
		{
			RefuseRuleChange(Self);
			return Self.Super(Vals);
		}).Method(Base::Write, [](TCall<bool(FVals)>& Self, FVals Vals)
		{
			RefuseRuleChange(Self);
			return Self.Super(Vals);
		}).Method(Base::Unlink, [](TCall<bool()>& Self)
		{
			RefuseRuleChange(Self);
			return Self.Super();
		});
	}

} // namespace Strata::Core
