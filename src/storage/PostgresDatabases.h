// The databases of a PostgreSQL server, seen from outside of them: which there are, which are Strata's, and making, copying and
// removing one.
#pragma once
#include <utility>
#include <optional>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace Strata::Core
{

	struct FKeptDatabase
	{
		std::string Name;
		int64_t Number = 0; // PostgreSQL's own (its oid): another one of the same name has another
		int64_t Size = 0;   // bytes
	};

	// Those that belong to the user of `Settings` (a connection to any database of the server), by name.
	std::vector<FKeptDatabase> ListDatabases(const std::string& Settings);
	// Whether Strata keeps its records in the database `Settings` connects to.
	bool IsStrataDatabase(const std::string& Settings);
	// The certificate and its sealed key given on the Settings screen of the database `Settings` connects to, as stored
	// (ir.certificate) in `Schema`; nothing when none was given or Strata keeps no records there.
	std::optional<std::pair<std::string, std::string>> GivenCertificateIn(const std::string& Settings, const std::string& Schema = "public");
	// Whether there is a database of this name, whoever it belongs to and whatever its capitals.
	bool IsDatabaseName(const std::string& Settings, const std::string& Name);
	// Whether the user of `Settings` can reach beyond its databases, to the computer PostgreSQL runs on: a superuser, one
	// that may act as a superuser or make roles, or one given PostgreSQL's rights to start programs or to read or write its
	// files there (S40).
	bool ReachesServerComputer(const std::string& Settings);
	// Makes an empty database, or one that is a copy of `Source`. Connections to that one are ended first; it refuses when
	// somebody connects to it again before the copy has begun.
	void MakeDatabase(const std::string& Settings, const std::string& Name, const std::string& Source = "");
	// Removes a database for good, with everything in it. Connections to it are ended.
	void RemoveDatabase(const std::string& Settings, const std::string& Name);
	// Gives a database another name. Nobody may be connected to it.
	void RenameDatabase(const std::string& Settings, const std::string& Name, const std::string& To);

	class FPostgresConnection;

	// While one of these lives, no other is made for the same PostgreSQL user, whichever computer asks: their databases are made,
	// copied and removed one at a time. `Settings` has to connect to the same database each time, which is where PostgreSQL keeps it.
	class FDatabasesLock
	{
	public:
		// Throws when another one holds it.
		explicit FDatabasesLock(const std::string& Settings);
		~FDatabasesLock();
		FDatabasesLock(const FDatabasesLock&) = delete;
		FDatabasesLock& operator=(const FDatabasesLock&) = delete;

	private:
		std::unique_ptr<FPostgresConnection> Connection;
	};

} // namespace Strata::Core
