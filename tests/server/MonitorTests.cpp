// What a server tells the monitor hub (src/server/MonitorReport.h): requests counted under their kind and never a record,
// a file or a value; the report and how it starts over; a whole server sending it with its key.
#include "Harness.h"
#include "worlds/LoginWorld.h"
#include "worlds/PretendMail.h"

#include <server/MonitorReport.h>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <mutex>

using namespace Strata;

namespace
{
	FJsonDoc TakeReport()
	{
		return ParseJson(Server::TakeMonitorReport("erp-1", std::chrono::system_clock::now(), ".").c_str());
	}

	// Notes one request as answered, as the web server does after it.
	void Answered(const std::string& Method, const std::string& Path, int Status)
	{
		Server::NoteRequestBegun();
		Server::NoteRequestAnswered(Method, Path, Status);
	}
} // namespace

static void CountingTests()
{
	Run("monitor: an address is https, or http to this computer, and nothing but a path", []
	{
		const auto Origin = [](const std::string& Address)
		{ return Server::SplitMonitorAddress(Address).Origin; };
		CHECK_EQ(Origin("HTTPS://Monitor.Example.com:8790/Report"), std::string("https://monitor.example.com:8790"));
		CHECK_EQ(Server::SplitMonitorAddress("https://monitor.example.com:8790/Report").Path, std::string("/Report"));
		CHECK_EQ(Server::SplitMonitorAddress("https://monitor.example.com").Path, std::string("/"));
		CHECK_EQ(Origin("http://[::1]:8790/report"), std::string("http://[::1]:8790"));
		CHECK_EQ(Origin("http://localhost/report"), std::string("http://localhost"));
		for (const std::string Wrong : {"http://monitor.example.com/report", "http://localhost.example.com/", "https://a@monitor.example.com/", "https://monitor.example.com/?key=1", "https://monitor.example.com/a#b", "https://monitor.example.com:/", "https://monitor.example.com:123456/", " https://monitor.example.com/", ""})
		{
			CHECK_EQ(Origin(Wrong), std::string());
		}
	});

	Run("monitor: a request is counted under its kind, never under a record, a file or a value", []
	{
		CHECK_EQ(Server::RouteOf("POST", "/api/models/res.partner/search_read"), std::string("POST /api/models/res.partner/search_read"));
		CHECK_EQ(Server::RouteOf("POST", "/api/models/res.partner/search_read/12"), std::string("POST /api/models/res.partner/search_read"));
		CHECK_EQ(Server::RouteOf("POST", "/api/session/login"), std::string("POST /api/session/login"));
		CHECK_EQ(Server::RouteOf("GET", "/api/files/1234/payslip-of-ana.pdf"), std::string("GET /api/files"));
		CHECK_EQ(Server::RouteOf("GET", "/api/models/res.partner/Ana Smith"), std::string("GET /api/models"));
		CHECK_EQ(Server::RouteOf("GET", "/assets/index-3f2a.js?v=1"), std::string("GET /assets"));
		CHECK_EQ(Server::RouteOf("GET", "/a/32?q=secret"), std::string("GET /a"));
		CHECK_EQ(Server::RouteOf("GET", "/api/files/payslip.pdf"), std::string("GET /api/files"));
		CHECK_EQ(Server::RouteOf("GET", "/api/models/Res.Partner/read"), std::string("GET /api/models"));
		CHECK_EQ(Server::RouteOf("GET", "/api/models/res..partner/read"), std::string("GET /api/models"));
		CHECK_EQ(Server::RouteOf("GET", "/ana.smith@example.com"), std::string("GET /"));
		CHECK_EQ(Server::RouteOf("GET", "/"), std::string("GET /"));
		CHECK_EQ(Server::RouteOf("GET", ""), std::string("GET /"));
		CHECK_EQ(Server::RouteOf("BREW", "/pot"), std::string("OTHER /pot"));
		CHECK_EQ(Server::RouteOf("GET", "/" + std::string(31, 'a')), std::string("GET /"));
		CHECK_EQ(Server::RouteOf("POST", "/api/models/" + std::string(65, 'a') + "/read"), std::string("POST /api/models"));
	});

	Run("monitor: a report says how many were answered, how they went and how fast by route, and starts over", []
	{
		TakeReport(); // what other tests of this process counted
		for (int At = 0; At < 20; At++)
		{
			Answered("POST", "/api/models/res.partner/read", At < 17 ? 200 : At < 19 ? 404
			                                                                         : 500);
		}
		Answered("GET", "/", 304);
		const FJsonDoc Report = TakeReport();
		CHECK_EQ(Report["format"], 1);
		CHECK_EQ(Report["server"], "erp-1");
		CHECK_EQ(Report["requests"]["count"], 21);
		CHECK_EQ(Report["requests"]["errors_4xx"], 2);
		CHECK_EQ(Report["requests"]["errors_5xx"], 1);
		const FJsonDoc& Busiest = Report["requests"]["by_route"][0];
		CHECK_EQ(Busiest["route"], "POST /api/models/res.partner/read");
		CHECK_EQ(Busiest["count"], 20);
		CHECK(Busiest["p50_ms"].get<double>() <= Busiest["p95_ms"].get<double>() && Busiest["p95_ms"].get<double>() <= Busiest["p99_ms"].get<double>());
		CHECK_EQ(Report["requests"]["by_route"][1]["route"], "GET /");
		const FJsonDoc& Host = Report["host"];
		CHECK(Host["memory_total_bytes"].get<double>() > 0 && Host["memory_used_bytes"].get<double>() <= Host["memory_total_bytes"].get<double>());
		CHECK(Host["disk_total_bytes"].get<double>() > 0 && Host["disk_free_bytes"].get<double>() <= Host["disk_total_bytes"].get<double>());
		CHECK(Host["cpu_percent"].get<double>() >= 0 && Host["cpu_percent"].get<double>() <= 100);
		const double Tenths = Host["cpu_percent"].get<double>() * 10;
		CHECK(std::abs(Tenths - std::round(Tenths)) < 1e-6); // one decimal, as a person reads it
		const FJsonDoc Next = TakeReport();
		CHECK_EQ(Next["requests"]["count"], 0);
		CHECK_EQ(Next["requests"]["by_route"].size(), size_t(0));
		CHECK_EQ(ParseJson(Server::TakeMonitorReport("erp 1/x", std::chrono::system_clock::now(), ".").c_str())["server"], "erp-1-x"); // as the hub takes names
	});

	Run("monitor: of many kinds of request the first 500 are told apart, then they are other, and the 50 busiest are sent", []
	{
		TakeReport();
		for (int Kind = 0; Kind < 501; Kind++)
		{
			for (int Times = 0; Times <= (Kind == 500 ? 2 : Kind < 49 ? 1
			                                                          : 0);
			     Times++)
			{
				Answered("POST", "/api/models/m" + std::to_string(Kind) + "/read", 200);
			}
		}
		Answered("POST", "/api/models/m0/read", 200); // a kind already counted is counted
		const FJsonDoc Routes = TakeReport()["requests"]["by_route"];
		CHECK_EQ(Routes.size(), size_t(50));
		CHECK_EQ(Routes[0]["route"], "POST /api/models/m0/read");
		CHECK_EQ(Routes[0]["count"], 3);
		CHECK_EQ(Routes[1]["route"], "other");
		CHECK_EQ(Routes[1]["count"], 3);
		CHECK_EQ(Routes[49]["route"], "POST /api/models/m9/read"); // by count, then by name
	});
}

