// What waits in memory gives way to the database: a write that was put off, a value still to be worked out and a change
// still to be told of are sent before the database is asked about them, and a step that is refused is taken back
// whole, in one piece of work, in batches, or in records made together.
#include "records/Environment.h"
#include "worlds/LoginWorld.h"

using namespace Strata;

static TMethod<void()> RefuseState{"_t_refuse_state"}, RefuseName{"_t_refuse_name"}, MakeWaitTotal{"_t_make_wait_total"}, CountPieces{"_t_count_pieces"}, MakeWaitCode{"_t_make_wait_code"}, MakeBest{"_t_make_best"};
static int GTwinsRefused = 0;    // how often making an order found its twin's name taken
static int GPiecesWorkedOut = 0; // how often the pieces of orders were counted

// What making an order does besides, by the order's name: each is something an app's own create may do.
static void BesidesMaking(const FEnv& Env, const std::string& Name)
{
	if (Name == "with twin")
	{ // a record of its own step, which the database may refuse
		try
		{
			Env.Atomic([&]
			{ Base::Create(Env["t.w_tag"], Env.Vals({{"name", "A"}})); });
		}
		catch (const FError&)
		{
			++GTwinsRefused;
		}
	}
	if (Name == "tries")
	{ // a record that is taken back
		try
		{
			Env.Atomic([&]
			{
				Base::Create(Env["t.w_order"], Env.Vals({{"name", "undone"}}));
				throw FError("not after all");
			});
		}
		catch (const FError&)
		{
		}
	}
	if (Name == "brief")
	{
		Base::Unlink(Base::Create(Env["t.w_order"], Env.Vals({{"name", "gone again"}})));
	}
	if (Name == "with a brief line")
	{
		Base::Unlink(Base::Create(Env["t.w_line"], Env.Vals({{"name", "gone again"}})));
	}
	if (Name == "commits")
	{
		Env.Commit();
	}
	if (Name == "gives up")
	{
		Env.Rollback();
	}
	if (Name == "host commits") // the host's own code, not through the interface apps use (319)
	{
		Core::HostEnv(Env["t.w_order"])->Commit();
	}
	if (Name == "host gives up")
	{
		Core::HostEnv(Env["t.w_order"])->Rollback();
	}
}

