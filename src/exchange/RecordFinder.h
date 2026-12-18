// Finding the records the cells of an import name: by name, by external id ("base.main_partner") or by number.
#pragma once

#include "exchange/ImportParts.h"

#include <map>

namespace Strata::Server::Exchange
{

	class FRecordFinder
	{
	public:
		FRecordFinder(Core::FEnv* InEnv, FImportProblems& InProblems)
			: Env(InEnv), Problems(InProblems)
		{
		}

		// The record of `Target` a cell names: by its name, by its external id ("id") or by its number (".id").
		st_id Linked(Core::FModelClass* Target, const std::string& By, const std::string& Said, FPlace Place);
		// What an "id" or ".id" cell says of its record: which one to change, or what a new one is called.
		void RecordOfIdCell(Core::FModelClass* Model, const std::string& By, const std::string& Said, FParsed& One, size_t Column);

	private:
		Core::FEnv* const Env;
		FImportProblems& Problems;
		std::set<std::string> Given;                                             // the external ids the new records of this file get
		std::map<std::pair<const Core::FModelClass*, std::string>, st_id> Known; // linked records found by what the cells call them

		std::vector<st_id> Named(const FRecordset& All, Core::FModelClass* Target, const std::string& Said, FPlace Place);
	};

} // namespace Strata::Server::Exchange
