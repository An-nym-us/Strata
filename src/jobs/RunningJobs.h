// The jobs that run on this server's threads: how far each is, and whether it is to stop.
#pragma once
#include "Strata/Host.h"
#include "records/Environment.h"

#include <Strata/Sdk.h>

#include <atomic>
#include <cstdint>
#include <memory>

namespace Strata::Core::Jobs
{

	// An environment of the system's own, for what is written down of a job beside the job's own work.
	struct FSystemEnv
	{
		Host::FEnvPtr Handle = Host::NewEnv();
		Strata::FEnv Env{Handle.get()};
		// The time by the database's clock: whether a job is lost is judged by one clock for every server (problem 299).
		FDatetimeValue DatabaseNow() const;
		FRecordset Job(st_id Id) const
		{
			return Env["ir.job"].Browse({Id});
		}
	};

	// A job that runs on a thread of this server.
	class FRunningJob
	{
	public:
		// `InTakes`: which taking of the job this is (FTaken::Takes); a later one is another server's.
		FRunningJob(st_id InId, int64_t InTakes)
			: Id(InId), Takes(InTakes)
		{
		}

		// The job this thread runs; none outside of one.
		static FRunningJob* OnThisThread();

		int64_t DoneCount() const
		{
			return Done;
		}
		int64_t TotalCount() const
		{
			return Total;
		}
		// Whether somebody wants it stopped.
		bool IsToStop() const
		{
			return bStop;
		}
		// Whether it stopped halfway, for that or because the server has something else to do first.
		bool HasGivenUp() const
		{
			return bGaveUp;
		}
		// Whether another server runs it now.
		bool IsLost() const
		{
			return bLost;
		}
		void MarkLost()
		{
			bLost = true;
		}
		// Whether another try would only be refused again.
		bool IsOfNoUse() const
		{
			return bNoUse;
		}
		void MarkNoUse()
		{
			bNoUse = true;
		}

		// How far it is. Throws when it is to stop; `bInterrupted`: all that run here are.
		void NoteProgress(int64_t InDone, int64_t InTotal, bool bInterrupted);
		// Writes down how far it is where that is news, and that it lives; learns whether somebody wants it stopped. Nothing
		// when its row went or is another server's now: its end finds that out (problem 293).
		void Beat(const FSystemEnv& System, int64_t Moment);

		// The job is this thread's, and one of those Beat() speaks for, for as long as this lives.
		class FTurn
		{
		public:
			explicit FTurn(const std::shared_ptr<FRunningJob>& Job);
			~FTurn();
			FTurn(const FTurn&) = delete;
			FTurn& operator=(const FTurn&) = delete;

		private:
			const st_id Id;
		};

	private:
		static constexpr int SeenEverySeconds = 30;

		const st_id Id;
		const int64_t Takes;
		std::atomic<int64_t> Done{0}, Total{0};
		std::atomic<bool> bStop{false};
		bool bGaveUp = false;
		bool bLost = false;
		bool bNoUse = false;
		int64_t Written = 0, SeenAt = 0; // what Beat() last wrote: how far, and when
	};

} // namespace Strata::Core::Jobs
