// Requests run side by side. Installing, upgrading or removing an app changes tables and classes
// under all of them, so it runs alone: it waits until those that are being answered are done, and
// the ones that come meanwhile wait at the gate for it. Nobody is turned away or logged out.
#pragma once
#include "Strata/Server.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>

namespace Strata::Server
{

	class FGate
	{
	public:
		void Enter();
		void Leave();
		// False when the others are not done in time (SetPatience): a long job, or somebody else who is changing the apps.
		bool Alone();
		// Whoever was alone is done: the others come in again.
		void Open();
		// Whether somebody is alone inside, or waits to be.
		bool IsTaken();
		void SetPatience(int Milliseconds);

	private:
		std::mutex Mutex;
		std::condition_variable Moved;
		int Inside = 0;
		bool bAlone = false;
		std::atomic<int> Patience{GatePatience}; // milliseconds
	};

	// The one of this server.
	FGate& Gate();

	// Work that goes on beside other work: a request, a scheduled job.
	class FInside
	{
	public:
		FInside();
		~FInside();
		FInside(const FInside&) = delete;
		FInside& operator=(const FInside&) = delete;

		// An attempt to log in that sleeps out its delay is not inside meanwhile: a stranger who guesses passwords
		// would keep the apps from being changed, and everyone behind that change waiting.
		static void WaitOutside(bool bAway);

	private:
		static thread_local bool bHere; // this thread is inside
	};

	// A change of the apps, alone for as long as this lives. Making one refuses the request when the others are not done in time.
	class FAlone
	{
	public:
		FAlone();
		~FAlone();
		FAlone(const FAlone&) = delete;
		FAlone& operator=(const FAlone&) = delete;
	};

} // namespace Strata::Server
