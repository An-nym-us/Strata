// The project app: who sees a project and its tasks, how a task's state follows its stage and what
// it waits for, and what a board asks of the server (its columns, and records put in a new order).
#include "worlds/LoginWorld.h"

using namespace Strata;

// The sample app's methods.
static const TMethod<void(int64_t)> Fill{"fill_tasks"};
static const TMethod<void()> MakeSamples{"_make_samples"};

// Two projects, one open to every project user and one to the people invited, with two stages;
// a manager and two users, of which Ann is invited to the closed one.
// An app that finds tasks by the one they stand below, whoever asks.
static TMethod<void()> NotBelow{"_t_not_below"};
static TMethod<FValue(int64_t, FValue)> SearchBelow{"_t_search_below"};
static TMethod<FValue(int64_t, FValue)> SearchWithin{"_t_search_within"};
STRATA_STATIC_APP(AppTbelow, "tbelow", "1.0", "project")
{
	App.Extend("project.task").Field("t_below", Integer().Compute(NotBelow).Search("_t_search_below")).Method(NotBelow, [](TCall<void()>&) {}).Method(SearchBelow, [](TCall<FValue(int64_t, FValue)>& Self, int64_t, FValue Top)
	{ return Self.Env().Hold(FDomain{{"id", ST_CHILD_OF, Top.AsInt()}}); });
	// Places, one within another, that only administrators may look at; a task says where it is, and is found by that.
	App.Model("t.place").Field("name", Char()).Field("parent_id", Many2one("t.place"));
	App.Extend("project.task").Field("t_place_id", Many2one("t.place")).Field("t_within", Integer().Compute(NotBelow).Search("_t_search_within")).Method(SearchWithin, [](TCall<FValue(int64_t, FValue)>& Self, int64_t, FValue Top)
	{ return Self.Env().Hold(FDomain{{"t_place_id", ST_CHILD_OF, Top.AsInt()}}); });
}

struct FProjectWorld
{
	st_id Boss = 0, Ann = 0, Ben = 0;
	st_id Open = 0, Closed = 0;
	st_id ToDo = 0, Done = 0;
	st_id OpenTask = 0, ClosedTask = 0, BensTask = 0, BensOwn = 0; // BensTask is in the closed project, BensOwn in none

	explicit FProjectWorld(const std::vector<std::string>& Apps = {"project"})
	{
		Begin(Apps);
		AsSystem([&](FEnv& Env)
		{
			const FRecordset User = Env.Ref("project.group_project_user"), Manager = Env.Ref("project.group_project_manager");
			const auto Person = [&](const char* Login, const FRecordset& Role)
			{ return Base::Create(Env["res.users"], Env.Vals({{"name", Login}, {"login", Login}, {"group_ids", FValue::Ids(Role)}})).Id(); };
			Boss = Person("boss", Manager);
			Ann = Person("ann", User);
			Ben = Person("ben", User);
			const auto Stage = [&](const char* Name, int At)
			{ return Base::Create(Env["project.task.type"], Env.Vals({{"name", Name}, {"sequence", At}})).Id(); };
			Done = Stage("Done", 2);
			ToDo = Stage("To Do", 1);
			const auto Project = [&](const char* Name, const char* Who)
			{ return Base::Create(Env["project.project"], Env.Vals({{"name", Name}, {"privacy_visibility", Who}, {"member_ids", FValue::Ids({Ann})}, {"type_ids", FValue::Ids({ToDo, Done})}})).Id(); };
			Open = Project("Open", "employees");
			Closed = Project("Closed", "followers");
			OpenTask = Task(Env, "open", Open);
			ClosedTask = Task(Env, "closed", Closed);
			BensTask = Task(Env, "ben's", Closed, {Ben});
			BensOwn = Task(Env, "ben's own", 0, {Ben});
			Env.Commit();
		});
	}
	static st_id Task(const FEnv& Env, const char* Name, st_id Project, const std::vector<st_id>& Whose = {})
	{
		return Base::Create(Env["project.task"], Env.Vals({{"name", Name}, {"project_id", Project ? FValue::Ref(Project) : FValue()}, {"user_ids", FValue::Ids(Whose)}})).Id();
	}
	// The records of a model that person finds.
	static std::vector<st_id> Finds(st_id Uid, const char* Model)
	{
		const Host::FEnvPtr Handle = Host::NewEnvAs(Uid);
		const FEnv Env(Handle.get());
		return Sorted(Base::Search(Env[Model], FDomain()).Ids());
	}
};

static std::string StateOf(const FEnv& Env, st_id Task)
{
	return std::string(Env["project.task"].Browse({Task}).Get("state").AsStr());
}

static void AccessTests()
{
	Run("project: a closed project and its tasks are seen by the invited, the assigned and the managers", [&]
	{
		const FProjectWorld World;
		CHECK_EQ(FProjectWorld::Finds(World.Boss, "project.project"), Sorted({World.Open, World.Closed}));
		CHECK_EQ(FProjectWorld::Finds(World.Ann, "project.project"), Sorted({World.Open, World.Closed}));
		CHECK_EQ(FProjectWorld::Finds(World.Ben, "project.project"), Sorted({World.Open}));
		CHECK_EQ(FProjectWorld::Finds(World.Boss, "project.task"), Sorted({World.OpenTask, World.ClosedTask, World.BensTask})); // a task of no project is its assignee's own
		CHECK_EQ(FProjectWorld::Finds(World.Ann, "project.task"), Sorted({World.OpenTask, World.ClosedTask, World.BensTask}));
		CHECK_EQ(FProjectWorld::Finds(World.Ben, "project.task"), Sorted({World.OpenTask, World.BensTask, World.BensOwn}));
	});

	Run("project: a search in the tree of tasks goes only by way of tasks one may see", [&]
	{
		const FProjectWorld World({"project", "tbelow"});
		st_id Top = 0, Middle = 0;
		AsSystem([&](FEnv& Env) { // ben's task stands under two he does not see, and one of his own under it
			Top = FProjectWorld::Task(Env, "top", World.Closed);
			Middle = FProjectWorld::Task(Env, "middle", World.Closed);
			Base::Write(Env["project.task"].Browse({Middle}), Env.Vals({{"parent_id", FValue::Ref(Top)}}));
			Base::Write(Env["project.task"].Browse({World.BensTask}), Env.Vals({{"parent_id", FValue::Ref(Middle)}}));
			Base::Write(Env["project.task"].Browse({World.BensOwn}), Env.Vals({{"parent_id", FValue::Ref(World.BensTask)}}));
			Env.Commit();
		});
		const auto Finds = [](st_id Who, const char* Field, st_op Sign, st_id Of)
		{
			const Host::FEnvPtr Handle = Host::NewEnvAs(Who);
			const FEnv Env(Handle.get());
			return Sorted(Base::Search(Env["project.task"], FDomain{{Field, Sign, FValue::Ref(Of)}}).Ids());
		};
		const std::vector<st_id> None;
		for (const st_id Hidden : {Top, Middle, st_id(987654)})
		{ // that there is one is not told
			CHECK_EQ(Finds(World.Ben, "id", ST_CHILD_OF, Hidden), None);
			CHECK_EQ(Finds(World.Ben, "parent_id", ST_CHILD_OF, Hidden), None);
			CHECK_EQ(Finds(World.Ben, "id", ST_PARENT_OF, Hidden), None);
		}
		CHECK_EQ(Finds(World.Ben, "id", ST_CHILD_OF, World.BensTask), Sorted({World.BensTask, World.BensOwn}));
		CHECK_EQ(Finds(World.Ben, "id", ST_PARENT_OF, World.BensOwn), Sorted({World.BensTask, World.BensOwn}));
		{ // an app's own search may go by way of any, and tells of those ben may see
			const Host::FEnvPtr Handle = Host::NewEnvAs(World.Ben);
			const FEnv Env(Handle.get());
			CHECK_EQ(Sorted(Base::Search(Env["project.task"], FDomain{{"t_below", ST_EQ, static_cast<int64_t>(Top)}}).Ids()), Sorted({World.BensTask, World.BensOwn}));
			// Also of a tree nobody may look at but the app. Ben's own words get no answer from it.
			int64_t House = 0;
			AsSystem([&](FEnv& System)
			{
				const FRecordset Outer = Base::Create(System["t.place"], System.Vals({{"name", "house"}}));
				const FRecordset Inner = Base::Create(System["t.place"], System.Vals({{"name", "room"}, {"parent_id", FValue::Ref(Outer.Id())}}));
				Base::Write(System["project.task"].Browse({World.BensOwn}), System.Vals({{"t_place_id", FValue::Ref(Inner.Id())}}));
				House = Outer.Id();
				System.Commit();
			});
			const Host::FEnvPtr Later = Host::NewEnvAs(World.Ben);
			const FEnv Now(Later.get());
			CHECK_EQ(Base::Search(Now["project.task"], FDomain{{"t_within", ST_EQ, House}}).Ids(), std::vector<st_id>{World.BensOwn});
			CHECK_ACCESS("t.place", Base::Search(Now["project.task"], FDomain{{"t_place_id", ST_CHILD_OF, FValue::Ref(House)}}));
		}
		CHECK_EQ(Finds(World.Ann, "id", ST_CHILD_OF, Top), Sorted({Top, Middle, World.BensTask})); // what is ben's own is not hers to see
		AsSystem([&](FEnv& Env) {                                                                  // a hidden one in the middle: what is below it is not told to stand below the one above
			Base::Write(Env["project.task"].Browse({Top}), Env.Vals({{"user_ids", FValue::Ids({World.Ben})}}));
			Env.Commit();
		});
		CHECK_EQ(Finds(World.Ben, "id", ST_CHILD_OF, Top), Sorted({Top}));
	});

	Run("project: a task made in no project is its maker's, unless it was given to somebody", [&]
	{
		const FProjectWorld World;
		const Host::FEnvPtr Handle = Host::NewEnvAs(World.Ann);
		const FEnv Env(Handle.get());
		const auto Whose = [&](std::initializer_list<std::pair<std::string_view, FValue>> Values)
		{ return Base::Create(Env["project.task"], Env.Vals(Values)).Mapped("user_ids").Ids(); };
		CHECK_EQ(Whose({{"name", "mine"}}), std::vector<st_id>{World.Ann});
		CHECK_EQ(Whose({{"name", "mine too"}, {"project_id", FValue()}}), std::vector<st_id>{World.Ann});
		CHECK_EQ(Whose({{"name", "the team's"}, {"project_id", FValue::Ref(World.Open)}}), std::vector<st_id>{});
		AsSystem([&](FEnv& SystemEnv)
		{
			const auto Archived = SystemEnv.WithContext({{"active_test", false}}); // the system user is archived
			CHECK(Base::Create(SystemEnv["project.task"], SystemEnv.Vals({{"name", "the system's"}})).Mapped("user_ids").IsEmpty());
		});
	});
}

