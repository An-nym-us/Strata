// The fuzz harness: what every fuzz target shares. A target is one reader of outside text,
// given bytes; the rule for each is that only the reader's own refusal (Strata::FError)
// may come out: never a crash, never another exception, never more than a few seconds.
//
// Each target file is built twice: alone with libFuzzer and AddressSanitizer
// (tests/fuzz/CMakeLists.txt, tools/test.ps1 -Fuzz), and inside strata_tests, which
// replays every saved input (tests/fuzz/seeds/<Key>, tests/fuzz/finds/<Key>) on each check.
#pragma once

#include <Strata/Host.h>
#include <Strata/Sdk.h>

#include <string>
#include <string_view>
#include <vector>

namespace Strata::Fuzz
{
	using FTarget = void (*)(std::string_view Input);

	struct FEntry
	{
		const char* Key; // the folder its inputs are kept in
		FTarget FunctionPointer;
	};

	// Every target linked into this program, in the order they were added.
	std::vector<FEntry>& Targets();
	bool Add(const char* Key, FTarget FunctionPointer);

	// Runs one input through a target: Strata::FError is the reader's refusal and passes;
	// anything else is a find, an FFault too (another exception that came out of a model
	// method as an error). In a fuzz program a find aborts, so libFuzzer keeps the input.
	void RunOne(const FEntry& Target, std::string_view Input);

	// What the reader did is wrong although nothing crashed: a find.
	[[noreturn]] void Found(const std::string& What);
	inline void Expect(bool bHolds, const char* What)
	{
		if (!bHolds)
		{
			Found(What);
		}
	}

	// The database every target works on, made once per process where `Storage` says, with the
	// contacts and sale apps and the harness's own app (a model with every kind of field).
	inline std::string Storage = "memory"; // strata_tests sets the one its tests use: what PostgreSQL gives back is read too
	void Setup();
	// Files are kept in a folder of the computer's temporary ones, where nothing else said where.
	void KeepFiles();
	// A fresh environment for one input. Whatever it wrote is undone when it goes, so the
	// store is as the input found it and a find replays the same way.
	struct FScope
	{
		FScope();
		~FScope();
		FScope(const FScope&) = delete;
		FScope& operator=(const FScope&) = delete;
		Strata::FEnv Env() const
		{
			return Strata::FEnv(Handle.get());
		}
		st_env* Raw() const
		{
			return Handle.get();
		}

	private:
		Host::FEnvPtr Handle;
	};

	// While it lives, whatever is saved on fuzz.thing is refused once all of it is done: for requests, which
	// keep what they did by themselves.
	struct FTakenBack
	{
		FTakenBack();
		~FTakenBack();
		FTakenBack(const FTakenBack&) = delete;
		FTakenBack& operator=(const FTakenBack&) = delete;
	};

	// The administrator, logged in with a password made for this.
	inline constexpr const char* Password = "a password for fuzzing";
	const std::string& AdministratorsCookie();

	// A request written as text: "METHOD /path", then a header a line ("Name: value") up to an empty line, then the body.
	struct FWrittenRequest
	{
		std::string Method, Path, Body;
		std::vector<std::pair<std::string, std::string>> Headers;
	};
	FWrittenRequest ReadRequest(std::string_view Input);

	// Splits an input into parts at a line holding only "====", for targets that take several texts.
	std::vector<std::string_view> Parts(std::string_view Input, size_t Most);

	// What a client is sent for a view (get_view), plainly and in French: it must be well-formed
	// XML, and every condition the server adds as JSON (domain-json, context-json) must be JSON.
	void ShowView(const Strata::FEnv& Env, const char* Model, int64_t ViewId);

	// Raised in strata_tests instead of aborting, so a replayed find is reported and the run goes on.
	struct FFound
	{
		std::string What;
	};
} // namespace Strata::Fuzz

// Declares a fuzz target: STRATA_FUZZ_TARGET(PyValue) { ... Input ... }
#define STRATA_FUZZ_TARGET(Key)                                                                  \
	static void Fuzz##Key(std::string_view Input);                                               \
	[[maybe_unused]] static const bool Fuzz##Key##Added = ::Strata::Fuzz::Add(#Key, &Fuzz##Key); \
	static void Fuzz##Key(std::string_view Input)
