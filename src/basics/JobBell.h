// The bell between those who save background jobs and the threads that wait for one. Neither knows the other.
#pragma once

#include <chrono>
#include <functional>

namespace Strata::Core::JobBell
{

	// A job was saved: whoever waits looks for it, here and on the other servers when somebody was given to tell them.
	void Ring();
	// Another server saved a job: whoever waits here looks for it.
	void RingHere();
	// Who tells the other servers (through Redis). It must not wait for anything: whoever saves a job waits for it.
	void TellOthersBy(std::function<void()> Teller);
	// Waits until there may be a job to take, this long at the most.
	void Wait(std::chrono::milliseconds Most);

} // namespace Strata::Core::JobBell
