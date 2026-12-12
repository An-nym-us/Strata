// The rarer uses of the models' own methods: trees that are none, conditions with False, counting
// up, groups by parts of a date, what another user may do, and what a batch is told.
#include "LoginWorld.h"

using namespace Strata;

static TMethod<void()> MakeNothing{"_t_make_nothing"};
static TMethod<void()> MakeRank{"_t_make_rank"};

STRATA_STATIC_APP(AppTedge, "tedge", "1.0", "sale")
{
	App.Model("t.edge")
		.Field("size", Integer())
		.Field("name", Char())
		.Field("weight", Float())
		.Field("currency_id", Many2one("res.currency"))
		.Field("worth", Monetary())
		.Field("yes", Boolean())
		.Field("day", Date())
		.Field("at", Datetime())
		.Field("made", Integer().Compute(MakeNothing))
		.Field("kept", Integer().Compute(MakeRank).Stored().Depends({"size"}))
		.Field("tag_ids", Many2many("t.edge_tag"))
		.Field("made_ids", Many2many("t.edge_tag").Compute(MakeNothing))
		.Field("line_ids", One2many("t.edge_line", "edge_id"))
		.Field("seen", Integer().Aside())
		.Field("loud", Integer())
		.Rule("ranked", NSLOCTEXT("tedge", "Ranked", "Only those of a rank"), FDomain{{"kept", ST_GT, 0}}, EPerm::Write, true)
		.Method(MakeNothing, [](TCall<void()>&) {})
		.Method(MakeRank, [](TCall<void()>& Self)
	{
		for (uint32_t At = 0; At < Self.Num(); ++At)
		{
			Self[At].Set("kept", Self[At].Get("size").AsInt() * 10);
		}
	});
	App.Model("t.edge_tag").Field("name", Char());
	App.Model("t.decides").Field("name", Char()).Field("tag_ids", Many2many("t.edge_tag")).Method(Base::DefaultGet, [](TCall<FVals()>& Self)
	{
		FVals Vals = Self.Super();
		Vals.Set("name", "decided");
		Vals.Set("tag_ids", FValue::Ids({1}));
		return Vals;
	});
	App.Model("t.edge_line").Field("edge_id", Many2one("t.edge").Required().OnDelete(Restrict)).Field("name", Char());
	App.Model("t.edge_heir").Delegate("t.edge", "base_id").Field("base_id", Many2one("t.edge").Required().OnDelete(Cascade)).Field("own", Integer());
	// Trees, and what is called parent_id and makes none: a text, a link elsewhere, one worked out, one kept on another record.
	App.Model("t.tree").Field("parent_id", Many2one("t.tree")).Field("name", Char()).Field("code", Char().Index());
	App.Model("t.tree_text").Field("parent_id", Char());
	App.Model("t.tree_far").Field("parent_id", Many2one("t.tree"));
	App.Model("t.tree_made").Field("parent_id", Many2one("t.tree_made").Compute(MakeNothing)).Method(MakeNothing, [](TCall<void()>&) {});
	App.Model("t.tree_root").Field("parent_id", Many2one("t.tree_heir")).Field("name", Char());
	App.Model("t.tree_heir").Delegate("t.tree_root", "root_id").Field("root_id", Many2one("t.tree_root").Required().OnDelete(Cascade));
	App.Model("t.bare").LogAccess(false).Field("name", Char());
}

