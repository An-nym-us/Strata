// The compute methods that are running, and the fields refused to them.
#include "records/RunningMethods.h"
#include "records/Environment.h"

namespace Strata::Core
{

	FRunningMethods::FMarks FRunningMethods::Refuse(FMarks Marks)
	{
		for (const auto& [Cache, Undeclared] : Refused)
		{
			Cache->Abi.undeclared = nullptr;
		}
		std::swap(Refused, Marks);
		for (const auto& [Cache, Undeclared] : Refused)
		{
			Cache->Abi.undeclared = Undeclared;
		}
		return Marks;
	}

} // namespace Strata::Core
