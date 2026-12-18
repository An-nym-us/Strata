// Catching crashes for real: this program is started again to fault, abort or let an exception go, and the report it left
// is read as the next start reads it; a report kept goes to a pretended Sentry without the words of its error.
#include "Harness.h"
#include "worlds/PretendMail.h"

#include <basics/ChildProcess.h>
#include <basics/Text.h>
#include <crashes/CrashCatcher.h>
#include <server/CrashSending.h>

#include <filesystem>
#include <fstream>
#include <mutex>
#include <thread>

#ifdef _WIN32
#	ifndef NOMINMAX
#		define NOMINMAX
#	endif
#	include <Windows.h>
#	include <stdlib.h>
#endif

using namespace Strata;

int CrashOnPurpose(const std::string& Kind, const std::string& Folder)
{
#ifdef _WIN32
	SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX); // no window that waits for somebody to close it
	_set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
#endif
	Crashes::CatchCrashesInto(Core::PathFrom(Folder), "test");
	if (Kind == "fault")
	{
		volatile int* Nowhere = nullptr;
#ifdef _MSC_VER
#	pragma warning(suppress : 6011) // the crash this test is for
#endif
		*Nowhere = 1; // NOLINT(clang-analyzer-core.NullDereference): the crash this test is for
	}
	else if (Kind == "abort")
	{
		std::abort();
	}
	else if (Kind == "exception")
	{
		throw FError("no partner Ana Smith"); // on Windows only the thread that armed it tells an exception's words
	}
	Crashes::StopCatchingCrashes(); // "clean"
	return 0;
}

namespace
{
	std::filesystem::path FreshFolder(const std::string& Name)
	{
		const std::filesystem::path Folder = OwnTempPath(Name);
		std::filesystem::remove_all(Folder);
		std::filesystem::create_directories(Folder / "crashes");
		return Folder;
	}

	size_t FilesIn(const std::filesystem::path& Folder, const std::string& Start)
	{
		size_t Count = 0;
		for (const auto& Entry : std::filesystem::directory_iterator(Folder / "crashes"))
		{
			Count += Core::Utf8Of(Entry.path().filename()).starts_with(Start) ? 1 : 0;
		}
		return Count;
	}

	// Keeps a report to be sent, as a crash of an earlier start would have left it.
	std::filesystem::path KeepReport(const std::filesystem::path& Folder, const char* Message)
	{
		const Crashes::FCrashReport Report = Crashes::ReportFromText(Crashes::CrashTextHere("Strata::FError", Message));
		const std::filesystem::path Path = Folder / "crashes" / ("report-" + Report.Id + ".json");
		std::ofstream(Path, std::ios::binary) << Crashes::ReportAsText(Report);
		return Path;
	}

	const std::string OwnModule = Core::Utf8Of(Core::OwnProgram().filename());
} // namespace

