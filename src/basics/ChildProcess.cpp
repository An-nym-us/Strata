// Programs started by this one (ChildProcess.h), as Windows does it and as Linux does.
#include "basics/ChildProcess.h"
#include "basics/Text.h"
#include "Strata/Sdk.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <mutex>
#include <thread>
#include <utility>

#ifdef _WIN32
#	ifndef NOMINMAX
#		define NOMINMAX
#	endif
#	include <Windows.h>
#	include <cwchar>
#	include <shellapi.h>
#else
#	include <cerrno>
#	include <csignal>
#	include <fcntl.h>
#	include <spawn.h>
#	include <sys/wait.h>
#	include <unistd.h>
extern char** environ;
#endif

namespace Strata::Core
{

	namespace
	{

#ifdef _WIN32
		using FRawHandle = HANDLE;
		void CloseRaw(FRawHandle Open)
		{
			CloseHandle(Open);
		}
#else
		using FRawHandle = int;
		void CloseRaw(FRawHandle Open)
		{
			close(Open);
		}
#endif

		// Something of the system's that is closed when this goes.
		class FHandle
		{
		public:
			FHandle() = default;
			explicit FHandle(FRawHandle InRaw)
				: Raw(InRaw), bOpen(true)
			{
			}
			FHandle& operator=(FHandle&& Other) noexcept
			{
				if (this != &Other) // untested (always so): nothing here moves one into itself
				{
					Close();
					Raw = Other.Raw;
					bOpen = std::exchange(Other.bOpen, false);
				}
				return *this;
			}
			~FHandle()
			{
				Close(); // untested (always so): a handle kept open is only lost
			}
			FHandle(const FHandle&) = delete;
			FHandle& operator=(const FHandle&) = delete;

			void Close()
			{
				if (std::exchange(bOpen, false))
				{
					CloseRaw(Raw);
				}
			}
			bool IsOpen() const
			{
				return bOpen;
			}
			FRawHandle Get() const
			{
				return Raw;
			}

		private:
			FRawHandle Raw = {};
			bool bOpen = false;
		};

		struct FPipe
		{
			FHandle Reads, Writes;
		};

#ifdef _WIN32
		FPipe MakePipe()
		{
			SECURITY_ATTRIBUTES Inherited{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
			HANDLE Reads = nullptr, Writes = nullptr;
			if (!CreatePipe(&Reads, &Writes, &Inherited, 0))
			{
				throw FError("no pipe could be made to a program"); // untested: only a system at its end comes here
			}
			return {FHandle(Reads), FHandle(Writes)};
		}
		size_t ReadSome(FRawHandle From, std::array<char, 4096>& Into)
		{
			DWORD Got = 0;
			return ReadFile(From, Into.data(), static_cast<DWORD>(Into.size()), &Got, nullptr) ? Got : 0;
		}
		// Writes it all, as far as anybody still reads.
		void WriteAll(FRawHandle To, std::string_view Text)
		{
			DWORD Done = 0;
			while (!Text.empty() && WriteFile(To, Text.data(), static_cast<DWORD>(Text.size()), &Done, nullptr))
			{
				Text.remove_prefix(Done);
			}
		}

		// One word of a command line so that the program gets it back as it was (the rules of CommandLineToArgvW).
		std::wstring QuotedWord(const std::wstring& Word)
		{
			std::wstring Out = L"\"";
			size_t Slashes = 0;
			for (const wchar_t Letter : Word)
			{
				if (Letter == L'"')
				{
					Out.append(Slashes + 1, L'\\'); // each backslash before a quote is written twice, and one more keeps the quote
				}
				Slashes = Letter == L'\\' ? Slashes + 1 : 0;
				Out += Letter;
			}
			Out.append(Slashes, L'\\');
			return Out + L"\"";
		}

		// This program's environment with those in place of its own, as CreateProcess takes it: each ends with a zero, all with another.
		std::wstring EnvironmentWith(const FEnvironment& Given)
		{
			std::wstring Out;
			const std::unique_ptr<wchar_t, decltype(&FreeEnvironmentStringsW)> Own(GetEnvironmentStringsW(), &FreeEnvironmentStringsW);
			for (const wchar_t* One = Own.get(); *One; One += std::wcslen(One) + 1)
			{
				const std::wstring_view Entry = One;
				const bool bReplaced = std::ranges::any_of(Given, [&](const auto& New)
				{
					const std::wstring Name = PathFrom(New.first).wstring() + L"=";
					return Entry.size() >= Name.size() && _wcsnicmp(One, Name.c_str(), Name.size()) == 0;
				});
				if (!bReplaced)
				{
					Out.append(Entry).push_back(L'\0');
				}
			}
			for (const auto& [Name, Value] : Given)
			{
				Out.append(PathFrom(Name + "=" + Value).wstring()).push_back(L'\0');
			}
			Out.push_back(L'\0'); // untested (always so): the block's end, without which Windows reads on into what follows
			return Out;
		}
#else
		FPipe MakePipe()
		{
			std::array<int, 2> Ends{};
			if (pipe2(Ends.data(), O_CLOEXEC) != 0)
			{
				throw FError("no pipe could be made to a program"); // untested: only a system at its end comes here
			}
			return {FHandle(Ends[0]), FHandle(Ends[1])};
		}
		size_t ReadSome(FRawHandle From, std::array<char, 4096>& Into)
		{
			ssize_t Got = -1;
			do
			{
				Got = read(From, Into.data(), Into.size());
			} while (Got < 0 && errno == EINTR); // untested (never so): a signal in the middle of it
			return Got > 0 ? static_cast<size_t>(Got) : 0;
		}
		// Writes it all, as far as anybody still reads.
		void WriteAll(FRawHandle To, std::string_view Text)
		{
			while (!Text.empty())
			{
				const ssize_t Done = write(To, Text.data(), Text.size());
				if (Done < 0)
				{
					return;
				}
				Text.remove_prefix(static_cast<size_t>(Done));
			}
		}
#endif

	} // namespace

