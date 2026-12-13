// The remote interface: JSON over HTTP. See Strata/Server.h for the requests.
//
// Everything a client sends is checked against the models before it reaches
// them: names are looked up, never added, and each value is converted to the
// type its field or method argument has. The parts are in the Server*.cpp files beside this one.
#ifdef _WIN32
#	ifndef NOMINMAX
#		define NOMINMAX
#	endif
#endif
#include <httplib.h>

#include "ServerParts.h"

namespace Strata::Server
{

	namespace
	{

		// "localhost", "127.0.0.1:8700", "[::1]:8700": this computer, with or without a port.
		bool LocalAuthority(const std::string& Given)
		{
			const std::string Address = Lower(Given);
			std::string Name, Rest;
			if (!Address.empty() && Address[0] == '[')
			{
				const size_t End = Address.find(']');
				if (End == std::string::npos)
				{
					return false;
				}
				Name = Address.substr(0, End + 1);
				Rest = Address.substr(End + 1);
			}
			else
			{
				const size_t End = Address.find(':');
				Name = Address.substr(0, End);
				Rest = End == std::string::npos ? "" : Address.substr(End);
			}
			if (Name != "localhost" && Name != "127.0.0.1" && Name != "[::1]")
			{
				return false;
			}
			if (Rest.empty())
			{
				return true;
			}
			if (Rest[0] != ':' || Rest.size() < 2 || Rest.size() > 6)
			{
				return false;
			}
			return std::all_of(Rest.begin() + 1, Rest.end(), [](unsigned char Ch)
			{ return std::isdigit(Ch) != 0; });
		}

		bool LocalOrigin(const std::string& Origin)
		{
			for (const char* Scheme : {"http://", "https://"})
			{
				if (Origin.rfind(Scheme, 0) == 0)
				{
					return LocalAuthority(Origin.substr(std::strlen(Scheme)));
				}
			}
			return false;
		}

		bool LocalAddress(const std::string& Address)
		{
			return Address == "127.0.0.1" || Address == "localhost" || Address == "::1";
		}

		void Send(httplib::Response& Res, const FReply& Reply)
		{
			Res.status = Reply.Status;
			for (const auto& [Name, Value] : Reply.Headers)
			{ // cookies, and when to try again
				Res.set_header(Name, Value);
			}
			Res.set_header("X-Content-Type-Options", "nosniff"); // JSON is JSON, whatever a browser thinks it looks like
			Res.set_header("Cache-Control", "no-store");         // answers hold records: no cache keeps them
			Res.set_content(Reply.Body, "application/json");
		}

	} // namespace

	std::string FReply::Header(const std::string& Name) const
	{
		for (const auto& [Key, Value] : Headers)
		{
			if (Lower(Key) == Lower(Name))
			{
				return Value;
			}
		}
		return std::string();
	}

	std::vector<std::string> Paths()
	{
		std::vector<std::string> Out{"/api"};
		for (const auto& [First, Rest] : Top())
		{
			for (const std::string& More : Rest)
			{
				Out.push_back("/api/" + First + More);
			}
		}
		for (const std::string& Action : BuiltIn())
		{
			Out.push_back("/api/models/<model>/" + Action);
		}
		for (const std::string& More : Session::Known())
		{
			Out.push_back("/api/session" + (More.empty() ? "" : "/" + More));
		}
		return Out;
	}

	void SetGatePatience(int Milliseconds)
	{
		GPatience = Milliseconds;
	}

	FReply Handle(const std::string& Method, const std::string& Path, const std::string& Body, const FHeaders& In)
	{
		try
		{
			if (Core::NestedDeeperThan(Body, Core::DeepestJson))
			{ // the functions that read a request call themselves once per level (values inside commands inside values)
				return Problem(400, "the request body is nested more than " + std::to_string(Core::DeepestJson) + " deep");
			}
			// Every request is somebody's. Only the session routes can be reached without
			// being logged in, and a user who must choose a new password reaches nothing else.
			const std::vector<std::string> Parts = SplitPath(Path);
			Core::Auth::OnWaiting = &StepOut;
			std::optional<FInside> Inside(std::in_place);
			if (Parts.size() >= 2 && Parts[0] == "api" && Parts[1] == "session")
			{
				return Session::Route(Method, Parts, Body, In);
			}
			if (Parts.empty() || Parts[0] != "api")
			{
				return Problem(404, "nothing lives here; the interface is under /api");
			}
			const Core::Auth::FWho Who = Session::Identify(In);
			if (!Who.Uid)
			{
				return Session::LoginFirst();
			}
			if (Who.bMustChange)
			{
				return Session::ChangeFirst();
			}
			const bool bApps = Parts.size() > 2 && Parts[1] == "apps";
			if (bApps)
			{ // it goes in by itself, and then waits until nobody is inside
				Inside.reset();
			}
			FReply Out = bApps ? ChangeApps(Who, Method, Parts, Body) : Route(Who, Method, Path, Body);
			// untested (always so; never so): whoever is inside goes out and in again; outside, only the cookie is made
			if (bApps)
			{
				Inside.emplace(); // untested: see above
			}
			Session::Renew(Out, Who, In);
			return Out;
		}
		catch (const FProblem& Refusal)
		{
			return Problem(Refusal.Status, Refusal.Message);
		}
		catch (const FAccessError& Exception)
		{ // Odoo's AccessError: the user may not do this
			return Problem(403, Exception.what());
		}
		catch (const FError& Exception)
		{ // a model refused: a missing value, a delete rule, an app's own check
			return Problem(422, Exception.what());
		}
		catch (const FJson::exception&)
		{
			return Problem(400, "the request is not shaped the way this action expects");
		}
		catch (const std::exception& Exception)
		{
			std::cerr << "strata server: " << Method << " " << Path << " failed: " << Exception.what() << "\n";
			return Problem(500, "the server could not carry out the request");
		}
		catch (...)
		{
			return Problem(500, "the server could not carry out the request");
		}
	}

