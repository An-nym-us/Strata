// Putting a view together with the views that inherit from it (InheritedViews.h), within the bounds one view has.
#include "views/InheritedViews.h"
#include "views/ViewChanger.h"
#include "views/XmlShape.h"

#include <cctype>

namespace Strata::Core
{
	namespace
	{
		// A view as it is written, and again with each change made to it (`What` says which), stays inside the bounds
		// XmlShape gives.
		void CheckShape(const FRecordset& View, const pugi::xml_node& Node, const std::string& What)
		{
			const FXmlShape Shape = XmlShape(Node);
			if (!Shape.Repeated.empty())
			{
				ViewFail(View, "its XML is not well-formed: " + Shape.Repeated);
			}
			const std::string Problem = ShapeProblem(Shape, What);
			if (!Problem.empty())
			{
				ViewFail(View, Problem);
			}
		}

		void Parse(const FRecordset& View, pugi::xml_document& Document)
		{
			const std::string Xml(View.Get("arch_db").AsStr());
			// fuzzed: ViewInherit
			const pugi::xml_parse_result Parsed = Document.load_buffer(Xml.data(), Xml.size());
			if (!Parsed)
			{
				ViewFail(View, std::string("its XML is not well-formed: ") + Parsed.description());
			}
			if (!Document.document_element())
			{
				ViewFail(View, "it has no XML");
			}
			CheckShape(View, Document, "its elements are");
		}

		// One view being put together out of those that have a part in it. `Depth` counts the steps from view to view, which
		// end only where nobody made a circle.
		class FCombining
		{
		public:
			FCombining(const Strata::FEnv& InEnv, pugi::xml_document& InDocument)
				: Env(InEnv), Document(InDocument), Changer(InDocument)
			{
			}

			// The whole of a view that stands on its own.
			void Combine(const FRecordset& Primary, int Depth)
			{
				const FRecordset Parent = Primary.Related("inherit_id");
				if (Parent.IsEmpty())
				{
					Parse(Primary, Document);
				}
				else
				{ // a view of its own made out of another: that one in full, then this one's changes
					RefuseCircle(Primary, Depth);
					Combine(RootOf(Parent), Depth + 1);
					ApplySpecs(Primary);
				}
				ApplyViewsThatChange(Primary, Depth);
			}

		private:
			const Strata::FEnv& Env;
			pugi::xml_document& Document;
			FViewChanger Changer;

			static void RefuseCircle(const FRecordset& View, int Depth)
			{
				if (Depth > 50)
				{
					ViewFail(View, "views inherit from each other in a circle");
				}
			}

			// Applies the changes one inheriting view holds.
			void ApplySpecs(const FRecordset& View)
			{
				pugi::xml_document Specs;
				Parse(View, Specs);
				const pugi::xml_node Root = Specs.document_element();
				try
				{
					if (std::string_view(Root.name()) != "data")
					{
						Changer.ApplySpec(Root);
					}
					else
					{
						for (const pugi::xml_node& Spec : Root.children())
						{
							if (Spec.type() == pugi::node_element)
							{
								Changer.ApplySpec(Spec);
							}
						}
					}
				}
				catch (const FError& Problem)
				{
					ViewFail(View, Problem.what());
				}
				CheckShape(View, Document, "with its changes, the elements of the view it changes are");
			}

			// The views that change `View`, lowest priority number first, each followed by those that change it.
			void ApplyViewsThatChange(const FRecordset& View, int Depth)
			{
				RefuseCircle(View, Depth);
				const FRecordset Children = Base::Search(Env["ir.ui.view"], FDomain{{"inherit_id", ST_EQ, FValue::Ref(View.Id())}, {"active", ST_EQ, true}}.OrderBy("priority, id") /* not with active_test=false either (S24) */);
				for (uint32_t Index = 0; Index < Children.Num(); ++Index)
				{
					const FRecordset Child = Children[Index];
					if (IsExtension(Child) && !Child.Get("arch_db").IsNull() && !Child.Get("arch_db").AsStr().empty())
					{
						ApplySpecs(Child);
						ApplyViewsThatChange(Child, Depth + 1);
					}
				}
			}
		};

	} // namespace

	void ViewFail(const FRecordset& View, const std::string& Why)
	{
		throw FError("view '" + std::string(View.Get("name").AsStr()) + "': " + Why);
	}

	bool IsExtension(const FRecordset& View)
	{
		const FValue Mode = View.Get("mode");
		return Mode.IsNull() || Mode.AsStr().empty() ? !View.Get("inherit_id").IsNull() : Mode.AsStr() == "extension";
	}

	FRecordset RootOf(FRecordset View)
	{
		for (int Depth = 0; IsExtension(View); ++Depth)
		{
			const FRecordset Parent = View.Related("inherit_id");
			if (Parent.IsEmpty() || Depth > 50)
			{
				ViewFail(View, Parent.IsEmpty() ? "it is an extension, but of no view" : "views inherit from each other in a circle");
			}
			View = Parent;
		}
		return View;
	}

	void CombineView(const Strata::FEnv& Env, const FRecordset& Primary, pugi::xml_document& Document)
	{
		FCombining(Env, Document).Combine(Primary, 0);
	}

	namespace
	{

		// Whether an XPath picks an element by its place: "[2]".
		bool HasPlace(std::string_view At)
		{
			for (size_t Open = At.find('['); Open != std::string_view::npos; Open = At.find('[', Open + 1))
			{
				size_t End = Open + 1;
				while (End < At.size() && std::isdigit(static_cast<unsigned char>(At[End])))
				{
					++End;
				}
				if (End > Open + 1 && End < At.size() && At[End] == ']')
				{
					return true;
				}
			}
			return false;
		}

		// A change written as the element itself names it by every attribute but its position (FindElement).
		FChangeAnchor AnchorOf(const pugi::xml_node& Change)
		{
			FChangeAnchor Anchor;
			Anchor.At = Change.attribute("expr").value();
			if (std::string_view(Change.name()) != "xpath")
			{
				Anchor.At = std::string("//") + Change.name();
				for (const pugi::xml_attribute& Attribute : Change.attributes())
				{
					if (std::string_view(Attribute.name()) != "position" && std::string_view(Attribute.name()) != "version")
					{
						Anchor.At += "[@" + std::string(Attribute.name()) + "='" + Attribute.value() + "']";
					}
				}
			}
			Anchor.Position = Change.attribute("position") ? Change.attribute("position").value() : "inside";
			Anchor.bNamed = (Anchor.At.find("[@name=") != std::string::npos || Anchor.At.find("[@id=") != std::string::npos) && !HasPlace(Anchor.At);
			return Anchor;
		}

	} // namespace

	std::vector<FChangeAnchor> ChangeAnchors(std::string_view Arch)
	{
		pugi::xml_document Document;
		std::vector<FChangeAnchor> Anchors;
		// not fuzzed: a view as it was stored, which was read and checked (fuzzed) when it was saved
		if (!Document.load_buffer(Arch.data(), Arch.size()))
		{
			return Anchors; // untested: a view is checked when it is saved, and none is stored unreadable
		}
		const pugi::xml_node Root = Document.document_element();
		if (std::string_view(Root.name()) != "data")
		{
			Anchors.push_back(AnchorOf(Root));
			return Anchors;
		}
		for (const pugi::xml_node& Change : Root.children())
		{
			if (Change.type() == pugi::node_element)
			{
				Anchors.push_back(AnchorOf(Change));
			}
		}
		return Anchors;
	}

} // namespace Strata::Core
