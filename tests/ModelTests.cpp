// What a model's methods and field types do: recordsets, copy, defaults, onchange, commands, search,
// dates, money, computed fields, unique and check rules.
#include "Harness.h"

using namespace Strata;

// Every kind of field that is not a plain number, text or link.
struct FTEvent : TModel<FTEvent>
{
	static constexpr auto _name = "t.event";
	static constexpr auto _description = "Event";

	FChar Name = Char("name").Required().Size(8);
	FDate Day = Date("day");
	FDatetime StartsAt = Datetime("starts_at");
	FFloat Price = Float("price").Digits(2);
	FMonetary Fee = Monetary("fee");
	FHtml Body = Html("body");
	FBinary Picture = Binary("picture");
	FJson Extra = Json("extra");
	TMany2one<FResCurrency> CurrencyId = Many2one("currency_id", "res.currency");
	FMany2one CompanyId = Many2one("company_id", "res.company").DefaultFrom("_default_company");
};

// What the base model looks after by itself, and defaults that a method gives.
struct FTTask : TModel<FTTask>
{
	static constexpr auto _name = "t.task";
	static constexpr auto _description = "Task";

	FChar Name = Char("name").Required().Index();
	FBoolean Active = Boolean("active").Default(true);
	FDate Due = Date("due").DefaultFrom("_default_due");
	FInteger Priority = Integer("priority").DefaultFrom("_default_priority");
	FDate DateStart = Date("date_start");
	FDate DateEnd = Date("date_end");
	FChar Code = Char("code");

	// Rules the database keeps.
	FConstraint NameUnique = Unique("name_uniq", {"name"}, "A task with this name already exists");
	FConstraint CodeUnique = Unique("code_uniq", {"code", "priority"}, "That code is taken for this priority");
	FConstraint PriorityRange = Check("priority_range", FDomain{{"priority", ST_GE, 0}} && FDomain{{"priority", ST_LE, 10}}, "The priority goes from 0 to 10");

	// A rule a method keeps: run when a task is created, and when one of the two dates is written.
	STRATA_CONSTRAINS("_check_dates", CheckDates, "date_start", "date_end")
	void CheckDates_Implementation()
	{
		for (FTTask& Task : *this)
		{
			if (!Task.Get("date_start").IsNull() && !Task.Get("date_end").IsNull() && Task.DateEnd.Get() < Task.DateStart.Get())
			{
				throw FError("Task " + Task.Name + " cannot end before it starts");
			}
		}
	}

	STRATA_METHOD("_default_due", DefaultDue)
	FValue DefaultDue_Implementation()
	{
		return Today() + 7;
	}
	STRATA_METHOD("_default_priority", DefaultPriority)
	int64_t DefaultPriority_Implementation()
	{
		if (Env().Context("t_no_priority").AsBool())
		{
			throw FError("no priority can be worked out");
		}
		return 3;
	}
};
struct FTPlain : TModel<FTPlain>
{
	static constexpr auto _name = "t.plain";
	static constexpr bool _log_access = false;

	FChar Name = Char("name");
};
// Computed fields that list records or can be set, and a related field that can be written through.
struct FTBox : TModel<FTBox>
{
	static constexpr auto _name = "t.box";
	static constexpr auto _description = "Box";

	FChar Name = Char("name").Required();
	FFloat Width = Float("width");
	FFloat Height = Float("height");
	FFloat Area = Float("area").Compute("_compute_area").Inverse("_inverse_area").Depends({"width", "height"}).Store();
	TMany2one<FTBox> ParentId = Many2one("parent_id", "t.box");
	TOne2many<FTBox> ChildIds = One2many("child_ids", "t.box", "parent_id");
	FChar ParentName = Char("parent_name").Related("parent_id.name").Readonly(false);
	TMany2many<FTBox> SiblingIds = Many2many("sibling_ids", "t.box").Compute("_compute_siblings").Depends({"parent_id", "parent_id.child_ids"});
	// The box of the same name as `kept_in`, worked out and kept: the list of a box it goes to or leaves.
	FChar KeptIn = Char("kept_in");
	FMany2one ShelfId = Many2one("shelf_id", "t.box").Compute("_compute_shelf").Depends({"kept_in"}).Store();
	FOne2many OnShelfIds = One2many("on_shelf_ids", "t.box", "shelf_id");
	TOne2many<FTBox> BigChildIds = One2many("big_child_ids", "t.box").Compute("_compute_big").Depends({"child_ids.area"});

	STRATA_METHOD("_compute_area", ComputeArea)
	void ComputeArea_Implementation()
	{
		for (FTBox& Box : *this)
		{
			Box.Area = Box.Width * Box.Height;
		}
	}
	// A given area keeps the width and changes the height.
	STRATA_METHOD("_inverse_area", InverseArea)
	void InverseArea_Implementation()
	{
		for (FTBox& Box : *this)
		{
			const double Wide = Box.Width;
			if (Wide > 0)
			{
				Box.Height = Box.Area / Wide;
			}
		}
	}
	STRATA_METHOD("_compute_shelf", ComputeShelf)
	void ComputeShelf_Implementation()
	{
		for (FTBox& Box : *this)
		{
			Box.ShelfId = std::string(Box.KeptIn).empty() ? FRecordset() : Search(FDomain{{"name", ST_EQ, std::string(Box.KeptIn)}});
		}
	}
	STRATA_METHOD("_compute_siblings", ComputeSiblings)
	void ComputeSiblings_Implementation()
	{
		for (FTBox& Box : *this)
		{
			if (Box.ParentId)
			{
				Box.SiblingIds = Search(FDomain{{"parent_id", ST_EQ, FValue::Ref(Box.ParentId.Id())}, {"id", ST_NE, Box.Id()}});
			}
			else
			{
				Box.SiblingIds = FRecordset();
			}
		}
	}
	STRATA_METHOD("_compute_big", ComputeBig)
	void ComputeBig_Implementation()
	{
		for (FTBox& Box : *this)
		{
			Box.BigChildIds = Search(FDomain{{"parent_id", ST_EQ, FValue::Ref(Box.Id())}, {"area", ST_GT, 10.0}});
		}
	}
};
// A length that names a currency: only an amount of money has one.
struct FTBadCurrency : TModel<FTBadCurrency>
{
	static constexpr auto _name = "t.badcurrency";
	static constexpr auto _description = "Length with a currency";

	FFloat Length = Float("length").CurrencyField("currency_id").DependsContext({"lang"});
};
STRATA_STATIC_APP(AppTbadcurrency, "tbadcurrency", "1.0", "")
{
	App.Register<FTBadCurrency>();
}
STRATA_STATIC_APP(AppTbadinverse, "tbadinverse", "1.0", "")
{
	App.Model("t.badinverse").Field("name", Char().Inverse("_inverse_name"));
}
STRATA_STATIC_APP(AppTbadlist, "tbadlist", "1.0", "")
{
	TMethod<void()> Fill{"t_fill"};
	Fill.Bind();
	App.Model("t.badlist").Field("name", Char()).Field("other_ids", Many2many("t.badlist").Compute(Fill).Stored()).Method(Fill, [](TCall<void()>&) {});
}
STRATA_STATIC_APP(AppTtypes, "ttypes", "1.0", "")
{
	App.Register<FTEvent, FTTask, FTPlain, FTBox>();
}
STRATA_STATIC_APP(AppTbadtypes, "tbadtypes", "1.0", "")
{
	App.Model("t.badtypes").Field("name", Char().Digits(2));
}
// Documents with lines: copy, defaults, onchange and the recordset helpers.
struct FTLine;
struct FTDoc : TModel<FTDoc>
{
	static constexpr auto _name = "t.doc";
	static constexpr auto _description = "Document";

	FChar Name = Char("name").Required();
	FChar Ref = Char("ref").Copy(false);
	FInteger Qty = Integer("qty").Default(1);
	FFloat Price = Float("price");
	FFloat Total = Float("total").Compute("_compute_total").Depends({"qty", "price"}).Store();
	FChar Note = Char("note");
	TMany2one<FTDoc> ParentId = Many2one("parent_id", "t.doc");
	TOne2many<FTLine> LineIds = One2many("line_ids", "t.line", "doc_id").Copy(true);
	FMany2many FriendIds = Many2many("friend_ids", "t.doc").Relation("t_doc_friend_rel");
	FFloat LineTotal = Float("line_total").Compute("_compute_line_total").Depends({"line_ids.amount"}).Store();

	STRATA_METHOD("_compute_line_total", ComputeLineTotal)
	void ComputeLineTotal_Implementation()
	{
		for (FTDoc& Doc : *this)
		{
			double Sum = 0;
			for (FRecordset Line : FRecordset(Doc.LineIds))
			{
				Sum += Line.Get("amount").AsFloat();
			}
			Doc.LineTotal = Sum;
		}
	}

	STRATA_METHOD("_compute_total", ComputeTotal)
	void ComputeTotal_Implementation()
	{
		for (FTDoc& Doc : *this)
		{
			Doc.Total = static_cast<double>(Doc.Qty) * Doc.Price;
		}
	}

	// Run in a form when the quantity changes.
	STRATA_ONCHANGE("_onchange_qty", OnchangeQty, "qty")
	void OnchangeQty_Implementation()
	{
		for (FTDoc& Doc : *this)
		{
			if (Doc.Qty > 10)
			{
				Doc.Note = "bulk";
			}
			if (Doc.Qty == 7)
			{
				Doc.FriendIds = FRecordset(Doc.ParentId);
			}
			if (Doc.Qty < 0)
			{
				throw FError("fewer than none");
			}
		}
	}
	STRATA_ONCHANGE("_onchange_ref", OnchangeRef, "ref")
	void OnchangeRef_Implementation()
	{
		for (FTDoc& Doc : *this)
		{
			Doc.Note = "ref " + Doc.Ref;
		}
	}

	STRATA_METHOD("copy", OnCopy)
	FRecordset OnCopy_Implementation(FSuper Super, FVals Values)
	{
		if (!Values.Has("name"))
		{
			Values.Set("name", Name + " (copy)");
		}
		return Super(Values);
	}

	STRATA_METHOD("default_get", OnDefaultGet)
	FVals OnDefaultGet_Implementation(FSuper Super)
	{
		FVals Values = Super();
		Values.Set("note", "new");
		return Values;
	}
};
struct FTLine : TModel<FTLine>
{
	static constexpr auto _name = "t.line";
	static constexpr auto _description = "Document Line";

	FChar Name = Char("name");
	TMany2one<FTDoc> DocId = Many2one("doc_id", "t.doc").Required().OnDelete(Cascade);
	FFloat Amount = Float("amount");
};
// Two mixins and a model that takes both, and a wizard.
struct FTStamped : TModel<FTStamped>
{
	static constexpr auto _name = "t.stamped";
	static constexpr bool _abstract = true;

	FChar Stamp = Char("stamp").Default("fresh");

	STRATA_METHOD("t_stamp_text", StampText)
	std::string StampText_Implementation()
	{
		return "stamp: " + Stamp;
	}
};
struct FTTagged : TModel<FTTagged>
{
	static constexpr auto _name = "t.tagged";
	static constexpr bool _abstract = true;

	FChar Tag = Char("tag");
};
struct FTMixed : TModel<FTMixed>
{
	static constexpr auto _name = "t.mixed";
	static constexpr auto _inherit = "t.stamped, t.tagged";

	FChar Name = Char("name");
};
struct FTWizard : TModel<FTWizard>
{
	static constexpr auto _name = "t.wizard";
	static constexpr bool _transient = true;

