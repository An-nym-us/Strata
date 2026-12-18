// The stored computed values that are out of date in a transaction, by field: each is worked out when it is read, before a
// search, and at the latest before the commit.
#pragma once

#include <Strata/Abi.h>

#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <utility>
#include <vector>

namespace Strata::Core
{

	class FOutdatedValues
	{
	public:
		// A field, and the records whose value of it waits.
		struct FWaiting
		{
			uint32_t Model, Slot;
			std::vector<st_id> Ids;
		};

		// Gives those of the records that did not wait already.
		std::vector<st_id> Add(uint32_t Model, uint32_t Slot, const std::vector<st_id>& Ids);
		void Add(uint32_t Model, uint32_t Slot, st_id Id)
		{
			Waiting[{Model, Slot}].insert(Id);
		}
		// These have a value again, or are gone.
		void Remove(uint32_t Model, uint32_t Slot, const std::vector<st_id>& Ids);
		void Remove(uint32_t Model, uint32_t Slot, st_id Id);
		// Whoever takes them works them out.
		std::vector<st_id> Take(uint32_t Model, uint32_t Slot);
		std::optional<FWaiting> TakeNext();
		// The records that wait for this field; null when none does.
		const std::set<st_id>* Find(uint32_t Model, uint32_t Slot) const;
		bool Has(uint32_t Model, uint32_t Slot, st_id Id) const
		{
			const std::set<st_id>* const Ids = Find(Model, Slot);
			return Ids && Ids->contains(Id);
		}
		// What they were worked out from was taken back.
		void Forget()
		{
			Waiting.clear();
		}

	private:
		std::map<std::pair<uint32_t, uint32_t>, std::set<st_id>> Waiting; // (model index, field slot): the records
	};

} // namespace Strata::Core
