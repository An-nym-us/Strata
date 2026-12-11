// Strata on a big table: how long the common things take when a model has
// millions of rows in PostgreSQL.
//
//   strata_bigtable [rows]          (default 1000000)
//
// The connection comes from the environment variable STRATA_TEST_POSTGRES
// (libpq settings, like "host=127.0.0.1 dbname=strata_test user=postgres").
// The rows go in a schema of their own, which is left behind for a look.
#include <Core.h>
#include <Strata/Host.h>
#include <Strata/Model.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#ifdef _WIN32
#	define NOMINMAX
#	include <windows.h>

#	include <psapi.h>
#endif

using namespace Strata;

// A journal entry line, more or less: the kind of table that gets big.
struct FBigEntry : TModel<FBigEntry>
{
	static constexpr auto _name = "big.entry";
	static constexpr auto _description = "Entry";

	FChar Name = Char("name").Required();
	FChar Journal = Char("journal").Index();
	FInteger Account = Integer("account").Index();
	FFloat Debit = Float("debit");
	FFloat Credit = Float("credit");
	FDate Day = Date("day").Index();
	FBoolean Reconciled = Boolean("reconciled");
};
STRATA_STATIC_APP(AppBig, "big", "1.0", "")
{
	App.Register<FBigEntry>();
}

