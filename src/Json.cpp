// The one place the host core reads JSON text: checking what a Json field is given.
#include "Core.h"

#include <json.hpp>

namespace Strata::Core
{

	bool NormalizeJson(const std::string& In, std::string& Out)
	{
		const nlohmann::json Parsed = nlohmann::json::parse(In, nullptr, false);
		if (Parsed.is_discarded())
		{
			return false;
		}
		Out = Parsed.dump();
		return true;
	}

} // namespace Strata::Core
