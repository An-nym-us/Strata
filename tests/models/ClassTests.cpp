// How an app's models are put together: resolution order, super, overrides, relations, delete rules and
// computed fields, with small apps compiled into the tests.
#include "Harness.h"

using namespace Strata;

namespace TestKeys
{
	inline TMethod<std::string_view()> Who{"t_who"};
	inline TMethod<int64_t(int64_t)> Add{"t_add"};
	inline TField<std::string_view> Name{"name"};
} // namespace TestKeys

STRATA_STATIC_APP(AppTa1, "ta1", "1.0", "")
{
	App.Model("t.a")
		.Field("name", Char())
		.Field("ref", Char().Label("Reference").Help("kept").Default("R1"))
		.Field("size", Selection({{"s", "Small"}, {"l", "Large"}}).Default("s"))
		.Method(TestKeys::Who, [](TCall<std::string_view()>&)
	{ return std::string_view("A1"); })
		.Method(TestKeys::Add, [](TCall<int64_t(int64_t)>&, int64_t Value)
	{ return Value + 1; });
}
STRATA_STATIC_APP(AppTa2, "ta2", "1.0", "ta1")
{
	App.Extend("t.a")
		.Field("ref", Override().Required())
		.Field("size", Override().SelectionAdd({{"xl", "Extra large"}}))
		.Method(TestKeys::Who, [](TCall<std::string_view()>& Self)
	{ return Self.Env().Hold("A2>" + std::string(Self.Super())); })
		.Method(TestKeys::Add, [](TCall<int64_t(int64_t)>& Self, int64_t Value)
	{ return Self.Super(Value) * 10; });
}
STRATA_STATIC_APP(AppTa3, "ta3", "1.0", "ta2")
{
	App.Extend("t.a").Field("ref", Integer()); // a different type: earlier attributes no longer apply
}
STRATA_STATIC_APP(AppTb1, "tb1", "1.0", "")
{
	App.Model("t.b").Field("name", Char()).Field("b_only", Integer().Default(7));
}
STRATA_STATIC_APP(AppTb2, "tb2", "1.0", "ta1,tb1")
{
	App.Extend("t.b").Inherit("t.a").Method(TestKeys::Who, [](TCall<std::string_view()>& Self)
	{
		return Self.Env().Hold("B2>" + std::string(Self.Super()));
	});
}
STRATA_STATIC_APP(AppTbad, "tbad", "1.0", "")
{
	App.Extend("t.nowhere").Field("x", Char());
}
STRATA_STATIC_APP(AppTbadpart, "tbadpart", "1.0", "ta1")
{
	App.Extend("t.a").Field("amount", Integer().TextIndex());
}
STRATA_STATIC_APP(AppTdup, "tdup", "1.0", "ta1")
{
	App.Model("t.a").Field("x", Char());
}
STRATA_STATIC_APP(AppTkeep, "tkeep", "1.0", "ta1")
{
	App.Extend("t.a").Field("ghost", Override().Required());
}
STRATA_STATIC_APP(AppTmany1, "tmany1", "1.0", "ta1")
{
	App.Extend("t.a").Field("child_ids", One2many("t.missing", "a_id"));
}
STRATA_STATIC_APP(AppTmany2, "tmany2", "1.0", "ta1,tb1")
{
	App.Extend("t.a").Field("child_ids", One2many("t.b", "name"));
}
STRATA_STATIC_APP(AppTmany3, "tmany3", "1.0", "ta1,tb1")
{
	App.Extend("t.a").Field("left_ids", Many2many("t.b")).Field("right_ids", Many2many("t.b"));
}
// A tree: each node lists its children, and two many2many fields to the same model get a table each.
// Computed fields. tcomp2 adds them to a model that already has records; tcomp3 changes how one is worked out.
namespace ComputeKeys
{
	inline TField<int64_t> Qty{"qty"};
	inline TField<double> Price{"price"};
	inline TField<double> Amount{"amount"};
	inline TMethod<void()> AmountM{"t_compute_amount"}, SummaryM{"t_compute_summary"}, BothM{"t_compute_both"}, ForgetM{"t_compute_forget"},
		NeverM{"t_compute_never"}, NothingM{"t_compute_nothing"};
} // namespace ComputeKeys
STRATA_STATIC_APP(AppTcomp1, "tcomp1", "1.0", "")
{
	App.Model("t.item").Field("name", Char()).Field("qty", Integer().Default(1)).Field("price", Float());
}
STRATA_STATIC_APP(AppTcomp2, "tcomp2", "1.0", "tcomp1")
{
	App.Extend("t.item")
		.Field("amount", Float().Compute(ComputeKeys::AmountM).Depends({"qty", "price"}).Stored())
		.Field("summary", Char().Compute(ComputeKeys::SummaryM).Depends({"name", "amount"})) // from a computed field; not stored
		.Field("twice", Integer().Compute(ComputeKeys::BothM).Depends({"qty"}))              // one method works out two fields
		.Field("thrice", Integer().Compute(ComputeKeys::BothM).Depends({"qty"}))
		.Field("broken", Float().Compute(ComputeKeys::ForgetM).Depends({"qty"}))
		.Method(ComputeKeys::AmountM, [](TCall<void()>& Self)
	{
		for (FRecordset Record : Self)
		{
			Record.Set(ComputeKeys::Amount, static_cast<double>(Record.Get(ComputeKeys::Qty)) * Record.Get(ComputeKeys::Price));
		}
	}).Method(ComputeKeys::SummaryM, [](TCall<void()>& Self)
	{
		for (FRecordset Record : Self)
		{
			Record.Set("summary", std::string(Record.Get(TestKeys::Name)) + ": " + std::to_string(static_cast<int>(Record.Get(ComputeKeys::Amount))));
		}
	}).Method(ComputeKeys::BothM, [](TCall<void()>& Self)
	{
		for (FRecordset Record : Self)
		{
			Record.Set("twice", Record.Get(ComputeKeys::Qty) * 2);
			Record.Set("thrice", Record.Get(ComputeKeys::Qty) * 3);
		}
	}).Method(ComputeKeys::ForgetM, [](TCall<void()>&) {});
}
STRATA_STATIC_APP(AppTcomp3, "tcomp3", "1.0", "tcomp2")
{
	App.Extend("t.item").Method(ComputeKeys::AmountM, [](TCall<void()>& Self)
	{
		Self.Super();
		for (FRecordset Record : Self)
		{
			Record.Set(ComputeKeys::Amount, Record.Get(ComputeKeys::Amount) + 1.0); // a handling charge on top
		}
	});
}
STRATA_STATIC_APP(AppTcyc, "tcyc", "1.0", "")
{
	App.Model("t.cyc")
		.Field("a", Float().Compute(ComputeKeys::NothingM).Depends({"b"}))
		.Field("b", Float().Compute(ComputeKeys::NothingM).Depends({"a"}))
		.Method(ComputeKeys::NothingM, [](TCall<void()>&) {});
}
STRATA_STATIC_APP(AppTnometh, "tnometh", "1.0", "")
{
	App.Model("t.nm").Field("x", Float().Compute(ComputeKeys::NeverM));
}
STRATA_STATIC_APP(AppTbaddep, "tbaddep", "1.0", "")
{
	App.Model("t.bd").Field("x", Float().Compute(ComputeKeys::NothingM).Depends({"ghost"})).Method(ComputeKeys::NothingM, [](TCall<void()>&) {});
}
STRATA_STATIC_APP(AppTbadrel, "tbadrel", "1.0", "")
{
	App.Model("t.br").Field("name", Char()).Field("x", Related("name.length"));
}
// A computed value nobody can set cannot be required; one written through to its link can (res.company.name).
STRATA_STATIC_APP(AppTbadreq, "tbadreq", "1.0", "")
{
	App.Model("t.rq").Field("name", Char()).Field("x", Float().Compute(ComputeKeys::NothingM).Required()).Method(ComputeKeys::NothingM, [](TCall<void()>&) {});
}
// Folders form a tree that is deleted as a whole; a file must have a folder and may have an owner.
STRATA_STATIC_APP(AppTdel, "tdel", "1.0", "")
{
	App.Model("t.file") // declared first, so deleting a folder clears a file's owner before it walks down the tree
		.Field("name", Char())
		.Field("folder_id", Many2one("t.folder").Required())
		.Field("owner_id", Many2one("t.folder"));
	App.Model("t.folder")
		.Field("name", Char())
		.Field("parent_id", Many2one("t.folder").OnDelete(Cascade))
		.Field("child_ids", One2many("t.folder", "parent_id"));
}
STRATA_STATIC_APP(AppTdelbad, "tdelbad", "1.0", "")
{
	App.Model("t.x").Field("x_id", Many2one("t.x").Required().OnDelete(SetNull));
}
STRATA_STATIC_APP(AppTtree, "ttree", "1.0", "")
{
	App.Model("t.node")
		.Field("name", Char())
		.Field("parent_id", Many2one("t.node"))
		.Field("child_ids", One2many("t.node", "parent_id"))
		.Field("friend_ids", Many2many("t.node"))
		.Field("rival_ids", Many2many("t.node").Relation("t_node_rival_rel"));
}

