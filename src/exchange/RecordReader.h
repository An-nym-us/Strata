// Reading the rows of an import as records, with the lines of their lists, before anything is saved.
#pragma once

#include "exchange/CellValues.h"
#include "exchange/RecordFinder.h"

namespace Strata::Server::Exchange
{

	class FRecordReader
	{
	public:
		FRecordReader(Core::FEnv* InEnv, const FImportRows& InRows, const FCellValues& InValues, FImportProblems& InProblems)
			: Env(InEnv), Rows(InRows), Values(InValues), Problems(InProblems), Finder(InEnv, InProblems)
		{
		}

		// The records in all the rows. What cannot be read is among the problems, and its record is not good.
		std::vector<FParsed> ReadAll(Core::FModelClass* Model, const std::vector<FColumn>& Columns)
		{
			return Records(Model, Columns, 0, Rows.Num(), nullptr);
		}

	private:
		// The columns of a model's own fields, and those that go on into each of its lists.
		struct FParted
		{
			std::vector<FColumn> Own;
			std::map<std::string, std::vector<FColumn>> Lists;
		};

		Core::FEnv* const Env;
		const FImportRows& Rows;
		const FCellValues& Values;
		FImportProblems& Problems;
		FRecordFinder Finder;

		FParted Part(const Core::FModelClass* Model, const std::vector<FColumn>& Columns) const;
		size_t EndOfRecord(const FParted& Columns, size_t Row, size_t To) const;
		std::vector<FParsed> Records(Core::FModelClass* Model, const std::vector<FColumn>& Columns, size_t From, size_t To, const size_t* Owner);
		template <typename BodyType>
		void ReadCells(const std::vector<FColumn>& Own, bool bIds, FParsed& One, size_t Owner, const BodyType& Body);
		void ReadOwnFields(Core::FModelClass* Model, const std::vector<FColumn>& Own, FParsed& One, size_t Owner);
		void ReadList(const std::string& Name, const Core::FField& List, const std::vector<FColumn>& Columns, size_t To, FParsed& One, size_t Owner);
		FJson Value(const Core::FModelClass* Model, const Core::FField& Field, const std::string& By, const std::string& Said, FPlace Place);
		bool IsLineOf(const Core::FField& List, st_id Line, st_id Owner) const;
	};

} // namespace Strata::Server::Exchange
