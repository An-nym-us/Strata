// The compute methods that are running in an environment, one called in the middle of another, with what each has set, and
// what may not be read while they run.
#pragma once

#include <Strata/Abi.h>

#include <cstdint>
#include <map>
#include <utility>
#include <vector>

namespace Strata::Core
{

	struct FCache;
	struct FModelClass;

	class FRunningMethods
	{
	public:
		using FAssigned = std::map<uint32_t, std::vector<st_id>>; // field slot -> records it has set
		struct FRun
		{
			const FModelClass* ModelClass;
			uint32_t Method, Slot; // none (0) for a related field, which no method works out; the field it was called for
			FAssigned Assigned;
		};

		void Begin(const FModelClass* ModelClass, uint32_t Method, uint32_t Slot)
		{
			Running.push_back(FRun{ModelClass, Method, Slot, {}});
		}
		// The innermost one is done. Gives what it has set.
		FAssigned End()
		{
			FAssigned Assigned = std::move(Running.back().Assigned);
			Running.pop_back();
			return Assigned;
		}
		FRun& Innermost()
		{
			return Running.back();
		}
		const FRun& Innermost() const
		{
			return Running.back();
		}
		// The innermost one that works this field out, with the compute method `Method`; null when none does.
		FRun* Find(const FModelClass* ModelClass, uint32_t Slot, uint32_t Method)
		{
			for (auto Run = Running.rbegin(); Run != Running.rend(); ++Run)
			{
				if (Run->ModelClass == ModelClass && (Run->Slot == Slot || (Run->Method && Run->Method == Method)))
				{
					return &*Run;
				}
			}
			return nullptr;
		}

		// By cache, a mark for each field that the running method reads without saying so (FModelClass::Undeclared).
		using FMarks = std::vector<std::pair<FCache*, const uint8_t*>>;
		// From now on an app is refused these fields and no others. Gives the ones refused until now.
		FMarks Refuse(FMarks Marks);

	private:
		std::vector<FRun> Running; // the innermost last
		FMarks Refused;            // the caches whose `undeclared` is set, and to what
	};

} // namespace Strata::Core
