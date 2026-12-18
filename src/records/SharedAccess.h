// What was worked out of users' access and read of the settings and of the big deletes under way, shared by all environments of this process until a change
// makes it old.
#pragma once

#include <Strata/Abi.h>

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <utility>

namespace Strata::Core
{

	struct FAccessPlan;
	struct FSettings;
	struct FDeletionsUnderWay;

	class FSharedAccess
	{
	public:
		// Goes up when a committed transaction of this process changed an access table or a setting, or the apps changed:
		// what was worked out before is not used again. Of others' changes the database tells (FTransaction::NotedChanges).
		uint64_t Generation() const
		{
			return Changes.load();
		}
		void NoteChange()
		{
			++Changes;
		}

		// The latest there is, to be used only if it still holds; null: none was worked out yet.
		std::shared_ptr<const FAccessPlan> PlanOf(st_id Uid) const
		{
			const std::lock_guard Lock(Mutex);
			const auto Known = Plans.find(Uid);
			return Known == Plans.end() ? nullptr : Known->second;
		}
		void KeepPlan(st_id Uid, std::shared_ptr<const FAccessPlan> Plan)
		{
			const std::lock_guard Lock(Mutex);
			Plans[Uid] = std::move(Plan);
		}
		std::shared_ptr<const FSettings> Settings() const
		{
			const std::lock_guard Lock(Mutex);
			return LatestSettings;
		}
		void KeepSettings(std::shared_ptr<const FSettings> Settings)
		{
			const std::lock_guard Lock(Mutex);
			LatestSettings = std::move(Settings);
		}
		std::shared_ptr<const FDeletionsUnderWay> Deletions() const
		{
			const std::lock_guard Lock(Mutex);
			return LatestDeletions;
		}
		void KeepDeletions(std::shared_ptr<const FDeletionsUnderWay> Deletions)
		{
			const std::lock_guard Lock(Mutex);
			LatestDeletions = std::move(Deletions); // untested: without it everyone reads them for themselves, which only takes longer
		}

	private:
		std::atomic<uint64_t> Changes{1};
		mutable std::mutex Mutex;                                            // of what follows
		std::unordered_map<st_id, std::shared_ptr<const FAccessPlan>> Plans; // by user
		std::shared_ptr<const FSettings> LatestSettings;
		std::shared_ptr<const FDeletionsUnderWay> LatestDeletions;
	};

} // namespace Strata::Core
