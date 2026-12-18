// The tests' own program: lists the tests, runs one of them or all, and says how many checks held.
#include "Harness.h"
#include "basics/ChildProcess.h"
#include "databases/DatabaseServers.h"

#include <memory>
#include <stdexcept>

using namespace Strata;

#include <libpq-fe.h>
#ifdef _WIN32
#	define WIN32_LEAN_AND_MEAN
#	define NOMINMAX
#	include <windows.h>
#else
#	include <ctime>
#endif

static int GNext = 0, GOnly = -1; // the number of the next test; the one test to run (-1: all of them)
static bool GList = false;        // only say the tests' names

// The areas by name: static objects of several files are made in no set order, names keep one.
struct FAreaTests
{
	std::vector<st_entry_fn> Apps;
	void (*Tests)() = nullptr;
};
static std::map<std::string, FAreaTests>& Areas()
{
	static std::map<std::string, FAreaTests> All;
	return All;
}
FArea::FArea(const char* Name, std::vector<st_entry_fn> Apps, void (*Tests)())
{
	if (!Areas().emplace(Name, FAreaTests{std::move(Apps), Tests}).second)
	{ // a second of the same name would take the first one's place, and its tests would never run
		std::fprintf(stderr, "two test areas are called \"%s\"\n", Name);
		std::abort();
	}
}
// Compares `Now` with tests/snapshots/<Name>.txt, line by line; with STRATA_ACCEPT set, writes it there.
void CompareSnapshot(const char* Name, const std::string& Now)
{
	const std::filesystem::path File = std::filesystem::path(STRATA_SOURCE_DIR) / "tests" / "snapshots" / (std::string(Name) + ".txt");
	const auto LinesOf = [](std::istream& In)
	{
		std::set<std::string> Out;
		for (std::string Line; std::getline(In, Line);)
		{
			Line.erase(std::remove(Line.begin(), Line.end(), '\r'), Line.end());
			Out.insert(Line);
		}
		return Out;
	};
	std::istringstream Text(Now);
	const std::set<std::string> Is = LinesOf(Text);
	CHECK(Is.size() > 50); // an empty picture agrees with an empty file
	if (!Core::EnvironmentValue("STRATA_ACCEPT").empty())
	{
		std::filesystem::create_directories(File.parent_path());
		std::ofstream(File, std::ios::binary) << Now;
		return;
	}
	std::ifstream Kept(File);
	const std::set<std::string> Was = LinesOf(Kept);
	for (const std::string& Line : Was)
	{
		if (!Is.count(Line))
		{
			Fail(Name, 0, "no longer so: " + Line);
		}
	}
	for (const std::string& Line : Is)
	{
		if (!Was.count(Line))
		{
			Fail(Name, 0, "new: " + Line);
		}
	}
}

double Worked()
{
#ifdef _WIN32
	FILETIME Made{}, Ended{}, Kernel{}, User{};
	GetThreadTimes(GetCurrentThread(), &Made, &Ended, &Kernel, &User);
	return static_cast<double>((static_cast<uint64_t>(User.dwHighDateTime) << 32) | User.dwLowDateTime) / 1e7;
#else
	timespec Time{};
	clock_gettime(CLOCK_THREAD_CPUTIME_ID, &Time);
	return static_cast<double>(Time.tv_sec) + static_cast<double>(Time.tv_nsec) / 1e9;
#endif
}
void Skip(const char* Why)
{
	std::cout << "  skip " << GTest << ": " << Why << "\n";
}