	struct FChildProcess::FImpl
	{
		std::mutex Mutex; // of `ToIt`
		FHandle ToIt;
		FHandle FromIt;
		std::thread Reader;
#ifdef _WIN32
		FHandle Process;
		FHandle Job; // ends whatever is in it when this program is gone, however it went
#else
		pid_t Process = 0;
		mutable std::mutex Waiting;
		mutable bool bEnded = false;
		mutable int Status = 0;
#endif

		bool IsRunning() const
		{
#ifdef _WIN32
			return WaitForSingleObject(Process.Get(), 0) == WAIT_TIMEOUT;
#else
			const std::lock_guard Lock(Waiting);
			bEnded = bEnded || waitpid(Process, &Status, WNOHANG) != 0;
			return !bEnded;
#endif
		}
		// Asked once it runs no more.
		int Code() const
		{
#ifdef _WIN32
			DWORD Out = 1;
			GetExitCodeProcess(Process.Get(), &Out);
			return static_cast<int>(Out);
#else
			const std::lock_guard Lock(Waiting);
			return WIFEXITED(Status) ? WEXITSTATUS(Status) : 1; // one that was ended by a signal did not go well
#endif
		}
		void End()
		{
#ifdef _WIN32
			TerminateProcess(Process.Get(), 1);
			WaitForSingleObject(Process.Get(), INFINITE);
#else
			const std::lock_guard Lock(Waiting);
			if (!bEnded)
			{
				kill(Process, SIGKILL);
				waitpid(Process, &Status, 0);
				bEnded = true;
			}
#endif
		}
		void Start(const std::filesystem::path& Program, const std::vector<std::string>& Words, const FEnvironment& Environment, const FHandle& Reads, const FHandle& Writes);
		void TellLines(const std::function<void(const std::string&)>& OnLine);
	};

#ifdef _WIN32
	void FChildProcess::FImpl::Start(const std::filesystem::path& Program, const std::vector<std::string>& Words, const FEnvironment& Environment, const FHandle& Reads, const FHandle& Writes)
	{
		std::wstring Line = QuotedWord(Program.wstring());
		for (const std::string& Word : Words)
		{
			Line += L" " + QuotedWord(PathFrom(Word).wstring());
		}
		std::wstring Surroundings = EnvironmentWith(Environment);
		// It gets the three it talks through and nothing else that happens to be open here.
		std::array<HANDLE, 2> Given{Reads.Get(), Writes.Get()};
		SIZE_T Size = 0;
		InitializeProcThreadAttributeList(nullptr, 1, 0, &Size);
		std::vector<std::byte> Room(Size);
		STARTUPINFOEXW How{};
		How.StartupInfo.cb = sizeof(How);
		How.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
		How.StartupInfo.hStdInput = Reads.Get();
		How.StartupInfo.hStdOutput = Writes.Get();
		How.StartupInfo.hStdError = Writes.Get();
		How.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(Room.data());
		if (!How.lpAttributeList || !InitializeProcThreadAttributeList(How.lpAttributeList, 1, 0, &Size))
		{ // untested (always so): Windows told no size for a list of one, or would not make it there
			throw FError("a program could not be started: " + Utf8Of(Program));
		}
		PROCESS_INFORMATION Made{};
		const bool bStarted = UpdateProcThreadAttribute(How.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, static_cast<void*>(Given.data()), sizeof(Given), nullptr, nullptr) &&
		                      CreateProcessW(Program.c_str(), Line.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW | CREATE_SUSPENDED | CREATE_NEW_PROCESS_GROUP | EXTENDED_STARTUPINFO_PRESENT | CREATE_UNICODE_ENVIRONMENT, Surroundings.data(), nullptr, &How.StartupInfo, &Made);
		DeleteProcThreadAttributeList(How.lpAttributeList); // untested (always so): frees memory only
		if (!bStarted)
		{
			throw FError("a program could not be started: " + Utf8Of(Program));
		}
		Process = FHandle(Made.hProcess);
		const FHandle Thread(Made.hThread);
		// untested: it ends with this program when this one is killed, which a test would have to do to itself
		Job = FHandle(CreateJobObjectW(nullptr, nullptr));
		JOBOBJECT_EXTENDED_LIMIT_INFORMATION Limits{};
		Limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
		SetInformationJobObject(Job.Get(), JobObjectExtendedLimitInformation, &Limits, sizeof(Limits));
		AssignProcessToJobObject(Job.Get(), Process.Get());
		ResumeThread(Thread.Get());
	}
#else
	void FChildProcess::FImpl::Start(const std::filesystem::path& Program, const std::vector<std::string>& Words, const FEnvironment& Environment, const FHandle& Reads, const FHandle& Writes)
	{
		KeepRunningWhenReadersLeave(); // a program that is gone is no reason to end
		std::vector<std::string> Held{Program.string()};
		Held.insert(Held.end(), Words.begin(), Words.end());
		std::vector<char*> Given;
		for (std::string& Word : Held)
		{
			Given.push_back(Word.data());
		}
		Given.push_back(nullptr);
		std::vector<std::string> Surroundings;
		for (char** One = environ; *One; ++One)
		{
			const std::string Entry = *One;
			if (!Environment.contains(Entry.substr(0, Entry.find('='))))
			{
				Surroundings.push_back(Entry);
			}
		}
		for (const auto& [Name, Value] : Environment)
		{
			Surroundings.push_back(Name + "=" + Value);
		}
		std::vector<char*> Around;
		for (std::string& Entry : Surroundings)
		{
			Around.push_back(Entry.data());
		}
		Around.push_back(nullptr);
		posix_spawn_file_actions_t Actions;
		posix_spawn_file_actions_init(&Actions);
		posix_spawn_file_actions_adddup2(&Actions, Reads.Get(), 0);
		posix_spawn_file_actions_adddup2(&Actions, Writes.Get(), 1);
		posix_spawn_file_actions_adddup2(&Actions, Writes.Get(), 2);
		posix_spawnattr_t How;
		posix_spawnattr_init(&How);
		posix_spawnattr_setpgroup(&How, 0); // Ctrl+C is for this program, which then tells the others
		posix_spawnattr_setflags(&How, POSIX_SPAWN_SETPGROUP);
		const int Wrong = posix_spawn(&Process, Program.c_str(), &Actions, &How, Given.data(), Around.data());
		posix_spawnattr_destroy(&How);
		posix_spawn_file_actions_destroy(&Actions);
		if (Wrong)
		{
			bEnded = true;
			throw FError("a program could not be started: " + Utf8Of(Program));
		}
	}
#endif