static const FArea GArea("edges", {&AppTedge}, []
{
	Run("searching: only a model whose parent_id leads to its own records has a tree", []
	{
		Begin({"tedge"});
		auto Handle = Host::NewEnv();
		FEnv Env(Handle.get());
		const FRecordset Top = Base::Create(Env["t.tree"], Env.Vals({{"name", "top"}})), Below = Base::Create(Env["t.tree"], Env.Vals({{"name", "below"}, {"parent_id", FValue::Ref(Top.Id())}}));
		CHECK_EQ(Sorted(Base::Search(Env["t.tree"], FDomain{{"id", ST_CHILD_OF, FValue::Ref(Top.Id())}}).Ids()), Sorted({Top.Id(), Below.Id()}));
		for (const char* Model : {"t.tree_text", "t.tree_far", "t.tree_made", "t.tree_heir"})
		{
			CHECK_ERROR("has no 'parent_id' that makes a tree", Base::Search(Env[Model], FDomain{{"id", ST_CHILD_OF, FValue::Ref(1)}}));
		}
	});

	Run("searching: False means 'has none', except where False or 0 is a value", []
	{
		Begin({"tedge"});
		auto Handle = Host::NewEnv();
		FEnv Env(Handle.get());
		const FRecordset Edges = Env["t.edge"];
		const FRecordset Tag = Base::Create(Env["t.edge_tag"], Env.Vals({{"name", "tag"}}));
		const st_id Full = Base::Create(Edges, Env.Vals({{"name", "full"}, {"size", 2}, {"weight", 1.5}, {"worth", 3.0}, {"yes", true}, {"day", "2026-03-04"}, {"tag_ids", FValue::Ids({Tag.Id()})}})).Id();
		const st_id Zero = Base::Create(Edges, Env.Vals({{"name", "zero"}, {"size", 0}, {"weight", 0.0}, {"worth", 0.0}, {"yes", false}})).Id();
		const st_id Bare = Base::Create(Edges, Env.Vals({{"size", FValue()}})).Id();
		const auto Found = [&](const char* Field, uint32_t Op, const FValue& Value)
		{ return Sorted(Base::Search(Edges, FDomain{{Field, static_cast<st_op>(Op), Value}}).Ids()); };
		CHECK_EQ(Found("name", ST_EQ, false), Sorted({Bare}));
		CHECK_EQ(Found("name", ST_NE, false), Sorted({Full, Zero}));
		CHECK_EQ(Found("day", ST_EQ, false), Sorted({Zero, Bare}));
		CHECK_EQ(Found("tag_ids", ST_EQ, false), Sorted({Zero, Bare}));
		CHECK_EQ(Found("tag_ids", ST_NE, false), Sorted({Full}));
		CHECK_EQ(Found("tag_ids", ST_EQ, FValue()), Sorted({Zero, Bare}));
		CHECK_EQ(Found("tag_ids", ST_EQ, FValue::Ref(Tag.Id())), Sorted({Full}));
		CHECK_EQ(Found("yes", ST_EQ, true), Sorted({Full}));
		CHECK(Found("yes", ST_EQ, false) != Sorted({Full}));
		for (const char* Number : {"size", "weight", "worth"})
		{
			CHECK_EQ(Number + std::string(Found(Number, ST_EQ, false) == std::vector<st_id>{Zero} ? " 0" : " ?"), Number + std::string(" 0")); // a number that is 0, not one that is missing
		}
		CHECK_ERROR("expects text", Found("name", ST_EQ, true));
		CHECK_ERROR("takes a record id or a list of them", Found("tag_ids", ST_EQ, true));
		CHECK_EQ(Found("tag_ids", ST_IN, false), Sorted({Zero, Bare}));
	});

	Run("records: what storage would refuse is refused on the line that does it, not later", []
	{
		Begin({"tedge"});
		if (GPostgres.empty())
		{
			return Skip("in memory links are the framework's to look after");
		}
		auto Handle = Host::NewEnv();
		FEnv Env(Handle.get());
		const FRecordset Trees = Env["t.tree"];
		const auto Below = [&](st_id Parent)
		{
			st_id Made = 0;
			Env.Atomic([&]
			{ Made = Base::Create(Trees, Env.Vals({{"name", "below"}, {"parent_id", FValue::Ref(Parent)}})).Id(); });
			return Made;
		};
		const st_id Top = Base::Create(Trees, Env.Vals({{"name", "top"}})).Id();
		CHECK(Below(Top) > Top);
		// Known to be there a moment ago: taken back with its savepoint, deleted, or undone with everything.
		st_id Gone = 0;
		CHECK_ERROR("on purpose", Env.Atomic([&]
		{
			Gone = Base::Create(Trees, Env.Vals({{"name", "gone"}})).Id();
			throw FError("on purpose");
		}));
		CHECK_ERROR("parent_id", Below(Gone));
		const FRecordset Deleted = Base::Create(Trees, Env.Vals({{"name", "deleted"}}));
		const st_id DeletedId = Deleted.Id();
		Base::Unlink(Deleted);
		CHECK_ERROR("parent_id", Below(DeletedId));
		CHECK_ERROR("parent_id", Env.Atomic([&]
		{ Base::Write(Trees.Browse({Top}), Env.Vals({{"parent_id", FValue::Ref(DeletedId)}})); }));
		// A text too long for its index, which cannot be packed small.
		std::string Long;
		for (uint64_t At = 1; Long.size() < 20000; At = At * 6364136223846793005u + 1442695040888963407u)
		{
			Long += std::to_string(At);
		}
		CHECK_ERROR("index", Env.Atomic([&]
		{ Base::Create(Trees, Env.Vals({{"code", Long}})); }));
		CHECK_ERROR("index", Env.Atomic([&]
		{ Base::Write(Trees.Browse({Top}), Env.Vals({{"code", Long}})); }));
		Env.Rollback();
		CHECK_ERROR("parent_id", Below(Top));
	});

	Run("records: a person whose contact is said to be none gets one, and a batch of no size holds a thousand", []
	{
		Begin({"tedge"});
		auto Handle = Host::NewEnv();
		FEnv Env(Handle.get());
		const FRecordset Person = Base::Create(Env["res.users"], Env.Vals({{"name", "Pat"}, {"login", "pat"}, {"partner_id", FValue()}}));
		CHECK_EQ(Person.Related("partner_id").Get("name").AsStr(), std::string_view("Pat"));
		for (int At = 0; At < 1001; ++At)
		{
			Base::Create(Env["t.edge_tag"], Env.Vals({{"name", "tag"}}));
		}
		std::vector<uint32_t> Sizes;
		Env["t.edge_tag"].ForEachBatch(FDomain(), 0, [&](const FRecordset& Batch)
		{ Sizes.push_back(Batch.Num()); });
		CHECK(Sizes == (std::vector<uint32_t>{1000, 1}));
	});

	Run("records: a list of links starts as the model's own default_get says", []
	{
		Begin({"tedge"});
		auto Handle = Host::NewEnv();
		FEnv Env(Handle.get());
		const st_id Tag = Base::Create(Env["t.edge_tag"], Env.Vals({{"name", "one"}})).Id(), Other = Base::Create(Env["t.edge_tag"], Env.Vals({{"name", "two"}})).Id();
		const auto TagsOf = [&](const char* Model, const FVals& Vals)
		{ return Base::Create(Env[Model], Vals).Related("tag_ids").Ids(); };
		CHECK_EQ(TagsOf("t.edge", Env.Vals()), std::vector<st_id>{});
		CHECK_EQ(TagsOf("t.decides", Env.Vals()), std::vector<st_id>{Tag});
		CHECK_EQ(TagsOf("t.decides", Env.Vals({{"tag_ids", FValue::Ids({Other})}})), std::vector<st_id>{Other}); // what is given wins
		CHECK_EQ(TagsOf("t.decides", Env.Vals({{"tag_ids", FValue()}})), std::vector<st_id>{});                  // also when it is nothing
	});

	Run("records: counting up takes one record and a whole number of its own that is kept", []
	{
		Begin({"tedge"});
		auto Handle = Host::NewEnv();
		FEnv Env(Handle.get());
		const FRecordset Edges = Env["t.edge"];
		const FRecordset One = Base::Create(Edges, Env.Vals({{"size", 5}})), Other = Base::Create(Edges, Env.Vals({{"size", 7}}));
		CHECK_EQ(One.Increment("size"), int64_t(5)); // the first field there is
		CHECK_EQ(One.Get("size").AsInt(), int64_t(6));
		for (const char* Field : {"name", "nowhere", "made", "kept", "weight"})
		{
			CHECK_ERROR("increment takes one record and a stored whole-number field", One.Increment(Field));
		}
		CHECK_ERROR("increment takes one record and a stored whole-number field", Edges.Browse({One.Id(), Other.Id()}).Increment("size"));
		CHECK_ERROR("increment takes one record and a stored whole-number field", Base::Create(Env["t.edge_heir"], Env.Vals({{"own", 1}})).Increment("size"));
	});

	Run("records: groups by parts of a date, of a moment, and by links", []
	{
		Begin({"tedge"});
		auto Handle = Host::NewEnv();
		FEnv Env(Handle.get());
		const FRecordset Edges = Env["t.edge"];
		Base::Create(Edges, Env.Vals({{"day", "2026-03-04"}, {"at", "2026-03-04 10:20:30"}}));
		const auto Groups = [&](std::string_view By)
		{ return Edges.ReadGroup(FDomain(), {By}, {"__count"}).size(); };
		for (const char* Good : {"day:day", "day:month", "day:year", "at:hour", "at:week", "tag_ids", "size"})
		{
			CHECK_EQ(Groups(Good), size_t(1));
		}
		for (const char* Bad : {"day:hour", "day:age", "at:minute", "at:", "size:month"})
		{
			CHECK_ERROR("a date can be grouped by day, week, month, quarter or year, a moment by hour as well", Groups(Bad));
		}
		CHECK_ERROR("totals and groups work on fields stored with the record itself", Groups("made_ids"));
	});

	Run("access: what another user may do is asked of their own rights and rules, with what waits written first", []
	{
		FLoginWorld World(true, {"tedge"});
		AsSystem([&](FEnv& Env)
		{
			const st_id Admin = Env.Ref("base.user_admin").Id();
			CHECK_EQ(Env["sale.order"].Browse({World.Own, World.Other}).AllowedFor(World.Sal).Ids(), std::vector<st_id>{World.Own});
			CHECK(Env["sale.order"].Browse({World.Own, World.Other}).AllowedFor(World.Nia).IsEmpty()); // no right to orders at all
			CHECK(Env["sale.order"].Browse({World.Own}).AllowedFor(0).IsEmpty());                      // nobody
			CHECK(Env["sale.order"].AllowedFor(World.Sal).IsEmpty());
			// The rule asks for a rank, which is worked out later than the record is made.
			const FRecordset Low = Base::Create(Env["t.edge"], Env.Vals({{"size", 0}})), High = Base::Create(Env["t.edge"], Env.Vals({{"size", 1}}));
			Env.Commit();
			Base::Write(Low, Env.Vals({{"size", 3}}));
			Base::Write(High, Env.Vals({{"size", 0}}));
			CHECK_EQ(Env["t.edge"].Browse({Low.Id(), High.Id()}).AllowedFor(Admin, EPerm::Write).Ids(), std::vector<st_id>{Low.Id()});
		});
	});

	Run("access: whom a record may be given to can be the first thing asked", []
	{
		const FLoginWorld World;
		const auto Handle = Host::NewEnv();
		CHECK_EQ(FEnv(Handle.get())["sale.order"].Browse({World.Own}).AllowedFor(World.Sal).Num(), 1u);
	});

	Run("records: a number kept aside does not say who changed the record, and a model may keep nobody's name", []
	{
		FLoginWorld World(true, {"tedge"});
		st_id Edge = 0;
		AsSystem([&](FEnv& Env)
		{
			Base::Create(Env["ir.model.access"], Env.Vals({{"name", "edges"}, {"model_id", FValue::Ref(Env.Ref("tedge.model_t_edge").Id())}, {"group_id", FValue::Ref(Env.Ref("base.group_user").Id())}, {"perm_read", true}, {"perm_write", true}, {"perm_create", true}, {"perm_unlink", true}}));
			Edge = Base::Create(Env["t.edge"], Env.Vals({{"size", 1}})).Id();
			const FRecordset Bare = Base::Create(Env["t.bare"], Env.Vals({{"name", "a"}}));
			Base::Write(Bare, Env.Vals({{"name", "b"}}));
			Env.Commit();
			CHECK_EQ(std::string(Bare.Get("name").AsStr()), std::string("b"));
		});
		const auto Handle = Host::NewEnvAs(World.Sal);
		FEnv Env(Handle.get());
		const FRecordset Mine = Env["t.edge"].Browse({Edge});
		const int64_t Before = Mine.Get("write_uid").AsInt();
		Base::Write(Mine, Env.Vals({{"seen", 1}}));
		CHECK_EQ(Mine.Get("write_uid").AsInt(), Before);
		Base::Write(Mine, Env.Vals({{"seen", 2}, {"loud", 1}}));
		CHECK_EQ(Mine.Get("write_uid").AsInt(), World.Sal);
		// What holds a record is not named to someone without the right to it.
		AsSystem([&](FEnv& Su)
		{
			Env.Commit();
			Base::Create(Su["t.edge_line"], Su.Vals({{"name", "line"}, {"edge_id", FValue::Ref(Edge)}}));
			Su.Commit();
		});
		CHECK_ERROR("it is still in use", Base::Unlink(Env["t.edge"].Browse({Edge})));
		AsSystem([&](FEnv& Su)
		{ CHECK_ERROR("1 t.edge_line record still refers to it through", Base::Unlink(Su["t.edge"].Browse({Edge}))); });
	});

	Run("access: a batch knows of the rights changed before it, and its owner of those changed in it", []
	{
		FLoginWorld World(true, {"tedge"});
		const auto Handle = Host::NewEnvAs(2);
		FEnv Env(Handle.get());
		Base::Create(Env.Sudo()["t.edge"], Env.Vals({{"size", 1}}));
		const auto MayRead = [](const FEnv& In)
		{
			try
			{
				return Base::SearchCount(In["t.edge_tag"], FDomain()) == 0;
			}
			catch (const FAccessError&)
			{
				return false;
			}
		};
		const bool bBefore = MayRead(Env);
		Env.Commit();
		const FRecordset Role = Base::Create(Env["res.groups"], Env.Vals({{"name", "No tags"}}));
		Base::Create(Env["ir.model.access"], Env.Vals({{"name", "tags"}, {"model_id", FValue::Ref(Env.Ref("tedge.model_t_edge_tag").Id())}, {"group_id", FValue::Ref(Role.Id())}, {"mode", "forbid"}, {"perm_read", true}}));
		Base::Write(Env["res.users"].Browse({2}), Env.Vals({{"group_ids", FValue::Ids({Env.Ref("base.group_system").Id(), Role.Id()})}}));
		Env["t.edge"].ForEachBatch(FDomain(), 10, [&](const FRecordset& Batch)
		{ CHECK(bBefore && !MayRead(Batch.Env())); });
	});
});
