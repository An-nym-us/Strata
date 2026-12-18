// Strata on a big table: how long the common things take when a model has
// millions of rows in PostgreSQL.
//
//   strata_bigtable [rows]          (default 1000000)
//
// The connection comes from the environment variable STRATA_TEST_POSTGRES
// (libpq settings, like "host=127.0.0.1 dbname=strata_test user=postgres").
// The rows go in a schema of their own, which is left behind for a look.
#include "Load.h"
#include "Timing.h"

#include <basics/Text.h>
#include <records/Environment.h>
#include <Strata/Host.h>
#include <Strata/Model.h>

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>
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
	App.Data("security/ir.model.access.csv", "id,name,model_id:id,group_id:id,perm_read,perm_write,perm_create,perm_unlink\n"
	                                         "big_entry_user,entries,model_big_entry,base.group_user,1,1,1,1\n");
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

// What the steps found, for the lines at the end: two runs on as many rows find the same.
struct FFindings
{
	int64_t All = 0, InJournal = 0;
	uint32_t PageRows = 0, ByName = 0;
	double PageSum = 0, Balance = 0;
	size_t Journals = 0, Months = 0;
	double AfterLoad = 0, AfterWalk = 0; // the most memory held by then
};

static FVals ValuesOf(FEnv& Env, int64_t Number)
{
	static const char* Journals[] = {"SALE", "PURCH", "BANK", "CASH", "MISC", "PAY", "TAX", "STOCK"};
	static const FDateValue Start = FDateValue::Of(2020, 1, 1);
	return Env.Vals({{"name", "ENT/" + std::to_string(Number)},
	                 {"journal", Journals[Number % 8]},
	                 {"account", Number % 500},
	                 {"debit", Number % 2 != 0 ? static_cast<double>(Number % 1000) + 0.25 : 0.0},
	                 {"credit", Number % 2 != 0 ? 0.0 : static_cast<double>(Number % 1000) + 0.75},
	                 {"day", FValue(Start + (Number % 2000))}});
}

static void LoadRows(FEnv& Env, FBigEntry& Entries, int64_t Rows)
{
	// One create after another, for comparison.
	const int64_t Singles = std::min<int64_t>(20000, Rows / 10);
	double Began = Seconds();
	for (int64_t Index = 0; Index < Singles; ++Index)
	{
		Base::Create(Entries, ValuesOf(Env, Index));
	}
	Env.Commit();
	Report("create, one at a time", Seconds() - Began, static_cast<double>(Singles));

	// Many at once, 10,000 to a call. Each call has an environment and a transaction of
	// its own: an environment keeps what it has made until it goes away.
	Began = Seconds();
	LoadInChunks("big.entry", Singles, Rows, ValuesOf);
	Report("create, 10,000 to a call (CreateMany)", Seconds() - Began, static_cast<double>(Rows - Singles));
}

// Counts rows, reads a page of them, and finds one.
static void FindRows(FBigEntry& Entries, int64_t Rows, FFindings& Found)
{
	double Began = Seconds();
	Found.All = Entries.SearchCount(FDomain());
	Report("count every row", Seconds() - Began, 0);
	Began = Seconds();
	Found.InJournal = Entries.SearchCount(FDomain{{"journal", ST_EQ, "BANK"}, {"day", ST_GE, "2023-01-01"}});
	Report("count rows of one journal since a day (indexed)", Seconds() - Began, 0);
	Began = Seconds();
	FBigEntry Page = Entries.Search(FDomain{{"account", ST_EQ, 42}}.OrderBy("id", true).Limit(80));
	for (FBigEntry& Entry : Page)
	{
		Found.PageSum += Entry.Debit + Entry.Credit;
	}
	Report("a page of 80 rows of one account, newest first, read", Seconds() - Began, 0);
	Began = Seconds();
	const FBigEntry One = Entries.Search(FDomain{{"name", ST_EQ, "ENT/" + std::to_string(Rows / 2)}});
	Report("find one row by its name (not indexed)", Seconds() - Began, 0);
	Found.PageRows = Page.Num();
	Found.ByName = One.Num();
}

static void AddUpRows(FBigEntry& Entries, FFindings& Found)
{
	double Began = Seconds();
	auto PerJournal = Entries.ReadGroup(FDomain(), {"journal"}, {"debit:sum", "credit:sum", "__count"});
	Report("totals per journal over every row (ReadGroup)", Seconds() - Began, 0);
	Began = Seconds();
	auto PerMonth = Entries.ReadGroup(FDomain{{"journal", ST_EQ, "SALE"}}, {"day:month"}, {"credit:sum"});
	Report("one journal's total per month (ReadGroup)", Seconds() - Began, 0);
	Found.Journals = PerJournal.size();
	Found.Months = PerMonth.size();
}

// Reads every row in a loop, a batch at a time.
static void WalkRows(FBigEntry& Entries, FFindings& Found)
{
	const double Began = Seconds();
	int64_t Walked = 0;
	Entries.ForEachBatch(FDomain(), 50000, [&](FBigEntry& Batch)
	{
		for (FBigEntry& Entry : Batch)
		{
			Found.Balance += Entry.Debit - Entry.Credit;
		}
		Walked += Batch.Num();
	});
	Report("read two fields of every row in a loop (ForEachBatch)", Seconds() - Began, static_cast<double>(Walked));
}

