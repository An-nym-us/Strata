// Letters that come in: the mailbox they are fetched from (fetchmail.server, Odoo's name), the addresses that make a record
// of each letter (mail.alias), and what became of every letter (mail.received), which is also the tray of those nobody
// could place. Fetching them and finding where each belongs is in MailIn.cpp.
#pragma once
#include "MailWrite.h"

#include <mail/wire/Imap.h>

#include <string>
#include <vector>

#define LOCTEXT_NAMESPACE "Mail"

namespace Mail
{

	// A letter that came in, as the records it makes or is put on are told of it (_message_new, _message_receive).
	struct FCame
	{
		std::string Subject, Text, Earlier; // what it says, and the letters it quotes
		std::string Name, Address;          // who wrote it
		st_id Partner = 0;                  // the contact with that address, if there is one
		std::string Reference;              // its own name
		bool bAutomatic = false;            // a machine wrote it: nothing that answers by itself answers it

		std::string AsText() const
		{
			return FDocument{{"subject", Subject}, {"text", Text}, {"earlier", Earlier}, {"name", Name}, {"address", Address}, {"partner", Partner}, {"reference", Reference}, {"automatic", bAutomatic}}.dump(-1, ' ', false, FDocument::error_handler_t::replace);
		}
		static FCame From(std::string_view Letter)
		{
			const FDocument Given = FDocument::parse(Letter, nullptr, false);
			const auto Text = [&Given](const char* Key)
			{
				return Given.is_object() ? Given.value(Key, std::string()) : std::string();
			};
			return {Text("subject"), Text("text"), Text("earlier"), Text("name"), Text("address"), Given.is_object() ? Given.value("partner", st_id{0}) : 0, Text("reference"), Given.is_object() && Given.value("automatic", false)};
		}
	};

	// The contact with this address that `Record` may hold, the oldest first: one its company shares, else one every company
	// shares, else, when its link does not hold to its company, anybody's; 0 when there is none. The same address can be a
	// contact in each company (F53).
	st_id ContactFor(const Strata::FRecordset& Record, const std::string& Address);

	inline Strata::TMethod<int64_t(std::string_view, std::string_view)> MakeFromLetter{"_message_new"};
	inline Strata::TMethod<void(std::string_view)> MadeFromLetter{"_message_made"};
	inline Strata::TMethod<int64_t(std::string_view, Strata::FValue)> ReceiveLetter{"_message_receive"};

} // namespace Mail

// The mailbox letters are fetched from.
struct FFetchServer : Strata::TModel<FFetchServer>
{
	static constexpr auto _name = "fetchmail.server";
	static constexpr auto _description = "Incoming Mail Server";
	static constexpr auto _order = "priority, id";

	Strata::FChar Name = Char("name").Required();
	Strata::FChar Address = Char("email").String("Address").Required().Help("The address of this mailbox. Answers to what goes out are asked to come here as well as to whoever wrote.");
	Strata::FChar Server = Char("server").Required().Help("The name of the mail server, such as imap.example.com.");
	Strata::FInteger Port = Integer("port").Required().Default(993);
	Strata::FSelection Encryption = Selection("encryption", {{"ssl", "TLS (993)"}, {"starttls", "STARTTLS (143)"}, {"none", "None"}}).Required().Default("ssl").Help("Without encryption no password is sent, except to a server on this computer.");
	Strata::FChar User = Char("user").String("Login").Help("The address, for most providers.");
	Strata::FText SealedPassword = Text("sealed").Copy(false).Secret();
	Strata::FChar Password = Char("password").Compute("_compute_nothing").Inverse("_seal_password").Depends({"user"}).Help("Kept sealed, and never shown.");
	Strata::FBoolean HasPassword = Boolean("has_password").String("Password kept").Compute("_compute_has_password").Depends({"sealed"});
	Strata::FMany2one ProviderId = Many2one("provider_id", "mail.provider").String("Sign in with").OnDelete(Strata::Restrict).Help("Instead of a password: the provider asks whether Strata may use the mailbox, and can be told at any time that it may not.");
	Strata::FMany2one PermissionId = Many2one("permission_id", "mail.permission").Copy(false).Secret().OnDelete(Strata::SetNull);
	Strata::FChar SignedIn = Char("signed_in").String("Signed in as").Compute("_compute_signed_in").Depends({"permission_id"});
	Strata::FText Certificate = Text("certificate").Help("Only for a server that signs its own certificate: that certificate, as a text that begins with BEGIN CERTIFICATE.");
	Strata::FInteger Priority = Integer("priority").Default(5);
	Strata::FBoolean Active = Boolean("active").Default(true);
	Strata::FDatetime Date = Datetime("date").String("Last looked").Readonly();
	Strata::FText ErrorMessage = Text("error_message").String("What went wrong").Readonly();
	Strata::FText Note = Text("note").String("Look into it").Readonly();
	// Up to where the mailbox was read: its edition, and the number of the letter that comes next.
	Strata::FInteger Edition = Integer("edition").Default(0).Copy(false).Secret();
	Strata::FInteger NextNumber = Integer("next_number").Default(0).Copy(false).Secret();

