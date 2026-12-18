// Reading what an app's library says of itself: the interface it was built for, its version, and the "depends" text.
#include "mounting/AppVersions.h"
#include "basics/Text.h"

#include <algorithm>
#include <cctype>

namespace Strata::Core
{

	namespace
	{
		bool IsName(std::string_view Text)
		{
			if (Text.empty() || Text.size() > 64 || Text[0] < 'a' || Text[0] > 'z' || Text == "after")
			{
				return false;
			}
			return std::all_of(Text.begin(), Text.end(), [](char Character)
			{ return (Character >= 'a' && Character <= 'z') || (Character >= '0' && Character <= '9') || Character == '_'; });
		}

		// "1", "1.2", "19.0.1.3": numbers joined by dots.
		bool IsVersion(std::string_view Text)
		{
			if (Text.empty() || Text.size() > 32 || Text.front() == '.' || Text.back() == '.' || Text.find("..") != std::string_view::npos)
			{
				return false;
			}
			return std::all_of(Text.begin(), Text.end(), [](char Character)
			{ return (Character >= '0' && Character <= '9') || Character == '.'; });
		}

		bool IsFingerprint(std::string_view Text)
		{
			return !Text.empty() && Text.size() <= 64 && std::all_of(Text.begin(), Text.end(), [](char Character)
			{ return (Character >= '0' && Character <= '9') || (Character >= 'a' && Character <= 'f'); });
		}

		[[noreturn]] void Refuse(std::string_view Entry, const char* Why)
		{
			throw FError("its dependencies are not written as Strata reads them (see st_app_info in Strata/Abi.h): '" + std::string(Entry) + "' " + Why);
		}

		// "@1.2:8f3a", after the "@": the version of the app needed that the build saw, and the fingerprint of its headers.
		void ReadBuildNote(FAppDef::FNeed& Need, std::string_view Built, const std::string& Entry)
		{
			const size_t Colon = Built.find(':');
			Need.Built = std::string(Built.substr(0, Colon));
			if (Colon != std::string_view::npos)
			{
				Need.Interface = std::string(Built.substr(Colon + 1));
			}
			if (!IsVersion(Need.Built) || (Colon != std::string_view::npos && !IsFingerprint(Need.Interface)))
			{
				Refuse(Entry, "has a build note that is not \"@<version>:<fingerprint>\"");
			}
		}

		// "sale 1.2 @1.4:8f3a": an app that is needed, the oldest version that will do, and what the build saw.
		FAppDef::FNeed ReadNeed(const std::vector<std::string>& Words, const std::string& Entry)
		{
			FAppDef::FNeed Need;
			Need.App = Words[0];
			if (!IsName(Need.App))
			{
				Refuse(Entry, "does not start with an app name (lowercase letters, digits and '_')");
			}
			size_t At = 1;
			if (At < Words.size() && Words[At][0] != '@')
			{
				Need.Min = Words[At++];
				if (!IsVersion(Need.Min))
				{
					Refuse(Entry, "has a version that is not numbers and dots");
				}
			}
			if (At < Words.size() && Words[At][0] == '@')
			{
				ReadBuildNote(Need, std::string_view(Words[At++]).substr(1), Entry);
			}
			if (At != Words.size())
			{
				Refuse(Entry, "has more than a name, a version and a build note");
			}
			return Need;
		}

		// One entry of the "depends" text, cut into words: "after crm", "=8f3a", or an app that is needed.
		void ReadEntry(FAppDef& App, const std::vector<std::string>& Words, const std::string& Entry)
		{
			if (Words[0] == "after")
			{
				if (Words.size() != 2 || !IsName(Words[1]))
				{
					Refuse(Entry, "should be \"after <app>\"");
				}
				App.After.push_back(Words[1]);
				return;
			}
			if (Words[0][0] == '=')
			{
				if (Words.size() != 1 || !IsFingerprint(std::string_view(Words[0]).substr(1)) || !App.Interface.empty())
				{
					Refuse(Entry, "should be one \"=<fingerprint>\" in lowercase hexadecimal");
				}
				App.Interface = Words[0].substr(1);
				return;
			}
			FAppDef::FNeed Need = ReadNeed(Words, Entry);
			if (Need.App == App.Name || std::find(App.Depends.begin(), App.Depends.end(), Need.App) != App.Depends.end())
			{
				Refuse(Entry, "names an app twice, or the app itself");
			}
			App.Depends.push_back(Need.App);
			App.Needs.push_back(std::move(Need));
		}
	} // namespace

