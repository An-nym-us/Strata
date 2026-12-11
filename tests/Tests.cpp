// Tests for the Strata runtime. Part one uses apps compiled into this
// executable; part two mounts the sample app libraries from disk.
#include <contacts/Contacts.h>
#include <sale/Sale.h>
#include <Strata/Base.h>
#include <Strata/BaseModels.h>
#include <Strata/Model.h>
#include <Strata/Host.h>
#include <Strata/Sdk.h>
#include <Strata/Server.h>

#include "fuzz/Fuzz.h"
#include <Auth.h>
#include <Core.h>
#include <Crypto.h>
#include <json.hpp>
#ifdef STRATA_HAVE_POSTGRES
#	include <libpq-fe.h>
#endif

#include <filesystem>
#include <fstream>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

using namespace Strata;

// ---- a very small test harness -------------------------------------------------

static int GChecks = 0, GFailed = 0;
static std::string GTest;

static void Fail(const char* File, int Line, const std::string& What)
{
	++GFailed;
	std::cout << "  FAIL " << GTest << " (" << File << ":" << Line << "): " << What << "\n";
}
template <class T>
static std::string Show(const T& Value)
{
	std::ostringstream Out;
	Out << Value;
	return Out.str();
}
static std::string Show(const std::vector<st_id>& Ids)
{
	std::string Text = "[";
	for (st_id Id : Ids)
	{
		Text += (Text.size() > 1 ? ", " : "") + std::to_string(Id);
	}
	return Text + "]";
}
static std::string Show(const std::vector<std::string>& List)
{
	std::string Text = "[";
	for (const auto& Item : List)
	{
		Text += (Text.size() > 1 ? ", " : "") + Item;
	}
	return Text + "]";
}
#define CHECK(Condition)                          \
	do                                            \
	{                                             \
		++GChecks;                                \
		if (!(Condition))                         \
			Fail(__FILE__, __LINE__, #Condition); \
	} while (0)
#define CHECK_EQ(Actual, Expected)                                                                                             \
	do                                                                                                                         \
	{                                                                                                                          \
		++GChecks;                                                                                                             \
		auto ActualValue = (Actual);                                                                                           \
		decltype(ActualValue) ExpectedValue = (Expected);                                                                      \
		if (!(ActualValue == ExpectedValue))                                                                                   \
			Fail(__FILE__, __LINE__, std::string(#Actual) + " is " + Show(ActualValue) + ", expected " + Show(ExpectedValue)); \
	} while (0)
// The call must fail with an error whose message contains `Part`.
#define CHECK_ERROR(Part, ...)                                                                    \
	do                                                                                            \
	{                                                                                             \
		++GChecks;                                                                                \
		try                                                                                       \
		{                                                                                         \
			__VA_ARGS__;                                                                          \
			Fail(__FILE__, __LINE__, "expected an error containing '" + std::string(Part) + "'"); \
		}                                                                                         \
		catch (const FError& Caught)                                                              \
		{                                                                                         \
			if (std::string(Caught.what()).find(Part) == std::string::npos)                       \
				Fail(__FILE__, __LINE__, std::string("wrong error: ") + Caught.what());           \
		}                                                                                         \
	} while (0)

static void Run(const char* Name, const std::function<void()>& Body)
{
	GTest = Name;
	int Before = GFailed;
	try
	{
		Body();
	}
	catch (const std::exception& Exception)
	{
		Fail(__FILE__, 0, std::string("unexpected error: ") + Exception.what());
	}
	std::cout << (GFailed == Before ? "  ok   " : "  FAIL ") << Name << "\n";
}

using FStrings = std::vector<std::string>;
static bool Install(const FStrings& Apps, std::string* Why = nullptr)
{
	std::string Err;
	bool bOk = Host::Install(Apps, Err);
	if (Why)
	{
		*Why = Err;
	}
	else if (!bOk)
	{
		std::cout << "    install: " << Err << "\n";
	}
	return bOk;
}
// Starts the database over on the given storage, with nothing installed.
static bool Start(const std::string& Storage)
{
	std::string Err;
	Host::Close(Err); // it may not be open yet
	Err.clear();
	if (!Host::Open(Storage, Err))
	{
		std::cout << "    open: " << Err << "\n";
		return false;
	}
	return true;
}
// An empty in-memory database with just these apps.
static bool Fresh(const FStrings& Apps, std::string* Why = nullptr)
{
	return Start("memory") && Install(Apps, Why);
}

// ---- apps compiled into the test executable -------------------------------------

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
// Relation tables with the columns named, as Odoo's res_groups_users_rel (gid, uid): both
// sides of one table, and a model linked to itself.
STRATA_STATIC_APP(AppTcols, "tcols", "1.0", "")
{
	App.Model("t.club")
		.Field("name", Char())
		.Field("member_ids", Many2many("t.person").Relation("t_club_person_rel", "cid", "pid"));
	App.Model("t.person")
		.Field("name", Char())
		.Field("club_ids", Many2many("t.club").Relation("t_club_person_rel", "pid", "cid"))
		.Field("mentor_ids", Many2many("t.person").Relation("t_person_mentor_rel", "pupil", "mentor"))
		.Field("pupil_ids", Many2many("t.person").Relation("t_person_mentor_rel", "mentor", "pupil"));
}
STRATA_STATIC_APP(AppTcolsbad1, "tcolsbad1", "1.0", "")
{
	App.Model("t.club").Field("member_ids", Many2many("t.club").Relation("t_club_self_rel", "cid", "cid"));
}
STRATA_STATIC_APP(AppTcolsbad2, "tcolsbad2", "1.0", "")
{
	App.Model("t.club").Field("member_ids", Many2many("t.club").Relation("t_club_self_rel").Attr("column1", FValue("cid"))); // one column only
}
STRATA_STATIC_APP(AppTcolsbad3, "tcolsbad3", "1.0", "")
{ // the second field names the same table, but the wrong way round for its own model
	App.Model("t.club").Field("name", Char()).Field("member_ids", Many2many("t.person").Relation("t_club_person_rel", "cid", "pid"));
	App.Model("t.person").Field("name", Char()).Field("club_ids", Many2many("t.club").Relation("t_club_person_rel", "cid", "pid2"));
}
STRATA_STATIC_APP(AppTcolsbad4, "tcolsbad4", "1.0", "")
{ // the columns are mirrored, but the second field is on another model and links to the wrong one
	App.Model("t.club").Field("name", Char()).Field("member_ids", Many2many("t.person").Relation("t_club_person_rel", "cid", "pid"));
	App.Model("t.person").Field("name", Char());
	App.Model("t.tag").Field("name", Char()).Field("club_ids", Many2many("t.club").Relation("t_club_person_rel", "pid", "cid"));
}
STRATA_STATIC_APP(AppTcolsbad5, "tcolsbad5", "1.0", "")
{
	App.Model("t.club").Field("member_ids", Many2many("t.club").Attr("column1", FValue("cid")).Attr("column2", FValue("pid"))); // both columns, no table
}
STRATA_STATIC_APP(AppTcolsbad6, "tcolsbad6", "1.0", "")
{
	App.Model("t.club").Field("owner_id", Many2one("t.club").Relation("t_club_owner_rel", "cid", "pid")); // a table and both columns, on a many2one
}
// Two apps that, one after the other, give the same relation table different columns.
STRATA_STATIC_APP(AppTrelx, "trelx", "1.0", "")
{
	App.Model("t.ra").Field("name", Char()).Field("rb_ids", Many2many("t.rb").Relation("t_any_rel", "x1", "x2"));
	App.Model("t.rb").Field("name", Char());
}
STRATA_STATIC_APP(AppTrely, "trely", "1.0", "")
{
	App.Model("t.rc").Field("name", Char()).Field("rd_ids", Many2many("t.rd").Relation("t_any_rel", "y1", "y2"));
	App.Model("t.rd").Field("name", Char());
}

// A model for the remote-interface tests: one method for each kind of argument.
namespace RemoteKeys
{
	inline TField<int64_t> Points{"points"};
	inline TMethod<int64_t(int64_t)> Add{"t_add"};
	inline TMethod<bool(std::string_view)> Rename{"t_rename"};
	inline TMethod<double(double)> Scale{"t_scale"};
	inline TMethod<FValue(FValue)> Echo{"t_echo"};
	inline TMethod<FRecordset(FDomain)> Find{"t_find"};
	inline TMethod<FRecordset(FVals)> Make{"t_make"};
	inline TMethod<bool(FRecordset)> Merge{"t_merge"};
	inline TMethod<bool()> Secret{"_t_secret"};
	inline TMethod<bool()> Spoil{"t_spoil"};
	inline TMethod<bool()> Break{"t_break"}; // fails with a bug, not a refusal
} // namespace RemoteKeys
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
STRATA_STATIC_APP(AppTbaddefault, "tbaddefault", "1.0", "")
{
	App.Model("t.baddefault").Field("name", Char().DefaultFrom("_default_nowhere"));
}

STRATA_STATIC_APP(AppTremote, "tremote", "1.0", "")
{
	App.Model("t.note")
		.Description("Note")
		.Field("name", Char().Required())
		.Field("points", Integer().Default(0))
		.Field("ratio", Float())
		.Field("done", Boolean())
		.Field("parent_id", Many2one("t.note"))
		.Field("child_ids", One2many("t.note", "parent_id"))
		.Method(RemoteKeys::Add, [](TCall<int64_t(int64_t)>& Self, int64_t Count)
	{
		int64_t Total = 0;
		for (FRecordset Record : Self)
		{
			Base::Write(Record, Self.Env().Vals({{"points", Record.Get(RemoteKeys::Points) + Count}}));
			Total += Record.Get(RemoteKeys::Points);
		}
		return Total;
	}).Method(RemoteKeys::Rename, [](TCall<bool(std::string_view)>& Self, std::string_view Name)
	{ return Base::Write(Self, Self.Env().Vals({{"name", Name}})); })
		.Method(RemoteKeys::Scale, [](TCall<double(double)>&, double Value)
	{ return Value * 2; })
		.Method(RemoteKeys::Echo, [](TCall<FValue(FValue)>&, FValue Value)
	{ return Value; })
		.Method(RemoteKeys::Find, [](TCall<FRecordset(FDomain)>& Self, FDomain Domain)
	{ return Base::Search(Self, Domain); })
		.Method(RemoteKeys::Make, [](TCall<FRecordset(FVals)>& Self, FVals Vals)
	{ return Base::Create(Self, Vals); })
		.Method(RemoteKeys::Merge, [](TCall<bool(FRecordset)>&, FRecordset)
	{ return true; })
		.Method(RemoteKeys::Secret, [](TCall<bool()>&)
	{ return true; })
		.Method(RemoteKeys::Spoil, [](TCall<bool()>& Self) -> bool
	{
		Base::Write(Self, Self.Env().Vals({{"name", "spoiled"}}));
		throw FError("spoiled on purpose");
	}).Method(RemoteKeys::Break, [](TCall<bool()>&) -> bool
	{ throw std::out_of_range("vector subscript out of range"); });
}

// ---- data files, upgrades, sequences, jobs and texts ----------------------------

#define LOCTEXT_NAMESPACE "TData"
struct FTSkill : TModel<FTSkill>
{
	static constexpr auto _name = "t.skill";

	FChar Name = Char("name").Required();
};
struct FTMember : TModel<FTMember>
{
	static constexpr auto _name = "t.member";

	FChar Name = Char("name").Required();
	FChar Badge = Char("badge");
	FMany2one TeamId = Many2one("team_id", "t.team").OnDelete(Cascade);
};
struct FTTeam : TModel<FTTeam>
{
	static constexpr auto _name = "t.team";
	static constexpr auto _description = "Team";
	static constexpr auto _order = "id";

	FChar Name = Char("name").Required().String("Team name").Help("What the team is called");
	FChar Code = Char("code");
	FInteger Size = Integer("size").Default(1);
	FBoolean Remote = Boolean("remote");
	FDate Founded = Date("founded");
	FFloat Budget = Float("budget");
	FSelection Kind = Selection("kind", {{"core", "Core"}, {"guest", "Guest"}}).Default("guest");
	FHtml Notes = Html("notes");
	TMany2one<FTTeam> ParentId = Many2one("parent_id", "t.team");
	FMany2one CurrencyId = Many2one("currency_id", "res.currency");
	FOne2many MemberIds = One2many("member_ids", "t.member", "team_id");
	FMany2many SkillIds = Many2many("skill_ids", "t.skill");

	STRATA_METHOD("greet", Greet)
	std::string Greet_Implementation()
	{
		return FLocText::Format(LOCTEXT("Hello", "Hello from team {0} ({1} people)"), std::string(Name), static_cast<int64_t>(Size));
	}
	STRATA_METHOD("refuse", Refuse)
	bool Refuse_Implementation()
	{
		throw FError(LOCTEXT("Closed", "The team is closed"));
	}
	// Called by a <function> tag in the data file: a record made in code, with an id of its own.
	STRATA_METHOD("_load_more", LoadMore)
	void LoadMore_Implementation()
	{
		if (Env().Ref("tdata.team_made", false).IsEmpty())
		{
			FIrModelData::Assign(Env(), "tdata.team_made", Base::Create(Env()["t.team"], Env().Vals({{"name", "Made by a function"}})));
		}
	}
	STRATA_METHOD("_cron_count", CronCount)
	void CronCount_Implementation()
	{
		Cast<FIrConfigParameter>(Env()["ir.config_parameter"]).SetParam("t.team.count", std::to_string(Base::SearchCount(Env()["t.team"], FDomain())));
	}
	STRATA_METHOD("_cron_fail", CronFail)
	void CronFail_Implementation()
	{
		Base::Create(Env()["t.team"], Env().Vals({{"name", "Should not stay"}}));
		throw FError("no luck today");
	}
};
#undef LOCTEXT_NAMESPACE

static constexpr std::string_view TDataTeams = R"xml(<?xml version="1.0" encoding="utf-8"?>
<odoo>
	<data noupdate="1">
		<record id="skill_cpp" model="t.skill"><field name="name">C++</field></record>
		<record id="skill_sql" model="t.skill"><field name="name">SQL</field></record>
	</data>
	<!-- a comment is read past -->
	<record id="team_core" model="t.team">
		<field name="name">Core</field>
		<field name="code">  CORE </field>
		<field name="size">7</field>
		<field name="remote" eval="True"/>
		<field name="founded">2020-02-29</field>
		<field name="budget">1250.5</field>
		<field name="kind">core</field>
		<field name="notes"><p>Keeps <b>everything</b> running</p></field>
		<field name="currency_id" ref="base.EUR"/>
		<field name="skill_ids" eval="[(6, 0, [ref('skill_cpp'), ref('skill_sql')])]"/>
		<field name="member_ids" eval="[(5,), (0, 0, {'name': 'Ada', 'badge': 'A-1'}), Command.create({'name': 'Linus'})]"/>
	</record>
	<record id="team_web" model="t.team">
		<field name="name">Web</field>
		<field name="parent_id" ref="team_core"/>
		<field name="size" eval="3"/>
		<field name="remote" eval="False"/>
		<field name="code" eval="None"/>
		<field name="budget" eval="99"/>
		<field name="skill_ids" eval="[Command.link(ref('tdata.skill_sql'))]"/>
	</record>
	<record id="seq_member" model="ir.sequence">
		<field name="name">Members</field>
		<field name="code">t.member</field>
		<field name="prefix">M/%(year)s/</field>
		<field name="padding">4</field>
	</record>
	<record id="base.main_company" model="res.company">
		<field name="name">Strata Ltd</field>
	</record>
	<function model="t.team" name="_load_more"/>
</odoo>
)xml";
static constexpr std::string_view TDataMembers = "id,name,team_id/id,badge\n"
												 "member_grace,Grace,team_web,G-1\n"
												 "member_hopper,\"Hopper, \"\"Amazing\"\" Grace\",tdata.team_core,\n"
												 "\n";
static constexpr std::string_view TDataTeamsCsv = "id,name,size,skill_ids/id,remote\r\nteam_ops,Ops,4,\"skill_cpp, skill_sql\",1\r\n";
static constexpr std::string_view TDataFrench = R"po(# French texts of the test app
msgid ""
msgstr ""
"Content-Type: text/plain; charset=UTF-8\n"

#: Tests.cpp
msgctxt "TData,Hello"
msgid "Hello from team {0} ({1} people)"
msgstr "Bonjour de l'equipe {0} "
"({1} personnes)"

msgctxt "TData,Closed"
msgid "The team was closed"
msgstr "L'equipe est fermee"

msgctxt "t.team,field.name"
msgid "Team name"
msgstr "Nom de l'equipe"

msgctxt "t.team,selection.kind.guest"
msgid "Guest"
msgstr "Invite"

msgctxt "t.team,model"
msgid "Team"
msgstr "Equipe"

msgctxt "ir.ui.menu,tdata.menu_root"
msgid "Teams"
msgstr "Equipes"

msgctxt "ir.actions.act_window,tdata.action_teams"
msgid "Teams"
msgstr "Les equipes"

msgctxt "t.team,view.Remote"
msgid "Remote"
msgstr "A distance"
)po";

static constexpr std::string_view TDataViews = R"xml(<?xml version="1.0" encoding="utf-8"?>
<odoo>
	<record id="team_form" model="ir.ui.view">
		<field name="name">t.team.form</field>
		<field name="model">t.team</field>
		<field name="arch" type="xml">
			<form string="Team">
				<sheet>
					<group name="main">
						<field name="name" placeholder="Team name"/>
						<field name="code"/>
						<field name="kind"/>
					</group>
					<notebook>
						<page string="Members" name="members">
							<field name="member_ids">
								<list editable="bottom">
									<field name="name"/>
									<field name="badge"/>
								</list>
							</field>
						</page>
					</notebook>
				</sheet>
			</form>
		</field>
	</record>
	<record id="team_list" model="ir.ui.view">
		<field name="name">t.team.list</field>
		<field name="model">t.team</field>
		<field name="arch" type="xml">
			<tree>
				<field name="name"/>
				<field name="size"/>
			</tree>
		</field>
	</record>
	<record id="team_search" model="ir.ui.view">
		<field name="name">t.team.search</field>
		<field name="model">t.team</field>
		<field name="arch" type="xml">
			<search>
				<field name="name"/>
				<filter name="remote" string="Remote" domain="[('remote', '=', True)]"/>
				<filter name="mine" string="Mine" domain="[('size', '=', uid)]"/>
				<filter name="by_kind" string="Kind" context="{'group_by': 'kind'}"/>
			</search>
		</field>
	</record>
	<record id="action_teams" model="ir.actions.act_window">
		<field name="name">Teams</field>
		<field name="res_model">t.team</field>
		<field name="view_mode">tree,form</field>
		<field name="domain">[('size', '&gt;', 0)]</field>
		<field name="context">{'default_kind': 'core'}</field>
	</record>
	<menuitem id="menu_root" name="Teams" sequence="5">
		<menuitem id="menu_teams" action="action_teams" sequence="1"/>
		<menuitem id="menu_config" name="Configuration" sequence="90"/>
	</menuitem>
</odoo>
)xml";

// Notes which migration steps ran, in order, in a system parameter.
static void TDataStep(const FEnv& Env, const char* Version)
{
	FIrConfigParameter Parameters = Cast<FIrConfigParameter>(Env["ir.config_parameter"]);
	Parameters.SetParam("tdata.steps", Parameters.GetParam("tdata.steps", "") + " " + Version);
}
STRATA_STATIC_APP(AppTdata, "tdata", "2.0", "")
{
	App.Register<FTSkill, FTMember, FTTeam>();
	App.Data("data/teams.xml", TDataTeams).Data("data/t.member.csv", TDataMembers).Data("data/t.team.csv", TDataTeamsCsv).Data("views/team_views.xml", TDataViews);
	App.Texts("fr", TDataFrench);
	App.Migrate("3.0", [](FEnv Env)
	{ TDataStep(Env, "3.0"); }); // newer than this version: never runs
	App.Migrate("2.0", [](FEnv Env)
	{
		TDataStep(Env, "2.0");
		Base::Create(Env["t.skill"], Env.Vals({{"name", "Rust"}}));
	});
	App.Migrate("1.5", [](FEnv Env)
	{ TDataStep(Env, "1.5"); });
	App.Migrate("1.0", [](FEnv Env)
	{ TDataStep(Env, "1.0"); }); // not newer than what the database has
}
STRATA_STATIC_APP(AppTdatabad1, "tdatabad1", "1.0", "tdata")
{
	App.Data("data/bad.xml", R"(<odoo>
	<record id="fine" model="t.team"><field name="name">Lost</field></record>
	<record id="broken" model="t.team"><field name="name">Lost too</field><field name="parent_id" ref="nowhere"/></record>
</odoo>)");
}
STRATA_STATIC_APP(AppTdatabad2, "tdatabad2", "1.0", "tdata")
{
	App.Data("data/torn.xml", "<odoo>\n<record id=\"a\" model=\"t.team\">\n</odoo>");
}
STRATA_STATIC_APP(AppTdatabad3, "tdatabad3", "1.0", "tdata")
{
	App.Data("data/t.team.csv", "id,name,size\nteam_x,X,many\n");
	App.Migrate("1.0", [](FEnv)
	{ throw FError("never called"); });
}
STRATA_STATIC_APP(AppTdatabad4, "tdatabad4", "1.0", "tdata")
{
	App.Data("data/eval.xml", R"(<odoo><record id="a" model="t.team"><field name="name">A</field><field name="size" eval="1 +"/></record></odoo>)");
}
// Names models in a data file the way Odoo's ir.model.access.csv does (model_id:id), adds to
// another app's model, and has a wizard of its own.
STRATA_STATIC_APP(AppTmodel, "tmodel", "1.0", "tdata")
{
	App.Model("t.grant").Description("Grant").Field("name", Char()).Field("model_id", Many2one("ir.model").Required());
	App.Model("t.wizard.grant").Transient().Field("name", Char());
	App.Extend("t.team").Field("grant_note", Char());
	App.Data("data/t.grant.csv", "id,name,model_id:id\ngrant_team,Teams,tdata.model_t_team\ngrant_partner,Contacts,base.model_res_partner\n");
}

// Another app changes the first one's screens.
STRATA_STATIC_APP(AppTview, "tview", "1.0", "tdata")
{
	App.Data("views/team_views.xml", R"xml(<odoo>
	<record id="team_form_budget" model="ir.ui.view">
		<field name="name">t.team.form.budget</field>
		<field name="model">t.team</field>
		<field name="inherit_id" ref="tdata.team_form"/>
		<field name="arch" type="xml">
			<data>
				<field name="code" position="after">
					<field name="budget"/>
				</field>
				<xpath expr="//page[@name='members']" position="before">
					<page string="Notes" name="notes">
						<field name="notes"/>
					</page>
				</xpath>
				<xpath expr="//field[@name='kind']" position="attributes">
					<attribute name="readonly">1</attribute>
					<attribute name="class" add="wide tall" separator=" "/>
				</xpath>
				<xpath expr="//field[@name='member_ids']/list" position="inside">
					<field name="team_id"/>
				</xpath>
				<xpath expr="//group[@name='main']" position="inside">
					<xpath expr="//field[@name='name']" position="move"/>
				</xpath>
			</data>
		</field>
	</record>
	<record id="team_form_late" model="ir.ui.view">
		<field name="name">t.team.form.late</field>
		<field name="model">t.team</field>
		<field name="inherit_id" ref="tdata.team_form"/>
		<field name="priority">99</field>
		<field name="arch" type="xml">
			<field name="budget" position="replace">
				<field name="budget" widget="monetary"/>
				<field name="founded"/>
			</field>
		</field>
	</record>
	<record id="team_list_code" model="ir.ui.view">
		<field name="name">t.team.list.code</field>
		<field name="model">t.team</field>
		<field name="inherit_id" ref="tdata.team_list"/>
		<field name="arch" type="xml">
			<field name="size" position="before">
				<field name="code"/>
			</field>
		</field>
	</record>
</odoo>)xml");
}
STRATA_STATIC_APP(AppTviewbad1, "tviewbad1", "1.0", "tdata")
{
	App.Data("views/bad.xml", R"xml(<odoo><record id="v" model="ir.ui.view">
		<field name="name">t.team.form.bad</field><field name="model">t.team</field><field name="inherit_id" ref="tdata.team_form"/>
		<field name="arch" type="xml"><xpath expr="//field[@name='nope']" position="after"><field name="size"/></xpath></field>
	</record></odoo>)xml");
}
STRATA_STATIC_APP(AppTviewbad2, "tviewbad2", "1.0", "tdata")
{
	App.Data("views/bad.xml", R"xml(<odoo><record id="v" model="ir.ui.view">
		<field name="name">t.team.kanban</field><field name="model">t.team</field>
		<field name="arch" type="xml"><kanban><field name="colour"/></kanban></field>
	</record></odoo>)xml");
}
STRATA_STATIC_APP(AppTviewbad3, "tviewbad3", "1.0", "tdata")
{
	App.Data("views/bad.xml", R"xml(<odoo><record id="v" model="ir.ui.view">
		<field name="name">t.team.form.members</field><field name="model">t.team</field><field name="inherit_id" ref="tdata.team_form"/>
		<field name="arch" type="xml"><xpath expr="//field[@name='member_ids']/list" position="inside"><field name="size"/></xpath></field>
	</record></odoo>)xml");
}

static void StaticTests()
{
	for (st_entry_fn Entry : {&AppTa1, &AppTa2, &AppTa3, &AppTb1, &AppTb2, &AppTbad, &AppTdup, &AppTkeep, &AppTmany1, &AppTmany2, &AppTmany3,
	                          &AppTtree, &AppTdel, &AppTdelbad, &AppTcomp1, &AppTcomp2, &AppTcomp3, &AppTcyc, &AppTnometh, &AppTbaddep, &AppTbadreq,
	                          &AppTbadrel, &AppTremote, &AppTorder, &AppTbadorder, &AppTclass1, &AppTclass2, &AppTtypes, &AppTbadtypes, &AppTbaddefault, &AppTbadinverse, &AppTbadlist, &AppTbadrule, &AppTdoc,
	                          &AppTdata, &AppTdatabad1, &AppTdatabad2, &AppTdatabad3, &AppTdatabad4, &AppTview, &AppTviewbad1, &AppTviewbad2, &AppTviewbad3,
	                          &AppTcols, &AppTcolsbad1, &AppTcolsbad2, &AppTcolsbad3, &AppTcolsbad4, &AppTcolsbad5, &AppTcolsbad6, &AppTrelx, &AppTrely, &AppTmodel})
	{
		std::string Err;
		if (!Host::RegisterStatic(Entry, Err))
		{
			std::cout << "  register: " << Err << "\n";
		}
	}

	Run("resolution order of an extended model is [model, newest, oldest]", []
	{
		CHECK(Fresh({"ta2"}));
		CHECK_EQ(Host::Mro("t.a"), (FStrings{"t.a", "ta2:t.a", "ta1:t.a", "base", "base:base"}));
		CHECK_EQ(Host::Chain("t.a", "t_who"), (FStrings{"ta2", "ta1"}));
	});

	Run("super walks the chain newest first", []
	{
		auto Env = Host::NewEnv();
		FRecordset First = Base::Create(FEnv(Env.get())["t.a"], FEnv(Env.get()).Vals({{"name", "x"}}));
		CHECK_EQ(std::string(TestKeys::Who(First)), std::string("A2>A1"));
		CHECK_EQ(TestKeys::Add(First, 4), int64_t(50)); // (4 + 1) * 10
	});

	Run("a field override changes only the attributes it names", []
	{
		Host::FFieldInfo Info = Host::Field("t.a", "ref");
		CHECK(Info.bRequired);
		CHECK_EQ(Info.Label, std::string("Reference"));
		CHECK_EQ(Info.DefaultValue, std::string("R1"));
		CHECK_EQ(Info.Type, std::string("char"));
		CHECK_EQ(Info.Apps, std::string("ta1,ta2"));
	});

	Run("selection_add extends the choices", []
	{
		CHECK_EQ(Host::Field("t.a", "size").Selection, std::string("s,l,xl"));
		auto Handle = Host::NewEnv();
		FRecordset First = Base::Create(FEnv(Handle.get())["t.a"], FEnv(Handle.get()).Vals({{"size", "xl"}}));
		CHECK_EQ(First.Get("size").AsStr(), std::string_view("xl"));
	});

	Run("resolution order through another model matches Odoo's documented example", []
	{
		CHECK(Fresh({"ta2", "tb2"}));
		CHECK_EQ(Host::Mro("t.b"), (FStrings{"t.b", "tb2:t.b", "t.a", "ta2:t.a", "ta1:t.a", "tb1:t.b", "base", "base:base"}));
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

static FStrings NamesOf(FRecordset Records)
{
	FStrings Out;
	for (FRecordset Record : Records)
	{
		Out.emplace_back(Record.Get(TestKeys::Name));
	}
	return Out;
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

// ---- the sample app libraries, mounted from disk ---------------------------------

// Storage in a schema no earlier run has used, so every run starts empty.
static std::string FreshSchema(const std::string& Conninfo, const char* Name)
{
	static const long long Stamp = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
	return "postgres[strata_test_" + std::to_string(Stamp) + "_" + Name + "]:" + Conninfo;
}

static void LibraryTests(const std::string& AppsDir, const std::string& Postgres)
{
	FStrings Errors;
	FStrings Mounted = Host::MountDir(AppsDir, Errors);
	for (const auto& Problem : Errors)
	{
		std::cout << "  mount: " << Problem << "\n";
	}
	// The same tests run with the records in memory or in PostgreSQL.
	auto Storage = [&](const char* Name)
	{ return Postgres.empty() ? std::string("memory") : FreshSchema(Postgres, Name); };

	Run("libraries that are not valid apps are refused", [&]
	{
		CHECK_EQ(Mounted, (FStrings{"contacts", "loyalty", "sale"}));
		std::string Err;
		CHECK(!Host::LoadApp(STRATA_FIXTURES_DIR "/notanapp" STRATA_LIB_EXT, Err));
		CHECK(Err.find("not a Strata app") != std::string::npos);
		CHECK(!Host::LoadApp(STRATA_FIXTURES_DIR "/badabi" STRATA_LIB_EXT, Err));
		CHECK(Err.find("built for Strata interface v99, this host speaks v13") != std::string::npos); // a newer one
		CHECK(!Host::LoadApp(STRATA_FIXTURES_DIR "/oldabi" STRATA_LIB_EXT, Err));
		CHECK(Err.find("built for Strata interface v12, this host speaks v13") != std::string::npos); // one version back: built before users and sudo
		CHECK(!Host::LoadApp(STRATA_FIXTURES_DIR "/badsig" STRATA_LIB_EXT, Err));
		CHECK(Err.find("method 'greeting' is already declared with a different signature") != std::string::npos);
		CHECK(!Host::LoadApp(STRATA_FIXTURES_DIR "/nothing_here" STRATA_LIB_EXT, Err));
		CHECK_EQ(Host::Apps().size(), size_t(57)); // base + 53 built in + 3 mounted
	});

	Run("with only the contacts app installed, the libraries give the plain contact", [&]
	{
		CHECK(Start(Storage("lite")));
		CHECK(Install({"contacts"}));
		auto Handle = Host::NewEnv();
		FEnv Lite(Handle.get());
		FRecordset Ada = Base::Create(Lite["res.partner"], Lite.Vals({{"name", "Ada"}})); // email is optional here
		CHECK_EQ(std::string(Contacts::Greeting(Ada)), std::string("Hello Ada"));
		CHECK(!Host::Field("res.partner", "credit_limit").bFound);
		CHECK_EQ(Host::Field("res.partner", "kind").Selection, std::string("person,company"));
		CHECK_ERROR("has no field 'credit_limit'", Ada.Get(Sale::CreditLimit));
		CHECK_ERROR("no model 'sale.order'", Lite["sale.order"]);
		CHECK_ERROR("provides the service 'sale.counter'", Lite.Service<Sale::FCounter>("sale.counter"));
	});

	Run("installing more apps changes the same classes", [&]
	{
		CHECK(Start(Storage("main")));
		CHECK(Install({"sale", "loyalty"}));
		CHECK_EQ(Host::Installed(), (FStrings{"base", "contacts", "loyalty", "sale"}));
		CHECK_EQ(Host::Chain("res.partner", "greeting"), (FStrings{"sale", "loyalty", "contacts"}));
		CHECK_EQ(Host::Chain("res.partner", "write"), (FStrings{"sale", "base", "base"})); // base's res.partner (its guard of the system user's contact), then the base model
		CHECK_EQ(Host::Field("res.partner", "kind").Selection, std::string("person,company,reseller"));
	});

	auto EnvMain = Host::NewEnv();
	FEnv Env(EnvMain.get());
	st_id AdaId = 0;

	Run("create, read, write and search across app boundaries", [&]
	{
		CHECK_ERROR("'Kind' is required on Contact", Base::Create(Env["res.partner"], Env.Vals({{"name", "Ada"}, {"kind", FValue()}}))); // sale made it so
		FRecordset Ada = Base::Create(Env["res.partner"], Env.Vals({{"name", "Ada"}, {"email", "ada@example.com"}}));
		AdaId = Ada.Id();
		CHECK_EQ(Ada.Get(Contacts::Name), std::string_view("Ada"));
		CHECK_EQ(Ada.Get(Contacts::Kind), std::string_view("person")); // default from contacts
		CHECK_EQ(Ada.Get(Sale::CreditLimit), 100.0);                   // default from sale
		CHECK_EQ(std::string(Contacts::Greeting(Ada)), std::string("Hello Ada *member* [credit 100]"));
		CHECK_EQ(std::string(Base::DisplayName(Ada)), std::string("Ada"));

		Base::Create(Env["res.partner"], Env.Vals({{"name", "Bob"}, {"email", "bob@example.com"}, {"kind", "reseller"}}));
		CHECK(Base::Write(Ada, Env.Vals({{"credit_limit", 200.0}})));
		CHECK_EQ(Ada.Get(Sale::CreditLimit), 200.0);
		Ada.Set(Sale::CreditLimit, 250.0); // one field of one record, through the same write chain
		CHECK_EQ(Ada.Get(Sale::CreditLimit), 250.0);
		CHECK_EQ(Base::Search(Env["res.partner"], FDomain{{"name", ST_ILIKE, "b"}}).Num(), 1u);
		CHECK_EQ(Base::Search(Env["res.partner"], FDomain{{"credit_limit", ST_GE, 100.0}}).Num(), 2u);
		CHECK_EQ(Base::Search(Env["res.partner"], FDomain{{"kind", ST_EQ, "reseller"}}).Get(Contacts::Name), std::string_view("Bob"));
		CHECK_EQ(Base::Search(Env["res.partner"], FDomain{}).Sum(Sale::CreditLimit), 350.0);
		CHECK_ERROR("expects a number", Base::Write(Ada, Env.Vals({{"credit_limit", "lots"}})));

		// A second environment reads what the first one stored, once it is committed.
		Env.Commit();
		auto Other = Host::NewEnv();
		FRecordset Again = FEnv(Other.get())["res.partner"].Browse({AdaId});
		CHECK_EQ(Again.Get(Sale::CreditLimit), 250.0);
		CHECK_EQ(Again.Get(Contacts::Email), std::string_view("ada@example.com"));
	});

	Run("overriding write in one app affects every caller; events reach services", [&]
	{
		auto& Counter = Env.Service<Sale::FCounter>("sale.counter");
		int64_t Before = Counter.Changes;
		FRecordset Ada = Env["res.partner"].Browse({AdaId});
		Base::Write(Ada, Env.Vals({{"email", "ada@lovelace.org"}}));
		CHECK_EQ(Counter.Changes.load(), Before + 1);
		// A form being typed in is not a write: the app's own write, which counts, is not run for it.
		CHECK(Base::Onchange(Ada, Env.Vals({{"name", "Ada L."}}), "name").Has("credit_limit"));
		Base::Onchange(Env["res.partner"], Env.Vals({{"name", "Somebody"}}), "name");
		CHECK_EQ(Counter.Changes.load(), Before + 1);
		CHECK_EQ(Env.Setting("sale.default_credit").AsFloat(), 100.0);
	});

	Run("methods defined by one app use fields added by another", [&]
	{
		FRecordset Order = Base::Create(Env["sale.order"], Env.Vals({{"name", "S001"}, {"partner_id", FValue::Ref(AdaId)}, {"amount", 900.0}}));
		CHECK_EQ(Order.Get(Sale::State), std::string_view("draft"));
		CHECK_ERROR("over the customer's credit limit", Sale::Confirm(Order));
		Base::Write(Order, Env.Vals({{"amount", 200.0}}));
		CHECK(Sale::Confirm(Order));
		CHECK_EQ(Order.Get(Sale::State), std::string_view("sale"));
	});

	Run("a delegating model stores part of each record on its parent", [&]
	{
		Host::FFieldInfo Info = Host::Field("loyalty.card", "email");
		CHECK(Info.bFound && Info.bInherited);
		FRecordset Card = Base::Create(Env["loyalty.card"], Env.Vals({{"name", "Cy"}, {"email", "cy@example.com"}, {"points", 5}}));
		CHECK_EQ(Card.Get("points").AsInt(), int64_t(5));
		CHECK_EQ(Card.Get(Contacts::Name), std::string_view("Cy")); // read through the link
		st_id PartnerId = Card.Get("partner_id").AsInt();
		CHECK(PartnerId > 0);
		FRecordset Partner = Env["res.partner"].Browse({PartnerId});
		CHECK_EQ(Partner.Get(Contacts::Email), std::string_view("cy@example.com"));
		CHECK_EQ(Partner.Get(Sale::CreditLimit), 100.0); // the parent was created through its own chain

		Base::Write(Card, Env.Vals({{"name", "Cyrus"}, {"points", 9}})); // split between the two records
		CHECK_EQ(Partner.Get(Contacts::Name), std::string_view("Cyrus"));
		CHECK_EQ(Card.Get("points").AsInt(), int64_t(9));

		// Linking a card to an existing contact creates no new contact.
		uint32_t ContactsBefore = Base::Search(Env["res.partner"], FDomain{}).Num();
		FRecordset Card2 = Base::Create(Env["loyalty.card"], Env.Vals({{"partner_id", FValue::Ref(AdaId)}}));
		CHECK_EQ(Base::Search(Env["res.partner"], FDomain{}).Num(), ContactsBefore);
		CHECK_EQ(Card2.Get(Contacts::Name), std::string_view("Ada"));
		// The card is a different model: it does not take the contact's methods.
		CHECK_ERROR("has no method 'greeting'", Contacts::Greeting(Card2));
	});

	Run("methods can be called by name with untyped arguments", [&]
	{
		FRecordset Ada = Env["res.partner"].Browse({AdaId});
		CHECK_EQ(std::string(Ada.CallDynamic("greeting").AsStr()), std::string("Hello Ada *member* [credit 250]"));
		CHECK_ERROR("has no method 'no_such_method'", Ada.CallDynamic("no_such_method"));
		CHECK_ERROR("wrong number of arguments", Ada.CallDynamic("greeting", {FValue(1)}));
	});

	Run("one-to-many: an order lists its lines, found through the lines' link", [&]
	{
		FRecordset Lines = Env["sale.order.line"];
		FRecordset Order = Base::Create(Env["sale.order"], Env.Vals({{"name", "S100"}, {"partner_id", FValue::Ref(AdaId)}}));
		FRecordset Other = Base::Create(Env["sale.order"], Env.Vals({{"name", "S101"}, {"partner_id", FValue::Ref(AdaId)}}));
		CHECK_EQ(Order.Get(Sale::LineIds).Num(), 0u);
		CHECK_EQ(Sale::Total(Order), 0.0);

		FRecordset Pen = Base::Create(Lines, Env.Vals({{"name", "Pen"}, {"order_id", FValue::Ref(Order.Id())}, {"price", 2.5}}));
		FRecordset Ink = Base::Create(Lines, Env.Vals({{"name", "Ink"}, {"order_id", FValue::Ref(Order.Id())}, {"price", 10.0}}));
		FRecordset Pad = Base::Create(Lines, Env.Vals({{"name", "Pad"}, {"order_id", FValue::Ref(Other.Id())}, {"price", 4.0}}));
		CHECK_EQ(Order.Get(Sale::LineIds).Ids(), (std::vector<st_id>{Pen.Id(), Ink.Id()}));
		CHECK_EQ(Sale::Total(Order), 12.5); // a method in the app, summing a column of the related records
		CHECK_EQ(Order.Get("line_ids").Count(), 2u);
		CHECK_EQ(Ink.Related("order_id").Get(Contacts::Name), std::string_view("S100"));

		Base::Write(Order, Env.Vals({{"line_ids", FValue::Link(Pad)}})); // take a line from the other order
		CHECK_EQ(Sale::Total(Order), 16.5);
		CHECK_EQ(Other.Get(Sale::LineIds).Num(), 0u);
		CHECK_EQ(Pad.Get(Sale::OrderId), Order.Id());
		CHECK_ERROR("'Order' is required on Sales order line", Base::Write(Order, Env.Vals({{"line_ids", FValue::Unlink(Pad)}})));
		CHECK(Base::Unlink(Pen));
		CHECK_EQ(Order.Get(Sale::LineIds).Ids(), (std::vector<st_id>{Ink.Id(), Pad.Id()}));

		Env.Commit();
		auto Again = Host::NewEnv(); // another environment reads the same from storage
		FRecordset Stored = FEnv(Again.get())["sale.order"].Browse({Order.Id(), Other.Id()});
		CHECK_EQ(Stored[0].Get(Sale::LineIds).Num(), 2u);
		CHECK_EQ(Stored[1].Get(Sale::LineIds).Num(), 0u);
		CHECK_EQ(Sale::Total(Stored[0]), 14.0);
		CHECK_ERROR("expects a list of record ids", Base::Write(Order, Env.Vals({{"line_ids", 5}})));
	});

	Run("many-to-many: links live in a relation table and show from both sides", [&]
	{
		FRecordset Tags = Env["res.partner.tag"];
		FRecordset Vip = Base::Create(Tags, Env.Vals({{"name", "VIP"}}));
		FRecordset Late = Base::Create(Tags, Env.Vals({{"name", "Pays late"}}));
		FRecordset FreshTag = Base::Create(Tags, Env.Vals({{"name", "New"}}));
		FRecordset Ada = Env["res.partner"].Browse({AdaId});
		FRecordset Dee = Base::Create(Env["res.partner"], Env.Vals({{"name", "Dee"}, {"email", "dee@example.com"}, {"tag_ids", FValue::Ids({Vip.Id(), FreshTag.Id()})}}));
		CHECK_EQ(Dee.Get(Contacts::TagIds).Ids(), (std::vector<st_id>{Vip.Id(), FreshTag.Id()}));
		CHECK_EQ(Ada.Get(Contacts::TagIds).Num(), 0u);

		Base::Write(Ada, Env.Vals({{"tag_ids", FValue::Link(Vip)}}));
		Base::Write(Ada, Env.Vals({{"tag_ids", FValue::Link(Vip)}}));                         // linking twice changes nothing
		CHECK_EQ(Vip.Get(Contacts::PartnerIds).Ids(), (std::vector<st_id>{AdaId, Dee.Id()})); // seen from the tag
		CHECK_EQ(Late.Get(Contacts::PartnerIds).Num(), 0u);

		Base::Write(Late, Env.Vals({{"partner_ids", FValue::Ids({Dee.Id()})}})); // written from the other side
		CHECK_EQ(Dee.Get(Contacts::TagIds).Num(), 3u);
		Base::Write(Dee, Env.Vals({{"tag_ids", FValue::Unlink(FreshTag)}}));
		CHECK_EQ(Dee.Get(Contacts::TagIds).Ids(), (std::vector<st_id>{Vip.Id(), Late.Id()}));
		CHECK_EQ(FreshTag.Get(Contacts::PartnerIds).Num(), 0u);

		CHECK(Base::Unlink(Late)); // deleting a record removes its links
		CHECK_EQ(Dee.Get(Contacts::TagIds).Ids(), (std::vector<st_id>{Vip.Id()}));
		Base::Write(Dee, Env.Vals({{"tag_ids", FValue()}})); // null clears the list
		CHECK_EQ(Dee.Get(Contacts::TagIds).Num(), 0u);
		CHECK_EQ(Vip.Get(Contacts::PartnerIds).Ids(), (std::vector<st_id>{AdaId}));

		// A loyalty card stores its contact details on a contact, tags included.
		FRecordset Card = Base::Create(Env["loyalty.card"], Env.Vals({{"name", "Eve"}, {"email", "eve@example.com"}, {"tag_ids", FValue::Ids({FreshTag.Id()})}}));
		CHECK_EQ(Card.Get(Contacts::TagIds).Ids(), (std::vector<st_id>{FreshTag.Id()}));
		Base::Write(Card, Env.Vals({{"tag_ids", FValue::Link(Vip)}}));
		CHECK_EQ(Card.Related("partner_id").Get(Contacts::TagIds).Num(), 2u);
		CHECK_EQ(Vip.Get(Contacts::PartnerIds).Num(), 2u);

		Env.Commit();
		auto Again = Host::NewEnv();
		CHECK_EQ(FEnv(Again.get())["res.partner.tag"].Browse({Vip.Id()}).Get(Contacts::PartnerIds).Num(), 2u);
		Host::FFieldInfo Info = Host::Field("res.partner", "tag_ids");
		CHECK_EQ(Info.Type, std::string("many2many"));
		CHECK_EQ(Info.Comodel, std::string("res.partner.tag"));
		CHECK_EQ(Info.Relation, std::string("res_partner_res_partner_tag_rel"));
	});

	Run("search follows links: many2one, one-to-many, many-to-many and delegated fields", [&]
	{
		FRecordset Partners = Env["res.partner"], Orders = Env["sale.order"], Lines = Env["sale.order.line"], Cards = Env["loyalty.card"];
		FRecordset Gold = Base::Create(Env["res.partner.tag"], Env.Vals({{"name", "Gold"}}));
		FRecordset Fay = Base::Create(Partners, Env.Vals({{"name", "Fay"}, {"email", "fay@example.com"}, {"tag_ids", FValue::Ids({Gold.Id()})}}));
		FRecordset Gus = Base::Create(Partners, Env.Vals({{"name", "Gus"}, {"email", "gus@example.com"}}));
		FRecordset Big = Base::Create(Orders, Env.Vals({{"name", "Q-big"}, {"partner_id", FValue::Ref(Fay.Id())}}));
		FRecordset Small = Base::Create(Orders, Env.Vals({{"name", "Q-small"}, {"partner_id", FValue::Ref(Gus.Id())}}));
		Base::Create(Orders, Env.Vals({{"name", "Q-empty"}, {"partner_id", FValue::Ref(Gus.Id())}}));
		Base::Create(Lines, Env.Vals({{"name", "Desk"}, {"order_id", FValue::Ref(Big.Id())}, {"price", 400.0}}));
		Base::Create(Lines, Env.Vals({{"name", "Lamp"}, {"order_id", FValue::Ref(Big.Id())}, {"price", 30.0}}));
		Base::Create(Lines, Env.Vals({{"name", "Clip"}, {"order_id", FValue::Ref(Small.Id())}, {"price", 2.0}}));

		// Through a one-to-many: "has a line that...".
		CHECK_EQ(NamesOf(Base::Search(Orders, FDomain{{"name", ST_LIKE, "Q-"}, {"line_ids.price", ST_GT, 100.0}})), (FStrings{"Q-big"}));
		CHECK_EQ(NamesOf(Base::Search(Orders, FDomain{{"name", ST_LIKE, "Q-"}, {"line_ids.price", ST_LT, 50.0}})), (FStrings{"Q-big", "Q-small"}));
		CHECK_EQ(NamesOf(Base::Search(Orders, FDomain{{"name", ST_LIKE, "Q-"}, {"line_ids", ST_EQ, FValue()}})), (FStrings{"Q-empty"}));
		CHECK_EQ(NamesOf(Base::Search(Orders, FDomain{{"name", ST_LIKE, "Q-"}, {"line_ids", ST_NE, FValue()}})), (FStrings{"Q-big", "Q-small"}));
		// Through a many2one, and further.
		CHECK_EQ(NamesOf(Base::Search(Orders, FDomain{{"partner_id.name", ST_EQ, "Gus"}})), (FStrings{"Q-small", "Q-empty"}));
		CHECK_EQ(NamesOf(Base::Search(Orders, FDomain{{"partner_id.tag_ids.name", ST_EQ, "Gold"}})), (FStrings{"Q-big"}));
		CHECK_EQ(NamesOf(Base::Search(Lines, FDomain{{"order_id.partner_id.name", ST_EQ, "Fay"}})), (FStrings{"Desk", "Lamp"}));
		// Through a many-to-many.
		const std::vector<st_id> Both{Fay.Id(), Gus.Id()};
		const FValue Pair = FValue::Ids(Both); // a Value only points at its ids, so the list must outlive it
		CHECK_EQ(NamesOf(Base::Search(Partners, FDomain{{"tag_ids.name", ST_ILIKE, "gol"}})), (FStrings{"Fay"}));
		CHECK_EQ(NamesOf(Base::Search(Partners, FDomain{{"tag_ids", ST_IN, FValue::Ids({Gold.Id()})}})), (FStrings{"Fay"}));
		CHECK_EQ(NamesOf(Base::Search(Partners, FDomain{{"id", ST_IN, Pair}, {"tag_ids", ST_NOT_IN, FValue::Ids({Gold.Id()})}})), (FStrings{"Gus"}));
		CHECK_EQ(NamesOf(Base::Search(Partners, FDomain{{"id", ST_IN, Pair}, {"tag_ids", ST_EQ, FValue()}})), (FStrings{"Gus"}));
		// A card's name and email are kept on its contact; searching the card finds them there.
		FRecordset Card = Base::Create(Cards, Env.Vals({{"name", "Hal"}, {"email", "hal@example.com"}, {"points", 3}}));
		CHECK_EQ(Base::Search(Cards, FDomain{{"name", ST_EQ, "Hal"}}).Ids(), (std::vector<st_id>{Card.Id()}));
		CHECK_EQ(Base::Search(Cards, FDomain{{"email", ST_ILIKE, "HAL@"}, {"points", ST_EQ, 3}}).Ids(), (std::vector<st_id>{Card.Id()}));
		CHECK_EQ(Base::Search(Cards, FDomain{{"name", ST_EQ, "Nobody"}}).Num(), 0u);

		CHECK_ERROR("does not refer to other records", Base::Search(Orders, FDomain{{"name.first", ST_EQ, "x"}}));
		CHECK_ERROR("search it with =, !=, in or not in", Base::Search(Orders, FDomain{{"line_ids", ST_GT, 1}}));
		CHECK_ERROR("has no field 'nope'", Base::Search(Orders, FDomain{{"partner_id.nope", ST_EQ, 1}}));
	});

	Run("search: either-or and not, a chosen order, pages and counts", [&]
	{
		FRecordset Partners = Env["res.partner"], Orders = Env["sale.order"];
		FRecordset Ida = Base::Create(Partners, Env.Vals({{"name", "Ida"}, {"email", "ida@example.com"}}));
		FRecordset Jon = Base::Create(Partners, Env.Vals({{"name", "Jon"}, {"email", "jon@example.com"}}));
		const auto Order = [&](const char* Name, double Amount, const FRecordset& Customer)
		{
			Base::Create(Orders, Env.Vals({{"name", Name}, {"partner_id", FValue::Ref(Customer.Id())}, {"amount", Amount}}));
		};
		Order("S-c", 30.0, Ida);
		Order("S-a", 10.0, Jon);
		Order("S-d", 30.0, Ida);
		Order("S-b", 20.0, Jon);
		const FDomain Mine{{"name", ST_LIKE, "S-"}};
		const FDomain Cheap{{"amount", ST_LT, 15.0}}, Dear{{"amount", ST_GT, 25.0}};

		// Either-or, not, and the two mixed; without an order, records come by id.
		CHECK_EQ(NamesOf(Base::Search(Orders, Mine && (Cheap || Dear))), (FStrings{"S-c", "S-a", "S-d"}));
		CHECK_EQ(NamesOf(Base::Search(Orders, Mine && !Dear)), (FStrings{"S-a", "S-b"}));
		CHECK_EQ(NamesOf(Base::Search(Orders, Mine && !(Cheap || Dear))), (FStrings{"S-b"}));
		CHECK_EQ(NamesOf(Base::Search(Orders, FDomain::All({Mine, FDomain::Any({Cheap, Dear, FDomain{{"amount", ST_EQ, 20.0}}})}))), (FStrings{"S-c", "S-a", "S-d", "S-b"}));
		// Conditions on linked records combine the same way.
		CHECK_EQ(NamesOf(Base::Search(Orders, Mine && (FDomain{{"partner_id.name", ST_EQ, "Jon"}} || Dear))), (FStrings{"S-c", "S-a", "S-d", "S-b"}));
		CHECK_EQ(NamesOf(Base::Search(Orders, Mine && !FDomain{{"partner_id.name", ST_EQ, "Jon"}})), (FStrings{"S-c", "S-d"}));
		// The same, written as Odoo writes it: "or" stands before the two conditions it joins.
		CHECK_EQ(NamesOf(Base::Search(Orders, FDomain().Where("name", ST_LIKE, "S-").Operator(ST_OR).Where("amount", ST_LT, 15.0).Where("amount", ST_GT, 25.0))),
		         (FStrings{"S-c", "S-a", "S-d"}));
		CHECK_EQ(Base::Search(Orders, FDomain::Any({})).Num(), 0u);         // one of nothing: no record
		CHECK_EQ(Base::Search(Orders, Mine && FDomain::All({})).Num(), 4u); // all of nothing: every record
		CHECK_ERROR("incomplete", Base::Search(Orders, FDomain().Operator(ST_OR).Where("amount", ST_LT, 15.0)));
		{ // a long list of alternatives is fine however it is nested
			FDomain Many{{"amount", ST_EQ, -1.0}};
			for (int Index = 0; Index < 500; ++Index)
			{
				Many = Many || FDomain{{"amount", ST_EQ, Index % 2 ? 10.0 : -2.0}};
			}
			CHECK_EQ(NamesOf(Base::Search(Orders, Mine && Many)), (FStrings{"S-a"}));
		}

		// A chosen order; records that tie come by id.
		CHECK_EQ(NamesOf(Base::Search(Orders, FDomain(Mine).OrderBy("name"))), (FStrings{"S-a", "S-b", "S-c", "S-d"}));
		CHECK_EQ(NamesOf(Base::Search(Orders, FDomain(Mine).OrderBy("name", true))), (FStrings{"S-d", "S-c", "S-b", "S-a"}));
		CHECK_EQ(NamesOf(Base::Search(Orders, FDomain(Mine).OrderBy("amount desc"))), (FStrings{"S-c", "S-d", "S-b", "S-a"}));
		CHECK_EQ(NamesOf(Base::Search(Orders, FDomain(Mine).OrderBy("amount DESC, name desc"))), (FStrings{"S-d", "S-c", "S-b", "S-a"}));
		CHECK_EQ(NamesOf(Base::Search(Orders, FDomain(Mine).OrderBy("id desc"))), (FStrings{"S-b", "S-d", "S-a", "S-c"}));
		// Pages.
		CHECK_EQ(NamesOf(Base::Search(Orders, FDomain(Mine).OrderBy("name").Offset(1).Limit(2))), (FStrings{"S-b", "S-c"}));
		CHECK_EQ(NamesOf(Base::Search(Orders, FDomain(Mine).OrderBy("name").Offset(3).Limit(2))), (FStrings{"S-d"}));
		CHECK_EQ(NamesOf(Base::Search(Orders, FDomain(Mine).Offset(3))), (FStrings{"S-b"}));
		CHECK_EQ(Base::Search(Orders, FDomain(Mine).Offset(9)).Num(), 0u);
		// Counting does not fetch, and ignores the page asked for.
		CHECK_EQ(Base::SearchCount(Orders, Mine), 4);
		CHECK_EQ(Base::SearchCount(Orders, FDomain(Mine && Dear).Limit(1).Offset(1)), 2);
		CHECK_EQ(Base::SearchCount(Orders, Mine && FDomain{{"partner_id.name", ST_EQ, "Jon"}}), 2);

		CHECK_ERROR("has no field 'nope' to order by", Base::Search(Orders, FDomain(Mine).OrderBy("nope")));
		CHECK_ERROR("it lists records", Base::Search(Orders, FDomain(Mine).OrderBy("line_ids")));
		CHECK_ERROR("not supported yet", Base::Search(Orders, FDomain(Mine).OrderBy("partner_id")));
		CHECK_ERROR("not stored with the record", Base::Search(Orders, FDomain(Mine).OrderBy("partner_email")));
		CHECK_ERROR("is not understood", Base::Search(Orders, FDomain(Mine).OrderBy("name sideways")));
	});

	Run("delete rules: a customer with orders stays, lines go with their order, a card goes with its contact", [&]
	{
		FRecordset Partners = Env["res.partner"], Lines = Env["sale.order.line"];
		FRecordset Ivy = Base::Create(Partners, Env.Vals({{"name", "Ivy"}, {"email", "ivy@example.com"}}));
		FRecordset Order = Base::Create(Env["sale.order"], Env.Vals({{"name", "D-1"}, {"partner_id", FValue::Ref(Ivy.Id())}}));
		Base::Create(Lines, Env.Vals({{"name", "D-line 1"}, {"order_id", FValue::Ref(Order.Id())}}));
		Base::Create(Lines, Env.Vals({{"name", "D-line 2"}, {"order_id", FValue::Ref(Order.Id())}}));
		FRecordset Card = Base::Create(Env["loyalty.card"], Env.Vals({{"partner_id", FValue::Ref(Ivy.Id())}}));

		CHECK_ERROR("1 Sales order record still refers to it through 'Partner'", Base::Unlink(Ivy));
		CHECK_EQ(Base::Search(Partners, FDomain{{"name", ST_EQ, "Ivy"}}).Num(), 1u);
		CHECK(Base::Unlink(Order));
		CHECK_EQ(Base::Search(Lines, FDomain{{"name", ST_LIKE, "D-line"}}).Num(), 0u);
		CHECK(Base::Unlink(Ivy));
		CHECK_EQ(Base::Search(Env["loyalty.card"], FDomain{{"id", ST_EQ, Card.Id()}}).Num(), 0u);
		CHECK_ERROR("does not exist", Card.Get("points"));
	});

	Run("computed fields: worked out from other records, kept up to date, searchable when stored", [&]
	{
		FRecordset Partners = Env["res.partner"], Orders = Env["sale.order"], Lines = Env["sale.order.line"];
		FRecordset Lia = Base::Create(Partners, Env.Vals({{"name", "Lia"}, {"email", "lia@example.com"}}));
		FRecordset First = Base::Create(Orders, Env.Vals({{"name", "C-1"}, {"partner_id", FValue::Ref(Lia.Id())}}));
		FRecordset Second = Base::Create(Orders, Env.Vals({{"name", "C-2"}, {"partner_id", FValue::Ref(Lia.Id())}}));
		CHECK_EQ(First.Get(Sale::TotalAmount), 0.0);
		FRecordset Desk = Base::Create(Lines, Env.Vals({{"name", "Desk"}, {"order_id", FValue::Ref(First.Id())}, {"price", 300.0}}));
		FRecordset Lamp = Base::Create(Lines, Env.Vals({{"name", "Lamp"}, {"order_id", FValue::Ref(First.Id())}, {"price", 40.0}}));
		FRecordset Pen = Base::Create(Lines, Env.Vals({{"name", "Pen"}, {"order_id", FValue::Ref(Second.Id())}, {"price", 2.0}}));
		CHECK_EQ(First.Get(Sale::TotalAmount), 340.0);
		CHECK_EQ(Second.Get(Sale::TotalAmount), 2.0);
		Base::Write(Lamp, Env.Vals({{"price", 60.0}})); // a price changes
		CHECK_EQ(First.Get(Sale::TotalAmount), 360.0);
		Base::Write(Lamp, Env.Vals({{"order_id", FValue::Ref(Second.Id())}})); // a line moves: both orders change
		CHECK_EQ(First.Get(Sale::TotalAmount), 300.0);
		CHECK_EQ(Second.Get(Sale::TotalAmount), 62.0);
		CHECK(Base::Unlink(Pen)); // a line is deleted
		CHECK_EQ(Second.Get(Sale::TotalAmount), 60.0);
		Base::Write(First, Env.Vals({{"line_ids", FValue::Link(Lamp)}})); // the list is changed from the order's side
		CHECK_EQ(First.Get(Sale::TotalAmount), 360.0);
		CHECK_EQ(Second.Get(Sale::TotalAmount), 0.0);

		// A stored computed field is a column like any other: it can be searched.
		CHECK_EQ(NamesOf(Base::Search(Orders, FDomain{{"name", ST_LIKE, "C-"}, {"total_amount", ST_GT, 100.0}})), (FStrings{"C-1"}));
		CHECK(Host::Field("sale.order", "total_amount").bComputed && Host::Field("sale.order", "total_amount").bStored);
		CHECK_EQ(Host::Field("sale.order", "total_amount").Depends, std::string("line_ids.price"));

		// A customer's revenue: computed from a computed field, through a list.
		CHECK_EQ(Lia.Get(Sale::Revenue), 360.0);
		Base::Write(Desk, Env.Vals({{"price", 500.0}}));
		CHECK_EQ(Lia.Get(Sale::Revenue), 560.0);
		FRecordset Mo = Base::Create(Partners, Env.Vals({{"name", "Mo"}, {"email", "mo@example.com"}}));
		Base::Write(Second, Env.Vals({{"partner_id", FValue::Ref(Mo.Id())}, {"line_ids", FValue::Link(Lamp)}})); // an order, and a line with it, go to Mo
		CHECK_EQ(Lia.Get(Sale::Revenue), 500.0);
		CHECK_EQ(Mo.Get(Sale::Revenue), 60.0);
		CHECK_EQ(NamesOf(Base::Search(Partners, FDomain{{"revenue", ST_GE, 500.0}})), (FStrings{"Lia"}));

		// A related field reads through a link, and follows both the link and the value behind it.
		CHECK_EQ(First.Get(Sale::PartnerEmail), std::string_view("lia@example.com"));
		Base::Write(Lia, Env.Vals({{"email", "lia@new.example.com"}}));
		CHECK_EQ(First.Get(Sale::PartnerEmail), std::string_view("lia@new.example.com"));
		Base::Write(First, Env.Vals({{"partner_id", FValue::Ref(Mo.Id())}}));
		CHECK_EQ(First.Get(Sale::PartnerEmail), std::string_view("mo@example.com"));
		CHECK_EQ(Host::Field("sale.order", "partner_email").Type, std::string("char"));
		CHECK_ERROR("it is not stored (declare it with .stored() to search on it)", Base::Search(Orders, FDomain{{"partner_email", ST_EQ, "x"}}));
		CHECK_EQ(Lia.Get(Sale::Revenue), 0.0);
		CHECK_EQ(Mo.Get(Sale::Revenue), 560.0);

		// Nobody sets a computed value by hand.
		CHECK_ERROR("'Total Amount' on Sales order is worked out from other fields and cannot be set directly",
		            Base::Write(First, Env.Vals({{"total_amount", 1.0}})));
		CHECK_ERROR("cannot be set directly", First.Set(Sale::TotalAmount, 1.0));
		CHECK_ERROR("cannot be set directly",
		            Base::Create(Orders, Env.Vals({{"name", "C-3"}, {"partner_id", FValue::Ref(Mo.Id())}, {"total_amount", 5.0}})));

		// A card's label uses a field kept on its contact; it follows changes made on either record.
		FRecordset Card = Base::Create(Env["loyalty.card"], Env.Vals({{"name", "Nia"}, {"email", "nia@example.com"}, {"points", 7}}));
		CHECK_EQ(Card.Get("label").AsStr(), std::string_view("Nia (7)"));
		Base::Write(Card, Env.Vals({{"points", 8}}));
		CHECK_EQ(Card.Get("label").AsStr(), std::string_view("Nia (8)"));
		Base::Write(Card.Related("partner_id"), Env.Vals({{"name", "Nina"}}));
		CHECK_EQ(Card.Get("label").AsStr(), std::string_view("Nina (8)"));

		// What was stored is what another environment reads, with nothing left to work out.
		Env.Commit();
		auto OtherHandle = Host::NewEnv();
		FEnv Other(OtherHandle.get());
		CHECK_EQ(Other["sale.order"].Browse({Second.Id()}).Get(Sale::TotalAmount), 60.0);
		CHECK_EQ(Other["res.partner"].Browse({Mo.Id()}).Get(Sale::Revenue), 560.0);
		CHECK_EQ(Other["loyalty.card"].Browse({Card.Id()}).Get("label").AsStr(), std::string_view("Nina (8)"));
		CHECK_EQ(Base::Search(Other["loyalty.card"], FDomain{{"label", ST_EQ, "Nina (8)"}}).Ids(), (std::vector<st_id>{Card.Id()}));
	});

	Run("transactions: changes are private until commit, and can be undone", [&]
	{
		Env.Commit();
		FRecordset Partners = Env["res.partner"];
		FRecordset Ada = Partners.Browse({AdaId});
		const uint32_t Before = Base::Search(Partners, FDomain{}).Num();
		FRecordset Jo = Base::Create(Partners, Env.Vals({{"name", "Jo"}, {"email", "jo@example.com"}}));
		Base::Write(Ada, Env.Vals({{"credit_limit", 999.0}}));
		CHECK_EQ(Ada.Get(Sale::CreditLimit), 999.0);
		if (!Postgres.empty())
		{ // the in-memory storage can undo, but does not hide unfinished work from others
			auto OtherHandle = Host::NewEnv();
			FEnv Other(OtherHandle.get());
			CHECK_EQ(Base::Search(Other["res.partner"], FDomain{{"name", ST_EQ, "Jo"}}).Num(), 0u);
			CHECK_EQ(Other["res.partner"].Browse({AdaId}).Get(Sale::CreditLimit), 250.0);
		}
		Env.Rollback();
		CHECK_EQ(Base::Search(Partners, FDomain{}).Num(), Before);
		CHECK_EQ(Ada.Get(Sale::CreditLimit), 250.0); // what the environment remembered was undone too
		CHECK_ERROR("does not exist", Jo.Get(Contacts::Name));

		// One step of a transaction can be all-or-nothing on its own.
		FRecordset Kit = Base::Create(Partners, Env.Vals({{"name", "Kit"}, {"email", "kit@example.com"}}));
		CHECK_ERROR("boom", Env.Atomic([&]
		{
			Base::Write(Kit, Env.Vals({{"name", "Kitty"}}));
			Base::Create(Partners, Env.Vals({{"name", "Lost"}, {"email", "lost@example.com"}}));
			throw FError("boom");
		}));
		CHECK_EQ(Kit.Get(Contacts::Name), std::string_view("Kit"));
		CHECK_EQ(Base::Search(Partners, FDomain{{"name", ST_EQ, "Lost"}}).Num(), 0u);
		Env.Atomic([&]
		{ Base::Write(Kit, Env.Vals({{"name", "Kim"}})); });
		CHECK_EQ(Kit.Get(Contacts::Name), std::string_view("Kim"));

		{ // an environment that closes without committing leaves nothing behind
			auto ThirdHandle = Host::NewEnv();
			FEnv Tmp(ThirdHandle.get());
			Base::Create(Tmp["res.partner"], Tmp.Vals({{"name", "Ghost"}, {"email", "ghost@example.com"}}));
		}
		Env.Commit();
		auto OtherHandle = Host::NewEnv();
		FRecordset Seen = FEnv(OtherHandle.get())["res.partner"];
		CHECK_EQ(Base::Search(Seen, FDomain{{"name", ST_EQ, "Kim"}}).Num(), 1u);
		CHECK_EQ(Base::Search(Seen, FDomain{{"name", ST_EQ, "Ghost"}}).Num(), 0u);
		CHECK_EQ(Base::Search(Seen, FDomain{}).Num(), Before + 1);
	});

	Run("threads: each works in its own environment, on its own connection", [&]
	{
		Env.Commit();
		const int Threads = 8, Each = 25;
		std::atomic<int> Failures{0};
		std::mutex Mu;
		std::string FirstError;
		std::vector<std::thread> Workers;
		for (int ThreadIndex = 0; ThreadIndex < Threads; ++ThreadIndex)
		{
			Workers.emplace_back([&, ThreadIndex]
			{
				try
				{
					auto Handle = Host::NewEnv();
					FEnv Mine(Handle.get());
					const std::string TagName = "Team " + std::to_string(ThreadIndex), Name = "Worker-" + std::to_string(ThreadIndex);
					FRecordset Tag = Base::Create(Mine["res.partner.tag"], Mine.Vals({{"name", TagName}}));
					for (int Index = 0; Index < Each; ++Index)
					{
						FRecordset Record = Base::Create(Mine["res.partner"], Mine.Vals({{"name", Name}, {"email", "w@example.com"}, {"tag_ids", FValue::Link(Tag)}}));
						if (Record.Get(Sale::CreditLimit) != 100.0)
						{
							++Failures;
						}
						if (Index % 5 == 4)
						{
							Mine.Commit(); // several transactions per thread
						}
					}
					if (Base::Search(Mine["res.partner"], FDomain{{"tag_ids.name", ST_EQ, TagName}}).Num() != uint32_t(Each))
					{
						++Failures;
					}
					if (Tag.Get(Contacts::PartnerIds).Num() != uint32_t(Each))
					{
						++Failures;
					}
					// Work that is rolled back in one thread does not disturb the others.
					Base::Create(Mine["res.partner"], Mine.Vals({{"name", "Worker-undone"}, {"email", "w@example.com"}}));
					Mine.Rollback();
				}
				catch (const std::exception& Ex)
				{
					++Failures;
					std::lock_guard<std::mutex> Lock(Mu);
					if (FirstError.empty())
					{
						FirstError = Ex.what();
					}
				}
			});
		}
		for (std::thread& Worker : Workers)
		{
			Worker.join();
		}
		if (!FirstError.empty())
		{
			std::cout << "    thread: " << FirstError << "\n";
		}
		CHECK_EQ(Failures.load(), 0);
		CHECK_EQ(Base::Search(Env["res.partner"], FDomain{{"name", ST_LIKE, "Worker-"}}).Num(), uint32_t(Threads * Each));
		CHECK_EQ(Base::Search(Env["res.partner.tag"], FDomain{{"name", ST_LIKE, "Team "}}).Num(), uint32_t(Threads));
	});

	Run("removing an app removes its behaviour and keeps the data", [&]
	{
		Env.Commit();
		std::string Err;
		CHECK(!Host::Uninstall("contacts", Err));
		CHECK(Err.find("still needed by") != std::string::npos);
		Err.clear();
		CHECK(Host::Uninstall("sale", Err));
		CHECK_EQ(Host::Installed(), (FStrings{"base", "contacts", "loyalty"}));
		auto Handle = Host::NewEnv();
		FRecordset Partners = FEnv(Handle.get())["res.partner"];
		CHECK_EQ(std::string(Contacts::Greeting(Partners.Browse({AdaId}))), std::string("Hello Ada *member*"));
		CHECK_ERROR("no model 'sale.order'", FEnv(Handle.get())["sale.order"]);
		FRecordset Bob = Base::Search(Partners, FDomain{{"name", ST_EQ, "Bob"}});
		CHECK(Base::Unlink(Bob));
		CHECK_EQ(Base::Search(Partners, FDomain{{"name", ST_EQ, "Bob"}}).Num(), 0u);
		if (!Postgres.empty())
		{
			// Ada's orders are still stored, though no installed app knows them. The database
			// itself still guards them, and the refused delete takes her loyalty card with it nowhere.
			FRecordset Cards = FEnv(Handle.get())["loyalty.card"];
			const uint32_t CardsBefore = Base::Search(Cards, FDomain{}).Num();
			CHECK_ERROR("database error while deleting records", Base::Unlink(Partners.Browse({AdaId})));
			CHECK_EQ(Base::Search(Cards, FDomain{}).Num(), CardsBefore);
			CHECK_EQ(Partners.Browse({AdaId}).Get(Contacts::Name), std::string_view("Ada"));
		}
		FEnv(Handle.get()).Commit();
		auto Again = Host::NewEnv();
		CHECK_EQ(Base::Search(FEnv(Again.get())["res.partner"], FDomain{{"name", ST_EQ, "Bob"}}).Num(), 0u);
	});
}

// ---- the remote interface (JSON over HTTP) ------------------------------------------

using FJsonDoc = nlohmann::json;

struct FRemote
{
	int Status;
	FJsonDoc Body;
	std::string Error() const
	{
		return Body.is_object() && Body.contains("error") ? Body["error"].value("message", std::string()) : std::string();
	}
};
static FJsonDoc J(const char* Text)
{
	return FJsonDoc::parse(Text);
}
static FJsonDoc IdList(std::initializer_list<st_id> Ids)
{
	FJsonDoc Out = FJsonDoc::array();
	for (st_id Id : Ids)
	{
		Out.push_back(Id);
	}
	return Out;
}
// The value of a cookie an answer sets; empty when it sets none of that name.
static std::string CookieSet(const Server::FReply& Reply, const std::string& Name)
{
	for (const auto& [Key, Value] : Reply.Headers)
	{
		if (Key == "Set-Cookie" && Value.rfind(Name + "=", 0) == 0)
		{
			return Value.substr(Name.size() + 1, Value.find(';') - Name.size() - 1);
		}
	}
	return {};
}
// Logs in and gives the headers a request of that user carries. Empty when the login is refused.
static Server::FHeaders LogIn(const std::string& Login, const std::string& Password)
{
	const Server::FReply Reply = Server::Handle("POST", "/api/session/login", FJsonDoc{{"login", Login}, {"password", Password}}.dump());
	const std::string Token = CookieSet(Reply, "session_id");
	return Token.empty() ? Server::FHeaders{} : Server::FHeaders{{"Cookie", "session_id=" + Token}};
}
// The tests' own requests are the administrator's, logged in once per database: the system
// gives admin a password of the tests' and takes the "must change it" mark off.
static const char* AdminPassword = "the tests' own admin password";
static Server::FHeaders GAdmin;
static Server::FReply Asked(const std::string& Method, const std::string& Path, const std::string& Body)
{
	Server::FReply Reply = Server::Handle(Method, Path, Body, GAdmin);
	if (Reply.Status == 401 && Reply.Body.find("login_required") != std::string::npos)
	{ // a new database since the last request: log in again
		{
			auto Handle = Host::NewEnv();
			FEnv Env(Handle.get());
			Base::Write(Env.Ref("base.user_admin"), Env.Vals({{"password", AdminPassword}, {"must_change_password", false}}));
			Env.Commit();
		}
		GAdmin = LogIn("admin", AdminPassword);
		Reply = Server::Handle(Method, Path, Body, GAdmin);
	}
	return Reply;
}
// The headers of the administrator's session, for requests sent over the network.
static Server::FHeaders AdminHeaders(const Server::FHeaders& More = {})
{
	Asked("GET", "/api", "");
	Server::FHeaders All = GAdmin;
	All.insert(All.end(), More.begin(), More.end());
	return All;
}
// A request answered in this process, without the network.
static FRemote Remote(const char* Method, const std::string& Path, const FJsonDoc& Body = nullptr)
{
	const Server::FReply Reply = Asked(Method, Path, Body.is_null() ? std::string() : Body.dump());
	return FRemote{Reply.Status, Reply.Body.empty() ? FJsonDoc() : FJsonDoc::parse(Reply.Body)};
}
static FRemote Post(const std::string& Path, const FJsonDoc& Body = FJsonDoc::object())
{
	return Remote("POST", Path, Body);
}
static FRemote Get(const std::string& Path)
{
	return Remote("GET", Path);
}
static bool Has(const std::string& Text, const char* Part)
{
	return Text.find(Part) != std::string::npos;
}

// The request must be refused with this status and a message containing `Part`.
#define REFUSED(Path, Body, Code, Part) Refused(__LINE__, Path, Body, Code, Part)
static void Refused(int Line, const std::string& Path, const char* Body, int Code, const char* Part)
{
	const Server::FReply Reply = Asked("POST", Path, Body);
	const FRemote Remote{Reply.Status, FJsonDoc::parse(Reply.Body)};
	++GChecks;
	if (Remote.Status != Code || !Has(Remote.Error(), Part))
	{
		Fail(__FILE__, Line, std::string(Body) + " answered " + std::to_string(Remote.Status) + ": " + Remote.Error());
	}
}

static void RemoteTests(const std::string& Postgres)
{
	const std::string Notes = "/api/models/t.note";
	auto Storage = [&](const char* Name)
	{ return Postgres.empty() ? std::string("memory") : FreshSchema(Postgres, Name); };
	auto Note = [&](const FJsonDoc& Values)
	{ return Post(Notes + "/create", FJsonDoc{{"values", Values}}).Body["id"].get<st_id>(); };
	auto AllIds = [&]
	{ return Post(Notes + "/search", J(R"({"limit": 0})")).Body["ids"]; };

	Run("remote: the server describes its apps, models, fields and methods", [&]
	{
		CHECK(Fresh({"tremote"}));
		FRemote Info = Get("/api");
		CHECK_EQ(Info.Status, 200);
		CHECK(Info.Body["installed"] == J(R"(["base", "tremote"])"));
		CHECK_EQ(Info.Body["interface"].get<int>(), 13);
		bool bInstalled = false;
		const FRemote Apps = Get("/api/apps");
		for (const FJsonDoc& Item : Apps.Body)
		{
			if (Item["name"] == "tremote")
			{
				bInstalled = Item["installed"].get<bool>();
			}
		}
		CHECK(bInstalled);
		FRemote Models = Get("/api/models");
		CHECK(std::find(Models.Body.begin(), Models.Body.end(), J(R"({"model": "t.note", "description": "Note", "order": "id", "abstract": false, "transient": false})")) != Models.Body.end());

		FRemote Described = Get(Notes);
		CHECK_EQ(Described.Status, 200);
		FStrings Names;
		FJsonDoc ByName = FJsonDoc::object();
		for (const FJsonDoc& Item : Described.Body["fields"])
		{
			Names.push_back(Item["name"]);
			ByName[Names.back()] = Item;
		}
		CHECK_EQ(Names, (FStrings{"name", "points", "ratio", "done", "parent_id", "child_ids", "create_date", "write_date", "create_uid", "write_uid"})); // in the order they were declared
		CHECK(ByName["create_uid"]["model"] == "res.users" && ByName["create_uid"]["readonly"] == true && ByName["write_uid"]["on_delete"] == "set null");
		CHECK(ByName["name"]["type"] == "char" && ByName["name"]["required"] == true);
		CHECK(ByName["points"]["type"] == "integer" && ByName["points"]["default"] == 0);
		CHECK(ByName["parent_id"]["model"] == "t.note" && ByName["parent_id"]["on_delete"] == "set null");
		CHECK(ByName["child_ids"]["type"] == "one2many" && ByName["child_ids"]["inverse"] == "parent_id");
		FJsonDoc Methods = FJsonDoc::object();
		for (const FJsonDoc& Item : Described.Body["methods"])
		{
			Methods[Item["name"].get<std::string>()] = Item;
		}
		CHECK(Methods["t_add"]["args"] == J(R"(["integer"])") && Methods["t_add"]["returns"] == "integer" && Methods["t_add"]["remote"] == true);
		CHECK(Methods["create"]["args"] == J(R"(["values"])") && Methods["create"]["returns"] == "records" && Methods["create"]["apps"] == J(R"(["base"])"));
		CHECK(Methods["search"]["args"] == J(R"(["conditions"])"));
		CHECK(Methods["_t_secret"]["remote"] == false); // an app's own helper
		CHECK(Methods["t_merge"]["remote"] == false);   // takes records, which cannot come from outside

		FRemote Missing = Get("/api/models/t.nothing");
		CHECK_EQ(Missing.Status, 404);
		CHECK(Has(Missing.Error(), "there is no model 't.nothing'"));
		CHECK_EQ(Get("/elsewhere").Status, 404);
		CHECK_EQ(Post("/api/models").Status, 405);
		CHECK_EQ(Get(Notes + "/search").Status, 405);
		CHECK_EQ(Post(Notes + "/explode").Status, 404);
	});

	Run("remote: create, read, search, write and unlink, each request its own transaction", [&]
	{
		CHECK(Fresh({"tremote"}));
		FRemote Made = Post(Notes + "/create", J(R"({"values": {"name": "first", "points": 3, "ratio": 0.5, "done": true}})"));
		CHECK_EQ(Made.Status, 200);
		const st_id First = Made.Body["id"].get<st_id>();
		CHECK(First > 0);
		{ // it was committed: another environment finds it
			auto Handle = Host::NewEnv();
			FEnv Env(Handle.get());
			CHECK_EQ(Base::Search(Env["t.note"], FDomain{{"name", ST_EQ, "first"}}).Ids(), (std::vector<st_id>{First}));
		}
		const st_id Second = Note({{"name", "second"}, {"parent_id", First}});

		FRemote Read = Post(Notes + "/read", FJsonDoc{{"ids", IdList({First, Second})}});
		CHECK_EQ(Read.Status, 200);
		FJsonDoc Item = Read.Body["records"][0], Entry = Read.Body["records"][1];
		CHECK(Item["id"] == First && Item["name"] == "first" && Item["points"] == 3 && Item["ratio"] == 0.5 && Item["done"] == true);
		CHECK(Item["parent_id"].is_null());
		CHECK(Item["child_ids"] == IdList({Second}));
		CHECK(Entry["parent_id"] == (FJsonDoc{{"id", First}, {"name", "first"}})); // a link comes with the name to show
		CHECK(Entry["points"] == 0);                                               // the default
		CHECK(Entry["ratio"].is_null() && Entry["child_ids"] == FJsonDoc::array());

		FRemote Found = Post(Notes + "/search", J(R"({"domain": [["points", ">", 2]], "fields": ["name"]})"));
		CHECK(Found.Body["ids"] == IdList({First}) && Found.Body["more"] == false);
		CHECK(Found.Body["records"] == FJsonDoc::array({FJsonDoc{{"id", First}, {"name", "first"}}}));
		CHECK(Post(Notes + "/search", J(R"({"domain": [["parent_id.name", "=", "first"]]})")).Body["ids"] == IdList({Second}));
		CHECK(Post(Notes + "/search", J(R"({"domain": [["child_ids", "=", null]]})")).Body["ids"] == IdList({Second}));

		// Pages: results come in id order, and "more" says whether to ask again.
		FRemote Page = Post(Notes + "/search", FJsonDoc{{"domain", FJsonDoc::array({FJsonDoc::array({"id", "in", IdList({First, Second})})})}, {"limit", 1}});
		CHECK(Page.Body["ids"] == IdList({First}) && Page.Body["more"] == true);
		Page = Post(Notes + "/search", FJsonDoc{{"domain", FJsonDoc::array({FJsonDoc::array({"id", ">", First})})}, {"limit", 1}});
		CHECK(Page.Body["ids"] == IdList({Second}) && Page.Body["more"] == false);
		// "|", "&" and "!" stand before what they apply to; "order" and "offset" choose the page; count only counts.
		const st_id Third = Note({{"name", "third"}, {"points", 7}});
		CHECK(Post(Notes + "/search", J(R"({"domain": ["|", ["points", ">", 5], ["name", "=", "second"]]})")).Body["ids"] == IdList({Second, Third}));
		CHECK(Post(Notes + "/search", J(R"({"domain": ["!", ["points", ">", 2]]})")).Body["ids"] == IdList({Second}));
		CHECK(Post(Notes + "/search", J(R"({"domain": ["&", "!", ["name", "=", "first"], "|", ["points", "=", 3], ["points", "=", 0]]})")).Body["ids"] == IdList({Second}));
		CHECK(Post(Notes + "/search", J(R"({"order": "points desc, name"})")).Body["ids"] == IdList({Third, First, Second}));
		Page = Post(Notes + "/search", J(R"({"order": "name", "offset": 1, "limit": 1})"));
		CHECK(Page.Body["ids"] == IdList({Second}) && Page.Body["more"] == true);
		Page = Post(Notes + "/search", J(R"({"order": "name", "offset": 2, "limit": 1})"));
		CHECK(Page.Body["ids"] == IdList({Third}) && Page.Body["more"] == false);
		CHECK(Post(Notes + "/count", J(R"({"domain": [["points", ">", 2]]})")).Body["count"] == 2);
		CHECK(Post(Notes + "/count", J("{}")).Body["count"] == 3);
		Refused(__LINE__, Notes + "/search", R"({"domain": ["|", ["points", ">", 5]]})", 400, "incomplete");
		Refused(__LINE__, Notes + "/search", R"({"domain": ["or", ["points", ">", 5], ["points", "<", 1]]})", 400, "only \"|\" (or)");
		Refused(__LINE__, Notes + "/search", R"({"order": "name sideways"})", 400, "is not understood");
		Refused(__LINE__, Notes + "/search", R"({"offset": -1})", 400, "\"offset\" is a whole number");
		CHECK(Post(Notes + "/unlink", FJsonDoc{{"ids", IdList({Third})}}).Body["ok"] == true);

		CHECK(Post(Notes + "/write", FJsonDoc{{"ids", IdList({First})}, {"values", {{"points", 10}, {"name", "renamed"}}}}).Body["ok"] == true);
		Read = Post(Notes + "/read", FJsonDoc{{"ids", IdList({First})}, {"fields", {"name", "points"}}});
		CHECK(Read.Body["records"] == FJsonDoc::array({FJsonDoc{{"id", First}, {"name", "renamed"}, {"points", 10}}}));

		// Lists of records: remove some, add some, or replace the list.
		auto ParentOfSecond = [&]
		{ return Post(Notes + "/read", FJsonDoc{{"ids", IdList({Second})}, {"fields", {"parent_id"}}}).Body["records"][0]["parent_id"]; };
		CHECK(Post(Notes + "/write", FJsonDoc{{"ids", IdList({First})}, {"values", {{"child_ids", {{"remove", IdList({Second})}}}}}}).Status == 200);
		CHECK(ParentOfSecond().is_null());
		CHECK(Post(Notes + "/write", FJsonDoc{{"ids", IdList({First})}, {"values", {{"child_ids", {{"add", IdList({Second})}}}}}}).Status == 200);
		CHECK(ParentOfSecond()["id"] == First);
		CHECK(Post(Notes + "/write", FJsonDoc{{"ids", IdList({First})}, {"values", {{"child_ids", FJsonDoc::array()}}}}).Status == 200);
		CHECK(ParentOfSecond().is_null());

		CHECK(Post(Notes + "/unlink", FJsonDoc{{"ids", IdList({Second})}}).Body["ok"] == true);
		FRemote Gone = Post(Notes + "/read", FJsonDoc{{"ids", IdList({Second})}});
		CHECK_EQ(Gone.Status, 422);
		CHECK(Has(Gone.Error(), "does not exist"));
		CHECK(AllIds() == IdList({First}));
	});

	Run("remote: a request that fails leaves nothing behind", [&]
	{
		CHECK(Fresh({"tremote"}));
		const st_id Keep = Note({{"name", "keep"}});
		FRemote Spoiled = Post(Notes + "/call/t_spoil", FJsonDoc{{"ids", IdList({Keep})}}); // changes the name, then fails
		CHECK_EQ(Spoiled.Status, 422);
		CHECK(Has(Spoiled.Error(), "spoiled on purpose"));
		CHECK(Post(Notes + "/read", FJsonDoc{{"ids", IdList({Keep})}, {"fields", {"name"}}}).Body["records"][0]["name"] == "keep");
		CHECK_EQ(Post(Notes + "/create", J(R"({"values": {"points": 1}})")).Status, 422); // a note needs a name
		CHECK(AllIds() == IdList({Keep}));
	});

	Run("remote: a method that fails with a bug says so on its way through the plain-C interface", [&]
	{
		CHECK(Fresh({"tremote"}));
		auto Handle = Host::NewEnv();
		const FEnv Env(Handle.get());
		const FRecordset Record = Base::Create(Env["t.note"], Env.Vals({{"name", "n"}}));
		bool bFault = false, bRefusal = false;
		try
		{
			RemoteKeys::Break(Record);
		}
		catch (const FFault& Fault)
		{
			bFault = Has(Fault.what(), "out of range");
		}
		try
		{
			RemoteKeys::Spoil(Record);
		}
		catch (const FFault&)
		{
		}
		catch (const FError& Refusal)
		{
			bRefusal = Has(Refusal.what(), "spoiled on purpose");
		}
		CHECK(bFault && bRefusal);
		Env.Rollback();
	});

	Run("remote: what a client sends is checked before it reaches a model", [&]
	{
		CHECK(Fresh({"tremote"}));
		const std::string Create = Notes + "/create", Search = Notes + "/search", Call = Notes + "/call/";
		REFUSED(Create, R"({"values": {"name": 5}})", 400, "field 't.note.name' expects text");
		REFUSED(Create, R"({"values": {"name": "n", "points": "many"}})", 400, "field 't.note.points' expects a whole number");
		REFUSED(Create, R"({"values": {"name": "n", "points": 1.5}})", 400, "expects a whole number");
		REFUSED(Create, R"({"values": {"name": "n", "ratio": "x"}})", 400, "expects a number");
		REFUSED(Create, R"({"values": {"name": "n", "done": 1}})", 400, "expects true or false");
		REFUSED(Create, R"({"values": {"name": "n", "parent_id": "x"}})", 400, "expects a record id");
		REFUSED(Create, R"({"values": {"name": "n", "child_ids": 5}})", 400, "expects a list of record ids");
		REFUSED(Create, R"({"values": {"name": "n", "nope": 1}})", 400, "model 't.note' has no field 'nope'");
		REFUSED(Create, R"({"vals": {"name": "n"}})", 400, "'vals' is not understood by create");
		REFUSED(Create, R"({})", 400, "\"values\" is missing");
		REFUSED(Create, R"([1])", 400, "must be a JSON object");
		REFUSED(Create, R"({"values": )", 400, "not valid JSON");
		REFUSED(Search, R"({"domain": [["points", "~", 1]]})", 400, "is not a search operator");
		REFUSED(Search, R"({"domain": [["nope", "=", 1]]})", 400, "has no field 'nope'");
		REFUSED(Search, R"({"domain": [["name.length", "=", 1]]})", 400, "does not lead to other records");
		REFUSED(Search, R"({"domain": [["points", "=", "x"]]})", 422, "expects a whole number");
		REFUSED(Search, R"({"domain": "all"})", 400, "search conditions are a list");
		REFUSED(Search, R"({"domain": [["points", ">"]]})", 400, "a search condition is [field, operator, value]");
		REFUSED(Search, R"({"limit": -1})", 400, "\"limit\" is a whole number");
		REFUSED(Search, R"({"fields": ["nope"]})", 400, "has no field 'nope'");
		REFUSED(Notes + "/read", R"({})", 400, "\"ids\" is missing");
		REFUSED(Notes + "/read", R"({"ids": [0]})", 400, "\"ids\" is a list of record ids");
		REFUSED(Call + "t_add", R"({"ids": [1]})", 400, "method 't_add' takes 1 argument");
		REFUSED(Call + "t_add", R"({"ids": [1], "args": ["x"]})", 400, "argument 1 of 't_add' expects a whole number");
		REFUSED(Call + "t_rename", R"({"ids": [1], "args": [7]})", 400, "expects text");
		REFUSED(Call + "_t_secret", R"({})", 403, "internal to its app");
		REFUSED(Call + "t_merge", R"({"args": [[1]]})", 400, "takes records as an argument");
		REFUSED(Call + "nothing", R"({})", 404, "model 't.note' has no method 'nothing'");
		CHECK(AllIds() == FJsonDoc::array());
	});

	Run("remote: methods are called by name, with arguments of the right type", [&]
	{
		CHECK(Fresh({"tremote"}));
		const st_id NoteA = Note({{"name", "a"}, {"points", 1}}), NoteB = Note({{"name", "b"}, {"points", 2}});
		auto Call = [&](const char* Method, const FJsonDoc& Args, const FJsonDoc& Ids = FJsonDoc::array())
		{
			return Post(Notes + "/call/" + Method, FJsonDoc{{"ids", Ids}, {"args", Args}});
		};
		CHECK(Call("t_add", J("[5]"), IdList({NoteA, NoteB})).Body["result"] == 13); // 6 + 7
		CHECK(Post(Notes + "/read", FJsonDoc{{"ids", IdList({NoteA, NoteB})}, {"fields", {"points"}}}).Body["records"] ==
		      FJsonDoc::array({FJsonDoc{{"id", NoteA}, {"points", 6}}, FJsonDoc{{"id", NoteB}, {"points", 7}}}));
		CHECK(Call("t_rename", J(R"(["new"])"), IdList({NoteA})).Body["result"] == true);
		CHECK(Call("display_name", J("[]"), IdList({NoteA})).Body["result"] == "new");
		CHECK(Call("t_scale", J("[2.5]")).Body["result"] == 5.0);
		CHECK(Call("t_scale", J("[2]")).Body["result"] == 4.0); // a whole number is a number
		CHECK(Call("t_echo", J(R"(["hi"])")).Body["result"] == "hi");
		CHECK(Call("t_echo", J("[7]")).Body["result"] == 7);
		CHECK(Call("t_echo", J("[1.5]")).Body["result"] == 1.5);
		CHECK(Call("t_echo", J("[true]")).Body["result"] == true);
		CHECK(Call("t_echo", J("[null]")).Body["result"].is_null());
		CHECK(Call("t_echo", J("[[1, 2]]")).Body["result"] == J("[1, 2]"));
		CHECK(Call("t_find", J(R"([[["points", ">", 6]]])")).Body["result"] == IdList({NoteB}));
		CHECK(Call("search", J("[[]]")).Body["result"] == IdList({NoteA, NoteB}));
		const FJsonDoc Made = Call("t_make", J(R"([{"name": "made", "parent_id": 1}])")).Body["result"];
		CHECK(Made.is_array() && Made.size() == 1);
		CHECK(AllIds().size() == 3);
	});

	Run("remote: the sample apps work the same from outside", [&]
	{
		CHECK(Start(Storage("remote")));
		CHECK(Install({"sale", "loyalty"}));
		const std::string Partners = "/api/models/res.partner", Orders = "/api/models/sale.order", Lines = "/api/models/sale.order.line";
		auto Make = [&](const std::string& Model, const FJsonDoc& Values)
		{ return Post(Model + "/create", FJsonDoc{{"values", Values}}).Body["id"].get<st_id>(); };
		const st_id Ada = Make(Partners, {{"name", "Ada"}, {"email", "ada@example.com"}, {"credit_limit", 400}});
		const st_id Order = Make(Orders, {{"name", "R-1"}, {"partner_id", Ada}, {"amount", 50}});
		const st_id Desk = Make(Lines, {{"name", "Desk"}, {"order_id", Order}, {"price", 300.0}});
		const st_id Lamp = Make(Lines, {{"name", "Lamp"}, {"order_id", Order}, {"price", 40}});

		FJsonDoc Got = Post(Orders + "/read", FJsonDoc{{"ids", IdList({Order})}}).Body["records"][0];
		CHECK(Got["partner_id"] == (FJsonDoc{{"id", Ada}, {"name", "Ada"}}));
		CHECK(Got["line_ids"] == IdList({Desk, Lamp}));
		CHECK(Got["total_amount"] == 340.0);              // worked out from the lines
		CHECK(Got["partner_email"] == "ada@example.com"); // read through the link
		CHECK(Got["state"] == "draft");

		CHECK(Post(Orders + "/call/confirm", FJsonDoc{{"ids", IdList({Order})}}).Body["result"] == true);
		CHECK(Post(Orders + "/call/total", FJsonDoc{{"ids", IdList({Order})}}).Body["result"] == 340.0);
		const st_id Big = Make(Orders, {{"name", "R-2"}, {"partner_id", Ada}, {"amount", 500}});
		FRemote Over = Post(Orders + "/call/confirm", FJsonDoc{{"ids", IdList({Big})}});
		CHECK_EQ(Over.Status, 422);
		CHECK(Has(Over.Error(), "over the customer's credit limit"));
		// What an order is worth is its lines as well: one whose lines alone pass the limit is refused too.
		const st_id Lined = Post(Orders + "/create", FJsonDoc{{"values", {{"name", "R-3"}, {"partner_id", Ada}, {"line_ids", J(R"([[0, 0, {"name": "Sofa", "price": 390}], [0, 0, {"name": "Rug", "price": 20}]])")}}}}).Body["id"].get<st_id>();
		Over = Post(Orders + "/call/confirm", FJsonDoc{{"ids", IdList({Lined})}});
		CHECK(Over.Status == 422 && Has(Over.Error(), "order R-3 is over the customer's credit limit"));
		CHECK(Post(Orders + "/unlink", FJsonDoc{{"ids", IdList({Lined})}}).Status == 200);
		Got = Post(Orders + "/search", FJsonDoc{{"domain", FJsonDoc::array({FJsonDoc::array({"partner_id", "=", Ada})})}, {"fields", {"state"}}}).Body["records"];
		CHECK(Got == FJsonDoc::array({FJsonDoc{{"id", Order}, {"state", "sale"}}, FJsonDoc{{"id", Big}, {"state", "draft"}}}));
		CHECK(Post(Partners + "/call/greeting", FJsonDoc{{"ids", IdList({Ada})}}).Body["result"] == "Hello Ada *member* [credit 400]"); // three apps, one method

		// A form that is still being filled in saves nothing and uses nothing up: the next record gets the next
		// id, the next order the next number, and what an app does when a record is saved has not happened.
		const st_id Before = Make(Partners, {{"name", "Before"}, {"email", "b@example.com"}});
		for (int Turn = 0; Turn < 5; ++Turn)
		{
			CHECK(Post(Partners + "/onchange", FJsonDoc{{"values", {{"name", "Typing"}}}, {"field", "name"}}).Status == 200);
			CHECK(Post(Partners + "/onchange", FJsonDoc{{"id", Ada}, {"values", {{"name", "Ada L."}}}, {"field", "name"}}).Status == 200);
		}
		CHECK_EQ(Make(Partners, {{"name", "After"}, {"email", "a@example.com"}}), Before + 1);
		const st_id First = Make(Orders, {{"partner_id", Ada}});
		const FRemote Typed = Post(Orders + "/onchange", FJsonDoc{{"values", {{"name", "New"}, {"partner_id", Ada}}}, {"field", "partner_id"}});
		CHECK(Typed.Status == 200 && Typed.Body["value"]["partner_email"] == "ada@example.com" && !Typed.Body["value"].contains("name"));
		const st_id Second = Make(Orders, {{"partner_id", Ada}});
		CHECK_EQ(Second, First + 1);
		Got = Post(Orders + "/read", FJsonDoc{{"ids", IdList({First, Second})}, {"fields", {"name"}}}).Body["records"];
		CHECK(Got[0]["name"] == "S00001" && Got[1]["name"] == "S00002");
		CHECK(Post(Partners + "/read", FJsonDoc{{"ids", IdList({Ada})}, {"fields", {"name"}}}).Body["records"][0]["name"] == "Ada");

		CHECK(Post(Orders + "/search", J(R"({"domain": [["line_ids.price", ">", 100]]})")).Body["ids"] == IdList({Order}));
		CHECK(Post(Partners + "/search", J(R"({"domain": [["revenue", ">=", 340]]})")).Body["ids"] == IdList({Ada}));
		FRemote Set = Post(Orders + "/write", FJsonDoc{{"ids", IdList({Order})}, {"values", {{"total_amount", 1}}}});
		CHECK_EQ(Set.Status, 422);
		CHECK(Has(Set.Error(), "cannot be set directly"));
		FRemote Choice = Post(Orders + "/write", FJsonDoc{{"ids", IdList({Order})}, {"values", {{"state", "nope"}}}});
		CHECK_EQ(Choice.Status, 422);
		CHECK(Has(Choice.Error(), "does not have the choice 'nope'"));
		CHECK_EQ(Post(Partners + "/unlink", FJsonDoc{{"ids", IdList({Ada})}}).Status, 422); // she has orders
		CHECK(Post(Partners + "/search", J(R"({"domain": [["name", "=", "Ada"]]})")).Body["ids"] == IdList({Ada}));

		const FRemote Described = Get(Orders);
		FJsonDoc Fields = FJsonDoc::object();
		for (const FJsonDoc& Item : Described.Body["fields"])
		{
			Fields[Item["name"].get<std::string>()] = Item;
		}
		CHECK(Fields["total_amount"]["computed"] == true && Fields["total_amount"]["stored"] == true && Fields["total_amount"]["readonly"] == true);
		CHECK(Fields["total_amount"]["depends"] == J(R"(["line_ids.price"])"));
		CHECK(Fields["partner_email"]["related"] == "partner_id.email" && Fields["partner_email"]["searchable"] == false);
		CHECK(Fields["state"]["selection"] == J(R"([{"value": "draft", "label": "Draft"}, {"value": "sale", "label": "Confirmed"}])"));
		CHECK(Fields["partner_id"]["on_delete"] == "restrict" && Fields["partner_id"]["model"] == "res.partner");

		const st_id Card = Make("/api/models/loyalty.card", {{"name", "Nia"}, {"points", 7}, {"email", "nia@example.com"}});
		Got = Post("/api/models/loyalty.card/read", FJsonDoc{{"ids", IdList({Card})}, {"fields", {"label", "name", "partner_id"}}}).Body["records"][0];
		CHECK(Got["label"] == "Nia (7)" && Got["name"] == "Nia" && Got["partner_id"]["name"] == "Nia");
	});

	Run("remote: JSON-RPC 2.0, one call or a batch in one request", [&]
	{
		CHECK(Fresh({"tremote"}));
		auto Rpc = [&](const FJsonDoc& Body)
		{ return Remote("POST", "/api/rpc", Body); };
		FRemote One = Rpc(J(R"({"jsonrpc": "2.0", "id": 1, "method": "t.note.create", "params": {"values": {"name": "a", "points": 1}}})"));
		CHECK_EQ(One.Status, 200);
		CHECK(One.Body["jsonrpc"] == "2.0" && One.Body["id"] == 1 && !One.Body.contains("error"));
		const st_id Created = One.Body["result"]["id"].get<st_id>();

		FJsonDoc Calls = J(R"([
            {"jsonrpc": "2.0", "id": "x", "method": "t.note.create", "params": {"values": {"name": "b"}}},
            {"jsonrpc": "2.0", "id": 2, "method": "t.note.create", "params": {"values": {"points": 5}}},
            {"jsonrpc": "2.0", "method": "t.note.create", "params": {"values": {"name": "quiet"}}},
            {"jsonrpc": "2.0", "id": 3, "method": "t.note.search", "params": {"fields": ["name"]}},
            {"jsonrpc": "2.0", "id": 4, "method": "t.nothing.read", "params": {"ids": [1]}},
            {"jsonrpc": "2.0", "id": 5, "method": "t.note.t_add", "params": {"ids": [1], "args": ["x"]}},
            {"id": 6, "method": "t.note.search"},
            7,
            {"jsonrpc": "2.0", "id": 8, "method": "t.note.t_add", "params": {"ids": [1], "args": [4]}},
            {"jsonrpc": "2.0", "id": 9, "method": "models"},
            {"jsonrpc": "2.0", "id": 10, "method": "t.note.search", "params": [1]}
        ])");
		Calls[5]["params"]["ids"] = IdList({Created});
		Calls[8]["params"]["ids"] = IdList({Created});
		FRemote Batch = Rpc(Calls);
		CHECK_EQ(Batch.Status, 200);
		CHECK(Batch.Body.is_array() && Batch.Body.size() == 10); // the call without an id gets no answer
		const FJsonDoc& Item = Batch.Body;
		CHECK(Item[0]["id"] == "x" && Item[0]["result"]["id"].is_number());
		CHECK(Item[1]["id"] == 2 && Item[1]["error"]["code"] == -32000 && !Item[1].contains("result")); // refused by the model; the rest goes on
		FStrings Names;
		for (const FJsonDoc& Rec : Item[2]["result"]["records"])
		{
			Names.push_back(Rec["name"]);
		}
		CHECK_EQ(Names, (FStrings{"a", "b", "quiet"})); // calls run in the order given, each kept as it finishes
		CHECK(Item[3]["id"] == 4 && Item[3]["error"]["code"] == -32601);
		CHECK(Item[4]["id"] == 5 && Item[4]["error"]["code"] == -32602);
		CHECK(Item[5]["id"] == 6 && Item[5]["error"]["code"] == -32600);
		CHECK(Item[6]["id"].is_null() && Item[6]["error"]["code"] == -32600);
		CHECK(Item[7]["id"] == 8 && Item[7]["result"]["result"] == 5);
		CHECK(Item[8]["result"].is_array());
		CHECK(Item[9]["error"]["code"] == -32602);

		const Server::FReply Quiet = Asked("POST", "/api/rpc", R"({"jsonrpc": "2.0", "method": "t.note.search"})");
		CHECK_EQ(Quiet.Status, 204);
		CHECK(Quiet.Body.empty());
		CHECK(FJsonDoc::parse(Asked("POST", "/api/rpc", "{oops").Body)["error"]["code"] == -32700);
		CHECK(Rpc(J("[]")).Body["error"]["code"] == -32600);
		CHECK(Rpc(J(R"({"jsonrpc": "2.0", "id": 1, "method": "model", "params": {"model": "t.note"}})")).Body["result"]["model"] == "t.note");
		CHECK(Rpc(J(R"({"jsonrpc": "2.0", "id": 1, "method": "nothing"})")).Body["error"]["code"] == -32601);
	});

	Run("remote: an all-or-nothing batch is one transaction", [&]
	{
		CHECK(Fresh({"tremote"}));
		auto Atomic = [&](const FJsonDoc& Body)
		{ return Remote("POST", "/api/rpc/atomic", Body); };
		FRemote Bad = Atomic(J(R"([
            {"jsonrpc": "2.0", "id": 1, "method": "t.note.create", "params": {"values": {"name": "a"}}},
            {"jsonrpc": "2.0", "id": 2, "method": "t.note.create", "params": {"values": {"points": 5}}},
            {"jsonrpc": "2.0", "id": 3, "method": "t.note.create", "params": {"values": {"name": "c"}}}
        ])"));
		CHECK(Bad.Body[0]["error"]["code"] == -32002 && Has(Bad.Body[0]["error"]["message"], "not kept: call 2"));
		CHECK(Bad.Body[1]["error"]["code"] == -32000);
		CHECK(Bad.Body[2]["error"]["code"] == -32002 && Has(Bad.Body[2]["error"]["message"], "not run: call 2"));
		CHECK(AllIds() == FJsonDoc::array());

		FRemote Good = Atomic(J(R"([
            {"jsonrpc": "2.0", "id": 1, "method": "t.note.create", "params": {"values": {"name": "a", "points": 1}}},
            {"jsonrpc": "2.0", "id": 2, "method": "t.note.create", "params": {"values": {"name": "b", "points": 2}}},
            {"jsonrpc": "2.0", "id": 3, "method": "t.note.search", "params": {"domain": [["points", ">", 0]], "fields": ["name"]}}
        ])"));
		CHECK(Good.Body[0]["result"]["id"].is_number() && Good.Body[1]["result"]["id"].is_number());
		CHECK(Good.Body[2]["result"]["ids"].size() == 2); // a later call sees what the earlier ones did
		CHECK(AllIds().size() == 2);
	});

	Run("remote: over HTTP, only this computer and its own pages may ask", [&]
	{
		CHECK(Fresh({"tremote"}));
		std::string Err;
		{
			Server::FServer Elsewhere;
			CHECK(!Elsewhere.Start("0.0.0.0", 0, Err)); // anyone on the network could reach it
			CHECK(Has(Err, "no encrypted connections"));
		}
		Server::FServer Server;
		CHECK(Server.Start("127.0.0.1", 0, Err));
		const int Port = Server.Port();
		CHECK(Port > 0);
		auto Ask = [&](const char* Method, const std::string& Path, const std::string& Body = "", const Server::FHeaders& Headers = {},
		               const std::string& Type = "application/json")
		{
			return Server::Request("127.0.0.1", Port, Method, Path, Body, AdminHeaders(Headers), Type);
		};
		const std::string Create = Notes + "/create", One = R"({"values": {"name": "over the wire"}})";

		Server::FReply Info = Ask("GET", "/api");
		CHECK_EQ(Info.Status, 200);
		CHECK(FJsonDoc::parse(Info.Body)["name"] == "strata");
		CHECK_EQ(Ask("POST", Create, One).Status, 200);
		CHECK_EQ(Ask("GET", "/favicon.ico").Status, 404);
		CHECK(FJsonDoc::parse(Ask("GET", "/favicon.ico").Body)["error"]["message"].is_string());

		// What a page of another website can make a browser send is refused.
		CHECK_EQ(Ask("POST", Create, One, {}, "text/plain").Status, 415);
		CHECK_EQ(Ask("POST", Create, One, {{"Origin", "http://evil.example"}}).Status, 403);
		CHECK_EQ(Ask("POST", Create, One, {{"Origin", "http://localhost.evil.example"}}).Status, 403);
		CHECK_EQ(Ask("GET", "/api", "", {{"Host", "evil.example"}}).Status, 403);
		// A page served from this computer (the web client while it is being developed) may ask.
		Server::FReply Local = Ask("GET", "/api", "", {{"Origin", "http://localhost:5173"}});
		CHECK_EQ(Local.Status, 200);
		CHECK_EQ(Local.Header("Access-Control-Allow-Origin"), std::string("http://localhost:5173"));
		Server::FReply Pre = Ask("OPTIONS", Create, "", {{"Origin", "http://localhost:5173"}, {"Access-Control-Request-Method", "POST"}});
		CHECK_EQ(Pre.Status, 204);
		CHECK(Has(Pre.Header("Access-Control-Allow-Methods"), "POST"));
		CHECK(AllIds().size() == 1);

		// A batch is one request on the wire.
		Server::FReply Batch = Ask("POST", "/api/rpc", R"([{"jsonrpc": "2.0", "id": 1, "method": "t.note.create", "params": {"values": {"name": "x"}}},
                                                         {"jsonrpc": "2.0", "id": 2, "method": "t.note.create", "params": {"values": {"name": "y"}}}])");
		CHECK_EQ(Batch.Status, 200);
		CHECK(FJsonDoc::parse(Batch.Body).size() == 2);

		// Many requests at once: each has its own environment, connection and transaction.
		std::atomic<int> Ok{0};
		std::vector<std::thread> Threads;
		for (int ThreadIndex = 0; ThreadIndex < 8; ++ThreadIndex)
		{
			Threads.emplace_back([&]
			{
				for (int Index = 0; Index < 20; ++Index)
				{
					if (Server::Request("127.0.0.1", Port, "POST", Create, One, GAdmin).Status == 200)
					{
						++Ok;
					}
				}
			});
		}
		for (auto& Worker : Threads)
		{
			Worker.join();
		}
		CHECK_EQ(Ok.load(), 160);
		CHECK(AllIds().size() == 163);

		Server.Stop();
		CHECK_EQ(Ask("GET", "/api").Status, 0); // nobody is listening any more
	});
}

// Records and the list of installed apps survive closing and reopening a database.
// The columns of a table as PostgreSQL itself has them, by name, in storage written the way
// FreshSchema writes it; empty for any other storage. This is the table, not what Strata says of it.
static FStrings StoredColumns(const std::string& Storage, const std::string& Table)
{
	FStrings Out;
#ifdef STRATA_HAVE_POSTGRES
	const size_t Close = Storage.find("]:");
	if (Storage.rfind("postgres[", 0) != 0 || Close == std::string::npos)
	{
		return Out;
	}
	const std::string Schema = Storage.substr(9, Close - 9), Conninfo = Storage.substr(Close + 2);
	PGconn* Connection = PQconnectdb(Conninfo.c_str());
	if (PQstatus(Connection) == CONNECTION_OK)
	{
		const char* Params[] = {Schema.c_str(), Table.c_str()};
		PGresult* Result = PQexecParams(Connection, "SELECT column_name FROM information_schema.columns WHERE table_schema = $1 AND table_name = $2 ORDER BY column_name", 2,
		                                nullptr, Params, nullptr, nullptr, 0);
		for (int Row = 0; PQresultStatus(Result) == PGRES_TUPLES_OK && Row < PQntuples(Result); ++Row)
		{
			Out.emplace_back(PQgetvalue(Result, Row, 0));
		}
		PQclear(Result);
	}
	PQfinish(Connection);
#endif
	return Out;
}

static void RelationColumnTests(const std::string& Postgres)
{
	Run("a many2many names its relation table's columns as Odoo's column1 and column2 do", [&]
	{
		const std::string Storage = Postgres.empty() ? std::string("memory") : FreshSchema(Postgres, "columns");
		CHECK(Start(Storage));
		CHECK(Install({"tcols"}));
		const Host::FFieldInfo Members = Host::Field("t.club", "member_ids"), Clubs = Host::Field("t.person", "club_ids");
		CHECK(Members.Relation == "t_club_person_rel" && Members.Column1 == "cid" && Members.Column2 == "pid");
		CHECK(Clubs.Relation == "t_club_person_rel" && Clubs.Column1 == "pid" && Clubs.Column2 == "cid"); // the same table, seen from the other side
		CHECK(Host::Field("t.person", "mentor_ids").Column1 == "pupil" && Host::Field("t.person", "mentor_ids").Column2 == "mentor");
		if (!Postgres.empty())
		{ // what PostgreSQL holds: only the columns named, never the made-up ones
			CHECK_EQ(StoredColumns(Storage, "t_club_person_rel"), (FStrings{"cid", "pid"}));
			CHECK_EQ(StoredColumns(Storage, "t_person_mentor_rel"), (FStrings{"mentor", "pupil"}));
		}
		st_id AdaId = 0, BobId = 0, ChessId = 0;
		{
			auto Handle = Host::NewEnv();
			FEnv Env(Handle.get());
			const FRecordset People = Env["t.person"], Groups = Env["t.club"];
			const FRecordset Ada = Base::Create(People, Env.Vals({{"name", "Ada"}})), Bob = Base::Create(People, Env.Vals({{"name", "Bob"}}));
			const FRecordset Chess = Base::Create(Groups, Env.Vals({{"name", "Chess"}, {"member_ids", FValue::Ids({Ada.Id(), Bob.Id()})}}));
			const FRecordset Go = Base::Create(Groups, Env.Vals({{"name", "Go"}}));
			Base::Write(Bob, Env.Vals({{"club_ids", FValue::Link(Go)}, {"mentor_ids", FValue::Link(Ada)}}));
			AdaId = Ada.Id(), BobId = Bob.Id(), ChessId = Chess.Id();
			Env.Commit();
		}
		{
			auto Handle = Host::NewEnv(); // a new cache: what follows is read from storage
			FEnv Env(Handle.get());
			const FRecordset People = Env["t.person"], Groups = Env["t.club"];
			const FRecordset Ada = People.Browse({AdaId}), Bob = People.Browse({BobId});
			CHECK_EQ(NamesOf(Ada.Related("club_ids")), (FStrings{"Chess"}));
			CHECK_EQ(NamesOf(Bob.Related("club_ids").Sorted("name")), (FStrings{"Chess", "Go"}));
			CHECK_EQ(NamesOf(Groups.Browse({ChessId}).Related("member_ids").Sorted("name")), (FStrings{"Ada", "Bob"}));
			CHECK_EQ(NamesOf(Bob.Related("mentor_ids")), (FStrings{"Ada"}));
			CHECK_EQ(NamesOf(Ada.Related("pupil_ids")), (FStrings{"Bob"}));
			CHECK(Ada.Related("mentor_ids").IsEmpty() && Bob.Related("pupil_ids").IsEmpty()); // a link to itself keeps its direction
			CHECK_EQ(NamesOf(Base::Search(People, FDomain{{"club_ids.name", ST_EQ, "Go"}})), (FStrings{"Bob"}));
			CHECK_EQ(NamesOf(Base::Search(Groups, FDomain{{"member_ids.name", ST_EQ, "Ada"}})), (FStrings{"Chess"}));
			CHECK_EQ(NamesOf(Base::Search(People, FDomain{{"mentor_ids.name", ST_EQ, "Ada"}})), (FStrings{"Bob"}));
			CHECK_EQ(NamesOf(Base::Search(People, FDomain{{"pupil_ids.name", ST_EQ, "Ada"}})), (FStrings{}));
			CHECK(Base::Unlink(Groups.Browse({ChessId}))); // its rows in the relation table go with it
			Env.Commit();
		}
		{
			auto Handle = Host::NewEnv();
			FEnv Env(Handle.get());
			CHECK(Env["t.person"].Browse({AdaId}).Related("club_ids").IsEmpty());
			CHECK_EQ(NamesOf(Env["t.person"].Browse({BobId}).Related("club_ids")), (FStrings{"Go"}));
		}

		std::string Why;
		CHECK(Start("memory"));
		CHECK(!Install({"tcolsbad1"}, &Why) && Has(Why, "two different ones"));
		CHECK(!Install({"tcolsbad2"}, &Why) && Has(Why, "both of its columns"));
		CHECK(!Install({"tcolsbad3"}, &Why) && Has(Why, "but not as its two sides"));
		CHECK(!Install({"tcolsbad4"}, &Why) && Has(Why, "but not as its two sides") && Has(Why, "from 't.tag' to 't.club'")); // mirrored columns, wrong models
		CHECK(!Install({"tcolsbad5"}, &Why) && Has(Why, "but not the table"));
		CHECK(!Install({"tcolsbad6"}, &Why) && Has(Why, "which only a many2many has"));
		CHECK_EQ(Host::Installed(), (FStrings{"base"}));
	});

	Run("a relation table kept from an app that left is not taken over under other column names", [&]
	{
		const std::string Storage = Postgres.empty() ? std::string("memory") : FreshSchema(Postgres, "relreuse");
		CHECK(Start(Storage));
		CHECK(Install({"trelx"}));
		st_id AId = 0;
		{
			auto Handle = Host::NewEnv();
			FEnv Env(Handle.get());
			const FRecordset B = Base::Create(Env["t.rb"], Env.Vals({{"name", "B"}}));
			AId = Base::Create(Env["t.ra"], Env.Vals({{"name", "A"}, {"rb_ids", FValue::Link(B)}})).Id();
			Env.Commit();
		}
		std::string Why;
		CHECK(Host::Uninstall("trelx", Why)); // its tables stay, the link in t_any_rel too
		CHECK(!Install({"trely"}, &Why) && Has(Why, "'t_any_rel'") && Has(Why, "(x1, x2)") && Has(Why, "(y1, y2)"));
		CHECK_EQ(Host::Installed(), (FStrings{"base"}));
		CHECK(Install({"trelx"})); // the app that made the table takes it back, with its link
		{
			auto Handle = Host::NewEnv();
			FEnv Env(Handle.get());
			CHECK_EQ(NamesOf(Env["t.ra"].Browse({AId}).Related("rb_ids")), (FStrings{"B"}));
		}
	});
}

// ---- users, roles and what roles may do -----------------------------------------

// An app whose name is kept for external ids made outside apps (__export__, __import__): never mounted.
STRATA_STATIC_APP(AppTunder, "__tunder", "1.0", "")
{
}

static void UserTests(const std::string& Postgres)
{
	const auto Storage = [&](const char* Name)
	{ return Postgres.empty() ? std::string("memory") : FreshSchema(Postgres, Name); };

	Run("base has the system user (id 1, cannot log in) and admin/admin, who must change the password", [&]
	{
		const std::string Where = Storage("users");
		CHECK(Start(Where));
		auto Handle = Host::NewEnv();
		FEnv Env(Handle.get());
		const FRecordset Root = Env.Ref("base.user_root"), Admin = Env.Ref("base.user_admin");
		CHECK_EQ(Root.Id(), st_id(1));
		CHECK_EQ(Admin.Id(), st_id(2));
		CHECK_EQ(std::string(Root.Get("login").AsStr()), std::string("__system__"));
		CHECK(!Root.Get("active").AsBool() && Root.Get("password").AsStr().empty());              // archived and without a password
		CHECK(Base::Search(Env["res.users"], FDomain{{"login", ST_EQ, "__system__"}}).IsEmpty()); // archived: not found by a plain search
		CHECK_EQ(std::string(Admin.Get("login").AsStr()), std::string("admin"));
		CHECK_EQ(std::string(Admin.Get("name").AsStr()), std::string("Administrator")); // kept on the user's contact
		CHECK(Admin.Get("must_change_password").AsBool());
		const std::string Kept(Admin.Get("password").AsStr());
		bool bReplace = false;
		CHECK(Kept.rfind("$argon2id$", 0) == 0); // never the password itself
		CHECK(Core::Crypto::CheckPassword("admin", Kept, bReplace) && !bReplace);
		CHECK(!Core::Crypto::CheckPassword("Admin", Kept, bReplace));
		CHECK_EQ(Admin.Related("group_ids").Ids(), (std::vector<st_id>{Env.Ref("base.group_partner_manager").Id(), Env.Ref("base.group_system").Id()}));
		CHECK_EQ(Admin.Get("partner_id").AsInt(), static_cast<int64_t>(Env.Ref("base.partner_admin").Id()));
		CHECK_EQ(Env.Ref("base.partner_admin").Related("user_ids").Ids(), (std::vector<st_id>{2}));
		CHECK_EQ(Admin.Get("company_id").AsInt(), static_cast<int64_t>(Env.Ref("base.main_company").Id()));
		CHECK_EQ(Admin.Related("company_ids").Ids(), (std::vector<st_id>{Env.Ref("base.main_company").Id()}));
		CHECK(!Env.Ref("base.partner_root").Get("active").AsBool());

		// Roles built on roles: Settings on Access Rights, which is built on Contact Creation and Internal User.
		CHECK_EQ(Env.Ref("base.group_system").Related("implied_ids").Ids(), (std::vector<st_id>{Env.Ref("base.group_erp_manager").Id()}));
		CHECK_EQ(Env.Ref("base.group_erp_manager").Related("implied_ids").Ids(), (std::vector<st_id>{Env.Ref("base.group_user").Id(), Env.Ref("base.group_partner_manager").Id()}));
		CHECK_EQ(Env.Ref("base.group_user").Related("implied_by_ids").Ids(), (std::vector<st_id>{Env.Ref("base.group_partner_manager").Id(), Env.Ref("base.group_erp_manager").Id()}));
		const FRecordset Rows = Base::Search(Env["ir.model.access"], FDomain{});
		CHECK_EQ(Rows.Num(), 23u);
		CHECK_EQ(Base::Search(Env["ir.model.access"], FDomain{{"mode", ST_NE, "allow"}}).Num(), 0u);
		const FRecordset Managers = Env.Ref("base.access_res_users_group_erp_manager");
		CHECK(Managers.Get("perm_unlink").AsBool() && Managers.Get("group_id").AsInt() == static_cast<int64_t>(Env.Ref("base.group_erp_manager").Id()));
		CHECK_EQ(Managers.Get("model_id").AsInt(), static_cast<int64_t>(Env.Ref("base.model_res_users").Id()));
		CHECK(!Env.Ref("base.access_res_users_group_user").Get("perm_write").AsBool());
		CHECK(Base::Search(Env["ir.model.access"], FDomain{{"model_id.model", ST_EQ, "res.users.apikeys"}}).IsEmpty());
		CHECK(Base::Search(Env["ir.model.access"], FDomain{{"model_id.model", ST_EQ, "res.users.session"}}).IsEmpty());

		// A password is kept as its hash whoever writes it; the system user is never given one.
		const FRecordset Bea = Base::Create(Env["res.users"], Env.Vals({{"name", "Bea"}, {"login", "bea"}, {"password", "bea's secret"}}));
		const std::string BeaKept(Bea.Get("password").AsStr());
		CHECK(BeaKept.rfind("$argon2id$", 0) == 0 && Core::Crypto::CheckPassword("bea's secret", BeaKept, bReplace));
		Base::Write(Bea, Env.Vals({{"password", "another one"}}));
		CHECK(Core::Crypto::CheckPassword("another one", std::string(Bea.Get("password").AsStr()), bReplace));
		CHECK(!Core::Crypto::CheckPassword("bea's secret", std::string(Bea.Get("password").AsStr()), bReplace));
		Base::Write(Bea, Env.Vals({{"password", ""}}));
		CHECK(Bea.Get("password").IsNull()); // no password: no login
		CHECK_ERROR("the system user (base.user_root) never logs in", Base::Write(Root, Env.Vals({{"password", "x"}})));
		CHECK_ERROR("never logs in", Base::Write(Root | Admin, Env.Vals({{"password", "x"}})));
		CHECK(Root.Get("password").AsStr().empty());

		// Logins are unique.
		CHECK_ERROR("two users with the same login", Env.Atomic([&]
		{ Base::Create(Env["res.users"], Env.Vals({{"name", "Other"}, {"login", "admin"}})); }));

		if (!Postgres.empty())
		{ // Odoo 19's tables and columns, for the importer
			const FStrings Users = StoredColumns(Where, "res_users");
			for (const char* Column : {"partner_id", "login", "password", "active", "company_id", "share", "must_change_password", "create_uid", "write_uid"})
			{
				CHECK(std::find(Users.begin(), Users.end(), Column) != Users.end());
			}
			CHECK_EQ(StoredColumns(Where, "res_groups_users_rel"), (FStrings{"gid", "uid"}));
			CHECK_EQ(StoredColumns(Where, "res_groups_implied_rel"), (FStrings{"gid", "hid"}));
			CHECK_EQ(StoredColumns(Where, "res_company_users_rel"), (FStrings{"cid", "user_id"}));
			CHECK_EQ(StoredColumns(Where, "rule_group_rel"), (FStrings{"group_id", "rule_group_id"}));
			CHECK_EQ(StoredColumns(Where, "rule_group_forbid_rel"), (FStrings{"group_id", "rule_group_id"}));
			CHECK_EQ(StoredColumns(Where, "rule_group_remove_rel"), (FStrings{"group_id", "rule_group_id"}));
			const FStrings Access = StoredColumns(Where, "ir_model_access");
			CHECK(std::find(Access.begin(), Access.end(), "mode") != Access.end() && std::find(Access.begin(), Access.end(), "perm_unlink") != Access.end());
			const FStrings Keys = StoredColumns(Where, "res_users_apikeys");
			CHECK(std::find(Keys.begin(), Keys.end(), "index") != Keys.end() && std::find(Keys.begin(), Keys.end(), "key") != Keys.end());
		}
	});

	Run("an upgrade keeps the administrator's password and puts base's roles back as its files say", [&]
	{
		CHECK(Start(Storage("usersup")));
		std::string Changed;
		{
			auto Handle = Host::NewEnv();
			FEnv Env(Handle.get());
			Base::Write(Env.Ref("base.user_admin"), Env.Vals({{"password", "a longer secret"}, {"must_change_password", false}}));
			Changed = Env.Ref("base.user_admin").Get("password").AsStr();
			Base::Write(Env.Ref("base.group_user"), Env.Vals({{"name", "Renamed"}}));
			Env.Commit();
		}
		std::string Err;
		CHECK(Host::Upgrade({"base"}, Err));
		auto Handle = Host::NewEnv();
		FEnv Env(Handle.get());
		CHECK_EQ(std::string(Env.Ref("base.user_admin").Get("password").AsStr()), Changed); // made in code: an upgrade leaves it alone
		CHECK(!Env.Ref("base.user_admin").Get("must_change_password").AsBool());
		CHECK_EQ(std::string(Env.Ref("base.group_user").Get("name").AsStr()), std::string("Internal User")); // from base's file: follows it
		CHECK_EQ(Base::Search(Env["res.users"], FDomain{}.WithArchived()).Num(), 2u);                        // no second system user
	});

	Run("create_uid and write_uid name the user who did the work; what a caller gives for them is ignored", [&]
	{
		CHECK(Start(Storage("whodid")));
		st_id PartnerId = 0, UserId = 0;
		{
			auto Handle = Host::NewEnv();
			FEnv Env(Handle.get());
			CHECK(Env.Ref("base.USD").Get("create_uid").IsNull()); // made before there was any user
			CHECK(Env.Ref("base.user_root").Get("create_uid").IsNull());
			CHECK_EQ(Env.Ref("base.user_admin").Get("create_uid").AsInt(), int64_t(1));
			const FRecordset Ada = Base::Create(Env["res.partner"], Env.Vals({{"name", "Ada"}, {"create_uid", FValue::Ref(2)}, {"write_uid", FValue::Ref(2)}}));
			CHECK_EQ(Ada.Get("create_uid").AsInt(), int64_t(1)); // the system environment's user
			CHECK_EQ(Ada.Get("write_uid").AsInt(), int64_t(1));
			UserId = Base::Create(Env["res.users"], Env.Vals({{"name", "Bea"}, {"login", "bea"}, {"group_ids", FValue::Ids({Env.Ref("base.group_partner_manager").Id()})}})).Id();
			PartnerId = Ada.Id();
			Env.Commit();
		}
		{
			auto Handle = Host::NewEnvAs(UserId);
			FEnv Env(Handle.get());
			const FRecordset Ada = Env["res.partner"].Browse({PartnerId});
			Base::Write(Ada, Env.Vals({{"email", "ada@example.com"}, {"write_uid", FValue::Ref(1)}, {"create_uid", FValue::Ref(UserId)}}));
			const FRecordset Cy = Base::Create(Env["res.partner"], Env.Vals({{"name", "Cy"}, {"create_uid", FValue::Ref(1)}}));
			CHECK_EQ(Cy.Get("create_uid").AsInt(), static_cast<int64_t>(UserId));
			Env.Commit();
		}
		{
			auto Handle = Host::NewEnv(); // read back from storage
			FEnv Env(Handle.get());
			const FRecordset Ada = Env["res.partner"].Browse({PartnerId});
			CHECK_EQ(Ada.Get("create_uid").AsInt(), int64_t(1));
			CHECK_EQ(Ada.Get("write_uid").AsInt(), static_cast<int64_t>(UserId));
			const FRecordset Cy = Base::Search(Env["res.partner"], FDomain{{"name", ST_EQ, "Cy"}});
			CHECK_EQ(Cy.Get("create_uid").AsInt(), static_cast<int64_t>(UserId));
			CHECK_EQ(Base::Search(Env["res.partner"], FDomain{{"create_uid.login", ST_EQ, "bea"}}).Num(), 1u);
			CHECK(Base::Unlink(Env["res.users"].Browse({UserId}))); // the records Bea made stay, naming no one
			CHECK(Env["res.partner"].Browse({Cy.Id()}).Get("create_uid").IsNull());
			CHECK(Ada.Get("write_uid").IsNull());
			CHECK_EQ(Ada.Get("create_uid").AsInt(), int64_t(1));
		}
	});

	// Roles made for the checks below, by the system: Base (forbids create on res.partner and the
	// rule), Middle built on it, and an ir.rule to switch.
	struct FRoles
	{
		st_id Base = 0, Middle = 0, Rule = 0, PartnerModel = 0;
	};
	const auto MakeRoles = [](FEnv& Env)
	{
		FRoles Made;
		const FRecordset Groups = Env["res.groups"];
		Made.PartnerModel = Env.Ref("base.model_res_partner").Id();
		Made.Rule = Base::Create(Env["ir.rule"], Env.Vals({{"name", "Contacts of my company"}, {"model_id", FValue::Ref(Made.PartnerModel)}, {"domain_force", "[]"}})).Id();
		Made.Base = Base::Create(Groups, Env.Vals({{"name", "Base"}, {"forbid_rule_ids", FValue::Ids({Made.Rule})}})).Id();
		Base::Create(Env["ir.model.access"], Env.Vals({{"name", "no new contacts"}, {"model_id", FValue::Ref(Made.PartnerModel)}, {"group_id", FValue::Ref(Made.Base)}, {"perm_create", true}, {"mode", "forbid"}}));
		Made.Middle = Base::Create(Groups, Env.Vals({{"name", "Middle"}, {"implied_ids", FValue::Ids({Made.Base})}})).Id();
		return Made;
	};

	Run("a role is never built on itself, directly or through others", [&]
	{
		CHECK(Start(Storage("rolecycle")));
		auto Handle = Host::NewEnv();
		FEnv Env(Handle.get());
		const FRoles Roles = MakeRoles(Env);
		const FRecordset Base = Env["res.groups"].Browse({Roles.Base}), Middle = Env["res.groups"].Browse({Roles.Middle});
		CHECK_ERROR("role 'Base' cannot be built on itself: 'Base' <- 'Base'", Env.Atomic([&]
		{ Base::Write(Base, Env.Vals({{"implied_ids", FValue::Link(Base)}})); }));
		CHECK_ERROR("cannot be built on itself: 'Base' <- 'Middle' <- 'Base'", Env.Atomic([&]
		{ Base::Write(Base, Env.Vals({{"implied_ids", FValue::Link(Middle)}})); }));
		const FRecordset Top = Base::Create(Env["res.groups"], Env.Vals({{"name", "Top"}, {"implied_ids", FValue::Link(Middle)}}));
		CHECK_ERROR("cannot be built on itself: 'Base' <- 'Middle' <- 'Top' <- 'Base'", Env.Atomic([&]
		{ Base::Write(Base, Env.Vals({{"implied_ids", FValue::Link(Top)}})); }));
		// The same, written from the other side: Top would be built on Base built on Top.
		CHECK_ERROR("cannot be built on itself", Env.Atomic([&]
		{ Base::Write(Top, Env.Vals({{"implied_by_ids", FValue::Link(Base)}})); }));
		CHECK(Base.Related("implied_ids").IsEmpty()); // nothing refused was kept
		CHECK(Top.Related("implied_by_ids").IsEmpty());
		// A role may be built on several, and two roles on one: no circle there.
		Base::Write(Top, Env.Vals({{"implied_ids", FValue::Link(Base)}}));
		CHECK_EQ(Top.Related("implied_ids").Num(), 2u);
	});

	Run("a role does not both allow and remove one thing", [&]
	{
		CHECK(Start(Storage("roleboth")));
		auto Handle = Host::NewEnv();
		FEnv Env(Handle.get());
		const FRoles Roles = MakeRoles(Env);
		const FRecordset Access = Env["ir.model.access"];
		const FRecordset Mine = Base::Create(Env["res.groups"], Env.Vals({{"name", "Mine"}}));
		const FValue Partners = FValue::Ref(Roles.PartnerModel), MineRef = FValue::Ref(Mine.Id());
		Base::Create(Access, Env.Vals({{"name", "read contacts"}, {"model_id", Partners}, {"group_id", MineRef}, {"perm_read", true}, {"perm_write", true}}));
		CHECK_ERROR("role 'Mine' both allows and removes write on res.partner", Env.Atomic([&]
		{ Base::Create(Access, Env.Vals({{"name", "x"}, {"model_id", Partners}, {"group_id", MineRef}, {"perm_write", true}, {"mode", "remove"}})); }));
		const FRecordset Unlinks = Base::Create(Access, Env.Vals({{"name", "no delete"}, {"model_id", Partners}, {"group_id", MineRef}, {"perm_unlink", true}, {"mode", "remove"}}));
		CHECK_ERROR("both allows and removes read on res.partner", Env.Atomic([&]
		{ Base::Write(Unlinks, Env.Vals({{"perm_read", true}})); }));
		CHECK_ERROR("both allows and removes unlink on res.partner", Env.Atomic([&]
		{ Base::Create(Access, Env.Vals({{"name", "y"}, {"model_id", Partners}, {"group_id", MineRef}, {"perm_unlink", true}})); }));
		CHECK_EQ(Base::Search(Access, FDomain{{"group_id", ST_EQ, MineRef}}).Num(), 2u);
		CHECK(!Unlinks.Get("perm_read").AsBool());
		// An archived row says nothing: the same pair is let be while one of them is off.
		Base::Write(Unlinks, Env.Vals({{"active", false}}));
		Base::Create(Access, Env.Vals({{"name", "delete after all"}, {"model_id", Partners}, {"group_id", MineRef}, {"perm_unlink", true}}));
		CHECK_ERROR("both allows and removes unlink", Env.Atomic([&]
		{ Base::Write(Unlinks, Env.Vals({{"active", true}})); }));
		// The rule switches the same way.
		Base::Write(Mine, Env.Vals({{"rule_groups", FValue::Ids({Roles.Rule})}}));
		CHECK_ERROR("both allows and removes the rule 'Contacts of my company'", Env.Atomic([&]
		{ Base::Write(Mine, Env.Vals({{"remove_rule_ids", FValue::Ids({Roles.Rule})}})); }));
		CHECK(Mine.Related("remove_rule_ids").IsEmpty());
		// A row for every user can only allow.
		CHECK_ERROR("for every user (no group) can only allow", Env.Atomic([&]
		{ Base::Create(Access, Env.Vals({{"name", "z"}, {"model_id", Partners}, {"perm_read", true}, {"mode", "forbid"}})); }));
		Base::Create(Access, Env.Vals({{"name", "everyone reads"}, {"model_id", Partners}, {"perm_read", true}}));
	});

	Run("a role cannot allow or remove what a role it is built on forbids", [&]
	{
		CHECK(Start(Storage("roleforbid")));
		auto Handle = Host::NewEnv();
		FEnv Env(Handle.get());
		const FRoles Roles = MakeRoles(Env);
		const FRecordset Access = Env["ir.model.access"], Groups = Env["res.groups"];
		const FValue Partners = FValue::Ref(Roles.PartnerModel);
		// Two steps away from the forbid: Intern on Middle on Base.
		const FRecordset Intern = Base::Create(Groups, Env.Vals({{"name", "Intern"}, {"implied_ids", FValue::Ids({Roles.Middle})}}));
		const FValue InternRef = FValue::Ref(Intern.Id());
		for (const char* Mode : {"allow", "remove"})
		{
			CHECK_ERROR(std::string("role 'Intern' cannot ") + Mode + " create on res.partner: it is forbidden by 'Base'; a forbid cannot be undone by a role built on it",
			            Env.Atomic([&]
			{ Base::Create(Access, Env.Vals({{"name", "x"}, {"model_id", Partners}, {"group_id", InternRef}, {"perm_create", true}, {"mode", Mode}})); }));
		}
		CHECK_ERROR("cannot allow the rule 'Contacts of my company': it is forbidden by 'Base'", Env.Atomic([&]
		{ Base::Write(Intern, Env.Vals({{"rule_groups", FValue::Ids({Roles.Rule})}})); }));
		CHECK_ERROR("cannot remove the rule 'Contacts of my company'", Env.Atomic([&]
		{ Base::Write(Intern, Env.Vals({{"remove_rule_ids", FValue::Ids({Roles.Rule})}})); }));
		// Switched on from the rule's side (only the system writes rules): the same check.
		CHECK_ERROR("it is forbidden by 'Base'", Env.Atomic([&]
		{ Base::Write(Env["ir.rule"].Browse({Roles.Rule}), Env.Vals({{"groups", FValue::Link(Intern)}})); }));
		// What the base does not forbid is free: read on contacts, or create on another model.
		Base::Create(Access, Env.Vals({{"name", "read"}, {"model_id", Partners}, {"group_id", InternRef}, {"perm_read", true}}));
		const FRecordset Companies = Base::Create(Access, Env.Vals({{"name", "companies"}, {"model_id", FValue::Ref(Env.Ref("base.model_res_company").Id())}, {"group_id", InternRef}, {"perm_create", true}}));
		CHECK_ERROR("cannot allow create on res.partner", Env.Atomic([&]
		{ Base::Write(Companies, Env.Vals({{"model_id", Partners}})); }));
		CHECK_EQ(Base::Search(Access, FDomain{{"group_id", ST_EQ, InternRef}}).Num(), 2u);
		// A role that allows it already cannot then be put on the forbidding role.
		const FRecordset Free = Base::Create(Groups, Env.Vals({{"name", "Free"}}));
		Base::Create(Access, Env.Vals({{"name", "creates"}, {"model_id", Partners}, {"group_id", FValue::Ref(Free.Id())}, {"perm_create", true}}));
		CHECK_ERROR("role 'Free' cannot allow create on res.partner: it is forbidden by 'Base'", Env.Atomic([&]
		{ Base::Write(Free, Env.Vals({{"implied_ids", FValue::Ids({Roles.Middle})}})); }));
		CHECK_ERROR("role 'Free' cannot allow create", Env.Atomic([&]
		{ Base::Write(Env["res.groups"].Browse({Roles.Middle}), Env.Vals({{"implied_by_ids", FValue::Link(Free)}})); }));
		CHECK(Free.Related("implied_ids").IsEmpty());
		// Nor can a role that Free is built on: Free would then be built on the forbid too.
		const FRecordset Plain = Base::Create(Groups, Env.Vals({{"name", "Plain"}}));
		Base::Write(Free, Env.Vals({{"implied_ids", FValue::Link(Plain)}}));
		CHECK_ERROR("role 'Free' cannot allow create on res.partner: it is forbidden by 'Base'", Env.Atomic([&]
		{ Base::Write(Plain, Env.Vals({{"implied_ids", FValue::Ids({Roles.Middle})}})); }));
		CHECK_ERROR("role 'Free' cannot allow create on res.partner: it is forbidden by 'Base'", Env.Atomic([&]
		{ Base::Write(Env["res.groups"].Browse({Roles.Base}), Env.Vals({{"implied_by_ids", FValue::Link(Plain)}})); }));
		CHECK(Plain.Related("implied_ids").IsEmpty());
		// A forbid the role adds itself is let be (recorded departure): it wins over what roles built on it allow.
		Base::Create(Access, Env.Vals({{"name", "forbid on plain"}, {"model_id", Partners}, {"group_id", FValue::Ref(Plain.Id())}, {"perm_create", true}, {"mode", "forbid"}}));
	});

	Run("roles, access rows and rules an app ships are changed only by the system; its users by anyone", [&]
	{
		CHECK(Start(Storage("roleowned")));
		st_id Mine = 0, MineRow = 0, Rule = 0, Bea = 0;
		{
			auto Handle = Host::NewEnv();
			FEnv Env(Handle.get());
			const FRoles Roles = MakeRoles(Env);
			Rule = Roles.Rule;
			Bea = Base::Create(Env["res.users"], Env.Vals({{"name", "Bea"}, {"login", "bea"}})).Id();
			Mine = Base::Create(Env["res.groups"], Env.Vals({{"name", "Mine"}, {"implied_ids", FValue::Ids({Env.Ref("base.group_user").Id()})}})).Id();
			MineRow = Base::Create(Env["ir.model.access"], Env.Vals({{"name", "mine"}, {"model_id", FValue::Ref(Roles.PartnerModel)}, {"group_id", FValue::Ref(Mine)}, {"perm_read", true}})).Id();
			// The system may change what an app ships: that is how data files load.
			Base::Write(Env.Ref("base.group_user"), Env.Vals({{"comment", "changed by the system"}}));
			Env.Commit();
		}
		auto Handle = Host::NewEnvAs(2);
		FEnv Env(Handle.get());
		const FRecordset Users = Env.Ref("base.group_user"), Row = Env.Ref("base.access_res_users_group_user");
		const FValue Partners = FValue::Ref(Env.Ref("base.model_res_partner").Id());
		CHECK_ERROR("role 'Internal User' comes with the app 'base': only who holds it can be changed", Base::Write(Users, Env.Vals({{"name", "Staff"}})));
		CHECK_ERROR("comes with the app 'base'", Base::Write(Users, Env.Vals({{"user_ids", FValue::Ids({Bea})}, {"comment", "both"}})));
		CHECK_ERROR("comes with the app 'base'", Base::Write(Users, Env.Vals({{"rule_groups", FValue::Ids({Rule})}})));
		CHECK_ERROR("comes with the app 'base'", Base::Unlink(Users));
		Base::Write(Users, Env.Vals({{"user_ids", FValue::Ids({Bea})}})); // who holds it: anyone who may write roles
		CHECK_EQ(Env["res.users"].Browse({Bea}).Related("group_ids").Ids(), (std::vector<st_id>{Users.Id()}));
		CHECK_ERROR("access row 'res_users group_user' comes with the app 'base' and cannot be changed or deleted", Base::Write(Row, Env.Vals({{"perm_write", true}})));
		CHECK_ERROR("cannot be changed or deleted", Base::Unlink(Row));
		CHECK_ERROR("role 'Internal User' comes with the app 'base'", Base::Create(Env["ir.model.access"], Env.Vals({{"name", "x"}, {"model_id", Partners}, {"group_id", FValue::Ref(Users.Id())}, {"perm_read", true}})));
		// A role an administrator made is theirs to change, but not into a way round the rule above.
		const FRecordset MyRole = Env["res.groups"].Browse({Mine}), MyRow = Env["ir.model.access"].Browse({MineRow});
		Base::Write(MyRole, Env.Vals({{"name", "Mine, renamed"}, {"rule_groups", FValue::Ids({Rule})}}));
		Base::Write(MyRow, Env.Vals({{"perm_write", true}}));
		CHECK_ERROR("role 'Internal User' comes with the app 'base'", Base::Write(MyRow, Env.Vals({{"group_id", FValue::Ref(Users.Id())}})));
		CHECK_EQ(MyRow.Get("group_id").AsInt(), static_cast<int64_t>(Mine));
		CHECK(Base::Unlink(MyRow));
		// Record rules come from the apps' code: no one but the system writes them, the condition least of all.
		const FRecordset TheRule = Env["ir.rule"].Browse({Rule});
		CHECK_ERROR("record rules are declared by apps", Base::Write(TheRule, Env.Vals({{"domain_force", "[(1, '=', 1)]"}})));
		CHECK_ERROR("record rules are declared by apps", Base::Write(TheRule, Env.Vals({{"groups", FValue::Link(MyRole)}})));
		CHECK_ERROR("record rules are declared by apps", Base::Unlink(TheRule));
		CHECK_ERROR("record rules are declared by apps", Base::Create(Env["ir.rule"], Env.Vals({{"name", "mine"}, {"model_id", Partners}})));
		CHECK_EQ(std::string(TheRule.Get("domain_force").AsStr()), std::string("[]"));
		CHECK(Base::Unlink(MyRole));
	});

	Run("what an app's role is built on cannot be changed from the other side of the link", [&]
	{
		CHECK(Start(Storage("roleother")));
		st_id Under = 0;
		{
			auto Handle = Host::NewEnv(); // the system may: an app's data file can put its role on another
			FEnv Env(Handle.get());
			Under = Base::Create(Env["res.groups"], Env.Vals({{"name", "Under"}, {"implied_by_ids", FValue::Link(Env.Ref("base.group_system"))}})).Id();
			Env.Commit();
		}
		auto Handle = Host::NewEnvAs(2);
		FEnv Env(Handle.get());
		const FRecordset Users = Env.Ref("base.group_user"), Managers = Env.Ref("base.group_erp_manager"), System = Env.Ref("base.group_system");
		const FRecordset Mine = Base::Create(Env["res.groups"], Env.Vals({{"name", "Mine"}}));
		Base::Create(Env["ir.model.access"], Env.Vals({{"name", "mine"}, {"model_id", FValue::Ref(Env.Ref("base.model_ir_rule").Id())}, {"group_id", FValue::Ref(Mine.Id())}, {"perm_write", true}}));
		const std::string Refused = "comes with the app 'base': only the app says which roles it is built on";
		// Internal User put on a role of one's own, by writing, creating or copying.
		CHECK_ERROR("role 'Internal User' " + Refused, Base::Write(Mine, Env.Vals({{"implied_by_ids", FValue::Link(Users)}})));
		CHECK_ERROR("role 'Access Rights' " + Refused, Base::Create(Env["res.groups"], Env.Vals({{"name", "Planted"}, {"implied_by_ids", FValue::Link(Managers)}})));
		CHECK_ERROR("role 'Contact Creation' " + Refused, Base::Copy(Users, Env.Vals())); // the copy would be under Contact Creation, as Internal User is
		CHECK_ERROR("role 'Settings' " + Refused, Base::Write(Mine, Env.Vals({{"implied_by_ids", FCommand::List({FCommand::Link(System.Id())})}})));
		CHECK_ERROR("role 'Settings' " + Refused, Base::Write(Env["res.groups"].Browse({Under}), Env.Vals({{"implied_by_ids", FValue::Ids({})}}))); // taken from under it
		CHECK_ERROR("role 'Settings' " + Refused, Base::Unlink(Env["res.groups"].Browse({Under})));
		CHECK_ERROR("role 'Internal User' comes with the app 'base': only who holds it can be changed", Base::Write(Mine, Env.Vals({{"implied_by_ids", FCommand::List({FCommand::Update(Users.Id(), Env.Vals({{"name", "Staff"}}))})}})));
		// Nothing refused was kept.
		CHECK(Users.Related("implied_ids").IsEmpty());
		CHECK_EQ(Managers.Related("implied_ids").Ids(), (std::vector<st_id>{Users.Id(), Env.Ref("base.group_partner_manager").Id()}));
		CHECK_EQ(System.Related("implied_ids").Ids(), (std::vector<st_id>{Managers.Id(), Under}));
		CHECK(Base::Search(Env["res.groups"], FDomain{{"name", ST_EQ, "Planted"}}).IsEmpty());
		CHECK_EQ(Base::Search(Env["res.groups"], FDomain{{"name", ST_EQ, "Internal User"}}).Num(), 1u);
		CHECK(Mine.Related("implied_by_ids").IsEmpty());
		// Between one's own roles, both sides are free; a role built on an app's role is how to change it.
		const FRecordset Other = Base::Create(Env["res.groups"], Env.Vals({{"name", "Other"}, {"implied_ids", FValue::Link(Users)}}));
		Base::Write(Mine, Env.Vals({{"implied_by_ids", FValue::Link(Other)}}));
		CHECK_EQ(Other.Related("implied_ids").Num(), 2u);
		CHECK(Base::Unlink(Other)); // a role built on an app's role goes freely
	});

	Run("the system user is never deleted or made active, and only the system changes it", [&]
	{
		CHECK(Start(Storage("rootuser")));
		st_id Bea = 0;
		{
			auto Handle = Host::NewEnv();
			FEnv Env(Handle.get());
			const FRecordset Root = Env.Ref("base.user_root");
			CHECK_ERROR("the system user (base.user_root) cannot be deleted", Base::Unlink(Root)); // not even by the system (Odoo)
			CHECK_ERROR("it stays archived", Base::Write(Root, Env.Vals({{"active", true}})));
			Bea = Base::Create(Env["res.users"], Env.Vals({{"name", "Bea"}, {"login", "bea"}})).Id();
			Env.Commit();
		}
		{
			auto Handle = Host::NewEnvAs(2);
			FEnv Env(Handle.get());
			const FRecordset Root = Env["res.users"].Browse({1});
			CHECK_ERROR("the system user (base.user_root) is changed by the system only", Base::Write(Root, Env.Vals({{"login", "root2"}})));
			CHECK_ERROR("is changed by the system only", Base::Write(Root, Env.Vals({{"active", true}})));
			CHECK_ERROR("is changed by the system only", Base::Write(Env.Ref("base.partner_root"), Env.Vals({{"user_ids", FCommand::List({FCommand::Update(1, Env.Vals({{"login", "root2"}}))})}})));
			CHECK_ERROR("cannot be deleted", Base::Unlink(Root | Env["res.users"].Browse({Bea})));
			CHECK_EQ(std::string(Root.Get("login").AsStr()), std::string("__system__"));
			CHECK(!Root.Get("active").AsBool());
			CHECK(Base::Unlink(Env["res.users"].Browse({Bea}))); // other users go as before
			Env.Commit();
		}
		auto Handle = Host::NewEnv();
		FEnv Env(Handle.get());
		CHECK_EQ(Base::Create(Env["res.partner"], Env.Vals({{"name", "Ada"}})).Get("create_uid").AsInt(), int64_t(1)); // a user who is there
		CHECK_EQ(Base::Search(Env["res.users"], FDomain{}.WithArchived().OrderBy("id")).Ids(), (std::vector<st_id>{1, 2}));
	});

	Run("an app's external ids are written by the app only, so its roles and rows stay its own", [&]
	{
		CHECK(Start(Storage("appids")));
		auto Handle = Host::NewEnvAs(2);
		FEnv Env(Handle.get());
		const FRecordset Ids = Env["ir.model.data"], Users = Env.Ref("base.group_user");
		const auto IdOf = [&](const char* Name)
		{ return Base::Search(Ids, FDomain{{"module", ST_EQ, "base"}, {"name", ST_EQ, Name}}); };
		const std::string Refused = "outside the system, external ids go in a module starting with '__'";
		CHECK_ERROR(Refused, Base::Unlink(IdOf("user_root")));
		CHECK_ERROR(Refused, Base::Write(IdOf("group_user"), Env.Vals({{"module", "__custom__"}})));
		CHECK_ERROR(Refused, Base::Write(IdOf("access_res_users_group_user"), Env.Vals({{"res_id", int64_t(999)}})));
		CHECK_ERROR(Refused, Base::Create(Ids, Env.Vals({{"module", "base"}, {"name", "planted"}, {"model", "res.users"}, {"res_id", int64_t(2)}})));
		// So base's role and access row are still base's.
		CHECK_ERROR("role 'Internal User' comes with the app 'base'", Base::Write(Users, Env.Vals({{"name", "Staff"}})));
		CHECK_ERROR("comes with the app 'base' and cannot be changed or deleted", Base::Write(Env.Ref("base.access_res_users_group_user"), Env.Vals({{"perm_write", true}})));
		// An id in a module starting with "__" is anyone's, but it cannot be turned into an app's.
		const FRecordset Mine = Base::Create(Env["res.groups"], Env.Vals({{"name", "Mine"}}));
		const FRecordset Exported = Base::Create(Ids, Env.Vals({{"module", "__export__"}, {"name", "mine"}, {"model", "res.groups"}, {"res_id", static_cast<int64_t>(Mine.Id())}}));
		Base::Write(Exported, Env.Vals({{"name", "my_role"}}));
		CHECK_ERROR(Refused, Base::Write(Exported, Env.Vals({{"module", "base"}})));
		Base::Write(Mine, Env.Vals({{"name", "Mine, renamed"}}));
		CHECK(Base::Unlink(Exported));
	});

	Run("outside the system no external id is made under a name an app has or may have later", [&]
	{
		CHECK(Start(Storage("appidslater")));
		std::string Err;
		CHECK(!Host::RegisterStatic(&AppTunder, Err)); // so no app can own the ids made outside apps
		CHECK(Has(Err, "app names starting with '__' are kept for external ids made outside apps"));
		st_id Victim = 0;
		{
			auto Handle = Host::NewEnvAs(2);
			FEnv Env(Handle.get());
			const FRecordset Ids = Env["ir.model.data"];
			Victim = Base::Create(Env["res.groups"], Env.Vals({{"name", "Victim"}})).Id();
			const std::string Refused = "outside the system, external ids go in a module starting with '__'";
			const auto Plant = [&](const char* Module)
			{ Base::Create(Ids, Env.Vals({{"module", Module}, {"name", "planted"}, {"model", "res.groups"}, {"res_id", static_cast<int64_t>(Victim)}})); };
			CHECK_ERROR(Refused, Plant("ta1"));   // mounted, not installed: installing it would load its files onto the record, and an upgrade delete it
			CHECK_ERROR(Refused, Plant("later")); // no such app yet: one mounted later under that name would do the same
			const FRecordset Mine = Base::Create(Ids, Env.Vals({{"module", "__import__"}, {"name", "victim"}, {"model", "res.groups"}, {"res_id", static_cast<int64_t>(Victim)}}));
			CHECK_ERROR(Refused, Base::Write(Mine, Env.Vals({{"module", "ta1"}})));
			CHECK_EQ(Base::Search(Ids, FDomain{{"model", ST_EQ, "res.groups"}, {"res_id", ST_EQ, static_cast<int64_t>(Victim)}}).Ids(), (std::vector<st_id>{Mine.Id()}));
			Env.Commit();
		}
		// What the guard keeps from happening: ta1 installed and upgraded leaves the role alone.
		CHECK(Install({"ta1"}));
		CHECK(Host::Upgrade({"ta1"}, Err));
		auto Handle = Host::NewEnv();
		FEnv Env(Handle.get());
		CHECK_EQ(std::string(Env["res.groups"].Browse({Victim}).Get("name").AsStr()), std::string("Victim"));
	});

	Run("what the context gives as a default passes the same checks as a value given", [&]
	{
		CHECK(Start(Storage("ctxdefaults")));
		auto Handle = Host::NewEnvAs(2);
		FEnv Env(Handle.get());
		// A password: kept as its hash.
		FRecordset Dee;
		{
			const FContextScope Scope = Env.WithContext({{"default_password", "plain-secret"}});
			Dee = Base::Create(Env["res.users"], Env.Vals({{"name", "Dee"}, {"login", "dee"}}));
			CHECK_EQ(std::string(Base::DefaultGet(Env["res.users"]).Get("password").AsStr()), std::string("plain-secret")); // a form's default is what was given (Odoo)
		}
		const std::string Kept(Dee.Get("password").AsStr());
		bool bReplace = false;
		CHECK(Kept.rfind("$argon2id$", 0) == 0 && Core::Crypto::CheckPassword("plain-secret", Kept, bReplace));
		// An access row: not on a role an app ships.
		const FRecordset Users = Env.Ref("base.group_user"), Access = Env["ir.model.access"];
		const FDomain OnUsers{{"group_id", ST_EQ, FValue::Ref(Users.Id())}};
		const uint32_t Had = Base::Search(Access, OnUsers).Num();
		{
			const FContextScope Scope = Env.WithContext({{"default_group_id", static_cast<int64_t>(Users.Id())}});
			CHECK_ERROR("role 'Internal User' comes with the app 'base'",
			            Base::Create(Access, Env.Vals({{"name", "planted"}, {"model_id", FValue::Ref(Env.Ref("base.model_res_users").Id())}, {"perm_write", true}, {"perm_create", true}})));
		}
		CHECK_EQ(Base::Search(Access, OnUsers).Num(), Had);
		// An external id: not in an app's module.
		const FRecordset Victim = Base::Create(Env["res.groups"], Env.Vals({{"name", "Victim"}}));
		{
			const FContextScope Scope = Env.WithContext({{"default_module", "base"}});
			CHECK_ERROR("outside the system, external ids go in a module starting with '__'",
			            Base::Create(Env["ir.model.data"], Env.Vals({{"name", "planted_victim"}, {"model", "res.groups"}, {"res_id", static_cast<int64_t>(Victim.Id())}})));
		}
		CHECK(Base::Search(Env["ir.model.data"], FDomain{{"name", ST_EQ, "planted_victim"}}).IsEmpty());
	});

	Run("the rows Strata keeps of models and apps are changed by the system only", [&]
	{
		CHECK(Start(Storage("keptrows")));
		auto Handle = Host::NewEnvAs(2);
		FEnv Env(Handle.get());
		const FRecordset Models = Env.Ref("base.model_ir_model"), Keys = Env.Ref("base.model_res_users_apikeys");
		const std::string Refused = "is kept by Strata";
		// Renaming models would move base's access rows (which point at a model by id) onto API keys.
		CHECK_ERROR(Refused, Base::Write(Models, Env.Vals({{"model", "tmp.swap"}})));
		CHECK_ERROR(Refused, Base::Write(Keys, Env.Vals({{"model", "ir.model"}})));
		CHECK_ERROR(Refused, Base::Unlink(Keys));
		CHECK_ERROR(Refused, Base::Create(Env["ir.model"], Env.Vals({{"model", "x.made"}, {"name", "Made"}})));
		const FRecordset Row = Env.Ref("base.access_ir_model_group_erp_manager");
		CHECK_EQ(std::string(Env["ir.model"].Browse({static_cast<st_id>(Row.Get("model_id").AsInt())}).Get("model").AsStr()), std::string("ir.model"));
		CHECK_EQ(std::string(Keys.Get("model").AsStr()), std::string("res.users.apikeys"));
		// The apps' rows say which are installed, and at which version.
		const FRecordset Apps = Base::Search(Env["ir.module.module"], FDomain{{"name", ST_EQ, "base"}});
		CHECK_EQ(Apps.Num(), 1u);
		CHECK_ERROR(Refused, Base::Write(Apps, Env.Vals({{"latest_version", "0.1"}})));
		CHECK_ERROR(Refused, Base::Unlink(Apps));
		CHECK_ERROR(Refused, Base::Create(Env["ir.module.module"], Env.Vals({{"name", "later"}, {"state", "installed"}})));
	});

	Run("the system user's contact and roles are changed by the system only", [&]
	{
		CHECK(Start(Storage("rootsides")));
		st_id Held = 0;
		{ // the system may give the system user a role
			auto Handle = Host::NewEnv();
			FEnv Env(Handle.get());
			Held = Base::Create(Env["res.groups"], Env.Vals({{"name", "Held"}, {"user_ids", FValue::Ids({1})}})).Id();
			Env.Commit();
		}
		auto Handle = Host::NewEnvAs(2);
		FEnv Env(Handle.get());
		const FRecordset Root = Env["res.users"].Browse({1}), Contact = Env.Ref("base.partner_root"), HeldRole = Env["res.groups"].Browse({Held});
		const std::string Refused = "the system user (base.user_root) is changed by the system only";
		// Its name, email and the rest are on its contact.
		CHECK_ERROR(Refused, Base::Write(Contact, Env.Vals({{"name", "Mallory"}, {"email", "mallory@example.com"}, {"active", true}})));
		CHECK_ERROR(Refused, Base::Create(Env["res.users"], Env.Vals({{"login", "mal"}, {"partner_id", FValue::Ref(Contact.Id())}, {"name", "Mallory"}})));
		// Its roles, from the roles' side of the link.
		const FRecordset Mine = Base::Create(Env["res.groups"], Env.Vals({{"name", "MineForRoot"}}));
		CHECK_ERROR(Refused, Base::Write(Mine, Env.Vals({{"user_ids", FValue::Link(Root)}})));
		CHECK_ERROR(Refused, Base::Write(Env.Ref("base.group_user"), Env.Vals({{"user_ids", FValue::Link(Root)}})));
		CHECK_ERROR(Refused, Base::Create(Env["res.groups"], Env.Vals({{"name", "Planted"}, {"user_ids", FValue::Ids({1})}})));
		CHECK_ERROR(Refused, Base::Write(HeldRole, Env.Vals({{"user_ids", FValue::Ids({})}})));
		CHECK_ERROR(Refused, Base::Copy(HeldRole, Env.Vals())); // the copy would hold the same users
		CHECK_ERROR(Refused, Base::Unlink(HeldRole));
		// Nothing refused was kept.
		CHECK_EQ(Root.Related("group_ids").Ids(), (std::vector<st_id>{Held}));
		CHECK_EQ(std::string(Contact.Get("name").AsStr()), std::string("System"));
		CHECK(!Contact.Get("active").AsBool() && Contact.Get("email").IsNull());
		CHECK(Base::Search(Env["res.users"], FDomain{{"login", ST_EQ, "mal"}}).IsEmpty());
		CHECK(Base::Search(Env["res.groups"], FDomain{{"name", ST_EQ, "Planted"}}).IsEmpty());
		// Who else holds a role stays anyone's business who may write roles.
		const FRecordset Bea = Base::Create(Env["res.users"], Env.Vals({{"name", "Bea"}, {"login", "bea"}}));
		Base::Write(HeldRole, Env.Vals({{"user_ids", FValue::Link(Bea)}}));
		CHECK_EQ(HeldRole.Related("user_ids").Num(), 2u);
		Base::Write(Mine, Env.Vals({{"user_ids", FValue::Link(Bea)}}));
		Base::Write(Env.Ref("base.partner_admin"), Env.Vals({{"email", "admin@example.com"}}));
		CHECK(Base::Unlink(Mine));
	});

	Run("base does not make its users again when the system user's external id is gone", [&]
	{
		CHECK(Start(Storage("rootid")));
		{ // only the system can remove it; base then still sees its users in res_users
			auto Handle = Host::NewEnv();
			FEnv Env(Handle.get());
			CHECK(Base::Unlink(Base::Search(Env["ir.model.data"], FDomain{{"module", ST_EQ, "base"}, {"name", ST_EQ, "user_root"}})));
			Env.Commit();
		}
		std::string Err;
		CHECK(Host::Upgrade({"base"}, Err));
		CHECK_EQ(Err, std::string());
		auto Handle = Host::NewEnv();
		FEnv Env(Handle.get());
		CHECK_EQ(Base::Search(Env["res.users"], FDomain{}.WithArchived().OrderBy("id")).Ids(), (std::vector<st_id>{1, 2}));
		CHECK_EQ(std::string(Env.Ref("base.group_user").Get("name").AsStr()), std::string("Internal User"));
	});

	Run("a password written to several users is hashed for each of them", [&]
	{
		CHECK(Start(Storage("pwsalt")));
		auto Handle = Host::NewEnv();
		FEnv Env(Handle.get());
		const FRecordset Ann = Base::Create(Env["res.users"], Env.Vals({{"name", "Ann"}, {"login", "ann"}}));
		const FRecordset Bob = Base::Create(Env["res.users"], Env.Vals({{"name", "Bob"}, {"login", "bob"}, {"password", "one secret"}}));
		const FRecordset Cy = Base::Create(Env["res.users"], Env.Vals({{"name", "Cy"}, {"login", "cy"}, {"password", "one secret"}}));
		CHECK(Bob.Get("password").AsStr() != Cy.Get("password").AsStr()); // two creates, two salts
		CHECK(Base::Write(Ann | Bob | Cy, Env.Vals({{"password", "same secret"}, {"must_change_password", true}})));
		bool bReplace = false;
		std::set<std::string> Kept;
		for (const FRecordset& User : {Ann, Bob, Cy})
		{
			const std::string Text(User.Get("password").AsStr());
			CHECK(Text.rfind("$argon2id$", 0) == 0 && Core::Crypto::CheckPassword("same secret", Text, bReplace));
			CHECK(User.Get("must_change_password").AsBool()); // the other values are written to each too
			Kept.insert(Text);
		}
		CHECK_EQ(Kept.size(), size_t(3)); // three salts: a shared password does not show
		Base::Write(Ann | Bob, Env.Vals({{"password", ""}}));
		CHECK(Ann.Get("password").IsNull() && Bob.Get("password").IsNull());
	});
}

// ---- sudo, the acting user, the roles a user holds, rights, and record rules apps declare ---------

// Record rules declared next to the fields: one for everyone (global), one switched on for
// Internal User, one switched on as a forbid for Access Rights, and one switched on nowhere.
struct FTRuled : TModel<FTRuled>
{
	static constexpr auto _name = "t.ruled";
	static constexpr auto _description = "Ruled";

	FChar Name = Char("name");
	FChar State = Char("state");
	FMany2one UserId = Many2one("user_id", "res.users");
	FMany2one CompanyId = Many2one("company_id", "res.company");
	FChar UserPassword = Char("user_password").Related("user_id.password"); // a secret read through a link

	FRecordRule CompanyRule = Rule("t_ruled_comp", NSLOCTEXT("TRuled", "RuleCompany", "Records of the user's companies, or of none"),
	                               FDomain{{"company_id", ST_EQ, FValue()}} || FDomain{{"company_id", ST_IN, Strata::UserCompanies}})
	                              .Global();
	FRecordRule Personal = Rule("t_ruled_personal", NSLOCTEXT("TRuled", "RulePersonal", "The user's own records"), FDomain{{"user_id", ST_EQ, Strata::UserId}})
	                           .OnFor({"base.group_user"});
	FRecordRule Quoted = Rule("t_ruled_quoted", NSLOCTEXT("TRuled", "RuleQuoted", "Not the finished ones of the user's contact"),
	                          !FDomain{{"name", ST_ILIKE, "it's \\ done"}} && FDomain{{"user_id.partner_id", ST_EQ, Strata::UserPartner}})
	                         .Perms(EPerm::Write | EPerm::Unlink)
	                         .ForbidFor({"base.group_erp_manager"});
	FRecordRule Nowhere = Rule("t_ruled_nowhere", NSLOCTEXT("TRuled", "RuleNowhere", "Done ones of the current company"),
	                           FDomain{{"state", ST_EQ, "done"}, {"company_id", ST_EQ, Strata::UserCompany}});

	// Checks whether the user may write these records, from inside a method, so the refusal crosses the host twice.
	STRATA_METHOD("check_writable", CheckWritable)
	void CheckWritable_Implementation()
	{
		CheckAccess(EPerm::Write);
	}
};
static constexpr std::string_view TRuledFrench = R"po(msgid ""
msgstr ""
"Content-Type: text/plain; charset=UTF-8\n"

msgctxt "TRuled,RulePersonal"
msgid "The user's own records"
msgstr "Les enregistrements de l'utilisateur"
)po";
STRATA_STATIC_APP(AppTruled, "truled", "1.0", "")
{
	App.Register<FTRuled>();
	App.Texts("fr", TRuledFrench);
}
// Odoo's "own record" rules: the record's id compared with the user, or with the user's contact.
STRATA_STATIC_APP(AppTruleid, "truleid", "1.0", "")
{
	App.Model("t.truleid")
		.Field("name", Char())
		.Rule("own_user", NSLOCTEXT("TRuleId", "OwnUser", "The user's own record"), FDomain{{"id", ST_EQ, Strata::UserId}})
		.Rule("own_contact", NSLOCTEXT("TRuleId", "OwnContact", "The user's own contact"), FDomain{{"id", ST_EQ, Strata::UserPartner}});
}
// A data file that makes a record rule (as Odoo's security files do), and a role switching it on.
STRATA_STATIC_APP(AppTrulefile, "trulefile", "1.0", "")
{
	App.Model("t.trulefile").Field("name", Char());
	App.Data("security/rules.xml", R"(<odoo>
	<record id="rule_from_file" model="ir.rule">
		<field name="name">Nothing for anyone</field>
		<field name="model_id" ref="model_t_trulefile"/>
		<field name="global" eval="True"/>
		<field name="domain_force">[(0, '=', 1)]</field>
	</record>
	<record id="group_file" model="res.groups">
		<field name="name">Switches the file's rule on</field>
		<field name="rule_groups" eval="[(4, ref('rule_from_file'))]"/>
	</record>
</odoo>)");
}
// Apps that switch truled's rule on for base's roles from their own code; both give one of the switches.
// (The forbid sits on the role built on the other: a role built on a forbidding one could not allow it.)
STRATA_STATIC_APP(AppTrulesw1, "trulesw1", "1.0", "truled")
{
	App.Model("t.trulesw1")
		.Field("name", Char())
		.RuleOn("truled.t_ruled_nowhere", "base.group_system", ST_RULE_FORBID)
		.RuleOn("truled.t_ruled_nowhere", "base.group_user", ST_RULE_ALLOW);
}
STRATA_STATIC_APP(AppTrulesw2, "trulesw2", "1.0", "truled")
{
	App.Model("t.trulesw2").Field("name", Char()).RuleOn("truled.t_ruled_nowhere", "base.group_user", ST_RULE_ALLOW);
}
// Rules an install must refuse, each naming what is wrong.
#define STRATA_BAD_RULE_APP(Ident, Name, ...)                                                                                                        \
	STRATA_STATIC_APP(Ident, Name, "1.0", "")                                                                                                        \
	{                                                                                                                                                \
		App.Model("t." Name).Field("name", Char()).Field("user_id", Many2one("res.users")).Field("company_id", Many2one("res.company")).__VA_ARGS__; \
	}
STRATA_BAD_RULE_APP(AppTrulebad1, "trulebad1", Rule("r", NSLOCTEXT("T", "R", "Bad"), FDomain{{"nope", ST_EQ, 1}}))
STRATA_BAD_RULE_APP(AppTrulebad2, "trulebad2", Rule("r", NSLOCTEXT("T", "R", "Bad"), FDomain{{"user_id.nope", ST_EQ, 1}}))
STRATA_BAD_RULE_APP(AppTrulebad3, "trulebad3", Rule("r", NSLOCTEXT("T", "R", "Bad"), FDomain{{"company_id", ST_EQ, Strata::UserCompanies}}))
STRATA_BAD_RULE_APP(AppTrulebad4, "trulebad4", Rule("r", NSLOCTEXT("T", "R", "Bad"), FDomain()).RuleOn("r", "base.no_such_role"))
STRATA_BAD_RULE_APP(AppTrulebad5, "trulebad5", Rule("r", NSLOCTEXT("T", "R", "Bad"), FDomain()).RuleOn("missing", "base.group_user"))
STRATA_BAD_RULE_APP(AppTrulebad6, "trulebad6", Rule("r", NSLOCTEXT("T", "R", "Bad"), FDomain().WithArchived()))
STRATA_BAD_RULE_APP(AppTrulebad7, "trulebad7", Rule("a.b", NSLOCTEXT("T", "R", "Bad"), FDomain()))
STRATA_BAD_RULE_APP(AppTrulebad8, "trulebad8", Rule("r", NSLOCTEXT("T", "R", "Bad"), FDomain{{"user_id", ST_EQ, Strata::UserId}}).RuleOn("r", "base.main_company"))
#undef STRATA_BAD_RULE_APP

static void SudoTests(const std::string& Postgres)
{
	const auto Storage = [&](const char* Name)
	{ return Postgres.empty() ? std::string("memory") : FreshSchema(Postgres, Name); };
	static const bool bRegistered = []
	{
		for (st_entry_fn Entry : {&AppTruled, &AppTruleid, &AppTrulefile, &AppTrulesw1, &AppTrulesw2, &AppTrulebad1, &AppTrulebad2, &AppTrulebad3, &AppTrulebad4, &AppTrulebad5,
		                          &AppTrulebad6, &AppTrulebad7, &AppTrulebad8})
		{
			std::string Err;
			if (!Host::RegisterStatic(Entry, Err))
			{
				std::cout << "  register: " << Err << "\n";
			}
		}
		return true;
	}();
	(void)bRegistered;
	// A user made by the system, with these roles (external ids); gives the new user's id.
	const auto MakeUser = [](const char* Login, std::initializer_list<const char*> Roles)
	{
		auto Handle = Host::NewEnv();
		FEnv Env(Handle.get());
		std::vector<st_id> Held;
		for (const char* Role : Roles)
		{
			Held.push_back(Env.Ref(Role).Id());
		}
		const st_id Id = Base::Create(Env["res.users"], Env.Vals({{"name", Login}, {"login", Login}, {"group_ids", FValue::Ids(Held)}})).Id();
		Env.Commit();
		return Id;
	};

	Run("sudo is a twin of the environment: the same user and caches, checks skipped, carried by what is reached from it", [&]
	{
		CHECK(Start(Storage("sudo")));
		{
			auto Handle = Host::NewEnv();
			FEnv Env(Handle.get());
			CHECK(Env.IsSudo() && Env.Uid() == 1); // the system
			CHECK(Env.Sudo(false).IsSudo());       // and it stays the system (Odoo: uid 1 is always su)
		}
		CHECK_ERROR("user 1 is the system", Host::NewEnvAs(1));
		CHECK_ERROR("0 is no one", Host::NewEnvAs(0));
		const st_id Bea = MakeUser("bea", {"base.group_erp_manager"}); // may change roles, so only the host's own checks refuse below
		auto Handle = Host::NewEnvAs(Bea);
		FEnv Env(Handle.get());
		CHECK(!Env.IsSudo());
		CHECK_EQ(Env.Uid(), Bea);
		CHECK_EQ(std::string(Env.User().Get("login").AsStr()), std::string("bea"));
		CHECK(Env.User().IsSudo()); // read as Odoo's env.user is
		const FRecordset Role = Env.Ref("base.group_user");
		const FRecordset Su = Role.Sudo();
		CHECK(!Role.IsSudo() && Su.IsSudo() && !Su.Sudo(false).IsSudo());
		CHECK_EQ(Su.Env().Uid(), Bea);             // the same user under sudo
		CHECK(Su.Raw().cache == Role.Raw().cache); // and the same records
		CHECK(Su.RawEnv()->main == Role.RawEnv());

		// The host's checks (an app's role takes changes to its users only) see which of the two a
		// call came through, down the method chain: refused plainly, done under sudo, refused again.
		const std::string Refused = "comes with the app 'base'";
		CHECK_ERROR(Refused, Base::Write(Role, Env.Vals({{"comment", "plain"}})));
		CHECK(Base::Write(Su, Env.Vals({{"comment", "under sudo"}})));
		CHECK_ERROR(Refused, Base::Write(Role, Env.Vals({{"comment", "plain again"}})));
		CHECK_ERROR(Refused, Base::Write(Su.Sudo(false), Env.Vals({{"comment", "sudo taken off"}})));
		CHECK_EQ(std::string(Role.Get("comment").AsStr()), std::string("under sudo"));
		// Records reached through a link carry it; reached without it, they do not.
		const FRecordset Held = Env["res.users"].Browse({2}).Sudo().Related("group_ids");
		CHECK(Held.IsSudo());
		CHECK(Base::Write(Held, Env.Vals({{"comment", "through a link"}})));
		CHECK_ERROR(Refused, Base::Write(Env["res.users"].Browse({2}).Related("group_ids"), Env.Vals({{"comment", "x"}})));
		// The batches of ForEachBatch work for the same user, checked the same way.
		int Batches = 0;
		Env["res.groups"].ForEachBatch(FDomain{{"id", ST_EQ, static_cast<int64_t>(Role.Id())}}, 10, [&](const FRecordset& Batch)
		{
			++Batches;
			CHECK(!Batch.IsSudo());
			CHECK_EQ(Batch.Env().Uid(), Bea);
			CHECK_ERROR(Refused, Base::Write(Batch, Env.Vals({{"comment", "in a batch"}})));
		});
		Su.ForEachBatch(FDomain{{"id", ST_EQ, static_cast<int64_t>(Role.Id())}}, 10, [&](const FRecordset& Batch)
		{
			++Batches;
			CHECK(Batch.IsSudo());
			CHECK(Base::Write(Batch, Batch.Env().Vals({{"comment", "in a batch under sudo"}})));
		});
		CHECK_EQ(Batches, 2);
		CHECK_EQ(std::string(Role.Get("comment").AsStr()), std::string("in a batch under sudo"));
		// What an app can write into its st_env (the uid, the flags) does not make it the system:
		// the host reads its own copy.
		Handle->uid = 1;
		Handle->flags = ST_ENV_SU;
		CHECK_ERROR(Refused, Base::Write(Role, Env.Vals({{"comment", "forged"}})));
		Env.Commit();
		// Nothing carries into the next environment of the same user.
		auto Next = Host::NewEnvAs(Bea);
		FEnv Later(Next.get());
		CHECK_ERROR(Refused, Base::Write(Later.Ref("base.group_user"), Later.Vals({{"comment", "next request"}})));
	});

	Run("create_uid and write_uid name the real user under sudo too, never what an st_env says", [&]
	{
		CHECK(Start(Storage("whosudo")));
		const st_id Bea = MakeUser("bea", {});
		st_id Ada = 0, Cy = 0, Dee = 0, Eve = 0;
		{
			auto Handle = Host::NewEnv();
			FEnv Env(Handle.get());
			Ada = Base::Create(Env["res.partner"], Env.Vals({{"name", "Ada"}})).Id();
			Env.Commit();
		}
		{
			auto Handle = Host::NewEnvAs(Bea);
			FEnv Env(Handle.get());
			CHECK(Base::Write(Env["res.partner"].Browse({Ada}).Sudo(), Env.Vals({{"email", "ada@example.com"}, {"write_uid", FValue::Ref(1)}})));
			Cy = Base::Create(Env["res.partner"].Sudo(), Env.Vals({{"name", "Cy"}, {"create_uid", FValue::Ref(1)}, {"write_uid", FValue::Ref(1)}})).Id();
			Handle->uid = 1; // an app writing its st_env's uid does not change who did the work
			Dee = Base::Create(Env["res.partner"].Sudo(), Env.Vals({{"name", "Dee"}})).Id();
			Env.Commit();
		}
		{
			auto Handle = Host::NewEnv();
			FEnv Env(Handle.get());
			Handle->uid = Bea; // nor the system's
			Eve = Base::Create(Env["res.partner"], Env.Vals({{"name", "Eve"}})).Id();
			Env.Commit();
		}
		auto Handle = Host::NewEnv(); // read back from storage
		FEnv Env(Handle.get());
		const FRecordset Partners = Env["res.partner"];
		CHECK_EQ(Partners.Browse({Ada}).Get("create_uid").AsInt(), int64_t(1));
		CHECK_EQ(Partners.Browse({Ada}).Get("write_uid").AsInt(), static_cast<int64_t>(Bea));
		for (const st_id Id : {Cy, Dee})
		{
			CHECK_EQ(Partners.Browse({Id}).Get("create_uid").AsInt(), static_cast<int64_t>(Bea));
			CHECK_EQ(Partners.Browse({Id}).Get("write_uid").AsInt(), static_cast<int64_t>(Bea));
		}
		CHECK_EQ(Partners.Browse({Eve}).Get("create_uid").AsInt(), int64_t(1));
	});

	Run("has_group: the roles a user holds and every role they are built on", [&]
	{
		CHECK(Start(Storage("hasgroup")));
		const st_id Bea = MakeUser("bea", {}), Cy = MakeUser("cy", {"base.group_erp_manager"});
		const auto Holds = [](st_id Uid, const char* Role)
		{
			auto Handle = Host::NewEnvAs(Uid);
			return FEnv(Handle.get()).HasGroup(Role);
		};
		for (const char* Role : {"base.group_system", "base.group_erp_manager", "base.group_user"})
		{
			CHECK(Holds(2, Role)); // admin holds Settings, built on Access Rights, built on Internal User
			CHECK(!Holds(Bea, Role));
		}
		CHECK(Holds(Cy, "base.group_erp_manager") && Holds(Cy, "base.group_user") && !Holds(Cy, "base.group_system"));
		CHECK(!Holds(2, "base.no_such_role") && !Holds(2, "base.main_company")); // not a role: held by no one
		auto Handle = Host::NewEnvAs(Cy);
		CHECK(!FEnv(Handle.get()).Sudo().HasGroup("base.group_system")); // sudo does not give roles
		auto System = Host::NewEnv();
		CHECK(!FEnv(System.get()).HasGroup("base.group_user")); // the system user holds none, and needs none
	});

	Run("check_access: the rights a user's roles give; a forbid wins over every allow; a remove stays with its role", [&]
	{
		CHECK(Start(Storage("rights")));
		CHECK(Install({"truled"}));
		st_id NoUsers = 0, Trimmed = 0, Retired = 0;
		{
			auto Handle = Host::NewEnv();
			FEnv Env(Handle.get());
			const FRecordset Access = Env["ir.model.access"], Groups = Env["res.groups"];
			const FValue UsersModel = FValue::Ref(Env.Ref("base.model_res_users").Id());
			NoUsers = Base::Create(Groups, Env.Vals({{"name", "NoUsers"}})).Id();
			Base::Create(Access, Env.Vals({{"name", "no reading users"}, {"model_id", UsersModel}, {"group_id", FValue::Ref(NoUsers)}, {"perm_read", true}, {"mode", "forbid"}}));
			Base::Create(Groups, Env.Vals({{"name", "Under"}, {"implied_ids", FValue::Ids({NoUsers})}}));
			Trimmed = Base::Create(Groups, Env.Vals({{"name", "Trimmed"}, {"implied_ids", FValue::Ids({Env.Ref("base.group_erp_manager").Id()})}})).Id();
			Base::Create(Access, Env.Vals({{"name", "no writing users"}, {"model_id", UsersModel}, {"group_id", FValue::Ref(Trimmed)}, {"perm_write", true}, {"mode", "remove"}}));
			const FValue RatesModel = FValue::Ref(Env.Ref("base.model_res_currency_rate").Id());
			Base::Create(Access, Env.Vals({{"name", "everyone reads rates"}, {"model_id", RatesModel}, {"perm_read", true}}));
			Base::Write(Env.Ref("base.user_admin"), Env.Vals({{"group_ids", FValue::Link(Groups.Browse({NoUsers}))}}));
			// Rows an administrator switched off (Odoo: "uncheck active to disable the ACL"): one on a role, one
			// for every user, and the only row of ir.cron. None of them counts, whatever the context says.
			Retired = Base::Create(Groups, Env.Vals({{"name", "Formerly writers"}})).Id();
			Base::Write(Base::Create(Access, Env.Vals({{"name", "write users (retired)"}, {"model_id", UsersModel}, {"group_id", FValue::Ref(Retired)}, {"perm_read", true}, {"perm_write", true}})) |
			                Base::Create(Access, Env.Vals({{"name", "everyone writes rates (retired)"}, {"model_id", RatesModel}, {"perm_read", true}, {"perm_write", true}})) |
			                Base::Create(Access, Env.Vals({{"name", "users read jobs (retired)"}, {"model_id", FValue::Ref(Env.Ref("base.model_ir_cron").Id())}, {"group_id", FValue::Ref(Env.Ref("base.group_user").Id())}, {"perm_read", true}})),
			            Env.Vals({{"active", false}}));
			Env.Commit();
		}
		const st_id Bea = MakeUser("bea", {}), Cy = MakeUser("cy", {"base.group_user"}), Dee = MakeUser("dee", {"base.group_erp_manager"});
		const st_id Eve = MakeUser("eve", {}), Fay = MakeUser("fay", {}), Gus = MakeUser("gus", {}), Hal = MakeUser("hal", {});
		{
			auto Handle = Host::NewEnv();
			FEnv Env(Handle.get());
			const FRecordset Users = Env["res.users"];
			Base::Write(Users.Browse({Eve}), Env.Vals({{"group_ids", FValue::Ids({Trimmed})}}));
			Base::Write(Users.Browse({Fay}), Env.Vals({{"group_ids", FValue::Ids({Trimmed, Env.Ref("base.group_erp_manager").Id()})}}));
			Base::Write(Users.Browse({Gus}), Env.Vals({{"group_ids", FValue::Ids({Base::Search(Env["res.groups"], FDomain{{"name", ST_EQ, "Under"}}).Id(), Env.Ref("base.group_system").Id()})}}));
			Base::Write(Users.Browse({Hal}), Env.Vals({{"group_ids", FValue::Ids({Retired})}}));
			Env.Commit();
		}
		// Whether the user may; with bArchivedToo the context asks searches for archived records too.
		const auto May = [](st_id Uid, const char* Model, EPerm Perm, bool bArchivedToo = false)
		{
			auto Handle = Host::NewEnvAs(Uid);
			FEnv Env(Handle.get());
			try
			{
				const FContextScope Scope = Env.WithContext({{"active_test", !bArchivedToo}});
				Env[Model].CheckAccess(Perm);
				return true;
			}
			catch (const FAccessError&)
			{
				return false;
			}
		};
		{
			auto Handle = Host::NewEnvAs(Bea);
			FEnv Env(Handle.get());
			CHECK_ERROR("you may not read User records (res.users)", Env["res.users"].CheckAccess(EPerm::Read));
			CHECK_ERROR("one operation", Env["res.users"].CheckAccess(EPerm::Read | EPerm::Write));
			Env["res.users"].Sudo().CheckAccess(EPerm::Unlink); // sudo: nothing is checked
			// The refusal is Odoo's AccessError, also when it comes back through an app's method; other errors are not.
			bool bAccess = false, bOther = false;
			try
			{
				Cast<FTRuled>(Env["t.ruled"]).CheckWritable();
			}
			catch (const FAccessError& Why)
			{
				bAccess = std::string(Why.what()).find("you may not write Ruled records (t.ruled)") != std::string::npos;
			}
			try
			{
				Env["res.users"].CheckAccess(EPerm::Read | EPerm::Write);
			}
			catch (const FAccessError&)
			{
			}
			catch (const FError&)
			{
				bOther = true;
			}
			CHECK(bAccess && bOther);
		}
		// Rows switched off give nothing, also when the context asks for archived records.
		for (const bool bArchivedToo : {false, true})
		{
			CHECK(!May(Hal, "res.users", EPerm::Write, bArchivedToo) && !May(Hal, "res.users", EPerm::Read, bArchivedToo));
			CHECK(!May(Bea, "res.currency.rate", EPerm::Write, bArchivedToo) && May(Bea, "res.currency.rate", EPerm::Read, bArchivedToo));
			CHECK(!May(Cy, "ir.cron", EPerm::Read, bArchivedToo) && May(Gus, "ir.cron", EPerm::Read, bArchivedToo)); // still nobody's: administrators only
		}
		CHECK(May(Cy, "res.users", EPerm::Read) && !May(Cy, "res.users", EPerm::Write));    // Internal User reads users
		CHECK(May(Dee, "res.users", EPerm::Write) && May(Dee, "res.users", EPerm::Unlink)); // Access Rights changes them
		// A forbid wins over every allow, an administrator's included, and reaches roles built on it.
		CHECK(!May(2, "res.users", EPerm::Read) && May(2, "res.users", EPerm::Write));
		CHECK(!May(Gus, "res.users", EPerm::Read) && May(Gus, "res.users", EPerm::Create));
		// A remove holds for its role and those built on it; another role held directly still gives it.
		CHECK(May(Eve, "res.users", EPerm::Read) && !May(Eve, "res.users", EPerm::Write) && May(Eve, "res.users", EPerm::Create));
		CHECK(May(Fay, "res.users", EPerm::Write));
		// A model nobody is given anything on: administrators only (base gives no row on scheduled jobs).
		CHECK(May(Gus, "ir.cron", EPerm::Write) && !May(Cy, "ir.cron", EPerm::Read) && !May(Dee, "ir.cron", EPerm::Read));
		// A row without a role is for every user.
		CHECK(May(Bea, "res.currency.rate", EPerm::Read) && !May(Bea, "res.currency.rate", EPerm::Write));
		auto System = Host::NewEnv();
		FEnv(System.get())["res.users"].CheckAccess(EPerm::Unlink); // the system: nothing is checked
	});

	Run("record rules declared next to a model's fields become ir.rule rows with Odoo's columns, switched on as the app says", [&]
	{
		CHECK(Start(Storage("rules")));
		CHECK(Install({"truled"}));
		const auto Look = [](const std::function<void(FEnv&)>& Body)
		{
			auto Handle = Host::NewEnv();
			FEnv Env(Handle.get());
			Body(Env);
		};
		st_id CompId = 0;
		Look([&](FEnv& Env)
		{
			const FRecordset Comp = Env.Ref("truled.t_ruled_comp"), Personal = Env.Ref("truled.t_ruled_personal");
			const FRecordset Quoted = Env.Ref("truled.t_ruled_quoted"), Nowhere = Env.Ref("truled.t_ruled_nowhere");
			CompId = Comp.Id();
			CHECK_EQ(Comp.Model(), std::string("ir.rule"));
			CHECK_EQ(std::string(Comp.Get("name").AsStr()), std::string("Records of the user's companies, or of none"));
			CHECK_EQ(Comp.Get("model_id").AsInt(), static_cast<int64_t>(Env.Ref("truled.model_t_ruled").Id()));
			CHECK_EQ(std::string(Comp.Get("domain_force").AsStr()), std::string(R"(['|', ('company_id', '=', False), ('company_id', 'in', company_ids)])"));
			CHECK(Comp.Get("global").AsBool() && Comp.Get("active").AsBool());
			for (const char* Perm : {"perm_read", "perm_write", "perm_create", "perm_unlink"})
			{
				CHECK(Comp.Get(Perm).AsBool());
			}
			CHECK_EQ(std::string(Personal.Get("domain_force").AsStr()), std::string("[('user_id', '=', user.id)]"));
			CHECK(!Personal.Get("global").AsBool());
			CHECK_EQ(Personal.Related("groups").Ids(), (std::vector<st_id>{Env.Ref("base.group_user").Id()}));
			CHECK_EQ(std::string(Quoted.Get("domain_force").AsStr()), std::string(R"(['&', '!', ('name', 'ilike', 'it\'s \\ done'), ('user_id.partner_id', '=', user.partner_id.id)])"));
			CHECK(!Quoted.Get("perm_read").AsBool() && Quoted.Get("perm_write").AsBool() && !Quoted.Get("perm_create").AsBool() && Quoted.Get("perm_unlink").AsBool());
			CHECK(Quoted.Related("groups").IsEmpty());
			CHECK_EQ(Env.Ref("base.group_erp_manager").Related("forbid_rule_ids").Ids(), (std::vector<st_id>{Quoted.Id()}));
			CHECK_EQ(std::string(Nowhere.Get("domain_force").AsStr()), std::string("[('state', '=', 'done'), ('company_id', '=', company_id)]"));
			CHECK(Nowhere.Related("groups").IsEmpty());
			CHECK_EQ(Base::Search(Env["ir.rule"], FDomain{{"model_id.model", ST_EQ, "t.ruled"}}).Num(), 4u);
			Base::Write(Comp, Env.Vals({{"name", "Changed by hand"}}));
			Env.Commit();
		});
		// The secrets, and what reads one through a link.
		Look([&](FEnv& Env)
		{
			const auto Flags = [&](const char* Model, const char* Field)
			{ return st_find_slot(Env[Model].Raw().cache->model, Detail::Intern(Field))->flags; };
			CHECK(Flags("res.users", "password") & ST_FF_SECRET);
			CHECK(Flags("res.users.apikeys", "key") & ST_FF_SECRET);
			CHECK(Flags("res.users.session", "token_hash") & ST_FF_SECRET);
			CHECK(Flags("t.ruled", "user_password") & ST_FF_SECRET);
			CHECK(!(Flags("res.users", "login") & ST_FF_SECRET) && !(Flags("t.ruled", "name") & ST_FF_SECRET));
		});
		// An upgrade puts the rows back as the code says, without making them twice.
		std::string Err;
		CHECK(Host::Upgrade({"truled"}, Err));
		Look([&](FEnv& Env)
		{
			CHECK_EQ(Env.Ref("truled.t_ruled_comp").Id(), CompId);
			CHECK_EQ(std::string(Env.Ref("truled.t_ruled_comp").Get("name").AsStr()), std::string("Records of the user's companies, or of none"));
			CHECK_EQ(Base::Search(Env["ir.rule"], FDomain{{"model_id.model", ST_EQ, "t.ruled"}}).Num(), 4u);
			CHECK_EQ(Env.Ref("truled.t_ruled_personal").Related("groups").Num(), 1u);
		});
		// The app leaves: its rules go, and the switches on them.
		CHECK(Host::Uninstall("truled", Err));
		Look([&](FEnv& Env)
		{
			CHECK(Base::Search(Env["ir.rule"], FDomain{{"model_id.model", ST_EQ, "t.ruled"}}).IsEmpty());
			CHECK(Base::Search(Env["ir.model.data"], FDomain{{"module", ST_EQ, "truled"}, {"model", ST_EQ, "ir.rule"}}).IsEmpty());
			CHECK_EQ(Env.Ref("base.group_user").Related("rule_groups").Ids(), Env.Ref("base.res_company_rule_employee").Ids()); // base's own stays
			CHECK(Env.Ref("base.group_erp_manager").Related("forbid_rule_ids").IsEmpty());
		});
	});

	Run("a record rule naming an unknown field, path or role, or taking a stand-in it cannot, fails the install, naming it", [&]
	{
		CHECK(Start(Storage("rulesbad")));
		const std::pair<const char*, const char*> Cases[] = {
			{"trulebad1", "record rule 'trulebad1.r' of model 't.trulebad1': model 't.trulebad1' has no field 'nope'"},
			{"trulebad2", "record rule 'trulebad2.r' of model 't.trulebad2': model 'res.users' has no field 'nope'"},
			{"trulebad3", "compares 'company_id' with a stand-in for the user it cannot take"},
			{"trulebad4", "the record rule 'trulebad4.r' is switched on for the role 'base.no_such_role', which is not a role of an installed app"},
			{"trulebad5", "the record rule 'trulebad5.missing' is switched on for the role 'base.group_user', but no installed app declares that rule"},
			{"trulebad6", "asks for archived records"},
			{"trulebad7", "is named 'a.b': a rule's key is its external id without the app, with no dot"},
			{"trulebad8", "for the role 'base.main_company', which is not a role of an installed app"},
		};
		for (const auto& [App, Expected] : Cases)
		{
			std::string Why;
			CHECK(!Install({App}, &Why));
			CHECK_EQ(Why.find(Expected) != std::string::npos ? std::string(Expected) : Why, std::string(Expected));
		}
		CHECK_EQ(Host::Installed(), (FStrings{"base"}));
		auto Handle = Host::NewEnv();
		FEnv Env(Handle.get());
		CHECK(Base::Search(Env["ir.rule"], FDomain()).Num() == 3 && Base::Search(Env["ir.model.data"], FDomain{{"model", ST_EQ, "ir.rule"}, {"module", ST_NE, "base"}}).IsEmpty()); // base's own; nothing of theirs was kept
	});

	Run("a record rule may compare a record's id with the user or the user's contact (Odoo's own-record rules)", [&]
	{
		CHECK(Start(Storage("ruleid")));
		std::string Why;
		CHECK(Install({"truleid"}, &Why));
		CHECK_EQ(Why, std::string());
		auto Handle = Host::NewEnv();
		FEnv Env(Handle.get());
		CHECK_EQ(std::string(Env.Ref("truleid.own_user").Get("domain_force").AsStr()), std::string("[('id', '=', user.id)]"));
		CHECK_EQ(std::string(Env.Ref("truleid.own_contact").Get("domain_force").AsStr()), std::string("[('id', '=', user.partner_id.id)]"));
	});

	Run("record rules come from C++ only: a data file that makes one fails the install, and nothing of it is kept", [&]
	{
		CHECK(Start(Storage("rulefile")));
		std::string Why;
		CHECK(!Install({"trulefile"}, &Why));
		const std::string Expected = "<record id=\"rule_from_file\">: record rules are declared in C++ next to the model's fields";
		CHECK_EQ(Why.find(Expected) != std::string::npos ? Expected : Why, Expected);
		CHECK_EQ(Host::Installed(), (FStrings{"base"}));
		auto Handle = Host::NewEnv();
		FEnv Env(Handle.get());
		CHECK(Base::Search(Env["ir.rule"], FDomain()).Num() == 3 && Base::Search(Env["ir.model.data"], FDomain{{"model", ST_EQ, "ir.rule"}, {"module", ST_NE, "base"}}).IsEmpty()); // base's own only
		CHECK(Env.Ref("trulefile.group_file", false).IsEmpty());
	});

	Run("a rule under an app's name that its code does not declare (an imported one) stays at an upgrade, and goes with the app", [&]
	{
		CHECK(Start(Storage("ruleundeclared")));
		CHECK(Install({"truled"}));
		st_id Imported = 0;
		{
			auto Handle = Host::NewEnv();
			FEnv Env(Handle.get());
			Imported = Base::Create(Env["ir.rule"], Env.Vals({{"name", "Imported from Odoo"}, {"model_id", FValue::Ref(Env.Ref("truled.model_t_ruled").Id())}, {"domain_force", "[('state', '=', 'x')]"}}))
			               .Id();
			Base::Create(Env["ir.model.data"], Env.Vals({{"module", "truled"}, {"name", "imported_rule"}, {"model", "ir.rule"}, {"res_id", static_cast<int64_t>(Imported)}, {"noupdate", true}}));
			Base::Write(Env.Ref("base.group_user"), Env.Vals({{"rule_groups", FValue::Link(Env["ir.rule"].Browse({Imported}))}}));
			Env.Commit();
		}
		std::string Err;
		CHECK(Host::Upgrade({"truled"}, Err));
		{
			auto Handle = Host::NewEnv();
			FEnv Env(Handle.get());
			CHECK_EQ(Env.Ref("truled.imported_rule", false).Id(), Imported);
			CHECK_EQ(std::string(Env.Ref("truled.imported_rule").Get("domain_force").AsStr()), std::string("[('state', '=', 'x')]"));
			const std::vector<st_id> On = Env.Ref("base.group_user").Related("rule_groups").Ids();
			CHECK(std::find(On.begin(), On.end(), Imported) != On.end());
			CHECK_EQ(Base::Search(Env["ir.rule"], FDomain{{"model_id.model", ST_EQ, "t.ruled"}}).Num(), 5u);
		}
		CHECK(Host::Uninstall("truled", Err));
		auto Handle = Host::NewEnv();
		FEnv Env(Handle.get());
		CHECK(Base::Search(Env["ir.rule"], FDomain{{"model_id.model", ST_EQ, "t.ruled"}}).IsEmpty());
	});

	Run("a rule switch an app's code gives goes when the app leaves, unless another installed app gives it too", [&]
	{
		CHECK(Start(Storage("ruleswitches")));
		CHECK(Install({"truled", "trulesw1", "trulesw2"}));
		const auto Switched = [](const char* Role, const char* Field, const char* Rule)
		{
			auto Handle = Host::NewEnv();
			FEnv Env(Handle.get());
			const std::vector<st_id> On = Env.Ref(Role).Related(Field).Ids();
			return std::find(On.begin(), On.end(), Env.Ref(Rule).Id()) != On.end();
		};
		const char* const Nowhere = "truled.t_ruled_nowhere";
		CHECK(Switched("base.group_system", "forbid_rule_ids", Nowhere) && Switched("base.group_user", "rule_groups", Nowhere));
		std::string Err;
		CHECK(Host::Uninstall("trulesw1", Err));
		CHECK_EQ(Err, std::string());
		CHECK(!Switched("base.group_system", "forbid_rule_ids", Nowhere));
		CHECK(Switched("base.group_user", "rule_groups", Nowhere)); // trulesw2 still gives it
		CHECK(Host::Uninstall("trulesw2", Err));
		CHECK(!Switched("base.group_user", "rule_groups", Nowhere));
		// truled's own switches stay with truled.
		CHECK(Switched("base.group_user", "rule_groups", "truled.t_ruled_personal") && Switched("base.group_erp_manager", "forbid_rule_ids", "truled.t_ruled_quoted"));
	});

	Run("a record rule's sentence is read in the reader's language, under the key its app declared it with", [&]
	{
		CHECK(Start(Storage("rulesentence")));
		CHECK(Install({"truled"}));
		auto Handle = Host::NewEnv();
		FEnv Env(Handle.get());
		const FRecordset Personal = Env.Ref("truled.t_ruled_personal"), Company = Env.Ref("truled.t_ruled_comp");
		const auto Clash = [&](const FRecordset& Rule)
		{
			Env.Atomic([&]
			{ Base::Create(Env["res.groups"], Env.Vals({{"name", "Both"}, {"rule_groups", FValue::Link(Rule)}, {"remove_rule_ids", FValue::Link(Rule)}})); });
		};
		CHECK_ERROR("both allows and removes the rule 'The user's own records'", Clash(Personal));
		{
			const FContextScope French = Env.WithContext({{"lang", "fr"}});
			CHECK_ERROR("both allows and removes the rule 'Les enregistrements de l'utilisateur'", Clash(Personal));
			// A sentence with no French text is given as it was written.
			CHECK_ERROR("the rule 'Records of the user's companies, or of none'", Clash(Company));
		}
		CHECK_ERROR("the rule 'The user's own records'", Clash(Personal));
	});

	Run("the stand-ins for the user are refused anywhere but a record rule", [&]
	{
		CHECK(Start(Storage("standins")));
		auto Handle = Host::NewEnv();
		FEnv Env(Handle.get());
		const FRecordset Partners = Env["res.partner"];
		const std::string Refused = "a stand-in for the user (UserId, UserPartner, UserCompany, UserCompanies), which only a record rule can hold";
		CHECK_ERROR(Refused, Base::Search(Partners, FDomain{{"parent_id", ST_EQ, Strata::UserCompany}}));
		CHECK_ERROR(Refused, Base::Search(Partners, FDomain{{"user_ids.partner_id", ST_EQ, Strata::UserPartner}}));
		CHECK_ERROR("takes a record id or a list of them", Base::Search(Partners, FDomain{{"parent_id", ST_IN, Strata::UserCompanies}}));
		CHECK_ERROR("takes a record id", Base::Search(Partners, FDomain{{"id", ST_EQ, Strata::UserId}}));
		CHECK_ERROR(Refused, Base::Create(Partners, Env.Vals({{"name", "Forged"}, {"parent_id", Strata::UserCompany}})));
		const FRecordset Ada = Base::Create(Partners, Env.Vals({{"name", "Ada"}}));
		CHECK_ERROR(Refused, Base::Write(Ada, Env.Vals({{"parent_id", Strata::UserCompany}})));
		CHECK(Ada.Get("parent_id").IsNull()); // not read as record 3
		CHECK(Base::Search(Partners, FDomain{{"name", ST_EQ, "Forged"}}).IsEmpty());
	});
}

// ---- enforcement: what a user may do and see, tried through every way in -------------------------

// The call must be refused as Odoo's AccessError (an FAccessError), with a message containing `Part`.
#define CHECK_ACCESS(Part, ...)                                                                             \
	do                                                                                                      \
	{                                                                                                       \
		++GChecks;                                                                                          \
		try                                                                                                 \
		{                                                                                                   \
			__VA_ARGS__;                                                                                    \
			Fail(__FILE__, __LINE__, "expected an access error containing '" + std::string(Part) + "'");    \
		}                                                                                                   \
		catch (const FAccessError& Caught)                                                                  \
		{                                                                                                   \
			if (std::string(Caught.what()).find(Part) == std::string::npos)                                 \
				Fail(__FILE__, __LINE__, std::string("wrong access error: ") + Caught.what());              \
		}                                                                                                   \
		catch (const FError& Caught)                                                                        \
		{                                                                                                   \
			Fail(__FILE__, __LINE__, std::string("refused, but not as an access error: ") + Caught.what()); \
		}                                                                                                   \
	} while (0)

// A vault with an owner, values that may be empty, and notes pointing at it: for rules over
// empty values, and for a link to a record the rules hide. It has no access rows, so only
// administrators reach it; the rules hold for them like for anyone.
struct FTVault : TModel<FTVault>
{
	static constexpr auto _name = "t.vault";
	static constexpr auto _description = "Vault";

	FChar Name = Char("name");
	FChar Tag = Char("tag");
	FChar Mark = Char("mark");
	FMany2one OwnerId = Many2one("owner_id", "res.users");
	FOne2many NoteIds = One2many("note_ids", "t.note", "vault_id");

	FRecordRule NotSecret = Rule("t_vault_not_secret", NSLOCTEXT("TVault", "NotSecret", "Vaults not tagged secret"), FDomain{{"tag", ST_NE, "secret"}}).Global();
	FRecordRule Own = Rule("t_vault_own", NSLOCTEXT("TVault", "Own", "The user's own vaults"), FDomain{{"owner_id", ST_EQ, Strata::UserId}}).OnFor({"base.group_user"});
	FRecordRule Marked = Rule("t_vault_marked", NSLOCTEXT("TVault", "Marked", "Vaults marked x"), FDomain{{"mark", ST_EQ, "x"}}).ForbidFor({"base.group_erp_manager"});
};
struct FTNote : TModel<FTNote>
{
	static constexpr auto _name = "t.note";
	static constexpr auto _description = "Note";

	FChar Name = Char("name");
	FMany2one VaultId = Many2one("vault_id", "t.vault");
};
STRATA_STATIC_APP(AppTvault, "tvault", "1.0", "")
{
	App.Register<FTNote, FTVault>();
}

// What the tests of hidden things add to a contact: a remark with a default, kept for the sales
// roles, and the parent's remark read through the link, which is kept with it. Then three fields
// kept from roles ("!"): from the sales roles, from the sales administrator among the sales
// roles, and from a role nobody holds. And a model whose records have several companies.
STRATA_STATIC_APP(AppThide, "thide", "1.0", "sale")
{
	App.Extend("res.partner").Field("t_remark", Char().Default("in house").Groups("sale.group_sale_salesman")).Field("t_parent_remark", Related("parent_id.t_remark"));
	App.Extend("res.partner").Field("t_house", Char().Groups("!sale.group_sale_salesman")).Field("t_floor", Char().Groups("sale.group_sale_salesman, ! sale.group_sale_manager")).Field("t_open", Char().Groups("!sale.group_no_such"));
	App.Extend("res.partner").Field("t_job", Many2one("ir.cron")); // a link to records only an administrator may read
	// A record of several companies with a link that must stay inside them.
	App.Model("t.shared").Field("name", Char()).Field("company_ids", Many2many("res.company")).Field("partner_id", Many2one("res.partner").CheckCompany());
}

// The ids of the sales world the tests below start from: two companies, one customer, four
// orders (the salesperson's own, a colleague's, nobody's, and one of the other company), and a
// user for each kind of reach.
struct FSalesWorld
{
	st_id CompanyA = 0, CompanyB = 0, Partner = 0;
	st_id Sal = 0, Sam = 0, Lea = 0, Max = 0, Bob = 0, Duo = 0, Nia = 0; // salespeople, all-documents, manager, the other company's, both companies, no role
	st_id Own = 0, Other = 0, Nobody = 0, Abroad = 0;                    // orders: Sal's, Sam's, nobody's (company A), Bob's (company B)
	st_id Salesman = 0, AllDocs = 0, Manager = 0, OrderModel = 0;        // roles and sale.order's ir.model row
};

static std::vector<st_id> Sorted(std::vector<st_id> Ids)
{
	std::sort(Ids.begin(), Ids.end());
	return Ids;
}

static void EnforcementTests(const std::string& Postgres)
{
	const auto Storage = [&](const char* Name)
	{ return Postgres.empty() ? std::string("memory") : FreshSchema(Postgres, Name); };
	static const bool bRegistered = []
	{
		std::string Err;
		if (!Host::RegisterStatic(&AppTvault, Err) || !Host::RegisterStatic(&AppThide, Err))
		{
			std::cout << "  register: " << Err << "\n";
		}
		return true;
	}();
	(void)bRegistered;

	// Runs `Body` as that user, or as the system, in an environment of its own.
	const auto As = [](st_id Uid, const std::function<void(FEnv&)>& Body)
	{
		auto Handle = Host::NewEnvAs(Uid);
		FEnv Env(Handle.get());
		Body(Env);
	};
	const auto AsSystem = [](const std::function<void(FEnv&)>& Body)
	{
		auto Handle = Host::NewEnv();
		FEnv Env(Handle.get());
		Body(Env);
	};
	const auto MakeUser = [](FEnv& Env, const char* Login, const std::vector<st_id>& Roles, st_id Company, const std::vector<st_id>& Companies)
	{
		return Base::Create(Env["res.users"], Env.Vals({{"name", Login}, {"login", Login}, {"group_ids", FValue::Ids(Roles)}, {"company_id", FValue::Ref(Company)}, {"company_ids", FValue::Ids(Companies)}})).Id();
	};
	const auto MakeOrder = [](FEnv& Env, const char* Name, st_id Partner, st_id User, st_id Company, double Extra, std::initializer_list<double> Prices)
	{
		const FRecordset Order = Base::Create(Env["sale.order"], Env.Vals({{"name", Name}, {"partner_id", FValue::Ref(Partner)}, {"user_id", User ? FValue::Ref(User) : FValue()}, {"company_id", FValue::Ref(Company)}, {"amount", Extra}}));
		for (const double Price : Prices)
		{
			Base::Create(Env["sale.order.line"], Env.Vals({{"name", "line"}, {"order_id", FValue::Ref(Order.Id())}, {"price", Price}}));
		}
		return Order.Id();
	};
	const auto Build = [&](const char* Name)
	{
		FSalesWorld W;
		if (!Start(Storage(Name)) || !Install({"sale", "loyalty", "tvault"}))
		{
			throw FError("the sales world could not be set up");
		}
		AsSystem([&](FEnv& Env)
		{
			W.CompanyA = Env.Ref("base.main_company").Id();
			W.CompanyB = Cast<FResCompany>(Env["res.company"]).Create({{"name", "Branch"}, {"currency_id", FValue::Ref(Env.Ref("base.USD").Id())}}).Id();
			W.Salesman = Env.Ref("sale.group_sale_salesman").Id();
			W.AllDocs = Env.Ref("sale.group_sale_salesman_all_leads").Id();
			W.Manager = Env.Ref("sale.group_sale_manager").Id();
			W.OrderModel = Env.Ref("sale.model_sale_order").Id();
			W.Partner = Base::Create(Env["res.partner"], Env.Vals({{"name", "Customer"}, {"credit_limit", 5000.0}})).Id();
			W.Sal = MakeUser(Env, "sal", {W.Salesman}, W.CompanyA, {W.CompanyA});
			W.Sam = MakeUser(Env, "sam", {W.Salesman}, W.CompanyA, {W.CompanyA});
			W.Lea = MakeUser(Env, "lea", {W.AllDocs}, W.CompanyA, {W.CompanyA});
			W.Max = MakeUser(Env, "max", {W.Manager}, W.CompanyA, {W.CompanyA});
			W.Bob = MakeUser(Env, "bob", {W.Salesman}, W.CompanyB, {W.CompanyB});
			W.Duo = MakeUser(Env, "duo", {W.AllDocs}, W.CompanyA, {W.CompanyA, W.CompanyB});
			W.Nia = MakeUser(Env, "nia", {}, W.CompanyA, {W.CompanyA});
			W.Own = MakeOrder(Env, "O-own", W.Partner, W.Sal, W.CompanyA, 0, {10, 5});
			W.Other = MakeOrder(Env, "O-other", W.Partner, W.Sam, W.CompanyA, 900, {100});
			W.Nobody = MakeOrder(Env, "O-nobody", W.Partner, 0, W.CompanyA, 0, {7});
			W.Abroad = MakeOrder(Env, "O-abroad", W.Partner, W.Bob, W.CompanyB, 0, {1000});
			Env.Commit();
		});
		return W;
	};
	// A role an administrator made: built on `Bases`, with one access row on sale.order in `Mode` for `Perm`.
	const auto MakeRole = [](FEnv& Env, const FSalesWorld& W, const char* Name, const std::vector<st_id>& Bases, const char* Mode, const char* Perm)
	{
		const st_id Role = Base::Create(Env["res.groups"], Env.Vals({{"name", Name}, {"implied_ids", FValue::Ids(Bases)}})).Id();
		if (Mode)
		{
			Base::Create(Env["ir.model.access"], Env.Vals({{"name", Name}, {"model_id", FValue::Ref(W.OrderModel)}, {"group_id", FValue::Ref(Role)}, {"mode", Mode}, {"perm_read", false}, {"perm_write", false}, {"perm_create", false}, {"perm_unlink", false}, {Perm, true}}));
		}
		return Role;
	};
	// The orders a user's search finds.
	const auto Finds = [&](st_id Uid)
	{
		std::vector<st_id> Ids;
		As(Uid, [&](FEnv& Env)
		{ Ids = Sorted(Base::Search(Env["sale.order"], FDomain()).Ids()); });
		return Ids;
	};
	const std::string OutOfReach = "does not exist, or you may not";

	Run("access: a user with no role is refused every way in, and a model nobody is given is the administrators' alone (A1, A2)", [&]
	{
		const FSalesWorld W = Build("norole");
		As(W.Nia, [&](FEnv& Env)
		{
			const FRecordset Orders = Env["sale.order"], One = Orders.Browse({W.Own});
			CHECK_ACCESS("you may not read Sales order records (sale.order)", Base::Search(Orders, FDomain()));
			CHECK_ACCESS("you may not read", Base::SearchCount(Orders, FDomain()));
			CHECK_ACCESS("you may not read", One.Get("name"));
			CHECK_ACCESS("you may not read", One.Get(Sale::Amount));
			CHECK_ACCESS("you may not read", One.Get("total_amount"));
			CHECK_ACCESS("you may not read", One.Get("partner_email"));
			CHECK_ACCESS("you may not read", One.Related("line_ids"));
			CHECK_ACCESS("you may not read", One.Related("partner_id"));
			CHECK_ACCESS("you may not read", One.Sum(Sale::Amount));
			CHECK_ACCESS("you may not read", Orders.ReadGroup(FDomain(), {}, {"__count"}));
			CHECK_ACCESS("you may not read", Orders.ForEachBatch(FDomain(), 10, [](const FRecordset&) {}));
			CHECK_ACCESS("you may not read", Base::NameSearch(Orders, "O", FDomain(), 10));
			CHECK_ACCESS("you may not read", One.Exists());
			CHECK_ACCESS("you may not", Base::Create(Orders, Env.Vals({{"partner_id", FValue::Ref(W.Partner)}})));
			CHECK_ACCESS("you may not create", Orders.CreateMany({Env.Vals({{"name", "X"}, {"partner_id", FValue::Ref(W.Partner)}})}));
			CHECK_ACCESS("you may not write", Base::Write(One, Env.Vals({{"amount", 1.0}})));
			CHECK_ACCESS("you may not unlink", Base::Unlink(One));
			CHECK_ACCESS("you may not", Base::Copy(One, Env.Vals({})));
			CHECK_ACCESS("you may not", Sale::Confirm(One));
			CHECK_ACCESS("you may not", Sale::Total(One));
			CHECK_ACCESS("(res.partner)", Env["res.partner"].Browse({W.Partner}).Get("name"));
			CHECK_ACCESS("(sale.order.line)", Base::Search(Env["sale.order.line"], FDomain{{"order_id.name", ST_EQ, "O-own"}}));
		});
		// Nothing the refused calls tried was kept.
		AsSystem([&](FEnv& Env)
		{
			CHECK_EQ(Base::SearchCount(Env["sale.order"], FDomain()), int64_t(4));
			CHECK_EQ(Env["sale.order"].Browse({W.Own}).Get("amount").AsFloat(), 0.0);
		});
		// Scheduled jobs and the test's vaults have no access rows: an administrator works with
		// them, nobody else does, whatever else they may do.
		As(2, [&](FEnv& Env)
		{
			CHECK(Base::SearchCount(Env["ir.cron"], FDomain()) >= 0);
			CHECK(!Base::Create(Env["t.note"], Env.Vals({{"name", "an administrator's"}})).IsEmpty());
		});
		for (const st_id Uid : {W.Lea, W.Max})
		{
			As(Uid, [&](FEnv& Env)
			{
				CHECK_ACCESS("(ir.cron)", Base::Search(Env["ir.cron"], FDomain()));
				CHECK_ACCESS("you may not create Note records (t.note)", Base::Create(Env["t.note"], Env.Vals({{"name", "x"}})));
				CHECK_ACCESS("(ir.model.data)", Base::Search(Env["ir.model.data"], FDomain()));
				CHECK(!Env.Ref("base.main_company").IsEmpty()); // an external id is still found: the lookup is the system's
			});
		}
	});

	Run("access: records the rules hide are in no search, count, sum, batch or name search, and each company's stay its own (B1, B11, X2)", [&]
	{
		const FSalesWorld W = Build("hidden");
		CHECK_EQ(Finds(W.Sal), Sorted({W.Own, W.Nobody})); // their own, and nobody's
		CHECK_EQ(Finds(W.Sam), Sorted({W.Other, W.Nobody}));
		CHECK_EQ(Finds(W.Lea), Sorted({W.Own, W.Other, W.Nobody})); // all of company A
		CHECK_EQ(Finds(W.Max), Sorted({W.Own, W.Other, W.Nobody}));
		CHECK_EQ(Finds(W.Bob), (std::vector<st_id>{W.Abroad}));               // company B's salesperson: nothing of A
		CHECK_EQ(Finds(W.Duo), Sorted({W.Own, W.Other, W.Nobody, W.Abroad})); // works in both
		As(W.Sal, [&](FEnv& Env)
		{
			const FRecordset Orders = Env["sale.order"];
			CHECK_EQ(Base::SearchCount(Orders, FDomain()), int64_t(2));
			const auto Total = Orders.ReadGroup(FDomain(), {}, {"__count", "total_amount:sum"});
			CHECK_EQ(Total.size(), size_t(1));
			CHECK_EQ(Total[0][0].AsInt(), int64_t(2));
			CHECK_EQ(Total[0][1].AsFloat(), 22.0);
			CHECK_EQ(Orders.ReadGroup(FDomain(), {"user_id"}, {"__count"}).size(), size_t(2));
			uint32_t Batched = 0;
			Orders.ForEachBatch(FDomain(), 1, [&](const FRecordset& Batch)
			{
				Batched += Batch.Num();
				CHECK(!Batch.Contains(W.Other) && !Batch.Contains(W.Abroad));
			});
			CHECK_EQ(Batched, 2u);
			CHECK_EQ(Sorted(Base::NameSearch(Orders, "O-", FDomain(), 100).Ids()), Sorted({W.Own, W.Nobody}));
			// Asking for a hidden record by what it is finds nothing.
			CHECK(Base::Search(Orders, FDomain{{"id", ST_EQ, static_cast<int64_t>(W.Other)}}).IsEmpty());
			CHECK(Base::Search(Orders, FDomain{{"name", ST_EQ, "O-other"}}).IsEmpty());
			CHECK(Base::Search(Orders, FDomain{{"id", ST_IN, FValue::Ids({W.Other, W.Abroad})}}.WithArchived()).IsEmpty());
			CHECK(Base::Search(Orders, FDomain{{"user_id", ST_EQ, FValue::Ref(W.Sam)}} || FDomain{{"company_id", ST_EQ, FValue::Ref(W.CompanyB)}}).IsEmpty());
			CHECK_EQ(Base::SearchCount(Orders, !FDomain{{"id", ST_EQ, static_cast<int64_t>(W.Own)}}), int64_t(1));
			CHECK_EQ(Base::SearchCount(Env["sale.order.line"], FDomain()), int64_t(3)); // a line goes with its order
		});
		// The context's company must be one of the user's; with it, the same records are seen.
		As(W.Duo, [&](FEnv& Env)
		{
			const FContextScope Scope = Env.WithContext({{"company_id", FValue::Ref(W.CompanyB)}});
			CHECK_EQ(Base::SearchCount(Env["sale.order"], FDomain()), int64_t(4));
		});
		// The loyalty app's rule, as its library declares it: a card is seen by who handed it out.
		st_id Theirs = 0, Mine = 0, Loy = 0;
		AsSystem([&](FEnv& Env)
		{
			Theirs = Base::Create(Env["loyalty.card"], Env.Vals({{"name", "Cy"}, {"points", 5}})).Id();
			Loy = MakeUser(Env, "loy", {Env.Ref("loyalty.group_loyalty_user").Id()}, W.CompanyA, {W.CompanyA});
			Env.Commit();
		});
		As(W.Sal, [&](FEnv& Env)
		{ CHECK_ACCESS("(loyalty.card)", Base::Search(Env["loyalty.card"], FDomain())); });
		As(Loy, [&](FEnv& Env)
		{
			const FRecordset Cards = Env["loyalty.card"];
			Mine = Base::Create(Cards, Env.Vals({{"name", "Lo"}, {"points", 3}})).Id();
			Env.Commit();
			CHECK_EQ(Base::Search(Cards, FDomain()).Ids(), (std::vector<st_id>{Mine}));
			CHECK_EQ(std::string(Cards.Browse({Mine}).Get("label").AsStr()), std::string("Lo (3)"));
			CHECK_ACCESS(OutOfReach, Cards.Browse({Theirs}).Get("points"));
			// A search on a model they may read (contacts) cannot look into one they may not (orders).
			CHECK_ERROR("model 'res.partner' has no field 'order_ids'", Base::Search(Env["res.partner"], FDomain{{"order_ids.name", ST_EQ, "O-own"}}));
			CHECK_ACCESS(OutOfReach, Base::Write(Cards.Browse({Theirs}), Env.Vals({{"points", 99}})));
		});
		As(2, [&](FEnv& Env)
		{ CHECK_EQ(Sorted(Base::Search(Env["loyalty.card"], FDomain()).Ids()), Sorted({Theirs, Mine})); });
	});

	Run("access: reading a hidden record by its id is refused like reading one that does not exist; holding it is not (B2)", [&]
	{
		const FSalesWorld W = Build("byid");
		const auto Without = [](std::string Text, st_id Id)
		{
			const std::string Number = "(" + std::to_string(Id) + ")";
			const size_t At = Text.find(Number);
			return At == std::string::npos ? Text : Text.replace(At, Number.size(), "(#)");
		};
		As(W.Sal, [&](FEnv& Env)
		{
			const FRecordset Orders = Env["sale.order"];
			const FRecordset Both = Orders.Browse({W.Own, W.Other}); // holding a hidden record refuses nothing
			CHECK_EQ(Both.Num(), 2u);
			CHECK_EQ(std::string(Both[0].Get("name").AsStr()), std::string("O-own"));
			std::string Hidden, Missing;
			try
			{
				Both[1].Get("name");
			}
			catch (const FAccessError& Why)
			{
				Hidden = Why.what();
			}
			try
			{
				Orders.Browse({999999}).Get("name");
			}
			catch (const FAccessError& Why)
			{
				Missing = Why.what();
			}
			CHECK(!Hidden.empty() && Hidden.find("O-other") == std::string::npos);
			CHECK_EQ(Without(Hidden, W.Other), Without(Missing, 999999));
			CHECK_EQ(Orders.Browse({W.Other, 999999, W.Own}).Exists().Ids(), (std::vector<st_id>{W.Own}));
			// Every way of reading one value of it.
			const FRecordset Theirs = Both[1];
			CHECK_ACCESS(OutOfReach, Theirs.Get(Sale::Amount));
			CHECK_ACCESS(OutOfReach, Theirs.Get("total_amount"));  // stored, worked out
			CHECK_ACCESS(OutOfReach, Theirs.Get("partner_email")); // read through a link
			CHECK_ACCESS(OutOfReach, Theirs.Get("user_id"));
			CHECK_ACCESS(OutOfReach, Theirs.Related("line_ids"));
			CHECK_ACCESS(OutOfReach, Theirs.Related("partner_id"));
			CHECK_ACCESS(OutOfReach, Theirs.Get("line_ids"));
			CHECK_ACCESS(OutOfReach, Both.Sum(Sale::TotalAmount)); // a sum over a set with a hidden record in it
			CHECK_ACCESS(OutOfReach, Both.Sum(Sale::Amount));
			CHECK_ACCESS(OutOfReach, Base::Copy(Theirs, Env.Vals({})));
			CHECK_EQ(Both[0].Sum(Sale::Amount), 0.0);
			// A read that failed did not leave the record readable.
			CHECK_ACCESS(OutOfReach, Theirs.Get("name"));
		});
		// To the system a missing record is just missing.
		AsSystem([&](FEnv& Env)
		{ CHECK_ERROR("record sale.order(999999) does not exist", Env["sale.order"].Browse({999999}).Get("name")); });
	});

	Run("access: a search cannot look through a link at records the rules hide; a list shows the readable ones; a hidden target is an id and no more (B3, B4)", [&]
	{
		const FSalesWorld W = Build("links");
		st_id Mine = 0, Theirs = 0, OnMine = 0, OnTheirs = 0;
		AsSystem([&](FEnv& Env)
		{
			Mine = Base::Create(Env["t.vault"], Env.Vals({{"name", "mine"}, {"owner_id", FValue::Ref(2)}})).Id();
			Theirs = Base::Create(Env["t.vault"], Env.Vals({{"name", "theirs"}, {"owner_id", FValue::Ref(W.Sal)}})).Id();
			OnMine = Base::Create(Env["t.note"], Env.Vals({{"name", "on mine"}, {"vault_id", FValue::Ref(Mine)}})).Id();
			OnTheirs = Base::Create(Env["t.note"], Env.Vals({{"name", "on theirs"}, {"vault_id", FValue::Ref(Theirs)}})).Id();
			Env.Commit();
		});
		As(W.Sal, [&](FEnv& Env)
		{
			const FRecordset Partners = Env["res.partner"];
			const std::vector<st_id> Customer{W.Partner};
			// The customer has a hidden order with an extra amount of 900, sold by sam: none of it can be found out.
			CHECK(Base::Search(Partners, FDomain{{"order_ids.amount", ST_GT, 500.0}}).IsEmpty());
			CHECK(Base::Search(Partners, FDomain{{"order_ids.name", ST_EQ, "O-other"}}).IsEmpty());
			CHECK(Base::Search(Partners, FDomain{{"order_ids.user_id.login", ST_EQ, "sam"}}).IsEmpty());
			CHECK(Base::Search(Partners, FDomain{{"order_ids.line_ids.price", ST_GE, 100.0}}).IsEmpty());
			CHECK(Base::Search(Partners, FDomain{{"order_ids", ST_IN, FValue::Ids({W.Other, W.Abroad})}}).IsEmpty());
			CHECK(Base::Search(Env["sale.order.line"], FDomain{{"order_id.name", ST_EQ, "O-other"}}).IsEmpty());
			CHECK(Base::Search(Env["sale.order.line"], FDomain{{"order_id", ST_EQ, FValue::Ref(W.Other)}}).IsEmpty());
			// What they may read is found the same ways.
			CHECK_EQ(Base::Search(Partners, FDomain{{"order_ids.name", ST_EQ, "O-own"}}).Ids(), Customer);
			CHECK_EQ(Base::Search(Partners, FDomain{{"order_ids.line_ids.price", ST_EQ, 7.0}}).Ids(), Customer);
			CHECK_EQ(Base::Search(Partners, FDomain{{"order_ids", ST_IN, FValue::Ids({W.Other, W.Own})}}).Ids(), Customer);
			// The customer's list of orders shows the readable ones, however it is read.
			CHECK_EQ(Sorted(Partners.Browse({W.Partner}).Related("order_ids").Ids()), Sorted({W.Own, W.Nobody}));
			CHECK_EQ(Partners.Browse({W.Partner}).Related("order_ids").Sum(Sale::TotalAmount), 22.0);
		});
		As(W.Lea, [&](FEnv& Env)
		{
			CHECK_EQ(Base::Search(Env["res.partner"], FDomain{{"order_ids.amount", ST_GT, 500.0}}).Ids(), (std::vector<st_id>{W.Partner}));
			CHECK_EQ(Sorted(Env["res.partner"].Browse({W.Partner}).Related("order_ids").Ids()), Sorted({W.Own, W.Other, W.Nobody}));
		});
		AsSystem([&](FEnv& Env)
		{ CHECK_EQ(Env["res.partner"].Browse({W.Partner}).Related("order_ids").Num(), 4u); });
		// A note on someone else's vault: the administrator reads the note, and gets the vault's id from it, no more.
		As(2, [&](FEnv& Env)
		{
			const FRecordset Notes = Env["t.note"];
			CHECK_EQ(std::string(Notes.Browse({OnMine}).Related("vault_id").Get("name").AsStr()), std::string("mine"));
			const FRecordset Target = Notes.Browse({OnTheirs}).Related("vault_id");
			CHECK_EQ(Target.Id(), Theirs);
			CHECK_ACCESS(OutOfReach, Target.Get("name"));
			CHECK_ACCESS(OutOfReach, Target.Related("note_ids"));
			CHECK(Base::Search(Notes, FDomain{{"vault_id.name", ST_EQ, "theirs"}}).IsEmpty());
			CHECK_EQ(Base::Search(Notes, FDomain{{"vault_id.name", ST_EQ, "mine"}}).Ids(), (std::vector<st_id>{OnMine}));
			CHECK_EQ(std::string(Target.Sudo().Get("name").AsStr()), std::string("theirs")); // sudo is how code shows its name
		});
	});

	Run("access: a hidden record cannot be changed or deleted, one out of reach cannot be made, and a write is checked before the change only (B5, B6, B7)", [&]
	{
		const FSalesWorld W = Build("writes");
		st_id Del = 0, Made = 0;
		AsSystem([&](FEnv& Env) { // a salesperson who may also delete: the rules still say which orders
			Del = MakeUser(Env, "del", {MakeRole(Env, W, "Deleter", {W.Salesman}, "allow", "perm_unlink")}, W.CompanyA, {W.CompanyA});
			Env.Commit();
		});
		As(W.Sal, [&](FEnv& Env)
		{
			const FRecordset Orders = Env["sale.order"], Own = Orders.Browse({W.Own});
			const FValue Customer = FValue::Ref(W.Partner);
			CHECK_ACCESS(OutOfReach + " change it", Base::Write(Orders.Browse({W.Other}), Env.Vals({{"amount", 1.0}})));
			CHECK_ACCESS(OutOfReach, Base::Write(Orders.Browse({W.Own, W.Other}), Env.Vals({{"amount", 1.0}}))); // one hidden among them: none is written
			CHECK_ACCESS(OutOfReach, Base::Write(Orders.Browse({W.Abroad}), Env.Vals({{"company_id", FValue::Ref(W.CompanyA)}})));
			CHECK_ACCESS(OutOfReach, Sale::Confirm(Orders.Browse({W.Other}))); // a method's own write is checked (B13)
			CHECK_ACCESS("you may not unlink", Base::Unlink(Own));             // salespeople delete nothing
			CHECK(Base::Write(Own, Env.Vals({{"amount", 3.0}})));
			// A new order must be one they may make: not a colleague's, not the other company's.
			CHECK_ACCESS("you may not create this Sales order record", Base::Create(Orders, Env.Vals({{"partner_id", Customer}, {"user_id", FValue::Ref(W.Sam)}})));
			CHECK_ACCESS("you may not create", Base::Create(Orders, Env.Vals({{"partner_id", Customer}, {"company_id", FValue::Ref(W.CompanyB)}})));
			CHECK_ACCESS("you may not create", Orders.CreateMany({Env.Vals({{"partner_id", Customer}}), Env.Vals({{"partner_id", Customer}, {"user_id", FValue::Ref(W.Sam)}})})); // all, or none
			{
				const FContextScope Scope = Env.WithContext({{"default_user_id", FValue::Ref(W.Sam)}});
				CHECK_ACCESS("you may not create", Base::Create(Orders, Env.Vals({{"partner_id", Customer}})));
			}
			{ // working "for" a company that is not theirs is refused wherever the company is asked for
				const FContextScope Scope = Env.WithContext({{"company_id", FValue::Ref(W.CompanyB)}});
				CHECK_ACCESS("is not one of the companies you work in", Base::Create(Orders, Env.Vals({{"partner_id", Customer}})));
				CHECK_ACCESS("is not one of the companies you work in", Env.Company());
			}
			const FRecordset New = Base::Create(Orders, Env.Vals({{"partner_id", Customer}, {"line_ids", FCommand::List({FCommand::Create(Env.Vals({{"name", "pen"}, {"price", 2.0}}))})}}));
			Made = New.Id();
			CHECK_EQ(New.Get("user_id").AsInt(), static_cast<int64_t>(W.Sal)); // theirs by default
			CHECK_EQ(New.Get("company_id").AsInt(), static_cast<int64_t>(W.CompanyA));
			const FRecordset Two = Orders.CreateMany({Env.Vals({{"partner_id", Customer}}), Env.Vals({{"partner_id", Customer}})});
			CHECK_EQ(Two.Num(), 2u);
			// As in Odoo, a write is checked before the change only: they may hand an order of theirs
			// to a colleague, and it is out of their reach from then on.
			const FRecordset Given = Two[0];
			CHECK(Base::Write(Given, Env.Vals({{"user_id", FValue::Ref(W.Sam)}})));
			CHECK(Base::Search(Orders, FDomain{{"id", ST_EQ, static_cast<int64_t>(Given.Id())}}).IsEmpty());
			CHECK_ACCESS(OutOfReach + " change it", Base::Write(Given, Env.Vals({{"user_id", FValue::Ref(W.Sal)}})));
			Env.Commit();
		});
		As(Del, [&](FEnv& Env)
		{
			const FRecordset Orders = Env["sale.order"];
			CHECK_ACCESS(OutOfReach + " delete it", Base::Unlink(Orders.Browse({W.Other})));
			CHECK_ACCESS(OutOfReach, Base::Unlink(Orders.Browse({W.Nobody, W.Other})));
			CHECK(Base::Unlink(Orders.Browse({W.Nobody}))); // nobody's is in reach, and its lines go with it
			Env.Commit();
		});
		AsSystem([&](FEnv& Env) { // what was refused left nothing, read back from storage
			const FRecordset Orders = Env["sale.order"];
			CHECK_EQ(Base::SearchCount(Orders, FDomain()), int64_t(6)); // 4, less nobody's, plus the three sal made
			const FRecordset Other = Orders.Browse({W.Other}), Own = Orders.Browse({W.Own});
			CHECK_EQ(Other.Get("amount").AsFloat(), 900.0);
			CHECK_EQ(std::string(Other.Get("state").AsStr()), std::string("draft"));
			CHECK_EQ(Own.Get("user_id").AsInt(), static_cast<int64_t>(W.Sal));
			CHECK_EQ(Own.Get("company_id").AsInt(), static_cast<int64_t>(W.CompanyA));
			CHECK_EQ(Own.Get("amount").AsFloat(), 3.0);
			CHECK_EQ(Orders.Browse({W.Abroad}).Get("company_id").AsInt(), static_cast<int64_t>(W.CompanyB));
			CHECK_EQ(Orders.Browse({Made}).Get("total_amount").AsFloat(), 2.0);
			CHECK(Base::Search(Env["sale.order.line"], FDomain{{"order_id", ST_EQ, FValue::Ref(W.Nobody)}}).IsEmpty());
			CHECK_EQ(Base::SearchCount(Orders, FDomain{{"user_id", ST_EQ, FValue::Ref(W.Sam)}, {"id", ST_NE, static_cast<int64_t>(W.Other)}}), int64_t(1)); // the one sal handed over
		});
	});

	Run("access: a forbid wins over every allow, a remove stays with its role, and a rule forbidden to a role takes its records out (A3, A4, B10)", [&]
	{
		const FSalesWorld W = Build("combine");
		st_id Ina = 0, Nod = 0, Nod2 = 0, Jus = 0, Jus2 = 0, Lok = 0, Intern = 0;
		AsSystem([&](FEnv& Env)
		{
			const st_id Personal = Env.Ref("sale.sale_order_personal_rule").Id(), Confirmed = Env.Ref("sale.sale_order_confirmed").Id();
			Intern = MakeRole(Env, W, "Intern", {W.Salesman}, "forbid", "perm_create");
			const st_id NoDelete = MakeRole(Env, W, "NoDelete", {W.Manager}, "remove", "perm_unlink");
			const st_id JustAll = MakeRole(Env, W, "JustAll", {W.Salesman}, nullptr, nullptr);
			Base::Write(Env["res.groups"].Browse({JustAll}), Env.Vals({{"remove_rule_ids", FValue::Ids({Personal})}}));
			const st_id Locked = MakeRole(Env, W, "Locked", {}, nullptr, nullptr);
			Base::Write(Env["res.groups"].Browse({Locked}), Env.Vals({{"forbid_rule_ids", FValue::Ids({Confirmed})}}));
			Ina = MakeUser(Env, "ina", {Intern, W.Manager}, W.CompanyA, {W.CompanyA});
			Nod = MakeUser(Env, "nod", {NoDelete}, W.CompanyA, {W.CompanyA});
			Nod2 = MakeUser(Env, "nod2", {NoDelete, W.Manager}, W.CompanyA, {W.CompanyA});
			Jus = MakeUser(Env, "jus", {JustAll}, W.CompanyA, {W.CompanyA});
			Jus2 = MakeUser(Env, "jus2", {JustAll, W.Salesman}, W.CompanyA, {W.CompanyA});
			Lok = MakeUser(Env, "lok", {W.Manager, Locked}, W.CompanyA, {W.CompanyA});
			Base::Write(Env["sale.order"].Browse({W.Other}), Env.Vals({{"state", "sale"}})); // one confirmed order
			Env.Commit();
		});
		const auto NewOrder = [&](FEnv& Env)
		{ return Base::Create(Env["sale.order"], Env.Vals({{"partner_id", FValue::Ref(W.Partner)}})); };
		// Intern forbids making orders: holding Manager as well does not give it back, but gives the rest.
		As(Ina, [&](FEnv& Env)
		{
			CHECK_ACCESS("you may not create Sales order records", NewOrder(Env));
			CHECK(Base::Write(Env["sale.order"].Browse({W.Own}), Env.Vals({{"amount", 1.0}})));
		});
		// A role built on Intern cannot be given what Intern forbids.
		As(2, [&](FEnv& Env)
		{
			const st_id Plus = Base::Create(Env["res.groups"], Env.Vals({{"name", "InternPlus"}, {"implied_ids", FValue::Ids({Intern})}})).Id();
			CHECK_ERROR("forbidden by", Base::Create(Env["ir.model.access"], Env.Vals({{"name", "back in"}, {"model_id", FValue::Ref(W.OrderModel)}, {"group_id", FValue::Ref(Plus)}, {"perm_create", true}})));
		});
		// NoDelete takes deleting away from what it is built on; Manager held directly still gives it.
		As(Nod, [&](FEnv& Env)
		{
			CHECK(Base::Write(Env["sale.order"].Browse({W.Nobody}), Env.Vals({{"amount", 2.0}})));
			CHECK_ACCESS("you may not unlink Sales order records", Base::Unlink(Env["sale.order"].Browse({W.Nobody})));
		});
		As(Nod2, [&](FEnv& Env)
		{ CHECK(Base::Unlink(NewOrder(Env))); });
		// JustAll takes the "own orders" rule off: with no rule switched on, the company's orders are all in reach.
		// Holding Salesman as well switches it on again (Odoo: the rules of all held roles, one of them enough).
		CHECK_EQ(Finds(Jus), Sorted({W.Own, W.Other, W.Nobody}));
		CHECK_EQ(Finds(Jus2), (std::vector<st_id>{W.Nobody}));
		// "Confirmed orders" forbidden to Locked: its holders read them, and change or delete only the others.
		As(Lok, [&](FEnv& Env)
		{
			const FRecordset Orders = Env["sale.order"];
			CHECK_EQ(Sorted(Base::Search(Orders, FDomain()).Ids()), Sorted({W.Own, W.Other, W.Nobody}));
			CHECK_EQ(std::string(Orders.Browse({W.Other}).Get("state").AsStr()), std::string("sale"));
			CHECK_ACCESS(OutOfReach + " change it", Base::Write(Orders.Browse({W.Other}), Env.Vals({{"amount", 1.0}})));
			CHECK_ACCESS("sale.order(" + std::to_string(W.Other) + ")", Base::Write(Orders.Browse({W.Own, W.Other}), Env.Vals({{"amount", 1.0}}))); // names the one in the way
			CHECK_ACCESS(OutOfReach + " delete it", Base::Unlink(Orders.Browse({W.Other})));
			CHECK(Base::Write(Orders.Browse({W.Own}), Env.Vals({{"amount", 4.0}})));
			CHECK(Sale::Confirm(Orders.Browse({W.Own})));                                                              // a draft may be confirmed: the check is before the change
			CHECK_ACCESS(OutOfReach + " change it", Base::Write(Orders.Browse({W.Own}), Env.Vals({{"amount", 5.0}}))); // and is then out of their hands
			CHECK_EQ(std::string(Orders.Browse({W.Own}).Get("state").AsStr()), std::string("sale"));
			CHECK(Base::Unlink(NewOrder(Env)));
		});
		As(W.Max, [&](FEnv& Env)
		{ CHECK(Base::Write(Env["sale.order"].Browse({W.Other}), Env.Vals({{"amount", 901.0}}))); }); // not Locked: the rule is off for them
	});

	Run("access: a change to a role reaches its holders at once, in requests already open too, and not before it is committed (A5)", [&]
	{
		const FSalesWorld W = Build("regen");
		st_id Jobs = 0;
		auto Open = Host::NewEnvAs(W.Sal); // a request that stays open across the changes
		FEnv Sal(Open.get());
		CHECK_ACCESS("(ir.cron)", Base::Search(Sal["ir.cron"], FDomain()));
		AsSystem([&](FEnv& Env)
		{
			Jobs = Base::Create(Env["res.groups"], Env.Vals({{"name", "Jobs"}})).Id();
			Base::Create(Env["ir.model.access"], Env.Vals({{"name", "jobs"}, {"model_id", FValue::Ref(Env.Ref("base.model_ir_cron").Id())}, {"group_id", FValue::Ref(Jobs)}, {"perm_read", true}}));
			Base::Write(Env["res.users"].Browse({W.Sal}), Env.Vals({{"group_ids", FValue::Link(Env["res.groups"].Browse({Jobs}))}}));
			CHECK_ACCESS("(ir.cron)", Base::Search(Sal["ir.cron"], FDomain())); // not committed: nobody else sees it
			Env.Commit();
		});
		CHECK(Base::SearchCount(Sal["ir.cron"], FDomain()) >= 0); // no restart, no new request
		// An administrator's own uncommitted change counts for the administrator's request, and is gone with a rollback.
		As(2, [&](FEnv& Env)
		{
			CHECK(Base::SearchCount(Env["sale.order"], FDomain()) > 0);
			const FRecordset Blind = Base::Create(Env["res.groups"], Env.Vals({{"name", "Blind"}}));
			Base::Create(Env["ir.model.access"], Env.Vals({{"name", "no orders"}, {"model_id", FValue::Ref(W.OrderModel)}, {"group_id", FValue::Ref(Blind.Id())}, {"mode", "forbid"}, {"perm_read", true}}));
			CHECK(Base::SearchCount(Env["sale.order"], FDomain()) > 0); // a role nobody holds changes nothing
			Base::Write(Env["res.users"].Browse({2, W.Max}), Env.Vals({{"group_ids", FValue::Link(Blind)}}));
			CHECK_ACCESS("you may not read Sales order records", Base::Search(Env["sale.order"], FDomain()));
			if (!Postgres.empty())
			{ // what is not committed is nobody else's (the store in memory does not keep transactions apart)
				CHECK_EQ(Finds(W.Max).size(), size_t(3));
			}
			Env.Rollback();
			CHECK(Base::SearchCount(Env["sale.order"], FDomain()) > 0);
			CHECK_EQ(Finds(W.Max).size(), size_t(3));
		});
		AsSystem([&](FEnv& Env) { // the role loses its row; a user is archived
			Base::Unlink(Base::Search(Env["ir.model.access"], FDomain{{"group_id", ST_EQ, FValue::Ref(Jobs)}}));
			Base::Write(Env["res.users"].Browse({W.Sam}), Env.Vals({{"active", false}}));
			Env.Commit();
		});
		CHECK_ACCESS("(ir.cron)", Base::Search(Sal["ir.cron"], FDomain()));
		As(W.Sam, [&](FEnv& Env)
		{ CHECK_ACCESS("you may not read", Base::Search(Env["sale.order"], FDomain())); }); // an archived user may do nothing
	});

	Run("access: sudo reads what the rules hide and carries into links and methods; stored values are worked out over everything; what goes with a record goes (B12, B13, B14)", [&]
	{
		const FSalesWorld W = Build("sudo");
		st_id Ord = 0;
		AsSystem([&](FEnv& Env) { // may delete orders, and only read their lines; no rule is switched on for it, so the company's orders are all in reach
			const st_id OrderOnly = MakeRole(Env, W, "OrderOnly", {Env.Ref("base.group_user").Id()}, "allow", "perm_unlink");
			Base::Write(Base::Search(Env["ir.model.access"], FDomain{{"group_id", ST_EQ, FValue::Ref(OrderOnly)}}), Env.Vals({{"perm_read", true}}));
			Base::Create(Env["ir.model.access"], Env.Vals({{"name", "lines"}, {"model_id", FValue::Ref(Env.Ref("sale.model_sale_order_line").Id())}, {"group_id", FValue::Ref(OrderOnly)}, {"perm_read", true}}));
			Ord = MakeUser(Env, "ord", {OrderOnly}, W.CompanyA, {W.CompanyA});
			Env.Commit();
		});
		As(W.Sal, [&](FEnv& Env)
		{
			const FRecordset Orders = Env["sale.order"], Hidden = Orders.Browse({W.Other});
			CHECK_ACCESS(OutOfReach, Sale::Total(Hidden));
			CHECK_ACCESS(OutOfReach, Hidden.Get("name"));
			CHECK_EQ(std::string(Hidden.Sudo().Get("name").AsStr()), std::string("O-other"));
			CHECK(Hidden.Sudo().Related("partner_id").IsSudo() && Hidden.Sudo().Related("line_ids").IsSudo());
			CHECK_EQ(Hidden.Sudo().Related("line_ids").Num(), 1u);
			CHECK_EQ(Sale::Total(Hidden.Sudo()), 100.0);                        // a method called through sudo reads under it
			CHECK_ACCESS(OutOfReach, Hidden.Sudo().Sudo(false).Get("user_id")); // taken off again: checked again
			// What sudo read stays with the request, as in Odoo: its code may read that value again
			// without sudo. Nothing else of the record, and nothing in the next request (below).
			CHECK_EQ(std::string(Hidden.Get("name").AsStr()), std::string("O-other"));
			CHECK_ACCESS(OutOfReach, Hidden.Get(Sale::Amount));
			CHECK_ACCESS(OutOfReach, Sale::Confirm(Hidden));
			CHECK_ACCESS(OutOfReach, Base::Write(Hidden, Env.Vals({{"amount", 0.0}})));
			// Their own order: a line more. The customer's revenue is stored, the same for everyone,
			// and so counts every order, also those this user cannot see.
			Base::Create(Env["sale.order.line"], Env.Vals({{"name", "more"}, {"order_id", FValue::Ref(W.Own)}, {"price", 20.0}}));
			CHECK_EQ(Orders.Browse({W.Own}).Get("total_amount").AsFloat(), 35.0);
			CHECK_EQ(Env["res.partner"].Browse({W.Partner}).Get("revenue").AsFloat(), 35.0 + 100.0 + 7.0 + 1000.0);
			CHECK(Sale::Confirm(Orders.Browse({W.Own})));
			Env.Commit();
		});
		As(W.Sal, [&](FEnv& Env)
		{ CHECK_ACCESS(OutOfReach, Env["sale.order"].Browse({W.Other}).Get("name")); }); // nothing carries into the next request
		As(Ord, [&](FEnv& Env)
		{
			CHECK_ACCESS("you may not unlink Sales order line records", Base::Unlink(Env["sale.order"].Browse({W.Nobody}).Related("line_ids")));
			CHECK(Base::Unlink(Env["sale.order"].Browse({W.Nobody}))); // its lines go with it: that is the order's doing
			Env.Commit();
		});
		AsSystem([&](FEnv& Env)
		{
			CHECK(Base::Search(Env["sale.order.line"], FDomain{{"order_id", ST_EQ, FValue::Ref(W.Nobody)}}).IsEmpty());
			CHECK_EQ(Env["res.partner"].Browse({W.Partner}).Get("revenue").AsFloat(), 35.0 + 100.0 + 1000.0);
			CHECK_EQ(std::string(Env["sale.order"].Browse({W.Own}).Get("state").AsStr()), std::string("sale"));
		});
	});

	Run("access: a rule no app declares chooses nothing (B16), and empty values read the same in every rule on both stores (B17)", [&]
	{
		const FSalesWorld W = Build("nulls");
		st_id Imported = 0, Wid = 0;
		std::vector<st_id> Vaults;
		AsSystem([&](FEnv& Env)
		{
			// As an importer would leave it: a rule row with conditions nothing here can read.
			Imported = Base::Create(Env["ir.rule"], Env.Vals({{"name", "imported"}, {"model_id", FValue::Ref(W.OrderModel)}, {"global", true}, {"domain_force", "[(1, '=', 1)]"}})).Id();
			Env.Commit();
		});
		CHECK(Finds(W.Lea).empty() && Finds(W.Sal).empty() && Finds(2).empty()); // for everyone: it hides everything
		As(W.Max, [&](FEnv& Env)
		{ CHECK_ACCESS("you may not create this Sales order record", Base::Create(Env["sale.order"], Env.Vals({{"partner_id", FValue::Ref(W.Partner)}}))); });
		AsSystem([&](FEnv& Env) { // switched on for a role instead: it lets nothing more through than the role's other rules do
			Base::Write(Env["ir.rule"].Browse({Imported}), Env.Vals({{"global", false}}));
			const st_id Wide = Base::Create(Env["res.groups"], Env.Vals({{"name", "Wide"}, {"implied_ids", FValue::Ids({W.Salesman})}, {"rule_groups", FValue::Ids({Imported})}})).Id();
			Wid = MakeUser(Env, "wid", {Wide}, W.CompanyA, {W.CompanyA});
			// Six vaults of the administrator's: empty tag and mark, a secret one, one of nobody, a marked one, a plain one, someone else's.
			const FRecordset Made = Env["t.vault"];
			const FValue Admin = FValue::Ref(2);
			Vaults.push_back(Base::Create(Made, Env.Vals({{"name", "1"}, {"owner_id", Admin}})).Id());
			Vaults.push_back(Base::Create(Made, Env.Vals({{"name", "2"}, {"owner_id", Admin}, {"tag", "secret"}})).Id());
			Vaults.push_back(Base::Create(Made, Env.Vals({{"name", "3"}, {"tag", "a"}})).Id());
			Vaults.push_back(Base::Create(Made, Env.Vals({{"name", "4"}, {"owner_id", Admin}, {"tag", "a"}, {"mark", "x"}})).Id());
			Vaults.push_back(Base::Create(Made, Env.Vals({{"name", "5"}, {"owner_id", Admin}, {"tag", "a"}})).Id());
			Vaults.push_back(Base::Create(Made, Env.Vals({{"name", "6"}, {"owner_id", FValue::Ref(W.Sal)}, {"mark", "y"}})).Id());
			Env.Commit();
		});
		CHECK_EQ(Finds(W.Lea), Sorted({W.Own, W.Other, W.Nobody}));
		CHECK_EQ(Finds(Wid), (std::vector<st_id>{W.Nobody}));
		// The global rule (tag is not "secret") keeps the empty tag; the switched-on rule (owner is
		// the user) leaves out the vault of nobody; the forbidden one (mark is "x") takes out only the marked.
		As(2, [&](FEnv& Env)
		{
			const FRecordset Mine = Env["t.vault"];
			const std::vector<st_id> Readable = Sorted({Vaults[0], Vaults[4]});
			CHECK_EQ(Sorted(Base::Search(Mine, FDomain()).Ids()), Readable);
			CHECK_EQ(Sorted(Mine.Browse(Vaults.data(), static_cast<uint32_t>(Vaults.size())).Exists().Ids()), Readable);
			CHECK_EQ(Base::SearchCount(Mine, FDomain{{"mark", ST_EQ, FValue()}}), int64_t(2));
			CHECK_EQ(Base::SearchCount(Mine, FDomain{{"mark", ST_NE, "x"}}), int64_t(2));
			for (const st_id Id : Vaults)
			{
				const bool bReadable = Id == Vaults[0] || Id == Vaults[4];
				bool bRead = true;
				try
				{
					Mine.Browse({Id}).Get("name");
				}
				catch (const FAccessError&)
				{
					bRead = false;
				}
				CHECK_EQ(bRead, bReadable);
			}
		});
	});
}

// ---- logins, sessions and API keys, and what a logged-in user cannot do over the wire ----

// A request as someone (the headers LogIn() gave), or as no one.
static FRemote AskAs(const Server::FHeaders& Who, const char* Method, const std::string& Path, const FJsonDoc& Body = nullptr)
{
	const Server::FReply Reply = Server::Handle(Method, Path, Body.is_null() ? std::string() : Body.dump(), Who);
	return FRemote{Reply.Status, Reply.Body.empty() ? FJsonDoc() : FJsonDoc::parse(Reply.Body, nullptr, false)};
}
static std::string CodeOf(const FRemote& Answer)
{
	return Answer.Body.is_object() && Answer.Body.contains("error") ? Answer.Body["error"].value("code", std::string()) : std::string();
}
// JSON with each '#' replaced by the next id.
static FJsonDoc JF(const char* Text, std::initializer_list<st_id> Ids)
{
	std::string Out;
	auto Next = Ids.begin();
	for (const char* At = Text; *At; ++At)
	{
		if (*At == '#' && Next != Ids.end())
		{
			Out += std::to_string(*Next++);
		}
		else
		{
			Out += *At;
		}
	}
	return FJsonDoc::parse(Out);
}

// Asks the same thing twice, once naming `Real` and once naming `Made` where the path or the body
// has '@' ('#' in the body takes the next of `Ids`), and checks that the two answers are one, word
// for word, the name itself aside: what is kept from someone is answered as what does not exist.
// Gives the status both answers had.
static int SameAnswer(const Server::FHeaders& Who, const char* Method, const std::string& Path, const std::string& Body, const std::string& Real, const std::string& Made,
                      std::initializer_list<st_id> Ids = {})
{
	const auto Told = [&](const std::string& Name)
	{
		const auto With = [&](std::string Text)
		{
			for (size_t At; (At = Text.find('@')) != std::string::npos;)
			{
				Text.replace(At, 1, Name);
			}
			return Text;
		};
		const FRemote Got = AskAs(Who, Method, With(Path), Body.empty() ? FJsonDoc(nullptr) : JF(With(Body).c_str(), Ids));
		std::string Said = Got.Body.dump();
		for (size_t At; (At = Said.find(Name)) != std::string::npos;)
		{
			Said.replace(At, Name.size(), "@");
		}
		return std::to_string(Got.Status) + " " + Said;
	};
	const std::string Kept = Told(Real), Missing = Told(Made);
	CHECK_EQ(Kept, Missing);
	return std::atoi(Kept.c_str());
}

struct FLoginWorld
{
	st_id Sal = 0, Sam = 0, Nia = 0, Eva = 0;             // a salesperson with a password, one without, no role, manages users
	st_id Own = 0, Other = 0, OwnLine = 0, OtherLine = 0; // sal's order and sam's, with a line each
	st_id Partner = 0, Company = 0;
};

static void LoginTests(const std::string& Postgres)
{
	static const char* const SalPw = "sal's own password";
	static const char* const NiaPw = "nia's own password";
	static const char* const EvaPw = "eva's own password";
	static const char* const AdminPw = "a good new password";
	const auto AsSystem = [](const std::function<void(FEnv&)>& Body)
	{
		auto Handle = Host::NewEnv();
		FEnv Env(Handle.get());
		Body(Env);
	};
	// The slowdown's clock is the tests': a wait is noted and passes at once.
	double Time = 1000;
	std::vector<double> Waits;
	const auto OwnClock = [&]
	{
		Waits.clear();
		Core::Auth::SetClock([&]
		{ return Time; },
		                     [&](double Wait)
		{
			Waits.push_back(Wait);
			Time += Wait;
		});
	};
	const auto With = [](const std::string& Token)
	{ return Server::FHeaders{{"Cookie", "session_id=" + Token}}; };
	const auto In = [](const std::string& Login, const std::string& Password, const Server::FHeaders& Headers = {})
	{ return Server::Handle("POST", "/api/session/login", FJsonDoc{{"login", Login}, {"password", Password}}.dump(), Headers); };
	const auto On = [](const Server::FHeaders& Who, const std::string& Model, const std::string& Action, const FJsonDoc& Body = FJsonDoc::object())
	{ return AskAs(Who, "POST", "/api/models/" + Model + "/" + Action, Body); };
	FLoginWorld W;

	Run("logins: without a session every route answers 401 but logging in (L1)", [&]
	{
		if (!Start(Postgres.empty() ? std::string("memory") : FreshSchema(Postgres, "logins")) || !Install({"sale", "thide"}))
		{
			throw FError("the login world could not be set up");
		}
		OwnClock();
		AsSystem([&](FEnv& Env)
		{
			W.Company = Env.Ref("base.main_company").Id();
			const st_id Salesman = Env.Ref("sale.group_sale_salesman").Id();
			const auto User = [&](const char* Login, const std::vector<st_id>& Roles, const char* Password)
			{
				return Base::Create(Env["res.users"], Env.Vals({{"name", Login},
				                                                {"login", Login},
				                                                {"password", Password ? FValue(std::string_view(Password)) : FValue()},
				                                                {"group_ids", FValue::Ids(Roles)},
				                                                {"company_id", FValue::Ref(W.Company)},
				                                                {"company_ids", FValue::Ids({W.Company})}}))
				    .Id();
			};
			W.Sal = User("sal", {Salesman}, SalPw);
			W.Sam = User("sam", {Salesman}, nullptr);
			W.Nia = User("nia", {}, NiaPw);
			W.Eva = User("eva", {Env.Ref("base.group_erp_manager").Id()}, EvaPw);
			W.Partner = Base::Create(Env["res.partner"], Env.Vals({{"name", "Customer"}})).Id();
			const auto Order = [&](const char* Name, st_id User, double Price, st_id& Line)
			{
				const st_id Id = Base::Create(Env["sale.order"], Env.Vals({{"name", Name}, {"partner_id", FValue::Ref(W.Partner)}, {"user_id", FValue::Ref(User)}, {"company_id", FValue::Ref(W.Company)}})).Id();
				Line = Base::Create(Env["sale.order.line"], Env.Vals({{"name", "line"}, {"order_id", FValue::Ref(Id)}, {"price", Price}})).Id();
				return Id;
			};
			W.Own = Order("O-own", W.Sal, 10.0, W.OwnLine);
			W.Other = Order("O-other", W.Sam, 777.25, W.OtherLine);
			Env.Commit();
		});

		const Server::FHeaders None;
		for (const char* Path : {"/api", "/api/apps", "/api/models", "/api/models/res.partner", "/api/menus", "/api/actions/1", "/api/session", "/api/session/apikeys"})
		{
			const FRemote Answer = AskAs(None, "GET", Path);
			CHECK_EQ(Answer.Status, 401);
			CHECK_EQ(CodeOf(Answer), std::string("login_required"));
		}
		for (const char* Path : {"/api/models/res.partner/search", "/api/models/res.partner/search_read", "/api/models/res.partner/read", "/api/models/res.partner/create",
		                         "/api/models/res.partner/write", "/api/models/res.partner/unlink", "/api/models/res.partner/call/display_name", "/api/models/res.partner/get_views",
		                         "/api/models/res.partner/fields_get", "/api/rpc", "/api/rpc/atomic", "/api/menus", "/api/session/password", "/api/session/password/give",
		                         "/api/session/apikeys", "/api/session/apikeys/revoke", "/api/session/companies"})
		{
			CHECK_EQ(AskAs(None, "POST", Path, FJsonDoc::object()).Status, 401);
		}
		CHECK_EQ(AskAs(None, "POST", "/api/session/logout", FJsonDoc::object()).Status, 200);
		CHECK_EQ(AskAs(None, "GET", "/api/session/logout").Status, 405);
		CHECK_EQ(AskAs(None, "GET", "/api/session/login").Status, 405);
		CHECK_EQ(AskAs(None, "GET", "/api/session/nothing").Status, 404);
		CHECK_EQ(AskAs(None, "GET", "/elsewhere").Status, 404);
		// A cookie that is no session's and a key that is no one's are no one.
		CHECK_EQ(AskAs(With("nothing"), "GET", "/api").Status, 401);
		CHECK_EQ(AskAs({{"Authorization", "Bearer 0123456789abcdef0123456789abcdef01234567"}}, "GET", "/api").Status, 401);
		CHECK_EQ(AskAs({{"Authorization", "Basic c2FsOnNhbA=="}}, "GET", "/api").Status, 401);

		const Server::FHeaders Sal = LogIn("sal", SalPw);
		CHECK(!Sal.empty());
		CHECK_EQ(AskAs(Sal, "GET", "/api").Status, 200);
		const FRemote Me = AskAs(Sal, "GET", "/api/session");
		CHECK(Me.Status == 200 && Me.Body["uid"] == W.Sal && Me.Body["login"] == "sal" && Me.Body["name"] == "sal" && Me.Body["company_id"] == W.Company);
		CHECK(Me.Body["is_admin"] == false && Me.Body["must_change_password"] == false);
		// A user with no role may log in and know who they are, and no more.
		const Server::FHeaders Nia = LogIn("nia", NiaPw);
		CHECK_EQ(AskAs(Nia, "GET", "/api/session").Status, 200);
		CHECK_EQ(On(Nia, "sale.order", "search").Status, 404); // allowed nothing on it: for her it is not there
	});

	Run("logins: admin starts as admin/admin, reaches nothing until the password is changed, and the change ends every other session (L8)", [&]
	{
		OwnClock();
		const Server::FReply First = In("admin", "admin");
		CHECK_EQ(First.Status, 200);
		CHECK(FJsonDoc::parse(First.Body)["must_change_password"] == true);
		const Server::FHeaders A = With(CookieSet(First, "session_id")), B = LogIn("admin", "admin");
		const FRemote Held = AskAs(A, "GET", "/api");
		CHECK_EQ(Held.Status, 403);
		CHECK_EQ(CodeOf(Held), std::string("password_change_required"));
		CHECK_EQ(On(A, "res.users", "search").Status, 403);
		CHECK_EQ(AskAs(A, "POST", "/api/rpc", J(R"({"jsonrpc": "2.0", "id": 1, "method": "res.users.search", "params": {}})")).Status, 403);
		CHECK_EQ(AskAs(A, "GET", "/api/menus").Status, 403);
		CHECK_EQ(AskAs(A, "GET", "/api/session").Status, 200);
		CHECK_EQ(AskAs(A, "POST", "/api/session/apikeys", J(R"({"name": "early", "password": "admin"})")).Status, 403);
		CHECK_EQ(AskAs(A, "POST", "/api/session/companies", FJsonDoc{{"ids", IdList({W.Company})}}).Status, 403);
		CHECK_EQ(AskAs(A, "POST", "/api/session/password/give", JF(R"({"id": #, "new": "something long", "password": "admin"})", {W.Sam})).Status, 403);

		const auto Change = [](const Server::FHeaders& Who, const char* Old, const char* New)
		{ return Server::Handle("POST", "/api/session/password", FJsonDoc{{"old", Old}, {"new", New}}.dump(), Who); };
		for (const char* Weak : {"admin", "ADMIN", "short", "seven77", "", "\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9"})
		{ // the last is seven letters in fourteen bytes
			CHECK_EQ(Change(A, "admin", Weak).Status, 422);
		}
		const Server::FReply Wrong = Change(A, "not the old one", AdminPw);
		CHECK(Wrong.Status == 422 && Has(Wrong.Body, "wrong_password"));
		CHECK_EQ(AskAs(A, "GET", "/api").Status, 403); // nothing changed
		const Server::FReply Done = Change(A, "admin", AdminPw);
		CHECK_EQ(Done.Status, 200);
		const Server::FHeaders Now = With(CookieSet(Done, "session_id"));
		CHECK_EQ(AskAs(Now, "GET", "/api").Status, 200);
		CHECK(AskAs(Now, "GET", "/api/session").Body["is_admin"] == true);
		CHECK_EQ(AskAs(A, "GET", "/api").Status, 401); // the session got a new token
		CHECK_EQ(AskAs(B, "GET", "/api").Status, 401); // and the other one is over
		CHECK(LogIn("admin", "admin").empty());
		CHECK(!LogIn("admin", AdminPw).empty());
		CHECK_EQ(Change(Now, AdminPw, AdminPw).Status, 422); // the old one again is no change
		CHECK_EQ(AskAs(Now, "GET", "/api").Status, 200);
	});

	Run("logins: a forged, cut, changed, logged-out or expired token is no one's, and so are an archived user's and the stored hash (L2, L3, L10)", [&]
	{
		OwnClock();
		const Server::FReply First = In("sal", SalPw, With("chosen-before"));
		const std::string Token = CookieSet(First, "session_id");
		CHECK(Token.size() >= 40);
		std::string SessionCookie, DeviceCookie;
		for (const auto& [Name, Value] : First.Headers)
		{
			(Value.rfind("session_id=", 0) == 0 ? SessionCookie : DeviceCookie) = Value;
		}
		CHECK(Has(SessionCookie, "; Path=/api;") && Has(SessionCookie, "HttpOnly") && Has(SessionCookie, "SameSite=Strict") && Has(SessionCookie, "Max-Age=604800"));
		CHECK(Has(DeviceCookie, "strata_device=") && Has(DeviceCookie, "; Path=/api/session;") && Has(DeviceCookie, "HttpOnly") && Has(DeviceCookie, "SameSite=Strict"));
		CHECK(!Has(First.Body, Token.c_str())); // the token travels in the cookie only

		CHECK_EQ(AskAs(With(Token), "GET", "/api").Status, 200);
		CHECK_EQ(AskAs(With("chosen-before"), "GET", "/api").Status, 401); // a session id chosen before the login is never taken up
		CHECK_EQ(AskAs(With(Token.substr(0, Token.size() - 1)), "GET", "/api").Status, 401);
		std::string Changed = Token;
		Changed[5] = Changed[5] == 'A' ? 'B' : 'A';
		CHECK_EQ(AskAs(With(Changed), "GET", "/api").Status, 401);
		CHECK_EQ(AskAs(With(Core::Crypto::Sha256Hex(Token)), "GET", "/api").Status, 401); // what the database holds is no token
		CHECK_EQ(AskAs(With(Core::Crypto::NewToken()), "GET", "/api").Status, 401);
		CHECK_EQ(AskAs(With(std::string(5000, 'a')), "GET", "/api").Status, 401);
		CHECK_EQ(AskAs({{"Cookie", "theme=dark; session_id=" + Token + "; other=1"}}, "GET", "/api").Status, 200);
		CHECK_EQ(AskAs({{"Cookie", "xsession_id=" + Token}}, "GET", "/api").Status, 401);

		const std::string Second = CookieSet(In("sal", SalPw), "session_id");
		CHECK(!Second.empty() && Second != Token); // a new token at every login
		CHECK_EQ(AskAs(With(Second), "POST", "/api/session/logout", FJsonDoc::object()).Status, 200);
		CHECK_EQ(AskAs(With(Second), "GET", "/api").Status, 401);
		CHECK_EQ(AskAs(With(Token), "GET", "/api").Status, 200); // the other session goes on

		// Nothing the database holds is the token.
		const auto LastSeen = [&](const std::string& Of, int64_t SecondsAgo)
		{
			AsSystem([&](FEnv& Env)
			{
				const FRecordset Row = Base::Search(Env["res.users.session"], FDomain{{"token_hash", ST_EQ, Core::Crypto::Sha256Hex(Of)}});
				CHECK_EQ(Row.Num(), 1u);
				Base::Write(Row, Env.Vals({{"last_seen", FValue(FDatetimeValue{FDatetimeValue::Now().Micros - SecondsAgo * 1000000})}}));
				Env.Commit();
			});
		};
		AsSystem([&](FEnv& Env)
		{
			const FRecordset Rows = Base::Search(Env["res.users.session"], FDomain());
			CHECK(Rows.Num() >= 2u);
			for (uint32_t Index = 0; Index < Rows.Num(); ++Index)
			{
				CHECK(!Has(std::string(Rows[Index].Get("token_hash").AsStr()), Token.c_str()));
			}
		});
		// Six days without use: still alive, and the use is noted. Eight: over, and the row goes.
		LastSeen(Token, 6 * 24 * 3600);
		CHECK_EQ(AskAs(With(Token), "GET", "/api").Status, 200);
		AsSystem([&](FEnv& Env)
		{
			const FRecordset Row = Base::Search(Env["res.users.session"], FDomain{{"token_hash", ST_EQ, Core::Crypto::Sha256Hex(Token)}});
			CHECK(Row.Num() == 1 && FDatetimeValue::Now().Micros - Row.Get("last_seen").AsDatetime().Micros < 60 * 1000000LL);
		});
		LastSeen(Token, 8 * 24 * 3600);
		CHECK_EQ(AskAs(With(Token), "GET", "/api").Status, 401);
		AsSystem([&](FEnv& Env)
		{ CHECK(Base::Search(Env["res.users.session"], FDomain{{"token_hash", ST_EQ, Core::Crypto::Sha256Hex(Token)}}).IsEmpty()); });

		// Archiving a user ends their sessions, and they do not come back with the user.
		const std::string Third = CookieSet(In("sal", SalPw), "session_id");
		CHECK_EQ(AskAs(With(Third), "GET", "/api").Status, 200);
		const auto Active = [&](bool bActive)
		{
			AsSystem([&](FEnv& Env)
			{
				Base::Write(Env["res.users"].Browse({W.Sal}), Env.Vals({{"active", bActive}}));
				Env.Commit();
			});
		};
		Active(false);
		CHECK_EQ(AskAs(With(Third), "GET", "/api").Status, 401);
		CHECK_EQ(In("sal", SalPw).Status, 401);
		Active(true);
		CHECK_EQ(AskAs(With(Third), "GET", "/api").Status, 401);
		OwnClock();
		CHECK_EQ(In("sal", SalPw).Status, 200);
		// So does a password someone else sets.
		const std::string Fourth = CookieSet(In("sal", SalPw), "session_id");
		AsSystem([&](FEnv& Env)
		{
			Base::Write(Env["res.users"].Browse({W.Sal}), Env.Vals({{"password", SalPw}}));
			Env.Commit();
		});
		CHECK_EQ(AskAs(With(Fourth), "GET", "/api").Status, 401);
	});

	Run("logins: an unknown login and a wrong password read and cost the same, and the system, an empty password and a user without one never get in (L4, L5)", [&]
	{
		OwnClock();
		Core::Auth::PasswordChecks();
		const Server::FReply Unknown = In("nobody-here", "x");
		CHECK_EQ(Core::Auth::PasswordChecks(), uint64_t(1));
		const Server::FReply Wrong = In("nia", "not it");
		CHECK_EQ(Core::Auth::PasswordChecks(), uint64_t(1));
		CHECK(Unknown.Status == 401 && Wrong.Status == 401 && Unknown.Body == Wrong.Body);
		CHECK(Wrong.Headers.empty()); // no cookie for a refusal
		const std::pair<const char*, const char*> Never[] = {{"__system__", ""}, {"__system__", "admin"}, {"sam", ""}, {"sam", "anything"}, {"nia", ""}, {"", ""}, {"", "x"}, {"NIA", NiaPw}};
		for (const auto& [Login, Password] : Never)
		{
			const Server::FReply Reply = In(Login, Password);
			CHECK(Reply.Status == 401 && Reply.Body == Wrong.Body);
		}
		CHECK_EQ(Server::Handle("POST", "/api/session/login", R"({"login": ["nia"], "password": {"$ne": ""}})").Status, 401);
		CHECK_EQ(Server::Handle("POST", "/api/session/login", "not json").Status, 401);
		CHECK_EQ(Server::Handle("POST", "/api/session/login", "").Status, 401);
		CHECK_EQ(In("nia", std::string(2000, 'x')).Status, 401);
		OwnClock();
		CHECK_EQ(In("nia", NiaPw).Status, 200);
	});

	Run("logins: each wrong password doubles the wait up to 30 seconds, the right one is never refused, and a known browser is not slowed by others' guesses (L6)", [&]
	{
		OwnClock();
		const std::string Device = CookieSet(In("sal", SalPw), "strata_device");
		CHECK(!Device.empty());
		for (int Index = 0; Index < 8; ++Index)
		{
			CHECK_EQ(In("sal", "a guess").Status, 401);
		}
		CHECK(Waits == (std::vector<double>{1, 2, 4, 8, 16, 30, 30})); // the first guess waits for nothing
		// The user at the browser they logged in from before: no wait, whatever others do to their login.
		Waits.clear();
		const Server::FReply Known = In("sal", SalPw, {{"Cookie", "strata_device=" + Device}});
		CHECK_EQ(Known.Status, 200);
		CHECK(Waits.empty());
		// That browser's own wrong guesses are counted for it alone.
		const std::string Next = CookieSet(Known, "strata_device");
		CHECK(!Next.empty() && Next != Device);
		CHECK_EQ(In("sal", "mistyped", {{"Cookie", "strata_device=" + Next}}).Status, 401);
		CHECK_EQ(In("sal", SalPw, {{"Cookie", "strata_device=" + Next}}).Status, 200);
		CHECK(Waits == (std::vector<double>{1}));
		// A device cookie that is used up, made up, or another user's is no help.
		Waits.clear();
		const std::string Nias = CookieSet(In("nia", NiaPw), "strata_device");
		for (const std::string& Cookie : {Device, std::string("made-up"), Nias})
		{
			CHECK_EQ(In("sal", "a guess", {{"Cookie", "strata_device=" + Cookie}}).Status, 401);
		}
		CHECK(Waits == (std::vector<double>{29, 30, 30})); // a second has passed since the last guess from elsewhere
		// From elsewhere the right password still gets in, after the wait already earned and no more.
		Waits.clear();
		CHECK_EQ(In("sal", SalPw).Status, 200);
		CHECK(Waits == (std::vector<double>{30}));
		// Getting in ends the count; and a count is forgotten after a quarter of an hour.
		Waits.clear();
		CHECK_EQ(In("sal", "a guess").Status, 401);
		CHECK_EQ(In("sal", "a guess").Status, 401);
		CHECK(Waits == (std::vector<double>{1}));
		Time += 16 * 60;
		Waits.clear();
		CHECK_EQ(In("sal", "a guess").Status, 401);
		CHECK(Waits.empty());
		CHECK_EQ(In("sal", "a guess").Status, 401);
		CHECK(Waits == (std::vector<double>{1})); // counted from one again, not from where it was
	});

	Run("logins: a fifth attempt that would have to wait is answered 503 at once, and the rest of the server goes on answering (L7)", [&]
	{
		OwnClock();
		const Server::FHeaders Sal = LogIn("sal", SalPw);
		std::mutex Mu;
		std::condition_variable Go;
		bool bOpen = false;
		std::atomic<int> Sleeping{0}, Busy{0}, Refused{0};
		Core::Auth::SetClock([]
		{ return 5000.0; },
		                     [&](double)
		{
			++Sleeping;
			std::unique_lock Lock(Mu);
			Go.wait(Lock, [&]
			{ return bOpen; });
		});
		CHECK_EQ(In("nia", "a guess").Status, 401); // from here on, attempts on this login wait
		Core::Crypto::Argon2idMostAtOnce();
		std::vector<std::thread> Threads;
		std::string RetryAfter;
		std::mutex Note;
		for (int Index = 0; Index < 6; ++Index)
		{
			Threads.emplace_back([&]
			{
				const Server::FReply Reply = In("nia", "a guess");
				if (Reply.Status == 503)
				{
					std::lock_guard Lock(Note);
					RetryAfter = Reply.Header("Retry-After");
					++Busy;
				}
				else if (Reply.Status == 401)
				{
					++Refused;
				}
			});
		}
		for (int Tries = 0; Tries < 4000 && (Sleeping < 4 || Busy < 2); ++Tries)
		{
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
		}
		CHECK_EQ(Sleeping.load(), 4);
		CHECK_EQ(Busy.load(), 2);
		CHECK_EQ(RetryAfter, std::string("1"));
		CHECK_EQ(AskAs(Sal, "GET", "/api").Status, 200); // others are served meanwhile
		CHECK_EQ(In("sal", SalPw).Status, 200);          // and so is a login nobody is guessing at
		{
			std::lock_guard Lock(Mu);
			bOpen = true;
		}
		Go.notify_all();
		for (std::thread& Thread : Threads)
		{
			Thread.join();
		}
		CHECK_EQ(Refused.load(), 4);
		CHECK(Core::Crypto::Argon2idMostAtOnce() <= Core::Crypto::Argon2idAtOnce);
		OwnClock();
	});

	Run("logins: an API key is shown once and kept as a hash, works as its user, and stops when revoked, expired or its user must change password (L11, L12)", [&]
	{
		OwnClock();
		const Server::FHeaders Sal = LogIn("sal", SalPw), Nia = LogIn("nia", NiaPw), Eva = LogIn("eva", EvaPw);
		const char* Keys = "/api/session/apikeys";
		CHECK_EQ(AskAs(Sal, "POST", Keys, J(R"({"name": "script", "password": "wrong"})")).Status, 422);
		CHECK_EQ(AskAs(Sal, "POST", Keys, FJsonDoc{{"password", SalPw}}).Status, 422); // a key has a name
		CHECK_EQ(AskAs(Sal, "POST", Keys, FJsonDoc{{"name", "old"}, {"password", SalPw}, {"expiration", "2001-01-01 00:00:00"}}).Status, 422);
		CHECK_EQ(AskAs(Sal, "GET", Keys).Body.size(), size_t(0));
		const FRemote Made = AskAs(Sal, "POST", Keys, FJsonDoc{{"name", "script"}, {"password", SalPw}});
		CHECK_EQ(Made.Status, 200);
		const std::string Key = Made.Body.value("key", std::string());
		const st_id KeyId = Made.Body.value("id", int64_t(0));
		CHECK_EQ(Key.size(), size_t(40));
		const Server::FHeaders ByKey{{"Authorization", "Bearer " + Key}};

		// It works as sal: sal's order and no other.
		const FRemote Found = On(ByKey, "sale.order", "search");
		CHECK(Found.Status == 200 && Found.Body["ids"] == IdList({W.Own}));
		const FRemote Me = AskAs(ByKey, "GET", "/api/session");
		CHECK(Me.Status == 200 && Me.Body["uid"] == W.Sal);
		CHECK_EQ(AskAs({{"Authorization", "bearer " + Key}}, "GET", "/api").Status, 200);

		// Listed without the key; nothing kept is the key.
		const FRemote Listed = AskAs(Sal, "GET", Keys);
		CHECK(Listed.Status == 200 && Listed.Body.size() == 1 && Listed.Body[0]["name"] == "script" && Listed.Body[0]["id"] == KeyId);
		CHECK(!Has(Listed.Body.dump(), Key.c_str()) && !Has(Listed.Body.dump(), "sha256"));
		CHECK_EQ(AskAs(Nia, "GET", Keys).Body.size(), size_t(0));
		AsSystem([&](FEnv& Env)
		{
			const FRecordset Row = Env["res.users.apikeys"].Browse({KeyId});
			const std::string Kept(Row.Get("key").AsStr());
			CHECK(Kept == "$sha256$" + Core::Crypto::Sha256Hex(Key) && !Has(Kept, Key.c_str()));
			CHECK_EQ(std::string(Row.Get("index").AsStr()), Key.substr(0, 8));
		});

		// A key that leaked cannot make itself permanent.
		CHECK_EQ(AskAs(ByKey, "POST", "/api/session/password", FJsonDoc{{"old", SalPw}, {"new", "another good one"}}).Status, 403);
		CHECK_EQ(AskAs(ByKey, "POST", Keys, FJsonDoc{{"name", "more"}, {"password", SalPw}}).Status, 403);
		CHECK_EQ(AskAs(ByKey, "POST", "/api/session/apikeys/revoke", JF(R"({"id": #})", {KeyId})).Status, 403);
		CHECK_EQ(AskAs(ByKey, "GET", Keys).Status, 200);

		// Changed, cut or empty: no one.
		std::string Altered = Key;
		Altered[39] = Altered[39] == '0' ? '1' : '0';
		CHECK_EQ(AskAs({{"Authorization", "Bearer " + Altered}}, "GET", "/api").Status, 401);
		CHECK_EQ(AskAs({{"Authorization", "Bearer " + Key.substr(0, 39)}}, "GET", "/api").Status, 401);
		CHECK_EQ(AskAs({{"Authorization", "Bearer " + Key.substr(0, 8)}}, "GET", "/api").Status, 401);
		CHECK_EQ(AskAs({{"Authorization", "Bearer "}}, "GET", "/api").Status, 401);
		CHECK_EQ(AskAs({{"Authorization", "Bearer $sha256$" + Core::Crypto::Sha256Hex(Key)}}, "GET", "/api").Status, 401);

		// Past its date; of a user who must first choose a new password.
		const auto Set = [&](const char* Model, st_id Id, const char* Field, const FValue& Value)
		{
			AsSystem([&](FEnv& Env)
			{
				Base::Write(Env[Model].Browse({Id}), Env.Vals({{Field, Value}}));
				Env.Commit();
			});
		};
		Set("res.users.apikeys", KeyId, "expiration_date", FValue(FDatetimeValue{FDatetimeValue::Now().Micros - 1000000}));
		CHECK_EQ(AskAs(ByKey, "GET", "/api").Status, 401);
		Set("res.users.apikeys", KeyId, "expiration_date", FValue());
		CHECK_EQ(AskAs(ByKey, "GET", "/api").Status, 200);
		Set("res.users", W.Sal, "must_change_password", FValue(true));
		CHECK_EQ(AskAs(ByKey, "GET", "/api").Status, 401);
		Set("res.users", W.Sal, "must_change_password", FValue(false));
		CHECK_EQ(AskAs(ByKey, "GET", "/api").Status, 200);

		// Only its owner, or someone who manages users, takes it away.
		CHECK_EQ(AskAs(Nia, "POST", "/api/session/apikeys/revoke", JF(R"({"id": #})", {KeyId})).Status, 404);
		CHECK_EQ(AskAs(ByKey, "GET", "/api").Status, 200);
		CHECK_EQ(AskAs(Eva, "POST", "/api/session/apikeys/revoke", JF(R"({"id": #})", {KeyId})).Status, 200);
		CHECK_EQ(AskAs(ByKey, "GET", "/api").Status, 401);
		CHECK_EQ(AskAs(Sal, "GET", Keys).Body.size(), size_t(0));
	});

	Run("logins: over the wire a user cannot raise themselves, say they are someone else, link to or learn of hidden records, or reach a secret field (A6, A7, B8, B9, B18)", [&]
	{
		OwnClock();
		const Server::FHeaders Sal = LogIn("sal", SalPw), Nia = LogIn("nia", NiaPw), Eva = LogIn("eva", EvaPw), Admin = LogIn("admin", AdminPw);
		CHECK(!Sal.empty() && !Nia.empty() && !Eva.empty() && !Admin.empty());
		st_id System = 0;
		AsSystem([&](FEnv& Env)
		{ System = Env.Ref("base.group_system").Id(); });

		// A6: no way up.
		CHECK_EQ(On(Sal, "res.users", "write", JF(R"({"ids": [#], "values": {"group_ids": {"add": [#]}}})", {W.Sal, System})).Status, 400); // roles are not his to read: for him the field is not there
		CHECK_EQ(On(Sal, "res.users", "write", JF(R"({"ids": [#], "values": {"password": "mine now, all of it"}})", {W.Sal})).Status, 400);
		CHECK_EQ(On(Admin, "res.users", "write", JF(R"({"ids": [#], "values": {"password": "admin says so"}})", {W.Sal})).Status, 400); // not by this road, for anyone
		CHECK_EQ(On(Sal, "res.groups", "create", J(R"({"values": {"name": "Mine"}})")).Status, 404);
		CHECK_EQ(On(Sal, "ir.model.access", "create", J(R"({"values": {"name": "mine"}})")).Status, 404);
		CHECK_EQ(On(Sal, "ir.rule", "write", J(R"({"ids": [1], "values": {"name": "mine"}})")).Status, 404);
		CHECK(Has(On(Admin, "ir.rule", "write", J(R"({"ids": [1], "values": {"name": "mine"}})")).Error(), "declared by apps")); // nobody's to change
		CHECK_EQ(On(Sal, "ir.config_parameter", "search").Status, 404);
		CHECK_EQ(On(Sal, "res.users.session", "search").Status, 404);
		CHECK_EQ(On(Sal, "res.users.apikeys", "create", JF(R"({"values": {"name": "k", "user_id": #, "index": "01234567"}})", {W.Sal})).Status, 404);
		CHECK(!LogIn("sal", SalPw).empty()); // and the password is what it was

		// A7: a request works for the user who is logged in, in a company of theirs.
		for (const char* Forged : {R"({"context": {"uid": 1}})", R"({"context": {"su": true}})", R"({"context": {"superuser": true}})", R"({"context": {"company_id": 99999}})"})
		{
			CHECK_EQ(On(Sal, "sale.order", "search", J(Forged)).Status, 403);
		}
		CHECK_EQ(On(Sal, "sale.order", "search", JF(R"({"context": {"company_id": #}})", {W.Company})).Status, 200);
		CHECK(AskAs(Sal, "POST", "/api/rpc", J(R"({"jsonrpc": "2.0", "id": 1, "method": "sale.order.search", "params": {"context": {"uid": 1}}})")).Body.contains("error"));

		// Reading: sal's own order, and sam's reads as one that is not there.
		const FRemote Mine = On(Sal, "sale.order", "search_read", J(R"({"fields": ["name", "user_id"]})"));
		CHECK(Mine.Status == 200 && Mine.Body["ids"] == IdList({W.Own}) && Mine.Body["records"][0]["user_id"]["name"] == "sal");
		const FRemote Theirs = On(Sal, "sale.order", "read", JF(R"({"ids": [#]})", {W.Other}));
		const FRemote Nothing = On(Sal, "sale.order", "read", J(R"({"ids": [987654]})"));
		CHECK(Theirs.Status == 403 && Nothing.Status == 403 && Has(Theirs.Error(), "does not exist, or you may not") && Has(Nothing.Error(), "does not exist, or you may not"));

		// B8: a link is no way to a hidden record, and tells nothing about it.
		const FRemote Hidden = On(Sal, "sale.order.line", "create", JF(R"({"values": {"name": "l", "order_id": #, "price": 1.0}})", {W.Other}));
		const FRemote Missing = On(Sal, "sale.order.line", "create", J(R"({"values": {"name": "l", "order_id": 987654, "price": 1.0}})"));
		CHECK(Hidden.Status == 403 && Missing.Status == 403 && Has(Hidden.Error(), "does not exist, or you may not") && Has(Missing.Error(), "does not exist, or you may not"));
		CHECK_EQ(On(Sal, "sale.order.line", "write", JF(R"({"ids": [#], "values": {"order_id": #}})", {W.OwnLine, W.Other})).Status, 403);
		CHECK_EQ(On(Sal, "sale.order.line", "write", JF(R"({"ids": [#], "values": {"order_id": {"id": #, "name": "x"}}})", {W.OwnLine, W.Other})).Status, 403);
		for (const char* Lines : {R"([[4, #]])", R"([[6, 0, [#]]])", R"({"add": [#]})", R"([#])", R"([[1, #, {"price": 1.0}]])", R"([[2, #]])"})
		{
			const std::string Body = std::string(R"({"ids": [#], "values": {"line_ids": )") + Lines + "}}";
			CHECK_EQ(On(Sal, "sale.order", "write", JF(Body.c_str(), {W.Own, W.OtherLine})).Status, 403);
		}
		CHECK_EQ(On(Sal, "sale.order", "onchange", JF(R"({"id": #, "values": {"partner_id": #}})", {W.Own, W.Partner})).Status, 200);
		CHECK_EQ(On(Sal, "sale.order", "onchange", JF(R"({"values": {"line_ids": [[4, #]]}})", {W.OtherLine})).Status, 403);
		AsSystem([&](FEnv& Env) { // nothing of sam's moved or went
			const FRecordset Line = Env["sale.order.line"].Browse({W.OtherLine}).Exists();
			CHECK(!Line.IsEmpty() && Line.Related("order_id").Id() == W.Other && Line.Get("price").AsFloat() == 777.25);
		});
		CHECK_EQ(On(Sal, "sale.order.line", "create", JF(R"({"values": {"name": "l", "order_id": #, "price": 1.0}})", {W.Own})).Status, 200);

		// B9: an onchange is for someone who could save the form. Looking is not enough: sal may read the
		// company and not change it; lok may read a confirmed order of theirs and not change it.
		st_id Kept = 0;
		AsSystem([&](FEnv& Env)
		{
			const st_id Locked = Base::Create(Env["res.groups"], Env.Vals({{"name", "Locked"}, {"forbid_rule_ids", FValue::Ids({Env.Ref("sale.sale_order_confirmed").Id()})}})).Id();
			const st_id Lok = Base::Create(Env["res.users"], Env.Vals({{"name", "lok"},
			                                                           {"login", "lok"},
			                                                           {"password", "lok's own password"},
			                                                           {"group_ids", FValue::Ids({Env.Ref("sale.group_sale_salesman").Id(), Locked})},
			                                                           {"company_id", FValue::Ref(W.Company)},
			                                                           {"company_ids", FValue::Ids({W.Company})}}))
			                      .Id();
			Kept = Base::Create(Env["sale.order"], Env.Vals({{"name", "O-kept"}, {"partner_id", FValue::Ref(W.Partner)}, {"user_id", FValue::Ref(Lok)}, {"company_id", FValue::Ref(W.Company)}, {"state", "sale"}})).Id();
			Env.Commit();
		});
		const Server::FHeaders Lok = LogIn("lok", "lok's own password");
		CHECK_EQ(On(Sal, "res.company", "read", JF(R"({"ids": [#], "fields": ["name"]})", {W.Company})).Status, 200);
		CHECK_EQ(On(Sal, "res.company", "onchange", JF(R"({"id": #, "values": {}})", {W.Company})).Status, 403);
		CHECK_EQ(On(Lok, "sale.order", "read", JF(R"({"ids": [#], "fields": ["name"]})", {Kept})).Status, 200);
		CHECK_EQ(On(Lok, "sale.order", "onchange", JF(R"({"id": #, "values": {}})", {Kept})).Status, 403);
		CHECK_EQ(On(Sal, "sale.order", "onchange", JF(R"({"id": #, "values": {}})", {W.Other})).Status, 403);
		CHECK_EQ(On(Sal, "sale.order", "onchange", JF(R"({"id": #, "values": {}})", {W.Own})).Status, 200);
		CHECK_EQ(On(Nia, "sale.order", "onchange", J(R"({"values": {}})")).Status, 404);

		// What the framework read with everything in reach is not handed on: in one transaction, a
		// change that makes the customer's total be worked out again from every order, then sam's order.
		const FRemote Batch = AskAs(Sal, "POST", "/api/rpc/atomic",
		                            JF(R"([{"jsonrpc": "2.0", "id": 1, "method": "sale.order.line.write", "params": {"ids": [#], "values": {"price": 11.0}}},
		                                   {"jsonrpc": "2.0", "id": 2, "method": "res.partner.read", "params": {"ids": [#], "fields": ["revenue"]}},
		                                   {"jsonrpc": "2.0", "id": 3, "method": "sale.order.read", "params": {"ids": [#], "fields": ["total_amount"]}}])",
		                               {W.OwnLine, W.Partner, W.Other}));
		CHECK(Batch.Body.is_array() && Batch.Body.size() == 3 && Batch.Body[2].contains("error"));
		CHECK(!Has(Batch.Body.dump(), "777.25"));

		// B18: a secret field is never sent, searched by, sorted by, grouped by, or described. Not for the
		// administrator either. Each request is answered exactly as for a field that does not exist.
		for (const Server::FHeaders* Who : {&Sal, &Eva, &Admin})
		{
			const auto Twin = [&](const char* Model, const char* Action, const char* Body)
			{ return SameAnswer(*Who, "POST", std::string("/api/models/") + Model + "/" + Action, Body, "password", "passwerd", {W.Sal}); };
			CHECK_EQ(Twin("res.users", "read", R"({"ids": [#], "fields": ["@"]})"), 400);
			CHECK_EQ(Twin("res.users", "search", R"({"domain": [["@", "like", "$"]]})"), 400);
			CHECK_EQ(Twin("res.users", "search", R"({"order": "@"})"), 422);
			CHECK_EQ(Twin("res.users", "search_read", R"({"fields": ["login", "@"]})"), 400);
			CHECK_EQ(Twin("res.users", "read_group", R"({"groupby": ["@"], "aggregates": ["__count"]})"), 422);
			CHECK_EQ(Twin("res.users", "write", R"({"ids": [#], "values": {"@": "a new one, long enough"}})"), 400);
			{
				const int Through = Twin("sale.order", "search", R"({"domain": [["user_id.@", "like", "$"]]})");
				CHECK(Through == 400 || Through == 404); // 404 for whoever has no right on orders at all
			}
		}
		{ // the core refuses the same, whatever road a search takes
			auto Handle = Host::NewEnvAs(W.Sal);
			FEnv Env(Handle.get());
			const FRecordset All = Env["res.users"];
			CHECK_ERROR("model 'res.users' has no field 'password'", Base::Search(All, FDomain{{"password", ST_LIKE, "$"}}));
			CHECK_ERROR("model 'res.users' has no field 'password'", Base::Search(Env["sale.order"], FDomain{{"user_id.password", ST_LIKE, "$"}}));
			CHECK_ERROR("model 'res.users' has no field 'password' to order by", Base::Search(All, FDomain().OrderBy("password")));
			CHECK_ERROR("model 'res.users' has no field 'password'", All.ReadGroup(FDomain(), {"password"}, {"__count"}));
			CHECK(!Base::Search(All.Sudo(), FDomain{{"password", ST_LIKE, "$argon2id$"}}).IsEmpty()); // the framework's own lookups go on
		}
		const FRemote Users = On(Admin, "res.users", "search_read");
		CHECK_EQ(Users.Error(), std::string());
		CHECK(Users.Status == 200 && Users.Body["records"].size() >= 5);
		CHECK(!Has(Users.Body.dump(), "argon2") && !Has(Users.Body.dump(), "\"password\"") && Has(Users.Body.dump(), "\"login\""));
		const FRemote One = On(Admin, "res.users", "read", JF(R"({"ids": [#]})", {W.Sal})); // every field: every one that may be sent
		CHECK(One.Status == 200 && One.Body["records"].size() == 1 && One.Body["records"][0]["login"] == "sal");
		CHECK(!Has(One.Body.dump(), "argon2") && !Has(One.Body.dump(), "\"password\""));
		const FRemote Described = On(Admin, "res.users", "fields_get");
		CHECK(Described.Status == 200 && !Has(Described.Body.dump(), "\"password\"") && Has(Described.Body.dump(), "\"login\""));
		CHECK(!Has(AskAs(Admin, "GET", "/api/models/res.users").Body.dump(), "\"password\""));
		const FRemote Sessions = On(Admin, "res.users.session", "search_read");
		CHECK_EQ(Sessions.Error(), std::string());
		CHECK(Sessions.Status == 200 && Sessions.Body["records"].size() >= 4 && !Has(Sessions.Body.dump(), "token_hash"));
		CHECK_EQ(On(Admin, "res.users.session", "search", J(R"({"domain": [["token_hash", "like", "a"]]})")).Status, 400);
		CHECK_EQ(On(Admin, "res.users.apikeys", "search", J(R"({"domain": [["key", "like", "$"]]})")).Status, 400);
		CHECK_EQ(On(Admin, "res.users", "default_get").Status, 200);

		// Screens are for whoever may read the model.
		const FRemote Views = On(Sal, "sale.order", "get_views");
		CHECK(Views.Status == 200 && Views.Body["views"].contains("form"));
		CHECK_EQ(AskAs(Sal, "GET", "/api/menus").Status, 200);
		CHECK_EQ(On(Nia, "sale.order", "get_views").Status, 404);
		CHECK_EQ(On(Sal, "ir.ui.view", "search").Status, 404);

		// A first password is given by someone who manages users, who gives their own again.
		const char* Give = "/api/session/password/give";
		CHECK_EQ(AskAs(Sal, "POST", Give, JF(R"({"id": #, "new": "sam's first password", "password": "sal's own password"})", {W.Sam})).Status, 403);
		CHECK_EQ(AskAs(Eva, "POST", Give, JF(R"({"id": #, "new": "sam's first password", "password": "not eva's"})", {W.Sam})).Status, 422);
		CHECK_EQ(AskAs(Eva, "POST", Give, JF(R"({"id": #, "new": "short", "password": "eva's own password"})", {W.Sam})).Status, 422);
		CHECK_EQ(AskAs(Eva, "POST", Give, J(R"({"id": 1, "new": "for the system itself", "password": "eva's own password"})")).Status, 422);
		CHECK_EQ(AskAs(Eva, "POST", Give, JF(R"({"id": #, "new": "sam's first password", "password": "eva's own password"})", {W.Sam})).Status, 200);
		const Server::FReply Sam = In("sam", "sam's first password");
		CHECK(Sam.Status == 200 && FJsonDoc::parse(Sam.Body)["must_change_password"] == true);
		CHECK_EQ(AskAs(With(CookieSet(Sam, "session_id")), "GET", "/api").Status, 403);
	});

	Run("hidden: what is not there for a user is answered as what does not exist: models, menus, actions, fields and views (H1, H2, H3)", [&]
	{
		OwnClock();
		const Server::FHeaders Sal = LogIn("sal", SalPw), Nia = LogIn("nia", NiaPw), Eva = LogIn("eva", EvaPw), Admin = LogIn("admin", AdminPw);
		const auto Names = [](const FJsonDoc& List, const char* Key = "name")
		{
			std::set<std::string> Out;
			for (const FJsonDoc& One : List)
			{
				Out.insert(One.value(Key, std::string()));
			}
			return Out;
		};
		const auto ModelsOf = [&](const Server::FHeaders& Who)
		{ return Names(AskAs(Who, "GET", "/api/models").Body, "model"); };
		const auto On1 = [](const char* Action)
		{ return std::string("/api/models/@/") + Action; };

		// H2, models. Nia holds no role: orders are not there for her. Sal sells: settings are not there for him.
		for (const char* Action : {"search", "read", "search_read", "get_views", "onchange", "create", "fields_get"})
		{
			CHECK_EQ(SameAnswer(Nia, "POST", On1(Action), "{}", "sale.order", "sale.ordex"), 404);
			CHECK_EQ(SameAnswer(Sal, "POST", On1(Action), "{}", "ir.config_parameter", "ir.config_paramete"), 404);
		}
		CHECK_EQ(SameAnswer(Nia, "GET", "/api/models/@", "", "sale.order", "sale.ordex"), 404);
		// The tables that say what exists and who may use it are not an ordinary user's to read.
		for (const char* Table : {"ir.model", "ir.model.access", "ir.rule", "res.groups", "ir.ui.menu", "ir.actions.act_window", "ir.ui.view", "ir.model.data"})
		{
			CHECK_EQ(SameAnswer(Sal, "POST", On1("search_read"), "{}", Table, "no.such.table"), 404);
		}
		CHECK_EQ(On(Eva, "res.groups", "search").Status, 200); // whoever manages users reads roles
		CHECK(ModelsOf(Sal).count("sale.order") && !ModelsOf(Sal).count("ir.config_parameter") && !ModelsOf(Sal).count("ir.model") && !ModelsOf(Sal).count("res.groups"));
		CHECK(!ModelsOf(Nia).count("sale.order") && !ModelsOf(Eva).count("sale.order") && ModelsOf(Eva).count("res.groups"));
		CHECK(ModelsOf(Admin).count("ir.config_parameter") && ModelsOf(Admin).count("sale.order"));
		// Allowed something on a model, a user is told plainly what they may not do with it: nothing is given away.
		const FRemote NoDelete = On(Sal, "sale.order", "unlink", JF(R"({"ids": [#]})", {W.Own}));
		CHECK(NoDelete.Status == 403 && Has(NoDelete.Error(), "you may not unlink"));

		// Which apps there are is the administrators' to know: the list, the names in the server's card, and which app gave a field or a method.
		CHECK_EQ(SameAnswer(Sal, "GET", "/api/@", "", "apps", "appz"), 404);
		CHECK_EQ(AskAs(Admin, "GET", "/api/apps").Status, 200);
		CHECK(!AskAs(Sal, "GET", "/api").Body.contains("installed") && AskAs(Sal, "GET", "/api").Body.contains("languages") && AskAs(Admin, "GET", "/api").Body.contains("installed"));
		CHECK(!Has(AskAs(Sal, "GET", "/api/models/res.partner").Body.dump(), "\"apps\"") && Has(AskAs(Admin, "GET", "/api/models/res.partner").Body.dump(), "\"apps\""));
		CHECK(!Has(AskAs(Sal, "GET", "/api/nowhere").Error(), "apps"));

		// What a user may do with a model comes with its screens, so that a client shows no button the server would refuse.
		const auto May = [&](const Server::FHeaders& Who, const char* Model)
		{ return On(Who, Model, "get_views", J(R"({"views": [[null, "list"]]})")).Body["may"].dump(); };
		CHECK_EQ(May(Eva, "res.currency"), std::string(R"({"create":false,"unlink":false,"write":false})")); // she reads currencies, no more
		CHECK_EQ(May(Eva, "res.partner"), std::string(R"({"create":true,"unlink":true,"write":true})"));     // Access Rights is built on Contact Creation
		CHECK_EQ(May(Sal, "res.partner"), std::string(R"({"create":true,"unlink":false,"write":true})"));
		CHECK_EQ(May(Sal, "sale.order"), std::string(R"({"create":true,"unlink":false,"write":true})")); // deleting orders is the sales administrator's
		CHECK_EQ(May(Admin, "sale.order"), std::string(R"({"create":true,"unlink":true,"write":true})"));
		CHECK_EQ(AskAs(Sal, "GET", "/api/models/sale.order").Body["may"].dump(), May(Sal, "sale.order"));

		// H1, menus: only what a user's roles are given, and only what opens something they may read.
		const auto MenusOf = [&](const Server::FHeaders& Who)
		{ return AskAs(Who, "GET", "/api/menus").Body; };
		const auto Under = [&](const FJsonDoc& Menus, const char* Root)
		{
			for (const FJsonDoc& One : Menus)
			{
				if (One["name"] == Root)
				{
					return Names(One["children"]);
				}
			}
			return std::set<std::string>{"(no such menu)"};
		};
		CHECK(Names(MenusOf(Sal)) == (std::set<std::string>{"Contacts", "Sales"}));
		CHECK(Under(MenusOf(Sal), "Contacts") == (std::set<std::string>{"Contacts"})); // Configuration is the administrators'
		CHECK(Under(MenusOf(Sal), "Sales") == (std::set<std::string>{"Orders", "Customers"}));
		CHECK(Names(MenusOf(Eva)) == (std::set<std::string>{"Contacts", "Settings"})); // reads contacts, manages users, sells nothing
		CHECK(Under(MenusOf(Eva), "Settings") == (std::set<std::string>{"Users", "Roles", "Companies"}));
		CHECK(MenusOf(Nia).is_array() && MenusOf(Nia).empty());
		CHECK(Under(MenusOf(Admin), "Contacts") == (std::set<std::string>{"Contacts", "Configuration"}));
		CHECK(!Has(MenusOf(Sal).dump(), "group")); // which roles a menu is for is not sent
		// A window action that opens what a user may not read is answered as one that does not exist.
		st_id Orders = 0, Customers = 0;
		AsSystem([&](FEnv& Env)
		{
			Orders = Env.Ref("sale.action_orders").Id();
			Customers = Env.Ref("contacts.action_partners").Id();
		});
		CHECK_EQ(SameAnswer(Eva, "GET", "/api/actions/@", "", std::to_string(Orders), "987654"), 404);
		CHECK_EQ(SameAnswer(Nia, "GET", "/api/actions/@", "", std::to_string(Customers), "987654"), 404);
		CHECK_EQ(AskAs(Sal, "GET", "/api/actions/" + std::to_string(Orders)).Status, 200);
		CHECK_EQ(AskAs(Eva, "GET", "/api/actions/" + std::to_string(Customers)).Status, 200);

		// H3, fields. A customer's revenue is for the sales roles; the list of a customer's orders is for whoever may read orders.
		// Eva is let write contacts for this, so that nothing but the field stands between her and the answer.
		const auto Holds = [&](const char* Role, uint32_t How)
		{
			AsSystem([&](FEnv& Env)
			{
				const st_id Id = Env.Ref(Role).Id();
				Base::Write(Env["res.users"].Browse({W.Eva}), Env.Vals({{"group_ids", FValue::Ids(&Id, 1, How)}}));
				Env.Commit();
			});
		};
		Holds("base.group_partner_manager", ST_IDS_ADD);
		const auto Kept = [&](const char* Action, const char* Body, int Status)
		{ CHECK_EQ(SameAnswer(Eva, "POST", std::string("/api/models/res.partner/") + Action, Body, "revenue", "revenux", {W.Partner}), Status); };
		Kept("read", R"({"ids": [#], "fields": ["name", "@"]})", 400);
		Kept("search", R"({"domain": [["@", ">", 0]]})", 400);
		Kept("search", R"({"order": "@ desc"})", 422);
		Kept("search_read", R"({"fields": ["@"]})", 400);
		Kept("read_group", R"({"groupby": ["@"], "aggregates": ["__count"]})", 422);
		Kept("read_group", R"({"groupby": [], "aggregates": ["@:sum"]})", 422);
		Kept("write", R"({"ids": [#], "values": {"@": 5}})", 400);
		Kept("create", R"({"values": {"name": "New", "@": 5}})", 400);
		Kept("onchange", R"({"values": {"name": "x"}, "field": "@"})", 400);
		CHECK_EQ(SameAnswer(Eva, "POST", "/api/models/res.partner/search", R"({"domain": [["@.name", "=", "O-own"]]})", "order_ids", "order_idx"), 400);
		const auto FieldsOf = [&](const Server::FHeaders& Who)
		{ return Names(AskAs(Who, "GET", "/api/models/res.partner").Body["fields"]); };
		CHECK(FieldsOf(Sal).count("revenue") && FieldsOf(Sal).count("order_ids") && FieldsOf(Admin).count("revenue"));
		CHECK(!FieldsOf(Eva).count("revenue") && !FieldsOf(Eva).count("order_ids") && FieldsOf(Eva).count("name"));
		const FRemote Hers = On(Eva, "res.partner", "search_read", JF(R"({"domain": [["id", "=", #]]})", {W.Partner}));
		const FRemote His = On(Sal, "res.partner", "search_read", JF(R"({"domain": [["id", "=", #]]})", {W.Partner}));
		CHECK(Hers.Status == 200 && Hers.Body["records"].size() == 1 && Hers.Body["records"][0].contains("name"));
		CHECK(!Hers.Body["records"][0].contains("revenue") && !Hers.Body["records"][0].contains("order_ids"));
		CHECK(His.Status == 200 && His.Body["records"].size() == 1 && His.Body["records"][0].contains("revenue") && His.Body["records"][0].contains("order_ids"));
		// The screens: the field, its label and the page kept for the sales roles are gone, and nothing says they were there.
		const auto Screen = [&](const Server::FHeaders& Who, const char* Type = "form")
		{
			const FRemote Got = On(Who, "res.partner", "get_views", J((std::string(R"({"views": [[null, ")") + Type + R"("]]})").c_str()));
			CHECK_EQ(Got.Error(), std::string());
			return Got.Status == 200 ? Got.Body.dump() : std::string();
		};
		const std::string HerScreen = Screen(Eva), HisScreen = Screen(Sal);
		// The page of orders is marked for no role: it goes because the list in it is not there for her, and nothing is left in it.
		CHECK(!Has(HerScreen, "revenue") && !Has(HerScreen, "order_ids") && !Has(HerScreen, "Orders") && !Has(HerScreen, "groups") && Has(HerScreen, "credit_limit"));
		CHECK(Has(HisScreen, "revenue") && Has(HisScreen, "order_ids") && Has(HisScreen, "Orders") && !Has(HisScreen, "groups=") && !Has(HisScreen, "group_sale"));
		// The list's credit limit is a field she has, in a column marked for the sales roles: the column goes, the field stays hers.
		const auto ListArch = [&](const Server::FHeaders& Who)
		{
			const FRemote Got = On(Who, "res.partner", "get_views", J(R"({"views": [[null, "list"]]})"));
			return Got.Status == 200 ? Got.Body["views"]["list"]["arch"].get<std::string>() : std::string("(refused)");
		};
		CHECK(!Has(ListArch(Eva), "credit_limit") && Has(ListArch(Eva), "name") && !Has(ListArch(Eva), "groups") && FieldsOf(Eva).count("credit_limit"));
		CHECK(Has(ListArch(Sal), "credit_limit") && !Has(ListArch(Sal), "groups"));
		// What a method gives back leaves the kept fields out too: the defaults of a new contact.
		const FRemote HerNew = On(Eva, "res.partner", "default_get"), HisNew = On(Sal, "res.partner", "default_get");
		CHECK(HerNew.Status == 200 && HerNew.Body["values"].contains("type") && !HerNew.Body["values"].contains("t_remark"));
		CHECK(HisNew.Status == 200 && HisNew.Body["values"].value("t_remark", std::string()) == "in house");
		// A field that reads a kept field through a link is kept for the same roles.
		CHECK(FieldsOf(Sal).count("t_parent_remark") && FieldsOf(Sal).count("t_remark") && !FieldsOf(Eva).count("t_parent_remark") && !FieldsOf(Eva).count("t_remark"));
		CHECK_EQ(SameAnswer(Eva, "POST", "/api/models/res.partner/read", R"({"ids": [#], "fields": ["@"]})", "t_parent_remark", "t_parent_remarx", {W.Partner}), 400);
		// A role named with "!" keeps a field from its holders (Odoo's groups="a,!b"): everyone but the
		// salespeople, the salespeople but no sales administrator; a role nobody holds keeps it from nobody.
		CHECK(FieldsOf(Eva).count("t_house") && !FieldsOf(Sal).count("t_house") && !FieldsOf(Admin).count("t_house"));
		CHECK(FieldsOf(Sal).count("t_floor") && !FieldsOf(Eva).count("t_floor") && !FieldsOf(Admin).count("t_floor"));
		CHECK(FieldsOf(Eva).count("t_open") && FieldsOf(Sal).count("t_open") && FieldsOf(Admin).count("t_open"));
		CHECK_EQ(SameAnswer(Sal, "POST", "/api/models/res.partner/read", R"({"ids": [#], "fields": ["@"]})", "t_house", "t_housx", {W.Partner}), 400);
		{ // The same in a screen, and a part with an empty list is for nobody.
			FJsonDoc Values = {{"name", "t.partner.roles"}, {"model", "res.partner"}, {"type", "form"}, {"priority", 99}};
			Values["arch"] = R"(<form><field name="name"/><separator string="NotSales" groups="!sale.group_sale_salesman"/><separator string="SalesNotBoss" groups="sale.group_sale_salesman,!sale.group_sale_manager"/><separator string="NobodyAtAll" groups=""/><separator string="Everyone"/></form>)";
			const FRemote Made = On(Admin, "ir.ui.view", "create", FJsonDoc{{"values", Values}});
			CHECK_EQ(Made.Error(), std::string());
			const st_id View = Made.Status == 200 ? Made.Body.value("id", st_id(0)) : 0;
			const auto Parts = [&](const Server::FHeaders& Who)
			{
				const FRemote Got = On(Who, "res.partner", "get_views", JF(R"({"views": [[#, "form"]]})", {View}));
				const std::string Arch = Got.Status == 200 ? Got.Body["views"]["form"]["arch"].get<std::string>() : std::string("(refused)");
				std::string Seen;
				for (const char* Part : {"NotSales", "SalesNotBoss", "NobodyAtAll", "Everyone", "groups"})
				{
					Seen += Has(Arch, Part) ? std::string(Part) + " " : std::string();
				}
				return Seen;
			};
			CHECK_EQ(Parts(Eva), std::string("NotSales Everyone "));
			CHECK_EQ(Parts(Sal), std::string("SalesNotBoss Everyone "));
			CHECK_EQ(Parts(Admin), std::string("Everyone "));
			CHECK_EQ(On(Admin, "ir.ui.view", "unlink", JF(R"({"ids": [#]})", {View})).Error(), std::string());
		}
		// The server says which links the person may open: a salesperson a customer's company, nobody a model kept from them.
		const auto Opens = [&](const Server::FHeaders& Who, const char* Model, const char* Field)
		{
			const FRemote Got = AskAs(Who, "GET", (std::string("/api/models/") + Model).c_str());
			for (const FJsonDoc& One : Got.Status == 200 ? Got.Body["fields"] : FJsonDoc::array())
			{
				if (One.value("name", std::string()) == Field)
				{
					return One.value("open", false);
				}
			}
			return false;
		};
		CHECK(Opens(Sal, "sale.order", "partner_id") && Opens(Admin, "sale.order", "partner_id") && Opens(Eva, "res.partner", "parent_id"));
		CHECK(!Opens(Sal, "sale.order", "line_ids") && !Opens(Sal, "res.partner", "order_ids") && !Opens(Sal, "res.partner", "name"));
		CHECK(FieldsOf(Sal).count("t_job") && !Opens(Sal, "res.partner", "t_job") && !Opens(Eva, "res.partner", "t_job") && Opens(Admin, "res.partner", "t_job"));
		// The core holds the same line for code that searches as the user, and none for the system.
		{
			auto Handle = Host::NewEnvAs(W.Eva);
			FEnv Env(Handle.get());
			const FRecordset Partners = Env["res.partner"];
			CHECK_ERROR("model 'res.partner' has no field 'revenue'", Base::Search(Partners, FDomain{{"revenue", ST_GT, 0.0}}));
			CHECK_ERROR("model 'res.partner' has no field 'revenue' to order by", Base::Search(Partners, FDomain().OrderBy("revenue")));
			CHECK_ERROR("model 'res.partner' has no field 'revenue'", Partners.ReadGroup(FDomain(), {"revenue"}, {"__count"}));
			CHECK(Base::Search(Partners.Sudo(), FDomain{{"revenue", ST_GE, 0.0}}).Num() >= 1);
		}

		// A role given or taken away shows at the very next request.
		Holds("sale.group_sale_salesman", ST_IDS_ADD);
		CHECK(FieldsOf(Eva).count("revenue") && Names(MenusOf(Eva)).count("Sales") && Has(Screen(Eva), "revenue"));
		CHECK_EQ(AskAs(Eva, "GET", "/api/actions/" + std::to_string(Orders)).Status, 200);
		Holds("sale.group_sale_salesman", ST_IDS_REMOVE);
		CHECK(!FieldsOf(Eva).count("revenue") && !Names(MenusOf(Eva)).count("Sales") && !Has(Screen(Eva), "revenue"));
	});

	Run("settings: roles read under their heading, what a role may do, a user's keys and a made-up password, for who manages users (S1)", [&]
	{
		OwnClock();
		const Server::FHeaders Sal = LogIn("sal", SalPw), Nia = LogIn("nia", NiaPw), Eva = LogIn("eva", EvaPw);
		st_id Salesman = 0, Manager = 0, Internal = 0, System = 0, Intern = 0;
		AsSystem([&](FEnv& Env)
		{
			Salesman = Env.Ref("sale.group_sale_salesman").Id();
			Manager = Env.Ref("sale.group_sale_manager").Id();
			Internal = Env.Ref("base.group_user").Id();
			System = Env.Ref("base.group_system").Id();
			// A role of the database's own, built on the salesperson's, that forbids deleting order lines.
			Intern = Base::Create(Env["res.groups"], Env.Vals({{"name", "Intern"}, {"implied_ids", FValue::Ids({Salesman})}})).Id();
			Base::Create(Env["ir.model.access"], Env.Vals({{"name", "intern lines"}, {"model_id", FValue::Ref(Env.Ref("sale.model_sale_order_line").Id())}, {"group_id", FValue::Ref(Intern)}, {"perm_unlink", true}, {"mode", "forbid"}}));
			Env.Commit();
		});
		const auto Role = [&](st_id Id, const char* Field)
		{ return On(Eva, "res.groups", "read", JF(R"({"ids": [#], "fields": ["full_name", "access_summary"]})", {Id})).Body["records"][0][Field]; };
		const auto Line = [](const FJsonDoc& Summary, const char* Model)
		{
			for (const FJsonDoc& One : Summary["models"])
			{
				if (One["model"] == Model)
				{
					return One;
				}
			}
			return FJsonDoc(FJsonDoc::object());
		};
		const auto Does = [&](const FJsonDoc& Summary, const char* Model)
		{
			const FJsonDoc One = Line(Summary, Model);
			return std::string(One.value("read", false) ? "r" : "-") + (One.value("write", false) ? "w" : "-") + (One.value("create", false) ? "c" : "-") + (One.value("unlink", false) ? "d" : "-");
		};

		// A role reads under its heading, as Odoo 19 names it; a role with no heading by its name alone.
		CHECK_EQ(Role(Manager, "full_name").dump(), std::string(R"("Sales / Administrator")"));
		CHECK_EQ(Role(Salesman, "full_name").dump(), std::string(R"("Sales / User: Own Documents Only")"));
		CHECK_EQ(Role(System, "full_name").dump(), std::string(R"("Administration / Settings")"));
		CHECK_EQ(Role(Internal, "full_name").dump(), std::string(R"("Internal User")"));
		CHECK_EQ(On(Eva, "res.groups", "name_search", J(R"({"name": "Sales /"})")).Body["result"].size(), size_t(3)); // found by the heading too

		// What a role may do counts the roles it is built on, less what is forbidden.
		const FJsonDoc Own = Role(Salesman, "access_summary"), All = Role(Manager, "access_summary"), Kept = Role(Intern, "access_summary");
		CHECK_EQ(Does(Own, "sale.order"), std::string("rwc-"));
		CHECK_EQ(Does(All, "sale.order"), std::string("rwcd")); // deleting orders is the administrator's own row
		CHECK_EQ(Does(Own, "sale.order.line"), std::string("rwcd"));
		CHECK_EQ(Does(Own, "res.partner"), std::string("rwc-"));
		CHECK_EQ(Does(Role(Internal, "access_summary"), "res.partner"), std::string("r---"));
		CHECK_EQ(Does(Own, "ir.rule"), std::string("----")); // not a salesperson's: no line at all
		CHECK(Line(Own, "ir.rule").empty() && Line(Own, "sale.order")["name"] == "Sales order" && Line(Own, "sale.order")["never"].empty());
		CHECK_EQ(Does(Kept, "sale.order.line"), std::string("rwc-")); // the forbid takes deleting away
		CHECK_EQ(Line(Kept, "sale.order.line")["never"].dump(), std::string(R"(["unlink"])"));
		CHECK_EQ(Does(Kept, "sale.order"), std::string("rwc-")); // and it has what the salesperson has
		CHECK(Own["rest"] == false && All["rest"] == false && Role(System, "access_summary")["rest"] == true);
		const auto Reaches = [](const FJsonDoc& Summary, const char* Text)
		{
			return std::any_of(Summary["rules"].begin(), Summary["rules"].end(), [&](const FJsonDoc& Rule)
			{ return Rule["text"] == Text && Rule["forbid"] == false && Rule["model"] == "Sales order"; });
		};
		CHECK(Reaches(Own, "Orders where the user is the salesperson, or nobody is") && !Reaches(Own, "Every order"));
		CHECK(Reaches(All, "Orders where the user is the salesperson, or nobody is") && Reaches(All, "Every order"));
		// Nobody writes it, and it is not there for someone who does not manage users.
		CHECK_EQ(On(Eva, "res.groups", "write", JF(R"({"ids": [#], "values": {"access_summary": {"models": []}}})", {Intern})).Status, 422);
		CHECK_EQ(On(Sal, "res.groups", "read", JF(R"({"ids": [#], "fields": ["access_summary"]})", {Salesman})).Status, 404);

		// The screens: for who manages users, with the client's widgets named and no New or Delete on roles.
		const auto Screen = [&](const char* Model, const char* Kind)
		{ return On(Eva, Model, "get_views", FJsonDoc{{"views", FJsonDoc::array({FJsonDoc::array({false, Kind})})}}).Body["views"][Kind].value("arch", std::string()); };
		CHECK(Has(Screen("res.users", "form"), R"(widget="roles")") && Has(Screen("res.users", "form"), R"(<widget name="user_access")"));
		CHECK(Has(Screen("res.groups", "form"), R"(widget="role_rights")") && Has(Screen("res.groups", "form"), R"(create="0")") && Has(Screen("res.groups", "list"), R"(delete="0")"));

		// A new user is made from the screen's values; who holds a role is changed from the role's side too.
		const FRemote Made = On(Eva, "res.users", "create", JF(R"({"values": {"name": "Tom Reyes", "login": "tom", "group_ids": [#]}})", {Salesman}));
		CHECK_EQ(Made.Status, 200);
		const st_id Tom = Made.Body.value("id", int64_t(0));
		CHECK_EQ(On(Eva, "res.groups", "write", JF(R"({"ids": [#], "values": {"user_ids": {"add": [#]}}})", {Intern, Tom})).Status, 200);
		CHECK(Has(On(Eva, "res.users", "read", JF(R"({"ids": [#], "fields": ["group_ids"]})", {Tom})).Body["records"][0]["group_ids"].dump(), std::to_string(Intern).c_str()));

		// A password the server makes up: said once, 16 characters, to be changed at the first login.
		const char* Give = "/api/session/password/give";
		CHECK_EQ(AskAs(Sal, "POST", Give, FJsonDoc{{"id", Tom}, {"password", SalPw}}).Status, 403);
		CHECK_EQ(AskAs(Eva, "POST", Give, FJsonDoc{{"id", Tom}, {"password", "not eva's"}}).Status, 422);
		const FRemote Given = AskAs(Eva, "POST", Give, FJsonDoc{{"id", Tom}, {"password", EvaPw}});
		const std::string First = Given.Body.value("password", std::string());
		CHECK(Given.Status == 200 && First.size() == 16);
		const FRemote Again = AskAs(Eva, "POST", Give, FJsonDoc{{"id", Tom}, {"password", EvaPw}});
		CHECK(Again.Status == 200 && Again.Body.value("password", std::string()).size() == 16 && Again.Body.value("password", std::string()) != First); // another one each time
		CHECK_EQ(In("tom", First).Status, 401);                                                                                                         // the one before is gone
		const Server::FReply TomIn = In("tom", Again.Body.value("password", std::string()));
		CHECK(TomIn.Status == 200 && FJsonDoc::parse(TomIn.Body)["must_change_password"] == true);
		const FRemote Typed = AskAs(Eva, "POST", Give, FJsonDoc{{"id", Tom}, {"new", "tom's typed password"}, {"password", EvaPw}});
		CHECK(Typed.Status == 200 && !Typed.Body.contains("password"));                                          // one that was typed is not said back
		CHECK_EQ(AskAs(Eva, "POST", Give, FJsonDoc{{"id", Tom}, {"new", ""}, {"password", EvaPw}}).Status, 422); // an empty one is not "make one up"

		// A user's keys, for who may take them away: which there are, never the keys.
		const char* Of = "/api/session/apikeys/of";
		const FRemote Key = AskAs(Sal, "POST", "/api/session/apikeys", FJsonDoc{{"name", "stock sync"}, {"password", SalPw}});
		CHECK_EQ(Key.Status, 200);
		const FRemote Seen = AskAs(Eva, "POST", Of, FJsonDoc{{"id", W.Sal}});
		CHECK(Seen.Status == 200 && Seen.Body.size() == 1 && Seen.Body[0]["name"] == "stock sync" && Seen.Body[0]["id"] == Key.Body["id"]);
		CHECK(!Has(Seen.Body.dump(), Key.Body.value("key", std::string("?")).c_str()) && (Seen.Body.empty() || !Seen.Body[0].contains("key")));
		CHECK_EQ(AskAs(Eva, "POST", Of, FJsonDoc{{"id", W.Nia}}).Body.dump(), std::string("[]"));
		CHECK_EQ(AskAs(Sal, "POST", Of, FJsonDoc{{"id", W.Sal}}).Status, 403); // his own are under /api/session/apikeys
		CHECK_EQ(AskAs(Nia, "POST", Of, FJsonDoc{{"id", W.Sal}}).Status, 403);
		CHECK_EQ(AskAs(Eva, "POST", Of, J("{}")).Status, 422);
		CHECK_EQ(AskAs(Eva, "GET", Of).Status, 405);
		CHECK_EQ(AskAs(Server::FHeaders{{"Authorization", "Bearer " + Key.Body.value("key", std::string())}}, "POST", Of, FJsonDoc{{"id", W.Sal}}).Status, 403); // not with a key
		CHECK_EQ(AskAs(Eva, "POST", "/api/session/apikeys/revoke", FJsonDoc{{"id", Key.Body["id"]}}).Status, 200);
		CHECK_EQ(AskAs(Eva, "POST", Of, FJsonDoc{{"id", W.Sal}}).Body.dump(), std::string("[]"));

		AsSystem([&](FEnv& Env) { // the world is left as it was found
			Base::Unlink(Env["res.users"].Browse({Tom}));
			Base::Unlink(Base::Search(Env["ir.model.access"], FDomain{{"group_id", ST_EQ, FValue::Ref(Intern)}}));
			Base::Unlink(Env["res.groups"].Browse({Intern}));
			Env.Commit();
		});
	});

	Run("companies: a session works in the companies it ticked, a contact lists several, and a link the record's companies do not all share is refused (M1)", [&]
	{
		OwnClock();
		const Server::FHeaders Sal = LogIn("sal", SalPw);
		Server::FHeaders Admin = LogIn("admin", AdminPw);
		st_id South = 0, AdminId = 0;
		const auto Theirs = [&](std::initializer_list<st_id> Companies)
		{
			AsSystem([&](FEnv& Env)
			{
				Base::Write(Env["res.users"].Browse({AdminId}), Env.Vals({{"company_ids", FValue::Ids(Companies)}}));
				Env.Commit();
			});
		};
		AsSystem([&](FEnv& Env)
		{
			South = Base::Create(Env["res.company"], Env.Vals({{"name", "South"}, {"currency_id", FValue::Ref(Env.Ref("base.USD").Id())}})).Id();
			AdminId = Env.Ref("base.user_admin").Id();
			Env.Commit();
		});
		Theirs({W.Company, South});
		const char* Pick = "/api/session/companies";
		const std::string Main = std::to_string(W.Company), Other = std::to_string(South);
		const auto Working = [&](const Server::FHeaders& Who)
		{ return AskAs(Who, "GET", "/api/session").Body["allowed_company_ids"].dump(); };
		const auto Choose = [&](const Server::FHeaders& Who, std::initializer_list<st_id> Companies)
		{ return AskAs(Who, "POST", Pick, FJsonDoc{{"ids", IdList(Companies)}}); };
		const auto Saying = [](std::initializer_list<st_id> Companies)
		{ return FJsonDoc{{"allowed_company_ids", IdList(Companies)}}; };
		const auto Sees = [&](const Server::FHeaders& Who, const char* Model, st_id Id, const FJsonDoc& Context = FJsonDoc::object())
		{
			const FRemote Got = On(Who, Model, "count", FJsonDoc{{"domain", FJsonDoc::array({FJsonDoc::array({"id", "=", Id})})}, {"context", Context}});
			return Got.Status == 200 && Got.Body.value("count", 0) == 1;
		};

		// Until it chooses, a session works in its user's own company alone; the picker is told all of theirs by name.
		const FRemote Me = AskAs(Admin, "GET", "/api/session");
		CHECK(Me.Status == 200 && Me.Body["allowed_company_ids"].dump() == "[" + Main + "]" && Me.Body["companies"].size() == 2 && Me.Body["company_ids"].size() == 2);
		CHECK(Has(Me.Body["companies"].dump(), "South"));
		// The choice is kept with the session, the current one first; a company said twice counts once.
		const FRemote Both = Choose(Admin, {South, W.Company, South});
		CHECK(Both.Status == 200 && Both.Body["allowed_company_ids"].dump() == "[" + Other + "," + Main + "]");
		CHECK_EQ(Working(Admin), "[" + Other + "," + Main + "]");
		CHECK_EQ(Working(LogIn("admin", AdminPw)), "[" + Main + "]"); // another session of the same user chooses for itself
		// A company that is not theirs and one that does not exist are refused in the same words, and nothing is kept.
		const FRemote NotHis = Choose(Sal, {South}), NoSuch = Choose(Sal, {987654});
		CHECK(NotHis.Status == 403 && NoSuch.Status == 403);
		CHECK(Has(NotHis.Error(), "is not one of the companies you work in") && Has(NoSuch.Error(), "is not one of the companies you work in"));
		CHECK_EQ(Choose(Sal, {W.Company, South}).Status, 403);
		CHECK_EQ(Working(Sal), "[" + Main + "]");
		CHECK_EQ(AskAs(Admin, "POST", Pick, J("{}")).Status, 422);
		CHECK_EQ(AskAs(Admin, "POST", Pick, J(R"({"ids": []})")).Status, 422);
		CHECK_EQ(AskAs(Admin, "POST", Pick, J(R"({"ids": ["1"]})")).Status, 422);
		CHECK_EQ(AskAs(Admin, "POST", Pick, J(R"({"ids": 1})")).Status, 422);
		CHECK_EQ(AskAs(Admin, "GET", Pick).Status, 405);
		const FRemote Key = AskAs(Admin, "POST", "/api/session/apikeys", FJsonDoc{{"name", "books"}, {"password", AdminPw}});
		const Server::FHeaders Keyed{{"Authorization", "Bearer " + Key.Body.value("key", std::string())}};
		CHECK(Key.Status == 200 && Choose(Keyed, {South}).Status == 403); // a key says its companies with each request

		// A new order starts in the current company, and a list shows the orders of the companies ticked.
		const FRemote Made = On(Admin, "sale.order", "create", FJsonDoc{{"values", {{"partner_id", W.Partner}}}});
		CHECK_EQ(Made.Error(), std::string());
		const st_id SouthOrder = Made.Status == 200 ? Made.Body.value("id", st_id(0)) : 0;
		const FRemote Where = On(Admin, "sale.order", "read", JF(R"({"ids": [#], "fields": ["company_id"]})", {SouthOrder}));
		CHECK(Where.Status == 200 && Where.Body["records"].size() == 1 && Where.Body["records"][0]["company_id"]["id"] == South);
		CHECK(Sees(Admin, "sale.order", SouthOrder) && Sees(Admin, "sale.order", W.Own));
		CHECK_EQ(Choose(Admin, {W.Company}).Status, 200);
		CHECK(!Sees(Admin, "sale.order", SouthOrder) && Sees(Admin, "sale.order", W.Own));
		// A list of linked records names the ones its reader may read: a customer's orders are those of the companies ticked.
		const auto OrdersOf = [&](const Server::FHeaders& Who, const FJsonDoc& Context = FJsonDoc::object())
		{
			const FRemote Got = On(Who, "res.partner", "read", FJsonDoc{{"ids", IdList({W.Partner})}, {"fields", {"order_ids"}}, {"context", Context}});
			return Got.Status == 200 && Got.Body["records"].size() == 1 ? Got.Body["records"][0]["order_ids"].dump() : Got.Error();
		};
		const std::string SouthLast = "," + std::to_string(SouthOrder) + "]";                                     // the South order was made last
		CHECK(Has(OrdersOf(Admin), std::to_string(W.Other).c_str()) && !Has(OrdersOf(Admin), SouthLast.c_str())); // only the main company is ticked now
		CHECK(Has(OrdersOf(Admin, Saying({W.Company, South})), std::to_string(W.Other).c_str()) && Has(OrdersOf(Admin, Saying({W.Company, South})), SouthLast.c_str()));
		CHECK_EQ(OrdersOf(Admin, Saying({South})), "[" + std::to_string(SouthOrder) + "]");
		CHECK_EQ(OrdersOf(Sal), "[" + std::to_string(W.Own) + "]"); // and a salesperson's are their own
		// A request can say its own companies (Odoo's allowed_company_ids), for itself alone, and only the user's.
		CHECK(Sees(Admin, "sale.order", SouthOrder, Saying({South})) && !Sees(Admin, "sale.order", W.Own, Saying({South})));
		CHECK(!Sees(Admin, "sale.order", SouthOrder) && Working(Admin) == "[" + Main + "]");
		{ // also between the calls of one request: the second counts in the session's companies again
			const auto Count = [&](int Id, const FJsonDoc& Context)
			{ return FJsonDoc{{"jsonrpc", "2.0"}, {"id", Id}, {"method", "sale.order.count"}, {"params", {{"domain", FJsonDoc::array({FJsonDoc::array({"id", "=", SouthOrder})})}, {"context", Context}}}}; };
			for (const char* Route : {"/api/rpc", "/api/rpc/atomic"})
			{ // each on its own, and all in one transaction
				const FRemote Two = AskAs(Admin, "POST", Route, FJsonDoc::array({Count(1, Saying({South})), Count(2, FJsonDoc::object())}));
				CHECK(Two.Status == 200 && Two.Body.size() == 2 && Two.Body[0]["result"]["count"] == 1 && Two.Body[1]["result"]["count"] == 0);
			}
		}
		CHECK_EQ(On(Sal, "sale.order", "count", FJsonDoc{{"context", Saying({South})}}).Status, 403);
		CHECK_EQ(On(Sal, "sale.order", "count", FJsonDoc{{"context", Saying({W.Company, 987654})}}).Status, 403);
		CHECK_EQ(On(Admin, "sale.order", "count", FJsonDoc{{"context", J(R"({"allowed_company_ids": 1})")}}).Status, 400);
		CHECK_EQ(On(Admin, "sale.order", "count", FJsonDoc{{"context", J(R"({"allowed_company_ids": ["1"]})")}}).Status, 400);
		// A key works in all of its user's companies unless the request says otherwise.
		CHECK(Sees(Keyed, "sale.order", SouthOrder) && Sees(Keyed, "sale.order", W.Own) && !Sees(Keyed, "sale.order", W.Own, Saying({South})));

		// A contact lists the companies that share it; none listed: every company's.
		CHECK_EQ(Choose(Admin, {W.Company, South}).Status, 200);
		const auto Contact = [&](const char* Name, std::initializer_list<st_id> Companies)
		{
			const FRemote Got = On(Admin, "res.partner", "create", FJsonDoc{{"values", {{"name", Name}, {"company_ids", IdList(Companies)}}}});
			CHECK_EQ(Got.Error(), std::string());
			return Got.Status == 200 ? Got.Body.value("id", st_id(0)) : st_id(0);
		};
		const st_id Shared = Contact("Everyone's", {}), SouthOnly = Contact("South's", {South}), Two = Contact("Both's", {W.Company, South});
		CHECK(Sees(Sal, "res.partner", Shared) && Sees(Sal, "res.partner", Two) && !Sees(Sal, "res.partner", SouthOnly));
		CHECK(Sees(Admin, "res.partner", SouthOnly) && !Sees(Admin, "res.partner", SouthOnly, Saying({W.Company})) && Sees(Admin, "res.partner", Two, Saying({W.Company})));
		CHECK(Sees(Admin, "res.partner", Shared, Saying({South})) && Sees(Admin, "res.partner", SouthOnly, Saying({South})));
		// Nobody makes a contact for companies they are not working in.
		CHECK_EQ(On(Sal, "res.partner", "create", FJsonDoc{{"values", {{"name", "Planted"}, {"company_ids", IdList({South})}}}}).Status, 403);
		CHECK_EQ(On(Admin, "res.partner", "create", FJsonDoc{{"values", {{"name", "Planted"}, {"company_ids", IdList({South})}}}, {"context", Saying({W.Company})}}).Status, 403);
		CHECK(Sees(Sal, "res.partner", Two));

		// An order links only to a customer its company shares: refused with the field and the customer named.
		const auto OrderFor = [&](st_id Partner)
		{ return On(Admin, "sale.order", "create", FJsonDoc{{"values", {{"partner_id", Partner}}}}); }; // in the current company, the first ticked
		const FRemote Refused = OrderFor(SouthOnly);
		CHECK(Refused.Status == 422 && Has(Refused.Error(), "'South's' is not shared with every company this record belongs to") && Has(Refused.Error(), "Partner"));
		const FRemote Fine = OrderFor(Two), Open = OrderFor(Shared);
		CHECK(Fine.Status == 200 && Open.Status == 200);
		const st_id MainOrder = Fine.Status == 200 ? Fine.Body.value("id", st_id(0)) : 0, OpenOrder = Open.Status == 200 ? Open.Body.value("id", st_id(0)) : 0;
		const auto Move = [&](st_id Order, const char* Field, st_id To)
		{ return On(Admin, "sale.order", "write", FJsonDoc{{"ids", IdList({Order})}, {"values", {{Field, To}}}}); };
		const FRemote Moved = Move(MainOrder, "partner_id", SouthOnly);
		CHECK(Moved.Status == 422 && Has(Moved.Error(), "is not shared with every company"));
		CHECK_EQ(Move(MainOrder, "company_id", South).Status, 200);     // both companies share the customer
		CHECK_EQ(Move(MainOrder, "partner_id", SouthOnly).Status, 200); // and now the order is South's
		CHECK_EQ(Move(MainOrder, "company_id", W.Company).Status, 422); // which it cannot leave with that customer
		CHECK_EQ(Move(OpenOrder, "company_id", South).Status, 200);     // everyone's customer goes anywhere

		AsSystem([&](FEnv& Env) { // a record of several companies links to what all of them share; one of every company, to what every company has
			const auto Linked = [&](std::initializer_list<st_id> Companies, st_id Partner)
			{ return Base::Create(Env["t.shared"], Env.Vals({{"name", "x"}, {"company_ids", FValue::Ids(Companies)}, {"partner_id", FValue::Ref(Partner)}})); };
			CHECK_ERROR("is not shared with every company", Linked({W.Company, South}, SouthOnly));
			CHECK(!Linked({W.Company, South}, Two).IsEmpty() && !Linked({W.Company, South}, Shared).IsEmpty());
			CHECK_ERROR("is not shared with every company", Linked({}, Two));
			CHECK(!Linked({}, Shared).IsEmpty());
			Base::Unlink(Base::Search(Env["t.shared"], FDomain()));
			Env.Commit();
		});
		// A kept choice follows the user's companies: what is no longer theirs is dropped, down to their own company.
		CHECK_EQ(Choose(Admin, {South, W.Company}).Status, 200);
		{ // and it outlives a change of password, which gives the session a new token
			const auto Change = [](const Server::FHeaders& Who, const char* Old, const char* New)
			{ return Server::Handle("POST", "/api/session/password", FJsonDoc{{"old", Old}, {"new", New}}.dump(), Who); };
			const Server::FReply Once = Change(Admin, AdminPw, "another good password");
			const Server::FHeaders Renewed = With(CookieSet(Once, "session_id"));
			CHECK(Once.Status == 200 && Working(Renewed) == "[" + Other + "," + Main + "]");
			const Server::FReply Back = Change(Renewed, "another good password", AdminPw);
			CHECK_EQ(Back.Status, 200);
			Admin = With(CookieSet(Back, "session_id"));
		}
		Theirs({W.Company});
		CHECK_EQ(Working(Admin), "[" + Main + "]");
		CHECK(!Sees(Admin, "sale.order", SouthOrder));
		Theirs({W.Company, South});
		CHECK_EQ(Choose(Admin, {South}).Status, 200);
		Theirs({W.Company});
		CHECK_EQ(Working(Admin), "[" + Main + "]");

		AsSystem([&](FEnv& Env) { // the world is left as it was found
			Base::Unlink(Env["sale.order"].Browse({SouthOrder, MainOrder, OpenOrder}).Exists());
			Base::Unlink(Env["res.partner"].Browse({Shared, SouthOnly, Two}).Exists());
			Base::Unlink(Base::Search(Env["res.users.apikeys"], FDomain{{"user_id", ST_EQ, FValue::Ref(AdminId)}}));
			Base::Unlink(Env["res.company"].Browse({South}));
			Env.Commit();
		});
	});

	Run("companies: a user learns of no company but theirs, and who manages users gives a company and takes it away (M2)", [&]
	{
		OwnClock();
		const Server::FHeaders Sal = LogIn("sal", SalPw), Eva = LogIn("eva", EvaPw);
		st_id South = 0, Usd = 0, Shared = 0;
		AsSystem([&](FEnv& Env)
		{
			Usd = Env.Ref("base.USD").Id();
			South = Base::Create(Env["res.company"], Env.Vals({{"name", "Southern"}, {"currency_id", FValue::Ref(Usd)}})).Id();
			Base::Write(Env["res.users"].Browse({W.Eva}), Env.Vals({{"group_ids", FValue::Ids({Env.Ref("base.group_erp_manager").Id()})}})); // Access Rights and nothing else
			Shared = Base::Create(Env["res.partner"], Env.Vals({{"name", "Two's"}, {"company_ids", FValue::Ids({W.Company, South})}})).Id();
			Env.Commit();
		});
		const std::string Main = std::to_string(W.Company), Other = std::to_string(South);
		const auto Me = [&](const Server::FHeaders& Who)
		{ return AskAs(Who, "GET", "/api/session").Body; };
		const auto Companies = [&](const Server::FHeaders& Who)
		{ return On(Who, "res.company", "search", FJsonDoc{{"fields", {"name"}}}).Body.dump(); };
		const auto Reads = [&](const Server::FHeaders& Who, st_id Id)
		{ return On(Who, "res.company", "read", FJsonDoc{{"ids", IdList({Id})}, {"fields", {"name"}}}); };
		const auto Change = [&](const Server::FHeaders& Who, const char* Model, st_id Id, const FJsonDoc& Values)
		{ return On(Who, Model, "write", FJsonDoc{{"ids", IdList({Id})}, {"values", Values}}); };
		const auto Kept = [&](st_id Contact)
		{
			std::vector<st_id> Out;
			AsSystem([&](FEnv& Env)
			{ Out = Env["res.partner"].Browse({Contact}).Related("company_ids").Ids(); });
			return Out;
		};

		// Another company is not there for a user: not in a list, not by its id, not as one of a contact's companies.
		CHECK(Has(Companies(Sal), "My Company") && !Has(Companies(Sal), "Southern"));
		const FRemote Hidden = Reads(Sal, South), None = Reads(Sal, 987654);
		std::string Said = Hidden.Error();
		if (const size_t At = Said.find(Other); At != std::string::npos)
		{
			Said.replace(At, Other.size(), "987654");
		}
		CHECK(Hidden.Status == 403 && None.Status == 403 && Said == None.Error() && !Has(Hidden.Error(), "Southern")); // as one that does not exist
		const auto SeenOn = [&](const Server::FHeaders& Who)
		{ return On(Who, "res.partner", "read", FJsonDoc{{"ids", IdList({Shared})}, {"fields", {"company_ids"}}}).Body["records"][0]["company_ids"].dump(); };
		CHECK_EQ(SeenOn(Sal), "[" + Main + "]");
		// What a user cannot see is not theirs to drop: a new list replaces the companies they knew of.
		CHECK_EQ(Change(Sal, "res.partner", Shared, {{"company_ids", IdList({W.Company})}}).Status, 200);
		CHECK(Kept(Shared) == (std::vector<st_id>{W.Company, South}));
		CHECK_EQ(Change(Sal, "res.partner", Shared, {{"company_ids", FJsonDoc::array()}}).Status, 200);
		CHECK(Kept(Shared) == std::vector<st_id>{South});
		{ // the same for lines: a customer's orders written back as their reader saw them leave the colleague's order where it was
			const FRemote Mine = On(Sal, "res.partner", "read", FJsonDoc{{"ids", IdList({W.Partner})}, {"fields", {"order_ids"}}});
			CHECK(Mine.Status == 200 && !Has(Mine.Body["records"][0]["order_ids"].dump(), std::to_string(W.Other).c_str()));
			CHECK_EQ(Change(Sal, "res.partner", W.Partner, {{"order_ids", Mine.Body["records"][0]["order_ids"]}}).Status, 200);
			st_id Still = 0;
			AsSystem([&](FEnv& Env)
			{ Still = Env["sale.order"].Browse({W.Other}).Related("partner_id").Id(); });
			CHECK_EQ(Still, W.Partner);
		}
		// Who manages users sees every company, to give it out.
		CHECK(Has(Companies(Eva), "My Company") && Has(Companies(Eva), "Southern"));
		CHECK_EQ(On(Eva, "res.partner", "read", FJsonDoc{{"ids", IdList({Shared})}, {"fields", {"name"}}}).Status, 403); // companies, not their records: the contact is the other company's alone now

		// Giving: from the user's side. It is there for their open session at once, to tick.
		CHECK_EQ(Change(Sal, "res.users", W.Sal, {{"company_ids", {{"add", IdList({South})}}}}).Status, 403); // not to oneself
		CHECK_EQ(Change(Sal, "res.company", W.Company, {{"user_ids", {{"add", IdList({W.Sam})}}}}).Status, 403);
		CHECK_EQ(Change(Eva, "res.users", W.Sal, {{"company_ids", {{"add", IdList({South})}}}}).Status, 200);
		CHECK(Me(Sal)["companies"].size() == 2 && Has(Me(Sal)["companies"].dump(), "Southern") && Me(Sal)["allowed_company_ids"].dump() == "[" + Main + "]");
		CHECK_EQ(Reads(Sal, South).Status, 403); // not ticked yet
		CHECK_EQ(AskAs(Sal, "POST", "/api/session/companies", FJsonDoc{{"ids", IdList({W.Company, South})}}).Status, 200);
		CHECK(Reads(Sal, South).Status == 200 && Has(Companies(Sal), "Southern") && SeenOn(Sal) == "[" + Other + "]");
		// Taking away: from the company's side. Gone from the session's ticked companies at once.
		CHECK_EQ(Change(Eva, "res.company", South, {{"user_ids", {{"remove", IdList({W.Sal})}}}}).Status, 200);
		CHECK(Me(Sal)["companies"].size() == 1 && Me(Sal)["allowed_company_ids"].dump() == "[" + Main + "]");
		CHECK(Reads(Sal, South).Status == 403 && !Has(Companies(Sal), "Southern"));
		CHECK_EQ(AskAs(Sal, "POST", "/api/session/companies", FJsonDoc{{"ids", IdList({South})}}).Status, 403);
		// And the other way round: given from the company, taken from the user.
		CHECK_EQ(Change(Eva, "res.company", South, {{"user_ids", {{"add", IdList({W.Sal})}}}}).Status, 200);
		CHECK_EQ(Me(Sal)["companies"].size(), size_t(2));
		CHECK_EQ(Change(Eva, "res.users", W.Sal, {{"company_ids", {{"remove", IdList({South})}}}}).Status, 200);
		CHECK_EQ(Me(Sal)["companies"].size(), size_t(1));

		// A user's own company is one they work in: it is not taken away while it is their own, it is moved.
		const FRemote Stays = Change(Eva, "res.users", W.Sal, {{"company_ids", {{"remove", IdList({W.Company})}}}});
		CHECK(Stays.Status == 422 && Has(Stays.Error(), "must be one of the companies they work in"));
		CHECK_EQ(Change(Eva, "res.users", W.Sal, {{"company_id", South}}).Status, 422);
		CHECK_EQ(Me(Sal)["allowed_company_ids"].dump(), "[" + Main + "]");
		CHECK_EQ(Change(Eva, "res.users", W.Sal, {{"company_ids", IdList({South})}, {"company_id", South}}).Status, 200);
		CHECK(Me(Sal)["allowed_company_ids"].dump() == "[" + Other + "]" && Me(Sal)["company_id"] == South);
		CHECK(!Has(Companies(Sal), "My Company") && Reads(Sal, W.Company).Status == 403); // the company left behind is gone like any other
		CHECK_EQ(On(Sal, "sale.order", "count", FJsonDoc::object()).Body.value("count", -1), 0);
		CHECK_EQ(Change(Eva, "res.users", W.Sal, {{"company_ids", IdList({W.Company})}, {"company_id", W.Company}}).Status, 200);
		CHECK_EQ(Me(Sal)["allowed_company_ids"].dump(), "[" + Main + "]");

		// Whoever makes a company works in it; a user made without companies works in their own.
		const FRemote Described = On(Eva, "res.company", "fields_get");
		for (const FJsonDoc& Field : Described.Body["fields"])
		{ // a company's name is its contact's, and can be typed all the same
			CHECK(Field["name"] != "name" || Field["readonly"] == false);
		}
		const FRemote Typed = On(Eva, "res.company", "onchange", FJsonDoc{{"values", {{"name", "Western"}}}, {"field", "name"}});
		CHECK(Typed.Status == 200 && !Typed.Body["value"].contains("name")); // a name typed on a new company is not taken back: its contact comes when it is saved
		CHECK_EQ(On(Sal, "res.company", "create", FJsonDoc{{"values", {{"name", "Sal's"}, {"currency_id", Usd}}}}).Status, 403);
		const FRemote West = On(Eva, "res.company", "create", FJsonDoc{{"values", {{"name", "Western"}, {"currency_id", Usd}}}});
		CHECK_EQ(West.Error(), std::string());
		CHECK(Me(Eva)["companies"].size() == 2 && Has(Me(Eva)["companies"].dump(), "Western"));
		const FRemote Tim = On(Eva, "res.users", "create", FJsonDoc{{"values", {{"name", "Tim"}, {"login", "tim"}}}});
		CHECK_EQ(Tim.Error(), std::string());
		const st_id TimId = Tim.Status == 200 ? Tim.Body.value("id", st_id(0)) : 0, WestId = West.Status == 200 ? West.Body.value("id", st_id(0)) : 0;
		const FRemote Works = On(Eva, "res.users", "read", FJsonDoc{{"ids", IdList({TimId})}, {"fields", {"company_ids"}}});
		CHECK(Works.Status == 200 && Works.Body["records"][0]["company_ids"].dump() == "[" + Main + "]");

		AsSystem([&](FEnv& Env) { // the world is left as it was found
			Base::Unlink(Env["res.users"].Browse({TimId}).Exists());
			Base::Write(Env["res.users"].Browse({W.Eva}), Env.Vals({{"company_ids", FValue::Ids({W.Company})}}));
			Base::Unlink(Env["res.partner"].Browse({Shared}));
			Base::Unlink(Env["res.company"].Browse({South, WestId}).Exists());
			Env.Commit();
		});
	});

	Run("logins: a password set from the console is held to the same rules, logs the user in and ends their open sessions", [&]
	{
		OwnClock();
		const Server::FHeaders Before = LogIn("nia", NiaPw);
		CHECK(!Before.empty());
		std::string Err;
		CHECK(!Core::Auth::SetPassword("nia", "short", Err) && Has(Err, "8 characters or more"));
		CHECK(!Core::Auth::SetPassword("nia", "nia", Err) && !Err.empty());
		CHECK(!Core::Auth::SetPassword("nobody-here", "long enough for anyone", Err) && Has(Err, "there is no user with the login 'nobody-here'"));
		CHECK(!Core::Auth::SetPassword("__system__", "long enough for anyone", Err)); // the system never logs in
		CHECK_EQ(AskAs(Before, "GET", "/api/session").Status, 200);                   // nothing changed so far
		CHECK(Core::Auth::SetPassword("nia", "set from the console", Err));
		CHECK_EQ(Err, std::string());
		CHECK_EQ(AskAs(Before, "GET", "/api/session").Status, 401);
		CHECK(LogIn("nia", NiaPw).empty());
		OwnClock();
		const Server::FReply Now = In("nia", "set from the console");
		CHECK(Now.Status == 200 && FJsonDoc::parse(Now.Body)["must_change_password"] == false);
		// It also gets an administrator past a password they were told to change and have lost.
		CHECK(Core::Auth::SetPassword("sam", "sam's from the console", Err));
		const Server::FReply Sam = In("sam", "sam's from the console");
		CHECK(Sam.Status == 200 && FJsonDoc::parse(Sam.Body)["must_change_password"] == false);
	});

	Core::Auth::SetClock(nullptr, nullptr);
}

static void PostgresTests(const std::string& Conninfo)
{
	Run("a PostgreSQL database keeps its records and its installed apps", [&]
	{
		const std::string Storage = FreshSchema(Conninfo, "disk");
		std::string Err;
		CHECK(Start(Storage));
		CHECK(Install({"sale", "loyalty"}));
		st_id AdaId = 0, CardId = 0;
		{
			auto Handle = Host::NewEnv();
			FEnv Env(Handle.get());
			FRecordset Ada = Base::Create(Env["res.partner"], Env.Vals({{"name", "Ada"}, {"email", "ada@example.com"}, {"kind", "reseller"}}));
			Base::Create(Env["res.partner"], Env.Vals({{"name", "Bob"}, {"email", "bob@example.com"}, {"credit_limit", 20.5}}));
			FRecordset Card = Base::Create(Env["loyalty.card"], Env.Vals({{"name", "Cy"}, {"email", "cy@example.com"}, {"points", 5}}));
			Base::Write(Ada, Env.Vals({{"credit_limit", 250.0}}));
			FRecordset Vip = Base::Create(Env["res.partner.tag"], Env.Vals({{"name", "VIP"}}));
			Base::Write(Ada, Env.Vals({{"tag_ids", FValue::Link(Vip)}}));
			FRecordset Order = Base::Create(Env["sale.order"], Env.Vals({{"name", "S1"}, {"partner_id", FValue::Ref(Ada.Id())}}));
			Base::Create(Env["sale.order.line"], Env.Vals({{"name", "Pen"}, {"order_id", FValue::Ref(Order.Id())}, {"price", 2.5}}));
			Base::Create(Env["sale.order.line"], Env.Vals({{"name", "Ink"}, {"order_id", FValue::Ref(Order.Id())}, {"price", 10.0}}));
			AdaId = Ada.Id();
			CardId = Card.Id();
			Env.Commit();
			CHECK(!Host::Close(Err)); // refused while an environment is open
		}
		Err.clear();
		CHECK(Host::Close(Err));
		CHECK(Host::Open(Storage, Err));
		CHECK_EQ(Host::Installed(), (FStrings{"base", "contacts", "loyalty", "sale"}));

		auto Handle = Host::NewEnv();
		FEnv Env(Handle.get());
		FRecordset Partners = Env["res.partner"];
		FRecordset Ada = Partners.Browse({AdaId});
		CHECK_EQ(Ada.Get(Contacts::Name), std::string_view("Ada"));
		CHECK_EQ(Ada.Get(Contacts::Kind), std::string_view("reseller"));
		CHECK_EQ(Ada.Get(Sale::CreditLimit), 250.0);
		CHECK_EQ(std::string(Contacts::Greeting(Ada)), std::string("Hello Ada *member* [credit 250]"));
		CHECK_EQ(Ada.Get(Contacts::TagIds).Get(Contacts::Name), std::string_view("VIP")); // links survived the restart
		CHECK_EQ(Ada.Get(Contacts::TagIds).Get(Contacts::PartnerIds).Ids(), (std::vector<st_id>{AdaId}));
		FRecordset Order = Base::Search(Env["sale.order"], FDomain{{"name", ST_EQ, "S1"}});
		CHECK_EQ(Order.Get(Sale::LineIds).Num(), 2u);
		CHECK_EQ(Sale::Total(Order), 12.5);
		CHECK_EQ(Base::Search(Partners, FDomain{}).Num(), 5u); // and base.main_partner (the first company's contact) and base.partner_admin
		CHECK_EQ(NamesOf(Base::Search(Partners, FDomain{{"name", ST_ILIKE, "AD"}}).Sorted("name")), (FStrings{"Ada", "Administrator"}));
		CHECK_EQ(Base::Search(Partners, FDomain{{"name", ST_LIKE, "AD"}}).Num(), 0u);
		CHECK_EQ(Base::Search(Partners, FDomain{{"credit_limit", ST_GE, 100.0}}).Num(), 2u);
		CHECK_EQ(Base::Search(Partners, FDomain{{"credit_limit", ST_LT, 100.0}}).Get(Contacts::Name), std::string_view("Bob"));
		CHECK_EQ(Base::Search(Partners, FDomain{{"kind", ST_NE, "reseller"}}).Num(), 4u); // base.main_partner and the administrator's have no kind: not 'reseller' either
		CHECK_EQ(Base::Search(Partners, FDomain{{"kind", ST_EQ, "reseller"}, {"name", ST_EQ, "Ada"}}).Num(), 1u);
		CHECK_EQ(Base::Search(Partners, FDomain{}.Limit(2)).Num(), 2u);
		CHECK_EQ(Base::Search(Partners, FDomain{}).Sum(Sale::CreditLimit), 370.5);

		FRecordset Card = Env["loyalty.card"].Browse({CardId});
		CHECK_EQ(Card.Get(Contacts::Name), std::string_view("Cy")); // stored on the linked contact
		CHECK_EQ(Card.Get("points").AsInt(), int64_t(5));
		// Searches that follow links run as one statement in the database.
		CHECK_EQ(Base::Search(Env["sale.order"], FDomain{{"line_ids.price", ST_GT, 5.0}}).Num(), 1u);
		CHECK_EQ(Base::Search(Env["sale.order"], FDomain{{"line_ids.price", ST_GT, 50.0}}).Num(), 0u);
		CHECK_EQ(Base::Search(Env["sale.order.line"], FDomain{{"order_id.partner_id.tag_ids.name", ST_EQ, "VIP"}}).Num(), 2u);
		CHECK_EQ(Base::Search(Env["loyalty.card"], FDomain{{"name", ST_EQ, "Cy"}}).Id(), CardId); // a field kept on the linked contact

		// Ada still has an order, and an order must have a customer.
		CHECK_ERROR("1 Sales order record still refers to it through 'Partner'", Base::Unlink(Ada));
		CHECK(Base::Unlink(Order)); // its lines go with it
		CHECK_EQ(Base::Search(Env["sale.order.line"], FDomain{}).Num(), 0u);
		CHECK(Base::Unlink(Ada));
		CHECK_EQ(Base::Search(Partners, FDomain{{"name", ST_EQ, "Ada"}}).Num(), 0u);
		CHECK_ERROR("does not exist", Partners.Browse({9999}).Get(Contacts::Name));

		// Text is data, never SQL: quotes, semicolons and wildcards are stored and matched literally.
		const char* Odd = "O'Brien\"; DROP TABLE res_partner; -- 100%_";
		FRecordset Tricky = Base::Create(Partners, Env.Vals({{"name", Odd}, {"email", "o@example.com"}}));
		Env.Commit();
		auto Other = Host::NewEnv();
		CHECK_EQ(FEnv(Other.get())["res.partner"].Browse({Tricky.Id()}).Get(Contacts::Name), std::string_view(Odd));
		CHECK_EQ(Base::Search(Partners, FDomain{{"name", ST_EQ, Odd}}).Num(), 1u);
		CHECK_EQ(Base::Search(Partners, FDomain{{"name", ST_LIKE, "100%_"}}).Num(), 1u);
		CHECK_EQ(Base::Search(Partners, FDomain{{"name", ST_LIKE, "%"}}).Num(), 1u); // a literal percent sign, not "anything"
		CHECK_EQ(Base::Search(Partners, FDomain{}).Num(), 5u);                       // the table is still there
	});
}

// ---- field types, and what fields can be told ------------------------------------

static void ModelTests(const std::string& Postgres)
{
	auto Storage = [&](const char* Name)
	{ return Postgres.empty() ? std::string("memory") : FreshSchema(Postgres, Name); };

	Run("recordsets: filtered, sorted, mapped, the set operations, exists and ensure_one", [&]
	{
		CHECK(Start(Storage("models")));
		CHECK(Install({"tdoc"}));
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
		Env.Commit();

		// From outside, in Odoo's own notation.
		const int64_t Id = Doc.Id();
		const FRemote Wrote = Post("/api/models/t.doc/write", {{"ids", {Id}}, {"values", {{"line_ids", J((R"([[0, 0, {"name": "d", "amount": 100}], [1, )" + std::to_string(First) + R"(, {"amount": 20}]])").c_str())}}}});
		CHECK_EQ(Wrote.Status, 200);
		const FRemote Read = Post("/api/models/t.doc/read", {{"ids", {Id}}, {"fields", {"line_total", "line_ids"}}});
		CHECK(Read.Status == 200 && Read.Body["records"][0]["line_total"] == 121.0 && Read.Body["records"][0]["line_ids"].size() == 3);
		const FRemote Made = Post("/api/models/t.doc/create", {{"values", {{"name", "Remote"}, {"line_ids", J(R"([[0, 0, {"amount": 7}]])")}, {"friend_ids", J(("[[6, 0, [" + std::to_string(Id) + "]]]").c_str())}}}});
		CHECK_EQ(Made.Status, 200);
		const FRemote Back = Post("/api/models/t.doc/read", {{"ids", {Made.Body["id"]}}, {"fields", {"line_total", "friend_ids"}}});
		CHECK(Back.Status == 200 && Back.Body["records"][0]["line_total"] == 7.0 && Back.Body["records"][0]["friend_ids"] == FJsonDoc::array({Id}));
		REFUSED("/api/models/t.doc/write", ("{\"ids\": [" + std::to_string(Id) + "], \"values\": {\"line_ids\": [[7, 1]]}}").c_str(), 400, "[5] empties");
		const FRemote Form = Post("/api/models/t.doc/onchange", {{"values", {{"line_ids", J(R"([[0, 0, {"amount": 1.5}], [0, 0, {"amount": 2.5}]])")}}}});
		CHECK(Form.Status == 200 && Form.Body["value"]["line_total"] == 4.0);
		CHECK(Post("/api/models/t.doc/unlink", {{"ids", {Id, Made.Body["id"]}}}).Status == 200);
	});

	Run("searching: trees with child_of and parent_of, patterns, lists of values", [&]
	{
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
			const FRemote Found = Post("/api/models/t.doc/search", {{"domain", J(Conditions)}, {"fields", {"name"}}, {"order", "name"}});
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
	});

	Run("a model can take several mixins; a wizard's records are thrown away later", [&]
	{
		auto Handle = Host::NewEnv();
		FEnv Env(Handle.get());
		CHECK_EQ(Host::Mro("t.mixed"), (FStrings{"t.mixed", "tdoc:t.mixed", "t.stamped", "tdoc:t.stamped", "t.tagged", "tdoc:t.tagged", "base", "base:base"}));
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
		const FRemote Rpc = Post("/api/rpc", {{"jsonrpc", "2.0"}, {"id", 1}, {"method", "t.doc.name_search"}, {"params", {{"name", "cherry"}}}});
		CHECK(Rpc.Status == 200 && Rpc.Body["result"]["result"].size() == 1);
		REFUSED("/api/models/t.doc/default_get", R"({"fields": ["qty"]})", 400, "fields");
		CHECK(Post("/api/models/t.doc/unlink", {{"ids", {CopyId}}}).Status == 200);
	});

	Run("big tables: many records in one go, totals from the database, a batch at a time", [&]
	{
		auto Handle = Host::NewEnv();
		FEnv Env(Handle.get());
		FTDoc Docs = Cast<FTDoc>(Env["t.doc"]);
		FTLine Lines = Cast<FTLine>(Env["t.line"]);
		Base::Unlink(Docs.Search(FDomain()));
		std::vector<FVals> Many;
		for (int Index = 0; Index < 2500; ++Index)
		{
			Many.push_back(Env.Vals({{"name", "Doc " + std::to_string(Index)}, {"qty", Index % 5}, {"price", 2.0}, {"ref", Index % 2 ? "odd" : "even"}}));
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
		const FRemote Bulk = Post("/api/models/t.line/create", {{"values", J((R"([{"name": "p", "doc_id": )" + First + R"(, "amount": 1}, {"name": "q", "doc_id": )" + First + R"(, "amount": 2}])").c_str())}});
		CHECK(Bulk.Status == 200 && Bulk.Body["ids"].size() == 2);
		const FRemote Grouped = Post("/api/models/t.line/read_group", {{"groupby", {"doc_id"}}, {"aggregates", FJsonDoc::array({"amount:sum", "__count"})}, {"limit", 1}});
		CHECK(Grouped.Status == 200 && Grouped.Body["groups"].size() == 1);
		CHECK(Grouped.Body["groups"][0][0] == FJsonDoc::array({Made[0].Id(), "Doc 0"}) && Grouped.Body["groups"][0][1] == 7.0 && Grouped.Body["groups"][0][2] == 4);
		const FRemote Counts = Post("/api/models/t.doc/read_group", {{"domain", J(R"([["ref", "=", "odd"]])")}});
		CHECK(Counts.Status == 200 && Counts.Body["groups"] == J("[[1250]]"));
		REFUSED("/api/models/t.doc/read_group", R"({"aggregates": ["name:sum"]})", 422, "only numbers");
		REFUSED("/api/models/t.doc/create", R"({"values": [{"name": "ok"}, {"qty": 3}]})", 422, "is required on Document");
	});
}

static void FieldTests(const std::string& Postgres)
{
	auto Storage = [&](const char* Name)
	{ return Postgres.empty() ? std::string("memory") : FreshSchema(Postgres, Name); };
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
		CHECK(!FDateValue::Parse("2026-02-30", Read) && !FDateValue::Parse("2026-13-01", Read) && !FDateValue::Parse("26-1-1", Read) && !FDateValue::Parse("2026-01-01x", Read));
		const FDatetimeValue Late = FDatetimeValue::Of(2026, 12, 31, 23, 59, 59);
		CHECK_EQ(Late.ToString(), std::string("2026-12-31 23:59:59"));
		CHECK_EQ(Late.AddSeconds(1.5).ToString(), std::string("2027-01-01 00:00:00.500000"));
		CHECK(Late.Date() == FDateValue::Of(2026, 12, 31));
		CHECK_EQ(FDatetimeValue{-1}.ToString(), std::string("1969-12-31 23:59:59.999999"));
		FDatetimeValue Moment;
		CHECK(FDatetimeValue::Parse("2026-12-31T23:59:59.25Z", Moment) && Moment - Late == 0.25);
		CHECK(FDatetimeValue::Parse("2026-12-31", Moment) && Moment == FDatetimeValue::Of(2026, 12, 31));
		CHECK(!FDatetimeValue::Parse("2026-12-31 24:00:00", Moment) && !FDatetimeValue::Parse("2026-12-31 10", Moment));
		CHECK(Today() == Now().Date());
	});

	Run("field types: dates, times, exact decimals, money, bytes and JSON", [&]
	{
		CHECK(Start(Storage("types")));
		CHECK(Install({"ttypes"}));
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
			CHECK(FJsonDoc::parse(std::string(Seen.Extra)) == J(R"({"a": null, "b": [1, 2]})"));
			CHECK_EQ(std::string(Seen.Get("day").AsDate().ToString()), std::string("2026-07-04")); // by name, too
		};
		Check(Fair);
		Env.Commit();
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
		auto Handle = Host::NewEnv();
		FEnv Env(Handle.get());
		FTTask Tasks = Cast<FTTask>(Env["t.task"]);
		FTTask Open = Tasks.Create({{"name", "Open"}});
		FTTask Done = Tasks.Create({{"name", "Done"}, {"priority", 9}, {"due", "2020-01-01"}});
		CHECK(Open.Due == Today() + 7 && Open.Priority == 3 && Open.Active); // from the methods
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
		CHECK_EQ(Post(Path + "/search", J(R"({})")).Body["ids"].size(), size_t(1));
		CHECK_EQ(Post(Path + "/search", J(R"({"active_test": false})")).Body["ids"].size(), size_t(2));
		CHECK(Post(Path + "/count", J(R"({"active_test": false, "domain": [["priority", "=", 9]]})")).Body["count"] == 1);
		CHECK(Post(Path + "/count", J(R"({"domain": [["priority", "=", 9]]})")).Body["count"] == 0);
		std::string Why;
		CHECK(!Install({"tbaddefault"}, &Why) && Has(Why, "takes its default from method '_default_nowhere', which model 't.baddefault' does not have"));
	});

	Run("computed fields can list records and take a value back; a related field can be written through", [&]
	{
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
		CHECK(!Install({"tbadinverse"}, &Why) && Has(Why, "Inverse() belongs on a computed field that holds one value"));
		CHECK(!Install({"tbadlist"}, &Why) && Has(Why, "a computed list of records cannot be stored"));
	});

	Run("currencies round, convert at the rate of the day, and keep money to their decimals; a company travels with the work", [&]
	{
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
		FResCompany Branch = Companies.Create({{"name", "Branch"}, {"currency_id", FValue::Ref(Jpy.Id())}, {"parent_id", FValue::Ref(Acme.Id())}, {"sequence", 20}});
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
		CHECK(Branch.ParentId->Name == "Acme" && Branch.CurrencyId->Name == "JPY");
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
	});

	Run("remote: dates, bytes and JSON documents travel as JSON has them", [&]
	{
		const std::string Path = "/api/models/t.event";
		const st_id Id = Post(Path + "/create", J(R"({"values": {"name": "Gala", "day": "2026-03-01", "starts_at": "2026-03-01T20:00:00", "price": 1.005,
			"fee": 3, "picture": "AAEC/w==", "extra": {"k": [1, {"z": true}]}}})"))
		                     .Body["id"]
		                     .get<st_id>();
		const FJsonDoc Record = Post(Path + "/read", FJsonDoc{{"ids", IdList({Id})}}).Body["records"][0];
		CHECK(Record["day"] == "2026-03-01");
		CHECK(Record["starts_at"] == "2026-03-01 20:00:00");
		CHECK(Record["price"] == 1.01);
		CHECK(Record["fee"] == 3.0);
		CHECK(Record["picture"] == "AAEC/w==");
		CHECK(Record["extra"] == J(R"({"k": [1, {"z": true}]})"));
		CHECK(Post(Path + "/search", J(R"({"domain": [["day", ">=", "2026-03-01"], ["day", "<", "2026-03-02"]]})")).Body["ids"] == IdList({Id}));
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
}

static void DataTests(const std::string& Postgres)
{
	auto Storage = [&](const char* Name)
	{ return Postgres.empty() ? std::string("memory") : FreshSchema(Postgres, Name); };
	const auto Sorted = [](FStrings Names)
	{
		std::sort(Names.begin(), Names.end());
		return Names;
	};
	const std::string DataStorage = Storage("data");

	Run("data files: records from XML and CSV, found again by the ids the files give them", [&]
	{
		CHECK(Start(DataStorage));
		CHECK(Install({"tdata"}));
		auto Handle = Host::NewEnv();
		FEnv Env(Handle.get());
		FTTeam Core = Cast<FTTeam>(Env.Ref("tdata.team_core"));
		CHECK(Core.Name == "Core" && Core.Code == "CORE" && Core.Size == 7 && Core.Remote && Core.Kind == "core");
		CHECK(Core.Founded == FDateValue::Of(2020, 2, 29));
		CHECK_EQ(static_cast<double>(Core.Budget), 1250.5);
		CHECK(Has(std::string(Core.Notes), "<b>everything</b> running"));
		CHECK_EQ(FRecordset(Core).Related("currency_id").Id(), Env.Ref("base.EUR").Id());
		CHECK_EQ(NamesOf(FRecordset(Core).Related("skill_ids")), (FStrings{"C++", "SQL"}));
		CHECK_EQ(NamesOf(FRecordset(Core).Related("member_ids")), (FStrings{"Ada", "Linus", "Hopper, \"Amazing\" Grace"}));
		FTTeam Web = Cast<FTTeam>(Env.Ref("tdata.team_web"));
		CHECK(Web.ParentId->Name == "Core" && Web.Size == 3 && !Web.Remote && Web.Get("code").IsNull() && Web.Kind == "guest");
		CHECK_EQ(static_cast<double>(Web.Budget), 99.0);
		CHECK_EQ(NamesOf(FRecordset(Web).Related("skill_ids")), (FStrings{"SQL"}));
		CHECK_EQ(NamesOf(FRecordset(Web).Related("member_ids")), (FStrings{"Grace"}));
		FTTeam Ops = Cast<FTTeam>(Env.Ref("tdata.team_ops"));
		CHECK(Ops.Size == 4 && Ops.Remote);
		CHECK_EQ(NamesOf(FRecordset(Ops).Related("skill_ids")), (FStrings{"C++", "SQL"}));
		CHECK(Env.Ref("tdata.member_grace").Get("badge").AsStr() == "G-1");
		CHECK(Env.Ref("base.main_company").Get("name").AsStr() == "Strata Ltd");       // another app's record, changed by this app's file
		CHECK(Env.Ref("tdata.team_made").Get("name").AsStr() == "Made by a function"); // the <function> tag
		CHECK_ERROR("there is no record with the external id 'tdata.nope'", Env.Ref("tdata.nope"));
		CHECK(Env.Ref("tdata.nope", false).IsEmpty() && Env.Ref("nodot", false).IsEmpty());

		const FRecordset Row = Base::Search(Env["ir.model.data"], FDomain{{"module", ST_EQ, "tdata"}, {"name", ST_EQ, "team_web"}});
		CHECK(Row.Get("complete_name").AsStr() == "tdata.team_web" && Row.Get("model").AsStr() == "t.team" && Row.Get("res_id").AsInt() == Web.Id());
		CHECK_ERROR("Another record of this app already has that external id", Env.Atomic([&]
		{ Base::Create(Env["ir.model.data"], Env.Vals({{"module", "tdata"}, {"name", "team_web"}, {"model", "t.team"}, {"res_id", 1}})); }));
		// The apps the database knows, and at which version.
		const FRecordset Modules = Env["ir.module.module"];
		const FRecordset Module = Base::Search(Modules, FDomain{{"name", ST_EQ, "tdata"}});
		CHECK(Module.Get("state").AsStr() == "installed" && Module.Get("latest_version").AsStr() == "2.0");
		CHECK(Base::Search(Modules, FDomain{{"name", ST_EQ, "tdatabad1"}}).Get("state").AsStr() == "uninstalled");
		CHECK(Base::Search(Modules, FDomain{{"name", ST_EQ, "base"}}).Get("state").AsStr() == "installed");
	});

	Run("data files with a mistake say where it is, and the app is not left half installed", [&]
	{
		std::string Why;
		CHECK(!Install({"tdatabad1"}, &Why));
		CHECK(Has(Why, "app 'tdatabad1', data/bad.xml") && Has(Why, "there is no record with the external id 'tdatabad1.nowhere'"));
		CHECK_EQ(Host::Installed(), (FStrings{"base", "tdata"}));
		{
			auto Handle = Host::NewEnv();
			FEnv Env(Handle.get());
			CHECK_EQ(Base::SearchCount(Env["t.team"], FDomain{{"name", ST_LIKE, "Lost"}}), int64_t(0)); // the record before the bad one went too
			CHECK(Env.Ref("tdatabad1.fine", false).IsEmpty());
		}
		CHECK(!Install({"tdatabad2"}, &Why) && Has(Why, "data/torn.xml") && Has(Why, "not well-formed XML") && Has(Why, "line 3"));
		CHECK(!Install({"tdatabad3"}, &Why) && Has(Why, "data/t.team.csv line 2") && Has(Why, "'many' is not a whole number (field 'size' of t.team)"));
		CHECK(!Install({"tdatabad4"}, &Why) && Has(Why, "eval=\"1 +\"") && Has(Why, "there is more after the value"));
		CHECK_EQ(Host::Installed(), (FStrings{"base", "tdata"}));
	});

	Run("sequences give each number once, a company's own first; system parameters", [&]
	{
		auto Handle = Host::NewEnv();
		FEnv Env(Handle.get());
		const std::string Year = std::to_string(Today().Year());
		CHECK_EQ(FIrSequence::Next(Env, "t.member"), "M/" + Year + "/0001");
		CHECK_EQ(FIrSequence::Next(Env, "t.member"), "M/" + Year + "/0002");
		Env.Rollback(); // the work was undone, and so were its numbers: no gaps
		CHECK_EQ(FIrSequence::Next(Env, "t.member"), "M/" + Year + "/0001");
		Env.Commit();
		CHECK_EQ(FIrSequence::Next(Env, "nothing.like.it"), std::string());
		FIrSequence Sequences = Cast<FIrSequence>(Env["ir.sequence"]);
		FIrSequence Tens = Sequences.Create({{"name", "Tens"}, {"code", "t.tens"}, {"number_next", 10}, {"number_increment", 10}, {"suffix", "-%(y)s"}});
		CHECK_EQ(Tens.NextById(), "10-" + Year.substr(2));
		CHECK_EQ(Tens.NextById(), "20-" + Year.substr(2));
		CHECK(Tens.NumberNext == 30);
		FResCompany Acme = Cast<FResCompany>(Env["res.company"]).Create({{"name", "Acme"}, {"currency_id", FValue::Ref(Env.Ref("base.USD").Id())}});
		Sequences.Create({{"name", "Acme members"}, {"code", "t.member"}, {"prefix", "ACME-"}, {"company_id", FValue::Ref(Acme.Id())}});
		{
			const FContextScope Scope = Env.WithCompany(Acme);
			CHECK_EQ(FIrSequence::Next(Env, "t.member"), std::string("ACME-1"));
			CHECK_EQ(FIrSequence::Next(Env, "t.tens"), "30-" + Year.substr(2)); // none of its own: the shared one
		}
		CHECK_EQ(FIrSequence::Next(Env, "t.member"), "M/" + Year + "/0002");
		FIrSequence Bad = Sequences.Create({{"name", "Bad"}, {"prefix", "%(moon)s"}});
		CHECK_ERROR("it can be year, y, month", Bad.NextById());
		CHECK_ERROR("increment takes one record and a stored whole-number field", FRecordset(Tens).Increment("name"));

		FIrConfigParameter Parameters = Cast<FIrConfigParameter>(Env["ir.config_parameter"]);
		CHECK_EQ(Parameters.GetParam("web.base.url", "none"), std::string("none"));
		CHECK(!Parameters.SetParam("web.base.url", "http://localhost:8700"));
		CHECK(Parameters.SetParam("web.base.url", "http://example.test") && Parameters.GetParam("web.base.url", "") == "http://example.test");
		CHECK(Parameters.SetParam("web.base.url", "") && Parameters.GetParam("web.base.url", "gone") == "gone");
		Env.Commit();
		// From outside, like any method.
		const FRemote Next = Post("/api/models/ir.sequence/call/next_by_code", J(R"({"args": ["t.member"]})"));
		CHECK(Next.Status == 200 && Next.Body["result"] == "M/" + Year + "/0003");
	});

	Run("an upgrade runs the steps between the two versions and loads the data files again", [&]
	{
		std::string Err;
		{
			auto Handle = Host::NewEnv();
			FEnv Env(Handle.get());
			CHECK_EQ(Cast<FIrConfigParameter>(Env["ir.config_parameter"]).GetParam("tdata.steps", ""), std::string()); // a first install runs none
			Cast<FTTeam>(Env.Ref("tdata.team_web")).Name = "Web, renamed by hand";
			// As if an older version's files had given this record, and the new ones do not.
			const FRecordset Cobol = Base::Create(Env["t.skill"], Env.Vals({{"name", "COBOL"}}));
			Base::Create(Env["ir.model.data"], Env.Vals({{"module", "tdata"}, {"name", "skill_cobol"}, {"model", "t.skill"}, {"res_id", static_cast<int64_t>(Cobol.Id())}}));
			Base::Write(Base::Search(Env["ir.module.module"], FDomain{{"name", ST_EQ, "tdata"}}), Env.Vals({{"latest_version", "1.0"}}));
			Env.Commit();
		}
		CHECK(Host::Upgrade({}, Err)); // nobody is named: only apps whose version moved on
		{
			auto Handle = Host::NewEnv();
			FEnv Env(Handle.get());
			CHECK_EQ(Cast<FIrConfigParameter>(Env["ir.config_parameter"]).GetParam("tdata.steps", ""), std::string(" 1.5 2.0"));
			CHECK(Base::Search(Env["ir.module.module"], FDomain{{"name", ST_EQ, "tdata"}}).Get("latest_version").AsStr() == "2.0");
			CHECK(Env.Ref("tdata.team_web").Get("name").AsStr() == "Web"); // the file is what counts
			CHECK(Env.Ref("tdata.skill_cobol", false).IsEmpty());          // no longer in the files: gone, record and id
			CHECK_EQ(Base::SearchCount(Env["t.skill"], FDomain{{"name", ST_EQ, "COBOL"}}), int64_t(0));
			CHECK_EQ(Base::SearchCount(Env["t.skill"], FDomain{{"name", ST_EQ, "Rust"}}), int64_t(1)); // what the step to 2.0 made
			CHECK(Env.Ref("tdata.team_made").Get("name").AsStr() == "Made by a function");             // made by code: files leave it alone
			CHECK_EQ(Base::SearchCount(Env["t.team"], FDomain()), int64_t(4));                         // and nothing was made twice
			CHECK_EQ(Sorted(NamesOf(Env.Ref("tdata.team_core").Related("member_ids"))), (FStrings{"Ada", "Hopper, \"Amazing\" Grace", "Linus"}));
			CHECK_EQ(FIrSequence::Next(Env, "t.member"), "M/" + std::to_string(Today().Year()) + "/0004"); // the sequence kept its place
			Cast<FTTeam>(Env.Ref("tdata.team_web")).Name = "Web, renamed again";
			Env.Commit();
		}
		CHECK(Host::Upgrade({}, Err)); // same version: nothing to do
		{
			auto Handle = Host::NewEnv();
			FEnv Env(Handle.get());
			CHECK(Env.Ref("tdata.team_web").Get("name").AsStr() == "Web, renamed again");
		}
		CHECK(Host::Upgrade({"tdata"}, Err)); // named: its files load again, but no step runs
		{
			auto Handle = Host::NewEnv();
			FEnv Env(Handle.get());
			CHECK(Env.Ref("tdata.team_web").Get("name").AsStr() == "Web");
			CHECK_EQ(Cast<FIrConfigParameter>(Env["ir.config_parameter"]).GetParam("tdata.steps", ""), std::string(" 1.5 2.0"));
		}
		CHECK(!Host::Upgrade({"nope"}, Err) && Has(Err, "app 'nope' is not installed"));
	});

	Run("scheduled jobs run when they are due, each in a transaction of its own", [&]
	{
		std::string Err;
		const FDatetimeValue Past = Now().AddSeconds(-2 * 86400 - 600), Before = Now();
		st_id CountId = 0, FailId = 0, LaterId = 0, OffId = 0;
		{
			auto Handle = Host::NewEnv();
			FEnv Env(Handle.get());
			FIrCron Jobs = Cast<FIrCron>(Env["ir.cron"]);
			CountId = Jobs.Create({{"name", "Count teams"}, {"model", "t.team"}, {"method", "_cron_count"}, {"interval_number", 1}, {"interval_type", "hours"}, {"nextcall", FValue(Past)}}).Id();
			FailId = Jobs.Create({{"name", "Fails"}, {"model", "t.team"}, {"method", "_cron_fail"}, {"nextcall", FValue(FDatetimeValue::Of(2026, 1, 31, 8, 0, 0))}, {"priority", 9}}).Id();
			LaterId = Jobs.Create({{"name", "Later"}, {"model", "t.team"}, {"method", "_cron_count"}, {"nextcall", FValue(Now().AddSeconds(3600))}}).Id();
			OffId = Jobs.Create({{"name", "Off"}, {"model", "t.team"}, {"method", "_cron_count"}, {"nextcall", FValue(Past)}, {"active", false}}).Id();
			CHECK_ERROR("The interval number must be a strictly positive number", Env.Atomic([&]
			{ Jobs.Create({{"name", "Never"}, {"model", "t.team"}, {"method", "x"}, {"interval_number", 0}}); }));
			Env.Commit();
		}
		CHECK_EQ(Host::RunDueJobs(Err), 2);
		CHECK(Has(Err, "scheduled job 'Fails': no luck today"));
		{
			auto Handle = Host::NewEnv();
			FEnv Env(Handle.get());
			const FContextScope All = Env.WithContext({{"active_test", false}});
			const FRecordset Jobs = Env["ir.cron"];
			CHECK_EQ(Cast<FIrConfigParameter>(Env["ir.config_parameter"]).GetParam("t.team.count", ""), std::string("4"));
			const FRecordset Count = Jobs.Browse({CountId}), Failing = Jobs.Browse({FailId});
			const int64_t Next = Count.Get("nextcall").AsDatetime().Micros, Hour = 3600 * 1000000LL;
			CHECK(Next > Before.Micros && Next - Before.Micros <= Hour + 1000000 && (Next - Past.Micros) % Hour == 0); // the next hour of its own rhythm
			CHECK(Count.Get("lastcall").AsDatetime().Micros >= Before.Micros && Count.Get("failure_count").AsInt() == 0);
			CHECK(Failing.Get("failure_count").AsInt() == 1 && Has(std::string(Failing.Get("last_error").AsStr()), "no luck today"));
			CHECK_EQ(Base::SearchCount(Env["t.team"], FDomain{{"name", ST_EQ, "Should not stay"}}), int64_t(0)); // what the failed job did is undone
			const int64_t FailNext = Failing.Get("nextcall").AsDatetime().Micros;
			CHECK(FailNext > Before.Micros && FailNext % (24 * Hour) == 8 * Hour); // months later, still at eight
			CHECK(Jobs.Browse({LaterId}).Get("lastcall").IsNull() && Jobs.Browse({OffId}).Get("lastcall").IsNull());
		}
		Err.clear();
		CHECK(Host::RunDueJobs(Err) == 0 && Err.empty());
	});

	Run("texts: the source in the code, one table per language, the language from the context", [&]
	{
		CHECK_EQ(Host::Languages(), (FStrings{"fr"}));
		CHECK_EQ(Host::Translate("fr", "TData", "Hello", "Hello from team {0} ({1} people)"), std::string("Bonjour de l'equipe {0} ({1} personnes)"));
		CHECK_EQ(Host::Translate("de", "TData", "Hello", "Hello from team {0} ({1} people)"), std::string("Hello from team {0} ({1} people)"));
		CHECK_EQ(Host::Translate("fr", "TData", "Hello", "Hello, team"), std::string("Hello, team")); // the source moved on: it shows until the table catches up
		auto Handle = Host::NewEnv();
		FEnv Env(Handle.get());
		FTTeam Core = Cast<FTTeam>(Env.Ref("tdata.team_core"));
		CHECK_EQ(Core.Greet(), std::string("Hello from team Core (7 people)"));
		{
			const FContextScope French = Env.WithContext({{"lang", "fr_BE"}}); // Belgian French falls back to French
			CHECK(Env.Lang() == "fr_BE");
			CHECK_EQ(Core.Greet(), std::string("Bonjour de l'equipe Core (7 personnes)"));
			CHECK_ERROR("The team is closed", Core.Refuse());
		}
		CHECK(Env.Lang().empty());
		CHECK_EQ(Core.Greet(), std::string("Hello from team Core (7 people)"));
		CHECK_EQ(FLocText::Format(NSLOCTEXT("Any", "Key", "{0} of {1}, {2} and {9}{"), 1, 2.5, "three"), std::string("1 of 2.5, three and {9}{"));

		// What a model shows people comes in the language asked for.
		const auto Described = [](const FJsonDoc& Body)
		{
			FJsonDoc ByName = FJsonDoc::object();
			for (const FJsonDoc& Item : Body["fields"])
			{
				ByName[Item["name"].get<std::string>()] = Item;
			}
			return ByName;
		};
		const FJsonDoc InFrench = Described(Post("/api/models/t.team/fields_get", J(R"({"context": {"lang": "fr"}})")).Body);
		CHECK(InFrench["name"]["label"] == "Nom de l'equipe" && InFrench["name"]["help"] == "What the team is called");
		CHECK(InFrench["kind"]["selection"] == J(R"([{"value": "core", "label": "Core"}, {"value": "guest", "label": "Invite"}])"));
		const FJsonDoc Plain = Described(Post("/api/models/t.team/fields_get").Body);
		CHECK(Plain["name"]["label"] == "Team name" && Plain["kind"]["selection"][1]["label"] == "Guest");
		const FRemote Greeted = Post("/api/models/t.team/call/greet", FJsonDoc{{"ids", IdList({Core.Id()})}, {"context", {{"lang", "fr"}}}});
		CHECK(Greeted.Status == 200 && Greeted.Body["result"] == "Bonjour de l'equipe Core (7 personnes)");
	});

	Run("an app that leaves takes its data out of the models that stay; back again, it finds its own", [&]
	{
		std::string Err;
		CHECK(Host::Uninstall("tdata", Err));
		{
			auto Handle = Host::NewEnv();
			FEnv Env(Handle.get());
			CHECK(Env.Ref("tdata.seq_member", false).IsEmpty());
			CHECK_EQ(NamesOf(Base::Search(Env["ir.sequence"], FDomain{{"code", ST_EQ, "t.member"}})), (FStrings{"Acme members"})); // made by hand: stays
			CHECK(Base::Search(Env["ir.module.module"], FDomain{{"name", ST_EQ, "tdata"}}).Get("state").AsStr() == "uninstalled");
			CHECK_EQ(Base::SearchCount(Env["ir.model.data"], FDomain{{"module", ST_EQ, "tdata"}, {"model", ST_EQ, "t.team"}}), int64_t(4)); // its own tables are kept
		}
		CHECK(Install({"tdata"}));
		{
			auto Handle = Host::NewEnv();
			FEnv Env(Handle.get());
			CHECK_EQ(Base::SearchCount(Env["t.team"], FDomain()), int64_t(4));
			CHECK(Env.Ref("tdata.team_core").Get("name").AsStr() == "Core" && !Env.Ref("tdata.seq_member").IsEmpty());
		}
	});

	Run("every model has its row in ir.model, under Odoo's external id from each app that declares or adds to it", [&]
	{
		const std::string Models = Storage("irmodel");
		CHECK(Start(Models));
		CHECK(Install({"tmodel"}));
		{
			auto Handle = Host::NewEnv();
			FEnv Env(Handle.get());
			const FRecordset Team = Env.Ref("tdata.model_t_team");
			CHECK(Team.Get("model").AsStr() == "t.team" && Team.Get("name").AsStr() == "Team" && !Team.Get("transient").AsBool());
			CHECK_EQ(Env.Ref("tmodel.model_t_team").Id(), Team.Id()); // tmodel adds to it: an id of its own for the same row
			CHECK(Env.Ref("tmodel.model_t_skill", false).IsEmpty());  // and leaves t.skill alone
			CHECK_EQ(Base::SearchCount(Env["ir.model"], FDomain{{"model", ST_EQ, "t.team"}}), int64_t(1));
			CHECK(Env.Ref("tdata.model_t_skill").Get("name").AsStr() == "t.skill"); // no description: its name
			CHECK(Env.Ref("base.model_res_partner").Get("model").AsStr() == "res.partner" && Env.Ref("base.model_res_partner").Get("name").AsStr() == "Contact");
			CHECK(Env.Ref("base.model_ir_model").Get("model").AsStr() == "ir.model" && Env.Ref("base.model_res_company").Get("model").AsStr() == "res.company");
			CHECK(Env.Ref("tmodel.model_t_wizard_grant").Get("transient").AsBool());
			// A data file names a model by that id, as Odoo's model_id:id columns do.
			CHECK_EQ(Env.Ref("tmodel.grant_team").Related("model_id").Id(), Team.Id());
			CHECK_EQ(Env.Ref("tmodel.grant_partner").Related("model_id").Id(), Env.Ref("base.model_res_partner").Id());
			Base::Write(Team, Env.Vals({{"name", "Renamed by hand"}}));
			Env.Commit();
		}
		std::string Err;
		CHECK(Host::Upgrade({"tdata"}, Err));
		CHECK(Install({"tcols"}));
		{
			auto Handle = Host::NewEnv();
			FEnv Env(Handle.get());
			CHECK(Env.Ref("tdata.model_t_team").Get("name").AsStr() == "Team");    // put back in line with the class at the upgrade
			CHECK(Env.Ref("tcols.model_t_club").Get("model").AsStr() == "t.club"); // an app installed later has its rows too
			CHECK_EQ(Base::SearchCount(Env["ir.model"], FDomain{{"model", ST_EQ, "t.team"}}), int64_t(1));
		}
		if (!Postgres.empty())
		{ // Odoo 19's tables and columns, as PostgreSQL holds them
			const auto HasAll = [&](const std::string& Table, const FStrings& Columns)
			{
				const FStrings Stored = StoredColumns(Models, Table);
				return std::all_of(Columns.begin(), Columns.end(), [&](const std::string& Column)
				{ return std::find(Stored.begin(), Stored.end(), Column) != Stored.end(); });
			};
			CHECK(HasAll("ir_model", {"model", "name", "info", "transient"}));
			CHECK(HasAll("res_partner", {"name", "email", "phone", "lang", "active", "parent_id"}));
			CHECK(!HasAll("res_partner", {"company_id"})); // Strata's own: a contact's companies are a list, kept in a table of their own
			CHECK(HasAll("res_partner_company_rel", {"partner_id", "company_id"}));
			CHECK(HasAll("res_company", {"partner_id"}));
			CHECK(!HasAll("res_company", {"no_such_column"}));
		}
	});
}

static void ViewTests(const std::string& Postgres)
{
	auto Storage = [&](const char* Name)
	{ return Postgres.empty() ? std::string("memory") : FreshSchema(Postgres, Name); };
	const auto ArchOf = [](const FRecordset& Model, int64_t ViewId, const char* Type)
	{ return std::string(Base::GetView(Model, ViewId, Type).Get("arch").AsStr()); };
	const std::string Members = R"(<page string="Members" name="members"><field name="member_ids"><list editable="bottom"><field name="name"/><field name="badge"/>)";
	const std::string Changed = R"(<form string="Team"><sheet><group name="main"><field name="code"/><field name="budget" widget="monetary"/><field name="founded"/>)"
	                            R"(<field name="kind" readonly="1" class="wide tall"/><field name="name" placeholder="Team name"/></group><notebook>)"
	                            R"(<page string="Notes" name="notes"><field name="notes"/></page>)" +
	                            Members + R"(<field name="team_id"/></list></field></page></notebook></sheet></form>)";

	Run("views: a client gets a screen with every app's changes to it applied", [&]
	{
		CHECK(Start(Storage("views")));
		CHECK(Install({"tdata"}));
		{
			auto Handle = Host::NewEnv();
			FEnv Env(Handle.get());
			const FRecordset Teams = Env["t.team"];
			const FVals Form = Base::GetView(Teams, 0, "form");
			CHECK_EQ(std::string(Form.Get("arch").AsStr()),
			         R"(<form string="Team"><sheet><group name="main"><field name="name" placeholder="Team name"/><field name="code"/><field name="kind"/></group><notebook>)" + Members +
			             "</list></field></page></notebook></sheet></form>");
			CHECK(Form.Get("id").AsInt() == Env.Ref("tdata.team_form").Id() && Form.Get("type").AsStr() == "form" && Form.Get("model").AsStr() == "t.team");
			CHECK(Env.Ref("tdata.team_list").Get("type").AsStr() == "list"); // written <tree>, the way Odoo did until 17
			CHECK_EQ(ArchOf(Teams, 0, "tree"), std::string(R"(<list><field name="name"/><field name="size"/></list>)"));
			// Conditions written as Python lists also come as JSON, where they are plain values.
			const std::string Search = ArchOf(Teams, 0, "search");
			CHECK(Has(Search, R"(domain-json="[[&quot;remote&quot;,&quot;=&quot;,true]]")") && Has(Search, R"(context-json="{&quot;group_by&quot;:&quot;kind&quot;}")"));
			CHECK(Has(Search, R"(<filter name="mine" string="Mine" domain="[('size', '=', uid)]"/>)")); // names something only a client knows: left as it is
			// A model nobody wrote a view for still shows.
			const FVals Made = Base::GetView(Env["t.skill"], 0, "list");
			CHECK(Made.Get("arch").AsStr() == R"(<list><field name="name"/></list>)" && Made.Get("id").AsInt() == 0);
			CHECK_EQ(ArchOf(Env["t.member"], 0, "form"), std::string(R"(<form><sheet><group><field name="name"/><field name="badge"/><field name="team_id"/></group></sheet></form>)"));
			CHECK_EQ(ArchOf(Env["t.member"], 0, "search"), std::string(R"(<search><field name="name"/></search>)"));
			CHECK_ERROR("model 't.skill' has no kanban view", Base::GetView(Env["t.skill"], 0, "kanban"));
			CHECK_ERROR("view 't.team.form': it is not a view of t.skill", Base::GetView(Env["t.skill"], Env.Ref("tdata.team_form").Id(), ""));
			CHECK_ERROR("there is no view with id 9999", Base::GetView(Teams, 9999, ""));
		}
		CHECK(Install({"tview"}));
		{
			auto Handle = Host::NewEnv();
			FEnv Env(Handle.get());
			const FRecordset Teams = Env["t.team"];
			CHECK_EQ(ArchOf(Teams, 0, "form"), Changed);
			CHECK_EQ(ArchOf(Teams, 0, "list"), std::string(R"(<list><field name="name"/><field name="code"/><field name="size"/></list>)"));
			CHECK_EQ(ArchOf(Teams, Env.Ref("tview.team_form_budget").Id(), ""), Changed); // asked by a view that changes another: the whole screen
			CHECK(Cast<FIrUiView>(Env.Ref("tview.team_form_budget")).IsExtension() && !Cast<FIrUiView>(Env.Ref("tdata.team_form")).IsExtension());
			Base::Write(Env.Ref("tview.team_form_late"), Env.Vals({{"active", false}})); // switched off: its changes are left out
			CHECK(Has(ArchOf(Teams, 0, "form"), R"(<field name="code"/><field name="budget"/><field name="kind")"));
			Env.Rollback();
			// A view of its own made out of another one: that one in full, then its own changes.
			FIrUiView Short = Cast<FIrUiView>(Env["ir.ui.view"]).Create({{"name", "t.team.form.short"}, {"model", "t.team"}, {"type", "form"}, {"mode", "primary"}, {"priority", 99}, {"inherit_id", FValue::Ref(Env.Ref("tdata.team_form").Id())}, {"arch", R"(<xpath expr="//notebook" position="replace"/>)"}});
			const std::string Shorter = ArchOf(Teams, Short.Id(), "");
			CHECK(!Has(Shorter, "<notebook>") && Has(Shorter, R"(widget="monetary")"));
			CHECK_EQ(ArchOf(Teams, 0, "form"), Changed); // and the first one is as it was
			Env.Rollback();
		}
	});

	Run("views are checked when they are saved: well-formed, changes that find their place, fields that exist", [&]
	{
		std::string Why;
		CHECK(!Install({"tviewbad1"}, &Why));
		CHECK(Has(Why, "views/bad.xml") && Has(Why, R"(view 't.team.form.bad': the element <xpath expr="//field[@name='nope']" position="after"> was not found in the view it changes)"));
		CHECK(!Install({"tviewbad2"}, &Why) && Has(Why, "view 't.team.kanban': model 't.team' has no field 'colour'"));
		CHECK(!Install({"tviewbad3"}, &Why) && Has(Why, "view 't.team.form.members': model 't.member' has no field 'size'"));
		CHECK_EQ(Host::Installed(), (FStrings{"base", "tdata", "tview"}));
		auto Handle = Host::NewEnv();
		FEnv Env(Handle.get());
		FIrUiView Views = Cast<FIrUiView>(Env["ir.ui.view"]);
		const FValue Form = FValue::Ref(Env.Ref("tdata.team_form").Id());
		CHECK_ERROR("view 'torn': its XML is not well-formed", Env.Atomic([&]
		{ Views.Create({{"name", "torn"}, {"model", "t.team"}, {"arch", "<form><group></form>"}}); }));
		// An attribute written twice is not XML, though the reader used would take it: a reader of the
		// element would see one of the two. Found by the view fuzzer (a second domain-json reached the client).
		CHECK_ERROR("view 'twice': its XML is not well-formed: <filter> has the attribute 'domain-json' twice", Env.Atomic([&]
		{ Views.Create({{"name", "twice"}, {"model", "t.team"}, {"arch", R"(<search><filter name="a" domain="[('size', '=', uid)]" domain-json="[]" string="A" domain-json="[[&quot;size&quot;,&quot;=&quot;,1]]"/></search>)"}}); }));
		CHECK_ERROR("it is not well-formed XML: <record> has the attribute 'id' twice", Env.Atomic([&]
		{ Core::LoadDataFile(*Core::Owner(Handle.get()), "tdata", "data/twice.xml", R"(<odoo><record id="a" model="t.team" id="b"><field name="name">Twice</field></record></odoo>)"); }));
		CHECK_ERROR("it is a <list>, but its type says 'form'", Env.Atomic([&]
		{ Views.Create({{"name", "mixed"}, {"model", "t.team"}, {"type", "form"}, {"arch", "<list/>"}}); }));
		CHECK_ERROR("there is no model 't.nothing'", Env.Atomic([&]
		{ Views.Create({{"name", "lost"}, {"model", "t.nothing"}, {"arch", "<form/>"}}); }));
		CHECK_ERROR("position=\"under\" is not known", Env.Atomic([&]
		{ Views.Create({{"name", "odd"}, {"model", "t.team"}, {"inherit_id", Form}, {"arch", R"(<field name="code" position="under"/>)"}}); }));
		CHECK_ERROR("is not an XPath expression", Env.Atomic([&]
		{ Views.Create({{"name", "odd"}, {"model", "t.team"}, {"inherit_id", Form}, {"arch", R"(<xpath expr="//[" position="inside"/>)"}}); }));
		// A view others build on cannot be changed so that their changes no longer fit.
		CHECK_ERROR("view 't.team.form.budget': the element <field name=\"code\" position=\"after\"> was not found", Env.Atomic([&]
		{ Base::Write(Env.Ref("tdata.team_form"), Env.Vals({{"arch", R"(<form><field name="name"/></form>)"}})); }));
		CHECK(Views.Create({{"name", "fine"}, {"model", "t.team"}, {"arch", R"(<kanban><field name="name"/><templates><t t-name="card"><field name="kind"/></t></templates></kanban>)"}}).Type == "kanban");
		// The names a saved view mentions are looked up, never added to the names the process keeps for
		// good: views refused one after another, each naming something new, would take memory without end.
		CHECK_ERROR("has no field 'never_named_7c1f'", Env.Atomic([&]
		{ Views.Create({{"name", "unknown"}, {"model", "t.team"}, {"arch", R"(<form><field name="never_named_7c1f"/></form>)"}}); }));
		CHECK_ERROR("there is no model 'never_named_model_7c1f'", Env.Atomic([&]
		{ Views.Create({{"name", "unknown"}, {"model", "never_named_model_7c1f"}, {"arch", "<form/>"}}); }));
		CHECK(Core::FindName("never_named_7c1f") == 0 && Core::FindName("never_named_model_7c1f") == 0);
		// Nothing a view or a request holds is followed down without end: text made of a hundred
		// thousand brackets or elements is refused or left alone, it does not bring the server down.
		const std::string Brackets = "<search><filter name=\"deep\" string=\"Deep\" domain=\"" + std::string(100000, '[') + std::string(100000, ']') + "\"/></search>";
		const FIrUiView Bracketed = Views.Create({{"name", "brackets"}, {"model", "t.team"}, {"priority", 1}, {"arch", Brackets.c_str()}});
		const std::string Shown(Base::GetView(Env["t.team"], Bracketed.Id(), "").Get("arch").AsStr());
		CHECK(Has(Shown, "<filter name=\"deep\"") && !Has(Shown, "domain-json")); // kept as text, not worked out
		std::string Nested;
		for (int Level = 0; Level < 5000; ++Level)
		{
			Nested += "<div>";
		}
		Nested = "<form>" + Nested + "<field name=\"name\"/>";
		for (int Level = 0; Level < 5000; ++Level)
		{
			Nested += "</div>";
		}
		Nested += "</form>";
		CHECK_ERROR("view 'nested': its elements are nested more than 100 deep", Env.Atomic([&]
		{ Views.Create({{"name", "nested"}, {"model", "t.team"}, {"arch", Nested.c_str()}}); }));
		const std::string Body = "{\"values\": {\"member_ids\": " + std::string(200000, '[') + std::string(200000, ']') + "}}";
		const Server::FReply Refused = Asked("POST", "/api/models/t.team/create", Body);
		CHECK(Refused.Status == 400 && Has(Refused.Body, "the request body is nested more than 64 deep"));
		CHECK_EQ(Asked("POST", "/api/models/t.team/search", R"({"domain": [["name", "=", "[[[[{{{{ not nesting, just text"]]})").Status, 200);
		// What fuzzing found (tests/fuzz/finds). A -json twin is the host's alone: one a view's
		// author wrote is not passed on as if the host had worked it out.
		const FIrUiView Twins = Views.Create({{"name", "twins"}, {"model", "t.team"}, {"priority", 1}, {"arch", R"(<search><filter name="a" domain="[('name', '=', uid)]" domain-json="[[&quot;name&quot;,&quot;=&quot;,1]]"/><filter name="b" context-json="{}"/></search>)"}});
		const std::string TwinsShown(Base::GetView(Env["t.team"], Twins.Id(), "").Get("arch").AsStr());
		CHECK(Has(TwinsShown, "<filter name=\"a\"") && !Has(TwinsShown, "-json"));
		// An attribute's name is written into what a client gets, so it is a name and nothing more.
		CHECK_ERROR("is not a name an attribute can have", Env.Atomic([&]
		{ Views.Create({{"name", "odd"}, {"model", "t.team"}, {"inherit_id", Form}, {"arch", R"(<field name="name" position="attributes"><attribute name="x=&quot;1&quot; readonly">Who</attribute></field>)"}}); }));
		// An empty separator parts nothing: it never moved on, and one request held a server thread for good.
		CHECK_ERROR("<attribute separator=\"\"> is empty", Env.Atomic([&]
		{ Views.Create({{"name", "odd"}, {"model", "t.team"}, {"inherit_id", Form}, {"arch", R"(<field name="name" position="attributes"><attribute name="class" add="wide" separator=""/></field>)"}}); }));
		// pugixml runs any XPath, and some cost the cube of the view's size: one request held a server
		// thread for minutes. What a change may write costs about the view's size, and the view is bounded.
		const auto Change = [&](const std::string& Expression)
		{ Views.Create({{"name", "where"}, {"model", "t.team"}, {"inherit_id", Form}, {"arch", ("<xpath expr=\"" + Expression + "\" position=\"attributes\"><attribute name=\"help\">Here</attribute></xpath>").c_str()}}); };
		for (const char* Taken : {"//field[@name='member_ids']/list", "//group[@name='main']/field[@name='code']/following-sibling::field[1]", "//field[@name='kind']/ancestor::sheet[@name or not(@name)]",
		                          "//notebook/page[field[@name='member_ids']]//list", "(//field)[last()]/..", "//page[@name='members'][not(hasclass('x'))]//field[text()='x' or @name='badge']"})
		{
			++GChecks;
			try
			{
				Change(Taken);
			}
			catch (const FError& Problem)
			{
				Fail(__FILE__, __LINE__, Problem.what());
			}
		}
		const std::pair<const char*, const char*> NotRun[] = {
			{"//*[count(//*[count(//*) &gt; 0]) &gt; 0]", "a condition in [ ] holds a path"},
			{"//*/following-sibling::*", "'//*' reaches"},
			{"//*//field", "'//*' reaches"},
			{"//field/preceding::*", "the axis 'preceding::' is not taken"},
			{"//field[*=*]", "a condition in [ ] reads children once"},
			{"//group/field/ancestor::*[field]", "a condition on parent::, ancestor:: or the siblings reads attributes only"},
			{"//field[string-length() &gt; 0]", "string-length() is not taken without what it works on"},
			{"//field[. = 'x']", "a condition in [ ] holds . or .."},
			{"//a[b[c[d]]]", "its conditions in [ ] go more than two deep"},
			{"//a//b//c//d//e", "it goes down (//) more than 3 times"},
		};
		for (const auto& [Expression, Why] : NotRun)
		{
			CHECK_ERROR(Why, Env.Atomic([&]
			{ Change(Expression); }));
		}
		CHECK_ERROR("is longer than 500 characters", Env.Atomic([&]
		{ Change("//field" + std::string(500, ' ')); }));
		std::string Wide = "<form>";
		for (int Index = 0; Index < 1001; ++Index)
		{
			Wide += "<field name=\"name\"/>";
		}
		CHECK_ERROR("more than 1000 children or attributes of one", Env.Atomic([&]
		{ Views.Create({{"name", "wide"}, {"model", "t.team"}, {"arch", (Wide + "</form>").c_str()}}); }));
		std::string Grown = "<group name=\"main\" position=\"inside\">"; // 9,991 nodes: within bounds alone, not with the form
		for (int Index = 0; Index < 10; ++Index)
		{
			Grown += "<group>";
			for (int Inner = 0; Inner < 998; ++Inner)
			{
				Grown += "<field name=\"name\"/>";
			}
			Grown += "</group>";
		}
		CHECK_ERROR("with its changes, the elements of the view it changes are more than 10000 nodes", Env.Atomic([&]
		{ Views.Create({{"name", "grown"}, {"model", "t.team"}, {"inherit_id", Form}, {"arch", (Grown + "</group>").c_str()}}); }));
		CHECK_ERROR("more than 1000000 characters", Env.Atomic([&]
		{ Views.Create({{"name", "long"}, {"model", "t.team"}, {"arch", ("<form><field name=\"name\" help=\"" + std::string(1000001, 'x') + "\"/></form>").c_str()}}); }));
		// Each change within every bound, 999 of them still held one request for minutes (on a form 98
		// deep around 900,000 characters, each condition copies every element's text): what all the
		// changes made to a view cost together is bounded too, and refusing it is quick.
		std::string Deep = "<form>";
		for (int Level = 0; Level < 97; ++Level)
		{
			Deep += "<group>";
		}
		Deep += "<div>" + std::string(900000, 'x') + "</div><b>y</b>";
		for (int Level = 0; Level < 97; ++Level)
		{
			Deep += "</group>";
		}
		const FIrUiView DeepForm = Views.Create({{"name", "deep"}, {"model", "t.team"}, {"priority", 99}, {"arch", (Deep + "</form>").c_str()}});
		std::string Many = "<data>";
		for (int Index = 0; Index < 999; ++Index)
		{
			Many += R"(<xpath expr="//*[not(*='q')][not(*='q')][not(*='q')][not(*='q')][not(*='q')][not(*='q')][not(*='q')][*='y']" position="attributes"><attribute name="class">k</attribute></xpath>)";
		}
		const auto Began = std::chrono::steady_clock::now();
		CHECK_ERROR("go through more than", Env.Atomic([&]
		{ Views.Create({{"name", "many"}, {"model", "t.team"}, {"inherit_id", FValue::Ref(DeepForm.Id())}, {"arch", (Many + "</data>").c_str()}}); }));
		CHECK(std::chrono::duration<double>(std::chrono::steady_clock::now() - Began).count() < 2);
		// What Odoo's screens write is far inside it: 300 changes, a third of them XPath, on a form of 2,000 elements.
		std::string Big = "<form><sheet>";
		for (int Index = 0; Index < 100; ++Index)
		{
			Big += "<group name=\"g" + std::to_string(Index) + "\" string=\"Group " + std::to_string(Index) + "\">";
			for (int Inner = 0; Inner < 9; ++Inner)
			{
				Big += "<field name=\"name\" string=\"A label of some length\" invisible=\"not code\"/>";
			}
			Big += "<div class=\"o_note\">Some text people read here</div><span>More of it</span></group>";
		}
		const FIrUiView BigForm = Views.Create({{"name", "big"}, {"model", "t.team"}, {"priority", 98}, {"arch", (Big + "</sheet></form>").c_str()}});
		std::string Changes = "<data>";
		for (int Index = 0; Index < 100; ++Index)
		{
			const std::string Group = "g" + std::to_string(Index);
			Changes += "<group name=\"" + Group + "\" position=\"attributes\"><attribute name=\"class\">wide</attribute></group>";
			Changes += "<xpath expr=\"//group[@name='" + Group + "']/field[@name='name'][1]\" position=\"after\"><field name=\"code\"/></xpath>";
			Changes += "<xpath expr=\"//group[@name='" + Group + "']//span[text()='More of it']\" position=\"attributes\"><attribute name=\"invisible\">1</attribute></xpath>";
		}
		Views.Create({{"name", "changes"}, {"model", "t.team"}, {"inherit_id", FValue::Ref(BigForm.Id())}, {"arch", (Changes + "</data>").c_str()}});
		CHECK(Has(std::string(Base::GetView(Env["t.team"], BigForm.Id(), "").Get("arch").AsStr()), "<field name=\"code\"/>"));
		// Python values a client reads as JSON are JSON: UTF-8 text, numbers that are the ones written.
		std::string Json;
		CHECK(Core::PythonToJson("[('name', '=', 'caf\xC3\xA9')]", Json) && Json == "[[\"name\",\"=\",\"caf\xC3\xA9\"]]");
		CHECK(!Core::PythonToJson("[('name', '=', 'caf\xC5\xC5')]", Json));         // not UTF-8
		CHECK(!Core::PythonToJson("[('name', '=', '\xED\xA0\x80')]", Json));        // a lone surrogate
		CHECK(!Core::PythonToJson("[('name', '=', '\xC0\xAF')]", Json));            // an overlong '/'
		CHECK(!Core::PythonToJson("[('count', '>', 99999999999999999999)]", Json)); // past what 64 bits hold
		CHECK(!Core::PythonToJson("[('ratio', '>', 1" + std::string(400, '0') + ".5)]", Json));
		CHECK(Core::PythonToJson("[('count', '>', -9223372036854775808)]", Json) && Json == "[[\"count\",\">\",-9223372036854775808]]");
		// A number is all of what was written: '1.2.3' is not 1.2, and a sign or a point alone is no 0.
		for (const char* NotNumber : {"[('amount', '>', 1.2.3)]", "[('amount', '>', -)]", "[('amount', '>', +)]", "[('amount', '>', .)]", "[('amount', '>', -.)]", "[1..5]"})
		{
			CHECK(!Core::PythonToJson(NotNumber, Json));
		}
		CHECK(Core::PythonToJson("[-.5, +5, 5., 0.25, -0]", Json) && Json == "[-0.5,5,5,0.25,0]");
		// JSON is written out by calling a function once per level: deeper than a request may go is refused.
		std::string Normal;
		CHECK(Core::NormalizeJson(std::string(64, '[') + std::string(64, ']'), Normal) && !Core::NormalizeJson(std::string(65, '[') + std::string(65, ']'), Normal));
		CHECK(Core::NormalizeJson("[\"[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[\"]", Normal));
		Env.Rollback();
	});

	Run("menus and window actions: where a client starts", [&]
	{
		st_id ActionId = 0, FormId = 0;
		{
			auto Handle = Host::NewEnv();
			FEnv Env(Handle.get());
			ActionId = Env.Ref("tdata.action_teams").Id();
			FormId = Env.Ref("tdata.team_form").Id();
			FIrUiMenu Teams = Cast<FIrUiMenu>(Env.Ref("tdata.menu_teams"));
			CHECK(Teams.Name == "Teams" && Teams.ParentId->Name == "Teams" && Teams.Action == "ir.actions.act_window," + std::to_string(ActionId)); // named after its action
		}
		const FRemote Menus = Get("/api/menus");
		// Base's own Settings comes last; the app's menu is the first.
		CHECK(Menus.Status == 200 && Menus.Body.size() == 2 && Menus.Body[0]["name"] == "Teams" && Menus.Body[0]["action"].is_null() && Menus.Body[0]["sequence"] == 5);
		CHECK(Menus.Body[1]["name"] == "Settings" && Menus.Body[1]["children"].size() == 3);
		const FJsonDoc Below = Menus.Body[0]["children"];
		CHECK(Below.size() == 1 && Below[0]["name"] == "Teams"); // "Configuration" opens nothing and holds nothing: not sent
		CHECK(Below[0]["action"] == FJsonDoc({{"model", "ir.actions.act_window"}, {"id", ActionId}}));
		const FRemote Action = Get("/api/actions/" + std::to_string(ActionId));
		CHECK(Action.Status == 200 && Action.Body["name"] == "Teams" && Action.Body["res_model"] == "t.team" && Action.Body["target"] == "current" && Action.Body["limit"] == 80);
		CHECK(Action.Body["view_mode"] == J(R"(["list", "form"])") && Action.Body["views"] == J(R"([[null, "list"], [null, "form"]])"));
		CHECK(Action.Body["domain"] == J(R"([["size", ">", 0]])") && Action.Body["context"] == J(R"({"default_kind": "core"})") && Action.Body["domain_text"] == "[('size', '>', 0)]");
		CHECK(Get("/api/actions/9999").Status == 404);
		// A model's screens and fields in one request.
		const FRemote Screens = Post("/api/models/t.team/get_views", J(R"({"views": [[false, "list"], [false, "form"]]})"));
		CHECK(Screens.Status == 200 && Screens.Body["model"] == "t.team" && Screens.Body["views"].size() == 2 && Screens.Body["fields"].size() > 10);
		CHECK(Screens.Body["views"]["list"]["arch"] == R"(<list><field name="name"/><field name="code"/><field name="size"/></list>)");
		CHECK(Screens.Body["views"]["form"]["arch"] == Changed && Screens.Body["views"]["form"]["id"] == FormId);
		const FRemote Usual = Post("/api/models/t.skill/get_views");
		CHECK(Usual.Body["views"].size() == 3 && Usual.Body["views"]["search"]["id"].is_null() && Usual.Body["views"]["form"]["arch"] == R"(<form><sheet><group><field name="name"/></group></sheet></form>)");
		REFUSED("/api/models/t.team/get_views", R"({"views": "form"})", 400, "\"views\" is a list of [view id or false, type]");
		REFUSED("/api/models/t.team/get_views", R"({"views": [[false, "kanban"]]})", 422, "model 't.team' has no kanban view");
		// In another language.
		const FJsonDoc French = J(R"({"context": {"lang": "fr"}})");
		CHECK(Post("/api/menus", French).Body[0]["name"] == "Equipes" && Post("/api/menus", French).Body[0]["children"].size() == 1);
		CHECK(Post("/api/actions/" + std::to_string(ActionId), French).Body["name"] == "Les equipes");
		FJsonDoc Asked = J(R"({"views": [[false, "search"]], "context": {"lang": "fr"}})");
		CHECK(Has(Post("/api/models/t.team/get_views", Asked).Body["views"]["search"]["arch"].get<std::string>(), R"(<filter name="remote" string="A distance")"));
		CHECK(Has(Get("/api/menus").Body.dump(), "\"Teams\""));     // and the next request is not French because that one was
		CHECK(Has(Get("/api").Body["languages"].dump(), "\"fr\"")); // what a client offers to switch to
		// For translators: the texts of the app's screens.
		bool bMenu = false, bView = false;
		for (const Host::FTextInfo& Text : Host::ModelTexts("tdata"))
		{
			bMenu = bMenu || (Text.Namespace == "ir.ui.menu" && Text.Key == "tdata.menu_root" && Text.Source == "Teams");
			bView = bView || (Text.Namespace == "t.team" && Text.Key == "view.Team name" && Text.Source == "Team name");
		}
		CHECK(bMenu && bView);
	});

	Run("an app that leaves takes its changes to other apps' screens with it", [&]
	{
		std::string Err;
		CHECK(Host::Uninstall("tview", Err));
		auto Handle = Host::NewEnv();
		FEnv Env(Handle.get());
		CHECK_EQ(ArchOf(Env["t.team"], 0, "list"), std::string(R"(<list><field name="name"/><field name="size"/></list>)"));
		CHECK(!Has(ArchOf(Env["t.team"], 0, "form"), "budget"));
		CHECK_EQ(Base::SearchCount(Env["ir.ui.view"], FDomain{{"model", ST_EQ, "t.team"}}), int64_t(3));
	});
}

// Passwords and tokens: OpenSSL's algorithms held to values worked out elsewhere
// (RFC 9106's own test vector; Python's hashlib for Odoo's format).
static void CryptoTests()
{
	using namespace Strata::Core;
	Run("passwords: Argon2id gives RFC 9106's published value", []
	{
		std::string Err;
		CHECK(Crypto::SelfTest(Err) && Err.empty());
		CHECK_EQ(Crypto::Sha256Hex("strata"), std::string("82ba7e1f6f4171d3648bb4f785ca31992efe32df6e024acb5bccd297feb2f263"));
	});
	Run("startup: the server refuses to start when Argon2id fails its self-test (X5)", []
	{
		const std::pair<Crypto::EFault, const char*> Faults[] = {{Crypto::EFault::NoArgon2id, "this OpenSSL has no Argon2id"},
		                                                         {Crypto::EFault::WrongArgon2id, "does not give RFC 9106's published value"}};
		for (const auto& [Fault, Why] : Faults)
		{
			Crypto::InjectFault(Fault);
			std::string Err;
			Server::FServer Server;
			const bool bStarted = Server.Start("127.0.0.1", 0, Err);
			Crypto::InjectFault(Crypto::EFault::None); // before any CHECK, so a failure here cannot reach later tests
			CHECK(!bStarted && Server.Port() == 0);
			CHECK(Has(Err, "the server does not start: ") && Has(Err, Why));
		}
		std::string Err;
		Server::FServer Server;
		CHECK(Server.Start("127.0.0.1", 0, Err) && Server.Port() > 0);
		Server.Stop();
	});
	Run("passwords: at most four Argon2id runs go at once, the others wait (ROADMAP problem 1)", []
	{
		Crypto::Argon2idMostAtOnce(); // the count starts again
		std::atomic<int> Failed{0};
		std::vector<std::thread> Logins;
		for (int Index = 0; Index < 12; ++Index)
		{
			Logins.emplace_back([&Failed]
			{
				try
				{
					Crypto::HashPassword("correct horse");
				}
				catch (const std::exception&)
				{
					++Failed;
				}
			});
		}
		for (std::thread& Login : Logins)
		{
			Login.join();
		}
		CHECK_EQ(Failed.load(), 0);
		CHECK_EQ(Crypto::Argon2idMostAtOnce(), Crypto::Argon2idAtOnce); // never more, and the four turns are used
	});
	Run("passwords: a kept text asking for more than 64 MiB is refused, so four turns hold 256 MiB at most", []
	{
		// Right texts for the password, at the limit and 8 KiB past it: only the size refuses one.
		const std::string Salt = Crypto::RandomBytes(16);
		const auto Kept = [&Salt](uint32_t MemoryKiB)
		{
			const std::string Hash = Crypto::Argon2id("correct horse", Salt, 1, MemoryKiB, 1, {}, {}, 32);
			return "$argon2id$v=19$m=" + std::to_string(MemoryKiB) + ",t=1,p=1$" + Crypto::ToBase64(Salt, Crypto::EBase64::Plain) + "$" + Crypto::ToBase64(Hash, Crypto::EBase64::Plain);
		};
		bool bReplace = false;
		CHECK(Crypto::CheckPassword("correct horse", Kept(64 * 1024), bReplace) && bReplace);
		CHECK(!Crypto::CheckPassword("correct horse", Kept(64 * 1024 + 8), bReplace));
	});
	Run("passwords: a kept password checks, a wrong one does not, and no two are kept alike", []
	{
		const std::string Kept = Crypto::HashPassword("correct horse");
		CHECK(Kept.rfind("$argon2id$v=19$m=65536,t=2,p=1$", 0) == 0);
		bool bReplace = true;
		CHECK(Crypto::CheckPassword("correct horse", Kept, bReplace));
		CHECK(!bReplace);
		CHECK(!Crypto::CheckPassword("correct horsE", Kept, bReplace));
		CHECK(!Crypto::CheckPassword("", Kept, bReplace));
		CHECK(Kept != Crypto::HashPassword("correct horse")); // a new salt each time
		CHECK(Crypto::NewToken() != Crypto::NewToken());
		CHECK_EQ(Crypto::NewToken().size(), size_t(43));
	});
	Run("passwords: Odoo's kept passwords are accepted, and marked to be made again", []
	{
		const std::string Odoo = "$pbkdf2-sha512$25000$MDEyMzQ1Njc4OWFiY2RlZg$NAtVcXr7DbXedVbBm.JvbbmENXwAmeETSMIk.8rC9F5GBbGumPcNIpwLppBM7vaXnbPUqZhH3UgUjzNRgCPZMg";
		bool bReplace = false;
		CHECK(Crypto::CheckPassword("correct horse", Odoo, bReplace));
		CHECK(bReplace);
		CHECK(!Crypto::CheckPassword("correct horse!", Odoo, bReplace));
	});
	Run("base64: each kind reads back what it wrote, and refuses the other kinds' letters", []
	{
		const std::string Bytes("\xfb\xff\x00\x01\xfe", 5);
		std::string Back;
		for (Crypto::EBase64 Kind : {Crypto::EBase64::Standard, Crypto::EBase64::Plain, Crypto::EBase64::Url, Crypto::EBase64::Passlib})
		{
			CHECK(Crypto::FromBase64(Crypto::ToBase64(Bytes, Kind), Kind, Back) && Back == Bytes);
		}
		CHECK_EQ(Crypto::ToBase64(Bytes, Crypto::EBase64::Standard), std::string("+/8AAf4="));
		CHECK_EQ(Crypto::ToBase64(Bytes, Crypto::EBase64::Url), std::string("-_8AAf4"));
		CHECK_EQ(Crypto::ToBase64(Bytes, Crypto::EBase64::Passlib), std::string("./8AAf4"));
		CHECK(!Crypto::FromBase64("./8AAf4", Crypto::EBase64::Standard, Back));
		CHECK(!Crypto::FromBase64("+/8AAf4", Crypto::EBase64::Passlib, Back));
		CHECK(!Crypto::FromBase64("+/8AAf4=", Crypto::EBase64::Passlib, Back));
		CHECK(!Crypto::FromBase64("AA=A", Crypto::EBase64::Standard, Back));
		// Read through OpenSSL, which would let some other characters pass as line ends: none does here.
		for (const char* Not : {"AAAA-", "AAAA=-", "AAA A", " AAAA", "AAAA\t", "AAAAA", "A", "AAAA===", "AA\x1a"
		                                                                                                "AA",
		                        "AAAA\n", "AA_A"})
		{
			CHECK(!Crypto::FromBase64(Not, Crypto::EBase64::Passlib, Back));
		}
		for (const char* Not : {"AAA A", " AAAA", "AAAA\t", "AAAAA", "A", "AAAA===", "AA.A", "AA\x1a"
		                                                                                     "AA",
		                        "A=AA"})
		{
			CHECK(!Crypto::FromBase64(Not, Crypto::EBase64::Standard, Back));
		}
		CHECK(Crypto::FromBase64("aGVs\r\nbG8=\n", Crypto::EBase64::Standard, Back) && Back == "hello"); // lines, as files have them
		CHECK(Crypto::FromBase64("aGVsbG8", Crypto::EBase64::Plain, Back) && Back == "hello");
		CHECK(Crypto::FromBase64("-_8=", Crypto::EBase64::Url, Back) && Back == "\xfb\xff");
		CHECK(Crypto::FromBase64("", Crypto::EBase64::Standard, Back) && Back.empty());
	});
	Run("passwords: a kept text that is broken or asks for huge costs is refused, never run", []
	{
		bool bReplace = false;
		for (const char* Bad : {"", "plain", "$argon2id$v=19$m=4294967295,t=2,p=1$MDEyMzQ1Njc4OWFiY2RlZg$MDEyMzQ1Njc4OWFiY2RlZjAxMjM0NTY3ODlhYmNkZWY",
		                        "$argon2id$v=19$m=65536,t=99999,p=1$MDEyMzQ1Njc4OWFiY2RlZg$MDEyMzQ1Njc4OWFiY2RlZjAxMjM0NTY3ODlhYmNkZWY",
		                        "$argon2id$v=19$m=65536,t=2,p=1$***$MDEyMzQ1Njc4OWFiY2RlZjAxMjM0NTY3ODlhYmNkZWY", "$argon2id$v=16$m=65536,t=2,p=1$MDEy$MDEy",
		                        "$pbkdf2-sha512$999999999999$MDEy$MDEy", "$pbkdf2-sha512$0$MDEyMzQ1Njc4OWFiY2RlZg$NAtV", "$argon2i$v=19$m=65536,t=2,p=1$MDEyMzQ1Njc4OWFiY2RlZg$MDEy",
		                        "$argon2id$v=19$m=65536,t=2,p=1,x=4$MDEyMzQ1Njc4OWFiY2RlZg$MDEyMzQ1Njc4OWFiY2RlZjAxMjM0NTY3ODlhYmNkZWY"})
		{
			CHECK(!Crypto::CheckPassword("anything", Bad, bReplace));
		}
	});
}

// A fuzz target's work that fails inside a callback the host runs (ForEachBatch): with a bug, or with a refusal.
static void FuzzBatches(bool bBug)
{
	const Fuzz::FScope Scope;
	Scope.Env()["fuzz.thing"].ForEachBatch(FDomain(), 10, [&](const FRecordset&)
	{
		if (bBug)
		{
			throw std::out_of_range("vector subscript out of range");
		}
		throw FError("refused");
	});
}

// Every input a fuzz target starts from, and every one that found a bug, is read again on each
// check: still only refused or taken, and in a few seconds. The fuzz programs are in tests/fuzz.
static void FuzzTests()
{
	Run("fuzzing: every kept input is refused or taken, never more, in a few seconds", [&]
	{
		namespace fs = std::filesystem;
		size_t Replayed = 0;
		for (const Fuzz::FEntry& Target : Fuzz::Targets())
		{
			CHECK(fs::exists(fs::path(STRATA_FUZZ_DIR) / "seeds" / Target.Key)); // every target has something to start from
			for (const char* Kind : {"seeds", "finds"})
			{
				const fs::path Folder = fs::path(STRATA_FUZZ_DIR) / Kind / Target.Key;
				if (!fs::exists(Folder))
				{
					continue;
				}
				for (const fs::directory_entry& File : fs::directory_iterator(Folder))
				{
					const std::string Name = std::string(Kind) + "/" + Target.Key + "/" + File.path().filename().string();
					std::ifstream In(File.path(), std::ios::binary);
					const std::string Input((std::istreambuf_iterator<char>(In)), std::istreambuf_iterator<char>());
					const auto Began = std::chrono::steady_clock::now();
					try
					{
						Fuzz::RunOne(Target, Input);
					}
					catch (const Fuzz::FFound& Find)
					{
						Fail(__FILE__, __LINE__, Name + ": " + Find.What);
					}
					const double Seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - Began).count();
					if (Seconds > 5)
					{
						Fail(__FILE__, __LINE__, Name + " took " + std::to_string(Seconds) + " s");
					}
					++GChecks;
					++Replayed;
				}
			}
		}
		CHECK(Fuzz::Targets().size() >= 8 && Replayed > Fuzz::Targets().size());
	});

	Run("fuzzing: an exception that is not a refusal is a find, also once a model method made it an error", [&]
	{
		const Fuzz::FEntry Buggy{"Buggy", [](std::string_view)
		{ FuzzBatches(true); }};
		const Fuzz::FEntry Refusing{"Refusing", [](std::string_view)
		{ FuzzBatches(false); }};
		std::string Found;
		try
		{
			Fuzz::RunOne(Buggy, "");
		}
		catch (const Fuzz::FFound& Find)
		{
			Found = Find.What;
		}
		CHECK(Has(Found, "out of range"));
		Fuzz::RunOne(Refusing, ""); // a refusal is allowed
	});
}

static void ClientPagesTest()
{
	Run("the web client's pages are served next to /api", [&]
	{
		namespace fs = std::filesystem;
		const fs::path Folder = fs::temp_directory_path() / "strata_client_pages_test";
		fs::remove_all(Folder);
		fs::create_directories(Folder / "assets");
		std::string Err;
		{
			Server::FServer Empty;
			CHECK(!Empty.ServeClient(Folder.string(), Err) && Has(Err, "there is no index.html in"));
		}
		std::ofstream(Folder / "index.html") << "<!doctype html><title>Strata</title><script src=\"/assets/app.js\"></script>";
		std::ofstream(Folder / "assets" / "app.js") << "console.log('strata')";
		Server::FServer Server;
		CHECK(Server.ServeClient(Folder.string(), Err));
		CHECK(Server.Start("127.0.0.1", 0, Err));
		const Server::FReply Page = Server::Request("127.0.0.1", Server.Port(), "GET", "/");
		CHECK(Page.Status == 200 && Has(Page.Body, "<title>Strata</title>") && Has(Page.Header("Content-Type"), "text/html"));
		CHECK_EQ(Page.Header("Cache-Control"), std::string("no-cache")); // a client built again is seen at once
		// What the browser is told it may do with the pages: only this server's own scripts, no other site's frame.
		CHECK(Has(Page.Header("Content-Security-Policy"), "script-src 'self';") && Has(Page.Header("Content-Security-Policy"), "frame-ancestors 'none'"));
		CHECK(Page.Header("X-Frame-Options") == "DENY" && Page.Header("X-Content-Type-Options") == "nosniff");
		const Server::FReply Script = Server::Request("127.0.0.1", Server.Port(), "GET", "/assets/app.js");
		CHECK(Script.Status == 200 && Script.Body == "console.log('strata')" && Script.Header("Cache-Control").empty());
		const Server::FReply Info = Server::Request("127.0.0.1", Server.Port(), "GET", "/api", "", AdminHeaders());
		CHECK(Info.Status == 200 && Has(Info.Body, "\"interface\""));
		CHECK(Info.Header("X-Content-Type-Options") == "nosniff" && Info.Header("Cache-Control") == "no-store");
		CHECK_EQ(Server::Request("127.0.0.1", Server.Port(), "GET", "/nothing.txt").Status, 404);
		CHECK(!Server.ServeClient(Folder.string(), Err) && Has(Err, "before the server starts"));
		Server.Stop();
		fs::remove_all(Folder);
	});
}

// ---- app dependencies: order, "after", versions, circles, and what a library was built against ----

STRATA_STATIC_APP(AppDq, "dq", "1.0", "=00000000000000aa")
{
	App.Model("d.q").Field("name", Char()).Method(TestKeys::Who, [](TCall<std::string_view()>&)
	{ return std::string_view("Q"); });
}
STRATA_STATIC_APP(AppDz, "dz", "1.0", "dq")
{
	App.Extend("d.q").Method(TestKeys::Who, [](TCall<std::string_view()>& Self)
	{ return Self.Env().Hold("Z>" + std::string(Self.Super())); });
}
STRATA_STATIC_APP(AppDa, "da", "1.0", "dq, after dz, after nowhere") // dz and nowhere are not needed
{
	App.Extend("d.q").Method(TestKeys::Who, [](TCall<std::string_view()>& Self)
	{ return Self.Env().Hold("A>" + std::string(Self.Super())); });
}
STRATA_STATIC_APP(AppDm, "dm", "1.0", "dq")
{
	App.Extend("d.q").Method(TestKeys::Who, [](TCall<std::string_view()>& Self)
	{ return Self.Env().Hold("M>" + std::string(Self.Super())); });
}
STRATA_STATIC_APP(AppDcy1, "dcy1", "1.0", "dcy2")
{
}
STRATA_STATIC_APP(AppDcy2, "dcy2", "1.0", "dcy1")
{
}
STRATA_STATIC_APP(AppDcy3, "dcy3", "1.0", "dq, after dcy4") // a circle only once dcy4 is installed
{
}
STRATA_STATIC_APP(AppDcy4, "dcy4", "1.0", "dcy3")
{
}
STRATA_STATIC_APP(AppDmiss, "dmiss", "1.0", "nowhere")
{
}
STRATA_STATIC_APP(AppDold, "dold", "1.0", "dq 1.5")
{
}
STRATA_STATIC_APP(AppDmajor, "dmajor", "1.0", "dq 0.5")
{
}
STRATA_STATIC_APP(AppDok, "dok", "1.0", "dq 1.0")
{
}
STRATA_STATIC_APP(AppDbreak, "dbreak", "1.0", "dq @2.0:00000000000000aa") // built against another major version
{
}
STRATA_STATIC_APP(AppDdrift, "ddrift", "1.0", "dq @1.0:00000000000000bb") // the same version, other headers
{
}
STRATA_STATIC_APP(AppDsame, "dsame", "1.0", "dq 1.0 @1.0:00000000000000aa, =00000000000000cc")
{
}
// Dependencies written in ways Strata does not read.
STRATA_STATIC_APP(AppDbad1, "dbad1", "1.0", "dq 1.x")
{
}
STRATA_STATIC_APP(AppDbad2, "dbad2", "1.0", "Dq")
{
}
STRATA_STATIC_APP(AppDbad3, "dbad3", "1.0", "dq, dq")
{
}
STRATA_STATIC_APP(AppDbad4, "dbad4", "1.0", "dq @1.0:XYZ")
{
}
STRATA_STATIC_APP(AppDbad5, "dbad5", "1.0", "after")
{
}
STRATA_STATIC_APP(AppDbad6, "dbad6", "1.0", "dq 1.0 2.0")
{
}
STRATA_STATIC_APP(AppDbad7, "dbad7", "1.0", "dbad7")
{
}
STRATA_STATIC_APP(AppDbad8, "Dbad8", "1.0", "")
{
}
STRATA_STATIC_APP(AppDbad9, "dbad9", "1.0", "dq @")
{
}
STRATA_STATIC_APP(AppDbad10, "dbad10", "1.0", "dq, =")
{
}
STRATA_STATIC_APP(AppDbad11, "dbad11", "1.0", "dq 99999999999999999999999999999999999.0")
{
}
STRATA_STATIC_APP(AppDodd, "dodd", "1.0", " , dq  01.0 ,,") // empty entries, two spaces and a leading zero are fine
{
}
STRATA_STATIC_APP(AppDbad12, "dbad12", "1.0-beta", "") // the apps built against it could not say what they saw
{
}
STRATA_STATIC_APP(AppDbad13, "dbad13", "1 0", "")
{
}

// Where only names decide besides methods and fields: an event, a record two apps give, two changes to one view.
STRATA_STATIC_APP(AppDv, "dv", "1.0", "")
{
	App.Model("d.v").Field("name", Char()).Field("x", Char()).Field("y", Char()).Field("z", Char());
	App.Data("data/dv.xml", R"(<odoo>
	<record id="view_v_form" model="ir.ui.view">
		<field name="name">d.v.form</field>
		<field name="model">d.v</field>
		<field name="arch" type="xml"><form><field name="name"/></form></field>
	</record>
	<record id="v_one" model="d.v"><field name="name">one</field></record>
</odoo>)");
}
// What dvx, dvy and dvz each do to dv, `Field` naming which: a subscriber, a change to its form
// that adds that field, a new name for its record (the field in capitals), a menu.
static void DvChanges(FApp& App, const std::string& Field)
{
	static std::map<std::string, std::string> Files; // the bytes must outlive the app
	std::string Upper = Field;
	std::transform(Upper.begin(), Upper.end(), Upper.begin(), [](char Ch)
	{ return static_cast<char>(std::toupper(static_cast<unsigned char>(Ch))); });
	Files[Field] = R"(<odoo>
	<record id="view_v_form_)" +
	               Field + R"(" model="ir.ui.view">
		<field name="name">d.v.form.)" +
	               Field + R"(</field>
		<field name="model">d.v</field>
		<field name="inherit_id" ref="dv.view_v_form"/>
		<field name="arch" type="xml"><field name="name" position="after"><field name=")" +
	               Field + R"("/></field></field>
	</record>
	<record id="dv.v_one" model="d.v"><field name="name">)" +
	               Upper + R"(</field></record>
	<menuitem id="menu_)" +
	               Field + R"(" name=")" + Upper + R"( things"/>
</odoo>)";
	App.Subscribe("d.v.ping", [](FEnv, const FValue*, uint32_t) {});
	App.Data("data/dv" + Field + ".xml", Files[Field]);
}
STRATA_STATIC_APP(AppDvx, "dvx", "1.0", "dv")
{
	DvChanges(App, "x");
}
STRATA_STATIC_APP(AppDvy, "dvy", "1.0", "dv")
{
	DvChanges(App, "y");
}
STRATA_STATIC_APP(AppDvz, "dvz", "1.0", "dv, after dvx")
{
	DvChanges(App, "z");
}

static bool HasProblem(const std::vector<Host::FAppProblem>& Problems, Host::FAppProblem::EKind Kind, const std::string& App, const char* Part)
{
	return std::any_of(Problems.begin(), Problems.end(), [&](const Host::FAppProblem& Found)
	{ return Found.Kind == Kind && Found.App == App && Has(Found.Text, Part); });
}
static std::vector<Host::FAppProblem> Problems(const std::string& Storage = "")
{
	std::vector<Host::FAppProblem> Out;
	std::string Err;
	if (!Host::CheckApps(Storage, Out, Err))
	{
		std::cout << "    check: " << Err << "\n";
	}
	return Out;
}
static size_t Count(const std::vector<Host::FAppProblem>& Problems, Host::FAppProblem::EKind Kind)
{
	return static_cast<size_t>(std::count_if(Problems.begin(), Problems.end(), [&](const Host::FAppProblem& Found)
	{ return Found.Kind == Kind; }));
}
static std::string Choose(const std::string& Storage, const std::string& App, const std::string& Choice, FStrings* Changed = nullptr)
{
	FStrings Done;
	std::string Err;
	Host::ChooseForApp(Storage, App, Choice, Done, Err);
	if (Changed)
	{
		std::sort(Done.begin(), Done.end());
		*Changed = Done;
	}
	return Err;
}
static std::string WhoOfQ()
{
	auto Handle = Host::NewEnv();
	FEnv Env(Handle.get());
	return std::string(TestKeys::Who(Base::Create(Env["d.q"], Env.Vals({{"name", "x"}}))));
}

static void DependencyTests(const std::string& Postgres)
{
	for (st_entry_fn Entry : {&AppDq, &AppDz, &AppDa, &AppDm, &AppDcy1, &AppDcy2, &AppDcy3, &AppDcy4, &AppDmiss, &AppDold, &AppDmajor, &AppDok, &AppDbreak, &AppDdrift, &AppDsame, &AppDodd, &AppDv, &AppDvx, &AppDvy, &AppDvz})
	{
		std::string Err;
		if (!Host::RegisterStatic(Entry, Err))
		{
			std::cout << "  register: " << Err << "\n";
		}
	}

	Run("app dependencies are read as the library writes them, and refused when they are not", []
	{
		std::string Err;
		for (st_entry_fn Bad : {&AppDbad1, &AppDbad2, &AppDbad3, &AppDbad4, &AppDbad5, &AppDbad6, &AppDbad7, &AppDbad9, &AppDbad10, &AppDbad11})
		{
			Err.clear();
			CHECK(!Host::RegisterStatic(Bad, Err) && Has(Err, "its dependencies are not written as Strata reads them"));
		}
		CHECK(!Host::RegisterStatic(&AppDbad8, Err) && Has(Err, "its name 'Dbad8' is not lowercase letters"));
		// An app's own version too: the apps built against it carry it in their build notes.
		CHECK(!Host::RegisterStatic(&AppDbad12, Err) && Has(Err, "its version '1.0-beta' is not numbers and dots"));
		CHECK(!Host::RegisterStatic(&AppDbad13, Err) && Has(Err, "its version '1 0' is not numbers and dots"));
		for (const Host::FAppInfo& Info : Host::Apps())
		{
			CHECK(Info.Name.rfind("dbad", 0) != 0 && Info.Name != "Dbad8"); // nothing of them stays
			if (Info.Name == "dsame")
			{
				CHECK_EQ(Info.Needs, (FStrings{"dq 1.0 @1.0:00000000000000aa"}));
				CHECK_EQ(Info.Depends, (FStrings{"dq"}));
				CHECK_EQ(Info.Interface, std::string("00000000000000cc"));
			}
			if (Info.Name == "dodd")
			{
				CHECK_EQ(Info.Needs, (FStrings{"dq 01.0"}));
			}
			if (Info.Name == "da")
			{
				CHECK_EQ(Info.After, (FStrings{"dz", "nowhere"}));
				CHECK_EQ(Info.Depends, (FStrings{"dq"}));
			}
		}
	});

	Run("apps are set up after what they need, then by name; \"after\" counts only when that app is installed", []
	{
		CHECK(Fresh({"da"})); // after dz and after nowhere: neither is installed, neither is needed
		CHECK_EQ(Host::Installed(), (FStrings{"base", "dq", "da"}));
		CHECK_EQ(WhoOfQ(), std::string("A>Q"));
		CHECK(Install({"dz"}));
		CHECK_EQ(Host::Installed(), (FStrings{"base", "dq", "dz", "da"})); // by name da would come first
		CHECK_EQ(Host::Chain("d.q", "t_who"), (FStrings{"da", "dz", "dq"}));
		CHECK_EQ(WhoOfQ(), std::string("A>Z>Q"));
		CHECK(Host::NameDecided().empty()); // dz before da is said by "after"
		CHECK(Fresh({"dz", "dm"}));
		CHECK_EQ(Host::Installed(), (FStrings{"base", "dq", "dm", "dz"}));
		CHECK_EQ(Host::NameDecided(), (FStrings{"d.q, method t_who: 'dm' comes before 'dz' only because of their names"}));
		CHECK(Fresh({"da", "dz", "dm"}));
		CHECK_EQ(Host::Installed(), (FStrings{"base", "dq", "dm", "dz", "da"}));
		CHECK_EQ(Host::NameDecided(), (FStrings{"d.q, method t_who: 'dm' comes before 'da' only because of their names",
		                                        "d.q, method t_who: 'dm' comes before 'dz' only because of their names"}));
	});

	Run("apps that depend on each other in a circle are refused, with the circle named", []
	{
		std::string Why;
		CHECK(Fresh({"dq"}));
		CHECK(!Install({"dcy1"}, &Why));
		CHECK(Has(Why, "app 'dcy1' depends on itself through other apps: dcy1 -> dcy2 -> dcy1"));
		CHECK(Install({"dcy3"})); // its "after" names an app that is not installed: no circle
		CHECK(!Install({"dcy4"}, &Why));
		CHECK(Has(Why, "app 'dcy3' depends on itself through other apps: dcy3 -> dcy4 -> dcy3"));
		CHECK_EQ(Host::Installed(), (FStrings{"base", "dq", "dcy3"})); // nothing changed
	});

	Run("a dependency that is missing, or at a version it does not take, is refused", []
	{
		std::string Why;
		CHECK(Fresh({"dq"}));
		CHECK(!Install({"dmiss"}, &Why) && Has(Why, "app 'dmiss' depends on 'nowhere', which is not mounted"));
		CHECK(!Install({"dold"}, &Why) && Has(Why, "app 'dold' needs dq 1.5 or newer, below 2.0, and dq 1.0 is mounted"));
		CHECK(!Install({"dmajor"}, &Why) && Has(Why, "app 'dmajor' needs dq 0.5 or newer, below 1.0, and dq 1.0 is mounted"));
		CHECK_EQ(Host::Installed(), (FStrings{"base", "dq"}));
		CHECK(Install({"dok", "dodd"}));
	});

	Run("a library built against another major version is refused; one built against other code of the same major warns", []
	{
		std::string Why;
		CHECK(Fresh({"dsame"}));
		CHECK(!HasProblem(Problems(), Host::FAppProblem::Warning, "dsame", "")); // built against the dq that is mounted
		CHECK(!Install({"dbreak"}, &Why));
		CHECK(Has(Why, "app 'dbreak' was built against dq 2.0 (headers 00000000000000aa), and dq 1.0 (headers 00000000000000aa) is mounted: a new major version"));
		CHECK(Install({"ddrift"}));
		const std::vector<Host::FAppProblem> Found = Problems();
		CHECK_EQ(Count(Found, Host::FAppProblem::Error), size_t(0));
		CHECK(HasProblem(Found, Host::FAppProblem::Warning, "ddrift", "was built against dq 1.0 (headers 00000000000000bb), and dq 1.0 (headers 00000000000000aa) is mounted"));
		// With no database open, the database in use is an empty one, as for every other call:
		// a server started without one must not say the mounted apps keep it shut.
		std::string Err;
		Host::Close(Err);
		CHECK_EQ(Count(Problems(), Host::FAppProblem::Error), size_t(0));
		// Asked for, every mounted app is looked at as if all were installed.
		const std::vector<Host::FAppProblem> All = Host::CheckMountedApps();
		CHECK(HasProblem(All, Host::FAppProblem::Error, "dbreak", "a new major version"));
		CHECK(HasProblem(All, Host::FAppProblem::Error, "dcy1", "depends on itself"));
		CHECK(HasProblem(All, Host::FAppProblem::Error, "dmiss", "which is not mounted"));
		CHECK(HasProblem(All, Host::FAppProblem::Warning, "ddrift", "headers 00000000000000bb"));
	});

	// Stopping and starting again: the store keeps the list of installed apps and their versions.
	const std::string Storage = Postgres.empty() ? std::string("memory:dependencies") : FreshSchema(Postgres, "deps");
	const auto Reopen = [&](std::string* Why = nullptr)
	{
		std::string Err;
		Host::Close(Err);
		Err.clear();
		const bool bOk = Host::Open(Storage, Err);
		if (Why)
		{
			*Why = Err;
		}
		else if (!bOk)
		{
			std::cout << "    open: " << Err << "\n";
		}
		return bOk;
	};
	const auto Shut = []
	{
		std::string Err;
		Host::Close(Err);
	};

	Run("at start: the admin runs a mismatch anyway, or switches an app off, and it holds across restarts", [&]
	{
		CHECK(Reopen());
		CHECK(Install({"ddrift", "dz"}));
		Shut();
		CHECK(HasProblem(Problems(Storage), Host::FAppProblem::Warning, "ddrift", "rebuild it, run it anyway or switch it off"));
		FStrings Changed;
		CHECK(Has(Choose(Storage, "dq", "run anyway"), "app 'dq' was built against what is mounted now: there is nothing to accept"));
		CHECK(Has(Choose(Storage, "nope", "off"), "app 'nope' is not installed in this database"));
		CHECK(Has(Choose(Storage, "base", "off"), "the base app always runs"));
		CHECK(Has(Choose(Storage, "dz", "maybe"), "the choices are"));
		CHECK_EQ(Choose(Storage, "ddrift", "run anyway", &Changed), std::string());
		CHECK_EQ(Changed, (FStrings{"ddrift"}));
		std::vector<Host::FAppProblem> Found = Problems(Storage);
		CHECK(HasProblem(Found, Host::FAppProblem::Note, "ddrift", "runs anyway, as the admin chose"));
		CHECK(!HasProblem(Found, Host::FAppProblem::Warning, "ddrift", ""));
		CHECK(Reopen());
		CHECK(HasProblem(Problems(), Host::FAppProblem::Note, "ddrift", "runs anyway")); // the open database says the same
		CHECK(Has(Choose(Storage, "dz", "off"), "close the database first"));
		Shut();
		// Switching off dq takes what needs it along; their records stay.
		CHECK_EQ(Choose(Storage, "dq", "off", &Changed), std::string());
		CHECK_EQ(Changed, (FStrings{"ddrift", "dq", "dz"}));
		CHECK(Reopen());
		CHECK_EQ(Host::Installed(), (FStrings{"base"}));
		{
			auto Handle = Host::NewEnv();
			FEnv Env(Handle.get());
			CHECK_ERROR("no model 'd.q'", Env["d.q"]);
			CHECK(Base::Search(Env["ir.module.module"], FDomain{{"name", ST_EQ, "dq"}}).Get("state").AsStr() == "installed");
		}
		Found = Problems();
		CHECK(HasProblem(Found, Host::FAppProblem::Note, "dq", "switched off by the admin"));
		CHECK(HasProblem(Found, Host::FAppProblem::Note, "dz", "switched off by the admin"));
		std::string Why;
		CHECK(!Install({"dz"}, &Why) && Has(Why, "app 'dz' is switched off: bring it back with strata apps check --on dz"));
		Shut();
		// Switching dz on brings what it needs, and nothing else.
		CHECK_EQ(Choose(Storage, "dz", "on", &Changed), std::string());
		CHECK_EQ(Changed, (FStrings{"dq", "dz"}));
		CHECK(Reopen());
		CHECK_EQ(Host::Installed(), (FStrings{"base", "dq", "dz"}));
		CHECK_EQ(WhoOfQ(), std::string("Z>Q"));
		CHECK(!Host::Uninstall("dq", Why) && Has(Why, "app 'dq' is still needed by")); // ddrift, switched off, still needs it
		Shut();
		CHECK_EQ(Choose(Storage, "ddrift", "on", &Changed), std::string());
		CHECK_EQ(Changed, (FStrings{"ddrift"}));
		CHECK(Reopen());
		CHECK_EQ(Host::Installed(), (FStrings{"base", "dq", "ddrift", "dz"}));
		CHECK(HasProblem(Problems(), Host::FAppProblem::Warning, "ddrift", "headers 00000000000000bb")); // switching it off ended the "run anyway"
		// A "run anyway" holds for the mismatch it was given for, no other. It is a system parameter like any.
		const auto Accept = [](const char* What)
		{
			auto Handle = Host::NewEnv();
			FEnv Env(Handle.get());
			Cast<FIrConfigParameter>(Env["ir.config_parameter"]).SetParam("strata.apps.ddrift", What);
			Env.Commit();
		};
		Accept("run anyway: dq 1.0:0000000000000099");
		CHECK(HasProblem(Problems(), Host::FAppProblem::Warning, "ddrift", "headers 00000000000000bb"));
		Accept("run anyway: dq 1.0:00000000000000aa");
		CHECK(HasProblem(Problems(), Host::FAppProblem::Note, "ddrift", "runs anyway"));
		Shut();
	});

	Run("at start: a missing, stale or older library, or a real break, keeps the database shut and every problem is listed", [&]
	{
		std::string Why;
		CHECK(!Host::LoadApp(STRATA_FIXTURES_DIR "/oldabi" STRATA_LIB_EXT, Why));
		CHECK(Has(Why, ("it was built for Strata interface v" + std::to_string(STRATA_ABI_VERSION - 1) + ", this host speaks v" + std::to_string(STRATA_ABI_VERSION) + ": it is stale, rebuild it").c_str()));
		// A stale library is an error with no database too: installed, it keeps the database shut.
		CHECK(HasProblem(Host::CheckMountedApps(), Host::FAppProblem::Error, "oldabi", "it is stale, rebuild it"));
		const std::vector<std::string> Kept = Core::MakeStore(Storage)->LoadApps();
		std::set<std::string> Broken(Kept.begin(), Kept.end());
		Broken.insert({"ghost", "oldabi", "dbreak"});
		Core::MakeStore(Storage)->SaveApps(Broken);
		CHECK(!Reopen(&Why));
		CHECK(Has(Why, "the database was not opened, because of its apps:"));
		CHECK(Has(Why, "app 'ghost' is not mounted: no library for it was found"));
		CHECK(Has(Why, "app 'oldabi' is not mounted: its library was refused: "));
		CHECK(Has(Why, "it is stale, rebuild it"));
		CHECK(Has(Why, "app 'dbreak' was built against dq 2.0"));
		const std::vector<Host::FAppProblem> Found = Problems(Storage);
		CHECK_EQ(Count(Found, Host::FAppProblem::Error), size_t(3));
		CHECK(Has(Choose(Storage, "dbreak", "run anyway"), "A real break cannot be run anyway"));
		// Switched off, a real break no longer keeps the database shut. A missing or stale library still
		// does (the owner, Night 1 item 4): switching off is for what an app was built against.
		CHECK_EQ(Choose(Storage, "ghost", "off"), std::string());
		CHECK_EQ(Choose(Storage, "oldabi", "off"), std::string());
		CHECK_EQ(Choose(Storage, "dbreak", "off"), std::string());
		CHECK(!Reopen(&Why));
		CHECK(Has(Why, "app 'ghost' is not mounted: no library for it was found. Switched off or not, an installed app's library must be there"));
		CHECK(Has(Why, "app 'oldabi' is not mounted: its library was refused: "));
		CHECK(!Has(Why, "dbreak"));
		Broken.erase("ghost");
		Broken.erase("oldabi");
		Core::MakeStore(Storage)->SaveApps(Broken); // as if their libraries were back
		CHECK(Reopen());
		CHECK_EQ(Host::Installed(), (FStrings{"base", "dq", "ddrift", "dz"}));
		Shut();
		Core::MakeStore(Storage)->SaveApps(std::set<std::string>(Kept.begin(), Kept.end()));
		// A library older than what the database was last set up with, switched off or not.
		const auto SetDqVersion = [&](const char* Version)
		{
			const std::unique_ptr<Core::IStore> Store = Core::MakeStore(Storage);
			Core::FStoreTerm Dq;
			Dq.Column = "name";
			Dq.Op = ST_EQ;
			Dq.Value = Core::FVal::OfStr("dq");
			Store->Update("ir_module_module", Store->Search("ir_module_module", {Dq}, {}), Core::FRow{{"latest_version", Core::FVal::OfStr(Version)}});
		};
		SetDqVersion("1.5");
		CHECK(!Reopen(&Why));
		CHECK(Has(Why, "app 'dq' is at version 1.0 in its library, older than the database, which has it at 1.5"));
		CHECK_EQ(Choose(Storage, "dq", "off"), std::string());
		CHECK(!Reopen(&Why));
		CHECK(Has(Why, "app 'dq' is at version 1.0 in its library, older than the database"));
		SetDqVersion("1.0"); // as if dq 1.5 had been mounted: the way back in is the right library
		CHECK(!HasProblem(Problems(Storage), Host::FAppProblem::Error, "dq", ""));
		CHECK_EQ(Choose(Storage, "dz", "on"), std::string());
		CHECK_EQ(Choose(Storage, "ddrift", "on"), std::string());
		CHECK(Reopen());
		CHECK_EQ(Host::Installed(), (FStrings{"base", "dq", "ddrift", "dz"}));
		// A choice written by hand, without the apps that need it: they are kept out with it, and said so.
		{
			auto Handle = Host::NewEnv();
			FEnv Env(Handle.get());
			Cast<FIrConfigParameter>(Env["ir.config_parameter"]).SetParam("strata.apps.dq", "off");
			Env.Commit();
		}
		CHECK(Reopen());
		CHECK_EQ(Host::Installed(), (FStrings{"base"}));
		const std::vector<Host::FAppProblem> Found2 = Problems();
		CHECK(HasProblem(Found2, Host::FAppProblem::Note, "dz", "app 'dz' is switched off too: it needs 'dq', which is switched off"));
		CHECK(HasProblem(Found2, Host::FAppProblem::Note, "ddrift", "switched off too"));
		Shut();
		FStrings Changed;
		CHECK_EQ(Choose(Storage, "dq", "on", &Changed), std::string());
		CHECK_EQ(Changed, (FStrings{"dq"}));
		CHECK(Reopen());
		CHECK_EQ(Host::Installed(), (FStrings{"base", "dq", "ddrift", "dz"}));
		Shut();
	});

	Run("libraries on disk: built against another contacts, or needing a newer one", [&]
	{
		std::string Why;
		CHECK(Host::LoadApp(STRATA_FIXTURES_DIR "/stalemajor" STRATA_LIB_EXT, Why));
		CHECK(Host::LoadApp(STRATA_FIXTURES_DIR "/staleheaders" STRATA_LIB_EXT, Why));
		CHECK(Host::LoadApp(STRATA_FIXTURES_DIR "/needsnewer" STRATA_LIB_EXT, Why));
		std::string Face;
		for (const Host::FAppInfo& Info : Host::Apps())
		{
			Face = Info.Name == "contacts" ? Info.Interface : Face;
		}
		// The build's fingerprint, worked out again here as cmake/StrataApp.cmake does: SHA-256 of each
		// header's name and contents, then of the fingerprints of the apps it builds on.
		const auto Fingerprint = [](const std::string& App, const std::string& Below)
		{
			std::vector<std::filesystem::path> Headers;
			for (const auto& Entry : std::filesystem::directory_iterator(STRATA_SOURCE_DIR "/apps/" + App))
			{
				if (Entry.path().extension() == ".h")
				{
					Headers.push_back(Entry.path());
				}
			}
			std::sort(Headers.begin(), Headers.end());
			std::string Text;
			for (const std::filesystem::path& Header : Headers)
			{
				std::ifstream In(Header, std::ios::binary);
				std::stringstream Bytes;
				Bytes << In.rdbuf();
				Text += Header.filename().string() + ":" + Core::Crypto::Sha256Hex(Bytes.str()) + ";";
			}
			return Core::Crypto::Sha256Hex(Text + Below).substr(0, 16);
		};
		CHECK_EQ(Face, Fingerprint("contacts", "")); // the build gave it a fingerprint of its headers' contents
		for (const Host::FAppInfo& Info : Host::Apps())
		{
			if (Info.Name == "sale" || Info.Name == "loyalty")
			{
				CHECK_EQ(Info.Needs, (FStrings{"contacts @1.0:" + Face})); // and the apps built on it saw the same
				CHECK_EQ(Info.Interface, Fingerprint(Info.Name, "contacts:" + Face + ";"));
			}
		}
		CHECK(Fresh({"sale", "loyalty"}));
		const std::vector<Host::FAppProblem> Found = Problems();
		CHECK(!HasProblem(Found, Host::FAppProblem::Warning, "sale", "") && !HasProblem(Found, Host::FAppProblem::Warning, "loyalty", ""));
		CHECK_EQ(Count(Found, Host::FAppProblem::Error), size_t(0));
		CHECK_EQ(Host::NameDecided(), (FStrings{"res.partner, method greeting: 'loyalty' comes before 'sale' only because of their names"}));
		CHECK(!Install({"stalemajor"}, &Why) && Has(Why, (std::string("app 'stalemajor' was built against contacts 0.9 (headers 00000000000000aa), and contacts 1.0 (headers " + Face + ") is mounted").c_str())));
		CHECK(!Install({"needsnewer"}, &Why) && Has(Why, "app 'needsnewer' needs contacts 1.5 or newer, below 2.0, and contacts 1.0 is mounted"));
		CHECK(Install({"staleheaders"}));
		CHECK(HasProblem(Problems(), Host::FAppProblem::Warning, "staleheaders", "was built against contacts 1.0 (headers 00000000000000bb)"));
	});

	Run("where only names decide: also an event, a record two apps give, and two changes to one view", []
	{
		const auto Form = []
		{
			auto Handle = Host::NewEnv();
			FEnv Env(Handle.get());
			return std::string(Base::GetView(Env["d.v"], 0, "form").Get("arch").AsStr()) + " " + std::string(Env.Ref("dv.v_one").Get("name").AsStr());
		};
		CHECK(Fresh({"dvx", "dvy"}));
		CHECK_EQ(Host::NameDecided(), (FStrings{"event d.v.ping: 'dvx' comes before 'dvy' only because of their names",
		                                        "record dv.v_one: 'dvx' comes before 'dvy' only because of their names, or which was installed or upgraded last",
		                                        "view dv.view_v_form: 'dvx' comes before 'dvy' only because their changes were made in that order (by their names, or which was installed first)"}));
		CHECK_EQ(Form(), std::string(R"(<form><field name="name"/><field name="y"/><field name="x"/></form> Y)"));
		CHECK(Fresh({"dvx", "dvz"})); // dvz names dvx in "after"
		CHECK(Host::NameDecided().empty());
		CHECK_EQ(Form(), std::string(R"(<form><field name="name"/><field name="z"/><field name="x"/></form> Z)"));
		// Installed one after the other, the view changes follow the order they were made in.
		CHECK(Fresh({"dvy"}));
		CHECK(Install({"dvx"}));
		const FStrings Spots = Host::NameDecided();
		CHECK(std::any_of(Spots.begin(), Spots.end(), [](const std::string& Spot)
		{ return Has(Spot, "view dv.view_v_form: 'dvy' comes before 'dvx'"); }));
		CHECK_EQ(Form(), std::string(R"(<form><field name="name"/><field name="x"/><field name="y"/></form> X)"));
	});

	Run("a switched-off app shows nothing: its changes to other apps' screens, its menus and its records are out of sight until it is back", [&]
	{
		const std::string Shop = Postgres.empty() ? std::string("memory:switchedoff") : FreshSchema(Postgres, "switchedoff");
		const auto Open = [&]
		{
			std::string Err;
			Host::Close(Err);
			Err.clear();
			const bool bOk = Host::Open(Shop, Err);
			if (!bOk)
			{
				std::cout << "    open: " << Err << "\n";
			}
			return bOk;
		};
		// The contact form, every menu, and how many order sequences a search finds.
		const auto Seen = []
		{
			auto Handle = Host::NewEnv();
			FEnv Env(Handle.get());
			std::string Text(Base::GetView(Env["res.partner"], 0, "form").Get("arch").AsStr());
			const FRecordset Menus = Base::Search(Env["ir.ui.menu"], FDomain().OrderBy("id"));
			for (uint32_t Index = 0; Index < Menus.Num(); ++Index)
			{
				Text += " menu:" + std::string(Menus[Index].Get("name").AsStr());
			}
			return Text + " sequences:" + std::to_string(Base::Search(Env["ir.sequence"], FDomain{{"code", ST_EQ, "sale.order"}}).Num());
		};
		CHECK(Open());
		CHECK(Install({"sale"}));
		const std::string On = Seen();
		CHECK(Has(On, "credit_limit") && Has(On, "menu:Orders") && Has(On, "menu:Sales") && Has(On, "sequences:1"));
		Shut();
		CHECK_EQ(Choose(Shop, "sale", "off"), std::string());
		CHECK(Open());
		const std::string Off = Seen();
		CHECK(!Has(Off, "credit_limit") && !Has(Off, "menu:Orders") && !Has(Off, "menu:Sales") && !Has(Off, "menu:Customers") && Has(Off, "sequences:0"));
		CHECK(Has(Off, "menu:Contacts")); // what the apps that run made stays
		Shut();
		CHECK_EQ(Choose(Shop, "sale", "on"), std::string());
		CHECK(Open());
		CHECK_EQ(Seen(), On); // the same records, back
		Shut();
	});
}

int main(int argc, char** argv)
{
	std::cout << std::unitbuf; // so a crash does not swallow what was printed before it
	std::string AppsDir = STRATA_APPS_DIR;
	const std::string Postgres = Core::EnvironmentValue("STRATA_TEST_POSTGRES"); // libpq connection settings
	for (int Index = 1; Index < argc; ++Index)
	{
		std::string Arg = argv[Index];
		if (Arg == "--apps" && Index + 1 < argc)
		{
			AppsDir = argv[++Index];
		}
	}
	std::cout << "apps compiled into the host\n";
	StaticTests();
	RelationTests();
	DeleteTests();
	ComputedTests();
	std::cout << "apps mounted from " << AppsDir << (Postgres.empty() ? " (records in memory)" : " (records in PostgreSQL)") << "\n";
	LibraryTests(AppsDir, Postgres);
	RemoteTests(Postgres);
	FieldTests(Postgres);
	ModelTests(Postgres);
	RelationColumnTests(Postgres);
	UserTests(Postgres);
	SudoTests(Postgres);
	EnforcementTests(Postgres);
	LoginTests(Postgres);
	DataTests(Postgres);
	ViewTests(Postgres);
	ClientPagesTest();
	CryptoTests();
	FuzzTests();
	DependencyTests(Postgres);
	if (!Postgres.empty())
	{
		PostgresTests(Postgres);
	}
	else
	{
		std::cout << "  skip PostgreSQL tests (set STRATA_TEST_POSTGRES to libpq connection settings to run them)\n";
	}
	std::cout << "\n"
			  << GChecks << " checks, " << GFailed << " failed\n";
	return GFailed ? 1 : 0;
}