static void StateTests()
{
	Run("project: a task starts in its project's first stage, and is put there when it moves to another project", [&]
	{
		const FProjectWorld World;
		AsSystem([&](FEnv& Env)
		{
			const FRecordset Task = Env["project.task"].Browse({World.OpenTask});
			CHECK_EQ(Task.Get("stage_id").AsInt(), World.ToDo);
			const st_id Other = Base::Create(Env["project.task.type"], Env.Vals({{"name", "Only here"}})).Id();
			const st_id Elsewhere = Base::Create(Env["project.project"], Env.Vals({{"name", "Elsewhere"}, {"type_ids", FValue::Ids({Other})}})).Id();
			Base::Write(Task, Env.Vals({{"project_id", FValue::Ref(World.Closed)}}));
			CHECK_EQ(Task.Get("stage_id").AsInt(), World.ToDo); // that project has the stage as well
			Base::Write(Task, Env.Vals({{"project_id", FValue::Ref(Elsewhere)}}));
			CHECK_EQ(Task.Get("stage_id").AsInt(), Other);
			// Several at once: each whose stage is there as well keeps it.
			const FRecordset Both = Env["project.task"].Browse({World.ClosedTask, World.BensTask});
			Base::Write(Both[0], Env.Vals({{"stage_id", FValue::Ref(World.Done)}}));
			Base::Write(Both[1], Env.Vals({{"stage_id", FValue::Ref(Other)}}));
			Base::Write(Both, Env.Vals({{"project_id", FValue::Ref(World.Open)}}));
			CHECK(Both[0].Get("stage_id").AsInt() == World.Done && Both[1].Get("stage_id").AsInt() == World.ToDo);
		});
	});

	Run("project: a state follows the stage and what the task waits for, and the end is noted", [&]
	{
		const FProjectWorld World;
		AsSystem([&](FEnv& Env)
		{
			const FRecordset Tasks = Env["project.task"];
			const FRecordset First = Tasks.Browse({World.OpenTask}), Then = Tasks.Browse({World.ClosedTask});
			Base::Write(First, Env.Vals({{"state", "03_approved"}}));
			Base::Write(First, Env.Vals({{"name", "same stage"}}));
			CHECK_EQ(StateOf(Env, First.Id()), std::string("03_approved"));
			Base::Write(First, Env.Vals({{"stage_id", FValue::Ref(World.Done)}}));
			CHECK_EQ(StateOf(Env, First.Id()), std::string("01_in_progress")); // in another stage it is under way again
			Base::Write(Then, Env.Vals({{"depend_on_ids", FValue::Ids(First)}}));
			CHECK_EQ(StateOf(Env, Then.Id()), std::string("04_waiting_normal"));
			CHECK(First.Get("date_end").IsNull());
			Base::Write(First, Env.Vals({{"state", "1_done"}}));
			CHECK(!First.Get("date_end").IsNull());
			CHECK_EQ(StateOf(Env, Then.Id()), std::string("01_in_progress"));
			Base::Write(First, Env.Vals({{"stage_id", FValue::Ref(World.ToDo)}}));
			CHECK_EQ(StateOf(Env, First.Id()), std::string("1_done")); // what is over stays over, whatever column it is in
			Base::Write(First, Env.Vals({{"state", "01_in_progress"}}));
			CHECK(First.Get("date_end").IsNull());
			CHECK_EQ(StateOf(Env, Then.Id()), std::string("04_waiting_normal"));
			Base::Write(Then, Env.Vals({{"state", "1_canceled"}}));
			CHECK_EQ(StateOf(Env, Then.Id()), std::string("1_canceled")); // given up while it waited
		});
	});

	Run("project: a stage that was chosen stays, a project without stages gives none, and an ending is noted once", [&]
	{
		const FProjectWorld World;
		AsSystem([&](FEnv& Env)
		{
			const FRecordset Tasks = Env["project.task"];
			const st_id Bare = Base::Create(Env["project.project"], Env.Vals({{"name", "Bare"}})).Id();
			const auto StageOf = [&](st_id Id)
			{ return Tasks.Browse({Id}).Get("stage_id").AsInt(); };
			const FRecordset Chosen = Base::Create(Tasks, Env.Vals({{"name", "chosen"}, {"project_id", FValue::Ref(World.Open)}, {"stage_id", FValue::Ref(World.Done)}}));
			CHECK_EQ(StageOf(Chosen.Id()), World.Done);
			CHECK_EQ(StageOf(FProjectWorld::Task(Env, "bare", Bare)), 0);
			Base::Write(Chosen, Env.Vals({{"project_id", FValue::Ref(World.Closed)}})); // which has that stage too
			CHECK_EQ(StageOf(Chosen.Id()), World.Done);
			Base::Write(Chosen, Env.Vals({{"project_id", FValue::Ref(Bare)}}));
			CHECK_EQ(StageOf(Chosen.Id()), World.Done);
			Base::Write(Chosen, Env.Vals({{"project_id", FValue()}}));
			CHECK_EQ(StageOf(Chosen.Id()), World.Done);
			const st_id Elsewhere = Base::Create(Env["project.task.type"], Env.Vals({{"name", "Elsewhere"}})).Id();
			Base::Write(Chosen, Env.Vals({{"project_id", FValue::Ref(World.Open)}, {"stage_id", FValue::Ref(Elsewhere)}})); // both said: as said
			CHECK_EQ(StageOf(Chosen.Id()), Elsewhere);

			Base::Write(Chosen, Env.Vals({{"state", "1_done"}}));
			const FDatetimeValue Long = FDatetimeValue::Of(2020, 1, 1);
			Base::Write(Chosen, Env.Vals({{"date_end", Long}}));
			Base::Write(Chosen, Env.Vals({{"state", "1_canceled"}}));
			CHECK_EQ(Chosen.Get("date_end").AsDatetime().ToString(), Long.ToString()); // over it was already
			CHECK(Base::Create(Tasks, Env.Vals({{"name", "the system's"}})).Related("user_ids").IsEmpty());
		});
		const Host::FEnvPtr Handle = Host::NewEnvAs(World.Ann);
		const FEnv Env(Handle.get());
		CHECK_EQ(Base::Create(Env["project.task"], Env.Vals({{"name", "in a project"}, {"project_id", FValue::Ref(World.Open)}, {"stage_id", FValue::Ref(World.ToDo)}})).Related("user_ids").Num(), 0u); // only one of no project is its maker's
		CHECK_EQ(Base::Create(Env["project.task"], Env.Vals({{"name", "nobody's"}, {"user_ids", FValue::Ids({World.Ann, World.Ben})}})).Related("user_ids").Num(), 2u);
	});
	Run("project: tasks do not wait for each other in a circle, nor is one a part of itself", [&]
	{
		const FProjectWorld World;
		AsSystem([&](FEnv& Env)
		{
			const FRecordset& Tasks = Env["project.task"];
			const auto Links = [&](const char* Field, st_id From, const FValue& To)
			{ Base::Write(Tasks.Browse({From}), Env.Vals({{Field, To}})); };
			Links("depend_on_ids", World.OpenTask, FValue::Ids({World.ClosedTask}));
			Links("depend_on_ids", World.ClosedTask, FValue::Ids({World.BensTask}));
			CHECK_ERROR("depend on each other", Links("depend_on_ids", World.BensTask, FValue::Ids({World.OpenTask})));
			Env.Rollback();
			Links("parent_id", World.ClosedTask, FValue::Ref(World.BensTask));
			CHECK_ERROR("part of itself", Links("parent_id", World.BensTask, FValue::Ref(World.ClosedTask)));
		});
		// The same from the other side of the table, by a request of its own.
		const auto Write = [](st_id Task, const char* Values, std::initializer_list<st_id> Ids)
		{ return Post("/api/models/project.task/write", FJsonDoc{{"ids", {Task}}, {"values", ParseJsonWithIds(Values, Ids)}}).Status; };
		CHECK_EQ(Write(World.OpenTask, R"({"depend_on_ids": [#]})", {World.ClosedTask}), 200);
		CHECK_EQ(Write(World.OpenTask, R"({"dependent_ids": [#]})", {World.ClosedTask}), 422);
		// A circle that got into the table some other way stops nothing.
		Post("/api/models/project.task/write", ParseJsonWithIds(R"({"ids": [#], "values": {"depend_on_ids": []}})", {World.OpenTask}));
		AsSystem([&](FEnv& Env)
		{
			Core::Owner(Env.Raw())->Store().RelAdd({"task_dependencies_rel", "task_id", "depends_on_id"}, World.OpenTask, {World.ClosedTask});
			Core::Owner(Env.Raw())->Store().RelAdd({"task_dependencies_rel", "task_id", "depends_on_id"}, World.ClosedTask, {World.OpenTask});
			Env.Commit();
		});
		CHECK_EQ(Write(World.OpenTask, R"({"state": "1_done"})", {}), 200);
		CHECK_EQ(Write(World.OpenTask, R"({"state": "01_in_progress"})", {}), 200);
	});

	Run("project: many tasks that wait for many settle at once, and a blocker named from its own side or deleted counts", [&]
	{
		const FProjectWorld World;
		AsSystem([&](FEnv& Env)
		{
			const FRecordset Tasks = Env["project.task"];
			// Twenty-five layers of two, each waiting for both before it: every path is 2 to the 25th.
			std::vector<st_id> Before{World.OpenTask};
			for (int Layer = 0; Layer < 25; ++Layer)
			{
				const std::vector<st_id> Now{FProjectWorld::Task(Env, "one", World.Open), FProjectWorld::Task(Env, "two", World.Open)};
				Base::Write(Tasks.Browse(Now), Env.Vals({{"depend_on_ids", FValue::Ids(Before)}}));
				Before = Now;
			}
			CHECK_EQ(StateOf(Env, Before[0]), std::string("04_waiting_normal"));
			Base::Write(Tasks.Browse({World.OpenTask}), Env.Vals({{"state", "1_done"}}));
			CHECK_EQ(StateOf(Env, Before[0]), std::string("04_waiting_normal"));

			const st_id Blocker = FProjectWorld::Task(Env, "blocker", World.Open), Waits = FProjectWorld::Task(Env, "waits", World.Open);
			Base::Write(Tasks.Browse({Blocker}), Env.Vals({{"dependent_ids", FValue::Ids({Waits})}}));
			CHECK_EQ(StateOf(Env, Waits), std::string("04_waiting_normal"));
			Base::Write(Tasks.Browse({Blocker}), Env.Vals({{"dependent_ids", FValue::Ids({})}}));
			CHECK_EQ(StateOf(Env, Waits), std::string("01_in_progress"));
			Base::Write(Tasks.Browse({Waits}), Env.Vals({{"depend_on_ids", FValue::Ids({Blocker})}}));
			CHECK_EQ(StateOf(Env, Waits), std::string("04_waiting_normal"));
			// One of two is enough, whichever comes first.
			const st_id Second = FProjectWorld::Task(Env, "second", World.Open);
			Base::Write(Tasks.Browse({Waits}), Env.Vals({{"depend_on_ids", FValue::Ids(std::vector<st_id>{Blocker, Second})}}));
			for (const auto& [Over, Open] : {std::pair{Blocker, Second}, std::pair{Second, Blocker}})
			{
				Base::Write(Tasks.Browse({Open}), Env.Vals({{"state", "01_in_progress"}}));
				Base::Write(Tasks.Browse({Over}), Env.Vals({{"state", "1_done"}}));
				CHECK_EQ(StateOf(Env, Waits), std::string("04_waiting_normal"));
			}
			Base::Write(Tasks.Browse({Waits}), Env.Vals({{"depend_on_ids", FValue::Ids({Blocker})}}));
			Base::Unlink(Tasks.Browse({Blocker}));
			CHECK_EQ(StateOf(Env, Waits), std::string("01_in_progress"));
		});
	});

	Run("project: deleting a blocker frees the tasks it blocks even when the deleter cannot see them", [&]
	{
		const FProjectWorld World;
		AsSystem([&](FEnv& Env)
		{
			Base::Write(Env["project.task"].Browse({World.ClosedTask}), Env.Vals({{"depend_on_ids", FValue::Ids({World.BensTask})}}));
			CHECK_EQ(StateOf(Env, World.ClosedTask), std::string("04_waiting_normal"));
			Env.Commit();
		});
		{
			const Host::FEnvPtr Handle = Host::NewEnvAs(World.Ben);
			const FEnv Env(Handle.get());
			CHECK_EQ(Sorted(Base::Search(Env["project.task"], FDomain()).Ids()), Sorted({World.OpenTask, World.BensTask, World.BensOwn}));
			Base::Unlink(Env["project.task"].Browse({World.BensTask})); // ClosedTask, which waited for it, is hidden from Ben
			Env.Commit();
		}
		AsSystem([&](FEnv& Env)
		{
			const FRecordset Freed = Env["project.task"].Browse({World.ClosedTask});
			CHECK_EQ(Freed.Get("state").AsStr(), "01_in_progress");
			CHECK(Freed.Get("date_end").IsNull());
		});
	});

	Run("project: a stage in use is not deleted, and the refusal counts only the tasks one may see", [&]
	{
		const FProjectWorld World;
		const auto Refusal = [&](st_id Uid)
		{
			const Host::FEnvPtr Handle = Host::NewEnvAs(Uid);
			const FEnv Env(Handle.get());
			try
			{
				Base::Unlink(Env["project.task.type"].Browse({World.Done}));
			}
			catch (const FError& Error)
			{
				return std::string(Error.what());
			}
			return std::string("deleted");
		};
		AsSystem([&](FEnv& Env)
		{
			Base::Write(Env["project.task"].Browse({World.ClosedTask}), Env.Vals({{"stage_id", FValue::Ref(World.Done)}}));
			Env.Commit();
		});
		CHECK_EQ(Refusal(World.Ben), std::string("cannot delete this Task Stage: it is still in use"));
		CHECK_EQ(Refusal(World.Ann), std::string("cannot delete this Task Stage: 1 Task record still refers to it through 'Stage'"));
	});

	Run("project: a project counts its tasks and those not over", [&]
	{
		const FProjectWorld World;
		AsSystem([&](FEnv& Env)
		{
			Base::Write(Env["project.task"].Browse({World.ClosedTask}), Env.Vals({{"state", "1_done"}}));
			const FRecordset Project = Env["project.project"].Browse({World.Closed});
			CHECK_EQ(Project.Get("task_count").AsInt(), 2);
			CHECK_EQ(Project.Get("open_task_count").AsInt(), 1);
			CHECK_EQ(Env["project.project"].Browse({World.Open}).Get("open_task_count").AsInt(), 1);
		});
	});

	Run("project: writing a task's other fields leaves its stage alone, even when a stage belongs to no project", [&]
	{
		const FProjectWorld World;
		AsSystem([&](FEnv& Env)
		{
			const FRecordset Tasks = Env["project.task"];
			// Stages nobody claimed: a write that names no project must not pick one.
			Base::Create(Env["project.task.type"], Env.Vals({{"name", "Loose"}, {"sequence", 0}}));
			Base::Create(Env["project.task.type"], Env.Vals({{"name", "Loose again"}, {"sequence", 0}}));
			const FRecordset Task = Tasks.Browse({World.OpenTask});
			Base::Write(Task, Env.Vals({{"name", "renamed"}}));
			CHECK_EQ(std::string(Task.Get("name").AsStr()), std::string("renamed"));
			CHECK_EQ(Task.Get("stage_id").AsInt(), World.ToDo);
			Base::Write(Task, Env.Vals({{"state", "03_approved"}}));
			CHECK_EQ(StateOf(Env, Task.Id()), std::string("03_approved"));
			CHECK_EQ(Task.Get("stage_id").AsInt(), World.ToDo);
			Base::Write(Task, Env.Vals({{"project_id", FValue()}, {"name", "no project"}}));
			CHECK(Task.Get("project_id").IsNull());
			CHECK_EQ(Task.Get("stage_id").AsInt(), World.ToDo);
			// A task without a stage gains none either.
			const st_id Bare = FProjectWorld::Task(Env, "bare", 0);
			CHECK_EQ(Tasks.Browse({Bare}).Get("stage_id").AsInt(), 0);
			Base::Write(Tasks.Browse({Bare}), Env.Vals({{"name", "still bare"}}));
			CHECK_EQ(Tasks.Browse({Bare}).Get("stage_id").AsInt(), 0);
		});
	});

	Run("project: a stage named together with a move to another project is kept, not the project's first stage", [&]
	{
		const FProjectWorld World;
		AsSystem([&](FEnv& Env)
		{
			const FRecordset Tasks = Env["project.task"];
			const st_id First = Base::Create(Env["project.task.type"], Env.Vals({{"name", "First"}, {"sequence", 1}})).Id();
			const st_id Chosen = Base::Create(Env["project.task.type"], Env.Vals({{"name", "Chosen"}, {"sequence", 2}})).Id();
			const st_id Elsewhere = Base::Create(Env["project.project"], Env.Vals({{"name", "Elsewhere"}, {"type_ids", FValue::Ids({First, Chosen})}})).Id();
			// The old stage is not Elsewhere's, so a move without a stage would choose First.
			Base::Write(Tasks.Browse({World.OpenTask}), Env.Vals({{"project_id", FValue::Ref(Elsewhere)}, {"stage_id", FValue::Ref(Chosen)}}));
			CHECK_EQ(Tasks.Browse({World.OpenTask}).Get("project_id").AsInt(), Elsewhere);
			CHECK_EQ(Tasks.Browse({World.OpenTask}).Get("stage_id").AsInt(), Chosen);
			// Even a stage Elsewhere does not list is kept when it was named as well.
			Base::Write(Tasks.Browse({World.ClosedTask}), Env.Vals({{"project_id", FValue::Ref(Elsewhere)}, {"stage_id", FValue::Ref(World.Done)}}));
			CHECK_EQ(Tasks.Browse({World.ClosedTask}).Get("stage_id").AsInt(), World.Done);
			// Without a stage named, the move still chooses the first.
			Base::Write(Tasks.Browse({World.BensTask}), Env.Vals({{"project_id", FValue::Ref(Elsewhere)}}));
			CHECK_EQ(Tasks.Browse({World.BensTask}).Get("stage_id").AsInt(), First);
		});
	});
}

