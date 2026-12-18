// The bell between those who save background jobs and the threads that wait for one.
#include "basics/JobBell.h"

#include <condition_variable>
#include <cstdint>
#include <mutex>

namespace Strata::Core::JobBell
{

	namespace
	{
		std::mutex GMutex;
		std::condition_variable GRung;
		uint64_t GRings = 0;           // how often somebody called
		std::function<void()> GTeller; // none: there are no other servers, or nobody to tell them
	} // namespace

	void Ring()
	{
		RingHere();
		std::function<void()> Tell;
		{
			const std::lock_guard Lock(GMutex);
			Tell = GTeller;
		}
		if (Tell)
		{
			Tell();
		}
	}

	void TellOthersBy(std::function<void()> Teller)
	{
		const std::lock_guard Lock(GMutex);
		GTeller = std::move(Teller);
	}

	void RingHere()
	{
		{
			const std::lock_guard Lock(GMutex);
			++GRings;
		}
		GRung.notify_all();
	}

	void Wait(std::chrono::milliseconds Most)
	{
		thread_local uint64_t Heard = 0; // each thread hears every call for itself: the one that only listens must not take it from the others
		std::unique_lock Lock(GMutex);
		GRung.wait_for(Lock, Most, []
		{ return GRings != Heard; });
		Heard = GRings;
	}

} // namespace Strata::Core::JobBell
