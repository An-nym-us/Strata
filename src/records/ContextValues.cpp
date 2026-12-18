// The context of an environment: which of the values given for a name is in force.
#include "records/ContextValues.h"

namespace Strata::Core
{

	const FVal* FContextValues::Find(st_name Key) const
	{
		for (auto Frame = Frames.rbegin(); Frame != Frames.rend(); ++Frame)
		{
			for (const auto& [Name, Value] : *Frame)
			{
				if (IsSameName(Name, Key))
				{
					return &Value;
				}
			}
		}
		return nullptr;
	}

} // namespace Strata::Core