static void SendingTests()
{
	Run("monitor: a whole server counts what it answers, and the hub is sent it encrypted, with this server's key", []
	{
		const FLoginWorld World(true, {"sale"});
		std::mutex Lock;
		std::vector<std::string> Got; // what the hub was sent: the request line, headers and body of each report
		const Pretend::FListener Hub(true, [&](Pretend::FTalk& Talk)
		{
			std::string Line, Heard; // the listener encrypted the connection already
			size_t Length = 0;
			while (Talk.ReadLine(Line) && !Line.empty())
			{
				Heard += Line + "\n";
				if (Core::Lower(Line).starts_with("content-length:"))
				{
					Length = std::stoul(Line.substr(15));
				}
			}
			Heard += Talk.ReadBytes(Length);
			Talk.Write("HTTP/1.1 204 No Content\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
			const std::lock_guard Guard(Lock);
			Got.push_back(Heard);
		});
		const std::filesystem::path Trusted = OwnTempPath("monitor_hub.pem");
		std::ofstream(Trusted, std::ios::binary) << Hub.Certificate;
		std::string ErrorText;
		Server::FServer Http;
		CHECK(Http.Start("127.0.0.1", 0, ErrorText));
		const Server::FHeaders Sal = LogIn("sal", SalPw);
		TakeReport();
		CHECK_EQ(Server::Request("127.0.0.1", Http.Port(), "POST", "/api/models/res.partner/search_read", R"({"domain": [["name", "=", "Secret Name"]], "fields": ["name"]})", Sal).Status, 200);
		CHECK_EQ(Server::Request("127.0.0.1", Http.Port(), "GET", "/api/files/999999/secret-file.pdf", "", Sal).Status, 404);
		{
			const Server::FMonitorSender Sender({"https://127.0.0.1:" + std::to_string(Hub.Port) + "/report", std::string(40, 'k'), "erp-1", Core::Utf8Of(Trusted)}, ".", std::chrono::milliseconds(50));
			CHECK(Becomes([&]
			{
				const std::lock_guard Guard(Lock);
				return std::any_of(Got.begin(), Got.end(), [](const std::string& One)
				{ return Has(One, "/api/files\""); });
			}));
		}
		std::filesystem::remove(Trusted);
		const std::lock_guard Guard(Lock);
		std::string All;
		for (const std::string& One : Got)
		{
			CHECK(One.starts_with("POST /report HTTP/1.1\n"));
			CHECK(Has(One, "Authorization: Bearer " + std::string(40, 'k') + "\n"));
			CHECK(Has(One, "Content-Type: application/json\n"));
			CHECK(Has(One, R"("server":"erp-1")"));
			All += One;
		}
		CHECK(Has(All, "\"POST /api/models/res.partner/search_read\""));
		bool bTimed = false; // from when it was first heard: a request takes some time
		for (const std::string& One : Got)
		{
			for (const FJsonDoc& Route : ParseJson(One.substr(std::min(One.find('{'), One.size())).c_str()).value("requests", FJsonDoc::object()).value("by_route", FJsonDoc::array()))
			{
				bTimed = bTimed || (Route.value("route", "") == "POST /api/models/res.partner/search_read" && Route.value("p50_ms", 0.0) > 0);
			}
		}
		CHECK(bTimed);
		CHECK(!Has(All, "Secret") && !Has(All, "secret") && !Has(All, "/999999")); // a share of the processor may well hold 999999
	});

	Run("monitor: a hub whose certificate is nobody's that is trusted is sent nothing", []
	{
		std::atomic<int> Reached = 0;
		const Pretend::FListener Hub(true, [&](Pretend::FTalk& Talk)
		{
			std::string Line; // the sender gives up while the listener encrypts: what follows would carry the key
			Reached += Talk.ReadLine(Line) && !Line.empty() ? 1 : 0;
		});
		{
			const Server::FMonitorSender Sender({"https://127.0.0.1:" + std::to_string(Hub.Port) + "/report", std::string(40, 'k'), "erp-1", ""}, ".", std::chrono::milliseconds(50));
			std::this_thread::sleep_for(std::chrono::milliseconds(400)); // untested (always so): it is said that nothing came, after a while
		}
		CHECK_EQ(Reached.load(), 0);
	});
}

static const FArea GArea("monitor", {}, []
{
	CountingTests();
	SendingTests();
});
