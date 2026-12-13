// Uninstalling an app: what of it is in the database, and how that is deleted with it.
#include "Core.h"

#include "Strata/Host.h"

#include <algorithm>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <vector>

namespace Strata::Core
{

	namespace
	{

		// The tables these classes keep records in, each with its columns; a relation's table has none listed.
		std::map<std::string, std::set<std::string>> ColumnsByTable(const FRegistry& Registry)
		{
			std::map<std::string, std::set<std::string>> Found;
			for (const auto& Model : Registry.Models)
			{
				if (Model->bAbstract)
				{
					continue;
				}
				std::set<std::string>& Columns = Found[Model->Table];
				for (const FField& Field : Model->Fields)
				{
					Columns.insert(Field.Column); // one that is not stored has no column there, and nothing is deleted for it
					if (!Field.RelTable.empty())  // untested (always so): the name of no table would be in both sets of classes
					{
						Found[Field.RelTable];
					}
				}
			}
			return Found;
		}

		// The models that are in the one set of classes and not in the other, those that keep records.
		std::vector<const FModelClass*> ModelsOnlyIn(const FRegistry& With, const FRegistry& Without)
		{
			std::vector<const FModelClass*> Found;
			for (const auto& Model : With.Models)
			{
				if (!Model->bAbstract && !Without.Get(Model->Name))
				{
					Found.push_back(Model.get());
				}
			}
			return Found;
		}

		// Some models are about another model, which they name: its own row in ir.model, screens and jobs people
		// made for it, external ids and the entries of people's inboxes, which name a record of it too. What is
		// about a model that goes is deleted: it would be of no use, or, when the app is installed again and the
		// numbers of its records start again, be about other records.
		void DeleteWhatIsAbout(const Strata::FEnv& Sdk, const FRegistry& Staying, const std::vector<const FModelClass*>& Gone)
		{
			for (const auto& Model : Staying.Models)
			{
				if (Model->bAbstract) // untested (never so): no model that only others build on names another one
				{
					continue; // untested: as above
				}
				for (const char* NamesModel : {"model", "res_model"})
				{
					const int Index = Model->Find(FindPermanentName(NamesModel));
					// untested (< as <=; without "Model->Fields[static_cast<size_t>(Index)].Type != ST_F_CHAR"): the first field is the id, and no model here has another kind of field under these names
					if (Index < 0 || Model->Fields[static_cast<size_t>(Index)].Type != ST_F_CHAR)
					{
						continue;
					}
					for (const FModelClass* Left : Gone)
					{
						Base::Unlink(Base::Search(Sdk[Model->NameS], FDomain{{NamesModel, ST_EQ, Left->NameS}}.WithArchived()));
					}
				}
			}
		}

	} // namespace

	FStoredParts PartsOnlyIn(const FRegistry& With, const FRegistry& Without)
	{
		const std::map<std::string, std::set<std::string>> Staying = ColumnsByTable(Without);
		FStoredParts Parts;
		for (const auto& [Table, Columns] : ColumnsByTable(With))
		{
			const auto Stays = Staying.find(Table);
			if (Stays == Staying.end())
			{
				Parts.Tables.push_back(Table);
				continue;
			}
			for (const std::string& Column : Columns)
			{
				if (!Stays->second.count(Column))
				{
					Parts.Columns.emplace_back(Table, Column);
				}
			}
		}
		return Parts;
	}

	void DeleteAppData(FEnv& Env, const FRegistry& With)
	{
		const Strata::FEnv Sdk(&Env.Abi);
		const std::vector<const FModelClass*> Gone = ModelsOnlyIn(With, *Env.Reg);
		DeleteWhatIsAbout(Sdk, *Env.Reg, Gone);
		Env.Store().DeleteStored(PartsOnlyIn(With, *Env.Reg));
	}

