// The front door of many databases (FrontDoor.h).
#include "databases/FrontDoor.h"

#include "databases/DatabaseNames.h"
#include "server/ServerReply.h"
#include "Strata/Sdk.h"

#include <algorithm>
#include <utility>

namespace Strata::Databases
{

	namespace
	{
		namespace Behind = Server::Behind;

		std::string ValueOf(const Server::FHeaders& In, const std::string& Name)
		{
			const auto Found = std::ranges::find(In, Name, &std::pair<std::string, std::string>::first);
			return Found == In.end() ? "" : Found->second;
		}

		// A file of a database's server, fetched a piece at a time while it is sent on. The person's right to it is asked with each.
		class FFileBehind
		{
		public:
			FFileBehind(std::shared_ptr<FDatabaseServer> InServer, std::string InPath, Server::FHeaders InWho)
				: Server(std::move(InServer)), Path(std::move(InPath)), Who(std::move(InWho))
			{
			}
			std::string Read(uint64_t At, size_t Most)
			{
				if (At < Begin || At >= Begin + Held.size()) // untested (always so): asking again gives the same bytes, only slower
				{
					Server::FReply Got = Server->Ask("GET", Path, "", Who, {{Behind::FileAt, std::to_string(At)}});
					if (Got.Status != 200) // untested: a file deleted while it is being sent
					{
						throw FError("its server answered " + std::to_string(Got.Status) + " in the middle of it");
					}
					Held = std::move(Got.Body);
					Begin = At;
				}
				return Held.substr(static_cast<size_t>(At - Begin), Most);
			}

		private:
			std::shared_ptr<FDatabaseServer> Server;
			std::string Path;
			Server::FHeaders Who;
			std::string Held;
			uint64_t Begin = 0;
		};

		class FAnswersOfDatabases : public Server::IAnswers
		{
		public:
			FAnswersOfDatabases(std::string InFilter, std::shared_ptr<FDatabaseServers> InServers, std::shared_ptr<FDatabaseManager> InManager)
				: Filter(std::move(InFilter)), Servers(std::move(InServers)), Manager(std::move(InManager))
			{
			}
			bool IsThere(const Server::FHeaders& In) override
			{
				return ServerFor(In) || HasManager(In);
			}
			bool IsKnown(const std::string& Path, const Server::FHeaders& In) override
			{
				if (IsForManager(Path, In))
				{
					return Manager->IsKnown(In);
				}
				const std::shared_ptr<FDatabaseServer> Server = ServerFor(In);
				return Server && Server->Ask("GET", Path, "", In, {{Behind::AsksWhether, "1"}}).Status == 204;
			}
			Server::FReply Answer(const std::string& Method, const std::string& Path, const std::string& Body, const Server::FHeaders& In) override
			{
				if (IsForManager(Path, In))
				{
					return Manager->Answer(Method, Path, Body, In);
				}
				const std::shared_ptr<FDatabaseServer> Server = ServerFor(In);
				if (!Server)
				{ // who may use the manager is told that it is the only thing here
					return Server::Problem(404, "there is nothing here", HasManager(In) ? "NoDatabaseHere" : "");
				}
				Server::FReply Reply = Server->Ask(Method, Path, Body, In);
				if (std::erase_if(Reply.Headers, [](const auto& One)
				{ return One.first == Behind::FileSize; }))
				{
					Reply.Read = [File = std::make_shared<FFileBehind>(Server, Path, In)](uint64_t At, size_t Most)
					{ return File->Read(At, Most); };
				}
				return Reply;
			}

		private:
			// review: the name is the one the edge read from the request and found the server's own; two databases never share an address.
			std::shared_ptr<FDatabaseServer> ServerFor(const Server::FHeaders& In)
			{
				return Servers->Of(NameByAddress(Filter, ValueOf(In, Server::HostName)));
			}

			bool HasManager(const Server::FHeaders& In) const
			{
				return Manager && Manager->IsFor(In);
			}
			// To anybody else it is a path like any other that leads nowhere.
			bool IsForManager(const std::string& Path, const Server::FHeaders& In) const
			{
				const std::string Place = Server::DatabasesPath;
				return (Path == Place || Path.starts_with(Place + "/")) && HasManager(In);
			}

			const std::string Filter;
			const std::shared_ptr<FDatabaseServers> Servers;
			const std::shared_ptr<FDatabaseManager> Manager;
		};
	} // namespace

	std::shared_ptr<Server::IAnswers> AnswersOfDatabases(std::string Filter, std::shared_ptr<FDatabaseServers> Servers, std::shared_ptr<FDatabaseManager> Manager)
	{
		return std::make_shared<FAnswersOfDatabases>(std::move(Filter), std::move(Servers), std::move(Manager));
	}

} // namespace Strata::Databases