	Strata::FConstraint PortInRange = Check("check_port", Strata::FDomain{{"port", ST_GT, 0}, {"port", ST_LT, 65536}}, "A port is a number from 1 to 65535.");

	static constexpr Mail::FServerFields Fields{"server", "port", "encryption", "user", "password", "sealed", "certificate", "imap_host"};

	STRATA_METHOD("_compute_nothing", ComputeNothing)
	void ComputeNothing_Implementation()
	{
		Mail::ShowNoPassword(*this, Fields);
	}
	STRATA_METHOD("_seal_password", KeepPassword)
	void KeepPassword_Implementation()
	{
		Mail::SealTyped(*this, Fields);
	}
	STRATA_METHOD("_compute_has_password", ComputeHasPassword)
	void ComputeHasPassword_Implementation()
	{
		Mail::SayWhetherKept(*this, Fields);
	}
	STRATA_ONCHANGE("_onchange_encryption", OnchangeEncryption, "encryption")
	void OnchangeEncryption_Implementation()
	{
		for (FFetchServer& One : *this)
		{
			One.Port = int64_t{One.Encryption.Get() == "ssl" ? 993 : 143};
		}
	}
	STRATA_METHOD("_compute_signed_in", ComputeSignedIn)
	void ComputeSignedIn_Implementation()
	{
		Mail::SayWhoSignedIn(*this);
	}
	STRATA_METHOD("action_sign_in", SignIn)
	std::string SignIn_Implementation()
	{
		return Mail::SignInFor(*this, Fields);
	}
	STRATA_ONCHANGE("_onchange_provider", OnchangeProvider, "provider_id")
	void OnchangeProvider_Implementation()
	{
		for (FFetchServer& One : *this)
		{
			if (const Strata::FRecordset Provider = One.Sudo().Related("provider_id"); !Provider.IsEmpty() && !Provider.Get("imap_host").AsStr().empty())
			{
				One.Server = Provider.Get("imap_host").AsStr();
				One.Encryption = "ssl";
				One.Port = int64_t{993};
			}
		}
	}
	// Letters are fetched only while there is a mailbox to fetch them from.
	void SwitchFetching() const
	{
		const bool bAny = Strata::Base::SearchCount(Env().Sudo()[_name], Strata::FDomain()) > 0;
		Strata::Base::Write(Env().Sudo().Ref("mail.ir_cron_mail_fetch"), Env().Sudo().Vals({{"active", bAny}}));
	}
	STRATA_METHOD("create", OnCreate)
	Strata::FRecordset OnCreate_Implementation(Strata::FSuper Super, Strata::FVals Vals)
	{
		const Strata::FRecordset Made = Super(Vals);
		SwitchFetching();
		return Made;
	}
	STRATA_METHOD("unlink", OnUnlink)
	bool OnUnlink_Implementation(Strata::FSuper Super)
	{
		const bool bDone = Super();
		SwitchFetching();
		return bDone;
	}
	// Another mailbox is read from its own letters on: one whose server or user really changed. Saved as it was, a
	// mailbox goes on where it was, or what came since the last fetch would be skipped (F49).
	STRATA_METHOD("write", OnWrite)
	bool OnWrite_Implementation(Strata::FSuper Super, Strata::FVals Vals)
	{
		std::vector<st_id> Elsewhere;
		for (uint32_t Index = 0; (Vals.Has("server") || Vals.Has("user")) && Index < Num(); ++Index)
		{
			const Strata::FRecordset One = Sudo()[Index];
			const auto Changes = [&](const char* Field)
			{ return Vals.Has(Field) && Vals.Get(Field).AsStr() != One.Get(Field).AsStr(); };
			if (Changes("server") || Changes("user"))
			{
				Elsewhere.push_back(One.Id());
			}
		}
		const bool bDone = Super(Vals);
		if (!Elsewhere.empty())
		{
			Strata::Base::Write(Env().Sudo()["fetchmail.server"].Browse(Elsewhere.data(), static_cast<uint32_t>(Elsewhere.size())), Env().Vals({{"edition", 0}, {"next_number", 0}}));
		}
		if (Vals.Has("active"))
		{
			SwitchFetching();
		}
		return bDone;
	}

	// Connects and logs in, and fetches nothing. Throws what is wrong.
	STRATA_METHOD("test_connection", TestConnection)
	std::string TestConnection_Implementation();