STRATA_STATIC_APP(AppTorder, "torder", "1.0", "")
{
	// Best score first; equal scores by name.
	App.Model("t.rank").Order("score desc, name").Field("name", Char().Required()).Field("score", Integer());
}
STRATA_STATIC_APP(AppTbadorder, "tbadorder", "1.0", "")
{
	App.Model("t.unordered").Order("height").Field("name", Char());
}
// Models declared as classes, the way Odoo declares them.
struct FTPet : TModel<FTPet>
{
	static constexpr auto _name = "t.pet";
	static constexpr auto _description = "Pet";
	static constexpr auto _order = "name";

	FChar Name = Char("name").Required();
	FInteger Age = Integer("age").Default(1);
	FBoolean Tame = Boolean("tame");
	FFloat Weight = Float("weight");
	FSelection Mood = Selection("mood", {{"calm", "Calm"}, {"wild", "Wild"}}).Default("calm");
	TMany2one<FTPet> OwnerId = Many2one("owner_id", "t.pet");
	TOne2many<FTPet> PetIds = One2many("pet_ids", "t.pet", "owner_id");

	STRATA_METHOD("describe", Describe)
	std::string Describe_Implementation()
	{
		return Name + " is " + std::to_string(Age);
	}

	STRATA_METHOD("grow", Grow)
	int64_t Grow_Implementation(int64_t Years)
	{
		int64_t Total = 0;
		for (FTPet& Pet : *this)
		{
			Pet.Age = Pet.Age + Years;
			Total += Pet.Age;
		}
		return Total;
	}
};
// A second app adds to the same model, building on the first app's class: its fields are members here too.
struct FTPetLoud : TExtend<FTPetLoud, FTPet>
{
	FBoolean Loud = Boolean("loud");

