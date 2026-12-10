#include "Sale.h"

#include <Strata/Model.h>

using namespace Strata;

// class SaleOrderLine(models.Model):
//     _name = 'sale.order.line'
struct FSaleOrderLine : TModel<FSaleOrderLine>
{
	static constexpr auto _name = "sale.order.line";
	static constexpr auto _description = "Sales order line";

	FChar Name = Char("name").Required();
	FMany2one OrderId = Many2one("order_id", "sale.order").Required().String("Order").OnDelete(Cascade); // lines go with their order
	FFloat Price = Float("price").Default(0.0);
};

// class ResPartner(models.Model):
//     _inherit = 'res.partner'
//
// Adds to a model the contacts app owns.
struct FResPartner : TModel<FResPartner>
{
	static constexpr auto _inherit = "res.partner";

	FFloat CreditLimit = Float("credit_limit").String("Credit limit").Default(100.0);
	FChar Email = Char("email").Required();                                       // contacts defines it; here it only becomes required
	FSelection Kind = Selection("kind").SelectionAdd({{"reseller", "Reseller"}}); // one more choice
	FOne2many OrderIds = One2many("order_ids", "sale.order", "partner_id");
	// Worked out from the orders' totals, which are themselves worked out from their lines.
	FFloat Revenue = Float("revenue").Compute("sale_compute_revenue").Depends({"order_ids.total_amount"}).Store();

	STRATA_METHOD("sale_compute_revenue", ComputeRevenue)
	void ComputeRevenue_Implementation()
	{
		for (FResPartner& Partner : *this)
		{
			Partner.Revenue = Partner.OrderIds.Sum("total_amount");
		}
	}

	// Overrides the contacts app's greeting; Super() runs the version this one replaces.
	STRATA_METHOD("greeting", Greeting)
	std::string Greeting_Implementation(FSuper Super)
	{
		return Super() + " [credit " + std::to_string(static_cast<int>(CreditLimit)) + "]";
	}

	// Every write on a contact, from any app, passes through here.
	STRATA_METHOD("write", OnWrite)
	bool OnWrite_Implementation(FSuper Super, FVals Vals)
	{
		Env().Emit("partner.changed", {FValue(static_cast<int64_t>(Num()))});
		return Super(Vals);
	}
};

// class SaleOrder(models.Model):
//     _name = 'sale.order'
struct FSaleOrder : TModel<FSaleOrder>
{
	static constexpr auto _name = "sale.order";
	static constexpr auto _description = "Sales order";

	FChar Name = Char("name").Required();
	TMany2one<FResPartner> PartnerId = Many2one("partner_id", "res.partner").Required().OnDelete(Restrict); // a customer with orders cannot be deleted
	FFloat Amount = Float("amount").Default(0.0);
	FSelection State = Selection("state", {{"draft", "Draft"}, {"sale", "Confirmed"}}).Default("draft");
	TOne2many<FSaleOrderLine> LineIds = One2many("line_ids", "sale.order.line", "order_id");
	// Kept up to date whenever a line is added, removed, moved or repriced; stored, so it can be searched.
	FFloat TotalAmount = Float("total_amount").Compute("sale_compute_total").Depends({"line_ids.price"}).Store();
	FChar PartnerEmail = Char("partner_email").Related("partner_id.email");

	STRATA_METHOD("sale_compute_total", ComputeTotal)
	void ComputeTotal_Implementation()
	{
		for (FSaleOrder& Order : *this)
		{
			Order.TotalAmount = Order.LineIds.Sum(&FSaleOrderLine::Price);
		}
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
			if (Order.Amount > Order.PartnerId->CreditLimit)
			{
				throw FError("order " + Order.Name + " is over the customer's credit limit");
			}
		}
		return Write({{"state", "sale"}});
	}
};

STRATA_APP()
{
	App.Register<FSaleOrderLine, FResPartner, FSaleOrder>();

	App.Service<Sale::FCounter>("sale.counter");
	App.Subscribe("partner.changed", [](FEnv Env, const FValue*, uint32_t)
	{
		Env.Service<Sale::FCounter>("sale.counter").Changes++;
	});
	App.Setting("sale.default_credit", FValue(100.0));
}
