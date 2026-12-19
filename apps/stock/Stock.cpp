// The Inventory app as a library Strata mounts: its models, and keeping the units role in step with the setting.
#include "Stock.h"

#include <algorithm>

using namespace Strata;

namespace
{
	// review: the server's menu filter checks the roles a user holds rather than the yes-or-no settings that stand for
	// a role, so the switch is kept as an implied base of Inventory's user role. Confirm this is the right place for it;
	// a menu check that read switches would let this hook go.
	// The units menu asks for the Units of Measure role. Inventory users hold it only while the setting is on, so the
	// server's own menu filter hides the menu when it is off and shows it for every Inventory user when it is on.
	void KeepUnitsRoleInStep(const FEnv& Where)
	{
		const FEnv System = Where.Sudo();
		const FRecordset Inventory = System.Ref("stock.group_stock_user", false);
		const FRecordset Units = System.Ref("stock.group_uom", false);
		// untested: the roles exist whenever an installed Inventory setting is written; the guard covers an app half installed or removed.
		if (Inventory.IsEmpty() || Units.IsEmpty())
		{
			return; // the app's records are not loaded yet, or are being removed
		}
		const bool bOn = System.Setting("group_uom").AsBool();
		const std::vector<st_id> Bases = Inventory.Related("implied_ids").Ids();
		const bool bImplied = std::find(Bases.begin(), Bases.end(), Units.Id()) != Bases.end();
		// untested (never so): writing a link that is already there, or removing one that is not, changes nothing.
		if (bOn == bImplied)
		{
			return;
		}
		const st_id UnitsId = Units.Id();
		Base::Write(Inventory, System.Vals({{"implied_ids", FValue::Ids(&UnitsId, 1, bOn ? ST_IDS_ADD : ST_IDS_REMOVE)}}));
	}
} // namespace

FRecordset FStockSetting::OnCreate_Implementation(FSuper Super, FVals Vals)
{
	const FRecordset Made = Super(Vals);
	KeepUnitsRoleInStep(Env());
	return Made;
}

bool FStockSetting::OnWrite_Implementation(FSuper Super, FVals Vals)
{
	const bool bDone = Super(Vals);
	KeepUnitsRoleInStep(Env());
	return bDone;
}

STRATA_APP()
{
	App.Register<FStockSettings, FUnitCategory, FUnitOfMeasure, FStockSetting>();
}
