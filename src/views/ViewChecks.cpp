// Checking a view when it is saved (ViewChecks.h): its kind, its fields, and what charts, calendars and documents need.
#include "views/ViewChecks.h"
#include "records/Database.h"
#include "records/Environment.h"
#include "views/DefaultViews.h"
#include "views/InheritedViews.h"
#include "views/ViewForUser.h"

#include <pugixml.hpp>

#include <set>
#include <vector>

namespace Strata::Core
{
	namespace
	{
		// The first "t-" attribute or <t> of a template in what it walks through.
		struct FTemplateTag : pugi::xml_tree_walker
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
		};

		// Odoo's QWeb, templates whose "t-" attributes are code, is not used here (the owner, 2026-12-12: no
		// layout holds code). A view written with it is refused, and told what to write instead.
		void RefuseTemplateTags(const FRecordset& View, const pugi::xml_node& Top)
		{
			FTemplateTag Finder;
			pugi::xml_node Node = Top;
			Node.traverse(Finder);
			if (!Finder.Found.empty())
			{
				ViewFail(View, "'" + Finder.Found + "' is QWeb, which Strata does not use: a board's card is written in <card> and its menu in <menu>, and a condition is invisible=\"...\"");
			}
		}

		// A button names a method of the model that may be called from outside: the model has it, it is not its app's
		// own (its name does not start with '_'), and it takes no arguments, since a button sends only the records it
		// was pressed on.
		void CheckButton(const FRecordset& View, const pugi::xml_node& Node, const FModelClass* Model)
		{
			if (std::string_view(Node.attribute("type").value()) != "object")
			{
				return;
			}
			const std::string Name = Node.attribute("name").value();
			const st_name NameId = FindPermanentName(Name); // looked up, not added: a refused view must not grow the names the process keeps
			const uint32_t Id = NameId ? MethodFind(NameId) : 0;
			if (!Model->Chains.Has(Id))
			{
				ViewFail(View, "model '" + Model->NameText + "' has no method '" + Name + "' for a button");
			}
			if (Name.starts_with('_'))
			{
				ViewFail(View, "method '" + Name + "' is internal to its app (its name starts with '_') and cannot be called from a button");
			}
			const uint64_t Signature = MethodSig(Id);
			int Arguments = 0;
			for (uint64_t Codes = Signature >> 4; Codes; Codes >>= 4)
			{
				++Arguments;
			}
			if (Arguments)
			{
				ViewFail(View, "method '" + Name + "' takes " + std::to_string(Arguments) + (Arguments == 1 ? " argument" : " arguments") + ", but a button passes none");
			}
		}

		void GatherForm(const FRecordset& View, const pugi::xml_node& Node, const FModelClass* Model, std::set<std::string>& Fields, std::vector<pugi::xml_node>& Labels);

		// Every <label> of a form either names, with for, a field of the model that is in the form, or has a string of
		// its own. A form written for the records of a field that lists them is checked for the linked model.
		void CheckLabels(const FRecordset& View, const pugi::xml_node& Form, const FModelClass* Model)
		{
			std::set<std::string> Fields;
			std::vector<pugi::xml_node> Labels;
			GatherForm(View, Form, Model, Fields, Labels);
			for (const pugi::xml_node& Label : Labels)
			{
				const std::string For = Label.attribute("for").value();
				if (For.empty())
				{
					if (!*Label.attribute("string").value())
					{
						ViewFail(View, "<label> has neither for nor string");
					}
					continue;
				}
				if (Model->Find(FindPermanentName(For)) < 0)
				{
					ViewFail(View, "<label for=\"" + For + "\"> names no field of '" + Model->NameText + "'");
				}
				if (!Fields.contains(For))
				{
					ViewFail(View, "<label for=\"" + For + "\"> names a field of '" + Model->NameText + "' that is not in the view");
				}
			}
		}

