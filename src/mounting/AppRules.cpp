// The rows for what an app's code declares: its models, its record rules, and the roles those are switched on for.
#include "mounting/AppRules.h"
#include "mounting/DataLoad.h"
#include "records/Environment.h"

#include <Strata/BaseModels.h>

#include <algorithm>

namespace Strata::Core
{

	namespace
	{

		// A rule switch an app's code gives (RuleOn): the rule's external id (a key of the app's
		// own rules made "<app>.<key>"), the role's, and the mode (st_rule_mode).
		struct FSwitch
		{
			std::string Rule, Role;
			uint32_t Mode = 0;
			auto operator<=>(const FSwitch&) const = default;
		};
		std::vector<FSwitch> SwitchesOf(const FAppDef& App)
		{
			std::vector<FSwitch> Out;
			for (const FModelDef& Definition : App.Models)
			{
				for (const FRuleSwitchDef& Switch : Definition.RuleSwitches)
				{
					Out.push_back({Switch.Rule.find('.') == std::string::npos ? App.Name + "." + Switch.Rule : Switch.Rule, Switch.Role, Switch.Mode});
				}
			}
			return Out;
		}
		const char* SwitchField(uint32_t Mode)
		{
			return Mode == ST_RULE_ALLOW ? "rule_groups" : "forbid_rule_ids";
		}

		// One record rule as a row of ir.rule.
		void ReflectRule(const FDataLoad& Load, const FModelDef& Definition, const FRecordRuleDef& Rule)
		{
			const FRecordset Rules = Load.AppEnv()["ir.rule"];
			const std::string Id = Load.AppName() + "." + NameToText(Rule.Key);
			const FRecordset Model = Base::Search(Load.AppEnv()["ir.model"], FDomain{{"model", ST_EQ, NameToText(Definition.Name)}});
			const std::string Domain = DomainText(Rule.Domain);
			const FVals Values = Load.AppEnv().Vals({{"name", Rule.Sentence},
			                                         {"model_id", FValue::Ref(Model.Id())},
			                                         {"domain_force", Domain},
			                                         {"global", (Rule.Flags & ST_RULE_GLOBAL) != 0},
			                                         {"perm_read", (Rule.Perms & ST_PERM_READ) != 0},
			                                         {"perm_write", (Rule.Perms & ST_PERM_WRITE) != 0},
			                                         {"perm_create", (Rule.Perms & ST_PERM_CREATE) != 0},
			                                         {"perm_unlink", (Rule.Perms & ST_PERM_UNLINK) != 0}});
			const FRecordset Row = Load.AppEnv().Ref(Id, false);
			if (Row.IsEmpty())
			{
				FIrModelData::Assign(Load.AppEnv(), Id, Base::Create(Rules, Values));
			}
			else
			{
				Base::Write(Row, Values);
			}
		}

		// The rule and the role of a switch, linked as its mode says.
		void GiveSwitch(const FDataLoad& Load, const FSwitch& Switch)
		{
			const std::string Where = "the record rule '" + Switch.Rule + "' is switched on for the role '" + Switch.Role + "'";
			const FRecordset Rule = Load.AppEnv().Ref(Switch.Rule, false);
			if (Rule.IsEmpty() || Rule.Model() != "ir.rule")
			{
				Load.Fail(Where + ", but no installed app declares that rule");
			}
			const FRecordset Role = Load.AppEnv().Ref(Switch.Role, false);
			if (Role.IsEmpty() || Role.Model() != "res.groups")
			{
				Load.Fail(Where + ", which is not a role of an installed app");
			}
			if (Switch.Mode != ST_RULE_ALLOW && Switch.Mode != ST_RULE_FORBID)
			{
				Load.Fail(Where + " in an unknown way (allow or forbid)");
			}
			Base::Write(Role, Load.AppEnv().Vals({{SwitchField(Switch.Mode), FValue::Link(Rule)}}));
		}

	} // namespace

	void ReflectModels(const FDataLoad& Load)
	{
		const FRecordset Rows = Load.AppEnv()["ir.model"];
		for (const auto& Up : Load.HostEnv().ModelRegistry->AllModels())
		{
			const FModelClass* Model = Up.get();
			const bool bTouched = std::any_of(Model->Defs.begin(), Model->Defs.end(), [&](const FModelDef* Definition)
			{ return Definition->Name == Model->Name && Definition->App && Definition->App->Name == Load.AppName(); });
			if (!bTouched)
			{
				continue;
			}
			const FVals Values = Load.AppEnv().Vals({{"model", Model->NameText}, {"name", Model->Description.empty() ? Model->NameText : Model->Description}, {"transient", Model->bTransient}});
			FRecordset Row = Base::Search(Rows, FDomain{{"model", ST_EQ, Model->NameText}});
			if (Row.IsEmpty())
			{
				Row = Base::Create(Rows, Values);
			}
			else
			{
				Base::Write(Row, Values);
			}
			std::string Id = Load.AppName() + ".model_" + Model->NameText;
			std::replace(Id.begin() + static_cast<std::ptrdiff_t>(Load.AppName().size()) + 1, Id.end(), '.', '_');
			FIrModelData::Assign(Load.AppEnv(), Id, Row);
		}
	}

	void ReflectRules(const FDataLoad& Load, const FAppDef& App)
	{
		for (const FModelDef& Definition : App.Models)
		{
			for (const FRecordRuleDef& Rule : Definition.RecordRules)
			{
				ReflectRule(Load, Definition, Rule);
			}
		}
		for (const FSwitch& Switch : SwitchesOf(App))
		{
			GiveSwitch(Load, Switch);
		}
	}

	void DropRules(const FDataLoad& Load, const FAppDef& App)
	{
		const FRecordset Ids = Base::Search(Load.AppEnv()["ir.model.data"], FDomain{{"module", ST_EQ, App.Name}, {"model", ST_EQ, "ir.rule"}});
		for (uint32_t Index = 0; Index < Ids.Num(); ++Index)
		{
			Base::Unlink(Load.AppEnv()["ir.rule"].Browse({static_cast<st_id>(Ids[Index].Get("res_id").AsInt())}).Exists());
			Base::Unlink(Ids[Index]);
		}
		std::set<FSwitch> Staying;
		for (const FAppDef* Other : Load.HostEnv().ModelRegistry->AllApps())
		{
			if (Other != &App)
			{
				for (FSwitch& Switch : SwitchesOf(*Other))
				{
					Staying.insert(std::move(Switch));
				}
			}
		}
		for (const FSwitch& Switch : SwitchesOf(App))
		{
			const FRecordset Rule = Load.AppEnv().Ref(Switch.Rule, false), Role = Load.AppEnv().Ref(Switch.Role, false);
			if (!Staying.count(Switch) && !Rule.IsEmpty() && Rule.Model() == "ir.rule" && !Role.IsEmpty() && Role.Model() == "res.groups" &&
			    (Switch.Mode == ST_RULE_ALLOW || Switch.Mode == ST_RULE_FORBID))
			{
				Base::Write(Role, Load.AppEnv().Vals({{SwitchField(Switch.Mode), FValue::Unlink(Rule)}}));
			}
		}
	}

} // namespace Strata::Core
