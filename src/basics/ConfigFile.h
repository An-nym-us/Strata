// A settings file written as Odoo's odoo.conf is: an [options] section with a `name = value` on each line.
#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace Strata::Core
{

	struct FConfigEntry
	{
		std::string Name, Value; // the name in small letters
		int Line = 0;            // counted from 1, to say where something is wrong
	};

	// The entries of the [options] section, in their order; what stands in other sections is left out. A line that starts with
	// # or ; is a comment, and a list may go on in an indented line after a comma. Throws, with the line's number, when a line
	// is none of these or gives a name a second time.
	std::vector<FConfigEntry> ReadConfigText(std::string_view Text);

	// The text of a settings file with one setting changed: its line is replaced where it has one, and else written below
	// [options]. All else stays as whoever wrote the file left it.
	std::string WithConfigValue(std::string_view Text, const std::string& Name, const std::string& Value);

} // namespace Strata::Core
