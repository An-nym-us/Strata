// Programs started by this one (src/basics/ChildProcess.h): this test program itself plays the other (Harness.cpp, --say-words).
#include "Harness.h"
#include "basics/ChildProcess.h"
#include "basics/Text.h"

#include <fstream>

#ifdef _WIN32
#	ifndef NOMINMAX
#		define NOMINMAX
#	endif
#	include <Windows.h>
#else
#	include <cstdlib>
#endif

using namespace Strata;

namespace
{
	// The lines a program printed so far.
	struct FHeard
	{
		std::mutex Mutex;
		std::condition_variable More;
		std::vector<std::string> Lines;

		std::function<void(const std::string&)> Ear()
		{
			return [this](const std::string& Line)
			{
				const std::lock_guard Lock(Mutex);
				Lines.push_back(Line);
				More.notify_all();
			};
		}
		// Waits for this line without hurry.
		bool Waits(const std::string& Line)
		{
			std::unique_lock Lock(Mutex);
			return More.wait_for(Lock, std::chrono::minutes(2), [&]
			{ return std::find(Lines.begin(), Lines.end(), Line) != Lines.end(); });
		}
	};
	// PATH for this program, as the C library reads it (Core::EnvironmentValue).
	void SetPath(const std::string& Value)
	{
#ifdef _WIN32
		_wputenv_s(L"PATH", Core::PathFrom(Value).c_str());
#else
		setenv("PATH", Value.c_str(), 1);
#endif
	}
} // namespace

static const FArea GArea("child", {}, []
{
	Run("child: a program gets its words as they are, hears what is written to it, and ends when that does", []
	{
		FHeard Heard;
		const std::vector<std::string> Words = {"plain", "two words", "a \"quoted\" one", "back\\slash\\", "both \\\" and \\\\\"", "", "café"};
		{
			std::vector<std::string> Given = {"--say-words"};
			Given.insert(Given.end(), Words.begin(), Words.end());
			Core::FChildProcess Child(Core::OwnProgram(), Given, Heard.Ear());
			CHECK(Heard.Waits("word plain"));
			CHECK(Child.IsRunning());
			Child.WriteLine("hello");
			CHECK(Heard.Waits("heard hello"));
			Child.Stop(120);
			CHECK(!Child.IsRunning());
			Child.WriteLine("nobody reads this");
			Child.Stop(0); // once more is no harm
		}
		std::vector<std::string> Expected;
		for (const std::string& Word : Words)
		{
			Expected.push_back("word " + Word);
		}
		Expected.emplace_back("found ");
		Expected.emplace_back("heard hello");
		Expected.emplace_back("the end");
		CHECK_EQ(FJsonDoc(Heard.Lines), FJsonDoc(Expected));
	});
	Run("child: one that does not end by itself is ended", []
	{
		FHeard Heard;
		Core::FChildProcess Child(Core::OwnProgram(), {"--say-words", "stay"}, Heard.Ear());
		CHECK(Heard.Waits("word stay"));
		Child.Stop(0);
		CHECK(!Child.IsRunning());
		CHECK_ERROR("could not be started", Core::FChildProcess(OwnTempPath("no_program"), {}, Heard.Ear()));
	});
	Run("child: one run to its end gives its last lines and what it ended with, and finds what it was given in its environment", []
	{
		const auto GoOn = []
		{ return true; };
		std::vector<std::string> Words = {"--say-words"};
		for (int Index = 0; Index < 200; ++Index)
		{
			Words.push_back(std::to_string(Index));
		}
		Words.emplace_back("leave");
		const Core::FProgramResult Result = Core::RunToEnd(Core::OwnProgram(), Words, {{"STRATA_TEST_WORD", "a secret café"}}, "hello", GoOn);
		CHECK(Result.Code == 7 && Result.Lines.size() == 100 && Result.Lines.front() == "word 103");
		CHECK(Result.Lines[98] == "found a secret café" && Result.Lines[99] == "heard hello");
		CHECK(Core::EnvironmentValue("STRATA_TEST_WORD").empty()); // in its own alone
		// A line longer than 64 KiB is cut, where a letter begins (S49): "heard " and 65,529 x's, then an é across the cut.
		const std::string Long = std::string(65529, 'x') + "\xC3\xA9" + std::string(100000, 'y');
		const Core::FProgramResult Cut = Core::RunToEnd(Core::OwnProgram(), {"--say-words", "leave"}, {}, Long, GoOn);
		CHECK(Cut.Lines.back().size() == 65535 && Cut.Lines.back().starts_with("heard xx") && Cut.Lines.back().ends_with("xx"));
		CHECK_ERROR("stopped before it was done", Core::RunToEnd(Core::OwnProgram(), {"--say-words", "stay"}, {}, "", []
		{ return false; }));
	});
	Run("child: what it is given in its environment takes the place of this program's own, whatever the case of its name", []
	{
#ifdef _WIN32
		for (const wchar_t* Own : {L"mine", L""})
		{
			SetEnvironmentVariableW(L"STRATA_TEST_WORD", Own);
			const Core::FProgramResult Result = Core::RunToEnd(Core::OwnProgram(), {"--say-words", "leave"}, {{"strata_test_word", "given"}}, "x", []
			{ return true; });
			CHECK_EQ(std::ranges::count(Result.Lines, std::string("found given")), 1);
		}
		SetEnvironmentVariableW(L"STRATA_TEST_WORD", nullptr);
#else
		// Elsewhere the case of a name counts: the same name in the same case takes the place of this program's own.
		setenv("STRATA_TEST_WORD", "mine", 1);
		const Core::FProgramResult Result = Core::RunToEnd(Core::OwnProgram(), {"--say-words", "leave"}, {{"STRATA_TEST_WORD", "given"}}, "x", []
		{ return true; });
		CHECK_EQ(std::ranges::count(Result.Lines, std::string("found given")), 1);
		unsetenv("STRATA_TEST_WORD");
#endif
	});
	Run("child: no program is looked for in the folder this one works in, which an empty part of PATH would mean", []
	{
		const std::filesystem::path Here = OwnTempPath("planted here");
		std::filesystem::create_directories(Here);
		std::ofstream(Here / ("strata_planted" + Core::OwnProgram().extension().string())) << "x";
		const std::filesystem::path Before = std::filesystem::current_path();
		std::filesystem::current_path(Here);
		SetPath(";");
		CHECK_ERROR("is not on this computer", Core::FindProgram("strata_planted", ""));
		std::filesystem::current_path(Before);
		// A folder with a space in its name, as PostgreSQL's under "Program Files", is looked in as it is.
		const std::string Spaced = Core::Utf8Of(Here);
#ifdef _WIN32
		SetPath("x; " + Spaced + " ;y");
#else
		SetPath("x: " + Spaced + " :y");
#endif
		CHECK(Core::FindProgram("strata_planted", "") == Here / ("strata_planted" + Core::OwnProgram().extension().string()));
	});
	Run("child: a program is found in the folder named, or where the system looks", []
	{
		const std::filesystem::path Own = Core::OwnProgram();
		CHECK(Core::FindProgram(Core::Utf8Of(Own.stem()), Core::Utf8Of(Own.parent_path())) == Own);
		CHECK_ERROR("is not on this computer", Core::FindProgram("strata_tests", Core::Utf8Of(Own.parent_path() / "apps")));
		CHECK_ERROR("is not on this computer", Core::FindProgram("no such program", ""));
#ifdef _WIN32
		CHECK(std::filesystem::exists(Core::FindProgram("cmd", "")));
#else
		CHECK(std::filesystem::exists(Core::FindProgram("sh", "")));
#endif
	});
});
