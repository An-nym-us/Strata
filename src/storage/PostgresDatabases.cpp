// The databases of a PostgreSQL server (PostgresDatabases.h).
#include "storage/PostgresDatabases.h"
#include "Strata/Sdk.h"

#include "basics/Text.h"
#include "storage/PostgresConnection.h"

namespace Strata::Core
{

	std::vector<FKeptDatabase> ListDatabases(const std::string& Settings)
	{
		FPostgresConnection Connection(Settings);
		const FQueryResult Found = Connection.RunPrepared("SELECT d.datname, d.oid::bigint, pg_catalog.pg_database_size(d.oid) FROM pg_catalog.pg_database d JOIN pg_catalog.pg_roles r ON r.oid = d.datdba "
		                                                  "WHERE r.rolname = current_user AND d.datallowconn AND NOT d.datistemplate ORDER BY lower(d.datname)",
		                                                  FParams(), "listing the databases");
		std::vector<FKeptDatabase> Out;
		for (int Row = 0; Row < PQntuples(Found.get()); ++Row)
		{
			const auto Number = [&](int Column)
			{ return WholeNumber(PQgetvalue(Found.get(), Row, Column)).value_or(0); };
			Out.push_back({PQgetvalue(Found.get(), Row, 0), Number(1), Number(2)});
		}
		return Out;
	}

	bool IsStrataDatabase(const std::string& Settings)
	{
		FPostgresConnection Connection(Settings);
		const FQueryResult Found = Connection.RunPrepared("SELECT 1 FROM pg_catalog.pg_class c JOIN pg_catalog.pg_namespace n ON n.oid = c.relnamespace WHERE c.relname = 'strata_app' AND n.nspname = 'public'", FParams(), "looking into a database");
		return PQntuples(Found.get()) > 0;
	}

	namespace
	{
		// Whether a table of Strata's is there, written as QuotedName writes it, with its schema.
		bool HasTable(FPostgresConnection& Connection, const FSql& Table)
		{
			FParams Named;
			Named.Push(std::string(Table.Text()));
			return !PQgetisnull(Connection.RunPrepared("SELECT to_regclass($1)", Named, "looking for a table").get(), 0, 0);
		}
	} // namespace

	std::optional<std::pair<std::string, std::string>> GivenCertificateIn(const std::string& Settings, const std::string& Schema)
	{
		// access: the front door's own, for the encrypted connections it accepts; no request's (ir.certificate is Strata's,
		// written only after the Settings screen's checks, src/server/ServerCertificate.cpp)
		FPostgresConnection Connection(Settings);
		const FSql Table = Connection.QuotedName(Schema) + FSql(".ir_certificate");
		if (!HasTable(Connection, Table))
		{
			return std::nullopt;
		}
		const FQueryResult Found = Connection.RunPrepared(FSql("SELECT certificate, sealed_key FROM ") + Table + FSql(" ORDER BY id DESC LIMIT 1"), FParams(), "reading the certificate given");
		if (PQntuples(Found.get()) == 0)
		{
			return std::nullopt;
		}
		return std::pair(std::string(PQgetvalue(Found.get(), 0, 0)), std::string(PQgetvalue(Found.get(), 0, 1)));
	}

	std::optional<FFilesPlace> ReadFilesPlace(const std::string& Settings, const std::string& Schema)
	{
		// access: the database manager's own, under its lock, when it removes a database: which names in the bucket it may
		// delete; never a request's, and only these settings of the system's are read
		FPostgresConnection Connection(Settings);
		const FSql Table = Connection.QuotedName(Schema) + FSql(".ir_config_parameter");
		if (!HasTable(Connection, Table))
		{
			return std::nullopt;
		}
		FParams Named;
		Named.Push(Schema);
		const FSql Setting = FSql("(SELECT value FROM ") + Table;
		const FQueryResult Found = Connection.RunPrepared(FSql("SELECT ") + FSql(DatabaseFingerprintSql) + FSql("$1, ") + Setting + FSql(" WHERE key = 'database.uuid'), ") + Setting +
		                                                      FSql(" WHERE key = 'database.files_before'), ") + Setting + FSql(" WHERE key = 'database.files_home')"),
		                                                  Named, "reading where the files are");
		const auto Text = [&](int Column)
		{ return std::string(PQgetvalue(Found.get(), 0, Column)); };
		return FFilesPlace{Text(1), Text(2), Text(3), Text(0)};
	}

