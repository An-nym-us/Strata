// A program started by this one and gone with it: text can be written to it, and the lines it prints are read as they come.
#pragma once

#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace Strata::Core
{

	// What a program finds in its environment beside, or in place of, what this one has in its own. Passwords go this way: the
	// words a program is started with can be read by everybody on the computer.
	using FEnvironment = std::map<std::string, std::string>;

	class FChildProcess
	{
	public:
		// Starts `Program` with these words after its name, no shell between. `OnLine` is told each line it prints, on either of its
		// outputs, from a thread of its own. Throws an FError when it cannot be started.
		FChildProcess(const std::filesystem::path& Program, const std::vector<std::string>& Words, std::function<void(const std::string&)> OnLine, const FEnvironment& Environment = {});
		// Stops it: Stop(), with ten seconds' patience.
		~FChildProcess();
		FChildProcess(const FChildProcess&) = delete;
		FChildProcess& operator=(const FChildProcess&) = delete;

		// Writes a line to what it reads from. One that is gone reads nothing: that is no error here.
		void WriteLine(const std::string& Text);
		bool IsRunning() const;
		// What it ended with, 0 when all went well; none while it runs.
		std::optional<int> EndedWith() const;
		// Closes what it reads from, which a program made for this takes as the word to end, and waits. One that has not
		// ended after so many seconds is ended.
		void Stop(int Seconds);

	private:
		struct FImpl;
		std::unique_ptr<FImpl> Impl;
	};

	struct FProgramResult
	{
		int Code = 0;                   // what it ended with: 0 when all went well
		std::vector<std::string> Lines; // the last it printed, a hundred at the most
	};
	// Runs a program to its end; `Given` is a line it reads. `MayGoOn` is asked while it runs: it is ended when that says no,
	// and this throws.
	FProgramResult RunToEnd(const std::filesystem::path& Program, const std::vector<std::string>& Words, const FEnvironment& Environment, const std::string& Given, const std::function<bool()>& MayGoOn);
	// Where a program of this name is: in `Folder`, or without one in the folders the system looks for programs in. Throws when
	// it is in none.
	std::filesystem::path FindProgram(const std::string& Name, const std::string& Folder);

	// Called first in main(): writing to a connection or a program that is gone is an error to handle, not, as Linux has it
	// by default, the end of this whole program (SIGPIPE). On Windows there is nothing to do.
	void KeepRunningWhenReadersLeave();
	// The words this program was started with, its own name first, in UTF-8: what main() gets on Windows is in an alphabet of the
	// computer's country.
	std::vector<std::string> WordsOfThisProgram(int Count, const char* const* Words);
	// This program's own file.
	std::filesystem::path OwnProgram();

} // namespace Strata::Core
