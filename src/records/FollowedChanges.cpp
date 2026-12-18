// What changed on followed fields in a transaction: what was before, and what is forgotten with records that are gone.
#include "records/FollowedChanges.h"

namespace Strata::Core
{

	void FFollowedChanges::ForgetRecords(uint32_t Model, const std::vector<st_id>& Ids)
	{
		for (auto Change = Waiting.lower_bound({Model, 0}); Change != Waiting.end() && Change->first.first == Model; ++Change)
		{
			for (const st_id Id : Ids)
			{
				Change->second.erase(Id);
			}
		}
	}

	const FVal* FFollowedChanges::Before(uint32_t Model, uint32_t Slot, st_id Id) const
	{
		const auto Field = Told->find({Model, Slot});
		if (Field == Told->end())
		{
			return nullptr;
		}
		const auto Was = Field->second.find(Id);
		return Was == Field->second.end() ? nullptr : &Was->second;
	}

} // namespace Strata::Core
