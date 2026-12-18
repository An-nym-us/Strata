// Catching a crash in a process that is breaking: the handlers write into memory set aside at the start and into a file
// opened then, and take no lock and ask for no memory. The next start reads that file as a stranger's.
#include "crashes/CrashCatcher.h"

#include "basics/Crypto.h"
#include "basics/Text.h"

#include <Strata/Sdk.h>

#include <algorithm>
#include <atomic>
#include <charconv>
#include <csignal>
#include <cstdio>
#include <cstdint>
#include <ctime>
#include <exception>
#include <fstream>
#include <optional>
#include <typeinfo>

#ifdef _WIN32
#	ifndef NOMINMAX
#		define NOMINMAX
#	endif
#	include <Windows.h>
#	include <process.h>
#else
#	include <dlfcn.h>
#	include <execinfo.h>
#	include <fcntl.h>
#	include <sys/file.h>
#	include <unistd.h>
#endif

namespace Strata::Crashes
{
	namespace
	{
		constexpr size_t MostFramesCaught = 60; // RtlCaptureStackBackTrace takes fewer than 63 with the one it skips
		constexpr size_t TextRoom = size_t(64) * 1024;
		constexpr size_t MostWordBytes = 1500; // of the type and the message: ReportFromText takes 2,000
		constexpr size_t MostKept = 10;
		constexpr size_t MostReadBytes = size_t(1024) * 1024 + 1;

#ifdef _WIN32
		using FFileHandle = HANDLE;
		const FFileHandle NoFile = INVALID_HANDLE_VALUE;
#else
		using FFileHandle = int;
		constexpr FFileHandle NoFile = -1;
#endif

		// Everything a crash needs, set aside before it: nothing is asked for while the process breaks.
		struct FSetAside
		{
			char Id[33] = {};
			char Release[200] = {};
			char Message[MostWordBytes + 1] = {};
			char Module[1040] = {};
#ifdef _WIN32
			wchar_t WideModule[520] = {};
#endif
			void* Frames[MostFramesCaught] = {};
			char Text[TextRoom] = {};
		};
		FSetAside GSetAside;
		std::atomic<bool> GWritten = false;
		std::atomic<FFileHandle> GFile = NoFile;
		std::filesystem::path GPath;
		std::terminate_handler GEarlierTerminate = nullptr;

		// Writes JSON into memory given to it, without asking for more; what does not fit is left out.
		class FAppend
		{
		public:
			FAppend(char* InOut, size_t InRoom)
				: Out(InOut), Room(InRoom)
			{
			}
			void Raw(const char* Text)
			{
				for (; *Text; ++Text)
				{
					Put(*Text);
				}
			}
			// A JSON string's inside, at most `Most` bytes of `Text`; with `bAscii` a byte above 0x7F becomes '?', so
			// that words in the computer's own alphabet stay UTF-8.
			void Escaped(const char* Text, size_t Most, bool bAscii)
			{
				for (size_t At = 0; Text[At] && At < Most; ++At)
				{
					const unsigned char Byte = static_cast<unsigned char>(Text[At]);
					if (Byte == '"' || Byte == '\\')
					{
						Put('\\');
					}
					Put(Byte < 0x20 || (bAscii && Byte > 0x7E) ? '?' : static_cast<char>(Byte));
				}
			}
			void Number(uint64_t Value)
			{
				char Digits[24]; // std::to_chars allocates nothing and takes no lock: it may run in a broken process
				const char* const End = std::to_chars(Digits, Digits + sizeof(Digits), Value).ptr;
				for (const char* At = Digits; At < End; ++At)
				{
					Put(*At);
				}
			}
			size_t Length() const
			{
				return Used;
			}
			bool Fits() const
			{
				return Used < Room;
			}

		private:
			char* Out;
			size_t Room;
			size_t Used = 0;
			void Put(char Letter)
			{
				if (Used < Room)
				{
					Out[Used] = Letter;
				}
				++Used;
			}
		};

