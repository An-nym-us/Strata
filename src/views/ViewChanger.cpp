// Changing a view's XML (ViewChanger.h): what a change holds is put inside, before, after or in place of the element it
// names, or changes its attributes; in a replace, "$0" stands for a copy of the element replaced.
#include "views/ViewChanger.h"
#include "views/XmlShape.h"

#include <Strata/Sdk.h>

#include <algorithm>
#include <cctype>

namespace Strata::Core
{
	namespace
	{
		// An element as it was written, for a message: <xpath expr="//group" position="inside">.
		std::string Describe(const pugi::xml_node& Node)
		{
			std::string Out = std::string("<") + Node.name();
			for (const pugi::xml_attribute& Attribute : Node.attributes())
			{
				Out += std::string(" ") + Attribute.name() + "=\"" + Attribute.value() + "\"";
			}
			return Out + ">";
		}

		// A name an element or attribute may have, kept to plain letters: a letter, _ or : first,
		// then those, digits, - and . (XML allows more; no view needs them).
		bool IsXmlName(std::string_view Name)
		{
			const auto Starts = [](char Character)
			{ return std::isalpha(static_cast<unsigned char>(Character)) || Character == '_' || Character == ':'; };
			return !Name.empty() && Starts(Name[0]) && std::all_of(Name.begin() + 1, Name.end(), [&](char Character)
			{ return Starts(Character) || std::isdigit(static_cast<unsigned char>(Character)) || Character == '-' || Character == '.'; });
		}

		// The words of a list like class="a b", parted by `Separator`, without the spaces around them.
		// An empty separator parts nothing (Odoo's Python refuses it too), and would never move on.
		std::vector<std::string> WordsOfList(std::string_view Text, std::string_view Separator)
		{
			if (Separator.empty())
			{
				throw FError("<attribute separator=\"\"> is empty; leave it out for ',' or write the one the words are parted by");
			}
			std::vector<std::string> Out;
			for (size_t At = 0; At <= Text.size();)
			{
				const size_t End = std::min(Text.find(Separator, At), Text.size());
				std::string_view One = Text.substr(At, End - At);
				while (!One.empty() && One.front() == ' ')
				{
					One.remove_prefix(1);
				}
				while (!One.empty() && One.back() == ' ')
				{
					One.remove_suffix(1);
				}
				if (!One.empty())
				{
					Out.emplace_back(One);
				}
				At = End + Separator.size();
			}
			return Out;
		}

		// A list of words, like class="a b", after a change that takes some out and puts some in.
		std::string ChangedList(const pugi::xml_attribute& Had, const pugi::xml_node& Change)
		{
			const std::string Separator = Change.attribute("separator").as_string(",");
			std::vector<std::string> Items = WordsOfList(Had.value(), Separator);
			for (const std::string& Gone : WordsOfList(Change.attribute("remove").value(), Separator))
			{
				Items.erase(std::remove(Items.begin(), Items.end(), Gone), Items.end());
			}
			for (const std::string& Added : WordsOfList(Change.attribute("add").value(), Separator))
			{
				if (std::find(Items.begin(), Items.end(), Added) == Items.end())
				{
					Items.push_back(Added);
				}
			}
			std::string Value;
			for (const std::string& Item : Items)
			{
				Value += (Value.empty() ? "" : Separator) + Item;
			}
			return Value;
		}

		// <attribute name="class" add="wide"/>: one attribute of an element set, changed or, where nothing is left of it, taken out.
		void ChangeAttribute(pugi::xml_node Target, const pugi::xml_node& Change)
		{
			const char* Name = Change.attribute("name").value();
			if (!IsXmlName(Name))
			{ // written as it is given, a name like 'x="1" readonly' would add attributes of its own to what a client is sent
				throw FError("<attribute name=\"" + std::string(Name) + "\"> is not a name an attribute can have");
			}
			pugi::xml_attribute Had = Target.attribute(Name);
			const std::string Value = Change.attribute("add") || Change.attribute("remove") ? ChangedList(Had, Change) : Change.text().get();
			if (Value.empty())
			{
				Target.remove_attribute(Name);
			}
			else
			{
				(Had ? Had : Target.append_attribute(Name)).set_value(Value.c_str());
			}
		}

		// The elements under a change whose whole text is "$0": each gets a copy of the element being replaced there.
		struct FReplacedCopies : pugi::xml_tree_walker
		{
			std::vector<pugi::xml_node> Found;

			bool for_each(pugi::xml_node& Node) override
			{
				if (Node.type() == pugi::node_element && std::string_view(Node.text().get()) == "$0")
				{
					Found.push_back(Node);
				}
				return true;
			}
		};

	} // namespace

