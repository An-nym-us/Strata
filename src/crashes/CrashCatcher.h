// Catching a crash: what ends the process (a fault, an abort, an exception nobody caught) is written to a file opened at the
// start, into memory set aside then, without taking a lock or asking for memory. The next start takes the files of
// processes that ended, and keeps them as crash reports until they are sent.
#pragma once

#include "crashes/CrashReport.h"

#include <filesystem>
#include <string>
#include <vector>

namespace Strata::Crashes
{
	// From now on a crash of this process is written to a file of its own in `Folder`/crashes, which the process holds
	// open and locked while it runs. Once per process; `Release` names the build.
	void CatchCrashesInto(const std::filesystem::path& Folder, const std::string& Release);

	// A clean end: this process's file goes, and a crash is no longer caught.
	void StopCatchingCrashes();

	// The crashes of processes that have ended, newly found: each is kept in `Folder`/crashes as a report to be sent
	// (QueuedCrashes), and its process's file goes. The file of a process that still runs is left alone, as is one that
	// holds no crash; a damaged one goes. Call it before CatchCrashesInto, so that a file of an earlier process with
	// this one's number is read first.
	std::vector<FCrashReport> TakeEndedCrashes(const std::filesystem::path& Folder);

	// The reports kept to be sent, the oldest first: the ten newest at the most, the rest go.
	std::vector<std::filesystem::path> QueuedCrashes(const std::filesystem::path& Folder);

	// What a crash writes, in the shape ReportFromText reads, for a test to read without crashing: `Type` and `Message`
	// as given, and the frames of the stack where it is called.
	std::string CrashTextHere(const char* Type, const char* Message);

	// What a crash writes with one frame in `Module` at offset 1: for a test to build a report with a module name no file
	// on this computer has.
	std::string CrashTextWithModule(const std::string& Module);
} // namespace Strata::Crashes