STRATA_STATIC_APP(AppTwait, "twait", "1.0", "")
{
	App.Model("t.w_order")
		.Field("name", Char())
		.Field("state", Char().Default("draft"))
		.Field("amount", Integer())
		.Field("total", Integer().Compute(MakeWaitTotal).Depends({"amount"}).Stored())
		.Field("parent_id", Many2one("t.w_order"))
		.Field("line_ids", One2many("t.w_line", "order_id"))
		.Field("part_ids", One2many("t.w_part", "order_id"))
		.Field("pieces", Integer().Compute(CountPieces).Depends({"line_ids", "part_ids"}).Stored())
		.Rule("not_forbidden", NSLOCTEXT("twait", "NotForbidden", "None that is forbidden"), FDomain{{"name", ST_NE, "forbidden"}}, EPerm::Create, true)
		.AfterChange("_t_refuse_state", {"state"})
		.Method(RefuseState, [](TCall<void()>& Self)
	{
		for (const FRecordset Order : FRecordset(Self))
		{
			if (Order.Get("state").AsStr() == "refused")
			{
				throw FError("no order is ever refused");
			}
			if (Order.Get("state").AsStr() == "renamed")
			{
				Order.Set("name", "bad"); // which the other method is told of
			}
		}
	}).AfterChange("_t_refuse_name", {"name"})
		.Method(RefuseName, [](TCall<void()>& Self)
	{
		for (const FRecordset Order : FRecordset(Self))
		{
			if (Order.Get("name").AsStr() == "bad")
			{
				throw FError("no order is called bad");
			}
		}
	}).Method(MakeWaitTotal, [](TCall<void()>& Self)
	{
		for (const FRecordset Order : FRecordset(Self))
		{
			if (Order.Get("amount").AsInt() == 13)
			{
				throw FError("no total of 13");
			}
			Order.Set("total", Order.Get("amount").AsInt() * 2);
		}
	}).Method(CountPieces, [](TCall<void()>& Self)
	{
		++GPiecesWorkedOut;
		for (const FRecordset Order : FRecordset(Self))
		{
			Order.Set("pieces", static_cast<int64_t>(Order.Related("line_ids").Num() + Order.Related("part_ids").Num()));
		}
	}).Method(Base::Create, [](TCall<FRecordset(FVals)>& Self, FVals Vals)
	{
		BesidesMaking(Self.Env(), Vals.Has("name") ? std::string(Vals.Get("name").AsStr()) : std::string());
		return Self.Super(Vals);
	});
	// A line goes with its order, and hands the parts that are to be kept over to a spare line before it goes.
	App.Model("t.w_line").Field("name", Char()).Field("order_id", Many2one("t.w_order").OnDelete(Cascade)).Method(Base::Unlink, [](TCall<bool()>& Self)
	{
		const FEnv Env = Self.Env();
		const FRecordset Kept = Base::Search(Env["t.w_part"], FDomain{{"line_id", ST_IN, FValue::Ids(Self.Ids())}, {"name", ST_EQ, "kept"}});
		if (!Kept.IsEmpty())
		{
			const FRecordset Spare = Base::Create(Env["t.w_line"], Env.Vals({{"name", "spare"}}));
			for (const FRecordset Part : Kept)
			{
				Base::Write(Part, Env.Vals({{"line_id", FValue::Ref(Spare.Id())}})); // one record at a time: each waits
			}
		}
		return Self.Super();
	});
	App.Model("t.w_part").Field("name", Char()).Field("order_id", Many2one("t.w_order").OnDelete(Cascade)).Field("line_id", Many2one("t.w_line").OnDelete(Cascade));
	// Stands in the way of deleting its order, also by a link that is worked out from the first.
	App.Model("t.w_hold")
		.Field("order_id", Many2one("t.w_order").OnDelete(Restrict))
		.Field("best_id", Many2one("t.w_order").OnDelete(Restrict).Compute(MakeBest).Depends({"order_id"}).Stored())
		.Method(MakeBest, [](TCall<void()>& Self)
	{
		for (const FRecordset Hold : FRecordset(Self))
		{
			Hold.Set("best_id", Hold.Get("order_id"));
		}
	});
	App.Model("t.w_note").Field("order_id", Many2one("t.w_order"));
	App.Model("t.w_tag").Field("name", Char()).Unique("name_uniq", {"name"}, "That name is taken");
	App.Model("t.w_code").Field("name", Char()).Field("code", Char().Compute(MakeWaitCode).Depends({"name"}).Stored()).Unique("code_uniq", {"code"}, "That code is taken").Method(MakeWaitCode, [](TCall<void()>& Self)
	{
		for (const FRecordset Code : FRecordset(Self))
		{
			Code.Set("code", Code.Get("name"));
		}
	});
}

// A field that starts as a text no database could hold.
STRATA_STATIC_APP(AppTwaitzero, "twaitzero", "1.0", "")
{
	using namespace std::string_view_literals;
	App.Model("t.w_zero").Field("name", Char().Default(FValue("a\0b"sv)));
}

// A table whose column keeps a day, and the same table of another app, where it keeps a moment.
STRATA_STATIC_APP(AppTwaitday, "twaitday", "1.0", "")
{
	App.Model("t.w_day").Field("name", Char()).Field("at", Date());
}
STRATA_STATIC_APP(AppTwaitmoment, "twaitmoment", "1.0", "")
{
	App.Model("t.w_day").Field("name", Char()).Field("at", Datetime());
}

// Writes `Values` to each of the records in a step of its own, as a loop that goes on after a refusal does. Gives the
// names of the records whose step was refused, each with the reason.
static FStrings WriteEachInItsStep(const FEnv& Env, const FRecordset& Records, const std::vector<FVals>& Values)
{
	FStrings Refused;
	for (uint32_t At = 0; At < Records.Num(); ++At)
	{
		try
		{
			Env.Atomic([&]
			{ Base::Write(Records[At], Values[At]); });
		}
		catch (const FError& Refusal)
		{
			Refused.push_back(std::string(Records[At].Get("name").AsStr()) + ": " + Refusal.what());
		}
	}
	return Refused;
}