	struct FServer::FImpl
	{
		httplib::Server Http;
		std::thread Thread;
		int Port = 0;
		// The scheduled jobs, when StartJobs() was called.
		std::thread Jobs;
		std::mutex JobsMu;
		std::condition_variable JobsWake;
		bool bJobsStop = false;
		std::string Client; // the folder of pages ServeClient() was given
	};

	FServer::FServer()
		: Impl(std::make_unique<FImpl>())
	{
	}

	FServer::~FServer()
	{
		Stop();
	}

	int FServer::Port() const
	{
		return Impl->Port;
	}

	bool FServer::Start(const std::string& Address, int Port, std::string& Err)
	{
		if (Impl->Thread.joinable())
		{
			Err = "the server is already running";
			return false;
		}
		if (!LocalAddress(Address))
		{
			Err = "Strata has no encrypted connections (HTTPS) yet, so the server only listens on this computer: use 127.0.0.1";
			return false;
		}
		if (!Core::Crypto::SelfTest(Err))
		{
			Err = "the server does not start: " + Err;
			return false;
		}
		Host::Api(); // the runtime is up before the first request arrives
		httplib::Server& Http = Impl->Http;
		Http.set_payload_max_length(size_t(32) * 1024 * 1024); // room for a large batch
		// A login attempt that waits out a wrong password holds its thread asleep, and at most
		// 2 * MostWaiting do at once: that many threads are added, so they are never all there are.
		Http.new_task_queue = []
		{
			return new httplib::ThreadPool(CPPHTTPLIB_THREAD_POOL_COUNT + 2 * Core::Auth::MostWaiting);
		};

		Http.set_pre_routing_handler([](const httplib::Request& Req, httplib::Response& Res)
		{
			using FResult = httplib::Server::HandlerResponse;
			// A web page on another site can make the browser send requests here. Those are refused:
			// by the name the request was addressed to, and by the site the page came from.
			if (!LocalAuthority(Req.get_header_value("Host")))
			{
				Send(Res, Problem(403, "this server only answers requests addressed to this computer"));
				return FResult::Handled;
			}
			const std::string Origin = Req.get_header_value("Origin");
			if (!Origin.empty())
			{
				if (!LocalOrigin(Origin))
				{
					Send(Res, Problem(403, "requests made by pages of other websites are refused"));
					return FResult::Handled;
				}
				Res.set_header("Access-Control-Allow-Origin", Origin);
				Res.set_header("Vary", "Origin");
			}
			if (Req.method == "OPTIONS")
			{ // a browser asking whether a page served from this computer may call
				Res.set_header("Access-Control-Allow-Methods", "GET, POST, OPTIONS");
				Res.set_header("Access-Control-Allow-Headers", "Content-Type");
				Res.set_header("Access-Control-Max-Age", "600");
				Res.status = 204;
				return FResult::Handled;
			}
			if (Req.method == "POST" && Lower(Req.get_header_value("Content-Type")).rfind("application/json", 0) != 0)
			{
				Send(Res, Problem(415, "send the request body as JSON, with the header Content-Type: application/json"));
				return FResult::Handled;
			}
			return FResult::Unhandled;
		});
		if (!Impl->Client.empty())
		{ // the web client's pages: files are looked for first, so /api stays what it is
			Http.set_mount_point("/", Impl->Client);
			Http.set_file_request_handler([](const httplib::Request& Req, httplib::Response& Res)
			{
				// What the browser may do with the client's pages: run only the scripts that came from this
				// server (so text that reached a screen can never run as code), load nothing from elsewhere,
				// send what it reads to nowhere else, and never show the pages inside another site's frame.
				Res.set_header("Content-Security-Policy", "default-src 'self'; script-src 'self'; style-src 'self' 'unsafe-inline'; img-src 'self' data:; "
				                                          "connect-src 'self'; object-src 'none'; base-uri 'none'; form-action 'self'; frame-ancestors 'none'");
				Res.set_header("X-Content-Type-Options", "nosniff");
				Res.set_header("X-Frame-Options", "DENY");
				Res.set_header("Referrer-Policy", "no-referrer");
				// The page names its scripts by their content, so they may be kept; the page itself is asked for each time,
				// or a browser would go on showing the client as it was before it was built again.
				if (Req.path.rfind("/assets/", 0) != 0)
				{
					Res.set_header("Cache-Control", "no-cache");
				}
			});
		}
		const auto Serve = [](const httplib::Request& Req, httplib::Response& Res)
		{
			FHeaders In;
			for (const char* Name : {"Cookie", "Authorization"})
			{
				if (Req.has_header(Name))
				{
					In.emplace_back(Name, Req.get_header_value(Name));
				}
			}
			Send(Res, Handle(Req.method, Req.path, Req.body, In));
		};
		Http.Get(".*", Serve);
		Http.Post(".*", Serve);
		Http.set_error_handler([](const httplib::Request&, httplib::Response& Res)
		{
			if (Res.body.empty())
			{
				Send(Res, Problem(Res.status, Res.status == 413 ? "the request is too large" : Res.status == 404 ? "nothing lives here; the interface is under /api"
				                                                                                                 : "the request could not be handled"));
			}
		});

		Impl->Port = Port ? (Http.bind_to_port(Address, Port) ? Port : -1) : Http.bind_to_any_port(Address);
		if (Impl->Port <= 0)
		{
			Impl->Port = 0;
			Err = "could not listen on " + Address + (Port ? ":" + std::to_string(Port) : "") + " (is another program using that port?)";
			return false;
		}
		Impl->Thread = std::thread([this]
		{ Impl->Http.listen_after_bind(); });
		Http.wait_until_ready();
		return true;
	}

