// Finding the element of a view that a change names: by XPath or by writing the element itself, and no more work than one
// view may cost.
#pragma once

#include <pugixml.hpp>

namespace Strata::Core
{

	// What applying the changes to one view may cost in all (when it is saved, and for get_view).
	// Looking for the element a change names goes through the view once: its elements and the
	// characters of their attributes and text. An XPath goes through it again for itself and
	// each of its conditions, each time it or the path before a step is run, and a condition
	// that reads children may copy each element's whole text (FXmlShape::DeepText). Each
	// expression is bounded (FXPathCheck, CheckReach), but many of them were not: 999 changes,
	// each within every bound, held one request for minutes on a deep view with long text.
	// An element costs as much as NodeCost characters (a condition tested on each element, against
	// text copied). Measured in Release: the most it lets one save cost is about 1.7 s, get_view 0.9 s.
	class FViewWork
	{
	public:
		// Refuses the view once its changes have cost more than one may.
		void CountWork(size_t Cost);
		// Counts one copy of an element: all its nodes and characters, as looking for its place counts them.
		void CountCopy(const pugi::xml_node& Node);

	private:
		size_t Spent = 0;
	};

	// The element of the view that a change names: by XPath, or by writing the
	// element itself (<field name="email" position="after">: the first <field>
	// whose name is "email").
	pugi::xml_node FindElement(const pugi::xml_document& Document, const pugi::xml_node& Spec, FViewWork& Work);

} // namespace Strata::Core
