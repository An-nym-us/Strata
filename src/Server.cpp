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

#include "Agents.h"
#include "Certificate.h"
#include "ServerParts.h"

namespace Strata::Server
{

	namespace
	{

		// The name in "localhost", "127.0.0.1:8700" or "[::1]:8700", in small letters and without brackets; empty when it
		// is written in no such way.
		std::string NameOfAuthority(const std::string& Given)
		{
			const std::string Address = Lower(Given);
			const bool bBrackets = Address.starts_with('[');
			const size_t End = bBrackets ? Address.find(']') : Address.find(':');
			if (bBrackets && End == std::string::npos)
			{
				return {};
			}
			const std::string Rest = End == std::string::npos ? "" : Address.substr(End + (bBrackets ? 1 : 0));
			const bool bPort = Rest.size() > 1 && Rest.size() <= 6 && Rest[0] == ':' && std::all_of(Rest.begin() + 1, Rest.end(), [](unsigned char Character)
			{ return std::isdigit(Character) != 0; });
			if (!Rest.empty() && !bPort)
			{
				return {};
			}
			return bBrackets ? Address.substr(1, End - 1) : Address.substr(0, End);
		}

		bool LocalAddress(const std::string& Address)
		{
			return Address == "127.0.0.1" || Address == "localhost" || Address == "::1";
		}

		bool LocalOrigin(const std::string& Origin)
		{
			for (const char* Scheme : {"http://", "https://"})
			{
				if (Origin.rfind(Scheme, 0) == 0)
				{
					return LocalAddress(NameOfAuthority(Origin.substr(std::strlen(Scheme))));
				}
			}
			return false;
		}