// How many records of a model meet the conditions, asked by somebody else: what is committed.
static int64_t Saved(const char* Model, const FDomain& Conditions)
{
	int64_t Count = 0;
	AsSystem([&](FEnv& Other)
	{ Count = Base::SearchCount(Other[Model], Conditions); });
	return Count;
}
// What a text field of a model's records holds, in the order they were made, read by somebody else.
static FStrings SavedTexts(const char* Model, const char* Field = "name")
{
	FStrings Texts;
	AsSystem([&](FEnv& Other)
	{
		for (const FRecordset Record : Base::Search(Other[Model], FDomain().OrderBy("id")))
		{
			Texts.emplace_back(Record.Get(Field).AsStr());
		}
	});
	return Texts;
}

static void DeletingTests()
{
	Run("deleting: who points at a record is asked of the database once every write that waited is there", []
	{
		Begin({"twait"});
		AsSystem([&](FEnv& Env)
		{
			const auto Order = [&](const char* Name)
			{ return Base::Create(Env["t.w_order"], Env.Vals({{"name", Name}})); };
			const auto MoveTo = [&](const FRecordset& Record, const FRecordset& To)
			{ Base::Write(Record, Env.Vals({{"order_id", FValue::Ref(To.Id())}})); };
			const FRecordset Old = Order("old");
			const FVals AtOld = Env.Vals({{"order_id", FValue::Ref(Old.Id())}});
			const FRecordset Line = Base::Create(Env["t.w_line"], AtOld), Hold = Base::Create(Env["t.w_hold"], AtOld), Note = Base::Create(Env["t.w_note"], AtOld);
			Env.Commit();
			// What was moved away from a record does not go with it, does not stand in its way, and keeps its new place.
			const FRecordset New = Order("new");
			for (const FRecordset& Moved : {Line, Hold, Note})
			{
				MoveTo(Moved, New); // each waits
			}
			CHECK(Base::Unlink(Old));
			CHECK_EQ(Note.Related("order_id").Ids(), New.Ids());
			Env.Commit();
			for (const char* Model : {"t.w_line", "t.w_hold", "t.w_note"})
			{
				CHECK_EQ(Saved(Model, FDomain{{"order_id", ST_EQ, New.Id()}}), 1);
			}
			// What was moved to a record is its own when that one is deleted: it stands in the way, ...
			const FRecordset Held = Order("held");
			MoveTo(Hold, Held);
			CHECK_ERROR("1 t.w_hold record still refers to it", Base::Unlink(Held));
			Env.Rollback();
			// ... goes with it, or lets go of it.
			const FRecordset Doomed = Order("doomed");
			MoveTo(Line, Doomed);
			MoveTo(Note, Doomed);
			CHECK(Base::Unlink(Doomed));
			CHECK(Line.Exists().IsEmpty() && Note.Related("order_id").IsEmpty());
			Env.Commit();
			CHECK_EQ(Saved("t.w_line", FDomain()), 0);
			CHECK_EQ(Saved("t.w_note", FDomain{{"order_id", ST_EQ, false}}), 1);
		});
	});

	Run("deleting: what a record's own unlink moved away just before stays, and nothing is worked out for a record on its way out", []
	{
		Begin({"twait"});
		AsSystem([&](FEnv& Env)
		{
			const FRecordset Order = Base::Create(Env["t.w_order"], Env.Vals({{"name", "going"}}));
			const FVals OfOrder = Env.Vals({{"order_id", FValue::Ref(Order.Id())}});
			const FRecordset Line = Base::Create(Env["t.w_line"], OfOrder);
			Base::Create(Env["t.w_part"], OfOrder);
			const FRecordset Kept = Base::Create(Env["t.w_part"], Env.Vals({{"name", "kept"}, {"line_id", FValue::Ref(Line.Id())}}));
			const FRecordset Lost = Base::Create(Env["t.w_part"], Env.Vals({{"name", "lost"}, {"line_id", FValue::Ref(Line.Id())}}));
			Env.Commit();
			CHECK_EQ(Order.Get("pieces").AsInt(), 2);
			const int Counted = GPiecesWorkedOut;
			CHECK(Base::Unlink(Order)); // its line goes with it, then its part
			Env.Commit();
			CHECK_EQ(GPiecesWorkedOut, Counted);
			CHECK(Lost.Exists().IsEmpty());
			CHECK_EQ(Saved("t.w_part", FDomain{{"line_id.name", ST_EQ, "spare"}, {"id", ST_EQ, Kept.Id()}}), 1);
			CHECK_EQ(Saved("t.w_part", FDomain()), 1);
		});
	});
}

