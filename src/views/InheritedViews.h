// Views that inherit from each other: which one stands on its own, and the whole of it with every change made to it.
#pragma once

#include <Strata/BaseModels.h>

#include <string>
#include <string_view>
#include <vector>

namespace pugi
{
	class xml_document;
}

namespace Strata::Core
{

	// What one change of a view is anchored on, as an XPath. An element found by its name or id stays the same when the view
	// changes around it ("named"); one found by its place ("//group[2]") or by other attributes may be another element once
	// some app adds one before it.
	struct FChangeAnchor
	{
		std::string At;
		std::string Position;
		bool bNamed = false;
	};
	// The changes a view that changes another makes: its root, or each element of a <data>. None when it cannot be read.
	std::vector<FChangeAnchor> ChangeAnchors(std::string_view Arch);

	// Refuses a view by its name.
	[[noreturn]] void ViewFail(const FRecordset& View, const std::string& Why);
	// Whether a view is nothing but changes to another.
	bool IsExtension(const FRecordset& View);
	// The view that stands on its own which this one (through others, maybe) changes.
	FRecordset RootOf(FRecordset View);
	// Puts the whole of a view that stands on its own into `Document`: as it is written, or made out of another, and then
	// the changes of every view that inherits from it, lowest priority number first.
	void CombineView(const Strata::FEnv& Env, const FRecordset& Primary, pugi::xml_document& Document);

} // namespace Strata::Core