	FChar Name = Char("name");
};
STRATA_STATIC_APP(AppTdoc, "tdoc", "1.0", "")
{
	App.Register<FTDoc, FTLine, FTStamped, FTTagged, FTMixed, FTWizard>();
}
STRATA_STATIC_APP(AppTbadrule, "tbadrule", "1.0", "")
{
	App.Model("t.badrule").Field("name", Char()).Unique("nope_uniq", {"nope"}, "never");
}
// Checks that look further than the record itself, or at what is not kept with it.
STRATA_STATIC_APP(AppTbadcheck, "tbadcheck", "1.0", "")
{
	App.Model("t.badcheck").Field("name", Char()).Field("parent_id", Many2one("t.badcheck")).Check("far", FDomain{{"parent_id.name", ST_EQ, "x"}}, "never");
}
STRATA_STATIC_APP(AppTbadkept, "tbadkept", "1.0", "")
{
	App.Model("t.badkept").Field("name", Char()).Field("parent_id", Many2one("t.badkept")).Field("far", Related("parent_id.name")).Check("kept", FDomain{{"far", ST_EQ, "x"}}, "never");
}
// Another app says a rule of t.task anew, and adds one without words.
STRATA_STATIC_APP(AppTtypesmore, "ttypesmore", "1.0", "ttypes")
{
	App.Extend("t.task").Check("priority_range", FDomain{{"priority", ST_LE, 20}}, "The priority goes up to 20").Check("wordless", FDomain{{"priority", ST_NE, 13}}, "");
}
STRATA_STATIC_APP(AppTbaddefault, "tbaddefault", "1.0", "")
{
	App.Model("t.baddefault").Field("name", Char().DefaultFrom("_default_nowhere"));
}

