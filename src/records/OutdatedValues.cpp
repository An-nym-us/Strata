// The stored computed values that are out of date: noted, and taken to be worked out.
#include "records/OutdatedValues.h"

namespace Strata::Core
{

	std::vector<st_id> FOutdatedValues::Add(uint32_t Model, uint32_t Slot, const std::vector<st_id>& Ids)
	{
		std::set<st_id>& Field = Waiting[{Model, Slot}];
		std::vector<st_id> News;
		for (const st_id Id : Ids)
		{
			if (Field.insert(Id).second)
			{
				News.push_back(Id);
			}
		}
		return News;
	}

	void FOutdatedValues::Remove(uint32_t Model, uint32_t Slot, const std::vector<st_id>& Ids)
	{
		if (const auto Field = Waiting.find({Model, Slot}); Field != Waiting.end())
		{
			for (const st_id Id : Ids)
			{
				Field->second.erase(Id);
			}
		}
	}

	void FOutdatedValues::Remove(uint32_t Model, uint32_t Slot, st_id Id)
	{
		if (const auto Field = Waiting.find({Model, Slot}); Field != Waiting.end())
		{
			Field->second.erase(Id);
		}
	}

	std::vector<st_id> FOutdatedValues::Take(uint32_t Model, uint32_t Slot)
	{
		const auto Field = Waiting.extract({Model, Slot});
		return Field ? std::vector<st_id>(Field.mapped().begin(), Field.mapped().end()) : std::vector<st_id>();
	}

	std::optional<FOutdatedValues::FWaiting> FOutdatedValues::TakeNext()
	{
		if (Waiting.empty())
		{
			return std::nullopt;
		}
		const auto [Model, Slot] = Waiting.begin()->first;
		return FWaiting{Model, Slot, Take(Model, Slot)};
	}

	const std::set<st_id>* FOutdatedValues::Find(uint32_t Model, uint32_t Slot) const
	{
		const auto Field = Waiting.find({Model, Slot});
		return Field == Waiting.end() || Field->second.empty() ? nullptr : &Field->second; // untested (without "Field->second.empty()"): none waiting is asked after one by one, and found to be none
	}

} // namespace Strata::Core
