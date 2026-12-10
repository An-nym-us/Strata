// Strata/BaseModels.h
//
// The models every database has besides its apps' own: currencies, their
// rates, and companies. They carry Odoo's names and fields. Include this to
// use their classes:
//
//   TMany2one<FResCurrency> CurrencyId = Many2one("currency_id", "res.currency");
//   ...
//   Order.Total = Order.CurrencyId->Round(Sum);
#pragma once

#include "Model.h"

#include <cmath>

namespace Strata
{
	struct FResCurrencyRate;
	struct FResCompany;

	namespace Detail
	{
		// A day given as a date value or as text, as a method called from outside may get it.
		inline FDateValue DayOf(const FValue& Given)
		{
			if (Given.IsNull())
			{
				return Today();
			}
			FDateValue Day = Given.AsDate();
			if (Given.Raw.type == ST_STR && !FDateValue::Parse(Given.AsStr(), Day))
			{
				throw FError("'" + std::string(Given.AsStr()) + "' is not a date; write it like 2026-12-31");
			}
			return Day;
		}
	} // namespace Detail

	// class Currency(models.Model):
	//     _name = 'res.currency'
	struct FResCurrency : TModel<FResCurrency>
	{
		static constexpr auto _name = "res.currency";
		static constexpr auto _description = "Currency";
		static constexpr auto _order = "active desc, name";

		FChar Name = Char("name").String("Currency").Size(3).Required().Help("Currency Code (ISO 4217)");
		FChar FullName = Char("full_name").String("Name");
		FChar Symbol = Char("symbol").Required().Help("Currency sign, to be used when printing amounts.");
		FFloat Rounding = Float("rounding").String("Rounding Factor").Digits(6).Default(0.01).Help("Amounts in this currency are rounded off to the nearest multiple of the rounding factor.");
		FInteger DecimalPlaces = Integer("decimal_places").Compute("_compute_decimal_places").Depends({"rounding"}).Store();
		FBoolean Active = Boolean("active").Default(true);
		FSelection Position = Selection("position", {{"after", "After Amount"}, {"before", "Before Amount"}}).Default("after").String("Symbol Position");
		FChar CurrencyUnitLabel = Char("currency_unit_label").String("Currency Unit");
		FChar CurrencySubunitLabel = Char("currency_subunit_label").String("Currency Subunit");
		TOne2many<FResCurrencyRate> RateIds = One2many("rate_ids", "res.currency.rate", "currency_id").String("Rates");
		// The rate in force for the company and day the work is being done for.
		FFloat Rate = Float("rate").String("Current Rate").Compute("_compute_current_rate").Depends({"rate_ids.rate", "rate_ids.name", "rate_ids.company_id"}).DependsContext({"company_id", "date"}).Help("The rate of the currency to the currency of rate 1.");

		// The rate in force on a day for a company: the newest one not after that
		// day, the company's own before one shared by all; 1 when there is none.
		double RateOn(FDateValue Day, st_id Company) const;

		STRATA_METHOD("_compute_decimal_places", ComputeDecimalPlaces)
		void ComputeDecimalPlaces_Implementation()
		{
			for (FResCurrency& Currency : *this)
			{
				const double Factor = Currency.Rounding;
				Currency.DecimalPlaces = Factor > 0 && Factor < 1 ? static_cast<int64_t>(std::ceil(std::log10(1 / Factor) - 1e-9)) : 0;
			}
		}

		STRATA_METHOD("_compute_current_rate", ComputeCurrentRate)
		void ComputeCurrentRate_Implementation()
		{
			const FRecordset Company = Env().Company();
			const FDateValue Day = Detail::DayOf(Env().Context("date"));
			for (FResCurrency& Currency : *this)
			{
				Currency.Rate = Currency.RateOn(Day, Company.IsEmpty() ? 0 : Company.Id());
			}
		}

		// An amount rounded as this currency rounds: Usd.Round(2.675) is 2.68.
		STRATA_METHOD("round", Round)
		double Round_Implementation(double Amount)
		{
			return RoundTo(Amount, Rounding);
		}

		// Whether an amount is nothing once rounded.
		STRATA_METHOD("is_zero", IsZero)
		bool IsZero_Implementation(double Amount)
		{
			const double Factor = Rounding;
			return Amount == 0 || std::fabs(RoundTo(Amount, Factor)) < Factor;
		}

