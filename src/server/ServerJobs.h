// What the server has to do with background jobs: the threads that run them, and requests that are kept to be
// carried out as one (a big import).
#pragma once
#include "server/ServerRequest.h"

#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace Strata::Server
{

	// The threads that run background jobs, from when this is made until it goes: one that plans what is scheduled and
	// says that the running jobs live, and `Workers` that run them. Jobs that are not done when it goes start over later.
	class FJobThreads
	{
	public:
		// `Hourly`: what else is to be done once an hour.
		FJobThreads(int EverySeconds, int Workers, std::function<void()> Hourly);
		~FJobThreads();
		FJobThreads(const FJobThreads&) = delete;
		FJobThreads& operator=(const FJobThreads&) = delete;
		// For tests: how long the server lets pass between two rounds of the hourly work, in place of an hour.
		static void SetHourlyWorkAfter(int64_t Seconds);
		// For tests: how long a worker with nothing to do waits before it looks again unasked, in place of five seconds. A
		// test that sets it long sees whether the worker is told (315).
		static void SetLookAgainAfter(int64_t Seconds);

	private:
		// Waits; true: it is time to stop.
		bool Pause(int Milliseconds);
		void Plan(int EverySeconds, const std::function<void()>& Hourly);
		void Work(bool bListens);

		std::mutex Mutex;
		std::condition_variable Stopped;
		bool bStop = false;
		std::vector<std::thread> Threads;
	};

	// Has a request run as a background job, under a name that says to people what is done: {"job": id}. `Path`: what
	// the request is, "/import" or "/export".
	FJson KeepForLater(FRequest& ClientRequest, FModelClass* Model, const char* Path, const std::string& Name, const FJson& In);

	// Runs one thing the server does by itself, and tells what went wrong with it.
	void TryJob(const std::function<void(std::string&)>& Job);

} // namespace Strata::Server
