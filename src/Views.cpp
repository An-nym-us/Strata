// Strata: views. A screen is XML kept in ir.ui.view, and any app can change
// any other app's screen with a view that inherits from it. What a client gets
// is the view with every such change applied, as in Odoo.
#include "Core.h"
#include "PythonText.h"

#include <Strata/BaseModels.h>
#include <pugixml.hpp>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <functional>
#include <sstream>

namespace Strata::Core
{
	namespace
	{
		// Checks a view when it is saved: well-formed, its changes find their place, its fields exist.
		TMethod<void()> CheckXml{"_check_xml"};

		// The attributes of a view that hold texts people read.
		constexpr const char* ShownTexts[] = {"string", "title", "placeholder", "help", "confirm"};

		// The words a view has between its tags (<a type="open">Settings</a>), without the space
		// around them; none where the node is an element or only lays the file out.
		std::string_view WordsOf(const pugi::xml_node& Node)
		{
			return Node.type() == pugi::node_pcdata ? Trimmed(Node.value()) : std::string_view();
		}

		std::string Print(const pugi::xml_node& Node)
		{
			std::ostringstream Out;
			Node.print(Out, "", pugi::format_raw);
			return Out.str();
		}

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

		[[noreturn]] void ViewFail(const FRecordset& View, const std::string& Why)
		{
			throw FError("view '" + std::string(View.Get("name").AsStr()) + "': " + Why);
		}

		// A view as it is written, and again with each change made to it (`What` says which), stays
		// inside the bounds XmlShape gives.
		void CheckShape(const FRecordset& View, const pugi::xml_document& Document, const std::string& What)
		{
			const FXmlShape Shape = XmlShape(Document);
			if (!Shape.Repeated.empty())
			{
				ViewFail(View, "its XML is not well-formed: " + Shape.Repeated);
			}
			if (Shape.Depth > DeepestXml)
			{
				ViewFail(View, What + " nested more than " + std::to_string(DeepestXml) + " deep");
			}
			if (Shape.Nodes > LargestView || Shape.Widest > WidestView || Shape.Characters > LongestView)
			{
				ViewFail(View, What + " more than " + std::to_string(LargestView) + " nodes, more than " + std::to_string(WidestView) + " children or attributes of one, or more than " + std::to_string(LongestView) + " characters");
			}
		}