		// The stack where it is called, the innermost first, without this function.
		size_t CaptureFrames(void** Frames, size_t Most)
		{
#ifdef _WIN32
			return RtlCaptureStackBackTrace(1, static_cast<DWORD>(Most), Frames, nullptr);
#else
			const int Count = backtrace(Frames, static_cast<int>(Most));
			return Count > 1 ? static_cast<size_t>(Count - 1) : 0;
#endif
		}

		// The file name of the module an address is in, into the memory set aside, and the module's start; false when the
		// address is in none.
		// review: GetModuleHandleExW and dladdr may take the loader's lock, which a crash inside the loader holds
		bool ModuleOf(const void* Address, uintptr_t& Base)
		{
#ifdef _WIN32
			HMODULE Module = nullptr;
			if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, static_cast<LPCWSTR>(Address), &Module) ||
			    GetModuleFileNameW(Module, GSetAside.WideModule, 519) == 0)
			{
				return false;
			}
			const wchar_t* Name = GSetAside.WideModule;
			for (const wchar_t* At = Name; *At; ++At)
			{
				Name = *At == L'\\' || *At == L'/' ? At + 1 : Name;
			}
			const int Size = WideCharToMultiByte(CP_UTF8, 0, Name, -1, GSetAside.Module, sizeof(GSetAside.Module) - 1, nullptr, nullptr);
			GSetAside.Module[Size > 0 ? Size : 0] = '\0';
			Base = reinterpret_cast<uintptr_t>(Module);
#else
			Dl_info Info{};
			if (!dladdr(Address, &Info) || !Info.dli_fname)
			{
				return false;
			}
			const char* Name = Info.dli_fname;
			for (const char* At = Name; *At; ++At)
			{
				Name = *At == '/' ? At + 1 : Name;
			}
			size_t Length = 0;
			for (; Name[Length] && Length < sizeof(GSetAside.Module) - 1; ++Length)
			{
				GSetAside.Module[Length] = Name[Length];
			}
			GSetAside.Module[Length] = '\0';
			Base = reinterpret_cast<uintptr_t>(Info.dli_fbase);
#endif
			return true;
		}

		// A module's file name inside a JSON string: a name that is not UTF-8 is replaced by one plain ASCII stand-in, not
		// escaped byte by byte, because those bytes are not text in a known encoding and \u00XX would invent characters.
		// The stand-in keeps the report valid and readable. Nothing here asks for memory or takes a lock, so a broken
		// process may still call it.
		void AppendModuleName(FAppend& Out, const char* Name)
		{
			// A name longer than a word may be is cut, at the start of a letter: cut inside one, it would not be UTF-8.
			const std::string_view Cut = Core::CutAtLetter(std::string_view(Name), MostWordBytes);
			if (Core::IsUtf8(Cut))
			{
				Out.Escaped(Cut.data(), Cut.size(), false);
			}
			else
			{
				Out.Raw("(a name that is not UTF-8)");
			}
		}

		// One frame as the crash report file has it: the module's file name and the offset of the instruction in it.
		void AppendFrame(FAppend& Out, bool& bFirst, const char* Name, uintptr_t Offset)
		{
			Out.Raw(bFirst ? "{\"module\":\"" : ",{\"module\":\"");
			bFirst = false;
			AppendModuleName(Out, Name);
			Out.Raw("\",\"offset\":");
			Out.Number(Offset);
			Out.Raw(",\"function\":\"\"}");
		}

		// The frames as the crash report file has them: only the file name of a module, never its folder. With `OnlyModule`
		// not null, one frame in that module stands in for the stack, so a test can build a report with any name.
		void AppendFrames(FAppend& Out, void* const* Frames, size_t Count, const char* OnlyModule = nullptr)
		{
			Out.Raw(",\"frames\":[");
			bool bFirst = true;
			if (OnlyModule)
			{
				AppendFrame(Out, bFirst, OnlyModule, 1);
			}
			else
			{
				for (size_t At = 0; At < Count; ++At)
				{
					uintptr_t Base = 0;
					if (!ModuleOf(Frames[At], Base))
					{
						continue;
					}
					AppendFrame(Out, bFirst, GSetAside.Module, reinterpret_cast<uintptr_t>(Frames[At]) - Base);
				}
			}
			Out.Raw("]}");
		}

		// One crash as text, into `Text`: its length, or 0 when it does not fit.
		size_t CrashText(char* Text, size_t Room, const char* Id, const char* Type, const char* Message, void* const* Frames, size_t Count, const char* OnlyModule = nullptr)
		{
			FAppend Out(Text, Room);
			Out.Raw("{\"id\":\"");
			Out.Raw(Id);
			Out.Raw("\",\"when\":");
			Out.Number(static_cast<uint64_t>(std::time(nullptr)));
			Out.Raw(",\"type\":\"");
			Out.Escaped(Type, MostWordBytes, true);
			Out.Raw("\",\"message\":\"");
			Out.Escaped(Message, MostWordBytes, true);
			Out.Raw("\",\"release\":\"");
			Out.Escaped(GSetAside.Release, sizeof(GSetAside.Release), true);
#ifdef _WIN32
			Out.Raw("\",\"system\":\"Windows\"");
#else
			Out.Raw("\",\"system\":\"Linux\"");
#endif
			AppendFrames(Out, Frames, Count, OnlyModule);
			return Out.Fits() ? Out.Length() : 0;
		}

		// Writes this process's crash once, from whichever handler comes first; `First` is the innermost frame where it
		// is known (the address of a fault), or none.
		void WriteCrash(const char* Type, const char* Message, void* First)
		{
			const FFileHandle File = GFile.load();
			if (File == NoFile || GWritten.exchange(true))
			{
				return;
			}
			size_t Count = 0;
			if (First)
			{
				GSetAside.Frames[Count++] = First;
			}
			Count += CaptureFrames(GSetAside.Frames + Count, MostFramesCaught - Count);
			const size_t Length = CrashText(GSetAside.Text, TextRoom, GSetAside.Id, Type, Message, GSetAside.Frames, Count);
#ifdef _WIN32
			DWORD Written = 0;
			WriteFile(File, GSetAside.Text, static_cast<DWORD>(Length), &Written, nullptr);
			FlushFileBuffers(File);
#else
			[[maybe_unused]] const ssize_t Written = write(File, GSetAside.Text, Length);
			fsync(File);
#endif
		}

		// An exception nobody caught, or another call of std::terminate: the heap still works here, so its words are read.
		void OnTerminate() noexcept
		{
			const char* Type = "std::terminate";
			if (const std::exception_ptr Caught = std::current_exception())
			{
				try
				{
					std::rethrow_exception(Caught);
				}
				catch (const std::exception& Error)
				{
					Type = typeid(Error).name();
					std::snprintf(GSetAside.Message, sizeof(GSetAside.Message), "%s", Error.what());
				}
				catch (...)
				{
					Type = "an exception of no known kind";
				}
			}
			WriteCrash(Type, GSetAside.Message, nullptr);
			if (GEarlierTerminate)
			{
				GEarlierTerminate();
			}
			std::abort();
		}

		const char* SignalName(int Signal)
		{
			switch (Signal)
			{
				case SIGSEGV:
					return "SIGSEGV";
				case SIGFPE:
					return "SIGFPE";
				case SIGILL:
					return "SIGILL";
				case SIGABRT:
					return "SIGABRT";
				default:
					return "a signal";
			}
		}

