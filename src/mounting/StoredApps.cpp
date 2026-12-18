// What a database keeps about its apps: which are installed, at which version, and what its admin chose about them.
#include "mounting/StoredApps.h"
#include "storage/Store.h"

namespace Strata::Core
{

	namespace
	{

		const char* ChoicePrefix = "strata.apps."; // ir.config_parameter keys: strata.apps.<app> = "off" or "run anyway: ..."

		// Keeps the admin's choice for one app in ir.config_parameter ("" takes it away).
		void KeepChoice(IStore& Store, const std::string& App, const std::string& Value)
		{
			FStoreTerm Term;
			Term.Column = "key";
			Term.OperatorCode = ST_EQ;
			Term.Value = FVal::OfStr(ChoicePrefix + App);
			// access: none, the system keeps an administrator's choice about an app
			const std::vector<st_id> Ids = Store.Search("ir_config_parameter", {Term}, {});
			if (Value.empty())
			{
				Store.Remove("ir_config_parameter", Ids);
			}
			else if (!Ids.empty())
			{
				Store.Update("ir_config_parameter", Ids, FRow{{"value", FVal::OfStr(Value)}});
			}
			else
			{
				Store.Insert("ir_config_parameter", FRow{{"key", FVal::OfStr(ChoicePrefix + App)}, {"value", FVal::OfStr(Value)}});
			}
		}

	} // namespace

	FStoredApps ReadStoredApps(IStore& Store)
	{
		FStoredApps Stored;
		// access: none, the system reads which apps are installed and the choices kept about them, before any user exists
		for (const std::string& Name : Store.LoadApps())
		{
			Stored.Installed.insert(Name);
		}
		if (Stored.Installed.empty())
		{
			return Stored; // a new database: its tables are not there yet
		}
		// access: none, the system reads which apps are installed and the choices kept about them, before any user exists
		const std::vector<st_id> Modules = Store.Search("ir_module_module", {}, {});
		for (const std::vector<FVal>& Row : Store.Read("ir_module_module", Modules, {"name", "state", "latest_version"}))
		{
			if (Row.size() == 3 && Row[1].Text() == "installed")
			{
				Stored.Versions[Row[0].Text()] = Row[2].IsNull() ? "" : Row[2].Text();
				// Its own row says installed, the list does not: its removal saved the list and stopped before its deletion was
				// saved (one transaction with that row). Nothing of it went, and it is installed as it was (problem 272).
				Stored.Installed.insert(Row[0].Text());
			}
		}
		// access: none, as above
		const std::vector<st_id> Parameters = Store.Search("ir_config_parameter", {}, {});
		for (const std::vector<FVal>& Row : Store.Read("ir_config_parameter", Parameters, {"key", "value"}))
		{
			if (Row.size() == 2 && Row[0].Text().rfind(ChoicePrefix, 0) == 0)
			{
				Stored.Choices[Row[0].Text().substr(std::string(ChoicePrefix).size())] = Row[1].Text();
			}
		}
		return Stored;
	}

	void KeepChoices(IStore& Store, const std::map<std::string, std::string>& Choices)
	{
		Store.Begin(); // untested: without a transaction each would be kept by itself, which only a lost connection shows
		try
		{
			for (const auto& [App, Value] : Choices)
			{
				KeepChoice(Store, App, Value);
			}
			Store.Commit();
		}
		catch (...)
		{
			Store.Rollback(); // untested: only a database that fails halfway comes here
			throw;            // untested: as above
		}
	}

	std::string WeakChoice(const std::string& Missing)
	{
		return "run without: " + Missing;
	}

	std::string AnywayChoice(const std::string& Mismatch)
	{
		return "run anyway: " + Mismatch;
	}

} // namespace Strata::Core
