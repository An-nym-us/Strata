// The loyalty app, whole in one file: a card model of its own, and a greeting that builds on
// what contacts and sale already made of it. Shows an app adding to two others.
#include <contacts/Contacts.h>

using namespace Strata;

// class ResPartner(models.Model):
//     _inherit = 'res.partner'
struct FLoyaltyPartner : TExtend<FLoyaltyPartner, FContactsPartner>
{
	STRATA_METHOD("greeting", Greeting)
	std::string Greeting_Implementation(FSuper Super)
	{
		return Super() + " *member*";
	}
};

// class LoyaltyCard(models.Model):
//     _name = 'loyalty.card'
//     _inherits = {'res.partner': 'partner_id'}
//
// A card stores its contact details on a linked contact record.
struct FLoyaltyCard : TModel<FLoyaltyCard>
{
	static constexpr auto _name = "loyalty.card";
	static constexpr auto _description = "Loyalty card";
	static constexpr std::pair _inherits{"res.partner", "partner_id"};

	TMany2one<FResPartner> PartnerId = Many2one("partner_id", "res.partner");
	FInteger Points = Integer("points").Default(0);
	// "name" is kept on the linked contact; the label follows it there as well.
	FChar Label = Char("label").Compute("loyalty_compute_label").Depends({"name", "points"}).Store();

	STRATA_METHOD("loyalty_compute_label", ComputeLabel)
	void ComputeLabel_Implementation()
	{
		for (FLoyaltyCard& Card : *this)
		{
			Card.Label = Card.PartnerId->Name + " (" + std::to_string(Card.Points) + ")";
		}
	}
};

STRATA_APP()
{
	App.Register<FLoyaltyPartner, FLoyaltyCard>();
}
