// Signing in at Google, Microsoft or another provider instead of giving Strata a password: the provider (mail.provider),
// and the permission it gave for one mailbox (mail.permission), which can be withdrawn there at any time. The person goes to
// the provider's own page and comes back with a word that only the one who left can use, once (MailPermission.cpp).
#pragma once
#include "Mail.h"
#include <base/models/ir_secret.h>

#include <mail/wire/Smtp.h>
#include <mail/wire/Web.h>

#include <string>

#define LOCTEXT_NAMESPACE "Mail"

namespace Mail
{
	// What a person is sent to another page with: the client goes to that address (FormView.vue, OwnMailbox.vue).
	inline std::string GoTo(const std::string& Address)
	{
		return FDocument{{"type", "ir.actions.act_url"}, {"url", Address}, {"target", "self"}}.dump();
	}
} // namespace Mail

struct FMailProvider : Strata::TModel<FMailProvider>
{
	static constexpr auto _name = "mail.provider";
	static constexpr auto _description = "Mail Provider";
	static constexpr auto _order = "name";

	Strata::FChar Name = Char("name").Required();
	Strata::FChar ClientId = Char("client_id").String("Client ID").Help("The name this Strata has with the provider. You get it when you register Strata there.");
	Strata::FChar ClientSecret = Char("client_secret").String("Client secret").Compute("_compute_nothing").Inverse("_seal_secret").Depends({"client_id"}).Help("Kept sealed, and never shown.");
	Strata::FText Sealed = Text("sealed").Copy(false).Secret();
	Strata::FBoolean HasSecret = Boolean("has_secret").String("Secret kept").Compute("_compute_has_secret").Depends({"sealed"});
	Strata::FChar Redirect = Char("redirect").String("Redirect address").Compute("_compute_redirect").Help("Give the provider exactly this address when you register Strata there.");
	Strata::FText Steps = Text("steps").String("How to register Strata there").Readonly();
	Strata::FChar AuthorizeUrl = Char("authorize_url").String("Sign-in page").Required();
	Strata::FChar TokenUrl = Char("token_url").String("Address for permissions").Required();
	Strata::FChar Scopes = Char("scopes").String("What is asked for").Required();
	Strata::FChar Extra = Char("extra").String("Said to the sign-in page as well").Help("Such as prompt=consent&access_type=offline");
	Strata::FChar SmtpHost = Char("smtp_host").String("Sends through");
	Strata::FSelection SmtpEncryption = Selection("smtp_encryption", {{"ssl", "TLS (465)"}, {"starttls", "STARTTLS (587)"}}).String("Encryption").Default("ssl");
	Strata::FChar ImapHost = Char("imap_host").String("Receives from");
	Strata::FText Certificate = Text("certificate").Help("Only for a server that signs its own certificate: that certificate, as a text that begins with BEGIN CERTIFICATE.");

	STRATA_METHOD("_compute_nothing", ComputeNothing)
	void ComputeNothing_Implementation()
	{
		for (FMailProvider& One : *this)
		{
			One.Set("client_secret", "");
		}
	}
	STRATA_METHOD("_seal_secret", KeepSecret)
	void KeepSecret_Implementation()
	{
		for (FMailProvider& One : *this)
		{
			if (const std::string Typed(Mail::Trimmed(One.ClientSecret.Get())); !Typed.empty())
			{
				One.Sudo().Set("sealed", Strata::Base::SealSecret(Env(), One.Purpose(), Typed));
			}
		}
	}
	STRATA_METHOD("_compute_has_secret", ComputeHasSecret)
	void ComputeHasSecret_Implementation()
	{
		for (FMailProvider& One : *this)
		{
			One.Set("has_secret", !One.Sudo().Get("sealed").AsStr().empty());
		}
	}
	STRATA_METHOD("_compute_redirect", ComputeRedirect)
	void ComputeRedirect_Implementation()
	{
		const std::string Address = Strata::Cast<Strata::FIrConfigParameter>(Env().Sudo()["ir.config_parameter"]).GetParam("web.base.url", "") + "/";
		for (FMailProvider& One : *this)
		{
			One.Set("redirect", Env().Hold(Address));
		}
	}

	// A secret opens only for the address it is sent to: nobody has it sent elsewhere by writing another one here.
	std::string Purpose() const
	{
		return "mail provider's secret at " + std::string(Get("token_url").AsStr());
	}
};

struct FMailPermission : Strata::TModel<FMailPermission>
{
	static constexpr auto _name = "mail.permission";
	static constexpr auto _description = "Permission for a Mailbox";
	static constexpr auto _rec_name = "login";
	static constexpr bool _by_code = true;

	Strata::FMany2one ProviderId = Many2one("provider_id", "mail.provider").Required().OnDelete(Strata::Cascade);
	Strata::FMany2one UserId = Many2one("user_id", "res.users").Required().OnDelete(Strata::Cascade); // who signed in
	Strata::FChar Login = Char("login").Help("The address the provider says it is for.");
	// What it is for: a server, or a person's own mailbox at one.
	Strata::FChar ResModel = Char("res_model").Required();
	Strata::FInteger ResId = Integer("res_id").Required();
	// While the person is at the provider's page: what they have to come back with, as its sum, and the word that proves
	// to the provider that it is the same Strata.
	Strata::FChar Asked = Char("asked").Index().Secret();
	Strata::FText Verifier = Text("verifier").Secret();
	// The permission itself, for an hour (or until when the person has to be back), and the one to get the next with.
	Strata::FText Access = Text("access").Secret();
	Strata::FDatetime Until = Datetime("until").Secret();
	Strata::FText Refresh = Text("refresh").Secret();

	Strata::FRecordRule NoneRule = Rule("mail_permission_none_rule", LOCTEXT("RulePermission", "Permissions are used, nobody reads them"), Strata::FDomain{{"id", ST_EQ, 0}}).Global();

	// Begins a sign-in for a record: gives the address of the provider's page. `Hint`: the address they will sign in with.
	std::string Begin(const Strata::FRecordset& Provider, std::string_view For, st_id Record, std::string_view Hint) const;
	// Ends it, for the one who began it: gives the permission that came of it.
	Strata::FRecordset Finish(std::string_view State, std::string_view Code) const;
	// The permission as a mail server takes it, asked for anew when the hour is over. `Host`: the server it is sent to,
	// which has to be the provider's own, the one its field `Kind` names ("smtp_host", "imap_host"). Throws an FWireError.
	std::string WordFor(std::string_view Host, const char* Kind) const;

private:
	// What the provider gave is sealed for: this permission, and the provider's addresses as they were when it gave it.
	std::string Purpose(const char* Which) const;
	std::string Opened(const char* Field) const;
	// Asks the provider, and keeps what it gives.
	void Ask(Mail::Wire::FFormValues Values) const;
	// Asks for the permission of the next hour, and saves it at once.
	void Renew() const;
};

#undef LOCTEXT_NAMESPACE
