// Strata/Host.h
//
// What a program embedding the Strata runtime uses: mount apps, install them
// on the database, open environments, and inspect the result.
#pragma once

#include "Abi.h"

#include <memory>
#include <string>
#include <vector>

namespace Strata::Host
{

	struct FEnvDeleter
	{
		void operator()(st_env* Env) const;
	};
	using FEnvPtr = std::unique_ptr<st_env, FEnvDeleter>;

	struct FAppInfo
	{
		std::string Name, Version, Summary, Path;
		std::vector<std::string> Depends;
	};

	struct FFieldInfo
	{
		bool bFound = false;
		std::string Type, Label, DefaultValue, Selection, Apps, Comodel, Relation;
		std::string Column1, Column2; // many2many: the relation table's columns for this model's record and for the linked one
		std::string Depends;          // for a computed field: what it is worked out from, comma separated
		bool bRequired = false, bReadonly = false, bInherited = false, bComputed = false, bStored = false;
	};

	const st_host_api* Api();

	// Mounting. A library is accepted only if it has the entry symbol and passes
	// the version and layout handshake.
	bool LoadApp(const std::string& Path, std::string& Err);
	std::vector<std::string> MountDir(const std::string& Dir, std::vector<std::string>& Errors);
	bool RegisterStatic(st_entry_fn Entry, std::string& Err);
	std::vector<FAppInfo> Apps();

	// The database. A running program has exactly one, with one set of installed
	// apps. Open() says where its records are kept:
	//   "memory"                                  nothing is kept (tests, experiments)
	//   "postgres:host=... dbname=... user=..."   libpq connection settings
	//   "postgres://user@host/dbname"             or a libpq connection address
	//   "postgres[schema]:..."                    keep everything in one schema
	// Opening restores the apps that were installed last time. Without Open(),
	// the first use starts an empty database in memory.
	bool Open(const std::string& Storage, std::string& Err);
	bool Close(std::string& Err); // refused while environments are open
	bool Install(const std::vector<std::string>& Apps, std::string& Err);
	bool Uninstall(const std::string& App, std::string& Err);
	// Loads the data files of installed apps again, and runs the migration steps
	// of any whose stored version is older than the one mounted. Opening the
	// database does this by itself for every app whose version changed.
	bool Upgrade(const std::vector<std::string>& Apps, std::string& Err);
	// Runs the scheduled jobs (ir.cron) that are due, each in a transaction of its
	// own, and says how many ran. A job that fails is undone and noted on its
	// record; what went wrong is added to Err. The server calls this every minute.
	int RunDueJobs(std::string& Err);
	// A text in a language: the translation the mounted apps give for (namespace,
	// key) if its source is still `Source`, or else `Source`.
	std::string Translate(const std::string& Lang, const std::string& Namespace, const std::string& Key, const std::string& Source);
	std::vector<std::string> Languages(); // those the mounted apps have texts for
	// The texts the models of an installed app show people, for a translator:
	// field labels and help, selection choices, model descriptions.
	struct FTextInfo
	{
		std::string Namespace, Key, Source;
	};
	std::vector<FTextInfo> ModelTexts(const std::string& App);
	std::vector<std::string> Installed();
	// An environment of the system: every check is skipped (the command line, installs, scheduled jobs).
	FEnvPtr NewEnv();
	// An environment working for the user with this res.users id: rights and record rules apply
	// to it, as they will to a logged-in request. Throws for ids below 2: id 1 is the system,
	// which never logs in (use NewEnv), and 0 is no one.
	FEnvPtr NewEnvAs(st_id Uid);

	// Introspection.
	std::vector<std::string> Mro(const std::string& Model);
	// Deletes the records of transient models (wizards) made more than this many
	// seconds ago, as Odoo's vacuum does. Returns how many went.
	int64_t Vacuum(int64_t OlderThanSeconds = 3600);
	// The most memory one environment may hold for the records it has read, in
	// megabytes; 0 is no limit. Work that goes over is stopped with an error that
	// says to go a batch at a time. Starts from the environment variable STRATA_MEMORY_MB.
	void SetMemoryLimit(size_t Megabytes);
	std::vector<std::string> Chain(const std::string& Model, const std::string& Method);
	FFieldInfo Field(const std::string& Model, const std::string& Field);
	std::string Describe();

} // namespace Strata::Host
