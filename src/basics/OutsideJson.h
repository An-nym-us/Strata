// JSON text from outside (a request, a cell of a sheet) read in a time that grows with its length and no more.
#pragma once

#include <json.hpp>

#include <string_view>

namespace Strata::Core
{
	// The kind of JSON that keeps keys in order looks each new key up among those before it, so an object of very many keys
	// took the square of their number to read. This reads into the kind that sorts its keys, then moves them over as they are:
	// keys come out sorted, and of a key given twice the last is kept. Deeper than DeepestJson, or not JSON: discarded, or,
	// with bThrow, nlohmann's parse_error, which says where.
	nlohmann::ordered_json ReadOutsideJson(std::string_view Text, bool bThrow = false);
} // namespace Strata::Core
