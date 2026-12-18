// The values that a write or create in progress gives computed fields.
#include "records/GivenValues.h"

namespace Strata::Core
{

	FGivenValues::FGiving::~FGiving()
	{
		for (const auto& [Model, Slot, Id] : Mine)
		{
			Values.Given[{Model, Slot}].erase(Id);
		}
	}

	void FGivenValues::FGiving::Protect(uint32_t Model, uint32_t Slot, const std::vector<st_id>& Ids)
	{
		Outdated.Remove(Model, Slot, Ids);
		for (const st_id Id : Ids)
		{
			if (Values.Given[{Model, Slot}].insert(Id).second)
			{
				Mine.emplace_back(Model, Slot, Id);
			}
		}
	}

} // namespace Strata::Core
