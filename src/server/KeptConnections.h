// Connections to another server that stay open between requests. Each is used by one request at a time.
#pragma once

#include "server/HttpLibrary.h"

#include <functional>
#include <memory>
#include <mutex>
#include <utility>
#include <vector>

namespace Strata::Server
{

	class FKeptConnections
	{
	public:
		// `Make`: opens one more, set up as it has to be.
		explicit FKeptConnections(std::function<std::unique_ptr<httplib::Client>()> InMake)
			: Make(std::move(InMake))
		{
		}
		std::unique_ptr<httplib::Client> TakeOne()
		{
			{
				const std::lock_guard Lock(Mutex);
				if (!Free.empty()) // untested (never so): each request would make a connection of its own, and take longer
				{
					std::unique_ptr<httplib::Client> Out = std::move(Free.back());
					Free.pop_back();
					return Out;
				}
			}
			return Make();
		}
		// One whose request went well is used again; any other is let go of.
		void GiveBack(std::unique_ptr<httplib::Client> One)
		{
			const std::lock_guard Lock(Mutex);
			Free.push_back(std::move(One)); // untested: without it, each request makes a connection of its own
		}

	private:
		std::function<std::unique_ptr<httplib::Client>()> Make;
		std::mutex Mutex;
		std::vector<std::unique_ptr<httplib::Client>> Free;
	};

} // namespace Strata::Server