static void CatchingTests()
{
	Run("crashes: a fault, an abort and an exception nobody caught each leave a report the next start takes; a clean end leaves none", []
	{
		for (const std::string Kind : {"fault", "abort", "exception", "clean"})
		{
			if (Kind == "fault" && bAddressSanitized)
			{ // the address sanitizer takes a fault itself and ends the program with its own report; the other builds see it
				continue;
			}
			const std::filesystem::path Folder = FreshFolder("crashes-" + Kind);
			const Core::FProgramResult Ended = Core::RunToEnd(Core::OwnProgram(), {"--crash", Kind, Core::Utf8Of(Folder)}, {}, "", []
			{ return true; });
			CHECK_EQ(Ended.Code != 0, Kind != "clean");
			const std::vector<Crashes::FCrashReport> Found = Crashes::TakeEndedCrashes(Folder);
			CHECK_EQ(FilesIn(Folder, "crash-"), size_t(0));
			if (Kind == "clean")
			{
				CHECK(Found.empty());
				continue;
			}
			CHECK_EQ(Found.size(), size_t(1));
			if (Found.empty())
			{
				continue;
			}
			const Crashes::FCrashReport& Report = Found.front();
#ifdef _WIN32
			// Windows tells an exception nobody caught as a fault of its own, before std::terminate, and without its words
			const std::string Expected = Kind == "abort" ? "SIGABRT" : Kind == "exception" ? "a C++ exception nobody caught"
			                                                                               : "EXCEPTION_ACCESS_VIOLATION";
			CHECK_EQ(Report.Message, std::string());
#else
			const std::string Expected = Kind == "abort" ? "SIGABRT" : Kind == "exception" ? "FError"
			                                                                               : "SIGSEGV";
			CHECK_EQ(Report.Message, std::string(Kind == "exception" ? "no partner Ana Smith" : ""));
#endif
			CHECK(Has(Report.Type, Expected));
			CHECK_EQ(Report.Release, std::string("test"));
			CHECK(std::any_of(Report.Frames.begin(), Report.Frames.end(), [](const Crashes::FCrashFrame& Frame)
			{ return Frame.Module == OwnModule && Frame.Offset > 0; }));
			CHECK(std::all_of(Report.Frames.begin(), Report.Frames.end(), [](const Crashes::FCrashFrame& Frame)
			{ return !Has(Frame.Module, "/") && !Has(Frame.Module, "\\"); }));
			CHECK_EQ(Crashes::QueuedCrashes(Folder).size(), size_t(1));
			CHECK(Crashes::TakeEndedCrashes(Folder).empty()); // taken once
		}
	});

	Run("crashes: the file of a server that still runs is left alone, a damaged or empty one goes, and ten reports are kept at most", []
	{
		const std::filesystem::path Folder = FreshFolder("crashes-kept");
		Crashes::CatchCrashesInto(Folder, "test");
		CHECK(Crashes::TakeEndedCrashes(Folder).empty());
		CHECK_EQ(FilesIn(Folder, "crash-"), size_t(1)); // this process's own, which it holds
		Crashes::StopCatchingCrashes();
		CHECK_EQ(FilesIn(Folder, "crash-"), size_t(0));
		std::ofstream(Folder / "crashes" / "crash-1.json") << "{\"id\": ";
		std::ofstream(Folder / "crashes" / "crash-2.json") << ""; // empty
		std::ofstream(Folder / "crashes" / "notes.txt") << "somebody else's";
		CHECK(Crashes::TakeEndedCrashes(Folder).empty());
		CHECK_EQ(FilesIn(Folder, "crash-"), size_t(0));
		CHECK_EQ(FilesIn(Folder, "notes"), size_t(1));
		std::vector<std::filesystem::path> Kept;
		for (int At = 0; At < 12; At++)
		{
			Kept.push_back(KeepReport(Folder, "x"));
			std::filesystem::last_write_time(Kept.back(), std::filesystem::file_time_type::clock::now() - std::chrono::hours(24 - At)); // the oldest first
		}
		const std::vector<std::filesystem::path> Queued = Crashes::QueuedCrashes(Folder);
		CHECK(Queued == std::vector<std::filesystem::path>(Kept.begin() + 2, Kept.end()));
		CHECK(!std::filesystem::exists(Kept[0]) && !std::filesystem::exists(Kept[1]));
	});

	Run("crashes: a module name that is not UTF-8 becomes a plain stand-in and the report reads back", []
	{
		const std::string BadModule = "lib\xFF.so";
		const std::string Text = Crashes::CrashTextWithModule(BadModule);
		CHECK(Core::IsUtf8(Text));
		const Crashes::FCrashReport Report = Crashes::ReportFromText(Text);
		CHECK_EQ(Report.Frames.size(), size_t(1));
		if (!Report.Frames.empty())
		{
			CHECK_EQ(Report.Frames.front().Module, std::string("(a name that is not UTF-8)"));
			CHECK_EQ(Report.Frames.front().Offset, uint64_t(1));
		}
		const std::string GoodModule = "lib\xC3\xA9.so";
		const Crashes::FCrashReport Kept = Crashes::ReportFromText(Crashes::CrashTextWithModule(GoodModule));
		CHECK_EQ(Kept.Frames.size(), size_t(1));
		if (!Kept.Frames.empty())
		{
			CHECK_EQ(Kept.Frames.front().Module, GoodModule);
		}
		// A long name is cut where a letter begins, never inside one: 1,500 bytes are kept at most, and "é" is two.
		const Crashes::FCrashReport Long = Crashes::ReportFromText(Crashes::CrashTextWithModule(std::string(1499, 'x') + "\xC3\xA9z"));
		CHECK(Long.Frames.size() == 1 && Long.Frames.front().Module == std::string(1499, 'x'));
		const Crashes::FCrashReport Empty = Crashes::ReportFromText(Crashes::CrashTextWithModule(""));
		CHECK_EQ(Empty.Frames.size(), size_t(1));
		if (!Empty.Frames.empty())
		{
			CHECK(Empty.Frames.front().Module.empty());
		}
	});
}