static void FilterTests()
{
	Run("project: the filters of the task list ask for what they say", [&]
	{
		const FProjectWorld World;
		const auto Found = [&](const char* Domain, std::initializer_list<st_id> Ids)
		{
			std::vector<st_id> Out;
			const FRemote Got = Post("/api/models/project.task/search", {{"domain", ParseJsonWithIds(Domain, Ids)}});
			for (const FJsonDoc& Id : Got.Body["ids"])
			{
				Out.push_back(Id.get<st_id>());
			}
			return Sorted(Out);
		};
		CHECK_EQ(Found(R"([["user_ids", "=", false]])", {}), Sorted({World.OpenTask, World.ClosedTask}));
		CHECK_EQ(Found(R"([["user_ids", "=", null]])", {}), Sorted({World.OpenTask, World.ClosedTask}));
		CHECK_EQ(Found(R"([["user_ids", "!=", false]])", {}), Sorted({World.BensTask}));
		REFUSED("/api/models/project.task/search", R"({"domain": [["user_ids", "=", true]]})", 422, "takes a record id or a list of them");
		// One id stands for a list of one.
		CHECK_EQ(Found(R"([["user_ids", "in", #]])", {World.Ben}), Sorted({World.BensTask}));
		CHECK_EQ(Found(R"([["user_ids", "not in", #]])", {World.Ben}), Sorted({World.OpenTask, World.ClosedTask}));
	});
}

