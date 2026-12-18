// The apps' texts in other languages: taken in from .po files, and looked up for the language of the work being done.
#pragma once

#include <deque>
#include <shared_mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace Strata::Core
{

	// The language of the work being done on this thread: the context value "lang" last set.
	extern thread_local std::string GLang;

	// The texts of every mounted app, a table for each language. Read by many requests while an app is mounted or upgraded.
	class FTranslations
	{
	public:
		// Takes in one language's .po file; a text that is there already is replaced.
		void Add(const std::string& Lang, std::string_view PoText);
		// The text kept for (namespace, key) in a language ("fr_BE" falls back to "fr"), if its source is still `Source`.
		// It stays where it is for as long as the process runs, also when another takes its place: apps hold on to it.
		const std::string* Find(std::string_view Lang, std::string_view Namespace, std::string_view Key, std::string_view Source) const;
		std::vector<std::string> Languages() const;

	private:
		struct FEntry
		{
			std::string Source;
			const std::string* Text = nullptr; // one of Given
		};
		mutable std::shared_mutex Mutex;
		std::unordered_map<std::string, std::unordered_map<std::string, FEntry>> Tables; // by language, then "Namespace,Key"
		std::deque<std::string> Given;                                                   // every text there ever was
	};
	FTranslations& Translations(); // those of this process
	const std::string* TextFor(std::string_view Lang, std::string_view Namespace, std::string_view Key, std::string_view Source);
	// One entry of a .po file: its context (the key), the text it translates, and the translation.
	struct FPoEntry
	{
		std::string Context, Source, Text;
	};
	// The entries of a .po file, with a text wrapped over several lines put back together.
	std::vector<FPoEntry> ReadPoEntries(std::string_view Bytes);

} // namespace Strata::Core
