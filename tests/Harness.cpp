// The tests' own program: lists the tests, runs one of them or all, and says how many checks held.
#include "Harness.h"

using namespace Strata;

#ifdef STRATA_HAVE_POSTGRES
#	include <libpq-fe.h>
#endif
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
	Areas()[Name] = {std::move(Apps), Tests};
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
std::string FreshSchema(const char* Name)
{
	static const std::string Given = Core::EnvironmentValue("STRATA_TEST_RUN");
	static const std::string Stamp = std::to_string(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::system_clock::now().time_since_epoch()).count());
	Schemas().push_back(SchemasOf(Given.empty() ? Stamp : Given) + std::to_string(GNext) + "_" + std::to_string(Schemas().size()) + "_" + Name);
	return "postgres[" + Schemas().back() + "]:" + GPostgres;
}
static void DropSchemas()
{
	std::string ErrorText;
	Host::Close(ErrorText); // its connections would hold the tables
#ifdef STRATA_HAVE_POSTGRES
	if (Schemas().empty())
	{
		return;
	}
	PGconn* Connection = PQconnectdb(GPostgres.c_str());
	PQclear(PQexec(Connection, "SET client_min_messages = error"));
	for (const std::string& Schema : Schemas())
	{
		PQclear(PQexec(Connection, ("DROP SCHEMA IF EXISTS \"" + Schema + "\" CASCADE").c_str()));
	}
	PQfinish(Connection);
#endif
}

// Takes up for dropping what a run that was cut off left in the database (--clean): it had no time to do so itself.
static void FindSchemasOf([[maybe_unused]] const std::string& RunName)
{
#ifdef STRATA_HAVE_POSTGRES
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
#endif
}

void DropConnections([[maybe_unused]] const std::string& Storage)
{
#ifdef STRATA_HAVE_POSTGRES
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
#endif
}

// What PostgreSQL itself says of a table, one text a line, in storage written the way FreshSchema writes it; empty
// for any other storage. `Question` has the schema as $1 and the table as $2.
static FStrings AskOfTable([[maybe_unused]] const std::string& Storage, [[maybe_unused]] const std::string& Table, [[maybe_unused]] const char* Question)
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
		PGresult* Result = PQexecParams(Connection, Question, 2, nullptr, Params, nullptr, nullptr, 0);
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

// Runs a statement in storage written the way FreshSchema writes it, as somebody with a database program would.
void RunByHand([[maybe_unused]] const std::string& Storage, [[maybe_unused]] const std::string& Statement)
{
#ifdef STRATA_HAVE_POSTGRES
	const size_t From = Storage.find('[') + 1;
	const std::string Schema = Storage.substr(From, Storage.find(']') - From);
	PGconn* Connection = PQconnectdb(GPostgres.c_str());
	PGresult* Done = PQexec(Connection, ("SET search_path TO \"" + Schema + "\"; " + Statement).c_str());
	CHECK(PQresultStatus(Done) == PGRES_COMMAND_OK);
	PQclear(Done);
	PQfinish(Connection);
#endif
}

int main(int argc, char** argv)
{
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