		void GatherForm(const FRecordset& View, const pugi::xml_node& Node, const FModelClass* Model, std::set<std::string>& Fields, std::vector<pugi::xml_node>& Labels)
		{
			for (const pugi::xml_node& Child : Node.children())
			{
				const std::string_view Tag = Child.name();
				if (Tag == "label")
				{
					Labels.push_back(Child);
				}
				else if (Tag == "field")
				{
					const char* Name = Child.attribute("name").value();
					Fields.insert(Name);
					const int Slot = Model->Find(FindPermanentName(Name));
					const FModelClass* Other = Slot < 0 ? nullptr : Model->Fields[static_cast<size_t>(Slot)].LinkedModel;
					for (const pugi::xml_node& Inner : Child.children())
					{
						if (Other && std::string_view(Inner.name()) == "form")
						{
							CheckLabels(View, Inner, Other);
						}
					}
				}
				else
				{
					GatherForm(View, Child, Model, Fields, Labels);
				}
			}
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
				CheckButton(View, Child, Model);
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
		class FTimesCheck
		{
		public:
			FTimesCheck(const FRecordset& InView, const pugi::xml_node& InRoot, const FModelClass* InModel)
				: View(InView), Root(InRoot), Model(InModel)
			{
			}

			void CheckAll() const
			{
				CheckEachField();
				const FField* First = Named("date_start", true);
				const FField* Last = Named("date_stop", false);
				if (Last && Last->Type != First->Type)
				{
					ViewFail(View, "date_start and date_stop are two days or two moments, not one of each");
				}
				CheckScales();
			}

		private:
			const FRecordset& View;
			const pugi::xml_node& Root;
			const FModelClass* const Model;

			// The field an attribute names; null when it says nothing and need not.
			const FField* Named(const char* Attribute, bool bNeeded) const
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
			}

			template <typename FitsType>
			void Check(const char* Attribute, bool bNeeded, const char* What, const FitsType& Fits) const
			{
				const FField* Field = Named(Attribute, bNeeded);
				if (Field && !Fits(*Field))
				{
					ViewFail(View, std::string(Attribute) + "=\"" + Root.attribute(Attribute).value() + "\" is not " + What);
				}
			}

			void CheckEachField() const
			{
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
				const auto Waits = [this](const FField& Field)
				{ return Field.Type == ST_F_MANY2MANY && Field.LinkedModel == Model; };
				Check("dependency_field", false, "a list of records of the same model", Waits);
				Check("dependency_inverted_field", false, "a list of records of the same model", Waits);
			}

			void CheckScales() const
			{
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
		};

		// Whom a <document> is written to: a contact.
		void CheckAddressee(const FRecordset& View, const pugi::xml_node& Root, const FModelClass* Model)
		{
			const std::string Name = Root.attribute("address").value();
			const int Slot = Name.empty() ? -1 : Model->Find(FindPermanentName(Name));
			const FModelClass* const Linked = Slot < 0 ? nullptr : Model->Fields[static_cast<size_t>(Slot)].LinkedModel;
			if (!Name.empty() && (!Linked || Linked->NameText != "res.partner"))
			{
				ViewFail(View, "address=\"" + Name + "\" names no link of '" + Model->NameText + "' to a contact");
			}
		}

		// A view of this model, all of it: `Top` is its outermost element.
		void CheckAgainstModel(const FRecordset& View, const pugi::xml_node& Top, const FModelClass* Model)
		{
			const std::string_view Tag = Top.name();
			CheckFields(View, Top, Model);
			if (Tag == "form")
			{
				CheckLabels(View, Top, Model);
			}
			if (Tag == "graph" || Tag == "pivot")
			{
				CheckTotals(View, Top, Model);
			}
			if (Tag == "activity" && Model->Find(FindPermanentName("activity_ids")) < 0)
			{
				ViewFail(View, "model '" + Model->NameText + "' has no activities: it does not inherit mail.activity.mixin");
			}
			if (Tag == "calendar" || Tag == "gantt")
			{
				FTimesCheck(View, Top, Model).CheckAll();
			}
			if (Tag == "document")
			{
				CheckAddressee(View, Top, Model);
			}
		}

	} // namespace

	void CheckView(const FRecordset& View)
	{
		const FRecordset Root = RootOf(View);
		pugi::xml_document Document;
		CombineView(View.Env(), Root, Document);
		const std::string ModelName = Root.Get("model").IsNull() ? std::string() : std::string(Root.Get("model").AsStr());
		const std::string Type = Root.Get("type").IsNull() ? std::string() : std::string(Root.Get("type").AsStr());
		const std::string_view Tag = Document.document_element().name();
		if (!Type.empty() && Tag != Type && !(Type == "list" && Tag == "tree"))
		{
			ViewFail(View, "it is a <" + std::string(Tag) + ">, but its type says '" + Type + "'");
		}
		if (ModelName.empty())
		{
			return;
		}
		RefuseTemplateTags(View, Document.document_element());
		const FModelClass* Model = HostEnv(View)->ModelRegistry->Get(FindPermanentName(ModelName));
		if (!Model)
		{
			ViewFail(View, "there is no model '" + ModelName + "' (is the app that has it in \"depends\"?)");
		}
		CheckAgainstModel(View, Document.document_element(), Model);
	}

} // namespace Strata::Core