static void SearchingTests()
{
	Run("searching: a record just put under another is found below it, counted there and in its totals", []
	{
		Begin({"twait"});
		AsSystem([&](FEnv& Env)
		{
			const FRecordset Orders = Env["t.w_order"];
			const FRecordset Child = Base::Create(Orders, Env.Vals({{"name", "child"}}));
			Env.Commit();
			const auto Below = [&](const FRecordset& Top)
			{ return FDomain{{"id", ST_CHILD_OF, Top.Id()}}; };
			const auto Under = [&](const FRecordset& Top)
			{
				const FRecordset Parent = Base::Create(Orders, Env.Vals({{"name", "parent"}}));
				Base::Write(Parent, Env.Vals({{"parent_id", FValue::Ref(Top.Id())}}));
				Base::Write(Child, Env.Vals({{"parent_id", FValue::Ref(Parent.Id())}})); // waits
				return Parent;
			};
			const FRecordset Top = Base::Create(Orders, Env.Vals({{"name", "top"}}));
			CHECK_EQ(Base::Search(Orders, Below(Top)).Num(), 1u);
			const FRecordset First = Under(Top);
			CHECK_EQ(Base::Search(Orders, Below(Top).OrderBy("id")).Ids(), Sorted({Child.Id(), Top.Id(), First.Id()}));
			const FRecordset Second = Under(First);
			CHECK_EQ(Base::SearchCount(Orders, Below(Top)), 4);
			Under(Second);
			CHECK_EQ(Orders.ReadGroup(Below(Top), {}, {"__count"})[0][0].AsInt(), 5);
		});
	});
}

