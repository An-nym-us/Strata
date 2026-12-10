// Keys other apps use to work with contacts.
#pragma once
#include <Strata/Base.h>
#include <Strata/Sdk.h>

namespace Contacts
{
	inline Strata::TField<std::string_view> Name{"name"};
	inline Strata::TField<std::string_view> Email{"email"};
	inline Strata::TField<std::string_view> Kind{"kind"};
	inline Strata::TField<Strata::FRecordset> TagIds{"tag_ids"};         // on res.partner
	inline Strata::TField<Strata::FRecordset> PartnerIds{"partner_ids"}; // on res.partner.tag
	inline Strata::TMethod<std::string_view()> Greeting{"greeting"};
} // namespace Contacts
