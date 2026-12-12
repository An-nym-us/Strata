// Strata/Server.h
//
// The remote interface: other programs (a browser, a script) use the models
// through JSON over HTTP. Every request runs in its own environment and its
// own transaction, which is committed if the request succeeds and thrown away
// if it fails.
//
// Every request is a user's: it carries the session cookie that logging in gave,
// or an API key ("Authorization: Bearer <key>"). Without one the answer is 401.
//   POST /api/session/login                 {"login": ..., "password": ...}: sets the cookie
//   POST /api/session/logout
//   GET  /api/session                       who the request is for
//   POST /api/session/password              {"old": ..., "new": ...}: change one's own password
//   POST /api/session/password/give         {"id": user, "new": ..., "password": one's own}: for who manages users
//   GET  /api/session/apikeys               one's own keys;  POST {"name", "password"} makes one, shown once
//   POST /api/session/apikeys/revoke        {"id": ...}
//
//   GET  /api                               the server and its installed apps
//   GET  /api/apps                          every mounted app
//   GET  /api/models                        the models
//   GET  /api/models/<model>                one model: its fields and methods
//   POST /api/models/<model>/search         {"domain": [[field, op, value], ...], "limit": 100, "fields": [...]}
//   POST /api/models/<model>/read           {"ids": [...], "fields": [...]}
//   POST /api/models/<model>/create         {"values": {...}}
//   POST /api/models/<model>/write          {"ids": [...], "values": {...}}
//   POST /api/models/<model>/unlink         {"ids": [...]}
//   POST /api/models/<model>/call/<method>  {"ids": [...], "args": [...]}
//
// A failed request answers {"error": {"message": "..."}} with a 4xx or 5xx status.
//
// The same actions are available as JSON-RPC 2.0, one call or a batch per request:
//   POST /api/rpc          each call is its own transaction
//   POST /api/rpc/atomic   the whole batch is one transaction: all of it is kept, or none
//   {"jsonrpc": "2.0", "id": 1, "method": "res.partner.create", "params": {"values": {...}}}
// "method" is "<model>.<action>" and "params" is the body the plain route takes.
#pragma once

#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace Strata::Server
{

	using FHeaders = std::vector<std::pair<std::string, std::string>>;

	struct FReply
	{
		int Status = 200; // 0 from Request(): the server could not be reached, and `Body` says why
		std::string Body; // JSON
		FHeaders Headers; // from Handle(): the cookies to set and when to try again; from Request(): everything the server sent
		std::string Header(const std::string& Name) const;
	};

	// Answers one request without any network involved. This is what the HTTP
	// server calls for each request it accepts.
	// `In`: the request's Cookie and Authorization headers, which say who it is for. A request
	// for no one is answered 401, except the session routes (POST /api/session/login).
	FReply Handle(const std::string& Method, const std::string& Path, const std::string& Body, const FHeaders& In = {});

	// Every path Handle() answers, with <model>, <id> and <method> where a name goes, made from the
	// lists requests are matched against: a path that is not here is answered 404.
	std::vector<std::string> Paths();

	// How long a change of the apps waits for the work that is going on to end before it is refused.
	inline constexpr int GatePatience = 30'000; // milliseconds
	// For tests: a shorter wait.
	void SetGatePatience(int Milliseconds);

	// Searches return at most this many records unless the request sets "limit".
	inline constexpr unsigned DefaultLimit = 100;

	class FServer
	{
	public:
		FServer();
		~FServer(); // stops it
		FServer(const FServer&) = delete;
		FServer& operator=(const FServer&) = delete;

		// Starts answering requests on background threads. Connections are not encrypted yet,
		// so only addresses of this computer are accepted ("127.0.0.1", "localhost",
		// "::1"), and requests that a web page on another site makes are refused.
		// `Port` 0 picks a free one. It refuses to start when the password hash (Argon2id)
		// fails its self-test against RFC 9106's published value.
		bool Start(const std::string& Address, int Port, std::string& Err);
		int Port() const;
		// Before Start(): also serve the web client's built pages (client/dist) at "/".
		bool ServeClient(const std::string& Folder, std::string& Err);
		// Runs the scheduled jobs (ir.cron) that are due every so often, and once an
		// hour clears out wizards' records. Stops with the server.
		void StartJobs(int EverySeconds = 60);
		void Wait();        // returns once the server has stopped
		void Stop();        // stops it and waits until it has
		void RequestStop(); // only asks it to stop: for a signal handler, while another thread is in Wait()

	private:
		struct FImpl;
		std::unique_ptr<FImpl> Impl;
	};

	// A plain HTTP request to a server, for tests and small tools.
	FReply Request(const std::string& Address, int Port, const std::string& Method, const std::string& Path, const std::string& Body = "",
	               const FHeaders& Headers = {}, const std::string& ContentType = "application/json");

} // namespace Strata::Server