	STRATA_METHOD("describe", Describe)
	std::string Describe_Implementation(FSuper Super)
	{
		return Super() + (Loud ? "!" : ".");
	}

	STRATA_METHOD("grow", Grow)
	int64_t Grow_Implementation(FSuper Super, int64_t Years)
	{
		return Super(Years * 2);
	}

	// Takes text and gives text: plain std::string on both sides.
	STRATA_METHOD("t_pet_rename", Rename)
	std::string Rename_Implementation(FSuper Super, std::string NewName)
	{
		const std::string Old = Name; // a field the other class declares
		Name = NewName;
		Super(NewName); // nothing to run before this one; the result is not used
		return Old;
	}

	STRATA_METHOD("t_bad_super", BadSuper)
	bool BadSuper_Implementation(FSuper Super)
	{
		const double Wrong = Super(); // the method gives a yes or no, not a number
		return Wrong != 0;
	}
};
STRATA_STATIC_APP(AppTclass1, "tclass1", "1.0", "")
{
	App.Register<FTPet>();
}
// Adding to a model by its name alone also works, without the other app's class.
struct FTPetNote : TModel<FTPetNote>
{
	static constexpr auto _inherit = "t.pet";

	FChar Note = Char("note");
};
STRATA_STATIC_APP(AppTclass2, "tclass2", "1.0", "tclass1")
{
	App.Register<FTPetLoud, FTPetNote>();
}

