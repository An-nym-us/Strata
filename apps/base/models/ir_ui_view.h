// Screens as the apps describe them, in Odoo's XML: forms, lists, search panels, kanban boards.
#pragma once

#include <Strata/Model.h>

namespace Strata
{

	namespace Detail
	{
		// The name of the outermost element of an XML text: "form" for "<form string=...>".
		inline std::string RootTag(std::string_view Xml)
		{
			for (size_t At = Xml.find('<'); At != std::string_view::npos; At = Xml.find('<', At + 1))
			{
				if (At + 1 < Xml.size() && (Xml[At + 1] == '?' || Xml[At + 1] == '!'))
				{
					continue; // <?xml ...?> and comments
				}
				size_t End = At + 1;
				while (End < Xml.size() && Xml[End] != ' ' && Xml[End] != '>' && Xml[End] != '/' && Xml[End] != '\n' && Xml[End] != '\t' && Xml[End] != '\r')
				{
					++End;
				}
				return std::string(Xml.substr(At + 1, End - At - 1));
			}
			return std::string();
		}
	} // namespace Detail

	// class View(models.Model):
	//     _name = 'ir.ui.view'
	//
	// A screen, written in Odoo's XML: a form, a list, a search panel, a kanban
	// board. A view with `inherit_id` changes another one, with <xpath> or by
	// naming the element; any app can change any view that way. What a client
	// gets is the view with every such change applied (Base::GetView).
	struct FIrUiView : TModel<FIrUiView>
	{
		static constexpr auto _name = "ir.ui.view";
		static constexpr auto _description = "View";
		static constexpr auto _order = "priority, name, id";

		FChar Name = Char("name").String("View Name").Required();
		FChar Model = Char("model").Index();
		FChar Key = Char("key").Index();
		FInteger Priority = Integer("priority").String("Sequence").Default(16).Required();
		FSelection Type = Selection("type", {{"list", "List"}, {"form", "Form"}, {"search", "Search"}, {"kanban", "Kanban"}, {"graph", "Graph"}, {"pivot", "Pivot"}, {"calendar", "Calendar"}, {"gantt", "Gantt"}, {"activity", "Activity"}, {"document", "Printed Document"}}).String("View Type").Help("Taken from the view's outermost element when it is not given.");
		Strata::FText ArchDb = Text("arch_db").String("Arch Blob");
		// What data files and people write; it is kept in arch_db.
		Strata::FText Arch = Text("arch").String("View Architecture").Compute("_compute_arch").Inverse("_inverse_arch").Depends({"arch_db"});
		TMany2one<FIrUiView> InheritId = Many2one("inherit_id", "ir.ui.view").String("Inherited View").OnDelete(Restrict).Index();
		TOne2many<FIrUiView> InheritChildrenIds = One2many("inherit_children_ids", "ir.ui.view", "inherit_id").String("Views which inherit from this one");
		FSelection Mode = Selection("mode", {{"primary", "Base view"}, {"extension", "Extension View"}}).String("View inheritance mode").Help("Left empty, a view with an inherited view changes that view (extension), and one without stands on its own (primary). 'primary' on a view with an inherited view makes a new view of its own out of the other.");
		FBoolean Active = Boolean("active").Default(true);

		STRATA_METHOD("_compute_arch", ComputeArch)
		void ComputeArch_Implementation()
		{
			for (FIrUiView& View : *this)
			{
				View.Arch = std::string(View.ArchDb);
			}
		}

		STRATA_METHOD("_inverse_arch", InverseArch)
		void InverseArch_Implementation()
		{
			for (FIrUiView& View : *this)
			{
				const std::string Xml = View.Arch;
				View.ArchDb = Xml;
				if (std::string(View.Type).empty() && FRecordset(View).Get("inherit_id").IsNull())
				{
					const std::string Root = Detail::RootTag(Xml);
					View.Type = Root == "tree" ? std::string("list") : Root; // Odoo called lists trees until version 17
				}
			}
		}

		// Whether this view changes another one, rather than standing on its own.
		bool IsExtension() const
		{
			const std::string Said = Mode;
			return Said.empty() ? !FRecordset(*this).Get("inherit_id").IsNull() : Said == "extension";
		}
	};

} // namespace Strata
