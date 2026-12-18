// Screens as apps describe them: the methods that give them out and check them.
#pragma once

#include "views/ViewTexts.h"
#include "views/XmlShape.h"

namespace Strata::Core
{

	struct FAppDef;

	// get_view on every model, and the check a view goes through when it is saved.
	void DefineViewMethods(FAppDef& App);

} // namespace Strata::Core