static void StaticTests()
{
	Run("resolution order of an extended model is [model, newest, oldest]", []
	{
		CHECK(Fresh({"ta2"}));
		CHECK_EQ(Host::InheritanceOrder("t.a"), (FStrings{"t.a", "ta2:t.a", "ta1:t.a", "base", "base:base"}));
		CHECK_EQ(Host::Chain("t.a", "t_who"), (FStrings{"ta2", "ta1"}));
	});

	Run("super walks the chain newest first", []
	{
		Begin({"ta2"});
		auto Env = Host::NewEnv();
		FRecordset First = Base::Create(FEnv(Env.get())["t.a"], FEnv(Env.get()).Vals({{"name", "x"}}));
		CHECK_EQ(std::string(TestKeys::Who(First)), std::string("A2>A1"));
		CHECK_EQ(TestKeys::Add(First, 4), int64_t(50)); // (4 + 1) * 10
	});

	Run("a field override changes only the attributes it names", []
	{
		Begin({"ta2"});
		Host::FFieldInfo Info = Host::Field("t.a", "ref");
		CHECK(Info.bRequired);
		CHECK_EQ(Info.Label, std::string("Reference"));
		CHECK_EQ(Info.DefaultValue, std::string("R1"));
		CHECK_EQ(Info.Type, std::string("char"));
		CHECK_EQ(Info.Apps, std::string("ta1,ta2"));
	});

	Run("selection_add extends the choices", []
	{
		Begin({"ta2"});
		CHECK_EQ(Host::Field("t.a", "size").Selection, std::string("s,l,xl"));
		auto Handle = Host::NewEnv();
		FRecordset First = Base::Create(FEnv(Handle.get())["t.a"], FEnv(Handle.get()).Vals({{"size", "xl"}}));
		CHECK_EQ(First.Get("size").AsStr(), std::string_view("xl"));
	});

	Run("resolution order through another model matches Odoo's documented example", []
	{
		CHECK(Fresh({"ta2", "tb2"}));
		CHECK_EQ(Host::InheritanceOrder("t.b"), (FStrings{"t.b", "tb2:t.b", "t.a", "ta2:t.a", "ta1:t.a", "tb1:t.b", "base", "base:base"}));
	});

	Run("the classes are built from the apps that are installed, not from all that are mounted", []
	{
		CHECK(Fresh({"ta1"})); // ta2 is mounted too, but not installed
		auto Env = Host::NewEnv();
		FRecordset First = Base::Create(FEnv(Env.get())["t.a"], FEnv(Env.get()).Vals({{"name", "x"}}));
		CHECK_EQ(std::string(TestKeys::Who(First)), std::string("A1"));
		CHECK_EQ(TestKeys::Add(First, 4), int64_t(5));
		CHECK_EQ(Host::Chain("t.a", "t_who"), (FStrings{"ta1"}));
		CHECK(!Host::Field("t.a", "ref").bRequired);
		CHECK_EQ(Host::Field("t.a", "size").Selection, std::string("s,l"));
		CHECK_ERROR("does not have the choice 'xl'", Base::Create(FEnv(Env.get())["t.a"], FEnv(Env.get()).Vals({{"size", "xl"}})));
	});

	Run("mistakes in an app are refused with a clear message and change nothing", []
	{
		Begin({"ta1"});
		std::string Why;
		CHECK(!Install({"tbad"}, &Why));
		CHECK(Why.find("extends model 't.nowhere', which no installed app defines") != std::string::npos);
		CHECK(!Install({"tdup"}, &Why));
		CHECK(Why.find("is defined by both 'ta1' and 'tdup'") != std::string::npos);
		CHECK(!Install({"tkeep"}, &Why));
		CHECK(Why.find("overrides field 't.a.ghost', but no installed app defines it") != std::string::npos);
		CHECK(!Install({"tmany1"}, &Why));
		CHECK(Why.find("refers to model 't.missing', which no installed app defines") != std::string::npos);
		CHECK(!Install({"tmany2"}, &Why));
		CHECK(Why.find("'t.b.name', which is not a stored many2one field") != std::string::npos);
		CHECK(!Install({"tmany3"}, &Why));
		CHECK(Why.find("would share the relation table 't_a_t_b_rel'") != std::string::npos);
		CHECK(!Install({"tdelbad"}, &Why));
		CHECK(Why.find("cannot be cleared when the record it points at is deleted") != std::string::npos);
		CHECK(!Install({"missing_app"}, &Why));
		CHECK(Why.find("is not mounted") != std::string::npos);
		CHECK_EQ(Host::Installed(), (FStrings{"base", "ta1"}));
		auto Env = Host::NewEnv();
		CHECK_ERROR("no model 't.b'", FEnv(Env.get())["t.b"]);
		CHECK_ERROR("has no field 'nope'", Base::Create(FEnv(Env.get())["t.a"], FEnv(Env.get()).Vals({{"nope", 1}})));
	});

	Run("a model that inherits another sees extensions added to it later", []
	{
		CHECK(Fresh({"tb2"})); // t.b inherits t.a; ta2 is not installed yet
		CHECK_EQ(Host::Chain("t.b", "t_who"), (FStrings{"tb2", "ta1"}));
		auto Before = Host::NewEnv();
		FRecordset OldB = Base::Create(FEnv(Before.get())["t.b"], FEnv(Before.get()).Vals({{"name", "x"}}));
		CHECK(Install({"ta2"})); // extend the parent afterwards
		CHECK_EQ(Host::Chain("t.b", "t_who"), (FStrings{"tb2", "ta2", "ta1"}));
		auto Env = Host::NewEnv();
		FRecordset Second = FEnv(Env.get())["t.b"].Browse({OldB.Id()});
		CHECK_EQ(std::string(TestKeys::Who(Second)), std::string("B2>A2>A1"));
		// An environment opened before the install keeps the classes it started with.
		CHECK_EQ(std::string(TestKeys::Who(OldB)), std::string("B2>A1"));
		std::string InBatches; // and so does what it opens beside itself
		OldB.Env()["t.b"].ForEachBatch(FDomain(), 10, [&](const FRecordset& Batch)
		{ InBatches += std::string(TestKeys::Who(Batch[0])); });
		CHECK_EQ(InBatches, std::string("B2>A1"));
		// Fields come along with the inherited model.
		CHECK(Host::Field("t.b", "ref").bFound);
		CHECK(Host::Field("t.b", "b_only").bFound);
	});

	Run("redefining a field with another type starts it afresh", []
	{
		CHECK(Fresh({"ta3"}));
		Host::FFieldInfo Info = Host::Field("t.a", "ref");
		CHECK_EQ(Info.Type, std::string("integer"));
		CHECK_EQ(Info.Label, std::string("Ref"));
		CHECK(!Info.bRequired);
	});
}