	// Fetches what has come since the last time from each mailbox, then listens for more for a while where the server says
	// by itself when a letter comes. Run by "Fetch emails", every minute.
	STRATA_METHOD("_cron_fetch", FetchAll)
	void FetchAll_Implementation();
};

// For models a letter can make a record of: Help Desk's tickets, say.
struct FMailAliasMixin : Strata::TModel<FMailAliasMixin>
{
	static constexpr auto _name = "mail.alias.mixin";
	static constexpr auto _description = "Made from emails";
	static constexpr bool _abstract = true;

	// Makes a record of a letter (Mail::FCame) and gives its number; the letter itself becomes its first message after
	// this. `Defaults`: values the address it came to has for new records, as JSON. Runs with every right.
	STRATA_METHOD("_message_new", MessageNew)
	int64_t MessageNew_Implementation(std::string_view Letter, std::string_view Defaults)
	{
		const Mail::FCame Came = Mail::FCame::From(Letter);
		const std::string Title(Mail::Trimmed(Came.Subject));
		Strata::FVals Vals = Env().Vals({{"name", Env().Hold(Title.empty() ? LOCTEXT("NoSubject", "(no subject)").ToString() : Title)}});
		const std::vector<std::string> Links = FieldsWith("->res.partner");
		const bool bHasContact = std::find(Links.begin(), Links.end(), "partner_id") != Links.end();
		const Mail::FDocument Given = Mail::FDocument::parse(Defaults.empty() ? "{}" : Defaults);
		for (const auto& [Field, Value] : Given.items())
		{
			if (!Value.is_number_integer() && !Value.is_string())
			{ // written by whoever set up the alias: a fault of the server's would hide what is wrong
				throw Strata::FError("the alias's default \"" + Field + "\" is neither a whole number nor a text");
			}
			Vals.Set(Field, Value.is_number_integer() ? Strata::FValue(Value.get<int64_t>()) : Strata::FValue(Env().Hold(Value.get<std::string>())));
		}
		const Strata::FRecordset Made = Strata::Base::Create(Env()[Model()], Vals);
		if (const st_id Contact = bHasContact && Came.Partner ? Mail::ContactFor(Made, Came.Address) : 0)
		{ // chosen once the record's company is known; the record is new, so there is no change to note
			const Strata::FContextScope Quietly = Env().WithContext({{"tracking_disable", true}});
			Strata::Base::Write(Made, Env().Vals({{"partner_id", Strata::FValue::Ref(Contact)}}));
		}
		return Made.Id();
	}
	// The record is there and the letter (Mail::FCame) stands on it: the time to say thank you for it, say.
	STRATA_METHOD("_message_made", MessageMade)
	void MessageMade_Implementation(std::string_view)
	{
	}
};

// An address that makes a record of each letter sent to it.
struct FMailAlias : Strata::TModel<FMailAlias>
{
	static constexpr auto _name = "mail.alias";
	static constexpr auto _description = "Email Address";
	static constexpr auto _order = "alias_name";
	static constexpr auto _rec_name = "alias_name";

	Strata::FChar AliasName = Char("alias_name").String("Address").Required().Help("Such as support@example.com. Its letters have to reach the mailbox Strata fetches from.");
	Strata::FSelection AliasModel = Selection("alias_model", {}).ModelsWith("mail.alias.mixin").String("Makes a").Required();
	Strata::FMany2one CompanyId = Many2one("company_id", "res.company").String("Company").Required().DefaultFrom("_default_company").OnDelete(Strata::Cascade);
	Strata::FText AliasDefaults = Text("alias_defaults").Secret(); // values for the new records, as JSON: set by the app the address is for

	Strata::FConstraint OneEach = Unique("alias_unique", {"alias_name"}, "This address makes records already.");

	STRATA_METHOD("_default_company", DefaultCompany)
	Strata::FValue DefaultCompany_Implementation()
	{
		return Strata::FValue::Ref(Env().Company().Id());
	}
	STRATA_CONSTRAINS("_check_address", CheckAddress, "alias_name")
	void CheckAddress_Implementation()
	{
		for (FMailAlias& Alias : *this)
		{
			if (!Mail::Wire::IsAddress(Alias.AliasName.Get()))
			{
				throw Strata::FError(LOCTEXT("NotWhole", "An address is written whole, such as support@example.com."));
			}
		}
	}
};

// Every letter that came in, once, whatever became of it. What was put on a record is read there; only what nobody could
// place is kept and read here, by those who sort it.
struct FMailReceived : Strata::TModel<FMailReceived>
{
	static constexpr auto _name = "mail.received";
	static constexpr auto _description = "Received Email";
	static constexpr auto _order = "id desc";
	static constexpr auto _rec_name = "subject";

