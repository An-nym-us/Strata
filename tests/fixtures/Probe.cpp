// Breaks one safety rule on purpose, the one named on the command line, so that a check can see the
// build stop it (tools/check.mjs: protect and sanitize). strata_probe is built with the same switches
// as the host, strata_probe_bare with none. When nothing stops it, it says so and ends normally (0).
//
//   strata_probe stack      writes 4 bytes past a buffer on the stack   stopped by /GS, -fstack-protector
//                           (onto the check value /GS puts there, short of the return address)
//   strata_probe return     returns to another place than its caller    stopped by the shadow stack (cet);
//                           ends 4 when the shadow stack is off in this process (no /CETCOMPAT, or
//                           a processor or Windows without it)
//   strata_probe stl        reads past the end of a std::vector         stopped by the hardened library
//   strata_probe guard      calls into the middle of a function         stopped by control-flow guard
//   strata_probe sdl        reads through a pointer after delete        stopped by /sdl (the pointer is spoiled)
//   strata_probe heap       reads past a block on the heap              stopped by the address sanitizer
//   strata_probe overflow   adds past the largest int                   stopped by the undefined-behaviour sanitizer
#include <climits>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#ifdef _WIN32
#	include <intrin.h>
#	include <windows.h>
#	include <werapi.h>
#endif

#ifdef _MSC_VER
#	define PROBE_NOINLINE __declspec(noinline)
#else
#	define PROBE_NOINLINE __attribute__((noinline))
#	pragma GCC diagnostic ignored "-Wpragmas"
#	pragma GCC diagnostic ignored "-Wuse-after-free"
#endif

namespace
{
	// Each value comes from the command line's length, so the compiler cannot see the rule broken.
	PROBE_NOINLINE int OverrunStack(const std::string& Text)
	{
		char Buffer[16];
		std::memcpy(Buffer, Text.data(), Text.size());
		return Buffer[0] + Buffer[15];
	}

#ifdef _WIN32
	// Where ReturnElsewhere lands when nothing stops it. It is entered by a return, not a call, so
	// the stack is aligned wrongly for the C library: only plain system calls are used.
	PROBE_NOINLINE void Landed()
	{
		static const char Text[] = "return: went through\n";
		DWORD Written = 0;
		WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), Text, sizeof(Text) - 1, &Written, nullptr);
		TerminateProcess(GetCurrentProcess(), 0);
	}

	// Overwrites its own return address, as a stack overrun aimed past /GS's check value would.
	PROBE_NOINLINE int ReturnElsewhere(int One)
	{
		PROCESS_MITIGATION_USER_SHADOW_STACK_POLICY Policy{};
		if (!GetProcessMitigationPolicy(GetCurrentProcess(), ProcessUserShadowStackPolicy, &Policy, sizeof(Policy)) || !Policy.EnableUserShadowStack)
		{
			std::printf("return: the shadow stack is off in this process\n");
			std::fflush(stdout);
			TerminateProcess(GetCurrentProcess(), 4);
		}
		void** Slot = static_cast<void**>(_AddressOfReturnAddress());
		if (One)
		{
			*Slot = reinterpret_cast<void*>(&Landed);
		}
		return One;
	}
#endif

	PROBE_NOINLINE int ReadPastVector(size_t Index)
	{
		std::vector<int> Values(4, 1);
		return Values[Index];
	}

	PROBE_NOINLINE int Target()
	{
		return 7;
	}

	PROBE_NOINLINE int CallIntoTheMiddle(uintptr_t Offset)
	{
		volatile uintptr_t Address = reinterpret_cast<uintptr_t>(&Target) + Offset;
		return reinterpret_cast<int (*)()>(Address)();
	}

	PROBE_NOINLINE int ReadAfterDelete(int Value)
	{
		int* Kept = new int(Value);
		delete Kept;
#ifdef _MSC_VER
#	pragma warning(suppress : 6001) // reading what was deleted is what this probe is for
#endif
		int* volatile Seen = Kept;
		return *Seen;
	}

	PROBE_NOINLINE int ReadPastHeap(size_t Index)
	{
		int* Block = new int[4]{1, 2, 3, 4};
		const int Value = Block[Index];
		delete[] Block;
		return Value;
	}

	PROBE_NOINLINE int AddPastMost(int By)
	{
		volatile int Most = INT_MAX;
		return Most + By;
	}
} // namespace

int main(int ArgCount, char** Args)
{
#ifdef _WIN32
	// A stopped probe is expected: no error window may wait for someone to click it.
	SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
	WerSetFlags(WER_FAULT_REPORTING_NO_UI);
#endif
	const std::string Rule = ArgCount > 1 ? Args[1] : "";
	const int One = ArgCount > 1 ? 1 : 0; // 1, unknown to the compiler
	int Result = 0;
	if (Rule == "stack")
	{
		Result = OverrunStack(std::string(static_cast<size_t>(20 * One), 'x'));
	}
#ifdef _WIN32
	else if (Rule == "return")
	{
		Result = ReturnElsewhere(One);
	}
#endif
	else if (Rule == "stl")
	{
		Result = ReadPastVector(static_cast<size_t>(10 * One));
	}
	else if (Rule == "guard")
	{
		Result = CallIntoTheMiddle(static_cast<uintptr_t>(One));
	}
	else if (Rule == "sdl")
	{
		Result = ReadAfterDelete(One);
	}
	else if (Rule == "heap")
	{
		Result = ReadPastHeap(static_cast<size_t>(4 * One));
	}
	else if (Rule == "overflow")
	{
		Result = AddPastMost(One);
	}
	else
	{
		std::printf("usage: strata_probe stack|return|stl|guard|sdl|heap|overflow\n");
		return 2;
	}
	std::printf("%s: went through (%d)\n", Rule.c_str(), Result);
	return 0;
}