static void StepTests()
{
	Run("steps: a change that a method refuses is taken back with its own step, which is the one that fails", []
	{
		Begin({"twait"});
		AsSystem([&](FEnv& Env)
		{
			const FRecordset Orders = Env["t.w_order"];
			const FRecordset Three = Orders.CreateMany({Env.Vals({{"name", "one"}}), Env.Vals({{"name", "two"}}), Env.Vals({{"name", "three"}})});
			Env.Commit();
			// Told of afterwards: the first one's new state is refused.
			CHECK_EQ(WriteEachInItsStep(Env, Three, {Env.Vals({{"state", "refused"}}), Env.Vals({{"state", "fine"}}), Env.Vals({{"state", "fine"}})}), FStrings{"one: no order is ever refused"});
			Env.Commit();
			CHECK_EQ(Saved("t.w_order", FDomain{{"state", ST_EQ, "refused"}}), 0);
			CHECK_EQ(Saved("t.w_order", FDomain{{"state", ST_EQ, "fine"}}), 2);
			// Worked out afterwards: the second one's total cannot be.
			CHECK_EQ(WriteEachInItsStep(Env, Three, {Env.Vals({{"amount", 1}}), Env.Vals({{"amount", 13}}), Env.Vals({{"amount", 3}})}), FStrings{"two: no total of 13"});
			Env.Commit();
			CHECK_EQ(Saved("t.w_order", FDomain{{"amount", ST_EQ, 13}}), 0);
			CHECK_EQ(Saved("t.w_order", FDomain{{"total", ST_GT, 0}}), 2);
			// Without a step around it the refusal comes with whatever sends the change, and again with the commit.
			Base::Write(Three[0], Env.Vals({{"state", "refused"}}));
			CHECK_ERROR("no order is ever refused", Base::SearchCount(Orders, FDomain()));
			CHECK_ERROR("no order is ever refused", Env.Commit());
			Base::Write(Three[0], Env.Vals({{"state", "fine"}}));
			Env.Commit();
			CHECK_EQ(Saved("t.w_order", FDomain{{"state", ST_EQ, "fine"}}), 3);
			// What a method changed before another refused waits with the rest, as what it was before all of it.
			Base::Write(Three[0], Env.Vals({{"state", "renamed"}}));
			Base::Write(Three[1], Env.Vals({{"state", "refused"}}));
			CHECK_ERROR("no order is ever refused", Env.Commit());
			Base::Write(Three[1], Env.Vals({{"state", "fine"}}));
			CHECK_ERROR("no order is called bad", Env.Commit());
			Env.Rollback();
			CHECK_EQ(SavedTexts("t.w_order"), (FStrings{"one", "two", "three"}));
		});
	});

	Run("steps: what the database refuses of a worked-out value is refused to the step that made it", []
	{
		Begin({"twait"});
		AsSystem([&](FEnv& Env)
		{
			const FRecordset Codes = Env["t.w_code"];
			Base::Create(Codes, Env.Vals({{"name", "A"}}));
			const FRecordset Three = Codes.CreateMany({Env.Vals({{"name", "one"}}), Env.Vals({{"name", "two"}}), Env.Vals({{"name", "three"}})});
			Env.Commit();
			const FStrings Refused = WriteEachInItsStep(Env, Three, {Env.Vals({{"name", "B"}}), Env.Vals({{"name", "A"}}), Env.Vals({{"name", "C"}})});
			CHECK(Refused.size() == 1 && Has(Refused[0], "two: ") && Has(Refused[0], "That code is taken"));
			Env.Commit();
			CHECK_EQ(SavedTexts("t.w_code", "code"), (FStrings{"A", "B", "two", "C"}));
			// Made with others, in a step of its own inside their making: only that step is refused.
			Base::Create(Env["t.w_tag"], Env.Vals({{"name", "A"}}));
			const FRecordset Made = Env["t.w_order"].CreateMany({Env.Vals({{"name", "plain"}}), Env.Vals({{"name", "with twin"}}), Env.Vals({{"name", "plain"}})});
			Env.Commit();
			CHECK(Made.Num() == 3 && GTwinsRefused == 1);
			CHECK_EQ(Saved("t.w_order", FDomain()), 3);
			CHECK_EQ(Saved("t.w_tag", FDomain()), 1);
		});
	});
}