	bool IsDatabaseName(const std::string& Settings, const std::string& Name)
	{
		FPostgresConnection Connection(Settings);
		FParams Params;
		Params.Push(Name);
		return PQntuples(Connection.RunPrepared("SELECT 1 FROM pg_catalog.pg_database WHERE lower(datname) = lower($1)", Params, "looking for a database").get()) > 0;
	}

	// review: a role is reached through every role it is a member of, however far down (pg_has_role 'MEMBER'); making roles
	// is counted since a role that makes roles may give itself the rights below on PostgreSQL before 16
	bool ReachesServerComputer(const std::string& Settings)
	{
		FPostgresConnection Connection(Settings);
		return PQntuples(Connection
		                     .RunPrepared("SELECT 1 FROM pg_catalog.pg_roles WHERE pg_catalog.pg_has_role(current_user, oid, 'MEMBER') AND (rolsuper OR rolcreaterole OR "
		                                  "rolname IN ('pg_execute_server_program', 'pg_read_server_files', 'pg_write_server_files')) LIMIT 1",
		                                  FParams(), "asking who the user is")
		                     .get()) > 0;
	}

	void MakeDatabase(const std::string& Settings, const std::string& Name, const std::string& Source)
	{
		FPostgresConnection Connection(Settings);
		if (!Source.empty())
		{
			FParams Params;
			Params.Push(Source);
			(void)Connection.RunPrepared("SELECT pg_terminate_backend(pid) FROM pg_catalog.pg_stat_activity WHERE datname = $1 AND usename = current_user", Params, "ending the connections to a database");
		}
		FSql Statement = "CREATE DATABASE " + Connection.QuotedName(Name) + " ENCODING 'UTF8' TEMPLATE " + Connection.QuotedName(Source.empty() ? "template0" : Source);
		// untested (always so): the version, as the tests run on PostgreSQL 17 or later
		if (Source.empty() && WholeNumber(PQgetvalue(Connection.RunPrepared("SHOW server_version_num", FParams(), "asking the server's version").get(), 0, 0)).value_or(0) >= 170000)
		{
			// Unicode's own capitals and small letters, whatever language the server was set up with: with none (C) only A to Z
			// have them, and a search that ignores capitals misses Café for CAFÉ (problem 384). Sorting stays by code, as Odoo's.
			// A copy keeps what its source has.
			Statement += FSql(" LOCALE_PROVIDER builtin BUILTIN_LOCALE 'C.UTF-8'");
		}
		Connection.RunStatement(Statement, "making a database");
	}

	bool KnowsUnicodeCapitals(const std::string& Settings)
	{
		FPostgresConnection Connection(Settings);
		return std::string_view(PQgetvalue(Connection.RunPrepared("SELECT lower(U&'\\00C9') = U&'\\00E9'", FParams(), "asking how capitals are told").get(), 0, 0)) == "t";
	}

	void RemoveDatabase(const std::string& Settings, const std::string& Name)
	{
		FPostgresConnection Connection(Settings);
		Connection.RunStatement("DROP DATABASE IF EXISTS " + Connection.QuotedName(Name) + " WITH (FORCE)", "removing a database");
	}

	void RenameDatabase(const std::string& Settings, const std::string& Name, const std::string& To)
	{
		FPostgresConnection Connection(Settings);
		Connection.RunStatement("ALTER DATABASE " + Connection.QuotedName(Name) + " RENAME TO " + Connection.QuotedName(To), "naming a database");
	}

	FDatabasesLock::FDatabasesLock(const std::string& Settings)
		: Connection(std::make_unique<FPostgresConnection>(Settings))
	{
		const FQueryResult Got = Connection->RunPrepared("SELECT pg_try_advisory_lock(hashtext('strata databases'), hashtext(current_user))::int", FParams(), "taking the turn to change databases");
		if (WholeNumber(PQgetvalue(Got.get(), 0, 0)).value_or(0) != 1)
		{
			throw FError("another server of this PostgreSQL is making, copying or removing a database at this moment: try again when it is done");
		}
	}

	FDatabasesLock::~FDatabasesLock()
	{ // not only with the connection, whose end PostgreSQL notices a moment later: the next piece of work may come at once
		(void)Connection->TryStatement("SELECT pg_advisory_unlock(hashtext('strata databases'), hashtext(current_user))");
	}

} // namespace Strata::Core