	std::string MajorVersion(std::string_view Version)
	{
		const std::string_view First = Version.substr(0, Version.find('.'));
		const size_t Digit = First.find_first_not_of('0');
		return Digit == std::string_view::npos ? "0" : std::string(First.substr(Digit));
	}

	bool DoesVersionFit(const std::string& Min, const std::string& Version)
	{
		return Min.empty() || (CompareVersions(Version, Min) >= 0 && MajorVersion(Version) == MajorVersion(Min));
	}

	std::string VersionRangeText(const std::string& Min)
	{
		return Min + " or newer, below " + std::to_string(std::stoll(MajorVersion(Min).substr(0, 15)) + 1) + ".0";
	}

	int CompareVersions(std::string_view Left, std::string_view Right)
	{
		size_t LeftAt = 0, RightAt = 0;
		const auto Part = [](std::string_view Text, size_t& At)
		{
			long long Number = 0;
			for (; At < Text.size() && Text[At] != '.'; ++At)
			{
				if (std::isdigit(static_cast<unsigned char>(Text[At])) && Number < 100000000000LL)
				{
					Number = Number * 10 + (Text[At] - '0');
				}
			}
			++At;
			return Number;
		};
		while (LeftAt < Left.size() || RightAt < Right.size())
		{
			const long long First = Part(Left, LeftAt), Second = Part(Right, RightAt);
			if (First != Second)
			{
				return First < Second ? -1 : 1;
			}
		}
		return 0;
	}

	void ReadDepends(FAppDef& App, std::string_view Text)
	{
		if (!IsName(App.Name))
		{
			throw FError("its name '" + App.Name + "' is not lowercase letters, digits and '_', starting with a letter");
		}
		if (!IsVersion(App.Version))
		{ // the apps built against it carry it in their build notes, which must stay readable
			throw FError("its version '" + App.Version + "' is not numbers and dots (\"1.2\")");
		}
		while (!Text.empty())
		{
			const size_t Comma = Text.find(',');
			const std::string Entry(Text.substr(0, Comma));
			Text = Comma == std::string_view::npos ? std::string_view() : Text.substr(Comma + 1);
			const std::vector<std::string> Words = Split(Entry, ' ');
			if (!Words.empty())
			{
				ReadEntry(App, Words, Entry);
			}
		}
	}

	std::string WhyUnreadable(const st_app_info& Info)
	{
		if (Info.abi_version < STRATA_ABI_OLDEST || Info.abi_version > STRATA_ABI_VERSION)
		{
			return "it was built for Strata interface v" + std::to_string(Info.abi_version) + ", this host speaks v" + std::to_string(STRATA_ABI_VERSION) +
			       (Info.abi_version > STRATA_ABI_VERSION ? ": it needs a newer Strata" : ": it is stale, rebuild it");
		}
		// The table of functions an older library knows is the beginning of this host's; the other structs are the same.
		constexpr uint64_t Ours = STRATA_LAYOUT_HASH, Structs = (uint64_t{1} << STRATA_LAYOUT_TABLE_BITS) - 1;
		const bool bSameStructs = (Info.layout_hash & Structs) == (Ours & Structs);
		const bool bTableIsKnown = (Info.layout_hash >> STRATA_LAYOUT_TABLE_BITS) <= (Ours >> STRATA_LAYOUT_TABLE_BITS);
		return bSameStructs && bTableIsKnown && Info.struct_size <= sizeof(st_app_info) ? "" : "its data layout does not match this host (different SDK headers or struct packing settings)";
	}

	const st_app_info* InfoOf(st_entry_fn Entry, std::string& ErrorText)
	{
		const st_app_info* Info = Entry();
		if (!Info)
		{
			ErrorText = "its entry point returned nothing";
			return nullptr;
		}
		// The first two fields are checked before anything else is trusted.
		const std::string Why = WhyUnreadable(*Info);
		if (!Why.empty())
		{
			ErrorText = Why;
			return nullptr;
		}
		if (!Info->name || !*Info->name || !Info->define)
		{
			ErrorText = "it does not declare an app name";
			return nullptr;
		}
		return Info;
	}

} // namespace Strata::Core