void Run(const char* Name, const std::function<void()>& Body)
{
	const int Number = GNext++;
	if (GList)
	{
		std::cout << Name << "\n";
		return;
	}
	if (GOnly >= 0 && GOnly != Number)
	{
		return;
	}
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

// The schemas this process made, dropped when it ends: a test leaves nothing in the database.
static std::vector<std::string>& Schemas()
{
	static std::vector<std::string> All;
	return All;
}
// What the schemas of one run begin with: who starts this program may name the run (STRATA_TEST_RUN), to clean up after it.
static std::string SchemasOf(const std::string& RunName)
{
	return "strata_test_" + RunName + "_";
}
// Any number of tests work in the database at once, and --tidy only while none does: the tables of tables it writes anew are
// what they all use, and each would wait for the other (three tests that could not set up their database, 2026-12-17).
constexpr const char* WithOthers = "SELECT pg_advisory_lock_shared(325)";
constexpr const char* AloneOrNot = "SELECT pg_try_advisory_lock(325)::int";

// Says in the database that a test works there, for as long as this program runs.
static void WorkInDatabase()
{
	static const std::unique_ptr<PGconn, decltype(&PQfinish)> Connection = []
	{
		std::unique_ptr<PGconn, decltype(&PQfinish)> Out(PQconnectdb(GPostgres.c_str()), &PQfinish);
		PQclear(PQexec(Out.get(), WithOthers));
		return Out;
	}();
}

std::string FreshSchema(const char* Name)
{
	WorkInDatabase();
	static const std::string Given = Core::EnvironmentValue("STRATA_TEST_RUN");
	static const std::string Stamp = std::to_string(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::system_clock::now().time_since_epoch()).count());
	// A schema's name has 56 bytes at the most, and how many the run and the count take differs: the test's own word gives way.
	Schemas().push_back((SchemasOf(Given.empty() ? Stamp : Given) + std::to_string(GNext) + "_" + std::to_string(Schemas().size()) + "_" + Name).substr(0, 56));
	return "postgres[" + Schemas().back() + "]:" + GPostgres;
}
// A schema's name as PostgreSQL itself quotes it: a run's name comes from outside (STRATA_TEST_RUN), and names read back from the
// database may hold anything.
static std::string QuotedSchema(PGconn* Connection, const std::string& Schema)
{
	char* const Quoted = PQescapeIdentifier(Connection, Schema.c_str(), Schema.size());
	if (!Quoted)
	{
		throw std::runtime_error("the schema name '" + Schema + "' could not be quoted: " + PQerrorMessage(Connection));
	}
	std::string Out(Quoted);
	PQfreemem(Quoted);
	return Out;
}

static void DropSchemas()
{
	std::string ErrorText;
	Host::Close(ErrorText); // its connections would hold the tables
	if (Schemas().empty())
	{
		return;
	}
	PGconn* Connection = PQconnectdb(GPostgres.c_str());
	PQclear(PQexec(Connection, "SET client_min_messages = error"));
	for (const std::string& Schema : Schemas())
	{
		PQclear(PQexec(Connection, ("DROP SCHEMA IF EXISTS " + QuotedSchema(Connection, Schema) + " CASCADE").c_str()));
	}
	PQfinish(Connection);
}

// Takes up for dropping what a run that was cut off left in the database (--clean): it had no time to do so itself.
static void FindSchemasOf(const std::string& RunName)
{
	const std::string Beginning = SchemasOf(RunName);
	const char* Values[] = {Beginning.c_str()};
	PGconn* Connection = PQconnectdb(GPostgres.c_str());
	PGresult* Found = PQexecParams(Connection, "SELECT nspname FROM pg_namespace WHERE starts_with(nspname, $1)", 1, nullptr, Values, nullptr, nullptr, 0);
	for (int Row = 0; Row < PQntuples(Found); ++Row)
	{
		Schemas().push_back(PQgetvalue(Found, Row, 0));
	}
	PQclear(Found);
	PQfinish(Connection);
}

// PostgreSQL's own tables of tables and columns, which every test's schema adds to and takes from. Their files keep the room
// the dropped schemas had: past a few hundred megabytes every CREATE TABLE took seconds and tests ran past their limit (325).
// They are written anew (--tidy), once before a run, and only when they have grown: it locks them for a moment.
static void TidyCatalog()
{
	if (GPostgres.empty())
	{
		return;
	}
	PGconn* Connection = PQconnectdb(GPostgres.c_str());
	PGresult* Size = PQexec(Connection, "SELECT pg_total_relation_size('pg_catalog.pg_attribute')");
	const bool bGrown = PQresultStatus(Size) == PGRES_TUPLES_OK && PQntuples(Size) == 1 && std::stoll(PQgetvalue(Size, 0, 0)) > 256LL * 1024 * 1024;
	PQclear(Size);
	PGresult* Turn = PQexec(Connection, AloneOrNot);
	const bool bAlone = PQntuples(Turn) == 1 && PQgetvalue(Turn, 0, 0)[0] == '1';
	PQclear(Turn);
	for (const char* Table : {"pg_attribute", "pg_depend", "pg_class", "pg_constraint", "pg_index", "pg_trigger", "pg_type", "pg_attrdef", "pg_sequence"})
	{
		if (bGrown && bAlone) // a user that may not do so is told no, and the tests run as they would have
		{
			PQclear(PQexec(Connection, ("VACUUM FULL pg_catalog." + std::string(Table)).c_str()));
		}
	}
	PQfinish(Connection);
}

