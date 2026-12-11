// The contacts app's models. Other apps include this to use them and to add to them.
#pragma once
#include <Strata/Model.h>

namespace Contacts
{
	inline Strata::TField<std::string_view> Name{"name"};
	inline Strata::TField<std::string_view> Email{"email"};
	inline Strata::TField<std::string_view> Kind{"kind"};
	inline Strata::TField<Strata::FRecordset> TagIds{"tag_ids"};         // on res.partner
	inline Strata::TField<Strata::FRecordset> PartnerIds{"partner_ids"}; // on res.partner.tag
	inline Strata::TMethod<std::string_view()> Greeting{"greeting"};
} // namespace Contacts

// class ResPartnerTag(models.Model):
//     _name = 'res.partner.tag'
struct FResPartnerTag : Strata::TModel<FResPartnerTag>
{
	static constexpr auto _name = "res.partner.tag";
	static constexpr auto _description = "Contact tag";

	Strata::FChar Name = Char("name").Required();
	// Tags and contacts are linked many-to-many; each side lists the other.
	Strata::FMany2many PartnerIds = Many2many("partner_ids", "res.partner");
};

// class ResPartner(models.Model):
//     _name = 'res.partner'
struct FResPartner : Strata::TModel<FResPartner>
{
	static constexpr auto _name = "res.partner";
	static constexpr auto _description = "Contact";

	Strata::FChar Name = Char("name").Required().String("Name");
	Strata::FChar Email = Char("email");
	Strata::FSelection Kind = Selection("kind", {{"person", "Person"}, {"company", "Company"}}).Default("person");
	Strata::TMany2many<FResPartnerTag> TagIds = Many2many("tag_ids", "res.partner.tag").String("Tags");

	STRATA_METHOD("greeting", Greeting)
	std::string Greeting_Implementation()
	{
		return "Hello " + Name;
	}
};
