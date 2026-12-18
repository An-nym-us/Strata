// What a new database starts with that is not in a data file, because people change it: which currencies are in use, the
// countries, the first company, the system user and the first administrator.
#include "mounting/FirstInstall.h"
#include "base/BaseApp.h"
#include "records/Environment.h"

#include <Strata/BaseModels.h>

namespace Strata::Core
{
	void BaseFirstInstall(const Strata::FEnv& Env)
	{
		// Every currency is there to pick from; two are in use to begin with.
		const FRecordset Unused = Base::Search(Env["res.currency"], FDomain{{"name", ST_NE, "USD"}} && FDomain{{"name", ST_NE, "EUR"}});
		if (!Unused.IsEmpty())
		{
			Base::Write(Unused, Env.Vals({{"active", false}}));
		}
		if (Base::SearchCount(Env["res.country"], FDomain()) == 0)
		{
			MakeCountries(Env);
		}
		// The first company, and its own contact (Odoo's base.main_partner).
		if (Env.Ref("base.main_company", false).IsEmpty())
		{
			const FRecordset Partner = Base::Create(Env["res.partner"], Env.Vals({{"name", "My Company"}}));
			FIrModelData::Assign(Env, "base.main_partner", Partner);
			const FRecordset Company = Base::Create(Env["res.company"], Env.Vals({{"name", "My Company"}, {"currency_id", FValue::Ref(Env.Ref("base.USD").Id())}, {"partner_id", FValue::Ref(Partner.Id())}}));
			FIrModelData::Assign(Env, "base.main_company", Company);
		}
	}

	bool NeedsBaseUsers(const Strata::FEnv& Env)
	{
		const FRecordset Users = Env["res.users"];
		if (Base::Search(Users, FDomain{}.WithArchived().Limit(1)).IsEmpty())
		{
			return true;
		}
		if (Base::Search(Users, FDomain{{"id", ST_EQ, int64_t(1)}}.WithArchived()).IsEmpty())
		{
			throw FError("the database has users but not the system user (id 1, base.user_root), whom everything the system does names; "
			             "it cannot be opened until res_users has it back");
		}
		return false;
	}

	void BaseUsers(FEnv& Env)
	{
		const Strata::FEnv AppEnv(&Env.Abi);
		if (!NeedsBaseUsers(AppEnv))
		{
			return;
		}
		const st_id Company = AppEnv.Ref("base.main_company").Id();
		// Made in code, not in a data file: data files follow their file at every upgrade, which
		// would set the administrator's password back to "admin".
		const auto Make = [&](std::string_view Id, st_id Want, FVals Partner, FVals User)
		{
			const FRecordset Contact = Base::Create(AppEnv["res.partner"], Partner);
			FIrModelData::Assign(AppEnv, "base.partner_" + std::string(Id), Contact);
			User.Set("partner_id", FValue::Ref(Contact.Id()));
			User.Set("company_id", FValue::Ref(Company));
			User.Set("company_ids", FValue::Ids({Company}));
			const FRecordset Made = Base::Create(AppEnv["res.users"], User);
			if (Made.Id() != Want)
			{ // uid 1 passes every check: it must be the system user and no one else
				throw FError("the user base.user_" + std::string(Id) + " was given id " + std::to_string(Made.Id()) + " instead of " + std::to_string(Want) +
				             "; res_users must be empty when base makes its users");
			}
			FIrModelData::Assign(AppEnv, "base.user_" + std::string(Id), Made);
		};
		// The system itself: no password and archived, so it can never log in.
		Make("root", 1, AppEnv.Vals({{"name", "System"}, {"active", false}}), AppEnv.Vals({{"login", "__system__"}, {"active", false}}));
		Env.SetWho(FPrincipal{});                                  // from here on, what is made is made by the system user
		Make("admin", 2, AppEnv.Vals({{"name", "Administrator"}}), // their contacts are every company's: no company is listed on them
		     AppEnv.Vals({{"login", "admin"}, {"password", "admin"}, {"must_change_password", true}, {"group_ids", FValue::Ids({AppEnv.Ref("base.group_system").Id(), AppEnv.Ref("base.group_partner_manager").Id(), AppEnv.Ref("base.group_allow_export").Id()})}}));
	}

	void PublicUser(FEnv& Env)
	{
		const Strata::FEnv AppEnv(&Env.Abi);
		if (!AppEnv.Ref("base.user_public", false).IsEmpty())
		{
			return;
		}
		const st_id Company = AppEnv.Ref("base.main_company").Id();
		const FRecordset Contact = Base::Create(AppEnv["res.partner"], AppEnv.Vals({{"name", "Public user"}, {"active", false}}));
		FIrModelData::Assign(AppEnv, "base.partner_public", Contact);
		// Every company, now and later (all_companies): each company's published pages are for everyone.
		const FRecordset Made = Base::Create(AppEnv["res.users"], AppEnv.Vals({{"name", "Public user"}, {"login", "__public__"}, {"active", false}, {"partner_id", FValue::Ref(Contact.Id())}, {"company_id", FValue::Ref(Company)}, {"company_ids", FValue::Ids(Base::Search(AppEnv["res.company"], FDomain()).Ids())}, {"all_companies", true}, {"share", true}, {"group_ids", FValue::Ids({AppEnv.Ref("base.group_public").Id()})}}));
		FIrModelData::Assign(AppEnv, "base.user_public", Made);
	}

} // namespace Strata::Core