static void ModelTests()
{

	Run("recordsets: filtered, sorted, mapped, the set operations, exists and ensure_one", [&]
	{
		Begin({"tdoc"});
		auto Handle = Host::NewEnv();
		FEnv Env(Handle.get());
		FTDoc Docs = Cast<FTDoc>(Env["t.doc"]);
		FTDoc Apple = Docs.Create({{"name", "Apple"}, {"qty", 2}, {"price", 5.0}});
		FTDoc Banana = Docs.Create({{"name", "Banana"}, {"qty", 20}, {"price", 1.0}, {"parent_id", FValue::Ref(Apple.Id())}});
		FTDoc Cherry = Docs.Create({{"name", "Cherry"}, {"qty", 3}, {"price", 2.0}, {"parent_id", FValue::Ref(Apple.Id())}});
		FTDoc All = Docs.Search(FDomain().OrderBy("name"));
		CHECK_EQ(All.Num(), uint32_t(3));

		FTDoc Many = All.Filtered([](FTDoc& Doc)
		{ return Doc.Qty > 2; });
		CHECK_EQ(NamesOf(Many), (FStrings{"Banana", "Cherry"}));
		CHECK_EQ(NamesOf(All.Sorted([](FTDoc& Doc)
		{ return Doc.Total.Get(); })),
		         (FStrings{"Cherry", "Apple", "Banana"}));
		CHECK_EQ(NamesOf(All.Sorted([](FTDoc& Doc)
		{ return Doc.Total.Get(); }, true)),
		         (FStrings{"Banana", "Apple", "Cherry"}));
		CHECK_EQ(NamesOf(All.Sorted("qty", true)), (FStrings{"Banana", "Cherry", "Apple"}));
		CHECK_EQ(All.Mapped([](FTDoc& Doc)
		{ return Doc.Qty.Get(); }),
		         (std::vector<int64_t>{2, 20, 3}));
		CHECK_EQ(NamesOf(All.Mapped("parent_id")), (FStrings{"Apple"}));
		CHECK_EQ(NamesOf(Many.Mapped("parent_id.parent_id")), FStrings{}); // Apple has no parent
		const FRecordset Plain = All;
		CHECK_EQ(Plain.Values("name").size(), size_t(3));
		CHECK(Plain.Values("name")[1].AsStr() == "Banana");
		CHECK_EQ(NamesOf(Plain.Filtered([](FRecordset Record)
		{ return Record.Get("qty").AsInt() < 10; })),
		         (FStrings{"Apple", "Cherry"}));
		CHECK_EQ(NamesOf(Plain.Sorted([](FRecordset Record)
		{ return Record.Get("price").AsFloat(); })),
		         (FStrings{"Banana", "Cherry", "Apple"}));

		CHECK_EQ(NamesOf(Apple | Many), (FStrings{"Apple", "Banana", "Cherry"}));
		CHECK_EQ(NamesOf(Many | All), (FStrings{"Banana", "Cherry", "Apple"})); // each once, in the order met
		CHECK_EQ(NamesOf(All & Many), (FStrings{"Banana", "Cherry"}));
		CHECK_EQ(NamesOf(All - Many), (FStrings{"Apple"}));
		CHECK((Many - All).IsEmpty());
		CHECK(All.SameAs(Many | Apple) && !All.SameAs(Many));
		CHECK(All.Contains(Banana.Id()) && !Many.Contains(Apple.Id()));
		CHECK_ERROR("records of 't.doc' and of 't.line' cannot be put together", All | Env["t.line"]);

		CHECK_EQ(Apple.EnsureOne().Id(), Apple.Id());
		CHECK_ERROR("expected one record of 't.doc', got 3", All.EnsureOne());
		CHECK_ERROR("expected one record of 't.doc', got 0", Docs.EnsureOne());
		Cherry.Unlink();
		CHECK_EQ(NamesOf(All.Exists()), (FStrings{"Apple", "Banana"}));
		CHECK_EQ(NamesOf(Docs.Browse({Banana.Id(), 999999, Apple.Id()}).Exists()), (FStrings{"Banana", "Apple"}));
		Env.Rollback();
	});

	Run("copy duplicates a record: lines come along when asked, some fields start over", [&]
	{
		Begin({"tdoc"});
		auto Handle = Host::NewEnv();
		FEnv Env(Handle.get());
		FTDoc Docs = Cast<FTDoc>(Env["t.doc"]);
		FTLine Lines = Cast<FTLine>(Env["t.line"]);
		FTDoc Friend = Docs.Create({{"name", "Friend"}});
		FTDoc First = Docs.Create({{"name", "First"}, {"ref", "R-1"}, {"qty", 4}, {"price", 2.5}, {"friend_ids", FValue::Ids({Friend.Id()})}});
		Lines.Create({{"name", "one"}, {"doc_id", FValue::Ref(First.Id())}, {"amount", 1.5}});
		Lines.Create({{"name", "two"}, {"doc_id", FValue::Ref(First.Id())}, {"amount", 2.5}});
		FTDoc Second = First.Copy();
		CHECK(Second.Id() != First.Id() && Second.Name == "First (copy)"); // the model's own copy names it
		CHECK(Second.Ref == "" && Second.Qty == 4);                        // ref is declared Copy(false)
		CHECK_EQ(static_cast<double>(Second.Total), 10.0);
		CHECK_EQ(NamesOf(Second.FriendIds), (FStrings{"Friend"}));
		CHECK_EQ(Second.LineIds.Num(), uint32_t(2));
		CHECK_EQ(First.LineIds.Num(), uint32_t(2));
		CHECK_EQ(Second.LineIds.Sum(&FTLine::Amount), 4.0);
		CHECK(!FRecordset(First.LineIds).Contains(FRecordset(Second.LineIds).Id(0)));
		FTDoc Third = First.Copy({{"name", "Third"}, {"qty", 1}});
		CHECK(Third.Name == "Third" && Third.Qty == 1);
		CHECK_EQ(NamesOf((First | Friend).Copy({{"name", "Twin"}})), (FStrings{"Twin", "Twin"})); // several at once
		Env.Rollback();
	});

	Run("defaults: default_get, an override of it, and default_<field> in the context", [&]
	{
		Begin({"tdoc"});
		auto Handle = Host::NewEnv();
		FEnv Env(Handle.get());
		FTDoc Docs = Cast<FTDoc>(Env["t.doc"]);
		FVals Start = Base::DefaultGet(Docs);
		CHECK(Start.Get("qty").AsInt() == 1 && Start.Get("note").AsStr() == "new" && !Start.Has("price"));
		FTDoc Plain = Docs.Create({{"name", "Plain"}});
		CHECK(Plain.Note == "new" && Plain.Qty == 1); // create asks default_get, since the model overrides it
		{
			const FContextScope Scope = Env.WithContext({{"default_price", 9.5}, {"default_qty", 7}});
			FTDoc Priced = Docs.Create({{"name", "Priced"}});
			CHECK(Priced.Qty == 7 && static_cast<double>(Priced.Price) == 9.5);
			FTDoc Said = Docs.Create({{"name", "Said"}, {"qty", 2}});
			CHECK(Said.Qty == 2); // a value given wins over a default
		}
		{ // a list of links can be a default as well, and lives on when what it was made from is gone
			std::vector<st_id> Friends{Plain.Id(), Docs.Create({{"name", "Other"}}).Id()};
			const std::vector<st_id> Wanted = Friends;
			const FContextScope Scope = Env.WithContext({{"default_friend_ids", FValue::Ids(Friends)}});
			std::fill(Friends.begin(), Friends.end(), st_id(0));
			const FTDoc Befriended = Docs.Create({{"name", "Befriended"}});
			CHECK(Befriended.Related("friend_ids").Ids() == Wanted);
			const FRecordset Two = Docs.Browse({Plain.Id(), Befriended.Id()});
			CHECK(Two.Related("friend_ids").Ids() == Wanted); // of several records: what any of them leads to
			CHECK_ERROR("expected one record of 't.doc', got 2", Two.Get("name"));
		}
		CHECK_ERROR("of a kind this host cannot keep", Core::FVal::From([]
		{ st_value Value{}; Value.type = 99; return Value; }()));
		FTLine Lines = Cast<FTLine>(Env["t.line"]);
		{
			const FContextScope Scope = Env.WithContext({{"default_doc_id", static_cast<int64_t>(Plain.Id())}});
			FTLine Line = Lines.Create({{"name", "in context"}}); // t.line has no default_get of its own
			CHECK_EQ(Line.DocId.Id(), Plain.Id());
		}
		CHECK_ERROR("is required", Lines.Create({{"name", "nowhere"}}));
		Env.Rollback();
	});

	Run("name_search finds records by their name; onchange shows what a form would hold", [&]
	{
		Begin({"tdoc"});
		auto Handle = Host::NewEnv();
		FEnv Env(Handle.get());
		FTDoc Docs = Cast<FTDoc>(Env["t.doc"]);
		Docs.Create({{"name", "Red apple"}, {"qty", 1}});
		Docs.Create({{"name", "Green APPLE"}, {"qty", 5}});
		Docs.Create({{"name", "Pear"}, {"qty", 5}});
		CHECK_EQ(Docs.NameSearch("apple").Num(), uint32_t(2));
		CHECK_EQ(NamesOf(Docs.NameSearch("apple", FDomain{{"qty", ST_GT, 2}})), (FStrings{"Green APPLE"}));
		CHECK_EQ(Docs.NameSearch("", FDomain(), 2).Num(), uint32_t(2));
		CHECK_EQ(Docs.NameSearch("").Num(), uint32_t(3));
		Env.Commit();

		// A new form: nothing is saved, required fields may still be empty.
		FVals Shown = Base::Onchange(Docs, Env.Vals({{"qty", 50}, {"price", 2.0}}), "qty");
		CHECK(Shown.Get("note").AsStr() == "bulk");
		CHECK_EQ(Shown.Get("total").AsFloat(), 100.0);
		CHECK(!Shown.Has("qty") && !Shown.Has("price")); // as the form has them
		CHECK_EQ(Docs.SearchCount(FDomain()), int64_t(3));
		// Only the methods watching the changed field run.
		Shown = Base::Onchange(Docs, Env.Vals({{"qty", 50}, {"ref", "X"}}), "ref");
		CHECK(Shown.Get("note").AsStr() == "ref X");
		// A record being edited: its stored values stay as they are.
		FTDoc Pear = Docs.Search(FDomain{{"name", ST_EQ, "Pear"}});
		Shown = Base::Onchange(Pear, Env.Vals({{"qty", 11}}), "qty");
		CHECK(Shown.Get("note").AsStr() == "bulk" && Shown.Get("name").AsStr() == "Pear");
		CHECK(Pear.Qty == 5 && Pear.Note == "new");
		CHECK_ERROR("has no field 'nope'", Base::Onchange(Docs, Env.Vals({}), "nope"));
		CHECK_EQ(Docs.SearchCount(FDomain()), int64_t(3));
		Env.Rollback();
	});

	Run("commands change the records of a list in one write, as Odoo's do", [&]
	{
		Begin({"tdoc"});
		auto Handle = Host::NewEnv();
		FEnv Env(Handle.get());
		FTDoc Docs = Cast<FTDoc>(Env["t.doc"]);
		FTLine Lines = Cast<FTLine>(Env["t.line"]);
		FTDoc Doc = Docs.Create({{"name", "With lines"},
		                         {"line_ids", FCommand::List({FCommand::Create(Env.Vals({{"name", "a"}, {"amount", 2.0}})), FCommand::Create(Env.Vals({{"name", "b"}, {"amount", 3.0}}))})}});
		CHECK_EQ(Doc.LineIds.Num(), uint32_t(2));
		CHECK_EQ(static_cast<double>(Doc.LineTotal), 5.0);
		const st_id First = FRecordset(Doc.LineIds).Sorted("name").Id(0), Second = FRecordset(Doc.LineIds).Sorted("name").Id(1);
		Doc.Write({{"line_ids", FCommand::List({FCommand::Update(First, Env.Vals({{"amount", 10.0}})), FCommand::Delete(Second), FCommand::Create(Env.Vals({{"name", "c"}, {"amount", 1.0}}))})}});
		CHECK_EQ(NamesOf(FRecordset(Doc.LineIds).Sorted("name")), (FStrings{"a", "c"}));
		CHECK_EQ(static_cast<double>(Doc.LineTotal), 11.0);
		CHECK(Lines.Browse({Second}).Exists().IsEmpty());
		// Records that are already there are put in, taken out, or the list is replaced.
		FTDoc One = Docs.Create({{"name", "One"}}), Two = Docs.Create({{"name", "Two"}});
		Doc.Write({{"friend_ids", FCommand::List({FCommand::Link(One.Id()), FCommand::Create(Env.Vals({{"name", "Made"}}))})}});
		CHECK_EQ(NamesOf(FRecordset(Doc.FriendIds).Sorted("name")), (FStrings{"Made", "One"}));
		Doc.Write({{"friend_ids", FCommand::List({FCommand::Unlink(One.Id()), FCommand::Link(Two.Id())})}});
		CHECK_EQ(NamesOf(FRecordset(Doc.FriendIds).Sorted("name")), (FStrings{"Made", "Two"}));
		CHECK(!One.Exists().IsEmpty()); // taken out of the list, not deleted
		Doc.Write({{"friend_ids", FCommand::List({FCommand::Set({One.Id(), Two.Id()})})}});
		CHECK_EQ(NamesOf(FRecordset(Doc.FriendIds).Sorted("name")), (FStrings{"One", "Two"}));
		Doc.Write({{"friend_ids", FCommand::List({FCommand::Clear()})}});
		CHECK(FRecordset(Doc.FriendIds).IsEmpty());
		CHECK_ERROR("there is no command 9", Doc.Write({{"friend_ids", FCommand::List({FCommand{st_command{9, 0, 0, nullptr, nullptr}}})}}));
		// A form with lines: the total comes back, nothing is saved.
		const int64_t Before = Lines.SearchCount(FDomain());
		FVals Shown = Base::Onchange(Docs, Env.Vals({{"name", "Draft"}, {"line_ids", FCommand::List({FCommand::Create(Env.Vals({{"amount", 4.0}})), FCommand::Create(Env.Vals({{"amount", 6.0}}))})}}), "line_ids");
		CHECK_EQ(Shown.Get("line_total").AsFloat(), 10.0);
		CHECK_EQ(Lines.SearchCount(FDomain()), Before);
		// A list of records a method fills in comes back as their ids; a method that fails says so, and nothing of it stays.
		const FVals Befriended = Base::Onchange(Two, Env.Vals({{"qty", 7}, {"parent_id", FValue::Ref(One.Id())}}), "qty");
		CHECK(Befriended.Has("friend_ids") && Befriended.Get("friend_ids").Raw.len == 1 && Befriended.Get("friend_ids").Raw.u.ids[0] == One.Id());
		CHECK_ERROR("fewer than none", Base::Onchange(Two, Env.Vals({{"qty", -1}}), "qty"));
		CHECK_EQ(Two.Get("qty").AsInt(), int64_t(1));
		Env.Commit();
		// What several records link to, asked by the field itself, each once.
		static const TField<FRecordset> Parent{"parent_id"};
		Base::Write(Two, Env.Vals({{"parent_id", FValue::Ref(One.Id())}}));
		Base::Write(Doc, Env.Vals({{"parent_id", FValue::Ref(Two.Id())}}));
		CHECK_EQ(Sorted(Docs.Browse({Two.Id(), Doc.Id()}).Get(Parent).Ids()), Sorted({One.Id(), Two.Id()}));
		CHECK_ERROR("expects a record id", Two.Set("parent_id", 1.5));
		Env.Rollback(); // what follows comes in from outside, and would wait for these

		// From outside, in Odoo's own notation.
		const int64_t Id = Doc.Id();
		const FRemote Wrote = Post("/api/models/t.doc/write", {{"ids", {Id}}, {"values", {{"line_ids", ParseJson((R"([[0, 0, {"name": "d", "amount": 100}], [1, )" + std::to_string(First) + R"(, {"amount": 20}]])").c_str())}}}});
		CHECK_EQ(Wrote.Status, 200);
		const FRemote Read = Post("/api/models/t.doc/read", {{"ids", {Id}}, {"fields", {"line_total", "line_ids"}}});
		CHECK(Read.Status == 200 && Read.Body["records"][0]["line_total"] == 121.0 && Read.Body["records"][0]["line_ids"].size() == 3);
		const FRemote Made = Post("/api/models/t.doc/create", {{"values", {{"name", "Remote"}, {"line_ids", ParseJson(R"([[0, 0, {"amount": 7}]])")}, {"friend_ids", ParseJson(("[[6, 0, [" + std::to_string(Id) + "]]]").c_str())}}}});
		CHECK_EQ(Made.Status, 200);
		const FRemote Back = Post("/api/models/t.doc/read", {{"ids", {Made.Body["id"]}}, {"fields", {"line_total", "friend_ids"}}});
		CHECK(Back.Status == 200 && Back.Body["records"][0]["line_total"] == 7.0 && Back.Body["records"][0]["friend_ids"] == FJsonDoc::array({Id}));
		REFUSED("/api/models/t.doc/write", ("{\"ids\": [" + std::to_string(Id) + "], \"values\": {\"line_ids\": [[7, 1]]}}").c_str(), 400, "[5] empties");
		const FRemote Form = Post("/api/models/t.doc/onchange", {{"values", {{"line_ids", ParseJson(R"([[0, 0, {"amount": 1.5}], [0, 0, {"amount": 2.5}]])")}}}});
		CHECK(Form.Status == 200 && Form.Body["value"]["line_total"] == 4.0);
		CHECK(Post("/api/models/t.doc/unlink", {{"ids", {Id, Made.Body["id"]}}}).Status == 200);
	});

	Run("searching: trees with child_of and parent_of, patterns, lists of values", [&]
	{
		Begin({"tdoc"});
		auto Handle = Host::NewEnv();
		FEnv Env(Handle.get());
		FTDoc Docs = Cast<FTDoc>(Env["t.doc"]);
		FTLine Lines = Cast<FTLine>(Env["t.line"]);
		Base::Unlink(Docs.Search(FDomain()));
		FTDoc Apple = Docs.Create({{"name", "Apple"}, {"note", "green"}});
		FTDoc Banana = Docs.Create({{"name", "Banana"}, {"parent_id", FValue::Ref(Apple.Id())}, {"note", "Yellow"}});
		FTDoc Cherry = Docs.Create({{"name", "Cherry"}, {"parent_id", FValue::Ref(Banana.Id())}, {"note", FValue()}});
		FTDoc Date = Docs.Create({{"name", "Date"}, {"note", "brown"}});
		Lines.Create({{"name", "on cherry"}, {"doc_id", FValue::Ref(Cherry.Id())}});
		Lines.Create({{"name", "on date"}, {"doc_id", FValue::Ref(Date.Id())}});
		const auto Named = [&](const FDomain& Conditions)
		{ return NamesOf(Docs.Search(FDomain(Conditions).OrderBy("name"))); };
		CHECK_EQ(Named(FDomain{{"id", ST_CHILD_OF, FValue::Ref(Apple.Id())}}), (FStrings{"Apple", "Banana", "Cherry"}));
		CHECK_EQ(Named(FDomain{{"id", ST_CHILD_OF, FValue::Ref(Banana.Id())}}), (FStrings{"Banana", "Cherry"}));
		CHECK_EQ(Named(FDomain{{"id", ST_PARENT_OF, FValue::Ref(Cherry.Id())}}), (FStrings{"Apple", "Banana", "Cherry"}));
		CHECK_EQ(Named(FDomain{{"id", ST_CHILD_OF, FValue::Ids({Banana.Id(), Date.Id()})}}), (FStrings{"Banana", "Cherry", "Date"}));
		CHECK_EQ(Named(FDomain{{"parent_id", ST_CHILD_OF, FValue::Ref(Apple.Id())}}), (FStrings{"Banana", "Cherry"}));
		CHECK_EQ(NamesOf(Lines.Search(FDomain{{"doc_id", ST_CHILD_OF, FValue::Ref(Apple.Id())}})), (FStrings{"on cherry"}));
		CHECK_EQ(NamesOf(Lines.Search(FDomain{{"doc_id.parent_id", ST_CHILD_OF, FValue::Ref(Apple.Id())}})), (FStrings{"on cherry"}));
		CHECK_ERROR("has no 'parent_id' that makes a tree", Lines.Search(FDomain{{"id", ST_CHILD_OF, FValue::Ref(1)}}));

		CHECK_EQ(Named(FDomain{{"note", ST_NOT_LIKE, "e"}}), (FStrings{"Cherry", "Date"})); // a record without a note passes
		CHECK_EQ(Named(FDomain{{"note", ST_NOT_ILIKE, "YELL"}}), (FStrings{"Apple", "Cherry", "Date"}));
		CHECK_EQ(Named(FDomain{{"name", ST_EQ_LIKE, "%an%"}}), (FStrings{"Banana"}));
		CHECK_EQ(Named(FDomain{{"name", ST_EQ_LIKE, "_a%"}}), (FStrings{"Banana", "Date"}));
		CHECK_EQ(Named(FDomain{{"name", ST_EQ_LIKE, "apple"}}), FStrings{});
		CHECK_EQ(Named(FDomain{{"name", ST_EQ_ILIKE, "apple"}}), (FStrings{"Apple"}));
		CHECK_EQ(Named(FDomain{{"name", ST_EQ_ILIKE, "%RR_"}}), (FStrings{"Cherry"}));
		CHECK_EQ(Named(FDomain::In("name", {"Apple", "Date", "Elder"})), (FStrings{"Apple", "Date"}));
		CHECK_EQ(Named(FDomain::NotIn("name", {"Apple", "Date"})), (FStrings{"Banana", "Cherry"}));
		CHECK_EQ(Named(FDomain::In("name", {})), FStrings{});
		CHECK_EQ(Named(FDomain::In("name", {"Apple", "Banana"}) && FDomain{{"note", ST_LIKE, "ell"}}), (FStrings{"Banana"}));
		Env.Commit();

		const auto Remote = [&](const char* Conditions)
		{
			const FRemote Found = Post("/api/models/t.doc/search", {{"domain", ParseJson(Conditions)}, {"fields", {"name"}}, {"order", "name"}});
			FStrings Names;
			for (const FJsonDoc& Record : Found.Body["records"])
			{
				Names.push_back(Record["name"].get<std::string>());
			}
			return Found.Status == 200 ? Names : FStrings{Found.Error()};
		};
		CHECK_EQ(Remote(R"([["name", "in", ["Apple", "Date"]]])"), (FStrings{"Apple", "Date"}));
		CHECK_EQ(Remote(R"([["name", "not in", ["Apple", "Date"]]])"), (FStrings{"Banana", "Cherry"}));
		CHECK_EQ(Remote(R"(["|", ["name", "=like", "B%"], ["note", "not ilike", "e"]])"), (FStrings{"Banana", "Cherry", "Date"}));
		CHECK_EQ(Remote(("[[\"id\", \"child_of\", " + std::to_string(Banana.Id()) + "]]").c_str()), (FStrings{"Banana", "Cherry"}));
		CHECK_EQ(Remote(("[[\"id\", \"parent_of\", [" + std::to_string(Banana.Id()) + "]]]").c_str()), (FStrings{"Apple", "Banana"}));
		// What travels with a remote call.
		const FRemote Made = Post("/api/models/t.doc/create", {{"values", {{"name", "In context"}}}, {"context", {{"default_qty", 4}, {"tz", "UTC"}}}});
		CHECK_EQ(Made.Status, 200);
		CHECK(Post("/api/models/t.doc/read", {{"ids", {Made.Body["id"]}}, {"fields", {"qty"}}}).Body["records"][0]["qty"] == 4);
		REFUSED("/api/models/t.doc/search", R"({"context": 5})", 400, "\"context\" is an object");
		REFUSED("/api/models/t.doc/search", R"({"domain": [["name", "=", {"a": 1}]]})", 400, "cannot be an object");
	});

	Run("a model can take several mixins; a wizard's records are thrown away later", [&]
	{
		Begin({"tdoc"});
		auto Handle = Host::NewEnv();
		FEnv Env(Handle.get());
		CHECK_EQ(Host::InheritanceOrder("t.mixed"), (FStrings{"t.mixed", "tdoc:t.mixed", "t.stamped", "tdoc:t.stamped", "t.tagged", "tdoc:t.tagged", "base", "base:base"}));
		FTMixed Mixed = Cast<FTMixed>(Env["t.mixed"]).Create({{"name", "Both"}, {"tag", "blue"}});
		CHECK(Mixed.Get("stamp").AsStr() == "fresh" && Mixed.Get("tag").AsStr() == "blue");
		CHECK(Mixed.CallDynamic("t_stamp_text").AsStr() == "stamp: fresh");
		CHECK_ERROR("is abstract", Base::Create(Env["t.stamped"], Env.Vals({{"stamp", "x"}})));

		FTWizard Wizards = Cast<FTWizard>(Env["t.wizard"]);
		Wizards.Create({{"name", "Step 1"}});
		Wizards.Create({{"name", "Step 2"}});
		Env.Commit();
		CHECK(Get("/api/models/t.wizard").Body["transient"] == true && Get("/api/models/t.doc").Body["transient"] == false);
		CHECK_EQ(Host::Vacuum(3600), int64_t(0)); // made a moment ago: they stay
		CHECK_EQ(Wizards.SearchCount(FDomain()), int64_t(2));
		CHECK_EQ(Host::Vacuum(-60), int64_t(2)); // everything made before a minute from now
		Env.Rollback();
		CHECK_EQ(Wizards.SearchCount(FDomain()), int64_t(0));
		CHECK_EQ(Cast<FTMixed>(Env["t.mixed"]).SearchCount(FDomain()), int64_t(1)); // only wizards go
	});

	Run("remote: copy, default_get, name_search, onchange, search_read, fields_get, exists", [&]
	{
		Begin({"tdoc"});
		Post("/api/models/t.doc/create", ParseJson(R"({"values": {"name": "Green apple", "qty": 2}})"));
		const FRemote Defaults = Post("/api/models/t.doc/default_get");
		CHECK(Defaults.Status == 200 && Defaults.Body["values"]["qty"] == 1 && Defaults.Body["values"]["note"] == "new");
		const FRemote Found = Post("/api/models/t.doc/name_search", {{"name", "APPLE"}, {"limit", 1}});
		CHECK(Found.Status == 200 && Found.Body["result"].size() == 1 && Found.Body["result"][0][1].get<std::string>().find("pple") != std::string::npos);
		const int64_t Id = Found.Body["result"][0][0].get<int64_t>();
		const FRemote Copied = Post("/api/models/t.doc/copy", {{"ids", {Id}}, {"values", {{"qty", 9}}}});
		CHECK(Copied.Status == 200 && Copied.Body["ids"].size() == 1);
		const int64_t CopyId = Copied.Body["ids"][0].get<int64_t>();
		const FRemote Read = Post("/api/models/t.doc/search_read", {{"domain", {{"id", "=", CopyId}}}, {"fields", {"name", "qty"}}});
		CHECK(Read.Status == 200 && Read.Body["records"].size() == 1 && Read.Body["records"][0]["qty"] == 9);
		CHECK(Read.Body["records"][0]["name"].get<std::string>().find("(copy)") != std::string::npos);
		const FRemote Everything = Post("/api/models/t.doc/search_read", {{"limit", 1}});
		CHECK(Everything.Status == 200 && Everything.Body["records"][0].contains("total") && Everything.Body["records"][0].contains("create_date"));
		const FRemote Form = Post("/api/models/t.doc/onchange", {{"values", {{"qty", 12}, {"price", 3}}}, {"field", "qty"}});
		CHECK(Form.Status == 200 && Form.Body["value"]["note"] == "bulk" && Form.Body["value"]["total"] == 36.0);
		const FRemote Edited = Post("/api/models/t.doc/onchange", {{"id", Id}, {"values", {{"ref", "Z"}}}, {"field", "ref"}});
		CHECK(Edited.Status == 200 && Edited.Body["value"]["note"] == "ref Z");
		const FRemote Fields = Post("/api/models/t.doc/fields_get");
		CHECK(Fields.Status == 200 && Fields.Body["fields"].size() >= 10);
		const FRemote Still = Post("/api/models/t.doc/exists", {{"ids", {CopyId, 987654}}});
		CHECK(Still.Status == 200 && Still.Body["ids"] == FJsonDoc::array({CopyId}));
		const FRemote Rpc = Post("/api/rpc", {{"jsonrpc", "2.0"}, {"id", 1}, {"method", "t.doc.name_search"}, {"params", {{"name", "green"}}}});
		CHECK(Rpc.Status == 200 && Rpc.Body["result"]["result"].size() == 2);
		REFUSED("/api/models/t.doc/default_get", R"({"fields": ["qty"]})", 400, "fields");
		CHECK(Post("/api/models/t.doc/unlink", {{"ids", {CopyId}}}).Status == 200);
	});

	Run("big tables: many records in one go, totals from the database, a batch at a time", [&]
	{
		Begin({"tdoc"});
		auto Handle = Host::NewEnv();
		FEnv Env(Handle.get());
		FTDoc Docs = Cast<FTDoc>(Env["t.doc"]);
		FTLine Lines = Cast<FTLine>(Env["t.line"]);
		Base::Unlink(Docs.Search(FDomain()));
		std::vector<FVals> Many;
		for (int Index = 0; Index < 2500; ++Index)
		{
			Many.push_back(Env.Vals({{"name", "Doc " + std::to_string(Index)}, {"qty", Index % 5}, {"price", 2.0}, {"ref", Index % 2 != 0 ? "odd" : "even"}}));
		}
		FTDoc Made = Docs.CreateMany(Many);
		CHECK_EQ(Made.Num(), uint32_t(2500));
		CHECK_EQ(Docs.SearchCount(FDomain()), int64_t(2500));
		CHECK(Made[0].Get("name").AsStr() == "Doc 0" && Made[2499].Get("name").AsStr() == "Doc 2499" && Made[2499].Id() > Made[0].Id());
		CHECK_EQ(Made[7].Get("total").AsFloat(), 4.0); // computed for each, as create does
		CHECK(Made[7].Get("note").AsStr() == "new");   // and the model's own defaults apply
		// All of them or none.
		CHECK_ERROR("is required on Document", Docs.CreateMany({Env.Vals({{"name", "fine"}}), Env.Vals({{"qty", 1}})}));
		CHECK_EQ(Docs.SearchCount(FDomain()), int64_t(2500));
		CHECK(Docs.CreateMany({}).IsEmpty());

		// Totals, worked out where the records are.
		auto Groups = Docs.ReadGroup(FDomain(), {"ref"}, {"qty:sum", "__count", "price:avg", "qty:max", "qty:count_distinct", "qty:min"});
		CHECK_EQ(Groups.size(), size_t(2));
		CHECK(Groups[0][0].AsStr() == "even" && Groups[1][0].AsStr() == "odd");
		CHECK(Groups[0][1].AsInt() == 2500 && Groups[0][2].AsInt() == 1250 && Groups[0][3].AsFloat() == 2.0 && Groups[0][4].AsInt() == 4 && Groups[0][5].AsInt() == 5 && Groups[0][6].AsInt() == 0);
		auto Total = Docs.ReadGroup(FDomain{{"qty", ST_GT, 2}}, {}, {"__count", "total:sum"});
		CHECK(Total.size() == 1 && Total[0][0].AsInt() == 1000 && Total[0][1].AsFloat() == 7000.0);
		auto Nothing = Docs.ReadGroup(FDomain{{"qty", ST_GT, 99}}, {}, {"__count", "total:sum"});
		CHECK(Nothing.size() == 1 && Nothing[0][0].AsInt() == 0 && Nothing[0][1].IsNull());
		auto Years = Docs.ReadGroup(FDomain(), {"create_date:year", "ref"}, {"__count"});
		CHECK(Years.size() == 2 && Years[0][0].AsDatetime().Date().Year() == Today().Year() && Years[0][0].AsDatetime().Date().Month() == 1 && Years[1][2].AsInt() == 1250);
		CHECK_EQ(Docs.ReadGroup(FDomain().Limit(1), {"qty"}, {"__count"}).size(), size_t(1));
		CHECK_EQ(Docs.ReadGroup(FDomain(), {"qty"}, {}).size(), size_t(5));
		Lines.Create({{"name", "x"}, {"doc_id", FValue::Ref(Made[0].Id())}, {"amount", 1.5}});
		Lines.Create({{"name", "y"}, {"doc_id", FValue::Ref(Made[0].Id())}, {"amount", 2.5}});
		Lines.Create({{"name", "z"}, {"doc_id", FValue::Ref(Made[1].Id())}, {"amount", 10.0}});
		auto PerDoc = Lines.ReadGroup(FDomain(), {"doc_id"}, {"amount:sum"});
		CHECK(PerDoc.size() == 2 && PerDoc[0][0].AsInt() == Made[0].Id() && PerDoc[0][1].AsFloat() == 4.0 && PerDoc[1][1].AsFloat() == 10.0);
		CHECK_ERROR("work on fields stored with the record itself", Docs.ReadGroup(FDomain(), {"line_ids"}, {}));
		CHECK_ERROR("a date can be grouped by day, week, month, quarter or year", Docs.ReadGroup(FDomain(), {"qty:month"}, {}));
		CHECK_ERROR("only numbers can be added up", Docs.ReadGroup(FDomain(), {}, {"name:sum"}));
		CHECK_ERROR("a total is written", Docs.ReadGroup(FDomain(), {}, {"qty:median"}));

		// A batch at a time: each batch is let go when the function returns.
		int64_t Seen = 0, Batches = 0;
		double Sum = 0;
		Docs.ForEachBatch(FDomain{{"ref", ST_EQ, "odd"}}, 400, [&](FTDoc& Batch)
		{
			++Batches;
			Seen += Batch.Num();
			for (FTDoc& Doc : Batch)
			{
				Sum += Doc.Total;
			}
			Batch.Write({{"note", "seen"}}); // changes made in a batch are part of the same transaction
		});
		CHECK(Seen == 1250 && Batches == 4 && Sum == 5000.0);
		CHECK_EQ(Docs.SearchCount(FDomain{{"note", ST_EQ, "seen"}}), int64_t(1250));
		CHECK(Made[1].Get("note").AsStr() == "seen" && Made[0].Get("note").AsStr() == "new"); // and the records outside see them
		CHECK_ERROR("inside it, use the batch itself", Docs.ForEachBatch(FDomain(), 1000, [&](FTDoc&)
		{ Docs.SearchCount(FDomain()); }));
		CHECK_ERROR("stop here", Docs.ForEachBatch(FDomain(), 1000, [&](FTDoc&)
		{ throw FError("stop here"); }));
		CHECK_EQ(Docs.SearchCount(FDomain()), int64_t(2500));

		// A bound on the memory one piece of work may hold.
		Host::SetMemoryLimit(1);
		CHECK_ERROR("a batch at a time", Docs.Search(FDomain()));
		int64_t Counted = 0;
		Docs.ForEachBatch(FDomain(), 200, [&](FTDoc& Batch)
		{ Counted += Batch.Num(); });
		CHECK_EQ(Counted, int64_t(2500));
		Host::SetMemoryLimit(0);
		CHECK_EQ(Docs.Search(FDomain()).Num(), uint32_t(2500));
		Env.Commit();

		const std::string First = std::to_string(Made[0].Id());
		const FRemote Bulk = Post("/api/models/t.line/create", {{"values", ParseJson((R"([{"name": "p", "doc_id": )" + First + R"(, "amount": 1}, {"name": "q", "doc_id": )" + First + R"(, "amount": 2}])").c_str())}});
		CHECK(Bulk.Status == 200 && Bulk.Body["ids"].size() == 2);
		const FRemote Grouped = Post("/api/models/t.line/read_group", {{"groupby", {"doc_id"}}, {"aggregates", FJsonDoc::array({"amount:sum", "__count"})}, {"limit", 1}});
		CHECK(Grouped.Status == 200 && Grouped.Body["groups"].size() == 1);
		CHECK(Grouped.Body["groups"][0][0] == FJsonDoc::array({Made[0].Id(), "Doc 0"}) && Grouped.Body["groups"][0][1] == 7.0 && Grouped.Body["groups"][0][2] == 4);
		const FRemote Counts = Post("/api/models/t.doc/read_group", {{"domain", ParseJson(R"([["ref", "=", "odd"]])")}});
		CHECK(Counts.Status == 200 && Counts.Body["groups"] == ParseJson("[[1250]]"));
		REFUSED("/api/models/t.doc/read_group", R"({"aggregates": ["name:sum"]})", 422, "only numbers");
		// What a request names is looked up, never added to the names the server keeps for good: requests that
		// each group by something new would otherwise take memory without end.
		REFUSED("/api/models/t.doc/read_group", R"({"groupby": ["never_grouped_49a"]})", 422, "has no field 'never_grouped_49a'");
		REFUSED("/api/models/t.doc/read_group", R"({"groupby": ["qty:never_49b"]})", 422, "a date can be grouped by day");
		REFUSED("/api/models/t.doc/read_group", R"({"aggregates": ["never_added_49c:sum"]})", 422, "has no field 'never_added_49c'");
		for (const char* Text : {"never_grouped_49a", "qty:never_49b", "never_added_49c", "never_added_49c:sum"})
		{
			CHECK(Core::FindPermanentName(Text) == 0);
		}
		REFUSED("/api/models/t.doc/create", R"({"values": [{"name": "ok"}, {"qty": 3}]})", 422, "is required on Document");
	});
}

