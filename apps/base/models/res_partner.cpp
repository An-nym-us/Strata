// What base adds to contacts: an address written as the post of its country has it, and the system's own contact kept as
// base made it (res_partner.h).
#include <base/models/res_partner.h>
#include "access/Access.h"
#include "base/BaseParts.h"

namespace Strata::Core
{
	namespace
	{
		// The system user's name, email and the rest are kept on its contact (base.partner_root), which
		// every user written through to it writes too: refused outside the system, as for the user itself.
		void KeepSystemContact(const FRecordset& Partners)
		{
			if (IsSuperuser(Partners.RawEnv()))
			{
				return;
			}
			const FValue Contact = Partners.Env().Sudo()["res.users"].Browse({1}).Get("partner_id");
			if (Contact.AsBool() && Partners.Contains(static_cast<st_id>(Contact.AsInt())))
			{
				RequireSystemForRoot(Partners.RawEnv());
			}
		}

		// A contact's address as Base::AddressOf gives it.
		std::string AddressLines(const FRecordset& Contact, int64_t HomeCountry)
		{
			const auto Text = [&](const char* Field)
			{ return Contact.Get(Field).IsNull() ? std::string() : std::string(Contact.Get(Field).AsStr()); };
			const auto Join = [](std::initializer_list<std::string> Parts)
			{
				std::string Out;
				for (const std::string& Part : Parts)
				{
					Out += (Out.empty() || Part.empty() ? "" : " ") + Part;
				}
				return Out;
			};
			const FRecordset Country = Contact.Sudo().Related("country_id"), State = Contact.Sudo().Related("state_id");
			const bool bAfter = !Country.IsEmpty() && Country.Get("zip_place").AsStr() == "after";
			const std::string StateCode = State.IsEmpty() ? "" : std::string(State.Get("code").AsStr()), City = Text("city");
			const bool bAbroad = !Country.IsEmpty() && Country.Id() != HomeCountry;
			const std::string Lang = Contact.Env().Lang();
			std::string Out;
			for (const std::string& Line : {Text("street"), Text("street2"),
			                                bAfter ? Join({City.empty() || StateCode.empty() ? City : City + ",", StateCode, Text("zip")}) : Join({Text("zip"), City, StateCode}),
			                                bAbroad ? CountryIn(Lang.empty() ? "en" : Lang, Country.Get("code").AsStr()) : std::string()})
			{
				Out += (Out.empty() || Line.empty() ? "" : "\n") + Line;
			}
			return Out;
		}
	} // namespace

	void DefinePartnerMethods(FAppDef& App)
	{
		FModelBuilder(ModelDefOf(App, "res.partner")).Method(Base::AddressOf, [](TCall<std::string_view(int64_t)>& Self, int64_t HomeCountry)
		{ return Self.Env().Hold(AddressLines(Self, HomeCountry)); })
			.Method(Base::Write, [](TCall<bool(FVals)>& Self, FVals Vals)
		{
			KeepSystemContact(Self);
			return Self.Super(Vals);
		});
	}
} // namespace Strata::Core
