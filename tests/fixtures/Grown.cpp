// An app at several versions (FIXTURE_STEP). Each step has what the one before has, and:
//   1 (1.0)  a typed-in note, a service, a rule on names, a rule on another app's table
//   2 (1.1)  the word under another name, a field filled by a step, stored fields worked out from the name, a field with a default, another rule on names
//   3 (1.2)  the note is worked out from now on, the title from the size as well; a step that fails
//   4 (1.3)  the same with a step that keeps the old notes, and none that fails
//   5 (1.4)  a method that gives something else than it did
// From step 3 on a text is worded differently, and translated as such. Every step counts how
// often it was installed, and from step 4 on declares its steps as 1.3, 1.1, 1.2, each relying on the one before.
#include <Strata/BaseModels.h>

using namespace Strata;

#if FIXTURE_STEP >= 5
using FAnswer = bool;
#else
using FAnswer = int64_t;
#endif
static TMethod<FAnswer()> Step{"t_step"}; // which version answers
#if FIXTURE_STEP >= 5
static TMethod<int64_t()> Fresh{"t_fresh"}; // new in the version that is refused
#endif
static TMethod<int64_t()> Served{"t_served"}; // which version's service answers
static TMethod<void()> ComputeLoud{"_compute_loud"}, ComputeNote{"_compute_note"}, ComputeTitle{"_compute_title"};

// The name this version's check refuses.
#if FIXTURE_STEP == 1
static constexpr const char* Refused = "first";
#else
static constexpr const char* Refused = "second";
#endif

// Kept for the whole database: the version that made it.
struct FGrownService
{
	int64_t MadeBy = FIXTURE_STEP;
};

void StrataAppFiles(Strata::FApp&);
void StrataAppFiles(Strata::FApp&)
{
}
STRATA_APP()
{
	App.Service<FGrownService>("grown.service");
#if FIXTURE_STEP < 3
	App.Texts("fr", "msgctxt \"Grown,Thing\"\nmsgid \"Grown thing\"\nmsgstr \"Chose grandie\"\n");
#else
	App.Texts("fr", "msgctxt \"Grown,Thing\"\nmsgid \"A thing that grew\"\nmsgstr \"Une chose qui a grandi\"\n");
#endif
#if FIXTURE_STEP == 1
	App.Model("grown.first").Field("first", Char()).Field("rest", Integer());
#else // its first field under another name, and one that was never called what it says
	App.Model("grown.first").Field("one", Char().Default("nothing").RenamedFrom({"first"})).Field("rest", Integer());
#endif
#if FIXTURE_STEP >= 5
	App.Extend("grown.first").Method(Fresh, [](TCall<int64_t()>&)
	{ return int64_t(1); });
#endif
	App.Model("grown.thing")
		.Field("name", Char())
		.Check("named", FDomain{{"name", ST_NE, Refused}}, "That name is not allowed in this version")
		.Method(Step, [](TCall<FAnswer()>&)
	{ return static_cast<FAnswer>(FIXTURE_STEP); })
		.Method(Served, [](TCall<int64_t()>& Self)
	{ return Self.Env().Service<FGrownService>("grown.service").MadeBy; });
	App.Model("grown.heir").Delegate("grown.thing", "thing_id").Field("thing_id", Many2one("grown.thing").Required().OnDelete(Cascade));
	App.OnInstall([](FEnv Env)
	{
		const FRecordset Kept = Base::Search(Env["ir.config_parameter"], FDomain{{"key", ST_EQ, "grown.installed"}});
		if (Kept.IsEmpty())
		{
			Base::Create(Env["ir.config_parameter"], Env.Vals({{"key", "grown.installed"}, {"value", "1"}}));
		}
		else
		{
			Base::Write(Kept, Env.Vals({{"value", std::string(Kept.Get("value").AsStr()) + "+1"}}));
		}
	});
#if FIXTURE_STEP >= 4
	App.Extend("grown.thing").Field("kept", Char());
	App.Migrate("1.3", [](FEnv Env)
	{
		for (const FRecordset One : Base::Search(Env["grown.thing"], FDomain()))
		{
			Base::Write(One, Env.Vals({{"kept", One.Get("kept").AsStr() == "second" ? One.Get("note") : FValue("before its turn")}}));
		}
	});
#endif
	App.Extend("res.partner").Field("grown", Char()).Check("not_grown_out", FDomain{{"name", ST_NE, "Grown out"}}, "Not that name while grown is installed");
#if FIXTURE_STEP >= 2
	App.Extend("grown.thing").Field("size", Integer()).Field("loud", Char().Compute(ComputeLoud).Depends({"name"}).Stored()).Method(ComputeLoud, [](TCall<void()>& Self)
	{
		for (const FRecordset One : Self)
		{
			One.Set("loud", std::string(One.Get("name").AsStr()) + "!");
		}
	});
	App.Extend("grown.thing").Field("pieces", Integer().Default(5)).Field("mood", Char().Default("calm").RenamedFrom({"temper"}));
#	if FIXTURE_STEP == 2
	App.Extend("grown.thing").Field("title", Char().Compute(ComputeTitle).Depends({"name"}).Stored());
#	else
	App.Extend("grown.thing").Field("title", Char().Compute(ComputeTitle).Depends({"name", "size"}).Stored());
#	endif
	App.Extend("grown.thing").Method(ComputeTitle, [](TCall<void()>& Self)
	{
		for (const FRecordset One : Self)
		{
			std::string Title(One.Get("name").AsStr());
#	if FIXTURE_STEP != 2
			Title += " of " + std::to_string(One.Get("size").AsInt());
#	endif
			One.Set("title", Title);
		}
	});
	App.Migrate("1.1", [](FEnv Env)
	{ Base::Write(Base::Search(Env["grown.thing"], FDomain()), Env.Vals({{"size", 7}})); });
#endif
#if FIXTURE_STEP == 1
	App.Extend("grown.thing").Field("word", Char());
#else // called "phrase" in between, in a version nobody here had
	App.Extend("grown.thing").Field("saying", Char().Default("nothing").RenamedFrom({"phrase", "word"}));
#endif
#if FIXTURE_STEP < 3
	App.Extend("grown.thing").Field("note", Char());
#else
	App.Extend("grown.thing").Field("note", Char().Compute(ComputeNote).Depends({"name"}).Stored()).Method(ComputeNote, [](TCall<void()>& Self)
	{
		for (const FRecordset One : Self)
		{
			One.Set("note", "worked out");
		}
	});
#endif
#if FIXTURE_STEP == 3
	App.Migrate("1.2", [](FEnv)
	{ throw FError("this step fails on purpose"); });
#elif FIXTURE_STEP >= 4
	App.Migrate("1.2", [](FEnv Env)
	{
		for (const FRecordset One : Base::Search(Env["grown.thing"], FDomain()))
		{
			Base::Write(One, Env.Vals({{"kept", One.Get("size").AsInt() == 7 ? "second" : "too early"}}));
		}
	});
#endif
}
