// The formats a data file is written in. Each reads a file and gives its records to the load; adding one is another class here.
#pragma once

#include "models/Definitions.h"

#include <string>
#include <string_view>
#include <vector>

namespace Strata::Core
{

	class FDataLoad;

	class IDataFormat
	{
	public:
		virtual ~IDataFormat() = default;
		virtual void LoadRecords(FDataLoad& Load, const FAppDef::FFile& File) const = 0;
		// Adds the external ids ("app.id") the file of `App` gives records for, or deletes, without loading it.
		virtual void AddIds(const std::string& App, const FAppDef::FFile& File, std::vector<std::string>& Out) const = 0;
	};
	const IDataFormat& XmlFormat(); // Odoo's XML: record, menuitem, function, delete
	const IDataFormat& CsvFormat(); // a table of records of the model the file is named after
	// CSV when the file's name ends in .csv, XML otherwise.
	const IDataFormat& FormatOf(const std::string& FileName);

	// "app.id" for an external id of `App` that may be written without its app.
	std::string FullId(const std::string& App, std::string_view Id);

} // namespace Strata::Core
