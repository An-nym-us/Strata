// The sale app's models. Other apps include this to use them and to add to them.
#pragma once
#include <contacts/Contacts.h>
#include <Strata/BaseModels.h>

#include <atomic>

namespace Sale
{
	inline Strata::TField<double> CreditLimit{"credit_limit"};
	inline Strata::TField<int64_t> PartnerId{"partner_id"};
	inline Strata::TField<double> Amount{"amount"};
	inline Strata::TField<std::string_view> State{"state"};
	inline Strata::TField<Strata::FRecordset> LineIds{"line_ids"}; // on sale.order
	inline Strata::TField<int64_t> OrderId{"order_id"};            // on sale.order.line
	inline Strata::TField<double> Price{"price"};
	inline Strata::TMethod<bool()> Confirm{"confirm"};
	inline Strata::TMethod<double()> Total{"total"};
	// Computed fields, and the methods that work them out (another app can override those).
	inline Strata::TField<double> TotalAmount{"total_amount"};             // on sale.order: the sum of its lines, stored
	inline Strata::TField<std::string_view> PartnerEmail{"partner_email"}; // on sale.order: the customer's email
	inline Strata::TField<Strata::FRecordset> OrderIds{"order_ids"};       // on res.partner
	inline Strata::TField<double> Revenue{"revenue"};                      // on res.partner: the sum of its orders, stored
	inline Strata::TMethod<void()> ComputeTotal{"sale_compute_total"};
	inline Strata::TMethod<void()> ComputeRevenue{"sale_compute_revenue"};

	// A service kept for as long as the database is open: counts how often contacts
	// were changed. Every thread shares it, so the count is atomic.
	struct FCounter
	{
		std::atomic<int64_t> Changes{0};
	};
} // namespace Sale

// Texts people read are written with LOCTEXT: the English here is the source,
// and i18n/fr.po holds the French for each key (`strata gather` keeps it in line).
#define LOCTEXT_NAMESPACE "Sale"

// class SaleOrderLine(models.Model):
//     _name = 'sale.order.line'
struct FSaleOrderLine : Strata::TModel<FSaleOrderLine>
{
	static constexpr auto _name = "sale.order.line";
	static constexpr auto _description = "Sales order line";

	Strata::FChar Name = Char("name").Required();
	Strata::FMany2one OrderId = Many2one("order_id", "sale.order").Required().String("Order").OnDelete(Strata::Cascade); // lines go with their order
	Strata::FFloat Price = Float("price").Default(0.0);
};

// class ResPartner(models.Model):
//     _inherit = 'res.partner'
//
// Adds to the contacts app's model. Built on its class, so Name, Email and the
// rest are members here as well.
struct FSalePartner : Strata::TExtend<FSalePartner, FResPartner>
{
	Strata::FFloat CreditLimit = Float("credit_limit").String("Credit limit").Default(100.0);
	Strata::FChar Email = Char("email").Required();                                       // declared again: it only becomes required
	Strata::FSelection Kind = Selection("kind").SelectionAdd({{"reseller", "Reseller"}}); // one more choice
	Strata::FOne2many OrderIds = One2many("order_ids", "sale.order", "partner_id");
	// Worked out from the orders' totals, which are themselves worked out from their lines.
	Strata::FFloat Revenue = Float("revenue").Compute("sale_compute_revenue").Depends({"order_ids.total_amount"}).Store();

	STRATA_METHOD("sale_compute_revenue", ComputeRevenue)
	void ComputeRevenue_Implementation()
	{
		for (FSalePartner& Partner : *this)
		{
			Partner.Revenue = Partner.OrderIds.Sum("total_amount");
		}
	}

	// Overrides the contacts app's greeting; Super() runs the version this one replaces.
	STRATA_METHOD("greeting", Greeting)
	std::string Greeting_Implementation(Strata::FSuper Super)
	{
		return Super() + " [credit " + std::to_string(static_cast<int>(CreditLimit)) + "]";
	}

	// Every write on a contact, from any app, passes through here.
	STRATA_METHOD("write", OnWrite)
	bool OnWrite_Implementation(Strata::FSuper Super, Strata::FVals Vals)
	{
		Env().Emit("partner.changed", {Strata::FValue(static_cast<int64_t>(Num()))});
		return Super(Vals);
	}
};

// class SaleOrder(models.Model):
//     _name = 'sale.order'
struct FSaleOrder : Strata::TModel<FSaleOrder>
{
	static constexpr auto _name = "sale.order";
	static constexpr auto _description = "Sales order";

	Strata::FChar Name = Char("name").String("Order Reference").Required().Default("New").Copy(false);
	Strata::TMany2one<FSalePartner> PartnerId = Many2one("partner_id", "res.partner").Required().OnDelete(Strata::Restrict); // a customer with orders cannot be deleted
	Strata::FFloat Amount = Float("amount").String("Extra Amount").Default(0.0);                                             // charged on top of the lines
	Strata::FSelection State = Selection("state", {{"draft", "Draft"}, {"sale", "Confirmed"}}).Default("draft");
	Strata::TOne2many<FSaleOrderLine> LineIds = One2many("line_ids", "sale.order.line", "order_id");
	// Kept up to date whenever a line is added, removed, moved or repriced; stored, so it can be searched.
	Strata::FFloat TotalAmount = Float("total_amount").Compute("sale_compute_total").Depends({"line_ids.price"}).Store();
	Strata::FChar PartnerEmail = Char("partner_email").Related("partner_id.email");

	STRATA_METHOD("sale_compute_total", ComputeTotal)
	void ComputeTotal_Implementation()
	{
		for (FSaleOrder& Order : *this)
		{
			Order.TotalAmount = Order.LineIds.Sum(&FSaleOrderLine::Price);
		}
	}

	// A new order is named by the sequence "sale.order", which data/sale_data.xml sets up:
	//     vals['name'] = self.env['ir.sequence'].next_by_code('sale.order')
	STRATA_METHOD("create", OnCreate)
	Strata::FRecordset OnCreate_Implementation(Strata::FSuper Super, Strata::FVals Vals)
	{
		if (!Vals.Has("name") || Vals.Get("name").AsStr() == "New")
		{
			const std::string Next = Strata::FIrSequence::Next(Env(), "sale.order");
			if (!Next.empty())
			{
				Vals.Set("name", Next);
			}
		}
		return Super(Vals);
	}

	STRATA_METHOD("total", Total)
	double Total_Implementation()
	{
		return LineIds.Sum(&FSaleOrderLine::Price);
	}

	STRATA_METHOD("confirm", Confirm)
	bool Confirm_Implementation()
	{
		for (FSaleOrder& Order : *this)
		{
			// What the order is worth: its lines, and the amount entered on the order itself.
			if (Order.Amount + Order.TotalAmount > Order.PartnerId->CreditLimit)
			{
				throw Strata::FError(Strata::FLocText::Format(LOCTEXT("OverLimit", "order {0} is over the customer's credit limit"), std::string(Order.Name)));
			}
		}
		return Write({{"state", "sale"}});
	}
};

#undef LOCTEXT_NAMESPACE
