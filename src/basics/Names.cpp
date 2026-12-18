// Names: the number each text of the code goes by. Those of the code are kept for good (MakePermanentName); a text
// from a request gets one that is lent, and gone with the request (MakeRequestName). See Values.h.
#include "basics/Values.h"

#include <deque>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <unordered_map>

namespace Strata::Core
{

	namespace
	{

		struct FNameTable
		{
			std::shared_mutex Mutex;
			std::deque<std::string> Strs{std::string()};
			std::unordered_map<std::string_view, st_name> Ids;
		};
		FNameTable& Names()
		{
			static FNameTable Table;
			return Table;
		}

	} // namespace

	st_name MakePermanentName(std::string_view Text)
	{
		if (Text.empty())
		{
			return 0;
		}
		FNameTable& Table = Names();
		{
			std::shared_lock Lock(Table.Mutex);
			auto FoundEntry = Table.Ids.find(Text);
			if (FoundEntry != Table.Ids.end())
			{
				return FoundEntry->second;
			}
		}
		std::unique_lock Lock(Table.Mutex);
		auto FoundEntry = Table.Ids.find(Text);
		if (FoundEntry != Table.Ids.end())
		{
			return FoundEntry->second;
		}
		Table.Strs.emplace_back(Text);
		st_name Id = static_cast<st_name>(Table.Strs.size() - 1);
		Table.Ids.emplace(std::string_view(Table.Strs.back()), Id);
		return Id;
	}

	st_name FindPermanentName(std::string_view Text)
	{
		FNameTable& Table = Names();
		std::shared_lock Lock(Table.Mutex);
		auto FoundEntry = Table.Ids.find(Text);
		return FoundEntry == Table.Ids.end() ? 0 : FoundEntry->second;
	}

	namespace
	{

		// The names lent to the request this thread is answering, oldest first.
		struct FRequestNames
		{
			std::deque<std::string> Strs;
			std::unordered_map<std::string_view, st_name> Ids;
		};
		thread_local FRequestNames GRequestNames;

	} // namespace

	st_name MakeRequestName(std::string_view Text)
	{
		if (Text.empty())
		{
			return 0;
		}
		if (const st_name Kept = FindPermanentName(Text))
		{
			return Kept;
		}
		if (const auto FoundEntry = GRequestNames.Ids.find(Text); FoundEntry != GRequestNames.Ids.end())
		{
			return FoundEntry->second;
		}
		GRequestNames.Strs.emplace_back(Text);
		const st_name Id = RequestNameBit | static_cast<st_name>(GRequestNames.Strs.size() - 1);
		GRequestNames.Ids.emplace(std::string_view(GRequestNames.Strs.back()), Id);
		return Id;
	}

	FRequestNamesScope::FRequestNamesScope()
		: Before(GRequestNames.Strs.size())
	{
	}

	FRequestNamesScope::~FRequestNamesScope()
	{
		while (GRequestNames.Strs.size() > Before)
		{
			GRequestNames.Ids.erase(GRequestNames.Strs.back());
			GRequestNames.Strs.pop_back();
		}
	}

	bool IsSameName(st_name Left, st_name Right)
	{
		// untested (without "((Left | Right) & RequestNameBit)"): two permanent names are never one text, so comparing them only takes longer
		return Left == Right || (((Left | Right) & RequestNameBit) && NameToText(Left) == NameToText(Right));
	}

	st_str NameToTextView(st_name Name)
	{
		if (Name & RequestNameBit)
		{
			const size_t At = Name & ~RequestNameBit;
			return At < GRequestNames.Strs.size() ? st_str{GRequestNames.Strs[At].data(), GRequestNames.Strs[At].size()} : st_str{"", 0};
		}
		FNameTable& Table = Names();
		std::shared_lock Lock(Table.Mutex);
		if (Name >= Table.Strs.size())
		{
			return st_str{"", 0};
		}
		return st_str{Table.Strs[Name].data(), Table.Strs[Name].size()};
	}

	std::string NameToText(st_name Name)
	{
		st_str Text = NameToTextView(Name);
		return std::string(Text.ptr, static_cast<size_t>(Text.len));
	}

	std::string Lower(std::string_view Text)
	{
		std::string Out(Text);
		std::transform(Out.begin(), Out.end(), Out.begin(), [](char Character)
		{ return static_cast<char>(Character >= 'A' && Character <= 'Z' ? Character + 32 : Character); });
		return Out;
	}

} // namespace Strata::Core
