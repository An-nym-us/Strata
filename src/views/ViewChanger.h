// Changes a view's XML as the views that inherit from it say: <xpath expr="..." position="after">...</xpath>, as in Odoo.
#pragma once

#include "views/ElementSearch.h"

namespace Strata::Core
{

	class FViewChanger
	{
	public:
		// `InDocument` is the view that is changed, and has to stay for as long as this.
		explicit FViewChanger(pugi::xml_document& InDocument)
			: Document(InDocument)
		{
		}

		// Makes one change: finds the element it names and does there what its position says. In a replace, an
		// element whose text is "$0" holds a copy of the element replaced.
		void ApplySpec(const pugi::xml_node& Spec);

	private:
		enum class EWhere
		{
			Inside,
			Before,
			After
		};

		pugi::xml_document& Document;
		FViewWork Work; // what all the changes cost so far

		void CopyReplaced(const pugi::xml_node& Target, const pugi::xml_node& Spec);
		void Place(pugi::xml_node Target, const pugi::xml_node& Spec, EWhere Where);
	};

} // namespace Strata::Core
