// The project app's models, with Odoo's names: projects, their tasks, the stages tasks go
// through (a board's columns) and tags. Other apps include this to use them and to add to them.
#pragma once
#include <contacts/Contacts.h>

#include <map>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#define LOCTEXT_NAMESPACE "Project"

namespace Project
{
	// What a task's state can be; the first character says whether it is over (Odoo's CLOSED_STATES).
	inline constexpr std::string_view InProgress = "01_in_progress", Waiting = "04_waiting_normal", Done = "1_done", Cancelled = "1_canceled";
	inline bool IsClosedState(std::string_view State)
	{
		return State == Done || State == Cancelled;
	}
} // namespace Project

// class ProjectTags(models.Model):
//     _name = 'project.tags'
struct FProjectTags : Strata::TModel<FProjectTags>
{
	static constexpr auto _name = "project.tags";
	static constexpr auto _description = "Project Tags";
	static constexpr auto _order = "name";

	Strata::FChar Name = Char("name").Required();
	Strata::FInteger Color = Integer("color").String("Color").Default(0).Help("The color the tag is drawn in.");
};

// class ProjectTaskType(models.Model):
//     _name = 'project.task.type'
//
// A stage: one column of the board of every project it belongs to.
struct FProjectTaskType : Strata::TModel<FProjectTaskType>
{
	static constexpr auto _name = "project.task.type";
	static constexpr auto _description = "Task Stage";
	static constexpr auto _order = "sequence, id";

	Strata::FChar Name = Char("name").Required();
	Strata::FInteger Sequence = Integer("sequence").Default(1);
	Strata::FBoolean Fold = Boolean("fold").String("Folded in Kanban").Default(false).Help("The column starts closed on the board.");
	Strata::FMany2many ProjectIds = Many2many("project_ids", "project.project").String("Projects");
	Strata::FBoolean Active = Boolean("active").Default(true);
};

// class Project(models.Model):
//     _name = 'project.project'
struct FProject : Strata::TModel<FProject>
{
	static constexpr auto _name = "project.project";
	static constexpr auto _inherit = "mail.thread, mail.activity.mixin";
	static constexpr auto _description = "Project";
	static constexpr auto _order = "sequence, name, id";

	Strata::FChar Name = Char("name").Required().TextIndex().Tracking();
	Strata::FHtml Description = Html("description");
	Strata::FBoolean Active = Boolean("active").Default(true);
	Strata::FInteger Sequence = Integer("sequence").Default(10);
	Strata::FMany2one PartnerId = Many2one("partner_id", "res.partner").String("Customer").CheckCompany().Tracking();
	Strata::FMany2one CompanyId = Many2one("company_id", "res.company").String("Company").Help("Left empty, the project is shared by every company.");
	Strata::FMany2one UserId = Many2one("user_id", "res.users").String("Project Manager").DefaultFrom("_default_user").Tracking().Assigns();
	Strata::FDate DateStart = Date("date_start").String("Start Date").Tracking();
	Strata::FDate ExpirationDate = Date("date").String("Expiration Date").Tracking();
	Strata::FInteger Color = Integer("color").Default(0);
	Strata::FMany2many TagIds = Many2many("tag_ids", "project.tags").String("Tags");
	// Odoo invites followers; here the invited are named on the project itself.
	Strata::FSelection PrivacyVisibility = Selection("privacy_visibility", {{"followers", "Invited users only"}, {"employees", "All project users"}})
	                                           .String("Visibility")
	                                           .Required()
	                                           .Default("employees")
	                                           .Tracking()
	                                           .Help("Who sees the project and its tasks. Someone a task is assigned to always sees that task.");
	Strata::FMany2many MemberIds = Many2many("member_ids", "res.users").String("Invited Users");
	Strata::FMany2many TypeIds = Many2many("type_ids", "project.task.type").String("Tasks Stages");
	Strata::FOne2many TaskIds = One2many("task_ids", "project.task", "project_id").String("Tasks");
	Strata::FInteger TaskCount = Integer("task_count").String("Task Count").Compute("_compute_task_count");
	Strata::FInteger OpenTaskCount = Integer("open_task_count").String("Open Task Count").Compute("_compute_task_count");

	Strata::FRecordRule CompanyRule = Rule("project_comp_rule", LOCTEXT("RuleCompany", "Projects of the companies the user works in, and those of none"),
	                                       Strata::FDomain{{"company_id", ST_EQ, Strata::FValue()}} || Strata::FDomain{{"company_id", ST_IN, Strata::UserCompanies}})
	                                      .Global();
	Strata::FRecordRule MembersRule = Rule("project_public_members_rule", LOCTEXT("RuleMembers", "Projects open to every project user, and those the user is invited to"),
	                                       Strata::FDomain{{"privacy_visibility", ST_EQ, "employees"}} || Strata::FDomain{{"member_ids", ST_EQ, Strata::UserId}})
	                                      .OnFor({"project.group_project_user"});
	Strata::FRecordRule AllRule = Rule("project_project_manager_rule", LOCTEXT("RuleAll", "Every project"), Strata::FDomain()).OnFor({"project.group_project_manager"});