static void RelationTests()
{
	Run("a model can relate to itself: a tree, and two separate many-to-many tables", []
	{
		CHECK(Fresh({"ttree"}));
		auto Handle = Host::NewEnv();
		FEnv Env(Handle.get());
		FRecordset Nodes = Env["t.node"];
		FRecordset Root = Base::Create(Nodes, Env.Vals({{"name", "root"}}));
		FRecordset First = Base::Create(Nodes, Env.Vals({{"name", "a"}, {"parent_id", FValue::Ref(Root.Id())}}));
		FRecordset Second = Base::Create(Nodes, Env.Vals({{"name", "b"}, {"parent_id", FValue::Ref(Root.Id())}}));
		FRecordset Leaf = Base::Create(Nodes, Env.Vals({{"name", "leaf"}, {"parent_id", FValue::Ref(First.Id())}}));
		CHECK_EQ(NamesOf(Root.Related("child_ids")), (FStrings{"a", "b"}));
		CHECK_EQ(NamesOf(First.Related("child_ids")), (FStrings{"leaf"}));
		CHECK_EQ(Leaf.Related("child_ids").Num(), 0u);
		CHECK_EQ(NamesOf(Leaf.Related("parent_id")), (FStrings{"a"})); // a many2one read as a record
		CHECK_EQ(Root.Related("parent_id").Num(), 0u);

		Base::Write(Leaf, Env.Vals({{"parent_id", FValue::Ref(Second.Id())}})); // moving a child updates both lists
		CHECK_EQ(First.Related("child_ids").Num(), 0u);
		CHECK_EQ(NamesOf(Second.Related("child_ids")), (FStrings{"leaf"}));
		Base::Write(Root, Env.Vals({{"child_ids", FValue::Unlink(First)}})); // the link is optional here, so it is cleared
		CHECK_EQ(NamesOf(Root.Related("child_ids")), (FStrings{"b"}));
		CHECK_EQ(First.Related("parent_id").Num(), 0u);
		Base::Write(Root, Env.Vals({{"child_ids", FValue::Ids({First.Id(), Leaf.Id()})}})); // replace the whole list
		CHECK_EQ(NamesOf(Root.Related("child_ids")), (FStrings{"a", "leaf"}));
		CHECK_EQ(Second.Related("child_ids").Num(), 0u);
		CHECK_EQ(Second.Related("parent_id").Num(), 0u);

		Base::Write(First, Env.Vals({{"friend_ids", FValue::Ids({Second.Id(), Leaf.Id()})}, {"rival_ids", FValue::Ids({Root.Id()})}}));
		CHECK_EQ(NamesOf(First.Related("friend_ids")), (FStrings{"b", "leaf"}));
		CHECK_EQ(NamesOf(First.Related("rival_ids")), (FStrings{"root"}));
		CHECK_EQ(Host::Field("t.node", "friend_ids").Relation, std::string("t_node_t_node_rel"));
		CHECK_EQ(Host::Field("t.node", "rival_ids").Relation, std::string("t_node_rival_rel"));
		CHECK(Host::Field("t.node", "friend_ids").Column1 == "t_node_id" && Host::Field("t.node", "friend_ids").Column2 == "t_node_rel_id"); // Odoo's names when none are given
		CHECK_ERROR("does not refer to other records", First.Related("name"));

		// Searching through the same links.
		CHECK_EQ(NamesOf(Base::Search(Nodes, FDomain{{"parent_id.name", ST_EQ, "root"}})), (FStrings{"a", "leaf"}));
		CHECK_EQ(NamesOf(Base::Search(Nodes, FDomain{{"child_ids.name", ST_EQ, "leaf"}})), (FStrings{"root"}));
		CHECK_EQ(NamesOf(Base::Search(Nodes, FDomain{{"child_ids", ST_NE, FValue()}})), (FStrings{"root"}));
		CHECK_EQ(NamesOf(Base::Search(Nodes, FDomain{{"child_ids", ST_EQ, FValue()}})), (FStrings{"a", "b", "leaf"}));
		CHECK_EQ(NamesOf(Base::Search(Nodes, FDomain{{"friend_ids", ST_IN, FValue::Ids({Second.Id()})}})), (FStrings{"a"}));
		CHECK_EQ(NamesOf(Base::Search(Nodes, FDomain{{"rival_ids.name", ST_EQ, "root"}})), (FStrings{"a"}));
		CHECK_EQ(NamesOf(Base::Search(Nodes, FDomain{{"id", ST_IN, FValue::Ids({Second.Id(), Leaf.Id()})}})), (FStrings{"b", "leaf"}));
		CHECK_EQ(NamesOf(Base::Search(Nodes, FDomain{{"id", ST_NOT_IN, FValue::Ids({Second.Id(), Leaf.Id()})}})), (FStrings{"root", "a"}));

		// Deleting a record clears the optional links that pointed at it.
		CHECK(Base::Unlink(Root));
		CHECK_EQ(First.Related("parent_id").Num(), 0u);
		CHECK_EQ(First.Related("rival_ids").Num(), 0u);
		CHECK_EQ(NamesOf(Base::Search(Nodes, FDomain{{"parent_id", ST_EQ, FValue()}})), (FStrings{"a", "b", "leaf"}));
	});
}

