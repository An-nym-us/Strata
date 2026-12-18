// The apps the database has met, as records: whether each is installed, and at which version.
#pragma once

#include <Strata/Model.h>

namespace Strata
{

	// class Module(models.Model):
	//     _name = 'ir.module.module'
	//
	// One row per app the database has met: whether it is installed, and at which
	// version. An app whose version here is older than the one mounted is upgraded.
	struct FIrModuleModule : TModel<FIrModuleModule>
	{
		static constexpr auto _name = "ir.module.module";
		static constexpr auto _description = "Module";
		static constexpr auto _order = "name";

		FChar Name = Char("name").String("Technical Name").Required().Index().Readonly();
		FChar Shortdesc = Char("shortdesc").String("Module Name").Readonly();
		FChar Summary = Char("summary").Readonly();
		FChar LatestVersion = Char("latest_version").String("Installed Version").Readonly();
		FSelection State = Selection("state", {{"uninstallable", "Uninstallable"}, {"uninstalled", "Not Installed"}, {"installed", "Installed"}, {"to upgrade", "To be upgraded"}, {"to remove", "To be removed"}, {"to install", "To be installed"}}).String("Status").Default("uninstalled").Readonly().Index();

		FConstraint NameUnique = Unique("name_uniq", {"name"}, "The name of the module must be unique!");
	};

} // namespace Strata
