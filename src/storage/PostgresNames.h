// The names of PostgreSQL's indexes and rules: Odoo's own, or the tagged one another table has left free (327).
#pragma once

#include "storage/PostgresStatements.h"

#include <string>

namespace Strata::Core
{

	// The name an index on `Column` is kept under: Odoo's, or the tagged one of this table where another table holds
	// Odoo's; an index already made on the column is used again.
	std::string PostgresIndexName(FPostgresConnection& Connection, FStatements& Statements, const std::string& Table, const std::string& Column, bool bAnyPart);

	// The name a rule is kept under: Odoo's, or the tagged one of this table where another table holds Odoo's; a rule
	// already made for the table is used again.
	std::string PostgresRuleName(FPostgresConnection& Connection, FStatements& Statements, const std::string& Table, const std::string& Base);

} // namespace Strata::Core