static void BatchTests()
{
	Run("batches: when one fails, what all of them did is taken back, in the database and in what the work around them holds", []
	{
		Begin({"twait"});
		AsSystem([&](FEnv& Env)
		{
			const FRecordset Orders = Env["t.w_order"];
			const FRecordset Three = Orders.CreateMany({Env.Vals({{"name", "one"}, {"amount", 1}}), Env.Vals({{"name", "two"}, {"amount", 1}}), Env.Vals({{"name", "three"}, {"amount", 1}})});
			Env.Commit();
			Base::Write(Three[0], Env.Vals({{"state", "before"}})); // the work around the batches stays
			int Batches = 0;
			const auto ChangeAndFail = [&](const FRecordset& Batch)
			{
				Base::Write(Batch, Batch.Env().Vals({{"name", "changed"}})); // one record: it waits
				if (++Batches == 2)
				{
					Base::Write(Batch.Env()["t.w_order"].Browse(Three.Ids()), Batch.Env().Vals({{"amount", 5}})); // several: their totals wait
					throw FError("stop here");
				}
			};
			CHECK_ERROR("stop here", Orders.ForEachBatch(FDomain(), 1, ChangeAndFail));
			CHECK_EQ(Batches, 2);
			CHECK_EQ(NamesOf(Three), (FStrings{"one", "two", "three"}));
			CHECK(Three[0].Get("amount").AsInt() == 1 && Three[0].Get("state").AsStr() == "before");
			Env.Commit();
			CHECK_EQ(SavedTexts("t.w_order"), (FStrings{"one", "two", "three"}));
			CHECK_EQ(Saved("t.w_order", FDomain{{"amount", ST_EQ, 1}, {"total", ST_EQ, 2}}), 3);
			CHECK_EQ(Saved("t.w_order", FDomain{{"state", ST_EQ, "before"}}), 1);
			// The same for work lent the transaction in one piece.
			Core::FEnv* Mine = Core::Owner(Env.Raw());
			Core::FEnv Other(Mine->OwningDatabase);
			const FEnv Theirs(&Other.Abi);
			CHECK_ERROR("stop there", Core::WorkInTransactionOf(*Mine, Other, [&]
			{
				Base::Write(Theirs["t.w_order"].Browse(Three.Ids()), Theirs.Vals({{"amount", 7}}));
				throw FError("stop there");
			}));
			CHECK_EQ(Three[1].Get("amount").AsInt(), 1);
			Env.Commit();
			CHECK_EQ(Saved("t.w_order", FDomain{{"amount", ST_EQ, 1}, {"total", ST_EQ, 2}}), 3);
		});
	});

	Run("batches: after them the work around them asks again what it may do, also when it had changed rights itself", []
	{
		Begin({"twait"});
		const auto Handle = Host::NewEnvAs(2);
		const FEnv Env(Handle.get());
		Base::Create(Env.Sudo()["t.w_order"], Env.Vals({{"name", "one"}}));
		const auto MayReadNotes = [](const FEnv& In)
		{
			try
			{
				return Base::SearchCount(In["t.w_note"], FDomain()) == 0;
			}
			catch (const FAccessError&)
			{
				return false;
			}
		};
		const FRecordset Role = Base::Create(Env["res.groups"], Env.Vals({{"name", "No notes"}})); // rights changed by the work itself
		CHECK(MayReadNotes(Env));
		Env["t.w_order"].ForEachBatch(FDomain(), 10, [&](const FRecordset& Batch)
		{
			const FEnv In = Batch.Env();
			Base::Create(In["ir.model.access"], In.Vals({{"name", "notes"}, {"model_id", FValue::Ref(In.Ref("twait.model_t_w_note").Id())}, {"group_id", FValue::Ref(Role.Id())}, {"mode", "forbid"}, {"perm_read", true}}));
			Base::Write(In["res.users"].Browse({2}), In.Vals({{"group_ids", FValue::Ids({In.Ref("base.group_system").Id(), Role.Id()})}}));
		});
		CHECK(!MayReadNotes(Env));
	});
}