#ifdef _WIN32
		void OnSignal(int Signal) noexcept
		{
			WriteCrash(SignalName(Signal), "", nullptr);
		}

		const char* FaultName(DWORD Code)
		{
			switch (Code)
			{
				case EXCEPTION_ACCESS_VIOLATION:
					return "EXCEPTION_ACCESS_VIOLATION";
				case EXCEPTION_STACK_OVERFLOW:
					return "EXCEPTION_STACK_OVERFLOW";
				case EXCEPTION_INT_DIVIDE_BY_ZERO:
					return "EXCEPTION_INT_DIVIDE_BY_ZERO";
				case EXCEPTION_ILLEGAL_INSTRUCTION:
					return "EXCEPTION_ILLEGAL_INSTRUCTION";
				case 0xE06D7363: // how MSVC throws: one nobody caught reaches here before std::terminate, without its words
					return "a C++ exception nobody caught";
				default:
					return "a fault";
			}
		}

		LONG WINAPI OnFault(EXCEPTION_POINTERS* Fault) noexcept
		{
			WriteCrash(FaultName(Fault->ExceptionRecord->ExceptionCode), "", Fault->ExceptionRecord->ExceptionAddress);
			return EXCEPTION_CONTINUE_SEARCH; // the system ends the process as it would have
		}

		void CatchFaults()
		{
			SetUnhandledExceptionFilter(OnFault);
			std::signal(SIGABRT, OnSignal);
		}