	// What a program says in one line is held up to this many bytes; the rest of the line is not kept (S49).
	constexpr size_t MostLineBytes = size_t(64) * 1024;

	// A line as it is told: one that was cut ends where a letter begins, so that it stays UTF-8 if it was.
	static std::string AsTold(std::string Line)
	{
		for (int Bytes = 0; Line.size() == MostLineBytes && Bytes < 3 && !Core::IsUtf8(Line); ++Bytes)
		{
			Line.pop_back();
		}
		return Line;
	}

	void FChildProcess::FImpl::TellLines(const std::function<void(const std::string&)>& OnLine)
	{
		std::array<char, 4096> Piece{};
		std::string Line;
		while (const size_t Size = ReadSome(FromIt.Get(), Piece))
		{
			for (const char Letter : std::string_view(Piece.data(), Size))
			{
				if (Letter == '\n')
				{
					OnLine(AsTold(std::exchange(Line, {})));
				}
				else if (Letter != '\r' && Line.size() < MostLineBytes)
				{
					Line += Letter;
				}
			}
		}
		if (!Line.empty())
		{
			OnLine(AsTold(Line));
		}
	}

	FChildProcess::FChildProcess(const std::filesystem::path& Program, const std::vector<std::string>& Words, std::function<void(const std::string&)> OnLine, const FEnvironment& Environment)
		: Impl(std::make_unique<FImpl>())
	{
		FPipe In = MakePipe(), Out = MakePipe();
		Impl->Start(Program, Words, Environment, In.Reads, Out.Writes);
		Impl->ToIt = std::move(In.Writes);
		Impl->FromIt = std::move(Out.Reads);
		Out.Writes.Close(); // only the program holds it now: when that is gone, the reading ends; untested (always so): Stop() ends it too
		Impl->Reader = std::thread([this, Tell = std::move(OnLine)]
		{ Impl->TellLines(Tell); });
	}

