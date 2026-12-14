// Strata at work on records it already holds: what the code of an app costs, as opposed to
// what the database costs (bench/BigTable.cpp measures that). Method calls, a rule run for
// each record, filtered, sorted, totals, and a stored computed field following a change.
// bench/odoo/bench_ops.py does the same steps with Odoo.
//
//   strata_ops [records]          (default 100000)
//
// The connection comes from the environment variable STRATA_TEST_POSTGRES, as for
// strata_bigtable. The records go in a schema of their own, which is left behind for a look.
#include "Load.h"

#include <Core.h>
#include <Strata/Host.h>
#include <Strata/Model.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

using namespace Strata;

namespace OpsKeys
{
	inline TField<double> Debit{"debit"}; // the field the total is taken of
} // namespace OpsKeys

// An entry with a balance the framework keeps: the same model as bench/odoo/ops_entry.
struct FOpsEntry : TModel<FOpsEntry>
{
	static constexpr auto _name = "ops.entry";
	static constexpr auto _description = "Entry";

	FChar Name = Char("name").Required();
	FInteger Account = Integer("account");
	FFloat Debit = Float("debit");
	FFloat Credit = Float("credit");
	FFloat Balance = Float("balance").Compute("ops_compute_balance").Depends({"debit", "credit"}).Store();

	STRATA_METHOD("ops_compute_balance", ComputeBalance)
	void ComputeBalance_Implementation()
	{
		for (FOpsEntry& Entry : *this)
		{
			Entry.Balance = Entry.Debit - Entry.Credit;
		}
	}

	// A method only this app defines.
	STRATA_METHOD("ops_once", Once)
	int64_t Once_Implementation(int64_t Value)
	{
		return Value + 1;
	}

	// A method the two apps below extend.
	STRATA_METHOD("ops_bump", Bump)
	int64_t Bump_Implementation(int64_t Value)
	{
		return Value + 1;
	}

	// A rule about one record, from three of its fields.
	STRATA_METHOD("ops_weight", Weight)
	double Weight_Implementation()
	{
		return Debit - Credit + static_cast<double>(Account);
	}
};
struct FOpsEntryTwo : TModel<FOpsEntryTwo>
{
	static constexpr auto _inherit = "ops.entry";

	STRATA_METHOD("ops_bump", Bump)
	int64_t Bump_Implementation(FSuper Super, int64_t Value)
	{
		const int64_t Before = Super(Value);
		return Before + 1;
	}
};
struct FOpsEntryThree : TModel<FOpsEntryThree>
{
	static constexpr auto _inherit = "ops.entry";

	STRATA_METHOD("ops_bump", Bump)
	int64_t Bump_Implementation(FSuper Super, int64_t Value)
	{
		const int64_t Before = Super(Value);
		return Before + 1;
	}
};
STRATA_STATIC_APP(OpsOne, "ops1", "1.0", "")
{
	App.Register<FOpsEntry>();
}
STRATA_STATIC_APP(OpsTwo, "ops2", "1.0", "ops1")
{
	App.Register<FOpsEntryTwo>();
}
STRATA_STATIC_APP(OpsThree, "ops3", "1.0", "ops2")
{
	App.Register<FOpsEntryThree>();
}