static void DeleteTests()
{
	Run("delete rules: a cascade walks down a tree, a required link blocks, an optional link is cleared", []
	{
		CHECK(Fresh({"tdel"}));
		auto Handle = Host::NewEnv();
		FEnv Env(Handle.get());
		FRecordset Folders = Env["t.folder"], Files = Env["t.file"];
		FRecordset Root = Base::Create(Folders, Env.Vals({{"name", "root"}}));
		FRecordset Sub = Base::Create(Folders, Env.Vals({{"name", "sub"}, {"parent_id", FValue::Ref(Root.Id())}}));
		FRecordset Deep = Base::Create(Folders, Env.Vals({{"name", "deep"}, {"parent_id", FValue::Ref(Sub.Id())}}));
		FRecordset Other = Base::Create(Folders, Env.Vals({{"name", "other"}}));
		FRecordset File = Base::Create(Files, Env.Vals({{"name", "f"}, {"folder_id", FValue::Ref(Deep.Id())}, {"owner_id", FValue::Ref(Sub.Id())}}));

		// The file sits two levels down and must have a folder, so nothing may go.
		CHECK_ERROR("1 t.file record still refers to it through 'Folder'", Base::Unlink(Root));
		CHECK_EQ(Base::Search(Folders, FDomain{}).Num(), 4u);
		// By then the file's owner had already been cleared; a refused delete puts that back.
		CHECK_EQ(NamesOf(File.Related("owner_id")), (FStrings{"sub"}));
		CHECK_EQ(Base::Search(Files, FDomain{{"owner_id", ST_EQ, FValue()}}).Num(), 0u);

		Base::Write(File, Env.Vals({{"folder_id", FValue::Ref(Other.Id())}}));
		CHECK(Base::Unlink(Root)); // root, sub and deep
		CHECK_EQ(NamesOf(Base::Search(Folders, FDomain{})), (FStrings{"other"}));
		CHECK_EQ(File.Related("owner_id").Num(), 0u); // its optional link to 'sub' was cleared
		CHECK_EQ(NamesOf(File.Related("folder_id")), (FStrings{"other"}));
		CHECK_EQ(Base::Search(Files, FDomain{{"owner_id", ST_EQ, FValue()}}).Num(), 1u);

		// Two folders that are each other's parent: the cascade ends instead of looping.
		FRecordset FolderX = Base::Create(Folders, Env.Vals({{"name", "x"}}));
		FRecordset FolderY = Base::Create(Folders, Env.Vals({{"name", "y"}, {"parent_id", FValue::Ref(FolderX.Id())}}));
		Base::Write(FolderX, Env.Vals({{"parent_id", FValue::Ref(FolderY.Id())}}));
		CHECK(Base::Unlink(FolderX));
		CHECK_EQ(NamesOf(Base::Search(Folders, FDomain{})), (FStrings{"other"}));
	});
}

