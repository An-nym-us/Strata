// Breaks one safety rule on purpose, the one named on the command line, so that a check can see the
// build stop it (tools/check.mjs: protect and sanitize). It is built with the same switches as the
// host. When nothing stops it, it says so and ends normally (0).
//
//   strata_probe stack      writes past a buffer on the stack           stopped by /GS, -fstack-protector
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
		Result = OverrunStack(std::string(64 * One, 'x'));
	}
	else if (Rule == "stl")
	{
		Result = ReadPastVector(10 * One);
	}
	else if (Rule == "guard")
	{
		Result = CallIntoTheMiddle(One);
	}
	else if (Rule == "sdl")
	{
		Result = ReadAfterDelete(One);
	}
	else if (Rule == "heap")
	{
		Result = ReadPastHeap(4 * One);
	}
	else if (Rule == "overflow")
	{
		Result = AddPastMost(One);
	}
	else
	{
		std::printf("usage: strata_probe stack|stl|guard|sdl|heap|overflow\n");
		return 2;
	}
	std::printf("%s: went through (%d)\n", Rule.c_str(), Result);
	return 0;
}