static double Seconds()
{
	return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// The most memory the process has held so far, in megabytes.
static double PeakMemory()
{
#ifdef _WIN32
	PROCESS_MEMORY_COUNTERS Counters{};
	GetProcessMemoryInfo(GetCurrentProcess(), &Counters, sizeof(Counters));
	return static_cast<double>(Counters.PeakWorkingSetSize) / (1024.0 * 1024.0);
#else
	return 0;
#endif
}

static void Report(const char* What, double Took, double Rows)
{
	if (Rows > 0)
	{
		std::printf("  %-58s %9.2f s  %12.0f rows/s\n", What, Took, Rows / Took);
	}
	else
	{
		std::printf("  %-58s %9.2f ms\n", What, Took * 1000.0);
	}
	std::fflush(stdout);
}

int main(int ArgCount, char** Args)
{
	const int64_t Rows = ArgCount > 1 ? std::strtoll(Args[1], nullptr, 10) : 1000000;
	const std::string Settings = Core::EnvironmentValue("STRATA_TEST_POSTGRES");
	if (Settings.empty() || Rows < 1000)
	{
		std::printf("set STRATA_TEST_POSTGRES to libpq connection settings; rows must be 1000 or more\n");
		return 2;
	}
	std::string Err;
	const std::string Schema = "strata_big_" + std::to_string(std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count());
	if (!Host::RegisterStatic(&AppBig, Err) || !Host::Open("postgres[" + Schema + "]:" + Settings, Err) || !Host::Install({"big"}, Err))
	{
		std::printf("could not start: %s\n", Err.c_str());
		return 1;
	}
	std::printf("big.entry with %lld rows, in PostgreSQL (schema %s)\n", static_cast<long long>(Rows), Schema.c_str());

	try
	{
		auto Handle = Host::NewEnv();
		FEnv Env(Handle.get());
		FBigEntry Entries = Cast<FBigEntry>(Env["big.entry"]);
		const FDateValue Start = FDateValue::Of(2020, 1, 1);
		static const char* Journals[] = {"SALE", "PURCH", "BANK", "CASH", "MISC", "PAY", "TAX", "STOCK"};
		const auto ValuesOf = [&](int64_t Index)
		{
			return Env.Vals({{"name", "ENT/" + std::to_string(Index)},
			                 {"journal", Journals[Index % 8]},
			                 {"account", Index % 500},
			                 {"debit", Index % 2 ? static_cast<double>(Index % 1000) + 0.25 : 0.0},
			                 {"credit", Index % 2 ? 0.0 : static_cast<double>(Index % 1000) + 0.75},
			                 {"day", FValue(Start + (Index % 2000))}});
		};

		// One create after another, for comparison.
		const int64_t Singles = std::min<int64_t>(20000, Rows / 10);
		double Began = Seconds();
		for (int64_t Index = 0; Index < Singles; ++Index)
		{
			Base::Create(Entries, ValuesOf(Index));
		}
		Env.Commit();
		Report("create, one at a time", Seconds() - Began, static_cast<double>(Singles));

		// Many at once, 10,000 to a call. Each call has an environment and a transaction of
		// its own: an environment keeps what it has made until it goes away.
		Began = Seconds();
		for (int64_t Done = Singles; Done < Rows;)
		{
			const int64_t Count = std::min<int64_t>(10000, Rows - Done);
			auto ChunkHandle = Host::NewEnv();
			FEnv Chunk(ChunkHandle.get());
			std::vector<FVals> Many;
			Many.reserve(static_cast<size_t>(Count));
			for (int64_t Index = 0; Index < Count; ++Index)
			{
				const int64_t Number = Done + Index;
				Many.push_back(Chunk.Vals({{"name", "ENT/" + std::to_string(Number)},
				                           {"journal", Journals[Number % 8]},
				                           {"account", Number % 500},
				                           {"debit", Number % 2 ? static_cast<double>(Number % 1000) + 0.25 : 0.0},
				                           {"credit", Number % 2 ? 0.0 : static_cast<double>(Number % 1000) + 0.75},
				                           {"day", FValue(Start + (Number % 2000))}}));
			}
			Cast<FBigEntry>(Chunk["big.entry"]).CreateMany(Many);
			Chunk.Commit();
			Done += Count;
		}
		Report("create, 10,000 to a call (CreateMany)", Seconds() - Began, static_cast<double>(Rows - Singles));
		const double AfterLoad = PeakMemory();

		Began = Seconds();
		const int64_t All = Entries.SearchCount(FDomain());
		Report("count every row", Seconds() - Began, 0);
		Began = Seconds();
		const int64_t InJournal = Entries.SearchCount(FDomain{{"journal", ST_EQ, "BANK"}, {"day", ST_GE, "2023-01-01"}});
		Report("count rows of one journal since a day (indexed)", Seconds() - Began, 0);
		Began = Seconds();
		FBigEntry Page = Entries.Search(FDomain{{"account", ST_EQ, 42}}.OrderBy("id", true).Limit(80));
		double PageSum = 0;
		for (FBigEntry& Entry : Page)
		{
			PageSum += Entry.Debit + Entry.Credit;
		}
		Report("a page of 80 rows of one account, newest first, read", Seconds() - Began, 0);
		Began = Seconds();
		FBigEntry One = Entries.Search(FDomain{{"name", ST_EQ, "ENT/" + std::to_string(Rows / 2)}});
		Report("find one row by its name (not indexed)", Seconds() - Began, 0);

		Began = Seconds();
		auto PerJournal = Entries.ReadGroup(FDomain(), {"journal"}, {"debit:sum", "credit:sum", "__count"});
		Report("totals per journal over every row (ReadGroup)", Seconds() - Began, 0);
		Began = Seconds();
		auto PerMonth = Entries.ReadGroup(FDomain{{"journal", ST_EQ, "SALE"}}, {"day:month"}, {"credit:sum"});
		Report("one journal's total per month (ReadGroup)", Seconds() - Began, 0);

		// Every row, read in a loop, a batch at a time.
		Env.Commit();
		Began = Seconds();
		double Balance = 0;
		int64_t Walked = 0;
		Entries.ForEachBatch(FDomain(), 50000, [&](FBigEntry& Batch)
		{
			for (FBigEntry& Entry : Batch)
			{
				Balance += Entry.Debit - Entry.Credit;
			}
			Walked += Batch.Num();
		});
		Report("read two fields of every row in a loop (ForEachBatch)", Seconds() - Began, static_cast<double>(Walked));
		const double AfterWalk = PeakMemory();

		// A change to a tenth of the table, as one statement.
		Began = Seconds();
		FBigEntry Bank = Entries.Search(FDomain{{"journal", ST_EQ, "BANK"}});
		const int64_t Changed = Bank.Num();
		Bank.Write({{"reconciled", true}});
		Env.Commit();
		Report("search and set one field on an eighth of the rows", Seconds() - Began, static_cast<double>(Changed));

		// The same kind of change, row by row with a different value each, in batches.
		Began = Seconds();
		int64_t Touched = 0;
		Entries.ForEachBatch(FDomain{{"journal", ST_EQ, "CASH"}}, 20000, [&](FBigEntry& Batch)
		{
			for (FBigEntry& Entry : Batch)
			{
				Entry.Credit = Entry.Credit + 1.0;
			}
			Touched += Batch.Num();
		});
		Env.Commit();
		Report("change one field row by row on an eighth of the rows", Seconds() - Began, static_cast<double>(Touched));

		Began = Seconds();
		int64_t Removed = 0;
		Entries.ForEachBatch(FDomain{{"journal", ST_EQ, "MISC"}}, 50000, [&](FBigEntry& Batch)
		{
			Removed += Batch.Num();
			Batch.Unlink();
		});
		Env.Commit();
		Report("delete an eighth of the rows, 50,000 at a time", Seconds() - Began, static_cast<double>(Removed));

		std::printf("  rows %lld, in BANK since 2023: %lld, page %u rows (%.2f), by name %u, journals %zu, months %zu, balance %.2f\n", static_cast<long long>(All),
		            static_cast<long long>(InJournal), Page.Num(), PageSum, One.Num(), PerJournal.size(), PerMonth.size(), Balance);
		std::printf("  most memory held: %.0f MB after loading, %.0f MB after reading every row\n", AfterLoad, AfterWalk);
	}
	catch (const std::exception& Problem)
	{
		std::printf("stopped: %s\n", Problem.what());
		return 1;
	}
	Host::Close(Err);
	return 0;
}