	// A new project is its maker's; one the system makes is nobody's.
	STRATA_METHOD("_default_user", DefaultUser)
	Strata::FValue DefaultUser_Implementation()
	{
		return Env().Uid() > 1 ? Strata::FValue::Ref(Env().Uid()) : Strata::FValue();
	}

	STRATA_METHOD("_compute_task_count", ComputeTaskCount)
	void ComputeTaskCount_Implementation()
	{
		std::map<st_id, std::pair<int64_t, int64_t>> Counts; // all, and those not over
		for (const std::vector<Strata::FValue>& Row : Env()["project.task"].ReadGroup(Strata::FDomain{{"project_id", ST_IN, Strata::FValue::Ids(*this)}}, {"project_id", "state"}, {"__count"}))
		{
			std::pair<int64_t, int64_t>& Count = Counts[static_cast<st_id>(Row[0].AsInt())];
			Count.first += Row[2].AsInt();
			Count.second += Project::IsClosedState(Row[1].AsStr()) ? 0 : Row[2].AsInt();
		}
		for (FProject& Project : *this)
		{
			Project.TaskCount = Counts[Project.Id()].first;
			Project.OpenTaskCount = Counts[Project.Id()].second;
		}
	}
};

// class Task(models.Model):
//     _name = 'project.task'
struct FProjectTask : Strata::TModel<FProjectTask>
{
	static constexpr auto _name = "project.task";
	static constexpr auto _inherit = "mail.thread, mail.activity.mixin";
	static constexpr auto _description = "Task";
	static constexpr auto _order = "priority desc, sequence, date_deadline, id desc";

	Strata::FChar Name = Char("name").String("Title").Required().Index().TextIndex().Tracking();
	Strata::FHtml Description = Html("description");
	Strata::FBoolean Active = Boolean("active").Default(true);
	Strata::FInteger Sequence = Integer("sequence").Default(10);
	Strata::FSelection Priority = Selection("priority", {{"0", "Low priority"}, {"1", "Medium priority"}, {"2", "High priority"}, {"3", "Urgent"}}).Default("0").Index().Tracking();
	Strata::TMany2one<FProject> ProjectId = Many2one("project_id", "project.project").String("Project").Index().OnDelete(Strata::Cascade).CheckCompany().Tracking();
	// speed: the two rules below read the project's row; company_id is kept on the task for the first.
	Strata::FMany2one CompanyId = Many2one("company_id", "res.company").String("Company").Related("project_id.company_id").Store().Index();
	Strata::TMany2one<FProjectTaskType> StageId = Many2one("stage_id", "project.task.type").String("Stage").Index().OnDelete(Strata::Restrict).GroupExpand("_read_group_stage_ids").Copy(false).Tracking();
	Strata::FSelection State = Selection("state", {{"01_in_progress", "In Progress"}, {"02_changes_requested", "Changes Requested"}, {"03_approved", "Approved"}, {"1_done", "Done"}, {"1_canceled", "Cancelled"}, {"04_waiting_normal", "Waiting"}})
	                               .String("State")
	                               .Required()
	                               .Default("01_in_progress")
	                               .Index()
	                               .Copy(false)
	                               .Tracking();
	Strata::FMany2many UserIds = Many2many("user_ids", "res.users").String("Assignees").Tracking().Assigns();
	Strata::FMany2many TagIds = Many2many("tag_ids", "project.tags").String("Tags");
	Strata::FMany2one DisplayedImageId = Image("displayed_image_id").String("Cover Image");
	Strata::FMany2one PartnerId = Many2one("partner_id", "res.partner").String("Customer").CheckCompany();
	Strata::FReference AboutId = Reference("about_id", {{"res.partner", "Contact"}, {"project.project", "Project"}}).String("About").Tracking().Help("What the task is about: a contact or a project.");
	Strata::FDatetime PlannedDateBegin = Datetime("planned_date_begin").String("Start Date").Index().Tracking();
	Strata::FDatetime DateDeadline = Datetime("date_deadline").String("Deadline").Index().Tracking();
	Strata::FDatetime DateEnd = Datetime("date_end").String("Ending Date").Readonly().Copy(false).Help("When the task was done or cancelled.");
	Strata::FFloat AllocatedHours = Float("allocated_hours").String("Allocated Time").Default(0.0);
	Strata::FInteger Color = Integer("color").Default(0);
	Strata::FMany2one ParentId = Many2one("parent_id", "project.task").String("Parent Task").Index().OnDelete(Strata::Cascade);
	Strata::FOne2many ChildIds = One2many("child_ids", "project.task", "parent_id").String("Sub-tasks");
	// The two sides of one table: what must be done first, and what waits for this.
	Strata::FMany2many DependOnIds = Many2many("depend_on_ids", "project.task").Relation("task_dependencies_rel", "task_id", "depends_on_id").String("Blocked By").Copy(false);
	Strata::FMany2many DependentIds = Many2many("dependent_ids", "project.task").Relation("task_dependencies_rel", "depends_on_id", "task_id").String("Block").Copy(false);