	// In position="replace", an element whose text is exactly "$0" gets a deep copy of the element being replaced
	// where that text was: how a change wraps what it replaces. A copy is counted against what the changes may cost,
	// and the change is checked after each one, so that many "$0", or a chain of views that each double an element,
	// runs into the limits instead of taking memory without end.
	// review: is a copy rightly charged its nodes and characters before it is made, and the rest of the shape once after?
	// MostViewWork alone would let the change grow to tens of millions of nodes before it stopped,
	// while the view placed from it would be refused only after all of it was copied. It is the change that is
	// measured, before its copies are placed, so replacing the root with a wrapper is not counted twice.
	void FViewChanger::CopyReplaced(const pugi::xml_node& Target, const pugi::xml_node& Spec)
	{
		pugi::xml_node Change = Spec;
		FReplacedCopies Copies;
		Change.traverse(Copies);
		pugi::xml_node Whole = Spec;
		while (Whole.parent() && Whole.parent().type() != pugi::node_document)
		{
			Whole = Whole.parent();
		}
		// Nodes and characters only add up, so they are counted before each copy; how deep and how wide it went, and what
		// reading every element's text copies, are measured once, after the copies. Measuring all of it after each copy took
		// a time that grew with the square of the copies.
		// untested: the counting before each copy changes only how soon a change too big is stopped, not whether; a test of
		// how soon would fail on a busy computer. What is refused is seen by the check after the copies.
		const FXmlShape Copied = XmlShape(Target);
		FXmlShape Growing = XmlShape(Whole);
		// untested: as above
		Growing.DeepText = 0;
		const char* const What = "the changes, with their copies, are";
		for (pugi::xml_node Node : Copies.Found)
		{
			Work.CountCopy(Target);
			// untested: as above
			Growing.Nodes += Copied.Nodes;
			// untested: as above
			Growing.Characters += Copied.Characters;
			// untested: as above
			if (const std::string Problem = ShapeProblem(Growing, What); !Problem.empty())
			{
				// untested: as above
				throw FError(Problem);
			}
			Node.text().set("");
			Node.append_copy(Target);
		}
		if (const std::string Problem = ShapeProblem(XmlShape(Whole), What); !Problem.empty())
		{
			throw FError(Problem);
		}
	}

	// Puts what a change holds at a place in the view. A child written
	// <xpath expr="..." position="move"/> is not copied: the element it names
	// is taken from where it is and put there.
	void FViewChanger::Place(pugi::xml_node Target, const pugi::xml_node& Spec, EWhere Where)
	{
		pugi::xml_node Last = Target;
		for (const pugi::xml_node& Child : Spec.children())
		{
			pugi::xml_node Moved;
			if (Child.type() == pugi::node_element && std::string_view(Child.attribute("position").value()) == "move")
			{
				Moved = FindElement(Document, Child, Work);
				if (!Moved)
				{
					throw FError("the element to move, " + Describe(Child) + ", was not found");
				}
			}
			if (Where == EWhere::Inside)
			{
				Moved ? Target.append_move(Moved) : Target.append_copy(Child);
			}
			else if (Where == EWhere::Before)
			{
				Moved ? Target.parent().insert_move_before(Moved, Target) : Target.parent().insert_copy_before(Child, Target);
			}
			else
			{
				Last = Moved ? Last.parent().insert_move_after(Moved, Last) : Last.parent().insert_copy_after(Child, Last);
			}
		}
	}

	void FViewChanger::ApplySpec(const pugi::xml_node& Spec)
	{
		pugi::xml_node Target = FindElement(Document, Spec, Work);
		if (!Target)
		{
			throw FError("the element " + Describe(Spec) + " was not found in the view it changes");
		}
		const std::string_view Position = Spec.attribute("position").as_string("inside");
		if (Position == "inside")
		{
			Place(Target, Spec, EWhere::Inside);
		}
		else if (Position == "after")
		{
			Place(Target, Spec, EWhere::After);
		}
		else if (Position == "before")
		{
			Place(Target, Spec, EWhere::Before);
		}
		else if (Position == "replace")
		{
			CopyReplaced(Target, Spec);
			Place(Target, Spec, EWhere::Before);
			Target.parent().remove_child(Target);
		}
		else if (Position == "attributes")
		{
			for (const pugi::xml_node& Change : Spec.children("attribute"))
			{
				ChangeAttribute(Target, Change);
			}
		}
		else
		{
			throw FError("position=\"" + std::string(Position) + "\" is not known; it can be inside, after, before, replace or attributes");
		}
	}

} // namespace Strata::Core
