// What a view is checked for when it is saved, beside its changes finding their place.
#pragma once

#include <Strata/BaseModels.h>

namespace Strata::Core
{

	// Refuses a view that is not what its type says or asks its model for what that does not have. It is checked as a
	// client would get it: the whole of the view it changes, with the changes of every other.
	void CheckView(const FRecordset& View);

} // namespace Strata::Core