	Strata::FRecordRule CompanyRule = Rule("task_comp_rule", LOCTEXT("RuleTaskCompany", "Tasks of the companies the user works in, and those of none"),
	                                       Strata::FDomain{{"company_id", ST_EQ, Strata::FValue()}} || Strata::FDomain{{"company_id", ST_IN, Strata::UserCompanies}})
	                                      .Global();
	Strata::FRecordRule VisibleRule = Rule("task_visibility_rule", LOCTEXT("RuleTaskVisible", "Tasks of the projects the user sees, and those assigned to them"),
	                                       Strata::FDomain{{"project_id.privacy_visibility", ST_EQ, "employees"}} || Strata::FDomain{{"project_id.member_ids", ST_EQ, Strata::UserId}} ||
	                                           Strata::FDomain{{"user_ids", ST_EQ, Strata::UserId}})
	                                      .OnFor({"project.group_project_user"});
	// A task of no project is its assignees' own, an administrator's eyes included.
	Strata::FRecordRule AllRule = Rule("project_manager_all_project_tasks_rule", LOCTEXT("RuleTaskAll", "Every task of every project"), Strata::FDomain{{"project_id", ST_NE, Strata::FValue()}})
	                                  .OnFor({"project.group_project_manager"});

	// The columns of one project's board: its stages. A board of many projects has every stage of
	// every project the user may read, once each, in their order; a stage of no project is left to
	// its tasks.
	STRATA_METHOD("_read_group_stage_ids", ReadGroupStageIds)
	Strata::FRecordset ReadGroupStageIds_Implementation(Strata::FDomain Domain)
	{
		const Strata::FValue Project = Domain.Fixed("project_id");
		if (!Project.IsNull())
		{
			return Strata::Base::Search(Env()["project.task.type"], Strata::FDomain{{"project_ids", ST_EQ, Project}});
		}
		return Strata::Base::Search(Env()["project.task.type"], Strata::FDomain{{"project_ids", ST_NE, Strata::FValue()}});
	}

	// Odoo's _check_no_cyclic_dependencies and _check_parent_id.
	STRATA_CONSTRAINS("_check_no_cyclic_dependencies", CheckNoCycle, "depend_on_ids", "dependent_ids", "parent_id")
	void CheckNoCycle_Implementation()
	{
		for (const char* Link : {"depend_on_ids", "parent_id"})
		{
			for (uint32_t Index = 0; Index < Num(); ++Index)
			{
				std::set<st_id> Seen;
				for (Strata::FRecordset Next = (*this)[Index].Sudo().Mapped(Link); !Next.IsEmpty(); Next = Next.Mapped(Link))
				{
					const size_t Before = Seen.size();
					for (uint32_t At = 0; At < Next.Num(); ++At)
					{
						Seen.insert(Next.Id(At));
					}
					if (Seen.count((*this)[Index].Id()))
					{
						throw Strata::FError(LOCTEXT("Cyclic", "Two tasks cannot depend on each other, nor can a task be part of itself."));
					}
					if (Seen.size() == Before) // untested (never so): such a circle was refused where it was made; this only keeps the walk from going round it
					{
						// untested: see above
						break; // a circle further on, refused where it was made
					}
				}
			}
		}
	}

	// A task starts in the first stage of its project. One of no project is seen by its assignees
	// alone, so it is its maker's unless it was given to somebody.
	STRATA_METHOD("create", OnCreate)
	Strata::FRecordset OnCreate_Implementation(Strata::FSuper Super, Strata::FVals Vals)
	{
		if (!Vals.Get("project_id").IsNull() && !Vals.Has("stage_id"))
		{
			const Strata::FRecordset First = FirstStage(Vals.Get("project_id"));
			if (!First.IsEmpty()) // untested (always so): a link to the number 0 is no link
			{
				Vals.Set("stage_id", Strata::FValue::Ref(First.Id()));
			}
		}
		else if (Vals.Get("project_id").IsNull() && !Vals.Has("user_ids") && Env().Uid() > 1)
		{
			const st_id Maker = Env().Uid();
			Vals.Set("user_ids", Strata::FValue::Ids({Maker}));
		}
		const Strata::FRecordset Made = Super(Vals);
		UpdateStateAndEndingDate(Made, Vals);
		return Made;
	}

