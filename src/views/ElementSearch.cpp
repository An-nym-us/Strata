// Finding the element of a view that a change names (ElementSearch.h): which XPath is run at all, and what it may go through.
#include "views/ElementSearch.h"
#include "views/XmlShape.h"

#include <Strata/Sdk.h>

#include <algorithm>
#include <cctype>

namespace Strata::Core
{
	namespace
	{
		constexpr size_t NodeCost = 32;
		constexpr size_t MostViewWork = 1000000000;

		[[noreturn]] void RefuseXPath(std::string_view Expression, const std::string& Why)
		{
			throw FError(std::string("'") + std::string(Expression) + "' is an XPath expression this host does not run: " + Why);
		}

		// Where a text in quotes that begins at `At` ends: a text is only text.
		size_t EndOfQuoted(std::string_view Expression, size_t At)
		{
			const size_t End = Expression.find(Expression[At], At + 1);
			return End == std::string_view::npos ? Expression.size() : End;
		}

		// Whether a text is the name of a class: what Odoo's views use (o_form_label, oe-title), nothing that could end a quote.
		bool IsClassName(std::string_view Name)
		{
			return !Name.empty() && std::all_of(Name.begin(), Name.end(), [](const unsigned char Character)
			{
				return std::isalnum(Character) || Character == '_' || Character == '-';
			});
		}

		// The classes of one hasclass('a', 'b') whose names begin at `At`; `At` is moved past its ")". Anything else is refused.
		std::vector<std::string_view> ClassesAt(std::string_view Expression, size_t& At)
		{
			std::vector<std::string_view> Classes;
			for (;;)
			{
				At = std::min(Expression.size(), Expression.find_first_not_of(' ', At));
				const size_t Close = At < Expression.size() && (Expression[At] == '\'' || Expression[At] == '"') ? Expression.find(Expression[At], At + 1) : std::string_view::npos;
				if (Close == std::string_view::npos || !IsClassName(Expression.substr(At + 1, Close - At - 1)))
				{
					RefuseXPath(Expression, "hasclass() takes names of classes in quotes, of letters, digits, _ and - only");
				}
				Classes.push_back(Expression.substr(At + 1, Close - At - 1));
				At = std::min(Expression.size(), Expression.find_first_not_of(' ', Close + 1));
				if (At < Expression.size() && Expression[At] == ')')
				{
					++At;
					return Classes;
				}
				if (At == Expression.size() || Expression[At] != ',')
				{
					RefuseXPath(Expression, "hasclass() takes names of classes in quotes, of letters, digits, _ and - only");
				}
				++At;
			}
		}

		// Odoo's hasclass('a', 'b') is not XPath; this is what it stands for: an element that has every class named. A text in
		// quotes is only text.
		std::string PlainXPath(std::string_view Expression)
		{
			static constexpr std::string_view Call = "hasclass(";
			std::string Out;
			for (size_t At = 0; At < Expression.size();)
			{
				if (Expression[At] == '\'' || Expression[At] == '"')
				{
					const size_t End = std::min(Expression.size(), EndOfQuoted(Expression, At) + 1);
					Out.append(Expression.substr(At, End - At));
					At = End;
				}
				else if (Expression.substr(At).starts_with(Call))
				{
					At += Call.size();
					std::string Each;
					for (const std::string_view Class : ClassesAt(Expression, At))
					{
						Each += std::string(Each.empty() ? "" : " and ") + "contains(concat(' ', normalize-space(@class), ' '), ' " + std::string(Class) + " ')";
					}
					Out += "(" + Each + ")";
				}
				else
				{
					Out += Expression[At++];
				}
			}
			return Out;
		}

		// What an XPath expression FXPathCheck takes reads: how many conditions in [ ] it has, and
		// whether one reads children, whose whole text it may compare ([field='x']).
		struct FXPathReads
		{
			int Conditions = 0;
			bool bText = false;
		};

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
		// This goes through an expression once, from its first character to its last.
		class FXPathCheck
		{
		public:
			explicit FXPathCheck(std::string_view InExpression)
				: Expression(InExpression)
			{
			}

			FXPathReads Read()
			{
				if (Expression.size() > 500)
				{
					Refuse("it is longer than 500 characters");
				}
				for (size_t At = 0; At < Expression.size(); ++At)
				{
					const char Character = Expression[At];
					if (Character == '\'' || Character == '"')
					{
						At = EndOfQuoted(Expression, At);
					}
					else if (std::isalpha(static_cast<unsigned char>(Character)) || Character == '_')
					{
						At = ReadName(At) - 1;
					}
					else
					{
						ReadSign(At);
					}
				}
				return {AllConditions, bText};
			}

		private:
			const std::string_view Expression;
			int Conditions = 0, AllConditions = 0, Down = 0, Far = 0;
			bool bManyReach = false;      // the last step reaches an element from many
			bool bOnlyAttributes = false; // in a condition on such a step
			bool bAttribute = false;      // the name that comes next is an attribute's
			int Reads[3] = {};            // the children each open condition reads
			bool bText = false;

