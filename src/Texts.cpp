// The texts of the apps in other languages: reading .po files, and the text kept for a language,
// a namespace and a key. And the pictures they ship.
#include "Core.h"
#include "Crypto.h"

#include <algorithm>
#include <cctype>
#include <mutex>

namespace Strata::Core
{
	namespace
	{
		// ---- .po files: one language's texts ------------------------------------------

		struct FPoEntry
		{
			std::string Context, Source, Text;
		};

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

	void AddTexts(FRuntime& Runtime, const std::string& Lang, std::string_view PoText)
	{
		std::unique_lock Lock(Runtime.TextMu);
		auto& Table = Runtime.Texts[Lang];
		for (FPoEntry& Entry : FPoReader().ReadAll(PoText))
		{
			if (!Entry.Context.empty() && !Entry.Text.empty())
			{
				Table[Entry.Context] = {std::move(Entry.Source), std::move(Entry.Text)};
			}
		}
	}

	std::string DeclaredText(const FModelClass* Model, const std::string& Key, const std::string& Source)
	{
		const std::string* Text = GLang.empty() || Source.empty() ? nullptr : TextFor(GLang, Model->NameText, Key, Source);
		return Text ? *Text : Source;
	}

	const std::string* TextFor(std::string_view Lang, std::string_view Namespace, std::string_view Key, std::string_view Source)
	{
		FRuntime& Runtime = TheRuntime();
		std::string Name(Namespace);
		Name += ',';
		Name += Key;
		std::shared_lock Lock(Runtime.TextMu);
		for (std::string Try(Lang); !Try.empty();)
		{
			const auto Table = Runtime.Texts.find(Try);
			if (Table != Runtime.Texts.end())
			{
				const auto Found = Table->second.find(Name);
				if (Found != Table->second.end() && Found->second.first == Source)
				{
					return &Found->second.second; // tables only grow: the text stays where it is
				}
			}
			const size_t Cut = Try.rfind('_');
			Try.resize(Cut == std::string::npos ? 0 : Cut); // fr_BE falls back to fr
		}
		return nullptr;
	}
} // namespace Strata::Core

namespace Strata::Host
{

	using namespace Strata::Core;

	std::string Translate(const std::string& Lang, const std::string& Namespace, const std::string& Key, const std::string& Source)
	{
		const std::string* Text = Core::TextFor(Lang, Namespace, Key, Source);
		return Text ? *Text : Source;
	}

	std::vector<FTextInfo> ModelTexts(const std::string& App)
	{
		FRuntime& Runtime = TheRuntime();
		std::unique_lock Lock(Runtime.Mutex);
		std::vector<FTextInfo> Out;
		for (const auto& Model : Runtime.OwningDatabase().ModelRegistry->Models)
		{
			// The model's own description belongs to the app that first declared it.
			for (const FNode& Node : Model->InheritanceOrder)
			{
				if (Node.Definition && !Node.Definition->bExtends && Node.Definition->Name == Model->Name && Node.Definition->App->Name == App && !Model->Description.empty())
				{
					Out.push_back({Model->NameText, "model", Model->Description});
				}
			}
			for (const FModelDef* const Definition : Model->Defs)
			{
				for (const FConstraintDef& Rule : Definition->Constraints)
				{
					if (Definition->App->Name == App && !Rule.Message.empty())
					{
						Out.push_back({Model->NameText, "rule." + NameToText(Rule.Name), Rule.Message});
					}
				}
			}
			for (const Core::FField& Field : Model->Fields)
			{
				if (std::find(Field.Apps.begin(), Field.Apps.end(), App) == Field.Apps.end() || Field.bInherited)
				{
					continue;
				}
				const std::string Name = NameToText(Field.Name);
				if (!Field.Label.empty())
				{
					Out.push_back({Model->NameText, "field." + Name, Field.Label});
				}
				if (!Field.Help.empty())
				{
					Out.push_back({Model->NameText, "help." + Name, Field.Help});
				}
				for (const auto& [Value, Label] : Field.Selection)
				{
					Out.push_back({Model->NameText, "selection." + Name + "." + Value, Label});
				}
			}
		}
		std::vector<std::array<std::string, 3>> Screens;
		ScreenTexts(Runtime.OwningDatabase(), App, Screens);
		for (const auto& Text : Screens)
		{
			Out.push_back({Text[0], Text[1], Text[2]});
		}
		return Out;
	}

	std::string Picture(const std::string& App, const std::string& Name)
	{
		const FRuntime& Runtime = TheRuntime();
		std::shared_lock Lock(TheRuntime().Mutex);
		const size_t DotAt = Name.rfind('.');
		const std::string Kind = DotAt == std::string::npos ? "" : Name.substr(DotAt + 1);
		const char* const Type = Kind == "svg" ? "image/svg+xml" : Kind == "png" ? "image/png"
		                                                                         : nullptr;
		const auto Found = Runtime.ByName.find(App);
		if (!Type || Found == Runtime.ByName.end())
		{
			return "";
		}
		for (const FAppDef::FFile& File : Found->second->Pictures)
		{
			if (File.Name == Name)
			{
				return std::string("data:") + Type + ";base64," + Crypto::ToBase64(File.Bytes, Crypto::EBase64::Standard);
			}
		}
		return "";
	}

	std::vector<std::string> Languages()
	{
		FRuntime& Runtime = TheRuntime();
		std::shared_lock Lock(Runtime.TextMu);
		std::vector<std::string> Out;
		for (const auto& Table : Runtime.Texts)
		{
			Out.push_back(Table.first);
		}
		std::sort(Out.begin(), Out.end());
		return Out;
	}

} // namespace Strata::Host