static void ChangeRows(FEnv& Env, FBigEntry& Entries)
{
	// A change to a tenth of the table, as one statement.
	double Began = Seconds();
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
}

static void DeleteRows(FEnv& Env, FBigEntry& Entries)
{
	const double Began = Seconds();
	int64_t Removed = 0;
	Entries.ForEachBatch(FDomain{{"journal", ST_EQ, "MISC"}}, 50000, [&](FBigEntry& Batch)
	{
		Removed += Batch.Num();
		Batch.Unlink();
	});
	Env.Commit();
	Report("delete an eighth of the rows, 50,000 at a time", Seconds() - Began, static_cast<double>(Removed));
}

// What another user does while the rows go: makes an entry, changes it, counts them all and reads the newest, over and over.
struct FOtherWork
{
	int Rounds = 0;
	double Longest = 0, Altogether = 0; // seconds a round took
	int64_t Wrong = 0;                  // rounds that met a row on its way out
};

static void WorkOn(st_id User, const std::atomic<bool>& bOver, FOtherWork& Work)
{
	while (!bOver)
	{
		const double Began = Seconds();
		const Host::FEnvPtr Handle = Host::NewEnvAs(User);
		FEnv Env(Handle.get());
		const FBigEntry Entries = Cast<FBigEntry>(Env["big.entry"]);
		const FRecordset Made = Base::Create(Entries, Env.Vals({{"name", "NEW"}, {"journal", "NEW"}}));
		Base::Write(Made, Env.Vals({{"debit", 1.0}}));
		Env.Commit();
		++Work.Rounds;
		Work.Wrong += Base::SearchCount(Entries, FDomain()) != Work.Rounds ? 1 : 0;
		Work.Wrong += Base::Search(Entries, FDomain().OrderBy("id", true).Limit(1)).Id() != Made.Id() ? 1 : 0;
		const double Took = Seconds() - Began;
		Work.Longest = std::max(Work.Longest, Took);
		Work.Altogether += Took;
	}
}

// Every row that is left, deleted by a person: gone at once, and removed in the background while another one works.
static void DeleteInBackground(st_id User)
{
	double Began = Seconds();
	int64_t Removed = 0;
	{
		const Host::FEnvPtr Handle = Host::NewEnvAs(User);
		FEnv Env(Handle.get());
		const FRecordset All = Base::Search(Env["big.entry"], FDomain());
		Removed = All.Num();
		Base::Unlink(All);
		Env.Commit();
	}
	Report("delete all that is left as a user: marked, gone for all", Seconds() - Began, static_cast<double>(Removed));
	std::atomic<bool> bOver{false};
	FOtherWork Other;
	std::thread Worker([&]
	{
		try
		{
			WorkOn(User, bOver, Other);
		}
		catch (const std::exception& Problem)
		{
			std::printf("the other user was stopped: %s\n", Problem.what());
		}
	});
	Began = Seconds();
	std::string Problems;
	Host::RunDueJobs(Problems);
	const double Took = Seconds() - Began;
	bOver = true;
	Worker.join();
	Report("their removal by the job, while another user works", Took, static_cast<double>(Removed));
	std::printf("  the other user: %d rounds of work, %.0f ms each, %.0f ms the longest, %lld that met a row on its way out%s%s\n", Other.Rounds,
	            Other.Altogether * 1000.0 / std::max(1, Other.Rounds), Other.Longest * 1000.0, static_cast<long long>(Other.Wrong), Problems.empty() ? "" : "; the job: ", Problems.c_str());
}

static void Measure(int64_t Rows)
{
	auto Handle = Host::NewEnv();
	FEnv Env(Handle.get());
	FBigEntry Entries = Cast<FBigEntry>(Env["big.entry"]);
	FFindings Found;
	LoadRows(Env, Entries, Rows);
	Found.AfterLoad = PeakMemory();
	FindRows(Entries, Rows, Found);
	AddUpRows(Entries, Found);
	Env.Commit();
	WalkRows(Entries, Found);
	Found.AfterWalk = PeakMemory();
	ChangeRows(Env, Entries);
	DeleteRows(Env, Entries);
	DeleteInBackground(Env.Ref("base.user_admin").Id());
	std::printf("  rows %lld, in BANK since 2023: %lld, page %u rows (%.2f), by name %u, journals %zu, months %zu, balance %.2f\n", static_cast<long long>(Found.All),
	            static_cast<long long>(Found.InJournal), Found.PageRows, Found.PageSum, Found.ByName, Found.Journals, Found.Months, Found.Balance);
	std::printf("  most memory held: %.0f MB after loading, %.0f MB after reading every row\n", Found.AfterLoad, Found.AfterWalk);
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
	const std::string Schema = SchemaOfThisRun("strata_big_");
	if (!OpenWithApps(Settings, Schema, {&AppBig}, "big"))
	{
		return 1;
	}
	std::printf("big.entry with %lld rows, in PostgreSQL (schema %s)\n", static_cast<long long>(Rows), Schema.c_str());
	try
	{
		Measure(Rows);
	}
	catch (const std::exception& Problem)
	{
		std::printf("stopped: %s\n", Problem.what());
		return 1;
	}
	std::string ErrorText;
	Host::Close(ErrorText);
	return 0;
}