	FChildProcess::~FChildProcess()
	{
		Stop(10);
		Impl->Reader.join();
	}

	void FChildProcess::WriteLine(const std::string& Text)
	{
		const std::lock_guard Lock(Impl->Mutex);
		if (Impl->ToIt.IsOpen()) // untested (always so): writing to one that is closed fails quietly as well
		{
			WriteAll(Impl->ToIt.Get(), Text + "\n");
		}
	}

	bool FChildProcess::IsRunning() const
	{
		return Impl->IsRunning();
	}

	std::optional<int> FChildProcess::EndedWith() const
	{
		return Impl->IsRunning() ? std::nullopt : std::optional(Impl->Code());
	}

	void FChildProcess::Stop(int Seconds)
	{
		{
			const std::lock_guard Lock(Impl->Mutex);
			Impl->ToIt.Close();
		}
		const auto Until = std::chrono::steady_clock::now() + std::chrono::seconds(Seconds);
		while (Impl->IsRunning() && std::chrono::steady_clock::now() < Until)
		{
			std::this_thread::sleep_for(std::chrono::milliseconds(10)); // untested (always so): only spares the processor
		}
		if (Impl->IsRunning()) // untested (always so): ending one that ended does nothing
		{
			Impl->End();
		}
	}

	FProgramResult RunToEnd(const std::filesystem::path& Program, const std::vector<std::string>& Words, const FEnvironment& Environment, const std::string& Given, const std::function<bool()>& MayGoOn)
	{
		constexpr size_t MostLines = 100;
		FProgramResult Result;
		{ // its last lines have all been read once it is gone
			FChildProcess Child(Program, Words, [&Result](const std::string& Line)
			{
				Result.Lines.push_back(Line);
				if (Result.Lines.size() > MostLines)
				{
					Result.Lines.erase(Result.Lines.begin());
				}
			}, Environment);
			Child.WriteLine(Given);
			std::optional<int> Code = Child.EndedWith();
			while (!Code)
			{
				if (!MayGoOn())
				{
					throw FError("it was stopped before it was done");
				}
				std::this_thread::sleep_for(std::chrono::milliseconds(20)); // untested (always so): only spares the processor
				Code = Child.EndedWith();
			}
			Result.Code = *Code;
		}
		return Result;
	}

	std::filesystem::path FindProgram(const std::string& Name, const std::string& Folder)
	{
#ifdef _WIN32
		const std::string File = Name + ".exe";
		constexpr char Between = ';';
#else
		const std::string& File = Name;
		constexpr char Between = ':';
#endif
		for (const std::string& One : Folder.empty() ? Split(EnvironmentValue("PATH"), Between) : std::vector<std::string>{Folder})
		{
			std::error_code Ignored;
			const std::filesystem::path Path = PathFrom(One) / PathFrom(File);
			if (!One.empty() && std::filesystem::is_regular_file(Path, Ignored))
			{
				return Path;
			}
		}
		throw FError(Name + " is not on this computer" + (Folder.empty() ? ": it comes with PostgreSQL; name its folder with pg_path in strata.conf" : ": it is not in " + Folder));
	}

	void KeepRunningWhenReadersLeave()
	{
#ifndef _WIN32
		// untested (always so): Linux alone has the signal; there the mailbox and certificate tests die of it without this line
		signal(SIGPIPE, SIG_IGN);
#endif
	}

	std::vector<std::string> WordsOfThisProgram([[maybe_unused]] int Count, [[maybe_unused]] const char* const* Words)
	{
#ifdef _WIN32
		int Found = 0;
		const std::unique_ptr<LPWSTR, decltype(&LocalFree)> Wide(CommandLineToArgvW(GetCommandLineW(), &Found), &LocalFree);
		std::vector<std::string> Out;
		for (int Index = 0; Wide && Index < Found; ++Index)
		{
			Out.push_back(Utf8Of(Wide.get()[Index]));
		}
		return Out;
#else
		return {Words, Words + Count};
#endif
	}

	std::filesystem::path OwnProgram()
	{
#ifdef _WIN32
		std::wstring Path(32768, L'\0'); // as long as a path of Windows can be
		Path.resize(GetModuleFileNameW(nullptr, Path.data(), static_cast<DWORD>(Path.size())));
		return Path;
#else
		return std::filesystem::read_symlink("/proc/self/exe");
#endif
	}

} // namespace Strata::Core
