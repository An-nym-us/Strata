// The values that a write or create in progress gives computed fields which a person may overwrite (FField::bOverwritable):
// while it goes on, nothing else it changes has them worked out again. What changes afterwards does.
#pragma once

#include "records/OutdatedValues.h"

#include <cstdint>
#include <map>
#include <set>
#include <tuple>
#include <utility>
#include <vector>

namespace Strata::Core
{

	class FGivenValues
	{
	public:
		// The records whose value of this field was given; null when none was.
		const std::set<st_id>* Find(uint32_t Model, uint32_t Slot) const
		{
			const auto Field = Given.find({Model, Slot});
			return Field == Given.end() ? nullptr : &Field->second;
		}

		// One write or create, for as long as it lives.
		class FGiving
		{
		public:
			FGiving(FGivenValues& Of, FOutdatedValues& InOutdated)
				: Values(Of), Outdated(InOutdated)
			{
			}
			~FGiving();
			// These records were given a value: it does not wait to be worked out any more, and is not while this lives.
			void Protect(uint32_t Model, uint32_t Slot, const std::vector<st_id>& Ids);
			FGiving(const FGiving&) = delete;
			FGiving& operator=(const FGiving&) = delete;

		private:
			FGivenValues& Values;
			FOutdatedValues& Outdated;
			std::vector<std::tuple<uint32_t, uint32_t, st_id>> Mine; // model, slot and record: not those a write around this one gave
		};

	private:
		std::map<std::pair<uint32_t, uint32_t>, std::set<st_id>> Given; // (model index, field slot): the records
	};

} // namespace Strata::Core
