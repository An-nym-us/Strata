// The Inventory app's units of measure: the categories units convert within (uom.category), the units themselves
// (uom.uom) and the conversion every app uses. Other apps include this to use them.
#pragma once
#include <Strata/BaseModels.h>

#include <string>

#define LOCTEXT_NAMESPACE "Stock"

// class ResConfigSettings(models.TransientModel):
//     _inherit = 'res.config.settings'
//
// What Inventory lets an administrator choose: the switch that shows its units and lets quantities use them.
struct FStockSettings : Strata::TExtend<FStockSettings, Strata::FResConfigSettings>
{
	Strata::FBoolean GroupUom = Boolean("group_uom").String("Units of measure").Help("Work with units other than Units, and show the unit screens under Inventory's Configuration. While off, quantities are in Units.").Default(false).ForDatabase().ImpliedGroup("stock.group_uom");
};

// class UomCategory(models.Model):
//     _name = 'uom.category'
//
// Units that convert among themselves, such as Weight or Length. The kind says what sort of quantity they measure.
struct FUnitCategory : Strata::TModel<FUnitCategory>
{
	static constexpr auto _name = "uom.category";
	static constexpr auto _description = "Unit Category";
	static constexpr auto _order = "name, id";

	Strata::FChar Name = Char("name").Required();
	Strata::FSelection Kind = Selection("kind", {{"count", "Count"}, {"mass", "Mass"}, {"length", "Length"}, {"volume", "Volume"}, {"area", "Area"}, {"time", "Time"}, {"other", "Other"}})
	                              .String("Kind")
	                              .Required()
	                              .Default("other");
	Strata::FOne2many UomIds = One2many("uom_ids", "uom.uom", "category_id").String("Units");
};

// class UomUom(models.Model):
//     _name = 'uom.uom'
//
// A unit of measure within a category. Its factor is how many reference units of the category make one of it:
// g is 0.001 of kg, Dozens is 12 of Units. Rounding is the step one may sell or count in; 0 keeps exact quantities.
struct FUnitOfMeasure : Strata::TModel<FUnitOfMeasure>
{
	static constexpr auto _name = "uom.uom";
	static constexpr auto _description = "Unit of Measure";
	static constexpr auto _order = "name, id";

	Strata::FChar Name = Char("name").Required();
	Strata::FBoolean Active = Boolean("active").Default(true);
	Strata::FMany2one CategoryId = Many2one("category_id", "uom.category").String("Category").Required().Index().OnDelete(Strata::Restrict);
	Strata::FFloat Factor = Float("factor").String("Factor").Required().Default(1.0).Help("How many reference units of the category are in one of this unit: a dozen has 12.");
	Strata::FFloat Rounding = Float("rounding").String("Rounding Precision").Default(0.01).Help("The step one may sell or count in, such as 0.5 kg. 0 keeps exact quantities.");

	Strata::FConstraint FactorPositive = Check("factor_positive", Strata::FDomain{{"factor", ST_GT, 0.0}}, "The factor must be greater than zero.");
	Strata::FConstraint RoundingNotNegative = Check("rounding_not_negative", Strata::FDomain{{"rounding", ST_GE, 0.0}}, "The rounding step cannot be negative.");

	// A quantity of this unit in another unit of the same category, rounded to the target's rounding when asked.
	// Across categories it is refused: only units of one category convert among themselves.
	STRATA_METHOD("_compute_quantity", ComputeQuantity)
	double ComputeQuantity_Implementation(double Quantity, FRecordset ToUnit, bool bRound)
	{
		if (ToUnit.IsEmpty())
		{
			throw Strata::FError(LOCTEXT("MissingTargetUnit", "Choose a unit of measure to convert to."));
		}
		const FRecordset FromCategory = Related("category_id"), ToCategory = ToUnit.Related("category_id");
		if (FromCategory.Id() != ToCategory.Id())
		{
			throw Strata::FError(Strata::FLocText::Format(LOCTEXT("DifferentCategories", "{0} ({1}) and {2} ({3}) are not units of the same category, so one cannot be converted into the other."), std::string(Name.Get()), std::string(FromCategory.Get("name").AsStr()), std::string(ToUnit.Get("name").AsStr()), std::string(ToCategory.Get("name").AsStr())));
		}
		const double Converted = Quantity * Factor.Get() / ToUnit.Get("factor").AsFloat();
		const double Step = ToUnit.Get("rounding").AsFloat();
		return bRound && Step > 0 ? Strata::RoundTo(Converted, Step) : Converted;
	}
};

// class IrSetting(models.Model):
//     _inherit = 'ir.setting'
//
// Keeps the units role given to Inventory users in step with the Units of measure switch. The menus ask for that role,
// so how the setting stands is decided by the group on the server, also for menus.
struct FStockSetting : Strata::TExtend<FStockSetting, Strata::FIrSetting>
{
	STRATA_METHOD("create", OnCreate)
	Strata::FRecordset OnCreate_Implementation(Strata::FSuper Super, Strata::FVals Vals);
	STRATA_METHOD("write", OnWrite)
	bool OnWrite_Implementation(Strata::FSuper Super, Strata::FVals Vals);
};

// later: products
// product.uom, product.product.uom_id and the units a product adds for itself come with the products model.

#undef LOCTEXT_NAMESPACE