static void BoardTests()
{
	Run("boards: grouping with \"expand\" gives every column of the project, empty ones too, and which start folded", [&]
	{
		const FProjectWorld World;
		AsSystem([&](FEnv& Env)
		{
			Base::Write(Env["project.task.type"].Browse({World.Done}), Env.Vals({{"fold", true}}));
			Base::Create(Env["project.task.type"], Env.Vals({{"name", "Of no project"}})); // a stage of no project has a column only with a card in it
			Base::Write(Env["project.task"].Browse({World.BensTask}), Env.Vals({{"stage_id", FValue()}}));
			Env.Commit();
		});
		const auto Columns = [&](const char* Body, std::initializer_list<st_id> Ids)
		{ return Post("/api/models/project.task/read_group", ParseJsonWithIds(Body, Ids)).Body; };
		const FJsonDoc Board = Columns(R"({"domain": [["project_id", "=", #]], "groupby": ["stage_id"], "aggregates": ["__count", "allocated_hours:sum"], "expand": true})", {World.Closed});
		CHECK_EQ(Board["groups"], ParseJsonWithIds(R"([[null, 1, 0.0], [[#, "To Do"], 1, 0.0], [[#, "Done"], 0, null]])", {World.ToDo, World.Done}));
		CHECK_EQ(Board["folded"], ParseJsonWithIds("[#]", {World.Done}));
		// With no one project named: the stages of every project the user may read, once each, in their order.
		const FJsonDoc All = Columns(R"({"domain": ["|", ["project_id", "=", #], ["project_id", "=", #]], "groupby": ["stage_id"], "expand": true})", {World.Open, World.Closed});
		CHECK_EQ(All["groups"], ParseJsonWithIds(R"([[null, 1], [[#, "To Do"], 2], [[#, "Done"], 0]])", {World.ToDo, World.Done}));
		CHECK_EQ(All["folded"], ParseJsonWithIds("[#]", {World.Done}));
		const FJsonDoc Plain = Columns(R"({"domain": [["project_id", "=", #]], "groupby": ["state"], "expand": true})", {World.Closed});
		CHECK_EQ(Plain["groups"], ParseJsonWithIds(R"([["01_in_progress", 2]])", {}));
		CHECK(!Columns(R"({"groupby": ["stage_id"], "expand": false})", {}).contains("folded"));
		const char* const Path = "/api/models/project.task/read_group";
		REFUSED(Path, R"({"groupby": ["stage_id"], "expand": 1})", 400, "\"expand\" is true or false");
		REFUSED(Path, R"({"groupby": ["stage_id"], "expand": true, "limit": 5})", 400, "\"expand\" is true or false");
		REFUSED(Path, R"({"groupby": ["stage_id"], "expand": true, "offset": 5})", 400, "\"expand\" is true or false");
		REFUSED(Path, R"({"groupby": ["stage_id", "state"], "expand": true})", 400, "for one \"groupby\"");
		REFUSED(Path, R"({"groupby": [], "expand": true})", 400, "for one \"groupby\"");
	});

	Run("boards: a board without one project gives the stages of every project its reader may use, each once", [&]
	{
		const FProjectWorld World;
		st_id Shared = 0, Alone = 0, Hidden = 0, Foreign = 0;
		AsSystem([&](FEnv& Env)
		{
			Base::Write(Env["project.task.type"].Browse({World.Done}), Env.Vals({{"fold", true}}));
			Shared = Base::Create(Env["project.task.type"], Env.Vals({{"name", "Shared"}, {"sequence", 3}})).Id();
			Alone = Base::Create(Env["project.task.type"], Env.Vals({{"name", "Loose"}, {"sequence", 0}})).Id();
			Hidden = Base::Create(Env["project.task.type"], Env.Vals({{"name", "Hidden"}, {"sequence", 4}})).Id();
			Foreign = Base::Create(Env["project.task.type"], Env.Vals({{"name", "Foreign"}, {"sequence", 5}})).Id();
			const st_id Currency = Env["res.company"].Browse({Env.Ref("base.main_company").Id()}).Get("currency_id").AsInt();
			const st_id South = Base::Create(Env["res.company"], Env.Vals({{"name", "South"}, {"currency_id", FValue::Ref(Currency)}})).Id();
			Base::Write(Env["project.project"].Browse({World.Open, World.Closed}), Env.Vals({{"type_ids", FValue::Ids(&Shared, 1, ST_IDS_ADD)}}));
			Base::Write(Env["project.project"].Browse({World.Closed}), Env.Vals({{"type_ids", FValue::Ids(&Hidden, 1, ST_IDS_ADD)}}));
			Base::Create(Env["project.project"], Env.Vals({{"name", "Abroad"}, {"company_id", FValue::Ref(South)}, {"privacy_visibility", "employees"}, {"type_ids", FValue::Ids({Foreign})}}));
			Base::Write(Env["res.users"].Browse({World.Ann, World.Ben}), Env.Vals({{"password", "their own password"}, {"must_change_password", false}}));
			Env.Commit();
		});
		const Server::FHeaders Ann = LogIn("ann", "their own password"), Ben = LogIn("ben", "their own password");
		CHECK(!Ann.empty() && !Ben.empty());
		const auto Board = [](const Server::FHeaders& Who, const FJsonDoc& Domain)
		{
			const FRemote Answer = On(Who, "project.task", "read_group", {{"domain", Domain}, {"groupby", {"stage_id"}}, {"expand", true}});
			CHECK_EQ(Answer.Status, 200);
			return Answer.Body;
		};
		const FJsonDoc OpenTasks = ParseJsonWithIds(R"([["state", "not in", ["1_done", "1_canceled"]]])", {});
		// Ben reads Open only: the stages of Closed and of the other company's project do not show.
		const FJsonDoc Mine = Board(Ben, OpenTasks);
		CHECK_EQ(Mine["groups"], ParseJsonWithIds(R"([[null, 1], [[#, "To Do"], 2], [[#, "Done"], 0], [[#, "Shared"], 0]])", {World.ToDo, World.Done, Shared}));
		CHECK_EQ(Mine["folded"], ParseJsonWithIds("[#]", {World.Done}));
		// Ann reads Open and Closed: Shared, used by both, is one column, and Closed's Hidden shows to her alone.
		const FJsonDoc All = Board(Ann, OpenTasks);
		CHECK_EQ(All["groups"], ParseJsonWithIds(R"([[[#, "To Do"], 3], [[#, "Done"], 0], [[#, "Shared"], 0], [[#, "Hidden"], 0]])", {World.ToDo, World.Done, Shared, Hidden}));
		CHECK_EQ(All["folded"], ParseJsonWithIds("[#]", {World.Done}));
		// One project named: only its stages, in their order.
		const FJsonDoc Closed = Board(Ann, ParseJsonWithIds(R"([["project_id", "=", #]])", {World.Closed}));
		CHECK_EQ(Closed["groups"], ParseJsonWithIds(R"([[[#, "To Do"], 2], [[#, "Done"], 0], [[#, "Shared"], 0], [[#, "Hidden"], 0]])", {World.ToDo, World.Done, Shared, Hidden}));
		CHECK_EQ(Closed["folded"], ParseJsonWithIds("[#]", {World.Done}));
		const FJsonDoc Open = Board(Ben, ParseJsonWithIds(R"([["project_id", "=", #]])", {World.Open}));
		CHECK_EQ(Open["groups"], ParseJsonWithIds(R"([[[#, "To Do"], 1], [[#, "Done"], 0], [[#, "Shared"], 0]])", {World.ToDo, World.Done, Shared}));
		// Ben names Closed, which he may not read: no column of it, not even its name, shows to him.
		const FJsonDoc NotHis = Board(Ben, ParseJsonWithIds(R"([["project_id", "=", #]])", {World.Closed}));
		CHECK(!Has(NotHis.dump(), "Hidden"));
		// For Ann, Open's own stages do not include the Hidden stage of Closed, which she may read as well.
		const FJsonDoc OpenOnly = Board(Ann, ParseJsonWithIds(R"([["project_id", "=", #]])", {World.Open}));
		CHECK_EQ(OpenOnly["groups"], ParseJsonWithIds(R"([[[#, "To Do"], 1], [[#, "Done"], 0], [[#, "Shared"], 0]])", {World.ToDo, World.Done, Shared}));
		// A filter or a search beside the project's own condition keeps its stages as the columns.
		const FJsonDoc Filtered = Board(Ben, ParseJsonWithIds(R"([["project_id", "=", #], ["user_ids", "in", [#]]])", {World.Open, World.Ben}));
		CHECK_EQ(Filtered["groups"], ParseJsonWithIds(R"([[[#, "To Do"], 0], [[#, "Done"], 0], [[#, "Shared"], 0]])", {World.ToDo, World.Done, Shared}));
		CHECK_EQ(Filtered["folded"], ParseJsonWithIds("[#]", {World.Done}));
		const FJsonDoc Searched = Board(Ben, ParseJsonWithIds(R"([["project_id", "=", #], ["name", "ilike", "open"]])", {World.Open}));
		CHECK_EQ(Searched["groups"], ParseJsonWithIds(R"([[[#, "To Do"], 1], [[#, "Done"], 0], [[#, "Shared"], 0]])", {World.ToDo, World.Done, Shared}));
		// A stage no project uses is left out until a task is in it.
		AsSystem([&](FEnv& Env)
		{
			Base::Create(Env["project.task"], Env.Vals({{"name", "in no project"}, {"stage_id", FValue::Ref(Alone)}, {"user_ids", FValue::Ids({World.Ben})}}));
			Env.Commit();
		});
		const FJsonDoc WithLoose = Board(Ben, OpenTasks);
		CHECK_EQ(WithLoose["groups"], ParseJsonWithIds(R"([[null, 1], [[#, "Loose"], 1], [[#, "To Do"], 2], [[#, "Done"], 0], [[#, "Shared"], 0]])", {Alone, World.ToDo, World.Done, Shared}));
	});

	Run("calendars: a calendar or a Gantt view names fields that can say when, and a model with such fields has one by itself", [&]
	{
		const FProjectWorld World;
		AsSystem([&](FEnv& Env)
		{
			const auto View = [&](const char* Model, const char* Type, const std::string& Attributes)
			{ Base::Create(Env["ir.ui.view"], Env.Vals({{"name", "trial"}, {"model", Model}, {"type", Type}, {"arch_db", "<" + std::string(Type) + " " + Attributes + "/>"}})); };
			const auto Task = [&](const char* Type, const std::string& More)
			{ View("project.task", Type, "date_start=\"planned_date_begin\" " + More); };
			Task("calendar", "");
			Task("calendar", R"(date_delay="allocated_hours" color="stage_id" mode="week" all_day="active")");
			Task("gantt", R"(date_stop="date_deadline" progress="color" default_scale="hour" dependency_field="depend_on_ids" dependency_inverted_field="dependent_ids")");
			const auto Refused = [&](const char* Type, const std::string& More, const char* Says)
			{
				CHECK_ERROR(Says, Task(Type, More));
				Env.Rollback();
			};
			Refused("gantt", "", "date_stop=\"\" names no field of 'project.task'");
			Refused("calendar", R"(date_stop="nothing")", "date_stop=\"nothing\" names no field");
			Refused("calendar", R"(date_stop="name")", "date_stop=\"name\" is not a stored date or moment");
			Refused("calendar", R"(date_delay="name")", "is not a stored number of hours");
			Refused("calendar", R"(all_day="name")", "is not a stored yes or no");
			Refused("calendar", R"(color="user_ids")", "is not a whole number, a choice or a link to one record");
			Refused("gantt", R"(date_stop="date_deadline" progress="state")", "progress=\"state\" is not a number");
			Refused("gantt", R"(date_stop="date_deadline" dependency_field="tag_ids")", "is not a list of records of the same model");
			Refused("gantt", R"(date_stop="date_deadline" dependency_inverted_field="child_ids")", "is not a list of records of the same model");
			Refused("calendar", R"(mode="decade")", "mode=\"decade\" is none of year");
			Refused("gantt", R"(date_stop="date_deadline" default_scale="decade")", "default_scale=\"decade\" is none of year");
			CHECK_ERROR("date_start=\"\" names no field", View("project.task", "calendar", ""));
			Env.Rollback();
			CHECK_ERROR("is not a stored date or moment", View("project.project", "calendar", R"(date_start="task_count")"));
			Env.Rollback();
			CHECK_ERROR("two days or two moments", View("project.project", "gantt", R"(date_start="date_start" date_stop="create_date")"));
			Env.Rollback();
			Base::Unlink(Base::Search(Env["ir.ui.view"], FDomain{{"type", ST_EQ, "calendar"}} || FDomain{{"type", ST_EQ, "gantt"}}));
			Env.Commit();
		});
		const auto Views = [&](const char* Model)
		{ return Post("/api/models/" + std::string(Model) + "/get_views", {{"views", ParseJson(R"([[false, "calendar"], [false, "gantt"]])")}}); };
		const FJsonDoc Own = Views("project.project").Body["views"];
		CHECK_EQ(Own["calendar"]["arch"], R"(<calendar date_start="date_start" date_stop="date"/>)");
		CHECK_EQ(Own["gantt"]["arch"], R"(<gantt date_start="date_start" date_stop="date"/>)");
		const FJsonDoc Fields = Post("/api/models/project.task/fields_get").Body["fields"];
		CHECK(Fields.size() > 10);
		for (const FJsonDoc& Field : Fields)
		{ // projects and tags have a colour for what links to them, stages have none
			if (const std::string Name = Field["name"]; Name == "project_id" || Name == "tag_ids" || Name == "stage_id")
			{
				CHECK_EQ(Field.contains("colored"), Name != "stage_id");
			}
		}
		CHECK(Views("project.tags").Body.dump().find("has no calendar view") != std::string::npos);
	});

	Run("records: made many at once, each has its own links, and none is left of a batch that failed", [&]
	{
		const FProjectWorld World;
		AsSystem([&](FEnv& Env)
		{
			const FRecordset Tags = Env["project.tags"].CreateMany({Env.Vals({{"name", "a"}}), Env.Vals({{"name", "b"}}), Env.Vals({{"name", "c"}})});
			const std::vector<st_id> Tag = Tags.Ids();
			const auto Tasks = [&](const FValue& Last)
			{
				return Env["project.task"].CreateMany({Env.Vals({{"name", "one"}, {"tag_ids", FValue::Ids(std::vector<st_id>{Tag[0], Tag[1], Tag[0]})}, {"depend_on_ids", FValue::Ids(std::vector<st_id>{World.OpenTask})}}),
				                                       Env.Vals({{"name", "two"}}),
				                                       Env.Vals({{"name", Last}, {"tag_ids", FValue::Ids(std::vector<st_id>{Tag[2]})}, {"depend_on_ids", FValue::Ids(std::vector<st_id>{World.OpenTask})}})});
			};
			const FRecordset Made = Tasks("three");
			Env.Commit();
			CHECK_EQ(Sorted(Made[0].Related("tag_ids").Ids()), Sorted({Tag[0], Tag[1]}));
			CHECK(Made[1].Related("tag_ids").IsEmpty());
			CHECK_EQ(Made[2].Related("tag_ids").Ids(), std::vector<st_id>{Tag[2]});
			CHECK_EQ(Sorted(Env["project.task"].Browse({World.OpenTask}).Related("dependent_ids").Ids()), Sorted({Made[0].Id(), Made[2].Id()}));
			CHECK_ERROR("'Title' is required", Tasks(FValue()));
			Env.Rollback();
			CHECK_EQ(Base::Search(Env["project.task"], FDomain{{"tag_ids", ST_IN, FValue::Ids(Tag)}}).Ids().size(), 2u);
		});
		// What is worked out of a row before it is sent goes out with it.
		st_id Done = 0;
		AsSystem([&](FEnv& Env)
		{
			Base::Write(Env["project.project"].Browse({World.Open}), Env.Vals({{"company_id", FValue::Ref(1)}}));
			Done = Env["project.task"].CreateMany({Env.Vals({{"name", "over"}, {"project_id", FValue::Ref(World.Open)}, {"state", "1_done"}}), Env.Vals({{"name", "other"}, {"project_id", FValue::Ref(World.Open)}})})[0].Id();
			Env.Commit();
		});
		AsSystem([&](FEnv& Env)
		{
			const FRecordset Task = Env["project.task"].Browse({Done});
			CHECK(!Task.Get("date_end").IsNull());
			CHECK_EQ(Task.Related("company_id").Id(), 1);
		});
	});

	Run("records: several are written at once, each with its own values, or none of them", [&]
	{
		const FProjectWorld World;
		const char* const Path = "/api/models/project.task/write";
		const auto Names = [&]
		{ return Post("/api/models/project.task/read", ParseJsonWithIds(R"({"ids": [#, #], "fields": ["name"]})", {World.ClosedTask, World.BensTask})).Body["records"]; };
		const auto Was = Names();
		CHECK(Post(Path, ParseJsonWithIds(R"({"each": [{"id": #, "values": {"name": "One"}}, {"id": #, "values": {"name": "Two"}}]})", {World.ClosedTask, World.BensTask})).Body["ok"] == true);
		CHECK(Names()[0]["name"] == "One" && Names()[1]["name"] == "Two");
		CHECK(Post(Path, ParseJsonWithIds(R"({"each": [{"id": #, "values": {"name": "Three"}}, {"id": #, "values": {"name": null}}]})", {World.ClosedTask, World.BensTask})).Status == 422);
		CHECK(Names()[0]["name"] == "One"); // the first one's was taken back
		CHECK(Post(Path, ParseJson(R"({"each": []})")).Body["ok"] == true);
		for (const char* Wrong : {R"({"each": 3})", R"({"each": [3]})", R"({"each": [{"id": 1}]})", R"({"each": [{"id": "1", "values": {}}]})", R"({"each": [{"id": 1, "values": {}, "more": 1}]})", R"({"each": [], "ids": [1]})"})
		{
			const FRemote Got = Post(Path, ParseJson(Wrong));
			CHECK_EQ(Got.Status, 400);
			CHECK(Has(Got.Error(), "\"each\"") || Has(Got.Error(), "'ids'") || Has(Got.Error(), "\"ids\""));
		}
	});

	Run("charts: a chart or a pivot view that cannot be added up is refused, and a model without one still has one", [&]
	{
		const FProjectWorld World;
		AsSystem([&](FEnv& Env)
		{
			const auto View = [&](const char* Type, const std::string& Fields)
			{ Base::Create(Env["ir.ui.view"], Env.Vals({{"name", "trial"}, {"model", "project.task"}, {"type", Type}, {"arch_db", "<" + std::string(Type) + ">" + Fields + "</" + Type + ">"}})); };
			View("graph", R"(<field name="stage_id"/><field name="date_deadline" interval="hour"/><field name="allocated_hours" type="measure"/>)");
			View("pivot", R"(<field name="user_ids" type="row"/><field name="sequence" type="measure"/>)");
			CHECK_ERROR("cannot be a measure", View("graph", R"(<field name="name" type="measure"/>)"));
			Env.Rollback();
			CHECK_ERROR("it is \"measure\", \"row\" or \"col\"", View("pivot", R"(<field name="name" type="column"/>)"));
			Env.Rollback();
			CHECK_ERROR("interval=\"minute\"", View("graph", R"(<field name="date_deadline" interval="minute"/>)"));
			Env.Rollback();
			CHECK_ERROR("interval=\"month\"", View("graph", R"(<field name="state" interval="month"/>)"));
			Env.Rollback();
			const auto Project = [&](const std::string& Fields)
			{ Base::Create(Env["ir.ui.view"], Env.Vals({{"name", "trial"}, {"model", "project.project"}, {"type", "pivot"}, {"arch_db", "<pivot>" + Fields + "</pivot>"}})); };
			CHECK_ERROR("only a stored number", Project(R"(<field name="task_count" type="measure"/>)"));
			Env.Rollback();
			CHECK_ERROR("it is not stored", Project(R"(<field name="task_count" type="row"/>)"));
			Env.Rollback();
			CHECK_ERROR("interval=\"hour\"", Project(R"(<field name="date" interval="hour"/>)"));
		});
		const FJsonDoc Plain = Post("/api/models/project.project/get_views", {{"views", ParseJson(R"([[false, "graph"], [false, "pivot"]])")}}).Body["views"];
		CHECK(Plain["graph"]["arch"] == "<graph/>" && Plain["pivot"]["arch"] == "<pivot/>");
	});

	Run("charts: tasks are counted by each person they are for, by the hour and the day of the person's own clock, and the largest groups first", [&]
	{
		const FProjectWorld World;
		AsSystem([&](FEnv& Env)
		{
			const auto Due = [&](st_id Task, const char* At, double Hours, const std::vector<st_id>& Whose)
			{ Base::Write(Env["project.task"].Browse({Task}), Env.Vals({{"date_deadline", At}, {"allocated_hours", Hours}, {"user_ids", FValue::Ids(Whose)}})); };
			Due(World.OpenTask, "2026-12-12 03:30:00", 2.0, {World.Ann, World.Ben}); // the evening of the 11th in Chicago
			Due(World.ClosedTask, "2026-12-12 03:59:59", 3.0, {World.Ben});
			Due(World.BensTask, "2026-12-12 06:00:00", 1.0, {}); // midnight there: the 12th
			Base::Write(Env["project.task"].Browse({World.ClosedTask}), Env.Vals({{"date_end", "2026-12-11 12:00:00"}}));
			Base::Write(Env["project.task"].Browse({World.BensOwn}), Env.Vals({{"user_ids", FValue::Ids({})}}));
			Env.Commit();
		});
		const auto Groups = [&](const char* Body, std::initializer_list<st_id> Ids = {})
		{ return Post("/api/models/project.task/read_group", ParseJsonWithIds(Body, Ids)).Body["groups"]; };
		// Each person has every task that is theirs, so a task of two counts for both; those of nobody are one group.
		CHECK_EQ(Groups(R"({"groupby": ["user_ids"], "aggregates": ["__count", "allocated_hours:sum"]})"), ParseJsonWithIds(R"([[[#, "ann"], 1, 2.0], [[#, "ben"], 2, 5.0], [null, 1, 1.0]])", {World.Ann, World.Ben}));
		CHECK_EQ(Groups(R"({"groupby": ["project_id", "user_ids"], "domain": [["project_id", "!=", false]]})"), ParseJsonWithIds(R"([[[#, "Open"], [#, "ann"], 1], [[#, "Open"], [#, "ben"], 1], [[#, "Closed"], [#, "ben"], 1], [[#, "Closed"], null, 1]])", {World.Open, World.Ann, World.Open, World.Ben, World.Closed, World.Ben, World.Closed}));
		// The same days and hours on two clocks.
		CHECK_EQ(Groups(R"({"groupby": ["date_deadline:day"], "domain": [["date_deadline", "!=", false]]})"), ParseJson(R"([["2026-12-12 00:00:00", 3]])"));
		CHECK_EQ(Groups(R"({"groupby": ["date_deadline:day"], "domain": [["date_deadline", "!=", false]], "context": {"tz": "America/Chicago"}})"), ParseJson(R"([["2026-12-11 00:00:00", 2], ["2026-12-12 00:00:00", 1]])"));
		CHECK_EQ(Groups(R"({"groupby": ["date_deadline:hour"], "context": {"tz": "America/Chicago"}})"), ParseJson(R"([["2026-12-11 21:00:00", 2], ["2026-12-12 00:00:00", 1]])"));
		CHECK_EQ(Groups(R"({"groupby": ["date_deadline:hour"], "domain": [["date_deadline", "!=", false]]})"), ParseJson(R"([["2026-12-12 03:00:00", 2], ["2026-12-12 06:00:00", 1]])"));
		// The largest first, those without a total last; the limit counts after the order.
		CHECK_EQ(Groups(R"({"groupby": ["user_ids"], "aggregates": ["allocated_hours:sum"], "order": "allocated_hours:sum desc", "limit": 2})"), ParseJsonWithIds(R"([[[#, "ben"], 5.0], [[#, "ann"], 2.0]])", {World.Ben, World.Ann}));
		CHECK_EQ(Groups(R"({"groupby": ["user_ids"], "aggregates": ["allocated_hours:sum"], "order": "allocated_hours:sum", "offset": 1})"), ParseJsonWithIds(R"([[[#, "ann"], 2.0], [[#, "ben"], 5.0]])", {World.Ann, World.Ben}));
		// Of as many tasks, by the second order; a project none of whose tasks has ended has no last end, and comes last whichever way.
		CHECK_EQ(Groups(R"({"groupby": ["user_ids"], "aggregates": ["__count", "allocated_hours:sum"], "order": "__count, allocated_hours:sum"})"), ParseJsonWithIds(R"([[null, 1, 1.0], [[#, "ann"], 1, 2.0], [[#, "ben"], 2, 5.0]])", {World.Ann, World.Ben}));
		for (const char* Way : {"", " desc"})
		{
			const FJsonDoc Found = Groups((std::string(R"({"groupby": ["project_id"], "aggregates": ["date_end:max"], "order": "date_end:max)") + Way + "\"}").c_str());
			CHECK(Found.size() > 1 && !Found[0][1].is_null());
			CHECK(Found.back()[1].is_null());
		}
		CHECK_EQ(Groups(R"({"groupby": ["user_ids"], "order": "user_ids desc"})"), ParseJsonWithIds(R"([[[#, "ben"], 2], [[#, "ann"], 1], [null, 1]])", {World.Ben, World.Ann}));
		CHECK_EQ(Groups(R"({"groupby": ["date_deadline:day"], "aggregates": ["allocated_hours:max"], "order": "allocated_hours:max desc"})"), ParseJson(R"([["2026-12-12 00:00:00", 3.0]])"));
		// A person who is not shown (archived) is no group: their tasks are nobody's.
		AsSystem([&](FEnv& Env)
		{
			Base::Write(Env["res.users"].Browse({World.Ben}), Env.Vals({{"active", false}}));
			Env.Commit();
		});
		CHECK_EQ(Groups(R"({"groupby": ["user_ids"]})"), ParseJsonWithIds(R"([[[#, "ann"], 1], [null, 2]])", {World.Ann}));
		// "Has none", as Odoo writes it, of a moment, a text and a link.
		const auto Found = [&](const char* Domain)
		{ return Post("/api/models/project.task/count", FJsonDoc{{"domain", ParseJson(Domain)}}).Body["count"].get<int>(); };
		CHECK(Found(R"([["date_deadline", "=", false]])") == 0 && Found(R"([["date_deadline", "!=", false]])") == 3);
		CHECK(Found(R"([["description", "=", false]])") == 3 && Found(R"([["description", "!=", false]])") == 0);
		CHECK(Found(R"([["partner_id", "=", false]])") == 3 && Found(R"([["active", "!=", false]])") == 3 && Found(R"([["allocated_hours", "=", false]])") == 0);
		const char* const Path = "/api/models/project.task/read_group";
		REFUSED(Path, R"({"groupby": ["date_deadline:day"], "context": {"tz": "Mars/Olympus"}})", 422, "there is no time zone 'Mars/Olympus'");
		REFUSED(Path, R"({"groupby": ["state"], "order": "name"})", 400, "\"order\" names one of");
		REFUSED(Path, R"({"groupby": ["state"], "order": 3})", 400, "\"order\" is a text");
		REFUSED(Path, R"({"groupby": ["user_ids:day"]})", 422, "work on fields stored with the record itself");
		REFUSED("/api/models/project.project/read_group", R"({"groupby": ["date:hour"]})", 422, "a moment by hour as well");
		AsSystem([&](FEnv& Env)
		{ CHECK_ERROR("groups are ordered by what they are grouped by", Env["project.task"].ReadGroup(FDomain().OrderBy("name"), {"state"}, {"__count"})); });
	});

	Run("project: uninstalled, nothing of it is left in the database, and what others keep is untouched", [&]
	{
		const std::string Storage = GPostgres.empty() ? std::string("memory") : FreshSchema("wholegone");
		CHECK(Start(Storage));
		CHECK(Install({"contacts"}));
		const auto Stored = [&](const char* Table)
		{ return StoredColumns(Storage, Table); };
		const FStrings PartnerBefore = Stored("res_partner");
		int64_t Ids = 0;
		AsSystem([&](FEnv& Env)
		{ Ids = Base::SearchCount(Env["ir.model.data"], FDomain{}); });
		CHECK(Install({"project"}));
		AsSystem([&](FEnv& Env)
		{
			const FRecordset Task = Base::Create(Env["project.task"], Env.Vals({{"name", "Paint it"}, {"user_ids", FValue::Ids({2})}}));
			FIrModelData::Assign(Env, "__export__.one_task", Task);
			CHECK(Base::SearchCount(Env["mail.notification"], FDomain{{"res_model", ST_EQ, "project.task"}}) > 0);
			Base::Create(Env["res.partner"], Env.Vals({{"name", "Stays"}}));
			Env.Commit();
		});
		std::vector<Host::FDeletedRecords> Deleted;
		std::string Why;
		CHECK(Host::WhatUninstallDeletes("project", Deleted, Why));
		const auto Task = std::find_if(Deleted.begin(), Deleted.end(), [](const Host::FDeletedRecords& One)
		{ return One.Model == "project.task"; });
		CHECK(Task != Deleted.end() && Task->Description == "Task" && Task->Count == 1);
		const auto Told = [&Deleted](const char* Model)
		{
			const auto Found = std::find_if(Deleted.begin(), Deleted.end(), [Model](const Host::FDeletedRecords& One)
			{ return One.Model == Model; });
			return Found == Deleted.end() ? int64_t(-1) : Found->Count;
		};
		// What others keep about its records goes with them, and is said; what stays, and the app's own screens and ids, are not.
		CHECK_EQ(Told("mail.notification"), int64_t(1));
		CHECK(Told("res.partner") == -1 && Told("ir.actions.act_window") == -1 && Told("ir.model.data") == -1 && Told("mail.message") == -1);
		if (!GPostgres.empty())
		{
			CHECK(!Stored("project_task").empty() && !Stored("project_task_message").empty());
		}
		CHECK(Host::Uninstall("project", Why));
		CHECK_EQ(Why, std::string());
		CHECK_EQ(Stored("res_partner"), PartnerBefore); // the columns it added are gone, and no other
		for (const char* Table : {"project_task", "project_project", "project_task_message", "project_tags"})
		{
			CHECK_EQ(Stored(Table), FStrings{});
		}
		AsSystem([&](FEnv& Env)
		{
			CHECK_EQ(Base::SearchCount(Env["mail.notification"], FDomain{{"res_model", ST_LIKE, "project"}}), 0);
			CHECK_EQ(Base::SearchCount(Env["ir.model.data"], FDomain{}), Ids);
			CHECK_EQ(Base::SearchCount(Env["ir.model"], FDomain{{"model", ST_LIKE, "project."}}), 0);
			CHECK_EQ(Base::SearchCount(Env["res.partner"], FDomain{{"name", ST_EQ, "Stays"}}), 1);
		});
		CHECK(Install({"project"}));
		AsSystem([&](FEnv& Env)
		{
			CHECK_EQ(Base::SearchCount(Env["project.task"], FDomain{}.WithArchived()), 0);
			CHECK(!Base::Create(Env["project.task"], Env.Vals({{"name", "A new one"}})).IsEmpty());
		});
	});

	Run("project: a read-only field is not set from outside, on any way a value comes in", [&]
	{
		const FProjectWorld World;
		const char* const Says = "'Ending Date' on Task is read-only: it cannot be set from outside";
		const std::string Id = std::to_string(World.OpenTask), Project = std::to_string(World.Open);
		const std::string Given = R"({"name": "x", "date_end": "2026-12-11 12:00:00"})";
		const auto Denied = [&](const std::string& Action, const std::string& Body)
		{ REFUSED(("/api/models/project.task/" + Action).c_str(), Body.c_str(), 422, Says); };
		Denied("create", R"({"values": )" + Given + "}");
		Denied("create", R"({"values": [{"name": "fine"}, )" + Given + "]}");
		Denied("write", R"({"ids": [)" + Id + R"(], "values": )" + Given + "}");
		Denied("write", R"({"each": [{"id": )" + Id + R"(, "values": )" + Given + "}]}");
		Denied("copy", R"({"ids": [)" + Id + R"(], "values": )" + Given + "}");
		Denied("call/write", R"({"ids": [)" + Id + R"(], "args": [)" + Given + "]}");
		REFUSED("/api/models/project.project/write", ("{\"ids\": [" + Project + "], \"values\": {\"task_ids\": [[0, 0, " + Given + "]]}}").c_str(), 422, Says);
		REFUSED("/api/models/project.task/write", (R"({"ids": [)" + Id + R"(], "values": {"message_follower_ids": [)" + std::to_string(World.Ben) + "]}}").c_str(), 422, "'Followers' on Task is read-only");
		// A default in the request's context is the sender's word too: it is left aside.
		const FRemote Made = Post("/api/models/project.task/create", FJsonDoc{{"values", {{"name", "plain"}}}, {"context", {{"default_date_end", "2026-12-11 12:00:00"}}}});
		CHECK_EQ(Made.Status, 200);
		// A form that is being filled in sends all it holds, and nothing is saved by it.
		CHECK_EQ(Post("/api/models/project.task/onchange", ParseJson((R"({"id": )" + Id + R"(, "field": "name", "values": )" + Given + "}").c_str())).Status, 200);
		// That is so for the form alone: what is saved later in the same batch is refused again.
		const std::string Batch = R"([{"jsonrpc": "2.0", "id": 1, "method": "project.task.onchange", "params": {"id": )" + Id + R"(, "field": "name", "values": )" + Given +
		                          R"(}}, {"jsonrpc": "2.0", "id": 2, "method": "project.task.write", "params": {"ids": [)" + Id + R"(], "values": )" + Given + "}}]";
		const std::string Answered = Post("/api/rpc/atomic", ParseJson(Batch.c_str())).Body.dump();
		CHECK(Answered.find("is read-only: it cannot be set from outside") != std::string::npos);
		// Who made a record and when is kept by Strata: what a client says of it is left aside, as in Odoo, and refuses nothing.
		CHECK_EQ(Post("/api/models/project.task/write", ParseJson((R"({"ids": [)" + Id + R"(], "values": {"create_uid": 1, "write_date": "2001-01-01 00:00:00"}})").c_str())).Status, 200);
		AsSystem([&](FEnv& Env)
		{
			CHECK(Env["project.task"].Browse({Made.Body["id"].get<st_id>()}).Get("date_end").IsNull());
			const FRecordset Task = Env["project.task"].Browse({World.OpenTask});
			CHECK(Task.Get("date_end").IsNull());
			Base::Write(Task, Env.Vals({{"date_end", "2026-12-11 12:00:00"}})); // an app's code sets it
			CHECK(!Task.Get("date_end").IsNull());
		});
	});

	Run("project: an archived stage is not listed with its project's, and stays linked to it", [&]
	{
		const FProjectWorld World;
		AsSystem([&](FEnv& Env)
		{
			Base::Write(Env["project.task.type"].Browse({World.Done}), Env.Vals({{"active", false}}));
			Env.Commit();
		});
		const auto Stages = [&]
		{ return Post("/api/models/project.project/read", ParseJsonWithIds(R"({"ids": [#], "fields": ["type_ids"]})", {World.Open})).Body["records"][0]["type_ids"]; };
		CHECK_EQ(Stages(), ParseJsonWithIds("[#]", {World.ToDo}));
		CHECK_EQ(Post("/api/models/project.project/write", ParseJsonWithIds(R"({"ids": [#], "values": {"type_ids": [#]}})", {World.Open, World.ToDo})).Status, 200);
		CHECK_EQ(Stages(), ParseJsonWithIds("[#]", {World.ToDo}));
		AsSystem([&](FEnv& Env)
		{
			Base::Write(Env["project.task.type"].Browse({World.Done}), Env.Vals({{"active", true}}));
			Env.Commit();
		});
		CHECK_EQ(Stages(), ParseJsonWithIds("[#, #]", {World.Done, World.ToDo}));
	});

	Run("boards: a card moved among the first of a long column stays there, and the rest stays below", [&]
	{
		const FProjectWorld World;
		std::vector<st_id> Column;
		const auto Read = [&]
		{
			AsSystem([&](FEnv& Env)
			{ Column = Base::Search(Env["project.task"], FDomain{{"stage_id", ST_EQ, FValue::Ref(World.Done)}}).Ids(); });
		};
		AsSystem([&](FEnv& Env)
		{
			for (int Count = 0; Count < 30; ++Count)
			{
				Base::Write(Env["project.task"].Browse({FProjectWorld::Task(Env, "one", World.Open)}), Env.Vals({{"stage_id", FValue::Ref(World.Done)}}));
			}
			Env.Commit();
		});
		Read();
		std::vector<st_id> Wanted = Column;
		std::swap(Wanted[3], Wanted[4]);
		const std::vector<st_id> Loaded(Wanted.begin(), Wanted.begin() + 10); // the browser knows no more than these
		CHECK_EQ(Post("/api/models/project.task/resequence", {{"ids", Loaded}, {"moved", {{"id", Wanted[3]}, {"values", FJsonDoc::object()}}}}).Status, 200);
		Read();
		CHECK_EQ(Column, Wanted);
	});

	Run("chatter: a change of what a task is about tells the names, whatever kind of record they are of", [&]
	{
		const FProjectWorld World;
		auto Handle = Host::NewEnv();
		FEnv Env(Handle.get());
		const FRecordset Contact = Base::Create(Env["res.partner"], Env.Vals({{"name", "Azure"}})), Task = Env["project.task"].Browse({World.OpenTask});
		const auto Told = [&]
		{
			const FRecordset Last = Base::Search(Env["project.task.message"], FDomain{{"res_id", ST_EQ, World.OpenTask}, {"changed_field", ST_EQ, "about_id"}}.OrderBy("id desc").Limit(1));
			return FJsonDoc::parse(Last.Sudo().Get("changes").AsStr())[0];
		};
		Task.Set("about_id", "res.partner," + std::to_string(Contact.Id()));
		CHECK(Told()["old"].is_null() && Told()["new"]["name"] == "Azure");
		Task.Set("about_id", "project.project," + std::to_string(World.Open));
		CHECK(Told()["old"]["name"] == "Azure" && Told()["new"]["name"] == "Open");
		Task.Set("about_id", "res.partner," + std::to_string(Contact.Id()));
		Base::Unlink(Contact);
		Task.Set("about_id", FValue());
		CHECK(Told()["old"]["name"] == "" && Told()["new"].is_null()); // what it was about is gone, and its name with it
	});

	Run("project: whoever a new task is given to follows it, however the request says it", [&]
	{
		const FProjectWorld World;
		for (const char* How : {R"([#])", R"([[6, 0, [#]]])", R"([[4, #]])", R"([[5], [4, #]])"})
		{
			const FRemote Made = Post("/api/models/project.task/create", {{"values", {{"name", "given"}, {"project_id", World.Open}, {"user_ids", ParseJsonWithIds(How, {World.Ann})}}}});
			CHECK_EQ(Made.Status, 200);
			AsSystem([&](FEnv& Env)
			{
				const FRecordset Task = Env["project.task"].Browse({Made.Body["id"].get<st_id>()});
				CHECK_EQ(Task.Related("user_ids").Ids(), (std::vector<st_id>{World.Ann}));
				CHECK(Task.Related("message_follower_ids").Contains(World.Ann));
				CHECK_EQ(Base::SearchCount(Env["mail.notification"], FDomain{{"res_model", ST_EQ, "project.task"}, {"res_id", ST_EQ, Task.Id()}, {"user_id", ST_EQ, World.Ann}}), 1);
			});
		}
	});

	Run("boards: a dragged record and its column's new order are one step, kept whole or not at all", [&]
	{
		const FProjectWorld World;
		st_id Three[3] = {};
		AsSystem([&](FEnv& Env)
		{
			for (st_id& One : Three)
			{
				One = FProjectWorld::Task(Env, "one", World.Open);
			}
			Base::Write(Env["project.task"].Browse({Three[1]}), Env.Vals({{"sequence", 7}}));
			Env.Commit();
		});
		const auto Order = [&]
		{
			std::vector<int64_t> Out;
			AsSystem([&](FEnv& Env)
			{
				for (const st_id One : Three)
				{
					Out.push_back(Env["project.task"].Browse({One}).Get("sequence").AsInt());
				}
			});
			return Out;
		};
		const std::string Path = "/api/models/project.task/resequence";
		CHECK_EQ(Post(Path, ParseJsonWithIds(R"({"ids": [#, #, #], "moved": {"id": #, "values": {"stage_id": #}}})", {Three[2], Three[0], Three[1], Three[2], World.Done})).Status, 200);
		CHECK_EQ(Order(), (std::vector<int64_t>{6, 7, 6})); // the last keeps its number, the two above share one: they are in order by their ids
		AsSystem([&](FEnv& Env)
		{ CHECK_EQ(Env["project.task"].Browse({Three[2]}).Get("stage_id").AsInt(), World.Done); });
		CHECK_EQ(Post(Path, ParseJsonWithIds(R"({"ids": []})", {})).Status, 200);
		// A record of the column that is gone: the move is not kept either.
		CHECK(Post(Path, ParseJsonWithIds(R"({"ids": [#, 999999], "moved": {"id": #, "values": {"stage_id": #}}})", {Three[0], Three[0], World.Done})).Status >= 400);
		AsSystem([&](FEnv& Env)
		{ CHECK_EQ(Env["project.task"].Browse({Three[0]}).Get("stage_id").AsInt(), World.ToDo); });
		CHECK_EQ(Order(), (std::vector<int64_t>{6, 7, 6}));
		// Dragged to the end of the whole column; and only what is out of order is written.
		CHECK_EQ(Post(Path, ParseJsonWithIds(R"({"ids": [#, #, #], "moved": {"id": #, "values": {}}})", {Three[0], Three[1], Three[2], Three[2]})).Status, 200);
		CHECK_EQ(Order(), (std::vector<int64_t>{6, 7, 8}));
		CHECK_EQ(Post(Path, ParseJsonWithIds(R"({"ids": [#, #, #], "moved": {"id": #, "values": {}}})", {Three[0], Three[1], Three[2], Three[1]})).Status, 200);
		CHECK_EQ(Order(), (std::vector<int64_t>{6, 7, 8}));
		// No number is left before the smallest there is, nor after the largest.
		const auto Number = [&](st_id Task, int64_t To)
		{
			AsSystem([&](FEnv& Env)
			{
				Base::Write(Env["project.task"].Browse({Task}), Env.Vals({{"sequence", FValue(To)}}));
				Env.Commit();
			});
		};
		Number(Three[2], INT64_MIN);
		CHECK_EQ(Post(Path, ParseJsonWithIds(R"({"ids": [#, #]})", {Three[0], Three[2]})).Status, 422);
		Number(Three[0], INT64_MAX);
		CHECK_EQ(Post(Path, ParseJsonWithIds(R"({"ids": [#, #], "moved": {"id": #, "values": {}}})", {Three[0], Three[2], Three[2]})).Status, 422);
		REFUSED(Path, R"({"ids": [1], "field": "name"})", 400, "keeps no order");
		REFUSED(Path, R"({"ids": [1], "field": "nothing"})", 400, "keeps no order");
		REFUSED(Path, R"({"ids": [1], "moved": 5})", 400, "\"moved\" is the record dragged");
		REFUSED(Path, R"({"ids": [1], "moved": {"id": "x", "values": {}}})", 400, "\"moved\" is the record dragged");
		REFUSED(Path, R"({"ids": [1], "moved": {"id": 1}})", 400, "\"moved\" is the record dragged");
		REFUSED(Path, R"({"ids": [1], "moved": {"values": {}}})", 400, "\"moved\" is the record dragged");
	});

	Run("boards: what conditions fix a field to is read off them only where every record must have it", [&]
	{
		Begin({});
		const FDomain One{{"company_id", ST_EQ, 5}}, Other{{"partner_id", ST_EQ, 7}}, Third{{"state", ST_NE, "x"}};
		const auto Fixed = [](const FDomain& Domain)
		{ return Domain.Fixed("company_id"); };
		CHECK(Fixed(FDomain()).IsNull());
		CHECK_EQ(Fixed(One).AsInt(), 5);
		CHECK_EQ(Fixed(Other && One).AsInt(), 5);
		CHECK_EQ(Fixed((Other || Third) && One).AsInt(), 5);
		CHECK_EQ(Fixed((Other || (Third && Other)) && One).AsInt(), 5);
		CHECK_EQ(Fixed(!Other && One).AsInt(), 5);
		CHECK_EQ(Fixed(!!Other && One).AsInt(), 5);
		CHECK(Fixed(One || Other).IsNull());
		CHECK(Fixed(Other || One).IsNull());
		CHECK(Fixed(!One).IsNull());
		CHECK(Fixed((Other || (Third && One))).IsNull());
		CHECK(Fixed(FDomain{{"company_id", ST_NE, 5}}).IsNull());
	});

	Run("boards: a view names the action its button opens by its external id", [&]
	{
		Begin({"project"});
		AsSystem([&](FEnv& Env)
		{
			const std::string Arch(Env.Ref("project.edit_project").Get("arch_db").AsStr());
			CHECK(Has(Arch, ("name=\"" + std::to_string(Env.Ref("project.act_project_project_2_project_task_all").Id()) + "\"").c_str()));
			CHECK(!Has(Arch, "%("));
		});
	});

	Run("boards: only a settings administrator fills a project with made-up tasks", [&]
	{
		const FProjectWorld World({"project", "project_demo"});
		for (const st_id Who : {World.Ann, World.Boss})
		{
			const Host::FEnvPtr Handle = Host::NewEnvAs(Who);
			const FEnv Env(Handle.get());
			CHECK_ERROR("Only settings administrators fill projects", Fill(Env["project.project"].Browse({World.Open}), 1));
		}
	});

	Run("boards: the sample projects are made once, and a project is filled with as many tasks as asked", [&]
	{
		Begin({"project_demo"});
		AsSystem([&](FEnv& Env)
		{
			CHECK_EQ(Base::SearchCount(Env["project.project"], FDomain()), 5);
			CHECK_EQ(Base::SearchCount(Env["project.task"], FDomain()), 200);
			const FRecordset Projects = Base::Search(Env["project.project"], FDomain());
			Fill(Projects[0], 25);
			CHECK_EQ(Projects[0].Get("task_count").AsInt(), 65);
			CHECK_ERROR("between 0 and", Fill(Projects[0], -1));
			CHECK_ERROR("between 0 and", Fill(Projects[0], 10000001));
			CHECK_ERROR("for all the projects together", Fill(Projects.Browse({Projects[0].Id(), Projects[1].Id()}), 5000001));
			MakeSamples(Env["project.project"]);
			CHECK_EQ(Base::SearchCount(Env["project.project"], FDomain()), 5);
		});
	});
}

static const FArea GArea("project", {&AppTbelow}, []
{
	AccessTests();
	StateTests();
	FilterTests();
	BoardTests();
});