			[[noreturn]] void Refuse(const std::string& Why) const
			{
				RefuseXPath(Expression, Why);
			}
			size_t Skip(size_t From) const
			{
				return std::min(Expression.size(), Expression.find_first_not_of(" \t\r\n", From));
			}
			bool IsDigitAt(size_t At) const
			{
				return At < Expression.size() && std::isdigit(static_cast<unsigned char>(Expression[At]));
			}

			void ReadsChildren()
			{ // two in one condition could be compared with each other: every pair, on every element
				bText = true;
				if (bOnlyAttributes)
				{
					Refuse("a condition on parent::, ancestor:: or the siblings reads attributes only");
				}
				if (++Reads[Conditions] > 1)
				{
					Refuse("a condition in [ ] reads children once (field[@name='x'], text()='x')");
				}
			}

			void ReadSign(size_t At)
			{
				const char Character = Expression[At];
				if (Character == '[')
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
				else if (Character == '.' && Conditions > 0 && !IsDigitAt(At - 1) && !IsDigitAt(At + 1))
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
			}

			// Reads the name that begins at `At`, with the :: of an axis. Answers where it ends.
			size_t ReadName(size_t At)
			{
				size_t End = At;
				while (End < Expression.size() && (std::isalnum(static_cast<unsigned char>(Expression[End])) || Expression[End] == '_' || Expression[End] == '-' || Expression[End] == '.'))
				{
					++End;
				}
				const std::string_view Name = Expression.substr(At, End - At);
				const size_t Next = Skip(End);
				if (Next + 1 < Expression.size() && Expression[Next] == ':' && Expression[Next + 1] == ':')
				{
					ReadAxis(Name);
					return Next + 2;
				}
				if (Next < Expression.size() && Expression[Next] == '(')
				{
					ReadFunction(Name, Next);
				}
				else if (Conditions > 0 && !bAttribute && Name != "and" && Name != "or" && Name != "div" && Name != "mod")
				{
					ReadsChildren();
				}
				else
				{
					bAttribute = false;
				}
				return End;
			}

			void ReadAxis(std::string_view Name)
			{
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
			}

			// A function, or a test like text(), whose ( stands at `Open`.
			void ReadFunction(std::string_view Name, size_t Open)
			{
				const size_t First = Skip(Open + 1);
				const bool bEmpty = First < Expression.size() && Expression[First] == ')';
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
		};

		// Whether a step that begins so reaches an element from many.
		bool ReachesFromMany(std::string_view Step)
		{
			return Step.starts_with("parent") || Step.starts_with("ancestor") || Step.starts_with("following-sibling") || Step.starts_with("preceding-sibling");
		}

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
					At = EndOfQuoted(Expression, At);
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
				if (bDown || ReachesFromMany(Expression.substr(At + 1)))
				{
					const std::string Before(Expression.substr(Branch, At - Branch));
					Work.CountWork(Cost);
					const size_t Reached = Document.select_nodes(PlainXPath(Before).c_str()).size();
					if (Reached > FewStarts)
					{
						RefuseXPath(Expression, "'" + Before + "' reaches " + std::to_string(Reached) + " elements, and what comes after it would go through what each of them reaches; name the element it starts from (//field[@name='x'])");
					}
				}
				At += bDown ? 1 : 0;
			}
		}

		// The first element of the kind `Spec` is that has every attribute it has.
		struct FFirstLike : pugi::xml_tree_walker
		{
			const pugi::xml_node Spec;
			pugi::xml_node Found;

			explicit FFirstLike(const pugi::xml_node& InSpec)
				: Spec(InSpec)
			{
			}

			bool for_each(pugi::xml_node& Node) override
			{
				if (Node.type() != pugi::node_element || std::string_view(Node.name()) != Spec.name())
				{
					return true;
				}
				for (const pugi::xml_attribute& Wanted : Spec.attributes())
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
		};

	} // namespace

	void FViewWork::CountWork(size_t Cost)
	{
		Spent += Cost;
		if (Spent > MostViewWork)
		{
			throw FError("the changes made to the view, with those of every view that changes it, go through more than " + std::to_string(MostViewWork) +
			             " elements' and characters' worth of it; write fewer changes, or ones with fewer conditions");
		}
	}

	// A copy of an element costs what looking through the view costs: every node and character it has.
	void FViewWork::CountCopy(const pugi::xml_node& Node)
	{
		const FXmlShape Shape = XmlShape(Node);
		CountWork(NodeCost * static_cast<size_t>(Shape.Nodes) + Shape.Characters);
	}

	pugi::xml_node FindElement(const pugi::xml_document& Document, const pugi::xml_node& Spec, FViewWork& Work)
	{
		const FXmlShape Shape = XmlShape(Document);
		const size_t Look = NodeCost * static_cast<size_t>(Shape.Nodes) + Shape.Characters;
		Work.CountWork(Look);
		if (std::string_view(Spec.name()) == "xpath")
		{
			const FXPathReads Reads = FXPathCheck(Spec.attribute("expr").value()).Read();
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
		FFirstLike Finder(Spec);
		pugi::xml_node(Document).traverse(Finder);
		return Finder.Found;
	}

} // namespace Strata::Core