#else
		alignas(16) char GSignalStack[64 * 1024];

		void OnSignal(int Signal, siginfo_t*, void*) noexcept
		{
			WriteCrash(SignalName(Signal), "", nullptr);
		}

		void CatchFaults()
		{
			stack_t Stack{};
			Stack.ss_sp = GSignalStack;
			Stack.ss_size = sizeof(GSignalStack);
			sigaltstack(&Stack, nullptr); // a stack that overflowed leaves none to write with
			struct sigaction Action{};
			Action.sa_sigaction = OnSignal;
			Action.sa_flags = static_cast<int>(SA_SIGINFO | SA_ONSTACK | SA_RESETHAND); // once written, it ends as it would have
			sigemptyset(&Action.sa_mask);
			for (const int Signal : {SIGSEGV, SIGBUS, SIGFPE, SIGILL, SIGABRT})
			{
				sigaction(Signal, &Action, nullptr);
			}
		}
#endif

		FFileHandle OpenOwnFile(const std::filesystem::path& Path)
		{
#ifdef _WIN32
			// shared for reading alone: whoever opens it to take it finds it held while this process runs
			return CreateFileW(Path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
#else
			const int File = open(Path.c_str(), O_CREAT | O_TRUNC | O_WRONLY | O_CLOEXEC, 0600);
			if (File != -1 && flock(File, LOCK_EX | LOCK_NB) != 0)
			{
				close(File);
				return NoFile;
			}
			return File;
#endif
		}

		void CloseFile(FFileHandle File)
		{
#ifdef _WIN32
			CloseHandle(File);
#else
			close(File);
#endif
		}

		// What an ended process's file says; none while its process runs.
		std::optional<std::string> ReadEndedFile(const std::filesystem::path& Path)
		{
#ifdef _WIN32
			const HANDLE File = CreateFileW(Path.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
			if (File == INVALID_HANDLE_VALUE)
			{
				return std::nullopt; // held by its process, which still runs
			}
			std::string Text(MostReadBytes, '\0');
			DWORD Read = 0;
			const BOOL bRead = ReadFile(File, Text.data(), static_cast<DWORD>(Text.size()), &Read, nullptr);
			CloseHandle(File);
			Text.resize(bRead ? Read : 0);
#else
			const int File = open(Path.c_str(), O_RDONLY | O_CLOEXEC);
			if (File == -1 || flock(File, LOCK_EX | LOCK_NB) != 0)
			{
				if (File != -1)
				{
					close(File);
				}
				return std::nullopt;
			}
			std::string Text(MostReadBytes, '\0');
			const ssize_t Read = read(File, Text.data(), Text.size());
			close(File);
			Text.resize(Read > 0 ? static_cast<size_t>(Read) : 0);
#endif
			return Text;
		}

		bool IsNamed(const std::filesystem::path& Path, std::string_view Start)
		{
			const std::string Name = Core::Utf8Of(Path.filename());
			return Name.starts_with(Start) && Name.ends_with(".json");
		}
	} // namespace

	void CatchCrashesInto(const std::filesystem::path& Folder, const std::string& Release)
	{
		if (GFile.load() != NoFile)
		{
			return;
		}
		std::filesystem::create_directories(Folder / "crashes");
#ifdef _WIN32
		const int Process = _getpid();
#else
		const int Process = getpid();
#endif
		GPath = Folder / "crashes" / ("crash-" + std::to_string(Process) + ".json");
		const FFileHandle File = OpenOwnFile(GPath);
		if (File == NoFile)
		{
			throw FError("the crash file " + Core::Utf8Of(GPath) + " cannot be made");
		}
		const std::string Id = Core::Crypto::Hex(Core::Crypto::RandomBytes(16));
		std::copy(Id.begin(), Id.end(), GSetAside.Id);
		std::snprintf(GSetAside.Release, sizeof(GSetAside.Release), "%s", Release.c_str());
		CaptureFrames(GSetAside.Frames, MostFramesCaught); // the unwinder is loaded now, not while the process breaks
		GWritten = false;
		GFile = File;
		GEarlierTerminate = std::set_terminate(OnTerminate);
		CatchFaults();
	}

	void StopCatchingCrashes()
	{
		const FFileHandle File = GFile.exchange(NoFile);
		if (File == NoFile)
		{
			return;
		}
		CloseFile(File);
		std::error_code Ignored;
		std::filesystem::remove(GPath, Ignored);
	}

	std::vector<FCrashReport> TakeEndedCrashes(const std::filesystem::path& Folder)
	{
		std::vector<FCrashReport> Out;
		std::error_code Missing;
		for (const std::filesystem::directory_entry& Entry : std::filesystem::directory_iterator(Folder / "crashes", Missing))
		{
			if (!IsNamed(Entry.path(), "crash-"))
			{
				continue;
			}
			const std::optional<std::string> Text = ReadEndedFile(Entry.path());
			if (!Text)
			{
				continue;
			}
			try
			{
				if (!Text->empty())
				{
					FCrashReport Report = ReportFromText(*Text);
					std::ofstream(Folder / "crashes" / ("report-" + Report.Id + ".json"), std::ios::binary) << ReportAsText(Report);
					Out.push_back(std::move(Report));
				}
			}
			catch (const FError&) // damaged: what a process wrote while it broke, or somebody else's
			{
			}
			std::error_code Ignored;
			std::filesystem::remove(Entry.path(), Ignored);
		}
		QueuedCrashes(Folder);
		return Out;
	}

	std::vector<std::filesystem::path> QueuedCrashes(const std::filesystem::path& Folder)
	{
		std::vector<std::pair<std::filesystem::file_time_type, std::filesystem::path>> Found;
		std::error_code Missing;
		for (const std::filesystem::directory_entry& Entry : std::filesystem::directory_iterator(Folder / "crashes", Missing))
		{
			if (IsNamed(Entry.path(), "report-"))
			{
				Found.emplace_back(Entry.last_write_time(), Entry.path());
			}
		}
		std::sort(Found.begin(), Found.end());
		std::vector<std::filesystem::path> Out;
		for (size_t At = 0; At < Found.size(); ++At)
		{
			std::error_code Ignored;
			if (At + MostKept < Found.size())
			{
				std::filesystem::remove(Found[At].second, Ignored);
			}
			else
			{
				Out.push_back(Found[At].second);
			}
		}
		return Out;
	}

	std::string CrashTextHere(const char* Type, const char* Message)
	{
		std::vector<void*> Frames(MostFramesCaught);
		const size_t Count = CaptureFrames(Frames.data(), Frames.size());
		std::string Text(TextRoom, '\0');
		const std::string Id = Core::Crypto::Hex(Core::Crypto::RandomBytes(16));
		Text.resize(CrashText(Text.data(), Text.size(), Id.c_str(), Type, Message, Frames.data(), Count));
		return Text;
	}

	std::string CrashTextWithModule(const std::string& Module)
	{
		std::string Text(TextRoom, '\0');
		const std::string Id = Core::Crypto::Hex(Core::Crypto::RandomBytes(16));
		Text.resize(CrashText(Text.data(), Text.size(), Id.c_str(), "test", "", nullptr, 0, Module.c_str()));
		return Text;
	}
} // namespace Strata::Crashes