static double Seconds()
{
	return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// The quickest of five runs of the body, in nanoseconds for each of its `Count` steps.
template <class F>
static double NsPer(uint64_t Count, F&& Body)
{
	double Best = 1e300;
	for (int Round = 0; Round < 5; ++Round)
	{
		const double Began = Seconds();
		Body();
		Best = std::min(Best, (Seconds() - Began) * 1e9 / static_cast<double>(Count));
	}
	return Best;
}

static void Report(const char* What, double Nanoseconds)
{
	std::printf("  %-66s %12.1f ns\n", What, Nanoseconds);
	std::fflush(stdout);
}

static volatile int64_t GSink;
static volatile double GFsink;

int main(int ArgCount, char** Args)
{
	const int64_t Rows = ArgCount > 1 ? std::strtoll(Args[1], nullptr, 10) : 100000;
	const std::string Settings = Core::EnvironmentValue("STRATA_TEST_POSTGRES");
	if (Settings.empty() || Rows < 1000)
	{
		std::printf("set STRATA_TEST_POSTGRES to libpq connection settings; records must be 1000 or more\n");
		return 2;
	}
	std::string ErrorText;
	const std::string Schema = "strata_ops_" + std::to_string(std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count());
	for (st_entry_fn Entry : {&OpsOne, &OpsTwo, &OpsThree})
	{
		if (!Host::RegisterStatic(Entry, ErrorText))
		{
			std::printf("could not start: %s\n", ErrorText.c_str());
			return 1;
		}
	}
	if (!Host::Open("postgres[" + Schema + "]:" + Settings, ErrorText) || !Host::Install({"ops3"}, ErrorText))
	{
		std::printf("could not start: %s\n", ErrorText.c_str());
		return 1;
	}
	std::printf("ops.entry with %lld records, in PostgreSQL (schema %s); each line is the quickest of five\n", static_cast<long long>(Rows), Schema.c_str());

	try
	{
		LoadInChunks("ops.entry", 0, Rows, [&](FEnv& Chunk, int64_t Number)
		{
			return Chunk.Vals({{"name", "ENT/" + std::to_string(Number)},
			                   {"account", Number % 500},
			                   {"debit", static_cast<double>((Number * 7919) % 1000) + 0.25},
			                   {"credit", static_cast<double>(Number % 300) + 0.75}});
		});

		auto Handle = Host::NewEnv();
		FEnv Env(Handle.get());
		FOpsEntry Entries = Cast<FOpsEntry>(Env["ops.entry"]);
		FOpsEntry Found = Entries.Search(FDomain().OrderBy("id"));
		const uint64_t CallCount = Found.Num();
		// Everything the steps below read is brought into memory first: they time the work, not the fetching.
		double Loaded = 0;
		for (FOpsEntry& Entry : Found)
		{
			Loaded += Entry.Debit + Entry.Credit + static_cast<double>(Entry.Account) + Entry.Balance;
		}

		FOpsEntry One = Cast<FOpsEntry>(Found[0]);
		const uint64_t Calls = 2'000'000;
		Report("call a method on a record", NsPer(Calls, [&]
		{
			int64_t Value = 0;
			for (uint64_t Index = 0; Index < Calls; ++Index)
			{
				Value = One.Once(Value);
			}
			GSink = Value;
		}));
		Report("call a method three apps define, each calling the one before", NsPer(Calls, [&]
		{
			int64_t Value = 0;
			for (uint64_t Index = 0; Index < Calls; ++Index)
			{
				Value = One.Bump(Value);
			}
			GSink = Value;
		}));
		Report("read one field of each record in a loop, per record", NsPer(CallCount, [&]
		{
			double Sum = 0;
			for (FOpsEntry& Entry : Found)
			{
				Sum += Entry.Debit;
			}
			GFsink = Sum;
		}));
		Report("run a rule on each record (a method reading 3 fields), per record", NsPer(CallCount, [&]
		{
			double Sum = 0;
			for (FOpsEntry& Entry : Found)
			{
				Sum += Entry.Weight();
			}
			GFsink = Sum;
		}));
		uint32_t Kept = 0;
		Report("filtered: keep the records a test says yes to, per record", NsPer(CallCount, [&]
		{
			Kept = Found.Filtered([](FOpsEntry& Entry)
			{ return Entry.Debit > 500.0; })
			           .Num();
		}));
		st_id First = 0;
		Report("sorted: put the records in the order of a field, per record", NsPer(CallCount, [&]
		{
			First = Found.Sorted([](FOpsEntry& Entry)
			{ return Entry.Debit.Get(); })[0]
			            .Id();
		}));
		double Total = 0;
		Report("total of one field over the records, per record", NsPer(CallCount, [&]
		{
			Total = Found.Sum(OpsKeys::Debit);
		}));

		// A change on every record in one call: the stored balance follows, and all of it is saved.
		double Began = Seconds();
		Found.Write({{"credit", 1.0}});
		Env.Commit();
		Report("one write to every record, computed field follows, saved; per record", (Seconds() - Began) * 1e9 / static_cast<double>(CallCount));

		// A different change for each record, in a loop: the balance follows each, and all of it is saved.
		const uint32_t Some = static_cast<uint32_t>(std::min<uint64_t>(20000, CallCount));
		FOpsEntry Part = Entries.Search(FDomain().OrderBy("id").Limit(Some));
		Began = Seconds();
		for (FOpsEntry& Entry : Part)
		{
			Entry.Debit = Entry.Debit + 1.0;
		}
		Env.Commit();
		Report("change each record in a loop, computed field follows, saved; per record", (Seconds() - Began) * 1e9 / static_cast<double>(Some));

		double Balance = 0;
		for (FOpsEntry& Entry : Entries.Search(FDomain().OrderBy("id")))
		{
			Balance += Entry.Balance;
		}
		std::printf("  loaded %.2f, kept %u, first %lld, total %.2f, balance after the changes %.2f\n", Loaded, Kept, static_cast<long long>(First), Total, Balance);
	}
	catch (const std::exception& Problem)
	{
		std::printf("stopped: %s\n", Problem.what());
		return 1;
	}
	Host::Close(ErrorText);
	return 0;
}