		void SendReply(httplib::Response& HttpResponse, const FReply& Reply)
		{
			HttpResponse.status = Reply.Status;
			for (const auto& [Name, Value] : Reply.Headers)
			{ // cookies, and when to try again
				HttpResponse.set_header(Name, Value);
			}
			HttpResponse.set_header("X-Content-Type-Options", "nosniff"); // JSON is JSON, whatever a browser thinks it looks like
			HttpResponse.set_header("Cache-Control", "no-store");         // answers hold records: no cache keeps them
			HttpResponse.set_content(Reply.Body, "application/json");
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
		for (const auto& [First, Rest] : KnownPaths())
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

	bool IsChangeWaiting()
	{
		return GGate.IsTaken();
	}

	// The answer to one request, or what went wrong with it thrown.
	static FReply Answer(const std::string& Method, const std::string& Path, const std::string& Body, const FHeaders& In)
	{
		if (Core::NestedDeeperThan(Body, Core::DeepestJson))
		{ // the functions that read a request call themselves once per level (values inside commands inside values)
			return Problem(400, "the request body is nested more than " + std::to_string(Core::DeepestJson) + " deep");
		}
		// Every request is somebody's. Only the session routes can be reached without
		// being logged in, and a user who must choose a new password reaches nothing else.
		const std::vector<std::string> Parts = SplitPath(Path);
		Core::Auth::OnWaiting = &WaitOutsideTheGate;
		std::optional<FInside> Inside(std::in_place);
		if (Parts.size() >= 2 && Parts[0] == "api" && Parts[1] == "session")
		{
			return Session::Route(Method, Parts, Body, In);
		}
		if (Parts.empty() || Parts[0] != "api")
		{
			return Problem(404, "nothing lives here; the interface is under /api");
		}
		if (Parts.size() == 2 && Parts[1] == "mcp")
		{ // an agent's key is good here and nowhere else, and nothing else is good here
			return AnswerAgent(Method, Body, In);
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
		if (Who.bMustSetUp)
		{
			return Session::SetUpFirst();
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

	FReply Handle(const std::string& Method, const std::string& Path, const std::string& Body, const FHeaders& In)
	{
		const auto Broken = [&](const std::exception& Exception) { // what went wrong is for the log, not for the client
			std::cerr << "strata server: " << Method << " " << Path << " failed: " << Exception.what() << "\n";
			return Problem(500, "the server could not carry out the request");
		};
		try
		{
			return Answer(Method, Path, Body, In);
		}
		catch (const FProblem& Refusal)
		{
			return Problem(Refusal.Status, Refusal.Message);
		}
		catch (const FAccessError& Exception)
		{ // Odoo's AccessError: the user may not do this
			return Problem(403, Exception.what(), "AccessError");
		}
		catch (const FMissingError& Exception)
		{
			return Problem(404, Exception.what(), "MissingError");
		}
		catch (const FValidationError& Exception)
		{
			return Problem(422, Exception.what(), "ValidationError");
		}
		catch (const FFault& Exception)
		{ // a bug in an app
			return Broken(Exception);
		}
		catch (const FError& Exception)
		{ // a model refused: a missing value, a delete rule, an app's own check
			return Problem(422, Exception.what(), "UserError");
		}
		catch (const FJson::exception&)
		{
			return Problem(400, "the request is not shaped the way this action expects");
		}
		catch (const std::exception& Exception)
		{
			return Broken(Exception);
		}
		catch (...)
		{
			return Problem(500, "the server could not carry out the request");
		}
	}

	struct FServer::FImpl
	{
		std::unique_ptr<Core::FServedCertificate> Certificate; // what connections are encrypted with; none: they are not
		std::function<std::pair<std::string, std::string>()> LookForCertificate;
		std::unique_ptr<httplib::Server> Http = std::make_unique<httplib::Server>(); // after the certificate: it goes first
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

	bool FServer::Encrypt(const std::string& Certificate, const std::string& Key, std::string& ErrorText)
	{
		if (Impl->Thread.joinable())
		{
			ErrorText = "a server is given its certificate before it starts";
			return false;
		}
		auto Served = std::make_unique<Core::FServedCertificate>();
		try
		{
			Served->Take({Certificate, Key});
		}
		catch (const FError& Exception)
		{
			ErrorText = std::string("connections cannot be encrypted: ") + Exception.what();
			return false;
		}
		Impl->Http = std::make_unique<httplib::SSLServer>([&](httplib::tls::ctx_t Context)
		{
			Served->ServeWith(Context);
			return true;
		});
		Impl->Certificate = std::move(Served); // the server before this one is gone, and with it what used the old one
		return true;
	}

	void FServer::RenewCertificateFrom(std::function<std::pair<std::string, std::string>()> Look)
	{
		Impl->LookForCertificate = std::move(Look);
	}

	bool FServer::RenewCertificate()
	{
		if (!Impl->LookForCertificate)
		{
			return false;
		}
		const auto [Certificate, Key] = Impl->LookForCertificate();
		if (Certificate == Impl->Certificate->Certificate())
		{
			return false;
		}
		Impl->Certificate->Take({Certificate, Key});
		return true;
	}

	namespace
	{
		// A body larger than this is only read from somebody who is logged in.
		constexpr uint64_t MostFromStrangers = uint64_t(64) * 1024;
		// How long a body may take to arrive: somebody who sends one letter at a time would hold a thread for days.
		constexpr std::chrono::minutes LargeBodyTime{10};

		bool IsLarge(const httplib::Request& HttpRequest)
		{
			return HttpRequest.get_header_value_u64("Content-Length") > MostFromStrangers;
		}

		// The address of an encrypted server's pages, from what a request names it by ("ERP.example.com:8443").
		std::string PageOf(const std::string& Host)
		{
			return "https://" + Lower(Host);
		}

		// Who a request says it is from, what their browser says it is, the address it came from and whether the
		// connection is encrypted (the last two are not theirs to say), and the name it was addressed to (RefuseOtherSites
		// answers none but the server's own).
		FHeaders WhoOf(const httplib::Request& HttpRequest, bool bEncrypted)
		{
			FHeaders In{{RemoteAddress, HttpRequest.remote_addr}, {EncryptedConnection, bEncrypted ? "1" : ""}, {HostName, Lower(NameOfAuthority(HttpRequest.get_header_value("Host")))}, {PageAddress, bEncrypted ? PageOf(HttpRequest.get_header_value("Host")) : ""}};
			for (const char* Name : {"Cookie", "Authorization", "User-Agent"})
			{
				if (HttpRequest.has_header(Name))
				{
					In.emplace_back(Name, HttpRequest.get_header_value(Name));
				}
			}
			return In;
		}

		// Why a request is refused for where it comes from: a web page on another site can make the browser send
		// requests here, which shows by the name the request was addressed to and by the site the page came from.
		// `Certificate`: the names an encrypted server has. Nothing, when it may go on.
		std::optional<FReply> RefuseOtherSites(const httplib::Request& HttpRequest, const Core::FServedCertificate* Certificate)
		{
			const std::string Host = HttpRequest.get_header_value("Host"), Origin = HttpRequest.get_header_value("Origin"), Name = NameOfAuthority(Host);
			if (!Certificate ? !LocalAddress(Name) : !Certificate->IsFor(Name))
			{
				return Problem(403, !Certificate ? "this server only answers requests addressed to this computer" : "this server only answers under the names its certificate is for");
			}
			// Of an encrypted server only its own pages may ask; without, any page this computer serves (the client while it is developed).
			if (!Origin.empty() && !(!Certificate ? LocalOrigin(Origin) : Lower(Origin) == PageOf(Host)))
			{
				return Problem(403, "requests made by pages of other websites are refused");
			}
			return std::nullopt;
		}

		// Why a request's body is refused before it is read. Nothing, when it may go on.
		std::optional<FReply> RefuseBody(const httplib::Request& HttpRequest, bool bEncrypted)
		{
			if (HttpRequest.method != "POST")
			{
				const bool bBody = HttpRequest.has_header("Transfer-Encoding") || HttpRequest.get_header_value_u64("Content-Length") > 0;
				return bBody ? std::optional(Problem(400, "only a POST request has a body")) : std::nullopt;
			}
			if (HttpRequest.has_header("Transfer-Encoding"))
			{ // one sent in pieces of no length known could be drawn out for days
				return Problem(411, "say how long the body is: Content-Length");
			}
			if (Lower(HttpRequest.get_header_value("Content-Type")).rfind("application/json", 0) != 0)
			{
				return Problem(415, "send the request body as JSON, with the header Content-Type: application/json");
			}
			const auto IsKnown = [&](const FHeaders& In)
			{ return HttpRequest.path == "/api/mcp" ? Core::Auth::Agents::ByKey(Session::BearerOf(In)).Uid != 0 : Handle("GET", "/api/session", "", In).Status == 200; };
			if (IsLarge(HttpRequest) && !IsKnown(WhoOf(HttpRequest, bEncrypted)))
			{
				return Problem(413, "log in first: a request this large is only read from somebody who is logged in");
			}
			return std::nullopt;
		}

		// Lets a page served from this computer read the answers (a browser asks first, with OPTIONS). True: that was the question.
		bool AnswerOtherPage(const httplib::Request& HttpRequest, httplib::Response& HttpResponse)
		{
			const std::string Origin = HttpRequest.get_header_value("Origin");
			if (!Origin.empty())
			{
				HttpResponse.set_header("Access-Control-Allow-Origin", Origin);
				HttpResponse.set_header("Vary", "Origin");
			}
			if (HttpRequest.method != "OPTIONS")
			{
				return false;
			}
			HttpResponse.set_header("Access-Control-Allow-Methods", "GET, POST, OPTIONS");
			HttpResponse.set_header("Access-Control-Allow-Headers", "Content-Type");
			HttpResponse.set_header("Access-Control-Max-Age", "600");
			HttpResponse.status = 204;
			return true;
		}

		// What the browser may do with the client's pages: run only the scripts that came from this
		// server (so text that reached a screen can never run as code), load nothing from elsewhere,
		// send what it reads to nowhere else, and never show the pages inside another site's frame.
		void GuardPage(const httplib::Request& HttpRequest, httplib::Response& HttpResponse)
		{
			HttpResponse.set_header("Content-Security-Policy", "default-src 'self'; script-src 'self'; style-src 'self' 'unsafe-inline'; img-src 'self' data:; "
			                                                   "connect-src 'self'; object-src 'none'; base-uri 'none'; form-action 'self'; frame-ancestors 'none'");
			HttpResponse.set_header("X-Content-Type-Options", "nosniff");
			HttpResponse.set_header("X-Frame-Options", "DENY");
			HttpResponse.set_header("Referrer-Policy", "no-referrer");
			// The page names its scripts by their content, so they may be kept; the page itself is asked for each time,
			// or a browser would go on showing the client as it was before it was built again.
			if (HttpRequest.path.rfind("/assets/", 0) != 0)
			{
				HttpResponse.set_header("Cache-Control", "no-cache");
			}
		}

		const char* WhyNoAnswer(int Status)
		{
			return Status == 413 ? "the request is too large" : Status == 404 ? "nothing lives here; the interface is under /api"
			                                                                  : "the request could not be handled";
		}

		// Reads the body of a POST for as long as it may take to arrive, and answers.
		void AnswerPost(const httplib::Request& HttpRequest, httplib::Response& HttpResponse, const httplib::ContentReader& Read, bool bEncrypted)
		{
			const auto Until = std::chrono::steady_clock::now() + (IsLarge(HttpRequest) ? std::chrono::milliseconds(LargeBodyTime) : GSmallBodyTime);
			std::string Body;
			bool bInTime = true;
			const bool bWhole = Read([&](const char* Data, size_t Size)
			{
				Body.append(Data, Size);
				bInTime = std::chrono::steady_clock::now() < Until; // untested (< as <=): differs only for a piece that arrives in the very tick the time ends
				return bInTime;
			});
			if (bWhole)
			{
				SendReply(HttpResponse, Handle(HttpRequest.method, HttpRequest.path, Body, WhoOf(HttpRequest, bEncrypted)));
			}
			else if (!bInTime)
			{
				SendReply(HttpResponse, Problem(408, "the request took too long to arrive"));
			}
		}

		// Everything the server does with a request, until Handle() has it and after.
		void SetUpAnswers(httplib::Server& Http, const Core::FServedCertificate* Certificate)
		{
			const bool bEncrypted = Certificate != nullptr;
			Http.set_payload_max_length(size_t(32) * 1024 * 1024); // room for a large batch
			// A login attempt that waits out a wrong password holds its thread asleep, and at most
			// 2 * MostWaiting do at once: that many threads are added, so they are never all there are.
			Http.new_task_queue = []
			{
				return new httplib::ThreadPool(CPPHTTPLIB_THREAD_POOL_COUNT + 2 * Core::Auth::MostWaiting);
			};
			// untested: without it many idle connections only make others wait a while
			Http.set_keep_alive_parking(true); // a connection nobody asks anything over holds no thread
			Http.set_pre_routing_handler([Certificate, bEncrypted](const httplib::Request& HttpRequest, httplib::Response& HttpResponse)
			{
				using FResult = httplib::Server::HandlerResponse;
				std::optional<FReply> Refusal = RefuseOtherSites(HttpRequest, Certificate);
				if (!Refusal)
				{
					if (AnswerOtherPage(HttpRequest, HttpResponse))
					{
						return FResult::Handled;
					}
					Refusal = RefuseBody(HttpRequest, bEncrypted);
				}
				if (Refusal)
				{
					SendReply(HttpResponse, *Refusal);
				}
				return Refusal ? FResult::Handled : FResult::Unhandled;
			});
			Http.set_file_request_handler(GuardPage);
			Http.Get(".*", [bEncrypted](const httplib::Request& HttpRequest, httplib::Response& HttpResponse)
			{ SendReply(HttpResponse, Handle(HttpRequest.method, HttpRequest.path, "", WhoOf(HttpRequest, bEncrypted))); });
			Http.Post(".*", [bEncrypted](const httplib::Request& HttpRequest, httplib::Response& HttpResponse, const httplib::ContentReader& Read)
			{
				AnswerPost(HttpRequest, HttpResponse, Read, bEncrypted);
			});
			Http.set_error_handler([](const httplib::Request&, httplib::Response& HttpResponse)
			{
				if (HttpResponse.body.empty())
				{
					SendReply(HttpResponse, Problem(HttpResponse.status, WhyNoAnswer(HttpResponse.status)));
				}
			});
		}
	} // namespace

	bool FServer::Start(const std::string& Address, int Port, std::string& ErrorText)
	{
		if (Impl->Thread.joinable())
		{
			ErrorText = "the server is already running";
			return false;
		}
		if (!Impl->Certificate && !LocalAddress(Address))
		{
			ErrorText = "without encrypted connections (HTTPS) the server only listens on this computer: use 127.0.0.1";
			return false;
		}
		if (!Core::Crypto::SelfTest(ErrorText))
		{
			ErrorText = "the server does not start: " + ErrorText;
			return false;
		}
		Host::Api(); // the runtime is up before the first request arrives
		httplib::Server& Http = *Impl->Http;
		SetUpAnswers(Http, Impl->Certificate.get());
		if (Impl->Certificate && !Core::IsOwnCertificate(Impl->Certificate->Certificate()))
		{ // from now on browsers ask for this name encrypted only. Not with Strata's own certificate: one who has not
			// trusted it yet could then not reach the server at all.
			Http.set_default_headers({{"Strict-Transport-Security", "max-age=31536000"}});
		}
		if (!Impl->Client.empty())
		{ // the web client's pages: files are looked for first, so /api stays what it is
			Http.set_mount_point("/", Impl->Client);
		}
		Impl->Port = Port ? (Http.bind_to_port(Address, Port) ? Port : -1) : Http.bind_to_any_port(Address);
		if (Impl->Port <= 0)
		{
			Impl->Port = 0;
			ErrorText = "could not listen on " + Address + (Port ? ":" + std::to_string(Port) : "") + " (is another program using that port?)";
			return false;
		}
		Impl->Thread = std::thread([this]
		{ Impl->Http->listen_after_bind(); });
		Http.wait_until_ready();
		return true;
	}

	bool FServer::ServeClient(const std::string& Folder, std::string& ErrorText)
	{
		if (Impl->Thread.joinable())
		{
			ErrorText = "the pages to serve are named before the server starts";
			return false;
		}
		if (!std::ifstream(Folder + "/index.html").good())
		{
			ErrorText = "there is no index.html in " + Folder + " (build the web client first: npm run build, in the client folder)";
			return false;
		}
		Impl->Client = Folder;
		return true;
	}

	// Runs one thing the server does by itself, and tells what went wrong with it.
	static void TryJob(const std::function<void(std::string&)>& Job)
	{
		std::string Problems;
		try
		{
			Job(Problems);
		}
		catch (const std::exception& Exception)
		{
			Problems = Exception.what();
		}
		if (!Problems.empty())
		{
			std::fprintf(stderr, "[strata error] %s\n", Problems.c_str());
		}
	}

	void FServer::DoHourlyWork()
	{
		TryJob([](std::string&)
		{
			const FInside Inside;
			Host::Vacuum(3600); // wizards' records that nobody needs any more
		});
		TryJob([this](std::string&)
		{
			if (RenewCertificate()) // untested (always so; never so): it is taken up either way, this only says so
			{
				std::printf("the certificate was renewed; its fingerprint (SHA-256) is now:\n  %s\n", Core::CertificateFingerprint(Impl->Certificate->Certificate()).c_str());
			}
		});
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
				// One that fails keeps none of the others from its turn.
				TryJob([](std::string& Problems)
				{
					const FInside Inside;
					Host::RunDueJobs(Problems);
				});
				Waited += EverySeconds;
				if (Waited >= GHourlyWorkAfter) // untested (>= as >): a minute later does not matter
				{
					Waited = 0;
					DoHourlyWork();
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
		Impl->Http->stop();
	}

	void FServer::Stop()
	{
		RequestStop();
		Wait();
	}

	FReply Request(const std::string& Address, int Port, const std::string& Method, const std::string& Path, const std::string& Body,
	               const FHeaders& Headers, const std::string& ContentType, const std::string& Trusted)
	{
		FReply Out;
		httplib::Client Client((Trusted.empty() ? "http://" : "https://") + (Address.find(':') == std::string::npos ? Address : "[" + Address + "]") + ":" + std::to_string(Port));
		// untested (always so): there is nothing to read in an empty text
		if (!Trusted.empty())
		{
			Client.load_ca_cert_store(Trusted.data(), Trusted.size());
		}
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