		// -1, 0 or 1: how two amounts compare once both are rounded.
		STRATA_METHOD("compare_amounts", CompareAmounts)
		int64_t CompareAmounts_Implementation(double First, double Second)
		{
			const double Factor = Rounding;
			const double Gap = RoundTo(First, Factor) - RoundTo(Second, Factor);
			if (Gap == 0 || std::fabs(RoundTo(Gap, Factor)) < Factor)
			{
				return 0;
			}
			return Gap < 0 ? -1 : 1;
		}

		// An amount of this currency in another, at the rates of a company and a
		// day. Without a company: the one the work is being done for; without a
		// day: today.
		STRATA_METHOD("_convert", Convert)
		double Convert_Implementation(double FromAmount, FRecordset ToCurrency, FRecordset Company, FValue Date, bool bRound)
		{
			if (ToCurrency.IsEmpty())
			{
				throw FError("convert needs the currency to convert to");
			}
			const FResCurrency To = Cast<FResCurrency>(ToCurrency);
			double Amount = FromAmount;
			if (To.Id() != Id() && FromAmount != 0)
			{
				const FRecordset Whose = Company.IsEmpty() ? Env().Company() : Company;
				const st_id CompanyId = Whose.IsEmpty() ? 0 : Whose.Id();
				const FDateValue Day = Detail::DayOf(Date);
				Amount = FromAmount * To.RateOn(Day, CompanyId) / RateOn(Day, CompanyId);
			}
			return bRound ? To.Round(Amount) : Amount;
		}
	};

	// class CurrencyRate(models.Model):
	//     _name = 'res.currency.rate'
	struct FResCurrencyRate : TModel<FResCurrencyRate>
	{
		static constexpr auto _name = "res.currency.rate";
		static constexpr auto _description = "Currency Rate";
		static constexpr auto _order = "name desc, id";

		FDate Name = Date("name").String("Date").Required().Index().DefaultFrom("_default_today");
		FFloat Rate = Float("rate").Default(1.0).Help("The rate of the currency to the currency of rate 1");
		TMany2one<FResCurrency> CurrencyId = Many2one("currency_id", "res.currency").String("Currency").Required().OnDelete(Cascade);
		FMany2one CompanyId = Many2one("company_id", "res.company").String("Company").DefaultFrom("_default_company");
	};

	// class Company(models.Model):
	//     _name = 'res.company'
	struct FResCompany : TModel<FResCompany>
	{
		static constexpr auto _name = "res.company";
		static constexpr auto _description = "Companies";
		static constexpr auto _order = "sequence, name";

		FChar Name = Char("name").String("Company Name").Required();
		FBoolean Active = Boolean("active").Default(true);
		FInteger Sequence = Integer("sequence").Default(10).Help("Used to order Companies in the company switcher");
		TMany2one<FResCompany> ParentId = Many2one("parent_id", "res.company").String("Parent Company").Index();
		TOne2many<FResCompany> ChildIds = One2many("child_ids", "res.company", "parent_id").String("Branches");
		TMany2one<FResCurrency> CurrencyId = Many2one("currency_id", "res.currency").String("Currency").Required();
	};

	inline double FResCurrency::RateOn(FDateValue Day, st_id Company) const
	{
		const FRecordset Rates = Env()["res.currency.rate"];
		const FValue Mine = FValue::Ref(Id());
		const FDomain Own{{"company_id", ST_EQ, FValue::Ref(Company)}}, Shared{{"company_id", ST_EQ, FValue()}};
		const auto First = [&](const FDomain& Whose, st_op When, const char* Order)
		{
			return Base::Search(Rates, (FDomain{{"currency_id", ST_EQ, Mine}, {"name", When, Day}} && Whose).OrderBy(Order).Limit(1));
		};
		FRecordset Found;
		if (Company)
		{
			Found = First(Own, ST_LE, "name desc");
		}
		if (Found.IsEmpty())
		{
			Found = First(Shared, ST_LE, "name desc");
		}
		if (Found.IsEmpty() && Company)
		{ // none yet on that day: the first one there will be
			Found = First(Own, ST_GT, "name");
		}
		if (Found.IsEmpty())
		{
			Found = First(Shared, ST_GT, "name");
		}
		return Found.IsEmpty() ? 1.0 : Found.Get("rate").AsFloat();
	}

} // namespace Strata