static void ComputedTests()
{
	Run("a model can say in which order its records are found", []
	{
		CHECK(Fresh({"torder"}));
		auto Handle = Host::NewEnv();
		FEnv Env(Handle.get());
		FRecordset Ranks = Env["t.rank"];
		for (const auto& [Name, Score] : std::vector<std::pair<const char*, int>>{{"mid", 5}, {"zed", 9}, {"abe", 9}, {"low", 1}})
		{
			Base::Create(Ranks, Env.Vals({{"name", Name}, {"score", Score}}));
		}
		Base::Create(Ranks, Env.Vals({{"name", "none"}})); // no score: after every record that has one
		CHECK_EQ(NamesOf(Base::Search(Ranks, FDomain{})), (FStrings{"none", "abe", "zed", "mid", "low"}));
		CHECK_EQ(NamesOf(Base::Search(Ranks, FDomain().Limit(2).Offset(1))), (FStrings{"abe", "zed"}));
		// A search that names an order gets that one instead.
		CHECK_EQ(NamesOf(Base::Search(Ranks, FDomain().OrderBy("score, name"))), (FStrings{"low", "mid", "abe", "zed", "none"}));
		CHECK_EQ(NamesOf(Base::Search(Ranks, FDomain().OrderBy("id"))), (FStrings{"mid", "zed", "abe", "low", "none"}));

		std::string Why;
		CHECK(!Install({"tbadorder"}, &Why));
		CHECK(Why.find("has no field 'height' to order by") != std::string::npos);
	});

	Run("models declared as classes: fields are members, methods are member functions", []
	{
		CHECK(Fresh({"tclass1"}));
		auto Handle = Host::NewEnv();
		FEnv Env(Handle.get());
		FTPet Pets = Cast<FTPet>(Env["t.pet"]);
		FTPet Rex = Pets.Create({{"name", "Rex"}, {"age", 3}});
		FTPet Tom = Pets.Create({{"name", "Tom"}, {"owner_id", FValue::Ref(Rex.Id())}, {"weight", 2.5}});

		// Fields read and assign like plain values.
		CHECK_EQ(std::string(Rex.Name), std::string("Rex"));
		CHECK_EQ(int64_t(Rex.Age), 3);
		CHECK_EQ(int64_t(Tom.Age), 1); // the default
		CHECK(Rex.Mood == "calm" && !Rex.Tame);
		Rex.Mood = "wild";
		Rex.Weight = 7.25;
		Rex.Tame = true;
		CHECK(Rex.Mood == "wild" && Rex.Weight == 7.25 && Rex.Tame);
		CHECK_ERROR("mood", Rex.Mood = "sleepy"); // not one of the choices

		// Links read as records.
		CHECK_EQ(Tom.OwnerId.Id(), Rex.Id());
		CHECK_EQ(std::string(Tom.OwnerId->Name), std::string("Rex"));            // the arrow gives the linked record's fields
		CHECK_EQ(std::string(Tom.OwnerId->Describe()), std::string("Rex is 3")); // and its methods
		{
			FStrings Owned;
			for (FTPet& Pet : Rex.PetIds)
			{
				Owned.push_back(Pet.Name);
			}
			CHECK_EQ(Owned, (FStrings{"Tom"}));
		}
		CHECK(!Rex.OwnerId);
		CHECK_EQ(Rex.PetIds.Num(), 1u);
		CHECK_EQ(Rex.PetIds.Sum(&FTPet::Weight), 2.5);
		CHECK_EQ(Rex.PetIds.Sum("weight"), 2.5);
		Tom.OwnerId = FRecordset();
		CHECK(!Tom.OwnerId && Rex.PetIds.IsEmpty());
		Tom.OwnerId = Rex;
		CHECK_EQ(Tom.OwnerId.Id(), Rex.Id());

		// Searching gives objects of the class, in the order the class names.
		FStrings Names;
		for (FTPet& Pet : Pets.Search(FDomain{}))
		{
			Names.push_back(std::string(Pet.Name));
		}
		CHECK_EQ(Names, (FStrings{"Rex", "Tom"}));
		CHECK_EQ(Pets.SearchCount(FDomain{{"age", ST_GT, 2}}), 1);

		// Methods are called like member functions, and are the same methods everyone else calls by name.
		CHECK_EQ(Rex.Describe(), std::string("Rex is 3"));
		CHECK_EQ(Pets.Search(FDomain{}).Grow(1), 6); // Rex 4, Tom 2
		CHECK_EQ(std::string(Rex.CallDynamic("describe").AsStr()), std::string("Rex is 4"));
		Env.Commit();

		// A class with _inherit adds a field and overrides both methods; Super() runs what it replaced.
		CHECK(Install({"tclass2"}));
		auto Later = Host::NewEnv();
		FEnv After(Later.get());
		FTPetLoud Loud = Cast<FTPetLoud>(Base::Search(After["t.pet"], FDomain{{"name", ST_EQ, "Rex"}}));
		CHECK_EQ(Cast<FTPet>(Loud).Describe(), std::string("Rex is 4."));
		Loud.Loud = true;
		CHECK_EQ(Loud.Describe(), std::string("Rex is 4!"));
		CHECK_EQ(Loud.Rename("Max"), std::string("Rex"));
		CHECK_EQ(Loud.Describe(), std::string("Max is 4!"));
		CHECK_EQ(std::string(Loud.CallDynamic("t_pet_rename", {FValue("Rex")}).AsStr()), std::string("Max")); // by name, as a remote caller would
		// The extending class has the first class's fields and methods, and walks records as itself.
		CHECK(Loud.Name == "Rex" && Loud.Age == 4 && Loud.Loud);
		for (FTPetLoud& Each : Loud.Search(FDomain{{"owner_id", ST_NE, FValue()}}))
		{
			CHECK(Each.Name == "Tom" && !Each.Loud && Each.OwnerId->Name == "Rex");
		}
		FTPetNote Noted = Cast<FTPetNote>(Loud);
		Noted.Note = "barks";
		CHECK(Noted.Note == "barks");
		CHECK_EQ(Cast<FTPet>(Loud).Grow(1), 6); // the override doubles the years: 4 + 2
		CHECK_ERROR("Super() is used as another type", Loud.BadSuper());
	});

	Run("computed fields: mistakes are refused when the app is installed", []
	{
		CHECK(Fresh({"tcomp1"}));
		std::string Why;
		CHECK(!Install({"tcyc"}, &Why));
		CHECK(Why.find("depends on itself, directly or through other computed fields") != std::string::npos);
		CHECK(!Install({"tnometh"}, &Why));
		CHECK(Why.find("is computed by method 't_compute_never', which model 't.nm' does not have") != std::string::npos);
		CHECK(!Install({"tbadpart"}, &Why) && Has(Why, "TextIndex() is for a Char or a Text"));
		CHECK(!Install({"tbaddep"}, &Why));
		CHECK(Why.find("depends on 'ghost', but model 't.bd' has no field 'ghost'") != std::string::npos);
		CHECK(!Install({"tbadrel"}, &Why));
		CHECK(Why.find("goes through 't.br.name', which is not a many2one link") != std::string::npos);
		CHECK(!Install({"tbadreq"}, &Why));
		CHECK(Why.find("field 't.rq.x' is computed and cannot be set, so it cannot be required") != std::string::npos);
		CHECK_EQ(Host::Installed(), (FStrings{"base", "tcomp1"}));
	});

	Run("computed fields: added to records that exist, shared methods, values built on values, overrides", []
	{
		CHECK(Fresh({"tcomp1"}));
		st_id NutId = 0, BoltId = 0;
		{
			auto Handle = Host::NewEnv();
			FEnv Env(Handle.get());
			NutId = Base::Create(Env["t.item"], Env.Vals({{"name", "nut"}, {"qty", 3}, {"price", 2.5}})).Id();
			Env.Commit();
		}
		CHECK(Install({"tcomp2"})); // the record that is already there gets its values now
		{
			auto Handle = Host::NewEnv();
			FEnv Env(Handle.get());
			FRecordset Items = Env["t.item"];
			CHECK_EQ(Items.Browse({NutId}).Get(ComputeKeys::Amount), 7.5);
			CHECK_EQ(Base::Search(Items, FDomain{{"amount", ST_GT, 7.0}}).Num(), 1u);

			FRecordset Bolt = Base::Create(Items, Env.Vals({{"name", "bolt"}, {"qty", 2}, {"price", 10.0}}));
			BoltId = Bolt.Id();
			CHECK_EQ(Bolt.Get(ComputeKeys::Amount), 20.0);
			CHECK_EQ(Bolt.Get("summary").AsStr(), std::string_view("bolt: 20"));
			Base::Write(Bolt, Env.Vals({{"qty", 5}}));
			CHECK_EQ(Bolt.Get("summary").AsStr(), std::string_view("bolt: 50")); // through the amount, which changed first
			CHECK_EQ(Bolt.Get("twice").AsInt(), int64_t(10));
			CHECK_EQ(Bolt.Get("thrice").AsInt(), int64_t(15));
			Base::Write(Bolt, Env.Vals({{"name", "big bolt"}}));
			CHECK_EQ(Bolt.Get("summary").AsStr(), std::string_view("big bolt: 50"));
			CHECK_EQ(Base::Search(Items, FDomain{{"amount", ST_EQ, 50.0}}).Ids(), (std::vector<st_id>{BoltId}));
			CHECK_EQ(Items.Browse({NutId, BoltId}).Sum(ComputeKeys::Amount), 57.5);
			CHECK_ERROR("method 't_compute_forget' did not set 'broken'", Bolt.Get("broken"));
			CHECK(Host::Field("t.item", "summary").bComputed && !Host::Field("t.item", "summary").bStored);
			Env.Commit();
		}
		CHECK(Install({"tcomp3"})); // another app changes how the amount is worked out
		CHECK_EQ(Host::Chain("t.item", "t_compute_amount"), (FStrings{"tcomp3", "tcomp2"}));
		auto Handle = Host::NewEnv();
		FEnv Env(Handle.get());
		FRecordset Bolt = Env["t.item"].Browse({BoltId});
		CHECK_EQ(Bolt.Get(ComputeKeys::Amount), 50.0); // stored values stay until something they depend on changes
		Base::Write(Bolt, Env.Vals({{"price", 20.0}}));
		CHECK_EQ(Bolt.Get(ComputeKeys::Amount), 101.0);
		CHECK_EQ(Bolt.Get("summary").AsStr(), std::string_view("big bolt: 101"));
	});
}

static const FArea GArea("classes", {&AppTa1, &AppTa2, &AppTa3, &AppTb1, &AppTb2, &AppTbad, &AppTdup, &AppTkeep, &AppTmany1, &AppTmany2, &AppTmany3, &AppTcomp1, &AppTcomp2, &AppTcomp3, &AppTcyc, &AppTnometh, &AppTbaddep, &AppTbadpart, &AppTbadrel, &AppTbadreq, &AppTdel, &AppTdelbad, &AppTtree, &AppTorder, &AppTbadorder, &AppTclass1, &AppTclass2}, []
{
	StaticTests();
	RelationTests();
	DeleteTests();
	ComputedTests();
});