static void FieldTests()
{
	std::string AllBytes;
	for (int Byte = 0; Byte < 256; ++Byte)
	{
		AllBytes += static_cast<char>(Byte);
	}

	Run("dates and times are values of their own, with their arithmetic", []
	{
		const FDateValue Leap = FDateValue::Of(2024, 2, 29);
		CHECK_EQ(Leap.ToString(), std::string("2024-02-29"));
		CHECK_EQ((Leap + 1).ToString(), std::string("2024-03-01"));
		CHECK_EQ(FDateValue::Of(2025, 1, 1) - FDateValue::Of(2024, 1, 1), int64_t(366));
		CHECK_EQ(FDateValue{0}.ToString(), std::string("1970-01-01"));
		CHECK_EQ(FDateValue{-1}.ToString(), std::string("1969-12-31"));
		CHECK(Leap.Year() == 2024 && Leap.Month() == 2 && Leap.Day() == 29);
		FDateValue Read;
		CHECK(FDateValue::Parse("1999-12-31", Read) && Read == FDateValue::Of(1999, 12, 31));
		CHECK(!FDateValue::Parse("2026/01/01", Read) && !FDateValue::Parse("2026-01 01", Read));
		FDatetimeValue Moment;
		CHECK(FDatetimeValue::Parse("2026-12-31T23:59:59", Moment) && Moment.ToString() == "2026-12-31 23:59:59");
		CHECK(!FDatetimeValue::Parse("2026-12-31x23:59:59", Moment) && !FDatetimeValue::Parse("2026-12-31 23:59:60", Moment) && !FDatetimeValue::Parse("2026-12-31 23:59;59", Moment));
		CHECK(!FDateValue::Parse("2026-02-30", Read) && !FDateValue::Parse("2026-13-01", Read) && !FDateValue::Parse("26-1-1", Read) && !FDateValue::Parse("2026-01-01x", Read));
		const FDatetimeValue Late = FDatetimeValue::Of(2026, 12, 31, 23, 59, 59);
		CHECK_EQ(Late.ToString(), std::string("2026-12-31 23:59:59"));
		CHECK_EQ(Late.AddSeconds(1.5).ToString(), std::string("2027-01-01 00:00:00.500000"));
		CHECK_EQ(Late.AddDays(1.5).ToString(), Late.AddSeconds(129600).ToString());
		CHECK(Late.AddDays(1e300).Micros == INT64_MAX && Late.AddDays(-1e300).Micros == INT64_MIN); // the furthest there is
		CHECK(FDatetimeValue{INT64_MAX}.AddSeconds(1).Micros == INT64_MAX && FDatetimeValue{INT64_MIN}.AddSeconds(-1).Micros == INT64_MIN);
		CHECK(Late.Date() == FDateValue::Of(2026, 12, 31));
		CHECK_EQ(FDatetimeValue{-1}.ToString(), std::string("1969-12-31 23:59:59.999999"));

		CHECK(FDatetimeValue::Parse("2026-12-31T23:59:59.25Z", Moment) && Moment - Late == 0.25);
		CHECK(FDatetimeValue::Parse("2026-12-31", Moment) && Moment == FDatetimeValue::Of(2026, 12, 31));
		CHECK(!FDatetimeValue::Parse("2026-12-31 24:00:00", Moment) && !FDatetimeValue::Parse("2026-12-31 10", Moment));
		CHECK(Today() == Now().Date());
	});

	Run("field types: dates, times, exact decimals, money, bytes and JSON", [&]
	{
		Begin({"ttypes"});
		std::string Why;
		CHECK(!Install({"tbadtypes"}, &Why) && Has(Why, "Digits() takes 0 to 15 decimals, on a Float field"));
		auto Handle = Host::NewEnv();
		FEnv Env(Handle.get());
		FTEvent Events = Cast<FTEvent>(Env["t.event"]);

		FTEvent Fair = Events.Create({{"name", "Summer fair"}, {"day", "2026-07-04"}, {"starts_at", "2026-07-04 09:30:00"}, {"price", 12.345}, {"fee", 7.5}, {"body", "<p>Hi</p>"}, {"picture", FValue::Bytes(AllBytes)}, {"extra", R"({"b": [1, 2], "a": null})"}});
		const st_id FairId = Fair.Id();
		Events.Create({{"name", "Winter"}, {"day", FDateValue::Of(2026, 12, 24)}, {"starts_at", FDatetimeValue::Of(2026, 12, 24, 18, 0, 0)}, {"price", -2.675}});
		Events.Create({{"name", "Blank"}});
		const auto Check = [&](FTEvent& Seen)
		{
			CHECK(Seen.Name == "Summer f"); // cut to its 8 characters
			CHECK(Seen.Day == FDateValue::Of(2026, 7, 4));
			CHECK(Seen.StartsAt == FDatetimeValue::Of(2026, 7, 4, 9, 30));
			CHECK_EQ(static_cast<double>(Seen.Price), 12.35); // rounded to its 2 decimals
			CHECK_EQ(static_cast<double>(Seen.Fee), 7.5);
			CHECK(Seen.Body == "<p>Hi</p>");
			CHECK(std::string(Seen.Picture) == AllBytes);
			CHECK(FJsonDoc::parse(std::string(Seen.Extra)) == ParseJson(R"({"a": null, "b": [1, 2]})"));
			CHECK_EQ(std::string(Seen.Get("day").AsDate().ToString()), std::string("2026-07-04")); // by name, too
		};
		Check(Fair);
		Env.Commit();
		CHECK_ERROR("expects bytes", Fair.Set("picture", 5));
		const FRecordset Texted = Events.Create({{"name", "Text"}, {"picture", "plain words"}}); // a text given is kept as the bytes it is
		CHECK(Texted.Get("picture").Raw.type == ST_BYTES && Texted.Get("picture").AsStr() == "plain words");
		Env.Rollback();
		{ // and the same once read back from storage
			auto Second = Host::NewEnv();
			FEnv Other(Second.get());
			FTEvent Stored = Cast<FTEvent>(Other["t.event"].Browse({FairId}));
			Check(Stored);
			FTEvent Blank = Cast<FTEvent>(Other["t.event"]).Search(FDomain{{"name", ST_EQ, "Blank"}});
			CHECK(Blank.Num() == 1 && Blank.Get("day").IsNull() && Blank.Get("starts_at").IsNull() && Blank.Get("picture").IsNull() && Blank.Get("extra").IsNull());
			CHECK_EQ(Cast<FTEvent>(Other["t.event"]).Search(FDomain{{"name", ST_EQ, "Winter"}}).Get("price").AsFloat(), -2.68);
		}

		// Dates and times are searched and ordered as dates and times, given as values or as text.
		CHECK_EQ(NamesOf(Events.Search(FDomain{{"day", ST_GT, "2026-08-01"}})), (FStrings{"Winter"}));
		CHECK_EQ(NamesOf(Events.Search(FDomain{{"day", ST_LE, FDateValue::Of(2026, 7, 4)}})), (FStrings{"Summer f"}));
		CHECK_EQ(NamesOf(Events.Search(FDomain{{"day", ST_EQ, FValue()}})), (FStrings{"Blank"}));
		CHECK_EQ(NamesOf(Events.Search(FDomain{{"starts_at", ST_GE, "2026-07-04 09:30:00"}}.OrderBy("starts_at desc"))), (FStrings{"Winter", "Summer f"}));
		CHECK_EQ(NamesOf(Events.Search(FDomain{{"starts_at", ST_LT, FDatetimeValue::Of(2026, 7, 4, 9, 30, 1)}})), (FStrings{"Summer f"}));
		CHECK_EQ(NamesOf(Events.Search(FDomain().OrderBy("day desc"))), (FStrings{"Blank", "Winter", "Summer f"})); // largest first, and no date counts as the largest, as in PostgreSQL
		CHECK_EQ(NamesOf(Events.Search(FDomain{{"price", ST_EQ, 12.35}})), (FStrings{"Summer f"}));

		// Assigning through the members.
		Fair.Day = Today();
		Fair.StartsAt = FDatetimeValue::Of(2030, 1, 2, 3, 4, 5);
		CHECK(Fair.Day == Today() && Fair.StartsAt.Get().ToString() == "2030-01-02 03:04:05");
		Fair.Write({{"starts_at", FDateValue::Of(2031, 5, 6)}, {"day", FDatetimeValue::Of(2031, 5, 6, 23, 0, 0)}}); // each is turned into the other
		CHECK(Fair.StartsAt == FDatetimeValue::Of(2031, 5, 6) && Fair.Day == FDateValue::Of(2031, 5, 6));

		CHECK_ERROR("'t.event.day' expects a date, like 2026-12-31", Events.Create({{"name", "x"}, {"day", "tomorrow"}}));
		CHECK_ERROR("expects a date, like", Events.Create({{"name", "x"}, {"day", "2026-02-30"}}));
		CHECK_ERROR("expects a date, like", Events.Create({{"name", "x"}, {"day", 20260101}}));
		CHECK_ERROR("expects a date and time, like 2026-12-31 23:59:59", Events.Create({{"name", "x"}, {"starts_at", "noon"}}));
		CHECK_ERROR("'t.event.extra' expects JSON", Events.Create({{"name", "x"}, {"extra", "{oops"}}));
		CHECK_ERROR("'t.event.fee' expects a number", Events.Create({{"name", "x"}, {"fee", "lots"}}));
		CHECK_EQ(Host::Field("t.event", "starts_at").Type, std::string("datetime"));
	});

	Run("every record knows when it was created and last changed", [&]
	{
		Begin({"ttypes"});
		auto Handle = Host::NewEnv();
		FEnv Env(Handle.get());
		FTTask Tasks = Cast<FTTask>(Env["t.task"]);
		const FDatetimeValue Before = Now();
		FTTask Job = Tasks.Create({{"name", "Job"}, {"create_date", "2001-01-01 00:00:00"}}); // what a caller gives for these is ignored
		const FDatetimeValue Made = Job.Get("create_date").AsDatetime();
		CHECK(Made >= Before && Made <= Now());
		CHECK(Job.Get("write_date").AsDatetime() == Made);
		Env.Commit();
		std::this_thread::sleep_for(std::chrono::milliseconds(3));
		Job.Write({{"name", "Job 2"}, {"write_date", "2001-01-01 00:00:00"}});
		CHECK(Job.Get("create_date").AsDatetime() == Made);
		CHECK(Job.Get("write_date").AsDatetime() > Made);
		Env.Commit();
		CHECK_EQ(NamesOf(Tasks.Search(FDomain{{"write_date", ST_GT, Made}})), (FStrings{"Job 2"}));
		CHECK_EQ(Tasks.Search(FDomain{{"create_date", ST_GT, Made}}).Num(), 0u);
		const Host::FFieldInfo Info = Host::Field("t.task", "write_date");
		CHECK(Info.bFound && Info.Type == "datetime" && Info.bReadonly && Info.Label == "Last Updated on");
		CHECK(!Host::Field("t.plain", "create_date").bFound); // a model can say it wants neither
		CHECK(!Host::Field("base", "create_date").bFound);
		Job.Unlink();
		Env.Commit();
	});

	Run("archived records stay out of searches unless asked for; a method can give a default", [&]
	{
		Begin({"ttypes"});
		auto Handle = Host::NewEnv();
		FEnv Env(Handle.get());
		FTTask Tasks = Cast<FTTask>(Env["t.task"]);
		FTTask Open = Tasks.Create({{"name", "Open"}});
		FTTask Done = Tasks.Create({{"name", "Done"}, {"priority", 9}, {"due", "2020-01-01"}});
		CHECK(Open.Due == Today() + 7 && Open.Priority == 3 && Open.Active); // from the methods
		{
			const FContextScope Scope = Env.WithContext({{"t_no_priority", true}});
			CHECK_ERROR("no priority can be worked out", Tasks.Create({{"name", "No default"}})); // a default that fails stops the create
		}
		CHECK(Done.Due == FDateValue::Of(2020, 1, 1) && Done.Priority == 9); // a given value wins
		Done.Active = false;
		CHECK_EQ(NamesOf(Tasks.Search(FDomain())), (FStrings{"Open"}));
		CHECK_EQ(Tasks.SearchCount(FDomain()), int64_t(1));
		CHECK_EQ(NamesOf(Tasks.Search(FDomain{{"priority", ST_GT, 0}})), (FStrings{"Open"}));
		CHECK_EQ(NamesOf(Tasks.Search(FDomain{{"active", ST_EQ, false}})), (FStrings{"Done"}));
		CHECK_EQ(NamesOf(Tasks.Search(FDomain().WithArchived())), (FStrings{"Open", "Done"}));
		CHECK_EQ(NamesOf(Tasks.Search(FDomain{{"priority", ST_GT, 5}}.WithArchived())), (FStrings{"Done"}));
		CHECK_EQ(Tasks.SearchCount(FDomain().WithArchived()), int64_t(2));
		CHECK_EQ(NamesOf(Tasks.Search(FDomain{{"active", ST_EQ, true}} || FDomain{{"priority", ST_EQ, 9}})), (FStrings{"Open", "Done"}));
		Env.Commit();
		const std::string Path = "/api/models/t.task";
		CHECK_EQ(Post(Path + "/search", ParseJson(R"({})")).Body["ids"].size(), size_t(1));
		CHECK_EQ(Post(Path + "/search", ParseJson(R"({"active_test": false})")).Body["ids"].size(), size_t(2));
		CHECK(Post(Path + "/count", ParseJson(R"({"active_test": false, "domain": [["priority", "=", 9]]})")).Body["count"] == 1);
		CHECK(Post(Path + "/count", ParseJson(R"({"domain": [["priority", "=", 9]]})")).Body["count"] == 0);
		std::string Why;
		CHECK(!Install({"tbaddefault"}, &Why) && Has(Why, "takes its default from method '_default_nowhere', which model 't.baddefault' does not have"));
	});

	Run("computed fields can list records and take a value back; a related field can be written through", [&]
	{
		Begin({"ttypes"});
		auto Handle = Host::NewEnv();
		FEnv Env(Handle.get());
		FTBox Boxes = Cast<FTBox>(Env["t.box"]);
		FTBox Crate = Boxes.Create({{"name", "Crate"}, {"width", 4.0}, {"height", 5.0}});
		CHECK_EQ(static_cast<double>(Crate.Area), 20.0);
		Crate.Area = 40.0; // its inverse method keeps the width and changes the height
		CHECK_EQ(static_cast<double>(Crate.Height), 10.0);
		CHECK_EQ(static_cast<double>(Crate.Area), 40.0);
		FTBox Made = Boxes.Create({{"name", "Made"}, {"width", 2.0}, {"area", 6.0}}); // when creating, too
		CHECK_EQ(static_cast<double>(Made.Height), 3.0);
		CHECK_EQ(NamesOf(Boxes.Search(FDomain{{"area", ST_EQ, 40.0}})), (FStrings{"Crate"}));
		CHECK_EQ(NamesOf(Boxes.Search(FDomain{{"area", ST_EQ, 6.0}})), (FStrings{"Made"}));

		// Lists of records that a method gives.
		FTBox Small = Boxes.Create({{"name", "Small"}, {"parent_id", FValue::Ref(Crate.Id())}, {"width", 1.0}, {"height", 1.0}});
		CHECK_EQ(NamesOf(Small.SiblingIds), (FStrings{}));
		FTBox Large = Boxes.Create({{"name", "Large"}, {"parent_id", FValue::Ref(Crate.Id())}, {"width", 6.0}, {"height", 2.0}});
		CHECK_EQ(NamesOf(Small.SiblingIds), (FStrings{"Large"})); // worked out again: its parent has another child now
		CHECK_EQ(NamesOf(Large.SiblingIds), (FStrings{"Small"}));
		CHECK_EQ(NamesOf(Crate.SiblingIds), (FStrings{}));
		CHECK_EQ(NamesOf(Crate.BigChildIds), (FStrings{"Large"}));
		for (FTBox& Each : Crate.BigChildIds)
		{
			CHECK(Each.Name == "Large" && Each.ParentId->Name == "Crate");
		}
		Large.Height = 0.5;
		CHECK_EQ(Crate.BigChildIds.Num(), 0u); // follows the children's areas
		Large.ParentId = FRecordset();
		CHECK_EQ(NamesOf(Small.SiblingIds), (FStrings{}));
		Large.ParentId = Crate;
		CHECK_EQ(NamesOf(Small.SiblingIds), (FStrings{"Large"}));
		CHECK_ERROR("is worked out from other fields and cannot be set directly", Crate.Write({{"sibling_ids", FValue::Ids({Small.Id()})}}));
		CHECK_ERROR("it is not stored", Boxes.Search(FDomain{{"sibling_ids", ST_EQ, FValue()}}));

		// A link that is worked out and kept: the lists of where it was and where it goes follow it.
		CHECK(NamesOf(Crate.OnShelfIds).empty() && NamesOf(Made.OnShelfIds).empty());
		Small.KeptIn = "Crate";
		CHECK_EQ(NamesOf(Crate.OnShelfIds), (FStrings{"Small"}));
		Small.KeptIn = "Made";
		CHECK(NamesOf(Crate.OnShelfIds).empty());
		CHECK_EQ(NamesOf(Made.OnShelfIds), (FStrings{"Small"}));

		// A related field declared with Readonly(false) writes to the record it reads from.
		CHECK(Small.ParentName == "Crate");
		Small.ParentName = "Chest";
		CHECK(Crate.Name == "Chest" && Small.ParentName == "Chest" && Large.ParentName == "Chest");
		Made.ParentName = "Nowhere"; // it has no parent: there is nothing to write to
		CHECK(Made.Get("parent_name").IsNull());
		FTBox Lid = Boxes.Create({{"name", "Lid"}, {"parent_id", FValue::Ref(Made.Id())}, {"parent_name", "Remade"}});
		CHECK(Made.Name == "Remade" && Lid.ParentName == "Remade");
		Env.Commit();
		const FJsonDoc Record = Post("/api/models/t.box/read", FJsonDoc{{"ids", IdList({Small.Id()})}, {"fields", {"sibling_ids", "parent_name", "area"}}}).Body["records"][0];
		CHECK(Record["sibling_ids"] == IdList({Large.Id()}) && Record["parent_name"] == "Chest" && Record["area"] == 1.0);
		CHECK(Post("/api/models/t.box/write", FJsonDoc{{"ids", IdList({Small.Id()})}, {"values", {{"area", 9.0}, {"parent_name", "Trunk"}}}}).Status == 200);
		const FJsonDoc Again = Post("/api/models/t.box/read", FJsonDoc{{"ids", IdList({Small.Id(), Crate.Id()})}, {"fields", {"height", "name"}}}).Body["records"];
		CHECK(Again[0]["height"] == 9.0 && Again[1]["name"] == "Trunk");

		std::string Why;
		CHECK(!Install({"tbadcurrency"}, &Why) && Has(Why, "CurrencyField() belongs on a Monetary field"));
		CHECK(!Install({"tbadinverse"}, &Why) && Has(Why, "Inverse() belongs on a computed field that holds one value"));
		CHECK(!Install({"tbadlist"}, &Why) && Has(Why, "a computed list of records cannot be stored"));
	});

	Run("currencies round, convert at the rate of the day, and keep money to their decimals; a company travels with the work", [&]
	{
		Begin({"ttypes"});
		auto Handle = Host::NewEnv();
		FEnv Env(Handle.get());
		FResCurrency Currencies = Cast<FResCurrency>(Env["res.currency"]);
		// The base app ships the common currencies, under Odoo's ids.
		FResCurrency Usd = Cast<FResCurrency>(Env.Ref("base.USD"));
		FResCurrency Jpy = Cast<FResCurrency>(Env.Ref("base.USD"));
		Jpy.Rebind(Cast<FResCurrency>(Env.Ref("base.JPY"))); // a model object is pointed at other records with Rebind
		FResCurrency Bhd = Currencies.Create({{"name", "BHD dinar"}, {"symbol", "BD"}, {"rounding", 0.001}});
		CHECK(Usd.Symbol == "$" && Usd.Active && !Jpy.Active && Jpy.Rounding == 1.0);
		CHECK_ERROR("The currency code must be unique!", Env.Atomic([&]
		{ Currencies.Create({{"name", "USD"}, {"symbol", "$"}}); }));
		CHECK_ERROR("The rounding factor must be greater than 0!", Env.Atomic([&]
		{ Currencies.Create({{"name", "XXX"}, {"symbol", "x"}, {"rounding", 0.0}}); }));
		CHECK(Usd.DecimalPlaces == 2 && Jpy.DecimalPlaces == 0 && Bhd.DecimalPlaces == 3);
		CHECK(Bhd.Name == "BHD"); // a currency code has 3 letters
		CHECK_EQ(Usd.Round(2.675), 2.68);
		CHECK_EQ(Usd.Round(-2.675), -2.68);
		CHECK_EQ(Jpy.Round(1234.5), 1235.0);
		CHECK_EQ(Bhd.Round(0.0005), 0.001);
		CHECK(Usd.IsZero(0.004) && !Usd.IsZero(0.006) && Usd.IsZero(0.0));
		CHECK(Usd.CompareAmounts(1.001, 1.004) == 0 && Usd.CompareAmounts(1.0, 1.01) == -1 && Usd.CompareAmounts(2.0, 1.99) == 1);
		CHECK_EQ(RoundTo(1.13, 0.05), 1.15);
		CHECK_EQ(RoundDigits(1.005, 2), 1.01);

		// The company the work is done for: the first one, unless another is said.
		FResCompany Companies = Cast<FResCompany>(Env["res.company"]);
		CHECK_EQ(Env.Company().Id(), Env.Ref("base.main_company").Id()); // a new database has one
		CHECK(Cast<FResCompany>(Env.Company()).Name == "My Company" && Cast<FResCompany>(Env.Company()).CurrencyId->Name == "USD");
		CHECK_ERROR("'Currency' is required on Companies", Companies.Create({{"name", "Nobody"}}));
		FResCompany Acme = Companies.Create({{"name", "Acme"}, {"currency_id", FValue::Ref(Usd.Id())}});
		FResCompany Branch = Companies.Create({{"name", "Branch"}, {"currency_id", FValue::Ref(Jpy.Id())}, {"sequence", 20}});
		// A company is also a contact (res.partner, in base as in Odoo): the first one's is base.main_partner,
		// and a company given without one gets its own, with its name.
		const FRecordset Partners = Env["res.partner"];
		CHECK_EQ(Cast<FResCompany>(Env.Ref("base.main_company")).PartnerId->Id(), Env.Ref("base.main_partner").Id());
		CHECK(Env.Ref("base.main_partner").Get("name").AsStr() == "My Company");
		CHECK(Acme.PartnerId->Name == "Acme" && Branch.PartnerId->Name == "Branch" && Acme.PartnerId->Id() != Branch.PartnerId->Id());
		CHECK_EQ(Base::SearchCount(Partners, FDomain{{"name", ST_EQ, "Nobody"}}), int64_t(0)); // the refused company left no contact behind
		const FRecordset Shop = Base::Create(Partners, Env.Vals({{"name", "Shop & Co"}, {"email", "shop@example.com"}, {"phone", "+1 555 0100"}}));
		const int64_t Before = Base::SearchCount(Partners, FDomain());
		FResCompany Own = Companies.Create({{"name", "Shop"}, {"currency_id", FValue::Ref(Usd.Id())}, {"partner_id", FValue::Ref(Shop.Id())}});
		CHECK(Own.PartnerId->Id() == Shop.Id() && Base::SearchCount(Partners, FDomain()) == Before); // given one: no other is made
		CHECK_ERROR("'Partner' is required on Companies", Base::Write(Own, Env.Vals({{"partner_id", FValue()}})));
		CHECK_ERROR("still refers to it through 'Partner'", Env.Atomic([&]
		{ Base::Unlink(Shop); })); // a company's contact stays while the company does
		const FRecordset Person = Base::Create(Partners, Env.Vals({{"name", "Pat"}, {"parent_id", FValue::Ref(Shop.Id())}, {"company_ids", FValue::Ids({Own.Id()})}}));
		CHECK_EQ(Shop.Related("child_ids").Ids(), (std::vector<st_id>{Person.Id()}));
		CHECK(Person.Get("active").AsBool() && Person.Related("company_ids").Ids() == std::vector<st_id>{Own.Id()});
		CHECK(Shop.Get("name").AsStr() == "Shop"); // a company's name is its contact's: given one, the contact takes the company's name (Odoo)
		// A company's name is its contact's name (Odoo's related, stored, writable): renaming either renames both.
		FResCompany Renamed = Companies.Create({{"name", "Old Name"}, {"currency_id", FValue::Ref(Usd.Id())}});
		Base::Write(Renamed, Env.Vals({{"name", "Acme Ltd"}}));
		CHECK(Renamed.PartnerId->Name == "Acme Ltd");
		Base::Write(Renamed.Related("partner_id"), Env.Vals({{"name", "Acme Group"}}));
		CHECK(Renamed.Name == "Acme Group");
		CHECK_EQ(Base::Search(Companies, FDomain{{"name", ST_EQ, "Acme Group"}}).Ids(), (std::vector<st_id>{Renamed.Id()})); // kept in its table, so found
		CHECK_ERROR("'Company Name' is required on Companies", Env.Atomic([&]
		{ Base::Write(Renamed, Env.Vals({{"name", FValue()}})); }));
		// A contact has a name (Odoo's check_name); an address of another type may go without one.
		CHECK_ERROR("Contacts require a name", Env.Atomic([&]
		{ Base::Create(Partners, Env.Vals({{"email", "nameless@example.com"}})); }));
		CHECK_ERROR("Contacts require a name", Env.Atomic([&]
		{ Base::Write(Person, Env.Vals({{"name", FValue()}})); }));
		const FRecordset Delivery = Base::Create(Partners, Env.Vals({{"type", "delivery"}, {"parent_id", FValue::Ref(Shop.Id())}}));
		CHECK(Delivery.Get("name").IsNull() && Person.Get("type").AsStr() == "contact");
		CHECK_ERROR("Contacts require a name", Env.Atomic([&]
		{ Base::Write(Delivery, Env.Vals({{"type", "contact"}})); }));
		CHECK(Person.Get("name").AsStr() == "Pat" && Delivery.Get("type").AsStr() == "delivery"); // the refused writes kept nothing
		const FRecordset Batch = FRecordset(Companies).CreateMany({Env.Vals({{"name", "North"}, {"currency_id", FValue::Ref(Usd.Id())}}), Env.Vals({{"name", "South"}, {"currency_id", FValue::Ref(Usd.Id())}})});
		CHECK_EQ(NamesOf(Batch.Mapped("partner_id").Sorted("name")), (FStrings{"North", "South"})); // many at once: each its own contact
		CHECK_EQ(Env.Company().Id(), Env.Ref("base.main_company").Id());
		const FContextScope ForAcme = Env.WithCompany(Acme); // the rest is Acme's work
		CHECK_EQ(Env.Company().Id(), Acme.Id());
		CHECK(Branch.Related("parent_id").IsEmpty() && Branch.CurrencyId->Name == "JPY");
		{
			const FContextScope Scope = Env.WithCompany(Branch);
			CHECK_EQ(Env.Company().Id(), Branch.Id());
			CHECK_EQ(Env.Context("company_id").AsInt(), Branch.Id());
			{
				const FContextScope Inner = Env.WithContext({{"lang", "fr_FR"}});
				CHECK(Env.Context("lang").AsStr() == "fr_FR" && Env.Company().Id() == Branch.Id()); // what is not named stays
			}
			CHECK(Env.Context("lang").IsNull());
		}
		CHECK_EQ(Env.Company().Id(), Acme.Id());

		// Rates: the newest one not after the day; a company's own before one shared by all.
		FResCurrencyRate Rates = Cast<FResCurrencyRate>(Env["res.currency.rate"]);
		FResCurrencyRate First = Rates.Create({{"currency_id", FValue::Ref(Jpy.Id())}, {"name", "2026-01-01"}, {"rate", 150.0}, {"company_id", FValue()}});
		Rates.Create({{"currency_id", FValue::Ref(Jpy.Id())}, {"name", "2026-06-01"}, {"rate", 160.0}, {"company_id", FValue()}});
		CHECK(First.Get("company_id").IsNull() && First.CurrencyId->Name == "JPY");
		const FRecordset Nobody;
		CHECK_EQ(Usd.Convert(10.0, Jpy, Nobody, FDateValue::Of(2026, 3, 1), true), 1500.0);
		CHECK_EQ(Usd.Convert(10.0, Jpy, Nobody, "2026-07-01", true), 1600.0);
		CHECK_EQ(Usd.Convert(10.0, Jpy, Nobody, "2025-01-01", true), 1500.0); // before any rate: the first one there will be
		CHECK_EQ(Jpy.Convert(100.0, Usd, Nobody, "2026-07-01", true), 0.63);
		CHECK_EQ(Jpy.Convert(100.0, Usd, Nobody, "2026-07-01", false), 0.625);
		CHECK_EQ(Usd.Convert(10.0, Usd, Nobody, FValue(), true), 10.0);
		CHECK_ERROR("is not a date", Usd.Convert(10.0, Jpy, Nobody, "someday", true));
		Rates.Create({{"currency_id", FValue::Ref(Jpy.Id())}, {"name", "2026-02-01"}, {"rate", 200.0}, {"company_id", FValue::Ref(Branch.Id())}});
		CHECK_EQ(Usd.Convert(10.0, Jpy, Branch, "2026-07-01", true), 2000.0);
		CHECK_EQ(Usd.Convert(10.0, Jpy, Acme, "2026-07-01", true), 1600.0);
		{ // a new rate takes the company the work is done for, and today's date
			const FContextScope Scope = Env.WithCompany(Branch);
			FResCurrencyRate Now = Rates.Create({{"currency_id", FValue::Ref(Usd.Id())}, {"rate", 1.0}});
			CHECK(Now.CompanyId.Id() == Branch.Id() && Now.Name == Today());
		}
		// The current rate follows the company and the day the work is done for.
		CHECK_EQ(static_cast<double>(Jpy.Rate), 160.0);
		{
			const FContextScope Scope = Env.WithContext({{"date", "2026-02-15"}});
			CHECK_EQ(static_cast<double>(Jpy.Rate), 150.0);
			const FContextScope Other = Env.WithCompany(Branch);
			CHECK_EQ(static_cast<double>(Jpy.Rate), 200.0);
		}
		CHECK_EQ(static_cast<double>(Jpy.Rate), 160.0);
		First.Rate = 155.0; // and a changed rate
		{
			const FContextScope Scope = Env.WithContext({{"date", "2026-02-15"}});
			CHECK_EQ(static_cast<double>(Jpy.Rate), 155.0);
		}

		// Money is kept to the decimals of its currency.
		FTEvent Events = Cast<FTEvent>(Env["t.event"]);
		FTEvent Paid = Events.Create({{"name", "Paid"}, {"fee", 7.005}, {"currency_id", FValue::Ref(Usd.Id())}});
		CHECK_EQ(static_cast<double>(Paid.Fee), 7.01);
		CHECK_EQ(Paid.CompanyId.Id(), Acme.Id()); // from _default_company
		Paid.Fee = 1.999;
		CHECK_EQ(static_cast<double>(Paid.Fee), 2.0);
		Paid.Write({{"fee", 1234.5}, {"currency_id", FValue::Ref(Jpy.Id())}});
		CHECK_EQ(static_cast<double>(Paid.Fee), 1235.0);
		CHECK(Paid.CurrencyId->Round(0.4) == 0.0 && Paid.CurrencyId->Name == "JPY");
		FTEvent Free = Events.Create({{"name", "Free"}, {"fee", 0.12345}});
		CHECK_EQ(static_cast<double>(Free.Fee), 0.12345); // no currency: as given

		// The context can also ask for archived records.
		Bhd.Active = false;
		CHECK_EQ(Currencies.SearchCount(FDomain()), int64_t(2)); // the two a new database starts with in use
		{
			const FContextScope Scope = Env.WithContext({{"active_test", false}});
			CHECK_EQ(Currencies.SearchCount(FDomain()), int64_t(21));
		}
		CHECK_EQ(NamesOf(Currencies.Search(FDomain().WithArchived().Limit(4))), (FStrings{"EUR", "USD", "AED", "AUD"})); // active first, as the model orders them
		Env.Rollback();
	});

	Run("rules: unique and check are kept by the database, a method checks what is written", [&]
	{
		Begin({"ttypes"});
		auto Handle = Host::NewEnv();
		FEnv Env(Handle.get());
		FTTask Tasks = Cast<FTTask>(Env["t.task"]);
		FTTask Rule = Tasks.Create({{"name", "Rule"}, {"code", "A"}});
		Env.Commit();
		// A change the database refuses is undone with the step it was part of; the rest of the work stays.
		CHECK_ERROR("A task with this name already exists", Env.Atomic([&]
		{ Tasks.Create({{"name", "Rule"}}); }));
		CHECK_ERROR("The priority goes from 0 to 10", Env.Atomic([&]
		{ Tasks.Create({{"name", "Rule 2"}, {"priority", 11}}); }));
		CHECK_ERROR("The priority goes from 0 to 10", Env.Atomic([&]
		{ Rule.Priority = -1; }));
		CHECK(Rule.Priority == 3 && Rule.Name == "Rule");
		FTTask Other = Tasks.Create({{"name", "Rule 2"}, {"code", "A"}, {"priority", 4}}); // the same code under another priority is fine
		CHECK_ERROR("A task with this name already exists", Env.Atomic([&]
		{ Other.Name = "Rule"; }));
		CHECK_ERROR("That code is taken for this priority", Env.Atomic([&]
		{ Other.Priority = 3; }));
		CHECK(Other.Name == "Rule 2" && Other.Priority == 4);
		Tasks.Create({{"name", "Rule 3"}});
		Tasks.Create({{"name", "Rule 4"}}); // neither has a code: records without a value never clash
		Other.Active = false;
		CHECK_ERROR("A task with this name already exists", Env.Atomic([&]
		{ Tasks.Create({{"name", "Rule 2"}}); })); // an archived record still holds its name

		// The method runs for a new record and when a date is written.
		CHECK_ERROR("Task Bad cannot end before it starts", Env.Atomic([&]
		{ Tasks.Create({{"name", "Bad"}, {"date_start", "2026-02-01"}, {"date_end", "2026-01-01"}}); }));
		CHECK_EQ(Tasks.SearchCount(FDomain{{"name", ST_EQ, "Bad"}}), int64_t(0));
		FTTask Span = Tasks.Create({{"name", "Span"}, {"date_start", "2026-01-01"}, {"date_end", "2026-01-31"}});
		CHECK_ERROR("Task Span cannot end before it starts", Env.Atomic([&]
		{ Span.DateEnd = FDateValue::Of(2025, 12, 1); }));
		CHECK(Span.DateEnd == FDateValue::Of(2026, 1, 31));
		Span.DateEnd = FDateValue::Of(2026, 3, 1);
		Env.Commit();
		REFUSED("/api/models/t.task/create", R"({"values": {"name": "Span"}})", 422, "A task with this name already exists");
		REFUSED("/api/models/t.task/write", ("{\"ids\": [" + std::to_string(Rule.Id()) + "], \"values\": {\"priority\": 99}}").c_str(), 422, "The priority goes from 0 to 10");
		std::string Why;
		CHECK(!Install({"tbadrule"}, &Why) && Has(Why, "rule 'nope_uniq' of model 't.badrule' names the field 'nope', which the model does not have"));
		CHECK(!Install({"tbadcheck"}, &Why) && Has(Why, "rule 'far' of model 't.badcheck' can only look at the record's own fields"));
		CHECK(!Install({"tbadkept"}, &Why) && Has(Why, "rule 'kept' of model 't.badkept' names the field 'far', which is not stored with the record"));
	});

	Run("rules: one that a later app declares by the same name takes the place of the earlier one", [&]
	{
		Begin({"ttypes", "ttypesmore"});
		auto Handle = Host::NewEnv();
		FEnv Env(Handle.get());
		FTTask Tasks = Cast<FTTask>(Env["t.task"]);
		CHECK_EQ(Tasks.Create({{"name", "High"}, {"priority", 11}}).Priority.Get(), 11);
		CHECK_ERROR("The priority goes up to 20", Env.Atomic([&]
		{ Tasks.Create({{"name", "Higher"}, {"priority", 21}}); }));
		// Each app's words are its own to translate; a rule that says nothing gives a translator nothing.
		const auto Words = [](const char* App)
		{
			FStrings Out;
			for (const Host::FTextInfo& Text : Host::ModelTexts(App))
			{
				if (Text.Key.starts_with("rule."))
				{
					Out.push_back(Text.Key + ": " + Text.Source);
				}
			}
			return Out;
		};
		CHECK_EQ(Words("ttypesmore"), FStrings{"rule.priority_range: The priority goes up to 20"});
		const FStrings First = Words("ttypes");
		CHECK(std::find(First.begin(), First.end(), "rule.priority_range: The priority goes from 0 to 10") != First.end());
		CHECK(std::find(First.begin(), First.end(), "rule.priority_range: The priority goes up to 20") == First.end());
	});

	Run("remote: dates, bytes and JSON documents travel as JSON has them", [&]
	{
		Begin({"ttypes"});
		const std::string Path = "/api/models/t.event";
		const st_id Id = Post(Path + "/create", ParseJson(R"({"values": {"name": "Gala", "day": "2026-03-01", "starts_at": "2026-03-01T20:00:00", "price": 1.005,
			"fee": 3, "picture": "AAEC/w==", "extra": {"k": [1, {"z": true}]}}})"))
		                     .Body["id"]
		                     .get<st_id>();
		const FJsonDoc Record = Post(Path + "/read", FJsonDoc{{"ids", IdList({Id})}}).Body["records"][0];
		CHECK(Record["day"] == "2026-03-01");
		CHECK(Record["starts_at"] == "2026-03-01 20:00:00");
		CHECK(Record["price"] == 1.01);
		CHECK(Record["fee"] == 3.0);
		CHECK(Record["picture"] == "AAEC/w==");
		CHECK(Record["extra"] == ParseJson(R"({"k": [1, {"z": true}]})"));
		CHECK(Post(Path + "/search", ParseJson(R"({"domain": [["day", ">=", "2026-03-01"], ["day", "<", "2026-03-02"]]})")).Body["ids"] == IdList({Id}));
		REFUSED(Path + "/create", R"({"values": {"name": "x", "day": 5}})", 400, "expects a date, like \"2026-12-31\"");
		REFUSED(Path + "/create", R"({"values": {"name": "x", "day": "soon"}})", 422, "expects a date");
		REFUSED(Path + "/create", R"({"values": {"name": "x", "picture": "not base64!"}})", 400, "expects its bytes as base64 text");
		const FRemote Described = Get(Path);
		FJsonDoc ByName = FJsonDoc::object();
		for (const FJsonDoc& Item : Described.Body["fields"])
		{
			ByName[Item["name"].get<std::string>()] = Item;
		}
		CHECK(ByName["day"]["type"] == "date" && ByName["starts_at"]["type"] == "datetime" && ByName["picture"]["type"] == "binary" && ByName["extra"]["type"] == "json");
		CHECK(ByName["price"]["digits"] == 2 && ByName["name"]["size"] == 8 && ByName["fee"]["type"] == "monetary" && ByName["fee"]["currency_field"] == "currency_id");
	});

	Run("names: no request adds to the names the server keeps for good", [&]
	{
		Begin({"project"});
		// Each of these says something no code has ever named. However it is answered, nothing is kept of it.
		const std::vector<std::tuple<const char*, const char*, const char*>> Doors = {
			{"search", R"({"context": {"zzn_context": 1}})", "zzn_context"},
			{"search", R"({"order": "zzn_order desc"})", "zzn_order"},
			{"search", R"({"domain": [["zzn_domain", "=", 1]]})", "zzn_domain"},
			{"search", R"({"domain": [["parent_id.zzn_path", "=", 1]]})", "parent_id.zzn_path"},
			{"search", R"({"domain": [["parent_id.parent_id.parent_id.parent_id.parent_id.name", "=", "x"]]})", "parent_id.parent_id.parent_id.parent_id.parent_id.name"},
			{"search_read", R"({"fields": ["zzn_fields"]})", "zzn_fields"},
			{"read_group", R"({"groupby": ["zzn_group"]})", "zzn_group"},
			{"read_group", R"({"groupby": ["state"], "order": "state zzn_way"})", "zzn_way"},
			{"create", R"({"values": {"zzn_values": 1}})", "zzn_values"},
			{"onchange", R"({"field": "zzn_changed", "values": {}})", "zzn_changed"},
			{"default_get", R"({"fields": ["zzn_default"]})", "zzn_default"},
			{"export", R"({"fields": ["zzn_export"]})", "zzn_export"},
			{"import", R"({"fields": ["zzn_import"], "rows": [["x"]]})", "zzn_import"},
			{"resequence", R"({"ids": [], "field": "zzn_sequence"})", "zzn_sequence"},
			{"call/zzn_method", "{}", "zzn_method"},
		};
		std::string Kept;
		for (const auto& [Action, Body, Text] : Doors)
		{
			const FRemote Got = Post((std::string("/api/models/project.task/") + Action).c_str(), ParseJson(Body));
			if (Core::FindPermanentName(Text) != 0)
			{
				Kept += std::string(Action) + " keeps " + Text + " (" + std::to_string(Got.Status) + "); ";
			}
		}
		CHECK_EQ(Kept, std::string());
		Post("/api/models/zzn.model/search", FJsonDoc::object());
		CHECK(Core::FindPermanentName("zzn.model") == 0);
		// A lent name is its text while the request lasts, and nothing after it. One request may answer inside another.
		{
			const Core::FRequestNamesScope Outer;
			const st_name First = Core::MakeRequestName("zzn_lent");
			CHECK(First != 0 && Core::MakeRequestName("zzn_lent") == First && Core::NameToText(First) == "zzn_lent");
			{
				const Core::FRequestNamesScope Inner;
				CHECK_EQ(Core::NameToText(Core::MakeRequestName("zzn_inner")), std::string("zzn_inner"));
			}
			CHECK(Core::NameToText(First + 1).empty() && Core::NameToText(First) == "zzn_lent");
			CHECK(Core::MakeRequestName("parent_id") == Core::FindPermanentName("parent_id") && Core::MakeRequestName("") == 0);
			CHECK(!Core::IsSameName(First, Core::MakeRequestName("zzn_other")) && !Core::IsSameName(First, Core::FindPermanentName("parent_id")));
			const st_name Permanent = Core::MakePermanentName("zzn_lent"); // code names it too, meanwhile: one text still, two numbers
			CHECK(Permanent != First && Core::IsSameName(Permanent, First) && !Core::IsSameName(Permanent, Core::FindPermanentName("parent_id")));
		}
		CHECK(Core::NameToText(Core::RequestNameBit).empty());
	});
}

static const FArea GArea("models", {&AppTbadinverse, &AppTbadcurrency, &AppTbadlist, &AppTtypes, &AppTbadtypes, &AppTdoc, &AppTbadrule, &AppTbadcheck, &AppTbadkept, &AppTtypesmore, &AppTbaddefault}, []
{
	ModelTests();
	FieldTests();
});
