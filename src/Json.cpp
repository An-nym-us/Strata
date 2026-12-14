// The one place the host core reads JSON text: checking what a Json field is given, and how deep JSON text goes.
#include "Core.h"

#include <json.hpp>

namespace Strata::Core
{

	bool NestedDeeperThan(std::string_view Json, int Most)
	{
		int Depth = 0;
		bool bText = false;
		for (size_t At = 0; At < Json.size(); ++At)
		{
			const char Character = Json[At];
			if (bText)
			{
				At += Character == '\\' ? 1 : 0;
				bText = Character != '"';
			}
			else if (Character == '"')
			{
				bText = true;
			}
			else if (Character == '[' || Character == '{')
			{
				if (++Depth > Most)
				{
					return true;
				}
			}
			else if (Character == ']' || Character == '}')
			{
				--Depth;
			}
		}
		return false;
	}

	bool NormalizeJson(const std::string& In, std::string& Out)
	{
		if (NestedDeeperThan(In, DeepestJson))
		{ // nlohmann reads deep text without trouble, but writes it out by calling itself once per level
			return false;
		}
		const nlohmann::json Parsed = nlohmann::json::parse(In, nullptr, false);
		if (Parsed.is_discarded())
		{
			return false;
		}
		Out = Parsed.dump();
		return true;
	}

} // namespace Strata::Core