static void SendingTests()
{
	Run("crashes: a kept report goes to Sentry without the words of its error, and stays when Sentry does not take it", []
	{
		std::mutex Lock;
		std::vector<std::string> Got;
		std::atomic<int> Status = 200;
		const Pretend::FListener Sentry(true, [&](Pretend::FTalk& Talk)
		{
			std::string Line, Heard;
			size_t Length = 0;
			while (Talk.ReadLine(Line) && !Line.empty())
			{
				Heard += Line + "\n";
				Length = Core::Lower(Line).starts_with("content-length:") ? std::stoul(Line.substr(15)) : Length;
			}
			Heard += Talk.ReadBytes(Length);
			Talk.Write("HTTP/1.1 " + std::to_string(Status.load()) + " X\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
			const std::lock_guard Guard(Lock);
			Got.push_back(Heard);
		});
		const std::filesystem::path Folder = FreshFolder("crashes-sent");
		const std::filesystem::path Trusted = OwnTempPath("sentry.pem");
		std::ofstream(Trusted, std::ios::binary) << Sentry.Certificate;
		const Server::FSentrySetting Setting{"https://publickey@127.0.0.1:" + std::to_string(Sentry.Port) + "/42", Core::Utf8Of(Trusted)};
		const std::filesystem::path First = KeepReport(Folder, "no partner Ana Smith");
		std::ofstream(Folder / "crashes" / "report-damaged.json") << "[]";
		std::filesystem::last_write_time(Folder / "crashes" / "report-damaged.json", std::filesystem::last_write_time(First) - std::chrono::hours(1)); // it comes first
		Status = 500;
		Server::SendKeptCrashes(Setting, Folder);
		CHECK(std::filesystem::exists(First) && !std::filesystem::exists(Folder / "crashes" / "report-damaged.json"));
		Server::SendKeptCrashes({"https://publickey@127.0.0.1:1/42", Core::Utf8Of(Trusted)}, Folder); // nobody there
		CHECK(std::filesystem::exists(First));
		{
			const Server::FCrashSender Off(Server::FSentrySetting{}, Folder); // sends nothing, and ends all the same
		}
		CHECK(std::filesystem::exists(First));
		Status = 299; // the last of the answers that say it was taken
		{
			const Server::FCrashSender Sender(Setting, Folder);
		}
		CHECK(!std::filesystem::exists(First));
		const std::lock_guard Guard(Lock);
		CHECK_EQ(Got.size(), size_t(2));
		for (const std::string& One : Got)
		{
			CHECK(One.starts_with("POST /api/42/envelope/ HTTP/1.1\n"));
			CHECK(Has(One, "X-Sentry-Auth: Sentry sentry_version=7, sentry_client=strata/1.0, sentry_key=publickey\n"));
			CHECK(Has(One, "\"type\":\"Strata::FError\"") && !Has(One, "Ana") && !Has(One, "Smith"));
		}
		std::filesystem::remove(Trusted);
	});
}

static const FArea GArea("crash catching", {}, []
{
	CatchingTests();
	SendingTests();
});
