// Filters people keep in the search bar: a name, and the conditions they made with "Add Custom Filter". The conditions are
// only kept here; whenever they are used they are an ordinary search, checked as every search is. A filter may be shared
// with people of the owner's companies, or with everyone in one of them: each receives it only while they may see every
// field it looks at (ir_filters.cpp).
#pragma once

#include <Strata/Model.h>

namespace Strata
{

	// class IrFilters(models.Model):
	//     _name = 'ir.filters'
	// Everybody keeps and changes their own; what was shared with them, or is of nobody's (made by a settings administrator),
	// they reach through get_filters alone, which leaves out what they may not use.
	struct FIrFilters : TModel<FIrFilters>
	{
		static constexpr auto _name = "ir.filters";
		static constexpr auto _description = "Filters";
		static constexpr auto _order = "model_id, name, id desc";

		// The most a filter's conditions may hold: a few hundred conditions.
		static constexpr size_t LongestDomain = size_t{32} * 1024;

		FChar Name = Char("name").String("Filter Name").Required();
		FMany2one UserId = Many2one("user_id", "res.users").String("User").DefaultFrom("_default_user").OnDelete(Cascade).Index().Help("Whose it is. Nobody: everyone who may see all it looks at has it.");
		FText Domain = Text("domain").Required().Default("[]").Help("The conditions, as the search bar sends them: [[\"name\", \"ilike\", \"Ada\"]].");
		FText Context = Text("context").Required().Default("{}");
		FChar Sort = Char("sort").Required().Default("[]");
		FChar ModelId = Char("model_id").String("Model").Required().Index();
		FBoolean IsDefault = Boolean("is_default").String("Default Filter").Default(false);
		FBoolean Active = Boolean("active").Default(true);
		FMany2many UserIds = Many2many("user_ids", "res.users").Relation("ir_filters_res_users_rel", "filter_id", "user_id").String("Shared with").Help("People of your companies who may see everything the filter looks at.");
		FMany2one CompanyId = Many2one("company_id", "res.company").String("Shared with everyone in").OnDelete(Cascade).Index();

		FConstraint NameUnique = Unique("name_model_uid_unique", {"model_id", "user_id", "name"}, "A filter of that name is there already: choose another name.");

		FRecordRule OwnRule = Rule("ir_filters_own_rule", FLocText("Base", "RuleFiltersOwn", "Own filters"), FDomain{{"user_id", ST_EQ, ::Strata::UserId}}).OnFor({"base.group_user"});
		FRecordRule AllRule = Rule("ir_filters_all_rule", FLocText("Base", "RuleFiltersAll", "Every filter"), FDomain()).OnFor({"base.group_system"});

		STRATA_METHOD("_default_user", DefaultUser)
		FValue DefaultUser_Implementation()
		{
			return FValue::Ref(Env().Uid());
		}

		// The conditions are a list, and not without end. What is in it is checked when it is used, as every search's is.
		STRATA_CONSTRAINS("_check_domain", CheckDomain, "domain")
		void CheckDomain_Implementation()
		{
			for (FIrFilters& Filter : *this)
			{
				const std::string_view Text = Filter.Domain.Get();
				if (Text.size() > LongestDomain || Text.empty() || Text.front() != '[' || Text.back() != ']') // untested (> as >=): one letter more or less
				{
					throw FError(FLocText("Base", "FilterDomain", "A filter's conditions are a list, like [[\"name\", \"ilike\", \"Ada\"]], and at most 32 KB long."));
				}
			}
		}

		// A filter is not handed to somebody else, nor made nobody's, but by a settings administrator: the rules see only what a
		// filter was before it is changed.
		STRATA_CONSTRAINS("_check_owner", CheckOwner, "user_id")
		void CheckOwner_Implementation()
		{
			if (Env().IsSudo() || Env().HasGroup("base.group_system"))
			{
				return;
			}
			for (FIrFilters& Filter : *this)
			{
				if (Filter.Sudo().Related("user_id").Id() != Env().Uid())
				{
					throw FAccessError(FLocText("Base", "FilterOwner", "A filter stays its maker's: only settings administrators give one to somebody else or make one of nobody's."));
				}
			}
		}

		// The filters of `Model` the user has (their own, those shared with them or their company, those of nobody's), as
		// JSON: [{"id", "name", "domain", "context", "own"}]. Only those whose model and every field they look at the user may
		// see, at this moment: what was shared before a role was taken away is not received after.
		STRATA_METHOD("get_filters", GetFilters)
		std::string GetFilters_Implementation(std::string_view Model); // ir_filters.cpp

		// Who a filter is shared with may receive it: people of the owner's companies who may see all it looks at, a company
		// of the owner's.
		STRATA_CONSTRAINS("_check_share", CheckShare, "user_ids", "company_id", "domain", "model_id")
		void CheckShare_Implementation(); // ir_filters.cpp
	};

} // namespace Strata