static void MadeTogetherTests()
{
	Run("records made together: one that was taken back or deleted again meanwhile is not asked for at the end", []
	{
		Begin({"twait"});
		const auto Handle = Host::NewEnvAs(2);
		const FEnv Env(Handle.get());
		const FRecordset Orders = Env["t.w_order"];
		// One the rule does not let through is refused whatever else is deleted or taken back meanwhile: another order, or the
		// first line there ever was, which has the number of the first order.
		CHECK_ACCESS("", Orders.CreateMany({Env.Vals({{"name", "forbidden"}}), Env.Vals({{"name", "with a brief line"}})}));
		CHECK_ACCESS("", Orders.CreateMany({Env.Vals({{"name", "forbidden"}}), Env.Vals({{"name", "brief"}})}));
		CHECK_ACCESS("", Orders.CreateMany({Env.Vals({{"name", "forbidden"}}), Env.Vals({{"name", "tries"}})}));
		CHECK_EQ(Orders.CreateMany({Env.Vals({{"name", "plain"}}), Env.Vals({{"name", "tries"}}), Env.Vals({{"name", "brief"}})}).Num(), 3u);
		Env.Commit();
		CHECK_EQ(SavedTexts("t.w_order"), (FStrings{"plain", "tries", "brief"}));
		// What the rule does not let through is still refused, and the others with it.
		CHECK_ACCESS("", Orders.CreateMany({Env.Vals({{"name", "plain"}}), Env.Vals({{"name", "forbidden"}})}));
		Env.Commit();
		CHECK_EQ(Saved("t.w_order", FDomain()), 3);
	});

	Run("records made together: the work is neither committed nor given up in the middle of them", []
	{
		Begin({"twait"});
		AsSystem([&](FEnv& Env)
		{
			const FRecordset Orders = Env["t.w_order"];
			Base::Create(Orders, Env.Vals({{"name", "before"}}));
			for (const char* Ending : {"commits", "gives up", "host commits", "host gives up"})
			{
				CHECK_ERROR("not from inside it", Orders.CreateMany({Env.Vals({{"name", "plain"}}), Env.Vals({{"name", Ending}})}));
				CHECK_EQ(NamesOf(Base::Search(Orders, FDomain())), FStrings{"before"});
			}
			Env.Rollback();
			CHECK_EQ(Saved("t.w_order", FDomain()), 0);
			// One made by itself may: nothing is open around it.
			Base::Create(Orders, Env.Vals({{"name", "kept"}}));
			Base::Create(Orders, Env.Vals({{"name", "commits"}}));
			Env.Rollback();
			CHECK_EQ(SavedTexts("t.w_order"), FStrings{"kept"});
			Base::Create(Orders, Env.Vals({{"name", "dropped"}}));
			Base::Create(Orders, Env.Vals({{"name", "gives up"}}));
			Env.Commit();
			CHECK_EQ(SavedTexts("t.w_order"), (FStrings{"kept", "gives up"}));
		});
	});
}

static void KeptCopyTests()
{
	Run("saving: a text with a zero byte is refused as a field's own default too", []
	{
		Begin({});
		std::string Why;
		CHECK(!Install({"twaitzero"}, &Why) && Has(Why, "takes UTF-8 text without zero bytes"));
	});

	Run("connections: none keeps what it knew of a table that went and came back with another kind of column, waiting or at work meanwhile", []
	{
		for (const bool bAtWork : {false, true})
		{
			Begin({"twaitday"});
			{ // two connections learn the kind of the column, and wait: whoever uninstalls takes one, and the other is left
				const Host::FEnvPtr Learners[] = {Host::NewEnv(), Host::NewEnv()};
				for (const Host::FEnvPtr& Learner : Learners)
				{
					const FEnv Env(Learner.get());
					Base::Create(Env["t.w_day"], Env.Vals({{"name", "a day"}, {"at", "2026-01-02"}}));
				}
				for (const Host::FEnvPtr& Learner : Learners)
				{
					FEnv(Learner.get()).Commit();
				}
			}
			{
				const auto Handle = Host::NewEnv();
				const FEnv AtWork(Handle.get());
				if (bAtWork)
				{
					CHECK_EQ(Base::SearchCount(AtWork["res.groups"], FDomain{{"id", ST_EQ, 0}}), 0); // the same connection, on something else
				}
				std::string Why;
				CHECK(Host::Uninstall("twaitday", Why));
				CHECK(Install({"twaitmoment"}));
			}
			// Every connection that waits is put to work at once: whichever knew the table is among them.
			std::vector<Host::FEnvPtr> Handles;
			for (int Count = 0; Count < 8; ++Count)
			{
				Handles.push_back(Host::NewEnv());
				const FEnv Env(Handles.back().get());
				Base::Create(Env["t.w_day"], Env.Vals({{"name", "a moment"}, {"at", "2026-01-02 10:20:30"}}));
			}
			for (const Host::FEnvPtr& Handle : Handles)
			{
				FEnv(Handle.get()).Commit();
			}
			CHECK_EQ(Saved("t.w_day", FDomain{{"at", ST_EQ, "2026-01-02 10:20:30"}}), 8);
		}
	});
}

static const FArea GArea("waiting", {&AppTwait, &AppTwaitzero, &AppTwaitday, &AppTwaitmoment}, []
{
	DeletingTests();
	SearchingTests();
	StepTests();
	BatchTests();
	MadeTogetherTests();
	KeptCopyTests();
});
