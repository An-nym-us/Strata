// The texts of the apps in other languages: reading .po files, and the text kept for a language,
// a namespace and a key.
#include "basics/Texts.h"

#include <Strata/Host.h>

#include <algorithm>
#include <cctype>
#include <mutex>

namespace Strata::Core
{
	namespace
	{
		// ---- .po files: one language's texts ------------------------------------------

		// What a line holds between its first and last quote.
		std::string PoString(std::string_view Line)
		{
			const size_t First = Line.find('"'), Last = Line.rfind('"');
			std::string Out;
			if (First == std::string_view::npos || Last <= First)
			{
				return Out;
			}
			for (size_t At = First + 1; At < Last; ++At)
			{
				char Character = Line[At];
				if (Character == '\\' && At + 1 < Last)
				{
					const char Next = Line[++At];
					Character = Next == 'n' ? '\n' : Next == 't' ? '\t'
					                             : Next == 'r'   ? '\r'
					                                             : Next;
				}
				Out += Character;
			}
			return Out;
		}

		// A line without the spaces at either end.
		std::string_view WithoutSpaces(std::string_view Line)
		{
			while (!Line.empty() && std::isspace(static_cast<unsigned char>(Line.back())))
			{
				Line.remove_suffix(1);
			}
			while (!Line.empty() && std::isspace(static_cast<unsigned char>(Line.front())))
			{
				Line.remove_prefix(1);
			}
			return Line;
		}

		// Reads a .po file, line by line: an entry is whole when the next one starts, or at the end.
		class FPoReader
		{
			std::vector<FPoEntry> Entries;
			FPoEntry Entry;
			std::string* Into = nullptr; // what a line of only a quoted text goes on with
			bool bHasText = false;

			void Finish()
			{
				Entries.push_back(std::move(Entry)); // without a text at the end of a file cut short: AddTexts leaves it out
				Entry = FPoEntry{};
				Into = nullptr;
				bHasText = false;
			}
			// A context or a source starts: the entry before it is whole if it has its text.
			void Start(std::string& Part, std::string_view Line)
			{
				if (bHasText)
				{
					Finish();
				}
				Part = PoString(Line);
				Into = &Part;
			}
			void Read(std::string_view Line)
			{
				if (Line.starts_with("msgctxt"))
				{
					Start(Entry.Context, Line);
				}
				else if (Line.starts_with("msgid_plural"))
				{
					Into = nullptr;
				}
				else if (Line.starts_with("msgid"))
				{
					Start(Entry.Source, Line);
				}
				else if (Line.starts_with("msgstr"))
				{
					Entry.Text = PoString(Line);
					Into = &Entry.Text;
					bHasText = true;
				}
				else if (Line.starts_with('"') && Into)
				{
					*Into += PoString(Line);
				}
			}

		public:
			std::vector<FPoEntry> ReadAll(std::string_view Bytes)
			{
				if (Bytes.starts_with("\xEF\xBB\xBF"))
				{
					Bytes.remove_prefix(3);
				}
				for (size_t At = 0; At <= Bytes.size();)
				{
					const size_t End = std::min(Bytes.find('\n', At), Bytes.size());
					Read(WithoutSpaces(Bytes.substr(At, End - At)));
					At = End + 1;
				}
				Finish();
				return std::move(Entries);
			}
		};
	} // namespace

	std::vector<FPoEntry> ReadPoEntries(std::string_view Bytes)
	{
		return FPoReader().ReadAll(Bytes);
	}

	thread_local std::string GLang;

	void FTranslations::Add(const std::string& Lang, std::string_view PoText)
	{
		std::unique_lock Lock(Mutex);
		auto& Table = Tables[Lang];
		for (FPoEntry& Entry : ReadPoEntries(PoText))
		{
			if (!Entry.Context.empty() && !Entry.Text.empty())
			{
				Table[Entry.Context] = {std::move(Entry.Source), &Given.emplace_back(std::move(Entry.Text))};
			}
		}
	}

	const std::string* FTranslations::Find(std::string_view Lang, std::string_view Namespace, std::string_view Key, std::string_view Source) const
	{
		std::string Name(Namespace);
		Name += ',';
		Name += Key;
		std::shared_lock Lock(Mutex);
		for (std::string Try(Lang); !Try.empty();)
		{
			const auto Table = Tables.find(Try);
			if (Table != Tables.end())
			{
				const auto Found = Table->second.find(Name);
				if (Found != Table->second.end() && Found->second.Source == Source)
				{
					return Found->second.Text;
				}
			}
			const size_t Cut = Try.rfind('_');
			Try.resize(Cut == std::string::npos ? 0 : Cut); // fr_BE falls back to fr
		}
		return nullptr;
	}

	std::vector<std::string> FTranslations::Languages() const
	{
		std::shared_lock Lock(Mutex);
		std::vector<std::string> Out;
		for (const auto& Table : Tables)
		{
			Out.push_back(Table.first);
		}
		std::sort(Out.begin(), Out.end());
		return Out;
	}

	FTranslations& Translations()
	{
		static FTranslations Every;
		return Every;
	}

	const std::string* TextFor(std::string_view Lang, std::string_view Namespace, std::string_view Key, std::string_view Source)
	{
		return Translations().Find(Lang, Namespace, Key, Source);
	}
} // namespace Strata::Core

namespace Strata::Host
{

	std::string Translate(const std::string& Lang, const std::string& Namespace, const std::string& Key, const std::string& Source)
	{
		const std::string* Text = Core::TextFor(Lang, Namespace, Key, Source);
		return Text ? *Text : Source;
	}

	std::vector<std::string> Languages()
	{
		return Core::Translations().Languages();
	}

} // namespace Strata::Host