void DropConnections(const std::string& Storage)
{
	const size_t From = Storage.find('['), To = Storage.find(']');
	if (Storage.rfind("postgres[", 0) != 0 || To == std::string::npos)
	{
		return;
	}
	const std::string Named = "strata:" + Storage.substr(From + 1, To - From - 1);
	const char* Values[] = {Named.c_str()};
	PGconn* Connection = PQconnectdb(GPostgres.c_str());
	PQclear(PQexecParams(Connection, "SELECT pg_terminate_backend(pid) FROM pg_stat_activity WHERE application_name = $1", 1, nullptr, Values, nullptr, nullptr, 0));
	for (int Tries = 0; Tries < 200; ++Tries) // they end a moment after they are told to
	{
		PGresult* Left = PQexecParams(Connection, "SELECT 1 FROM pg_stat_activity WHERE application_name = $1", 1, nullptr, Values, nullptr, nullptr, 0);
		const int Count = PQntuples(Left);
		PQclear(Left);
		if (!Count)
		{
			break;
		}
		std::this_thread::sleep_for(std::chrono::milliseconds(10));
	}
	PQfinish(Connection);
}

bool SomeoneWaitsForALock(const std::string& Storage)
{
	const size_t From = Storage.find('['), To = Storage.find(']');
	if (Storage.rfind("postgres[", 0) != 0 || To == std::string::npos)
	{
		return false;
	}
	const std::string Named = "strata:" + Storage.substr(From + 1, To - From - 1);
	const char* Values[] = {Named.c_str()};
	PGconn* Connection = PQconnectdb(GPostgres.c_str());
	PGresult* Waiting = PQexecParams(Connection, "SELECT 1 FROM pg_stat_activity WHERE application_name = $1 AND wait_event_type = 'Lock'", 1, nullptr, Values, nullptr, nullptr, 0);
	const bool bWaits = PQntuples(Waiting) > 0;
	PQclear(Waiting);
	PQfinish(Connection);
	return bWaits;
}

// What PostgreSQL itself says of a table, one text a line, in storage written the way FreshSchema writes it; empty
// for any other storage. `Question` has the schema as $1 and the table as $2.
static FStrings AskOfTable(const std::string& Storage, const std::string& Table, const char* Question)
{
	FStrings Out;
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
		PGresult* Result = PQexecParams(Connection, Question, 2, nullptr, Params, nullptr, nullptr, 0);
		for (int Row = 0; PQresultStatus(Result) == PGRES_TUPLES_OK && Row < PQntuples(Result); ++Row)
		{
			Out.emplace_back(PQgetvalue(Result, Row, 0));
		}
		PQclear(Result);
	}
	PQfinish(Connection);
	return Out;
}

// The columns a table really has, by name: the table, not what Strata says of it.
FStrings StoredColumns(const std::string& Storage, const std::string& Table)
{
	return AskOfTable(Storage, Table, "SELECT column_name FROM information_schema.columns WHERE table_schema = $1 AND table_name = $2 ORDER BY column_name");
}

// The indexes a table really has, as the statements that would make them.
FStrings StoredIndexes(const std::string& Storage, const std::string& Table)
{
	return AskOfTable(Storage, Table, "SELECT indexdef FROM pg_indexes WHERE schemaname = $1 AND tablename = $2 ORDER BY indexname");
}

// The names of the btree indexes a table really has over one column, as its index definitions say.
FStrings StoredIndexNames(const std::string& Storage, const std::string& Table, const std::string& Column)
{
	FStrings Out;
	for (const std::string& Definition : StoredIndexes(Storage, Table))
	{
		if (Definition.find("USING btree (" + Column + ")") == std::string::npos)
		{
			continue;
		}
		const size_t Start = Definition.find("INDEX ") + 6;
		Out.push_back(Definition.substr(Start, Definition.find(" ON ", Start) - Start));
	}
	return Out;
}

// The unique and check rules a table really has, by name.
FStrings StoredRules(const std::string& Storage, const std::string& Table)
{
	return AskOfTable(Storage, Table,
	                  "SELECT c.conname FROM pg_constraint c JOIN pg_class t ON t.oid = c.conrelid JOIN pg_namespace n ON n.oid = t.relnamespace WHERE n.nspname::text = $1 "
	                  "AND t.relname::text = $2 AND c.contype IN ('u', 'c') ORDER BY c.conname");
}

// Runs a statement in storage written the way FreshSchema writes it, as somebody with a database program would.
void RunByHand(const std::string& Storage, const std::string& Statement)
{
	const size_t From = Storage.find('[') + 1;
	const std::string Schema = Storage.substr(From, Storage.find(']') - From);
	PGconn* Connection = PQconnectdb(GPostgres.c_str());
	PGresult* Done = PQexec(Connection, ("SET search_path TO " + QuotedSchema(Connection, Schema) + "; " + Statement).c_str());
	CHECK(PQresultStatus(Done) == PGRES_COMMAND_OK);
	PQclear(Done);
	PQfinish(Connection);
}