	Strata::FChar Subject = Char("subject").Readonly();
	Strata::FChar FromName = Char("from_name").String("Name").Readonly();
	Strata::FChar EmailFrom = Char("email_from").String("From").Readonly().Index();
	Strata::FChar EmailTo = Char("email_to").String("To").Readonly();
	Strata::FText Body = Text("body").String("Text").Readonly();
	Strata::FText Earlier = Text("earlier").String("Earlier letters").Readonly();
	Strata::FMany2many Enclosed = Files("attachment_ids").String("Files").Readonly();
	Strata::FSelection State = Selection("state", {{"unsorted", "To sort"}, {"placed", "Put on a record"}, {"returned", "Sent back"}, {"ignored", "Nothing to do"}, {"aside", "Put aside"}}).Required().Readonly().Index();
	Strata::FText Reason = Text("reason").String("Why it is here").Readonly();
	// A machine wrote it: what is made of it by hand answers it no more than what is made by itself (F52).
	Strata::FBoolean Automatic = Boolean("automatic").String("Written by a machine").Default(false).Readonly();
	Strata::FMany2one SorterId = Many2one("sorter_id", "res.users").String("Sorted by").Readonly().OnDelete(Strata::SetNull);
	// What the person who sorts it chooses.
	Strata::FReference TargetId = Reference("target_id", {}).ModelsWith("mail.thread").String("Put it on");
	Strata::FSelection NewKind = Selection("new_kind", {}).ModelsWith("mail.alias.mixin").String("Or make a new");

	Strata::FChar MessageRef = Char("message_ref").Index().Secret();
	Strata::FChar ResModel = Char("res_model").Secret();
	Strata::FInteger ResId = Integer("res_id").Secret();

	Strata::FRecordRule SortRule = Rule("mail_received_sort_rule", LOCTEXT("RuleToSort", "Only the letters nobody could place, and those the user sorted"), Strata::FDomain{{"state", ST_EQ, "unsorted"}} || Strata::FDomain{{"state", ST_EQ, "aside"}} || Strata::FDomain{{"sorter_id", ST_EQ, Strata::UserId}}).Global();

	// Puts the letter on the record chosen, as a message there.
	STRATA_METHOD("action_place", Place)
	bool Place_Implementation();
	// Makes a record of it, of the kind chosen.
	STRATA_METHOD("action_make", Make)
	bool Make_Implementation();
	STRATA_METHOD("action_put_aside", PutAside)
	bool PutAside_Implementation();
	// Sends it back with a few words that say nobody reads it here.
	STRATA_METHOD("action_return", SendBack)
	bool SendBack_Implementation();

	// The letter as a record is told of it.
	Mail::FCame Came() const;
	// Puts it on this record and keeps only where it went.
	void PutOn(const Strata::FRecordset& Record);
	// Makes a record of it, in the company its address belongs to.
	Strata::FRecordset MakeRecord(const std::string& Kind, const Mail::FCame& Letter, std::string_view Defaults) const;
	// Asks the one who sorts to choose, and that they may do so.
	void RequireSorting() const;
	// Writes the few words that go back to a stranger. False: there is no server to send them through.
	bool QueueReturn() const;
};

// What a letter from outside leaves on the record it belongs to.
struct FMailThreadIn : Strata::TExtend<FMailThreadIn, FMailThread>
{
	// Adds a letter that came in (Mail::FCame) as a comment, with its files, and tells the followers. Gives its number.
	STRATA_METHOD("_message_receive", MessageReceive)
	int64_t MessageReceive_Implementation(std::string_view Letter, Strata::FValue Enclosed)
	{
		const Mail::FCame Came = Mail::FCame::From(Letter);
		const Strata::FEnv Root = Env().Sudo();
		const auto Link = [](st_id Id)
		{
			return Id ? Strata::FValue::Ref(Id) : Strata::FValue();
		};
		const Strata::FRecordset Message = Strata::Base::Create(Root[Model() + ".message"], Root.Vals({{"res_id", Strata::FValue::Ref(Id())},
		                                                                                               {"kind", Mail::Comment},
		                                                                                               {"body", Root.Hold(Came.Text)},
		                                                                                               {"earlier", Root.Hold(Came.Earlier)},
		                                                                                               {"email_from", Root.Hold(Came.Address)},
		                                                                                               {"from_name", Root.Hold(Came.Name)},
		                                                                                               {"partner_id", Link(Came.Partner)},
		                                                                                               {"attachment_ids", Enclosed}}));
		const std::vector<st_id> Followers = Sudo().Related("message_follower_ids").Ids();
		Mail::PutInInboxes(Sudo(), std::set<st_id>(Followers.begin(), Followers.end()), "comment", Message.Id());
		return Message.Id();
	}
};

#undef LOCTEXT_NAMESPACE