	// Odoo's rules of a task's state: in another stage it is in progress again, while something it
	// waits for is open it is waiting, and one that is over keeps when that was. In another
	// project it starts in that project's first stage.
	STRATA_METHOD("write", OnWrite)
	bool OnWrite_Implementation(Strata::FSuper Super, Strata::FVals Vals)
	{
		std::vector<st_id> Misfits;
		Strata::FRecordset Start;
		if (!Vals.Get("project_id").IsNull() && !Vals.Has("stage_id"))
		{
			const Strata::FRecordset First = FirstStage(Vals.Get("project_id"));
			for (FProjectTask& Task : *this)
			{
				const Strata::FDomain Fits{{"id", ST_EQ, Task.Get("stage_id")}, {"project_ids", ST_EQ, Vals.Get("project_id")}};
				if (!First.IsEmpty() && Strata::Base::SearchCount(Env()["project.task.type"], Fits) == 0)
				{
					Misfits.push_back(Task.Id());
				}
			}
			Start = First;
		}
		const std::vector<st_id> Waited = Vals.Has("dependent_ids") ? Sudo().Mapped("dependent_ids").Ids() : std::vector<st_id>();
		const bool bDone = Super(Vals);
		UpdateStateAndEndingDate(*this, Vals);
		SettleOnes(Env()["project.task"].Browse(Waited));
		if (!Misfits.empty())
		{ // only those whose stage the new project does not have
			Strata::Base::Write(Env()["project.task"].Browse(Misfits), Env().Vals({{"stage_id", Strata::FValue::Ref(Start.Id())}}));
		}
		return bDone;
	}

	// What waited for a task that is deleted waits for it no longer.
	STRATA_METHOD("unlink", OnUnlink)
	bool OnUnlink_Implementation(Strata::FSuper Super)
	{
		const std::vector<st_id> Waited = Sudo().Mapped("dependent_ids").Ids();
		const bool bDone = Super();
		SettleOnes(Env().Sudo()["project.task"].Browse(Waited).Exists());
		return bDone;
	}

private:
	Strata::FRecordset FirstStage(const Strata::FValue& Project) const
	{
		return Strata::Base::Search(Env()["project.task.type"], Strata::FDomain{{"project_ids", ST_EQ, Project}}.Limit(1));
	}

	// Brings the state and the ending date of these tasks in line with what was just written, then
	// the state of the tasks that wait for them. It ends there: whether a task is over is only ever
	// said by a person, so what settling changes on one never matters to the next.
	static void UpdateStateAndEndingDate(const Strata::FRecordset& Tasks, const Strata::FVals& Written)
	{
		const bool bState = Written.Has("state"), bStage = Written.Has("stage_id"), bBlocks = Written.Has("dependent_ids");
		if (bState || bStage || Written.Has("depend_on_ids")) // untested (always so): what is settled already stays as it is
		{
			SettleOnes(Tasks, bStage && !bState);
		}
		if (bState || bBlocks) // untested (always so): what is settled already stays as it is
		{
			SettleOnes(Tasks.Sudo().Mapped("dependent_ids"));
		}
	}

	// `bMoved`: they were just put in another stage, where a task is in progress again.
	static void SettleOnes(const Strata::FRecordset& Tasks, bool bMoved = false)
	{
		for (uint32_t Index = 0; Index < Tasks.Num(); ++Index)
		{
			const Strata::FRecordset Task = Tasks[Index].Sudo();
			const std::string Is(Task.Get("state").AsStr());
			std::string Becomes = Is;
			if (!Project::IsClosedState(Is))
			{
				const Strata::FRecordset Before = Task.Mapped("depend_on_ids");
				bool bWaits = false;
				for (uint32_t At = 0; At < Before.Num(); ++At)
				{
					bWaits = bWaits || !Project::IsClosedState(Before[At].Get("state").AsStr());
				}
				Becomes = bWaits ? Project::Waiting : (Is == Project::Waiting || bMoved) ? Project::InProgress
				                                                                         : std::string_view(Is);
			}
			const bool bOver = Project::IsClosedState(Becomes);
			Strata::FVals Values = Task.Env().Vals();
			if (Becomes != Is)
			{
				Values.Set("state", Becomes);
			}
			if (bOver == Task.Get("date_end").IsNull())
			{
				Values.Set("date_end", bOver ? Strata::FValue(Strata::FDatetimeValue::Now()) : Strata::FValue());
			}
			if (Values.Num() > 0) // untested: writing nothing changes nothing
			{
				Strata::Base::Write(Task, Values);
			}
		}
	}
};

#undef LOCTEXT_NAMESPACE