		void Parse(const FRecordset& View, pugi::xml_document& Document)
		{
			const std::string Xml(View.Get("arch_db").AsStr());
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

		bool IsExtension(const FRecordset& View)
		{
			const FValue Mode = View.Get("mode");
			return Mode.IsNull() || Mode.AsStr().empty() ? !View.Get("inherit_id").IsNull() : Mode.AsStr() == "extension";
		}

		// The view that stands on its own which this one (through others, maybe) changes.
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

		// A name an element or attribute may have, kept to plain letters: a letter, _ or : first,
		// then those, digits, - and . (XML allows more; no view needs them).
		bool IsXmlName(std::string_view Name)
		{
			const auto Starts = [](char Character)
			{ return std::isalpha(static_cast<unsigned char>(Character)) || Character == '_' || Character == ':'; };
			return !Name.empty() && Starts(Name[0]) && std::all_of(Name.begin() + 1, Name.end(), [&](char Character)
			{ return Starts(Character) || std::isdigit(static_cast<unsigned char>(Character)) || Character == '-' || Character == '.'; });
		}

		// Odoo's hasclass('a') is not XPath; this is what it stands for.
		std::string PlainXPath(std::string Expression)
		{
			for (size_t At = Expression.find("hasclass("); At != std::string::npos; At = Expression.find("hasclass(", At + 1))
			{
				const size_t Open = Expression.find_first_of("'\"", At), Close = Open == std::string::npos ? Open : Expression.find(Expression[Open], Open + 1);
				const size_t End = Close == std::string::npos ? Close : Expression.find(')', Close);
				if (End == std::string::npos)
				{
					break;
				}
				const std::string Class = Expression.substr(Open + 1, Close - Open - 1);
				Expression.replace(At, End - At + 1, "contains(concat(' ', normalize-space(@class), ' '), ' " + Class + " ')");
			}
			return Expression;
		}

		// pugixml runs any XPath it is given, and some cost the square or the cube of a view's size
		// (//*[count(//*[count(//*) > 0]) > 0] kept a server thread for minutes on 3,000 elements).
		// A change may write what costs about the view's size (LargestView, WidestView) per step:
		// - paths, . and .. only outside conditions in [ ]: there, text is read from attributes,
		//   text() and children, not from whole elements;
		// - conditions at most two deep and 8 in all, each reading children once (two sets of
		//   children compared cost the product of their sizes); // at most 3 times;
		// - siblings or ancestors once, and parent::, ancestor:: and the siblings, which reach one
		//   element from many (and pugixml checks the conditions once for each), with conditions
		//   on attributes alone;
		// - not following::, preceding:: (all that comes before or after) nor descendant::.
		// What an XPath expression CheckXPath takes reads: how many conditions in [ ] it has, and
		// whether one reads children, whose whole text it may compare ([field='x']).
		struct FXPathReads
		{
			int Conditions = 0;
			bool bText = false;
		};
		FXPathReads CheckXPath(std::string_view Expression)
		{
			const auto Refuse = [&](const std::string& Why)
			{ throw FError(std::string("'") + std::string(Expression) + "' is an XPath expression this host does not run: " + Why); };
			if (Expression.size() > 500)
			{
				Refuse("it is longer than 500 characters");
			}
			const auto Skip = [&](size_t From)
			{ return std::min(Expression.size(), Expression.find_first_not_of(" \t\r\n", From)); };
			int Conditions = 0, AllConditions = 0, Down = 0, Far = 0;
			bool bManyReach = false;      // the last step reaches an element from many
			bool bOnlyAttributes = false; // in a condition on such a step
			bool bAttribute = false;      // the name that comes next is an attribute's
			int Reads[3] = {};            // the children each open condition reads
			bool bText = false;
			const auto ReadsChildren = [&] { // two in one condition could be compared with each other: every pair, on every element
				bText = true;
				if (bOnlyAttributes)
				{
					Refuse("a condition on parent::, ancestor:: or the siblings reads attributes only");
				}
				if (++Reads[Conditions] > 1)
				{
					Refuse("a condition in [ ] reads children once (field[@name='x'], text()='x')");
				}
			};
			for (size_t At = 0; At < Expression.size(); ++At)
			{
				const char Character = Expression[At];
				if (Character == '\'' || Character == '"')
				{ // a text in quotes is only text
					const size_t End = Expression.find(Character, At + 1);
					At = End == std::string_view::npos ? Expression.size() : End;
				}
				else if (Character == '[')
				{
					if (++Conditions > 2 || ++AllConditions > 8)
					{
						Refuse("its conditions in [ ] go more than two deep, or are more than 8");
					}
					bOnlyAttributes = bOnlyAttributes || bManyReach;
					Reads[Conditions] = 0;
				}
				else if (Character == ']')
				{
					Conditions = std::max(0, Conditions - 1);
					bOnlyAttributes = bOnlyAttributes && Conditions > 0;
				}
				else if (Character == '/' && Conditions > 0)
				{
					Refuse("a condition in [ ] holds a path; write it with [ ] (//page[field[@name='x']])");
				}
				else if (Character == '/' || Character == '|' || Character == '(' || Character == ')')
				{
					bManyReach = false;
					if (Character == '/' && At + 1 < Expression.size() && Expression[At + 1] == '/' && ++Down > 3)
					{
						Refuse("it goes down (//) more than 3 times");
					}
				}
				else if (Character == '.' && Conditions > 0 && !(At > 0 && std::isdigit(static_cast<unsigned char>(Expression[At - 1]))) && !(At + 1 < Expression.size() && std::isdigit(static_cast<unsigned char>(Expression[At + 1]))))
				{ // . and .. stand for all the text of an element, which every element of the view would copy
					Refuse("a condition in [ ] holds . or ..; name what to compare (@name, text())");
				}
				else if (Character == '@')
				{
					bAttribute = true;
				}
				else if (Character == '*')
				{
					if (Conditions > 0 && !bAttribute)
					{
						ReadsChildren();
					}
					bAttribute = false;
				}
				else if (std::isalpha(static_cast<unsigned char>(Character)) || Character == '_')
				{
					size_t End = At;
					while (End < Expression.size() && (std::isalnum(static_cast<unsigned char>(Expression[End])) || Expression[End] == '_' || Expression[End] == '-' || Expression[End] == '.'))
					{
						++End;
					}
					const std::string_view Name = Expression.substr(At, End - At);
					const size_t Next = Skip(End);
					if (Next + 1 < Expression.size() && Expression[Next] == ':' && Expression[Next + 1] == ':')
					{ // an axis
						const bool bFar = Name == "following-sibling" || Name == "preceding-sibling" || Name == "ancestor";
						if (!(Name == "child" || Name == "attribute" || ((bFar || Name == "self" || Name == "parent") && Conditions == 0)))
						{
							Refuse("the axis '" + std::string(Name) + "::' is not taken" + (Conditions > 0 ? " inside a condition in [ ]" : ""));
						}
						if (bFar && ++Far > 1)
						{
							Refuse("it takes siblings or ancestors more than once");
						}
						bManyReach = bFar || Name == "parent";
						bAttribute = Name == "attribute";
						End = Next + 2;
					}
					else if (Next < Expression.size() && Expression[Next] == '(')
					{ // a function, or a test like text()
						const bool bEmpty = Skip(Next + 1) < Expression.size() && Expression[Skip(Next + 1)] == ')';
						const bool bReadsElement = Name == "text" || Name == "node" || Name == "comment";
						if (bEmpty && !bReadsElement && Name != "last" && Name != "position" && Name != "true" && Name != "false")
						{ // string(), string-length() and the like read the same text as .
							Refuse(std::string(Name) + "() is not taken without what it works on");
						}
						if (Conditions > 0 && bReadsElement)
						{
							ReadsChildren();
						}
					}
					else if (Conditions > 0 && !bAttribute && Name != "and" && Name != "or" && Name != "div" && Name != "mod")
					{
						ReadsChildren();
					}
					else
					{
						bAttribute = false;
					}
					At = End - 1;
				}
			}
			return {AllConditions, bText};
		}

		// What applying the changes to one view may cost in all (when it is saved, and for get_view).
		// Looking for the element a change names goes through the view once: its elements and the
		// characters of their attributes and text. An XPath goes through it again for itself and
		// each of its conditions, each time it or the path before a step is run, and a condition
		// that reads children may copy each element's whole text (FXmlShape::DeepText). Each
		// expression is bounded (CheckXPath, CheckReach), but many of them were not: 999 changes,
		// each within every bound, held one request for minutes on a deep view with long text.
		// An element costs as much as NodeCost characters (a condition tested on each element, against
		// text copied). Measured in Release: the most it lets one save cost is about 1.7 s, get_view 0.9 s.
		constexpr size_t NodeCost = 32;
		constexpr size_t MostViewWork = 1000000000;
		struct FViewWork
		{
			size_t Spent = 0;
			void CountWork(size_t Cost)
			{
				Spent += Cost;
				if (Spent > MostViewWork)
				{
					throw FError("the changes made to the view, with those of every view that changes it, go through more than " + std::to_string(MostViewWork) +
					             " elements' and characters' worth of it; write fewer changes, or ones with fewer conditions");
				}
			}
		};

		// What a step costs is its starting elements times what each reaches, and those can be the
		// whole view (//*/following-sibling::* goes through every element's siblings). So before a
		// step that goes down (//) or reaches an element from many (parent::, ancestor::, siblings),
		// the path so far is run, and it may have reached at most FewStarts elements. A path Odoo's
		// views write starts from one named element (//field[@name='x']//...), so it does.
		constexpr size_t FewStarts = 8;
		// `Work` is charged `Cost` for each path it runs.
		void CheckReach(const pugi::xml_document& Document, std::string_view Expression, FViewWork& Work, size_t Cost)
		{
			int Depth = 0;
			size_t Branch = 0; // where the path that a | began starts
			for (size_t At = 0; At < Expression.size(); ++At)
			{
				const char Character = Expression[At];
				if (Character == '\'' || Character == '"')
				{
					const size_t End = Expression.find(Character, At + 1);
					At = End == std::string_view::npos ? Expression.size() : End;
					continue;
				}
				Depth += Character == '[' || Character == '(' ? 1 : Character == ']' || Character == ')' ? -1
				                                                                                         : 0;
				if (Depth != 0 || (Character != '/' && Character != '|'))
				{
					continue;
				}
				if (Character == '|' || std::string_view(Expression.substr(Branch, At - Branch)).find_first_not_of(" \t\r\n") == std::string_view::npos)
				{ // a new path, or the / that begins one
					Branch = Character == '|' ? At + 1 : Branch;
					At += Character == '/' && At + 1 < Expression.size() && Expression[At + 1] == '/' ? 1 : 0;
					continue;
				}
				const bool bDown = At + 1 < Expression.size() && Expression[At + 1] == '/';
				const std::string_view Step = Expression.substr(At + 1 + (bDown ? 1 : 0));
				const auto Starts = [&](std::string_view Axis)
				{ return Step.substr(0, Axis.size()) == Axis; };
				if (bDown || Starts("parent") || Starts("ancestor") || Starts("following-sibling") || Starts("preceding-sibling"))
				{
					const std::string Before(Expression.substr(Branch, At - Branch));
					Work.CountWork(Cost);
					const size_t Reached = Document.select_nodes(PlainXPath(Before).c_str()).size();
					if (Reached > FewStarts)
					{
						throw FError("'" + std::string(Expression) + "' is an XPath expression this host does not run: '" + Before + "' reaches " + std::to_string(Reached) + " elements, and what comes after it would go through what each of them reaches; name the element it starts from (//field[@name='x'])");
					}
				}
				At += bDown ? 1 : 0;
			}
		}

		// The element of the view that a change names: by XPath, or by writing the
		// element itself (<field name="email" position="after">: the first <field>
		// whose name is "email").
		pugi::xml_node FindElement(const pugi::xml_document& Document, const pugi::xml_node& Spec, FViewWork& Work)
		{
			const FXmlShape Shape = XmlShape(Document);
			const size_t Look = NodeCost * static_cast<size_t>(Shape.Nodes) + Shape.Characters;
			Work.CountWork(Look);
			if (std::string_view(Spec.name()) == "xpath")
			{
				const FXPathReads Reads = CheckXPath(Spec.attribute("expr").value());
				const size_t Cost = static_cast<size_t>(1 + Reads.Conditions) * (Look + (Reads.bText ? Shape.DeepText : 0));
				try
				{
					CheckReach(Document, Spec.attribute("expr").value(), Work, Cost);
					Work.CountWork(Cost);
					return Document.select_node(PlainXPath(Spec.attribute("expr").value()).c_str()).node();
				}
				catch (const pugi::xpath_exception& Problem)
				{
					throw FError(std::string("'") + Spec.attribute("expr").value() + "' is not an XPath expression: " + Problem.what());
				}
			}
			struct FFinder : pugi::xml_tree_walker
			{
				const pugi::xml_node* Spec = nullptr;
				pugi::xml_node Found;
				bool for_each(pugi::xml_node& Node) override
				{
					if (Node.type() != pugi::node_element || std::string_view(Node.name()) != Spec->name())
					{
						return true;
					}
					for (const pugi::xml_attribute& Wanted : Spec->attributes())
					{
						const std::string_view Name = Wanted.name();
						if (Name != "position" && Name != "version" && std::string_view(Node.attribute(Wanted.name()).value()) != Wanted.value())
						{
							return true;
						}
					}
					Found = Node;
					return false;
				}
			} Finder;
			Finder.Spec = &Spec;
			pugi::xml_node(Document).traverse(Finder);
			return Finder.Found;
		}

		enum class EWhere
		{
			Inside,
			Before,
			After
		};

		// Puts what a change holds at a place in the view. A child written
		// <xpath expr="..." position="move"/> is not copied: the element it names
		// is taken from where it is and put there.
		void Place(pugi::xml_document& Document, pugi::xml_node Target, const pugi::xml_node& Spec, EWhere Where, FViewWork& Work)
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

		void ApplySpec(pugi::xml_document& Document, const pugi::xml_node& Spec, FViewWork& Work)
		{
			pugi::xml_node Target = FindElement(Document, Spec, Work);
			if (!Target)
			{
				throw FError("the element " + Describe(Spec) + " was not found in the view it changes");
			}
			const std::string_view Position = Spec.attribute("position").as_string("inside");
			if (Position == "inside")
			{
				Place(Document, Target, Spec, EWhere::Inside, Work);
			}
			else if (Position == "after")
			{
				Place(Document, Target, Spec, EWhere::After, Work);
			}
			else if (Position == "before")
			{
				Place(Document, Target, Spec, EWhere::Before, Work);
			}
			else if (Position == "replace")
			{
				Place(Document, Target, Spec, EWhere::Before, Work);
				Target.parent().remove_child(Target);
			}
			else if (Position == "attributes")
			{
				for (const pugi::xml_node& Change : Spec.children("attribute"))
				{
					const char* Name = Change.attribute("name").value();
					if (!IsXmlName(Name))
					{ // written as it is given, a name like 'x="1" readonly' would add attributes of its own to what a client is sent
						throw FError("<attribute name=\"" + std::string(Name) + "\"> is not a name an attribute can have");
					}
					std::string Value = Change.text().get();
					pugi::xml_attribute Had = Target.attribute(Name);
					if (Change.attribute("add") || Change.attribute("remove"))
					{ // a list of words, like class="a b": some go, some come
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
						Value.clear();
						for (const std::string& Item : Items)
						{
							Value += (Value.empty() ? "" : Separator) + Item;
						}
					}
					if (Value.empty())
					{
						Target.remove_attribute(Name);
					}
					else
					{
						(Had ? Had : Target.append_attribute(Name)).set_value(Value.c_str());
					}
				}
			}
			else
			{
				throw FError("position=\"" + std::string(Position) + "\" is not known; it can be inside, after, before, replace or attributes");
			}
		}

		// Applies the changes one inheriting view holds.
		void ApplySpecs(pugi::xml_document& Document, const FRecordset& View, FViewWork& Work)
		{
			pugi::xml_document Specs;
			Parse(View, Specs);
			const pugi::xml_node Root = Specs.document_element();
			try
			{
				if (std::string_view(Root.name()) != "data")
				{
					ApplySpec(Document, Root, Work);
				}
				else
				{
					for (const pugi::xml_node& Spec : Root.children())
					{
						if (Spec.type() == pugi::node_element)
						{
							ApplySpec(Document, Spec, Work);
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
		void ViewsThatChange(const Strata::FEnv& Env, const FRecordset& View, pugi::xml_document& Document, int Depth, FViewWork& Work)
		{
			if (Depth > 50)
			{
				ViewFail(View, "views inherit from each other in a circle");
			}
			const FRecordset Children = Base::Search(Env["ir.ui.view"], FDomain{{"inherit_id", ST_EQ, FValue::Ref(View.Id())}}.OrderBy("priority, id"));
			for (uint32_t Index = 0; Index < Children.Num(); ++Index)
			{
				const FRecordset Child = Children[Index];
				if (IsExtension(Child) && !Child.Get("arch_db").IsNull() && !Child.Get("arch_db").AsStr().empty())
				{
					ApplySpecs(Document, Child, Work);
					ViewsThatChange(Env, Child, Document, Depth + 1, Work);
				}
			}
		}

		// The whole of a view that stands on its own; `Work` is what the changes made to it cost so far.
		void CombineView(const Strata::FEnv& Env, const FRecordset& Primary, pugi::xml_document& Document, int Depth, FViewWork& Work)
		{
			const FRecordset Parent = Primary.Related("inherit_id");
			if (Parent.IsEmpty())
			{
				Parse(Primary, Document);
			}
			else
			{ // a view of its own made out of another: that one in full, then this one's changes
				if (Depth > 50)
				{
					ViewFail(Primary, "views inherit from each other in a circle");
				}
				CombineView(Env, RootOf(Parent), Document, Depth + 1, Work);
				ApplySpecs(Document, Primary, Work);
			}
			ViewsThatChange(Env, Primary, Document, Depth, Work);
		}

		bool IsSubview(std::string_view Tag)
		{
			return Tag == "list" || Tag == "tree" || Tag == "form" || Tag == "kanban" || Tag == "graph" || Tag == "pivot" || Tag == "calendar" || Tag == "gantt" || Tag == "activity" || Tag == "search";
		}

		// Whether a form of this model can have a <chatter/>: it took one of the mail app's mixins.
		bool HasChatter(const FModelClass* Model)
		{
			return Model->Find(FindPermanentName("message_ids")) >= 0 || Model->Find(FindPermanentName("activity_ids")) >= 0;
		}

		// Every <field> names a field of the model; inside a field that lists records, of that other model.
		// A <chatter/> needs a model that has one.
		void CheckFields(const FRecordset& View, const pugi::xml_node& Node, const FModelClass* Model)
		{
			for (const pugi::xml_node& Child : Node.children())
			{
				if (Child.type() != pugi::node_element)
				{
					continue;
				}
				if (std::string_view(Child.name()) != "field")
				{
					if (std::string_view(Child.name()) == "chatter" && !HasChatter(Model))
					{
						ViewFail(View, "model '" + Model->NameText + "' has no chatter: it does not inherit mail.thread or mail.activity.mixin");
					}
					CheckFields(View, Child, Model);
					continue;
				}
				const char* Name = Child.attribute("name").value();
				const int Slot = Model->Find(FindPermanentName(Name)); // looked up, not added: a name nobody has is no field
				if (Slot < 0)
				{
					ViewFail(View, "model '" + Model->NameText + "' has no field '" + Name + "'");
				}
				const FModelClass* Other = Model->Fields[static_cast<size_t>(Slot)].LinkedModel;
				for (const pugi::xml_node& Inner : Child.children())
				{
					if (Other && Inner.type() == pugi::node_element && IsSubview(Inner.name()))
					{
						CheckFields(View, Inner, Other);
					}
				}
			}
		}

		// What a <graph> or <pivot> measures is a number kept in the table, and what it groups by is kept
		// there too: the database does the adding up.
		void CheckTotals(const FRecordset& View, const pugi::xml_node& Root, const FModelClass* Model)
		{
			for (const pugi::xml_node& Child : Root.children("field"))
			{
				const std::string Name = Child.attribute("name").value();
				const std::string_view Use = Child.attribute("type").value(), Part = Child.attribute("interval").value();
				const FField& Field = Model->Fields[static_cast<size_t>(Model->Find(FindPermanentName(Name)))];
				const bool bNumber = Field.Type == ST_F_INT || Field.Type == ST_F_FLOAT || Field.Type == ST_F_MONETARY;
				if (!Use.empty() && Use != "measure" && Use != "row" && Use != "col")
				{
					ViewFail(View, "field '" + Name + "' has type=\"" + std::string(Use) + "\": it is \"measure\", \"row\" or \"col\"");
				}
				if (Use == "measure" && (!bNumber || !Field.Stored()))
				{
					ViewFail(View, "field '" + Name + "' cannot be a measure: only a stored number can be added up");
				}
				if (!Use.empty() && !Field.Stored() && Field.Type != ST_F_MANY2MANY)
				{
					ViewFail(View, "records cannot be grouped by '" + Name + "': it is not stored");
				}
				static const std::set<std::string_view> Known{"hour", "day", "week", "month", "quarter", "year"};
				const bool bDate = Field.Type == ST_F_DATETIME || (Field.Type == ST_F_DATE && Part != "hour");
				if (!Part.empty() && (!bDate || !Known.count(Part)))
				{
					ViewFail(View, "field '" + Name + "' has interval=\"" + std::string(Part) + "\": a date is grouped by day, week, month, quarter or year, a moment by hour as well");
				}
			}
		}

		// Where a <calendar> or <gantt> puts a record in time, what colours it and, in a <gantt>, how far it
		// is and what it waits for: each a field of the model that can say so.
		void CheckTimes(const FRecordset& View, const pugi::xml_node& Root, const FModelClass* Model)
		{
			const auto Named = [&](const char* Attribute, bool bNeeded) -> const FField*
			{
				const char* Name = Root.attribute(Attribute).value();
				if (!*Name && !bNeeded)
				{
					return nullptr;
				}
				const int Slot = Model->Find(FindPermanentName(Name));
				if (Slot < 0)
				{
					ViewFail(View, std::string(Attribute) + "=\"" + Name + "\" names no field of '" + Model->NameText + "'");
				}
				return &Model->Fields[static_cast<size_t>(Slot)];
			};
			const auto Check = [&](const char* Attribute, bool bNeeded, const char* What, auto&& Fits)
			{
				const FField* Field = Named(Attribute, bNeeded);
				if (Field && !Fits(*Field))
				{
					ViewFail(View, std::string(Attribute) + "=\"" + Root.attribute(Attribute).value() + "\" is not " + What);
				}
			};
			const auto Dated = [](const FField& Field)
			{ return Field.Stored() && (Field.Type == ST_F_DATE || Field.Type == ST_F_DATETIME); };
			const auto Number = [](const FField& Field)
			{ return Field.Stored() && (Field.Type == ST_F_INT || Field.Type == ST_F_FLOAT); };
			const bool bGantt = std::string_view(Root.name()) == "gantt";
			Check("date_start", true, "a stored date or moment", Dated);
			Check("date_stop", bGantt, "a stored date or moment", Dated);
			Check("date_delay", false, "a stored number of hours", Number);
			Check("all_day", false, "a stored yes or no", [](const FField& Field)
			{ return Field.Stored() && Field.Type == ST_F_BOOL; });
			Check("color", false, "a whole number, a choice or a link to one record", [](const FField& Field)
			{ return Field.Type == ST_F_INT || Field.Type == ST_F_SELECTION || Field.Type == ST_F_MANY2ONE; });
			Check("progress", false, "a number", [](const FField& Field)
			{ return Field.Type == ST_F_INT || Field.Type == ST_F_FLOAT; });
			const auto Waits = [Model](const FField& Field)
			{ return Field.Type == ST_F_MANY2MANY && Field.LinkedModel == Model; };
			Check("dependency_field", false, "a list of records of the same model", Waits);
			Check("dependency_inverted_field", false, "a list of records of the same model", Waits);
			const FField* First = Named("date_start", true);
			const FField* Last = Named("date_stop", false);
			if (Last && Last->Type != First->Type)
			{
				ViewFail(View, "date_start and date_stop are two days or two moments, not one of each");
			}
			static const std::set<std::string_view> Scales{"year", "quarter", "month", "week", "day", "hour"};
			for (const char* Attribute : {"mode", "default_scale"})
			{
				const std::string_view Scale = Root.attribute(Attribute).value();
				if (!Scale.empty() && !Scales.count(Scale))
				{
					ViewFail(View, std::string(Attribute) + "=\"" + std::string(Scale) + "\" is none of year, quarter, month, week, day and hour");
				}
			}
		}

		FEnv* CoreEnv(const FRecordset& Records)
		{
			return reinterpret_cast<FCache*>(Records.Raw().cache)->Env;
		}

		// Odoo's QWeb, templates whose "t-" attributes are code, is not used here (the owner, 2026-12-12: no
		// layout holds code). A view written with it is refused, and told what to write instead.
		void RefuseTemplateTags(const FRecordset& View, const pugi::xml_node& Top)
		{
			struct FFinder : pugi::xml_tree_walker
			{
				std::string Found;
				bool for_each(pugi::xml_node& Node) override
				{
					const std::string_view Tag = Node.name();
					if (Tag == "t" || Tag == "templates")
					{
						Found = "<" + std::string(Tag) + ">";
					}
					for (const pugi::xml_attribute& Attribute : Node.attributes())
					{
						if (std::string_view(Attribute.name()).starts_with("t-"))
						{
							Found = Attribute.name();
						}
					}
					return Found.empty();
				}
			} Finder;
			pugi::xml_node Node = Top;
			Node.traverse(Finder);
			if (!Finder.Found.empty())
			{
				ViewFail(View, "'" + Finder.Found + "' is QWeb, which Strata does not use: a board's card is written in <card> and its menu in <menu>, and a condition is invisible=\"...\"");
			}
		}

		void CheckViews(TCall<void()>& Self)
		{
			const Strata::FEnv Env = Self.Env();
			for (uint32_t Index = 0; Index < Self.Num(); ++Index)
			{
				const FRecordset View = Self[Index];
				if (View.Get("arch_db").IsNull() || View.Get("arch_db").AsStr().empty())
				{
					continue; // nothing to draw yet
				}
				const FRecordset Root = RootOf(View);
				pugi::xml_document Document;
				FViewWork Work;
				CombineView(Env, Root, Document, 0, Work);
				const std::string ModelName = Root.Get("model").IsNull() ? std::string() : std::string(Root.Get("model").AsStr());
				const std::string Type = Root.Get("type").IsNull() ? std::string() : std::string(Root.Get("type").AsStr());
				const std::string_view Tag = Document.document_element().name();
				if (!Type.empty() && Tag != Type && !(Type == "list" && Tag == "tree"))
				{
					ViewFail(View, "it is a <" + std::string(Tag) + ">, but its type says '" + Type + "'");
				}
				if (ModelName.empty())
				{
					continue;
				}
				RefuseTemplateTags(View, Document.document_element());
				const FModelClass* Model = CoreEnv(Self)->ModelRegistry->Get(FindPermanentName(ModelName));
				if (!Model)
				{
					ViewFail(View, "there is no model '" + ModelName + "' (is the app that has it in \"depends\"?)");
				}
				CheckFields(View, Document.document_element(), Model);
				if (Tag == "graph" || Tag == "pivot")
				{
					CheckTotals(View, Document.document_element(), Model);
				}
				if (Tag == "activity" && Model->Find(FindPermanentName("activity_ids")) < 0)
				{
					ViewFail(View, "model '" + Model->NameText + "' has no activities: it does not inherit mail.activity.mixin");
				}
				if (Tag == "calendar" || Tag == "gantt")
				{
					CheckTimes(View, Document.document_element(), Model);
				}
			}
		}

		// ---- what a client gets ----------------------------------------------------------

		// A model nobody wrote a view for still shows: its fields, plainly.
		std::string DefaultArch(const FModelClass* Model, const std::string& Type)
		{
			const auto Plain = [&](const FField& Field)
			{
				return !Model->IsLogField(static_cast<int>(Field.Slot)) && NameToText(Field.Name) != "id";
			};
			const std::string Named = Model->RecName ? NameToText(Model->RecName) : Model->Find(MakePermanentName("name")) >= 0 ? "name"
			                                                                                                                    : std::string();
			std::string Out;
			if (Type == "list")
			{
				int Shown = 0;
				Out = "<list>";
				if (!Named.empty())
				{
					Out += "<field name=\"" + Named + "\"/>";
					++Shown;
				}
				for (const FField& Field : Model->Fields)
				{
					const bool bFits = Field.Type != ST_F_BINARY && Field.Type != ST_F_HTML && Field.Type != ST_F_TEXT && Field.Type != ST_F_JSON && !IsMany(Field.Type);
					if (Shown < 8 && bFits && Plain(Field) && NameToText(Field.Name) != Named && static_cast<int>(Field.Slot) != Model->ActiveSlot)
					{
						Out += "<field name=\"" + NameToText(Field.Name) + "\"/>";
						++Shown;
					}
				}
				return Out + "</list>";
			}
			if (Type == "form")
			{
				Out = "<form><sheet><group>";
				for (const FField& Field : Model->Fields)
				{
					if (Plain(Field) && !IsMany(Field.Type))
					{
						Out += "<field name=\"" + NameToText(Field.Name) + "\"/>";
					}
				}
				Out += "</group>";
				for (const FField& Field : Model->Fields)
				{
					if (IsMany(Field.Type) && !(Field.LinkedModel && Field.LinkedModel->Through))
					{ // what belongs to the record alone, its messages and activities, is the chatter's to show
						Out += "<group><field name=\"" + NameToText(Field.Name) + "\"/></group>";
					}
				}
				return Out + "</sheet>" + (HasChatter(Model) ? "<chatter/>" : "") + "</form>";
			}
			if (Type == "search")
			{
				return Named.empty() ? "<search/>" : "<search><field name=\"" + Named + "\"/></search>";
			}
			if (Type == "graph" || Type == "pivot")
			{ // how many records there are; the person picks what to count them by
				return "<" + Type + "/>";
			}
			if (Type == "activity" && Model->Find(FindPermanentName("activity_ids")) >= 0)
			{
				return "<activity/>";
			}
			if (Type == "calendar" || Type == "gantt")
			{ // where the names say what begins and what ends
				const auto FirstOf = [&](std::initializer_list<const char*> Names, const FField* Beside) -> const FField*
				{
					for (const char* Name : Names)
					{
						const int Slot = Model->Find(FindPermanentName(Name));
						const FField* Field = Slot < 0 ? nullptr : &Model->Fields[static_cast<size_t>(Slot)];
						if (Field && Field->Stored() && (Field->Type == ST_F_DATE || Field->Type == ST_F_DATETIME) && (!Beside || Beside->Type == Field->Type))
						{
							return Field;
						}
					}
					return nullptr;
				};
				const FField* Start = FirstOf({"date_start", "start", "start_date", "date_begin", "date"}, nullptr);
				const FField* Stop = Start ? FirstOf({"date_stop", "stop", "stop_date", "date_end", "end_date", "date"}, Start) : nullptr;
				if (Start && (Type == "calendar" || (Stop && Stop != Start)))
				{
					const std::string Until = Stop && Stop != Start ? " date_stop=\"" + NameToText(Stop->Name) + "\"" : "";
					return "<" + Type + " date_start=\"" + NameToText(Start->Name) + "\"" + Until + "/>";
				}
			}
			throw FError("model '" + Model->NameText + "' has no " + Type + " view");
		}

		// What only the host can do for a client: conditions and contexts written
		// as Python lists are also given as JSON (domain-json, context-json), and
		// the texts people read come in the language of the request. Those twins are
		// the host's alone: one a view's author wrote is dropped, not passed on.
		void FinishForClient(pugi::xml_node Node, const FModelClass* Model)
		{
			// untested (without "!Words.empty()"; without "!GLang.empty()"): no text is kept for no words or for no language, so looking for one only takes longer
			if (const std::string Words(WordsOf(Node)); !Words.empty() && !GLang.empty())
			{
				if (const std::string* Text = TextFor(GLang, Model->NameText, "view." + Words, Words))
				{ // the space around them stays: it keeps them apart from what stands beside them
					std::string Whole = Node.value();
					Whole.replace(Whole.find(Words), Words.size(), *Text);
					Node.set_value(Whole.c_str());
				}
			}
			if (Node.type() != pugi::node_element)
			{
				return;
			}
			if (std::string_view(Node.name()) == "tree")
			{
				Node.set_name("list");
			}
			for (const char* Name : {"domain", "context", "filter_domain"})
			{
				const pugi::xml_attribute Written = Node.attribute(Name);
				const std::string Twin = std::string(Name) + "-json";
				std::string Json;
				while (Node.remove_attribute(Twin.c_str()))
				{ // every one of them, should a view kept from before hold the attribute twice
				}
				if (Written && PythonToJson(Written.value(), Json))
				{
					Node.append_attribute(Twin.c_str()).set_value(Json.c_str());
				}
			}
			if (!GLang.empty())
			{
				for (const char* Name : ShownTexts)
				{
					pugi::xml_attribute Shown = Node.attribute(Name);
					const std::string* Text = Shown ? TextFor(GLang, Model->NameText, std::string("view.") + Shown.value(), Shown.value()) : nullptr;
					if (Text)
					{
						Shown.set_value(Text->c_str());
					}
				}
			}
			for (pugi::xml_node Child : Node.children())
			{
				FinishForClient(Child, Model);
			}
		}

		// Whether a word of a condition ("revenue", "partner_id.name") is a field of the model that is not there for the user.
		bool IsHiddenField(FEnv* Env, const FModelClass* Model, std::string_view Word)
		{
			const int Slot = Model ? Model->Find(FindPermanentName(Word.substr(0, Word.find_first_of(".:")))) : -1;
			return Slot >= 0 && !FieldShown(Env, Model, Model->Fields[static_cast<size_t>(Slot)]); // untested (>= as >): the first field of every model is its id, which everybody sees
		}

		// A condition, domain or context as a user gets it: fields that are not there for them read as None, which is what a
		// name nobody knows counts as. `Parent`: the model of the record a list inside a field belongs to, or null.
		// `bNames`: set when a text in it names such a field to search or group by.
		std::string WithoutHiddenNames(FEnv* Env, const FModelClass* Model, const FModelClass* Parent, std::string_view Text, bool& bNames)
		{
			constexpr std::string_view OfParent = "parent.";
			const auto IsOfWord = [](char Letter)
			{ return std::isalnum(static_cast<unsigned char>(Letter)) || Letter == '_' || Letter == '.'; };
			std::string Out;
			char Before = 0; // what stands before, spaces left out
			for (size_t At = 0; At < Text.size();)
			{
				size_t End = At + 1;
				if (Text[At] == '\'' || Text[At] == '"')
				{
					End = std::min(Text.find(Text[At], End), Text.size() - 1) + 1;
					const std::string_view Quoted = Text.substr(At + 1, End - At - 2);
					bNames = bNames || ((Before == '(' || Before == '[' || Before == ':') && IsHiddenField(Env, Model, Quoted));
				}
				else if (IsOfWord(Text[At]))
				{
					End = static_cast<size_t>(std::find_if_not(Text.begin() + static_cast<std::ptrdiff_t>(At), Text.end(), IsOfWord) - Text.begin());
					const std::string_view Word = Text.substr(At, End - At);
					if (Word.starts_with(OfParent) ? IsHiddenField(Env, Parent, Word.substr(OfParent.size())) : IsHiddenField(Env, Model, Word))
					{
						Out += "None";
						At = End;
					}
				}
				Before = Text[End - 1] == ' ' ? Before : Text[End - 1];
				Out += Text.substr(At, End - At);
				At = End;
			}
			return Out;
		}

		// The same for every condition an element has. True when it is a filter by a field that is not there for the user.
		bool HideNames(FEnv* Env, pugi::xml_node Node, const FModelClass* Model, const FModelClass* Parent)
		{
			bool bNames = false;
			for (pugi::xml_attribute Written : Node.attributes())
			{
				static const std::set<std::string_view> Conditions{"invisible", "column_invisible", "readonly", "required", "domain", "context", "filter_domain"};
				const std::string_view Name = Written.name();
				if (Conditions.contains(Name) || Name.starts_with("decoration-"))
				{
					Written.set_value(WithoutHiddenNames(Env, Model, Parent, Written.value(), bNames).c_str());
				}
			}
			return bNames && std::string_view(Node.name()) == "filter";
		}

		// Takes out of a view what is not there for the user: every element whose roles they do not
		// pass (Odoo's groups="sale.group_sale_manager,!base.group_system"), and every <field> and <label for> of
		// a field that is not there for them (Core::FieldShown). The groups attribute itself never
		// leaves the server: which roles exist is not a user's to read off a screen.
		void RemoveHiddenParts(FEnv* Env, pugi::xml_node Node, const FModelClass* Model, const FModelClass* Parent = nullptr)
		{
			for (pugi::xml_node Child = Node.first_child(); Child;)
			{
				const pugi::xml_node Next = Child.next_sibling();
				if (Child.type() == pugi::node_element)
				{
					const std::string_view Tag = Child.name();
					const pugi::xml_attribute Groups = Child.attribute("groups");
					const char* Named = Tag == "field" ? Child.attribute("name").value() : (Tag == "label" ? Child.attribute("for").value() : "");
					const int Slot = *Named ? Model->Find(FindPermanentName(Named)) : -1;
					if ((Groups && !HoldsNamed(Env, Split(Groups.value(), ','))) || (Slot >= 0 && !FieldShown(Env, Model, Model->Fields[static_cast<size_t>(Slot)])) || HideNames(Env, Child, Model, Parent))
					{
						Node.remove_child(Child);
					}
					else
					{
						Child.remove_attribute("groups");
						const FModelClass* Other = Tag == "field" && Slot >= 0 ? Model->Fields[static_cast<size_t>(Slot)].LinkedModel : nullptr;
						for (pugi::xml_node Inner : Child.children())
						{ // a list or form written inside a field is of the other model
							if (Other && Inner.type() == pugi::node_element && IsSubview(Inner.name()))
							{
								HideNames(Env, Inner, Other, Model);
								RemoveHiddenParts(Env, Inner, Other, Model);
							}
						}
						if (!Other)
						{
							const bool bHeld = !Child.first_child().empty();
							RemoveHiddenParts(Env, Child, Model, Parent);
							if (bHeld && Child.first_child().empty() && (Tag == "page" || Tag == "group" || Tag == "notebook" || Tag == "app" || Tag == "block" || Tag == "setting"))
							{
								Node.remove_child(Child); // a page, group or part of the Settings screen everything was taken out of
							}
						}
					}
				}
				Child = Next;
			}
		}

		FVals ViewOf(TCall<FVals(int64_t, std::string_view)>& Self, int64_t ViewId, std::string_view AskedType)
		{
			const FModelClass* Model = reinterpret_cast<FCache*>(Self.Raw().cache)->ModelClass;
			// Whoever may read a model may have its screens; the views themselves are the
			// administrators' to change, so they are read as the system (as Odoo reads them).
			Self.CheckAccess(EPerm::Read);
			const Strata::FEnv Env = Self.Env().Sudo();
			const FRecordset Views = Env["ir.ui.view"];
			std::string Type(AskedType == "tree" ? std::string_view("list") : AskedType);
			FRecordset View;
			if (ViewId)
			{
				View = Views.Browse({static_cast<st_id>(ViewId)}).Exists();
				if (View.IsEmpty())
				{
					throw FError("there is no view with id " + std::to_string(ViewId));
				}
				View = RootOf(View);
				if (View.Get("model").IsNull() || View.Get("model").AsStr() != Model->NameText)
				{
					ViewFail(View, "it is not a view of " + Model->NameText);
				}
				Type = std::string(View.Get("type").AsStr());
			}
			else
			{
				if (Type.empty())
				{
					Type = "form";
				}
				const FRecordset Found = Base::Search(Views, FDomain{{"model", ST_EQ, Model->NameText}, {"type", ST_EQ, Type}}.OrderBy("priority, id"));
				for (uint32_t Index = 0; Index < Found.Num() && View.IsEmpty(); ++Index)
				{
					if (!IsExtension(Found[Index]))
					{
						View = Found[Index];
					}
				}
			}
			pugi::xml_document Document;
			if (View.IsEmpty())
			{
				const std::string Made = DefaultArch(Model, Type);
				Document.load_buffer(Made.data(), Made.size());
			}
			else
			{
				FViewWork Work;
				CombineView(Env, View, Document, 0, Work);
			}
			Document.document_element().remove_attribute("groups");
			HideNames(CoreEnv(Self), Document.document_element(), Model, nullptr);
			RemoveHiddenParts(CoreEnv(Self), Document.document_element(), Model);
			FinishForClient(Document.document_element(), Model);
			return Env.Vals({{"arch", Print(Document.document_element())}, {"id", static_cast<int64_t>(View.IsEmpty() ? 0 : View.Id())}, {"type", Type}, {"model", Model->NameText}});
		}

	} // namespace

	FXmlShape XmlShape(const pugi::xml_document& Document)
	{
		FXmlShape Shape;
		int Now = 0;
		pugi::xml_node At = Document.document_element();
		while (At)
		{
			Shape.Depth = std::max(Shape.Depth, Now + 1);
			++Shape.Nodes;
			const size_t Text = std::strlen(At.value());
			Shape.Characters += Text;
			Shape.DeepText += At.type() == pugi::node_pcdata || At.type() == pugi::node_cdata ? Text * static_cast<size_t>(Now) : 0;
			std::vector<std::string_view> Names;
			for (const pugi::xml_attribute& Attribute : At.attributes())
			{
				Names.emplace_back(Attribute.name());
				Shape.Characters += Names.back().size() + std::strlen(Attribute.value());
			}
			Shape.Widest = std::max(Shape.Widest, static_cast<int>(Names.size()));
			if (Shape.Repeated.empty() && Names.size() > 1)
			{
				std::sort(Names.begin(), Names.end());
				const auto Twice = std::adjacent_find(Names.begin(), Names.end());
				if (Twice != Names.end())
				{
					Shape.Repeated = "<" + std::string(At.name()) + "> has the attribute '" + std::string(*Twice) + "' twice";
				}
			}
			if (At.first_child())
			{ // its children counted once, as the walk goes down to the first of them
				int Children = 0;
				for (pugi::xml_node Child = At.first_child(); Child; Child = Child.next_sibling())
				{
					++Children;
				}
				Shape.Widest = std::max(Shape.Widest, Children);
			}
			if (At.first_child())
			{
				At = At.first_child();
				++Now;
				continue;
			}
			while (At && !At.next_sibling() && Now > 0)
			{
				At = At.parent();
				--Now;
			}
			At = Now > 0 || At.next_sibling() ? At.next_sibling() : pugi::xml_node();
		}
		return Shape;
	}

	void ScreenTexts(FDatabase& Database, const std::string& App, std::vector<std::array<std::string, 3>>& Out)
	{
		FEnv Core(&Database);
		const Strata::FEnv Env(&Core.Abi);
		const FRecordset Rows = Base::Search(Env["ir.model.data"], FDomain{{"module", ST_EQ, App}}.OrderBy("id"));
		const std::function<void(const pugi::xml_node&, const std::string&)> Walk = [&](const pugi::xml_node& Node, const std::string& Model)
		{
			for (const char* Name : ShownTexts)
			{
				if (const pugi::xml_attribute Shown = Node.attribute(Name))
				{
					Out.push_back({Model, std::string("view.") + Shown.value(), Shown.value()});
				}
			}
			if (const std::string Words(WordsOf(Node)); !Words.empty())
			{
				Out.push_back({Model, "view." + Words, Words});
			}
			for (const pugi::xml_node& Child : Node.children())
			{
				Walk(Child, Model);
			}
		};
		for (uint32_t Index = 0; Index < Rows.Num(); ++Index)
		{
			const std::string Model(Rows[Index].Get("model").AsStr()), Key = App + "." + std::string(Rows[Index].Get("name").AsStr());
			if (Model != "ir.ui.menu" && Model != "ir.actions.act_window" && Model != "ir.ui.view")
			{
				continue;
			}
			const FRecordset Record = Env[Model].Browse({static_cast<st_id>(Rows[Index].Get("res_id").AsInt())}).Exists();
			if (Record.IsEmpty())
			{
				continue;
			}
			if (Model != "ir.ui.view")
			{
				Out.push_back({Model, Key, std::string(Record.Get("name").AsStr())});
				continue;
			}
			pugi::xml_document Document;
			const std::string Xml = Record.Get("arch_db").IsNull() ? std::string() : std::string(Record.Get("arch_db").AsStr());
			const FRecordset Root = RootOf(Record);
			if (Document.load_buffer(Xml.data(), Xml.size()) && XmlShape(Document).Depth <= DeepestXml && !Root.Get("model").IsNull())
			{
				Walk(Document.document_element(), std::string(Root.Get("model").AsStr()));
			}
		}
	}

	void DefineViewMethods(FAppDef& App)
	{
		FModelBuilder(ModelDefOf(App, "base")).Method(Base::GetView, [](TCall<FVals(int64_t, std::string_view)>& Self, int64_t ViewId, std::string_view Type)
		{ return ViewOf(Self, ViewId, Type); });
		FModelBuilder(ModelDefOf(App, "ir.ui.view"))
			.Method(CheckXml, [](TCall<void()>& Self)
		{ CheckViews(Self); })
			.Constrains("_check_xml", {"arch_db", "inherit_id", "model", "type", "mode", "active"});
	}

} // namespace Strata::Core
