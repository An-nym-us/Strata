// The table of a document.
#pragma once

#include "documents/Pages.h"

namespace Strata::Documents
{

	// Draws the lines of `Part` under its headings, on as many pages as it takes; nothing where there are no lines.
	void DrawTable(IPaper& Paper, FPages& Pages, const FPart& Part);

} // namespace Strata::Documents