// This program as one that another starts (tests/databases): it prints the words it got, then what it reads, and ends when there is
// nothing more to read; with the last word "stay" it does not end by itself.
static int SayWords(const FStrings& Words)
{
	for (const std::string& Word : Words)
	{
		std::cout << "word " << Word << "\n";
	}
	std::cout << "found " << Core::EnvironmentValue("STRATA_TEST_WORD") << "\n";
	const bool bLeaves = !Words.empty() && Words.back() == "leave"; // with the first line it hears, and not well
	std::string Line;
	while (std::getline(std::cin, Line))
	{
		std::cout << "heard " << Line << std::endl;
		if (bLeaves)
		{
			return 7;
		}
	}
	while (!Words.empty() && Words.back() == "stay")
	{
		std::this_thread::sleep_for(std::chrono::seconds(1));
	}
	std::cout << "the end"; // without a line end
	return 0;
}

// This program as a database's server behind a front door (tests/databases): it reads the door's secret, says it is ready
// on `Port` among lines that only look so and point to `Elsewhere`, and ends when nothing more comes.
static int StandBehindDoor(const std::string& Port, const std::string& Elsewhere)
{
	std::string Secret;
	std::getline(std::cin, Secret);
	const int Real = std::stoi(Port), Other = std::stoi(Elsewhere);
	std::cout << Databases::ReadyLine << Other << "\n";                    // as a line written before had it
	std::cout << Databases::ReadyLineFor("a guess", Other) << "\n";        // without the secret
	std::cout << Databases::ReadyLineFor(Secret, Real) << " more" << "\n"; // with something after it
	std::cout << Databases::ReadyLineFor(Secret, 0) << "\n";               // no port
	std::cout << Databases::ReadyLineFor(Secret, Real) << std::endl;
	std::cout << Databases::ReadyLineFor(Secret, Other) << std::endl; // a run does not move
	std::string Line;
	while (std::getline(std::cin, Line))
	{
	}
	return 0;
}

// A program that ends on an exception nobody took, on a thread of a test's own for one, says which it was.
static void SayWhyItEnds() noexcept
{
	try
	{
		if (const std::exception_ptr Reason = std::current_exception())
		{
			std::rethrow_exception(Reason);
		}
		std::cout << "  ended by itself, with no exception\n";
	}
	catch (const std::exception& Reason)
	{
		std::cout << "  ended by an exception nobody took: " << Reason.what() << "\n";
	}
	std::cout.flush();
	std::abort();
}

int main(int argc, char** argv)
{
	Core::KeepRunningWhenReadersLeave();
	if (argc > 1 && std::string(argv[1]) == "--say-words")
	{
		const FStrings Words = Core::WordsOfThisProgram(argc, argv);
		return SayWords(FStrings(Words.begin() + 2, Words.end()));
	}
	if (argc == 4 && std::string(argv[1]) == "--behind-door")
	{
		return StandBehindDoor(argv[2], argv[3]);
	}
	if (argc == 4 && std::string(argv[1]) == "--crash")
	{
		return CrashOnPurpose(argv[2], argv[3]);
	}
	std::set_terminate(SayWhyItEnds);
	std::cout << std::unitbuf; // so a crash does not swallow what was printed before it
	std::string AppsDir = STRATA_APPS_DIR;
	GPostgres = Core::EnvironmentValue("STRATA_TEST_POSTGRES"); // libpq connection settings
	for (int Index = 1; Index < argc; ++Index)
	{
		std::string Arg = argv[Index];
		if (Arg == "--apps" && Index + 1 < argc)
		{
			AppsDir = argv[++Index];
		}
		else if (Arg == "--only" && Index + 1 < argc)
		{
			GOnly = std::stoi(argv[++Index]);
		}
		else if (Arg == "--list")
		{
			GList = true;
		}
		else if (Arg == "--tidy")
		{
			TidyCatalog();
			return 0;
		}
		else if (Arg == "--clean" && Index + 1 < argc)
		{
			FindSchemasOf(argv[++Index]);
			DropSchemas();
			return 0;
		}
	}
	FStrings Errors;
	GMounted = Host::MountDir(AppsDir, Errors);
	for (const std::string& Problem : Errors)
	{
		std::cout << "  FAIL mount: " << Problem << "\n";
		++GFailed;
	}
	for (const auto& [Name, Area] : Areas())
	{ // every area's apps first: a test may install another area's
		for (st_entry_fn Entry : Area.Apps)
		{
			std::string ErrorText;
			if (!Host::RegisterStatic(Entry, ErrorText))
			{
				std::cout << "  FAIL register: " << ErrorText << "\n";
				++GFailed;
			}
		}
	}
	for (const auto& [Name, Area] : Areas())
	{
		Area.Tests();
	}
	if (GList)
	{
		return 0;
	}
	DropSchemas();
	std::cout << "\n"
			  << GChecks << " checks, " << GFailed << " failed\n";
	return GFailed ? 1 : 0;
}