	bool FServer::ServeClient(const std::string& Folder, std::string& Err)
	{
		if (Impl->Thread.joinable())
		{
			Err = "the pages to serve are named before the server starts";
			return false;
		}
		if (!std::ifstream(Folder + "/index.html").good())
		{
			Err = "there is no index.html in " + Folder + " (build the web client first: npm run build, in the client folder)";
			return false;
		}
		Impl->Client = Folder;
		return true;
	}

	void FServer::StartJobs(int EverySeconds)
	{
		if (Impl->Jobs.joinable())
		{
			return;
		}
		Impl->bJobsStop = false;
		Impl->Jobs = std::thread([this, EverySeconds]
		{
			std::unique_lock Lock(Impl->JobsMu);
			int64_t Waited = 0;
			while (!Impl->JobsWake.wait_for(Lock, std::chrono::seconds(EverySeconds), [this]
			{ return Impl->bJobsStop; }))
			{
				Lock.unlock();
				std::string Problems;
				try
				{
					const FInside Inside;
					Host::RunDueJobs(Problems);
					Waited += EverySeconds;
					if (Waited >= 3600)
					{ // once an hour: wizards' records that nobody needs any more
						Waited = 0;
						Host::Vacuum(3600);
					}
				}
				catch (const std::exception& Exception)
				{
					Problems = Exception.what();
				}
				if (!Problems.empty())
				{
					std::fprintf(stderr, "[strata error] %s\n", Problems.c_str());
				}
				Lock.lock();
			}
		});
	}

	void FServer::Wait()
	{
		if (Impl->Thread.joinable())
		{
			Impl->Thread.join();
		}
		if (Impl->Jobs.joinable())
		{
			{
				std::lock_guard Lock(Impl->JobsMu);
				Impl->bJobsStop = true;
			}
			Impl->JobsWake.notify_all();
			Impl->Jobs.join();
		}
	}

	void FServer::RequestStop()
	{
		Impl->Http.stop();
	}

	void FServer::Stop()
	{
		RequestStop();
		Wait();
	}

	FReply Request(const std::string& Address, int Port, const std::string& Method, const std::string& Path, const std::string& Body,
	               const FHeaders& Headers, const std::string& ContentType)
	{
		FReply Out;
		httplib::Client Client(Address, Port);
		Client.set_connection_timeout(5, 0);
		Client.set_read_timeout(60, 0);
		httplib::Headers Sent;
		for (const auto& [Key, Value] : Headers)
		{
			Sent.emplace(Key, Value);
		}
		const httplib::Result Result = Method == "GET"       ? Client.Get(Path, Sent)
		                               : Method == "OPTIONS" ? Client.Options(Path, Sent)
		                                                     : Client.Post(Path, Sent, Body, ContentType);
		if (!Result)
		{
			Out.Status = 0;
			Out.Body = httplib::to_string(Result.error());
			return Out;
		}
		Out.Status = Result->status;
		Out.Body = Result->body;
		for (const auto& [Key, Value] : Result->headers)
		{
			Out.Headers.emplace_back(Key, Value);
		}
		return Out;
	}

} // namespace Strata::Server
