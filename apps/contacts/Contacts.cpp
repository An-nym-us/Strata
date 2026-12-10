#include "Contacts.h"

#include <Strata/Model.h>

using namespace Strata;

// class ResPartnerTag(models.Model):
//     _name = 'res.partner.tag'
struct FResPartnerTag : TModel<FResPartnerTag>
{
	static constexpr auto _name = "res.partner.tag";
	static constexpr auto _description = "Contact tag";

	FChar Name = Char("name").Required();
	// Tags and contacts are linked many-to-many; each side lists the other.
	FMany2many PartnerIds = Many2many("partner_ids", "res.partner");
};

// class ResPartner(models.Model):
//     _name = 'res.partner'
struct FResPartner : TModel<FResPartner>
{
	static constexpr auto _name = "res.partner";
	static constexpr auto _description = "Contact";

	FChar Name = Char("name").Required().String("Name");
	FChar Email = Char("email");
	FSelection Kind = Selection("kind", {{"person", "Person"}, {"company", "Company"}}).Default("person");
	FMany2many TagIds = Many2many("tag_ids", "res.partner.tag");

	STRATA_METHOD("greeting", Greeting)
	std::string Greeting_Implementation()
	{
		return "Hello " + Name;
	}
};

STRATA_APP()
{
	App.Register<FResPartnerTag, FResPartner>();
}
