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
					Columns.insert(Field.Column);         // one that is not stored has no column there, and nothing is deleted for it
					if (!Field.RelationTableName.empty()) // untested (always so): the name of no table would be in both sets of classes
					{
						Found[Field.RelationTableName];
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
		void DeleteWhatIsAbout(const Strata::FEnv& AppEnv, const FRegistry& Staying, const std::vector<const FModelClass*>& Gone)
		{
			for (const auto& Model : Staying.Models)
			{
				if (Model->NameText == "res.users.agent.deed") // what an AI agent did there stays written down
				{
					continue;
				}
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
						Base::Unlink(Base::Search(AppEnv[Model->NameText], FDomain{{NamesModel, ST_EQ, Left->NameText}}.WithArchived()));
					}
				}
			}
		}

		// References of models that stay to records of the models that go are emptied: the numbers of those records start
		// again when the app is installed again, and would be other ones. Nothing is told of it, as of a column that goes.
		void EmptyReferences(FEnv& Env, const FRegistry& Staying, const std::vector<const FModelClass*>& Gone)
		{
			for (const auto& Model : Staying.Models)
			{
				for (const FField& Field : Model->Fields)
				{
					if (Model->bAbstract || Field.Type != ST_F_REFERENCE || !Field.Stored() || Field.bInherited)
					{
						continue;
					}
					for (const FModelClass* Left : Gone)
					{
						FStoreTerm Names;
						Names.Column = Field.Column;
						Names.OperatorCode = ST_LIKE;
						// untested: "sale.order,5": without it more are read, and left alone below
						Names.Value = FVal::OfStr(Left->NameText + ",");
						// access: none, the app is uninstalled by the system, for everybody
						std::vector<st_id> Ids = Env.Store().Search(Model->Table, {Names}, FStorePage{});
						const std::vector<std::vector<FVal>> Held = Env.Store().Read(Model->Table, Ids, {Field.Column}); // access: as above
						size_t Place = 0;
						std::erase_if(Ids, [&](st_id)
						{
							FReferred To;
							return !FReferred::Parse(Held[Place++][0].StringValue, To) || To.Model != Left->NameText; // "other.sale.order,5"
						});
						Env.StoreToChange().Update(Model->Table, Ids, {{Field.Column, FVal{}}});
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
		const Strata::FEnv AppEnv(&Env.Abi);
		const std::vector<const FModelClass*> Gone = ModelsOnlyIn(With, *Env.ModelRegistry);
		DeleteWhatIsAbout(AppEnv, *Env.ModelRegistry, Gone);
		EmptyReferences(Env, *Env.ModelRegistry, Gone);
		Env.Store().DeleteStored(PartsOnlyIn(With, *Env.ModelRegistry));
	}

	// What is left of removals that were cut short: the app is no longer in the list of installed
	// ones, and its own row still says it is.
	void DropLeftovers(FDatabase& Database)
	{
		FEnv Env(&Database);
		const Strata::FEnv AppEnv(&Env.Abi);
		const FRecordset Rows = Base::Search(AppEnv["ir.module.module"], FDomain{{"state", ST_EQ, "installed"}});
		for (uint32_t Index = 0; Index < Rows.Num(); ++Index)
		{
			const std::string Name(Rows[Index].Get("name").AsStr());
			if (Database.Installed.count(Name) || Database.Off.count(Name))
			{
				continue;
			}
			const auto Mounted = TheRuntime().ByName.find(Name);
			if (Mounted == TheRuntime().ByName.end()) // untested (never so): a test's apps always have their library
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
			const auto FoundEntry = Runtime.ByName.find(Other);
			const std::vector<std::string> Needs = FoundEntry == Runtime.ByName.end() ? std::vector<std::string>() : FoundEntry->second->Depends;
			if (std::find(Needs.begin(), Needs.end(), App) != Needs.end())
			{
				throw FError("app '" + App + "' is still needed by '" + Other + "'");
			}
		}
	}

	bool WhatUninstallDeletes(const std::string& App, std::vector<FDeletedRecords>& Deleted, std::string& ErrorText)
	{
		try
		{
			FRuntime& Runtime = TheRuntime();
			const std::unique_lock Lock(Runtime.Mutex);
			FDatabase& Database = Runtime.OwningDatabase();
			RequireRemovable(Runtime, Database, App);
			std::set<std::string> Staying = Database.Installed;
			Staying.erase(App);
			const std::shared_ptr<FRegistry> Without = MakeRegistry(Staying);
			Core::FEnv Env(&Database);
			for (const FModelClass* Model : ModelsOnlyIn(*Database.ModelRegistry, *Without))
			{
				// access: none, how many records go is for the administrator who removes the app
				Deleted.push_back({Model->NameText, Model->Description.empty() ? Model->NameText : Model->Description, Env.Store().Count(Model->Table, {})});
			}
			return true;
		}
		catch (const std::exception& Exception)
		{
			ErrorText = Exception.what();
			return false;
		}
	}

	bool Uninstall(const std::string& App, std::string& ErrorText)
	{
		try
		{
			FRuntime& Runtime = TheRuntime();
			const std::unique_lock Lock(Runtime.Mutex);
			FDatabase& Database = Runtime.OwningDatabase();
			RequireRemovable(Runtime, Database, App);
			const std::set<std::string> Before = Database.Installed;
			std::set<std::string> Staying = Before;
			Staying.erase(App);
			{
				// The app's own hook and the deleting of its data are one transaction: when either fails
				// the app is as it was, with all it had. The hook works with the classes the app is part
				// of, which this environment keeps; what follows works without them.
				Core::FEnv WithApp(&Database);
				const std::shared_ptr<FRegistry> Full = Database.ModelRegistry;
				try
				{
					Database.Rebuild(Staying);
					RunHooks(WithApp, *Runtime.ByName[App], ST_HOOK_UNINSTALL);
					Core::FEnv Without(&Database);
					WorkInTransactionOf(WithApp, Without, [&]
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
			ErrorText = Exception.what();
			return false;
		}
	}

} // namespace Strata::Host