	// What is left of removals that were cut short: the app is no longer in the list of installed
	// ones, and its own row still says it is.
	void DropLeftovers(FDatabase& Database)
	{
		FEnv Env(&Database);
		const Strata::FEnv Sdk(&Env.Abi);
		const FRecordset Rows = Base::Search(Sdk["ir.module.module"], FDomain{{"state", ST_EQ, "installed"}});
		for (uint32_t Index = 0; Index < Rows.Num(); ++Index)
		{
			const std::string Name(Rows[Index].Get("name").AsStr());
			if (Database.Installed.count(Name) || Database.Off.count(Name))
			{
				continue;
			}
			const auto Mounted = Rt().ByName.find(Name);
			if (Mounted == Rt().ByName.end()) // untested (never so): a test's apps always have their library
			{
				// What goes under its name needs the name alone; which tables it had, nobody can say without its library.
				FAppDef Unknown;
				Unknown.Name = Name;          // untested: as above
				DropAppRecords(Env, Unknown); // untested: as above
				continue;                     // untested: as above
			}
			std::set<std::string> WithIt = Database.Installed;
			WithIt.insert(Name);
			DeleteAppData(Env, *MakeRegistry(WithIt));
			DropAppRecords(Env, *Mounted->second);
		}
		Env.Commit();
	}

} // namespace Strata::Core

namespace Strata::Host
{

	using namespace Strata::Core;

	// Refuses an app that cannot be uninstalled: base, one that is not installed, one that others need.
	static void RequireRemovable(const FRuntime& Runtime, const FDatabase& Database, const std::string& App)
	{
		if (App == "base")
		{
			throw FError("the base app cannot be removed");
		}
		if (!Database.Installed.count(App))
		{
			throw FError("app '" + App + "' is " + (Database.Off.count(App) ? "switched off: switch it on first" : "not installed"));
		}
		std::set<std::string> Others = Database.Installed;
		Others.insert(Database.Off.begin(), Database.Off.end()); // a switched-off app still needs what it needs
		for (const std::string& Other : Others)
		{
			const auto It = Runtime.ByName.find(Other);
			const std::vector<std::string> Needs = It == Runtime.ByName.end() ? std::vector<std::string>() : It->second->Depends;
			if (std::find(Needs.begin(), Needs.end(), App) != Needs.end())
			{
				throw FError("app '" + App + "' is still needed by '" + Other + "'");
			}
		}
	}

	bool WhatUninstallDeletes(const std::string& App, std::vector<FDeletedRecords>& Deleted, std::string& Err)
	{
		try
		{
			FRuntime& Runtime = Rt();
			const std::unique_lock Lock(Runtime.Mu);
			FDatabase& Database = Runtime.Db();
			RequireRemovable(Runtime, Database, App);
			std::set<std::string> Staying = Database.Installed;
			Staying.erase(App);
			const std::shared_ptr<FRegistry> Without = MakeRegistry(Staying);
			Core::FEnv Env(&Database);
			for (const FModelClass* Model : ModelsOnlyIn(*Database.Reg, *Without))
			{
				// access: none, how many records go is for the administrator who removes the app
				Deleted.push_back({Model->NameS, Model->Description.empty() ? Model->NameS : Model->Description, Env.Store().Count(Model->Table, {})});
			}
			return true;
		}
		catch (const std::exception& Exception)
		{
			Err = Exception.what();
			return false;
		}
	}

	bool Uninstall(const std::string& App, std::string& Err)
	{
		try
		{
			FRuntime& Runtime = Rt();
			const std::unique_lock Lock(Runtime.Mu);
			FDatabase& Database = Runtime.Db();
			RequireRemovable(Runtime, Database, App);
			const std::set<std::string> Before = Database.Installed;
			std::set<std::string> Staying = Before;
			Staying.erase(App);
			{
				// The app's own hook and the deleting of its data are one transaction: when either fails
				// the app is as it was, with all it had. The hook works with the classes the app is part
				// of, which this environment keeps; what follows works without them.
				Core::FEnv WithApp(&Database);
				const std::shared_ptr<FRegistry> Full = Database.Reg;
				try
				{
					Database.Rebuild(Staying);
					RunHooks(WithApp, *Runtime.ByName[App], ST_HOOK_UNINSTALL);
					Core::FEnv Without(&Database);
					Lend(WithApp, Without, [&]
					{
						DeleteAppData(Without, *Full);
						DropAppRecords(Without, *Runtime.ByName[App]); // what its data files put in models that stay
					});
					WithApp.Commit();
				}
				catch (...)
				{
					WithApp.Rollback();
					Database.Rebuild(Before);
					throw;
				}
			}
			Database.LetIdleConnectionsGo(); // untested: they remember the types of columns, which only an app that comes back with others would show
			if (Runtime.Newer.count(App))
			{ // nothing runs on the older one any more
				Runtime.TakeNewer(App);
			}
			return true;
		}
		catch (const std::exception& Exception)
		{
			Err = Exception.what();
			return false;
		}
	}

} // namespace Strata::Host
