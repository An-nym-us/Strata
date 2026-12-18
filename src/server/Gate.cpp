// The gate requests go through, so that a change of the apps can be alone (Gate.h).
#include "server/Gate.h"
#include "server/ServerReply.h"

namespace Strata::Server
{

	void FGate::Enter()
	{
		std::unique_lock Lock(Mutex);
		Moved.wait(Lock, [this]
		{ return !bAlone; });
		++Inside;
	}

	void FGate::Leave()
	{
		const std::lock_guard Lock(Mutex);
		--Inside;
		Moved.notify_all();
	}

	bool FGate::Alone()
	{
		const auto Until = std::chrono::steady_clock::now() + std::chrono::milliseconds(Patience);
		std::unique_lock Lock(Mutex);
		if (!Moved.wait_until(Lock, Until, [this]
		{ return !bAlone; })) // untested (always so): two changes get this far together only when they pass the gate in the same instant
		{
			return false; // untested: as above
		}
		bAlone = true;
		if (Moved.wait_until(Lock, Until, [this]
		{ return Inside == 0; }))
		{
			return true;
		}
		bAlone = false;
		Moved.notify_all();
		return false;
	}

	void FGate::Open()
	{
		const std::lock_guard Lock(Mutex);
		bAlone = false;
		Moved.notify_all();
	}

	bool FGate::IsTaken()
	{
		const std::lock_guard Lock(Mutex);
		return bAlone;
	}

	void FGate::SetPatience(int Milliseconds)
	{
		Patience = Milliseconds;
	}

	FGate& Gate()
	{
		static FGate One;
		return One;
	}

	thread_local bool FInside::bHere = false;

	FInside::FInside()
	{
		Gate().Enter();
		bHere = true;
	}

	FInside::~FInside()
	{
		bHere = false;
		Gate().Leave();
	}

	void FInside::WaitOutside(bool bAway)
	{
		if (!bHere)
		{
			return;
		}
		if (bAway)
		{
			Gate().Leave();
		}
		else
		{
			Gate().Enter();
		}
	}

	FAlone::FAlone()
	{
		if (!Gate().Alone())
		{
			RefuseRequest(503, "the server is busy with work that takes long, or somebody else is changing the apps: try again in a moment");
		}
	}

	FAlone::~FAlone()
	{
		Gate().Open();
	}

	void SetGatePatience(int Milliseconds)
	{
		Gate().SetPatience(Milliseconds);
	}

	bool IsChangeWaiting()
	{
		return Gate().IsTaken();
	}

} // namespace Strata::Server
