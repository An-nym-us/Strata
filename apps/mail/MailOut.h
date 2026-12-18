// Letters on their way out (mail.mail, Odoo's name): one for each person a message goes to by email, written when the
// message is, and handed to a mail server some seconds later, so that it can be taken back until then. The server's own
// work does that ("Send emails"), one letter after the other: each is marked as under way before it is handed over, so a
// server that stops in the middle never sends one twice.
#pragma once
#include "MailServer.h"
#include <base/models/ir_attachment.h>
#include <base/models/ir_cron.h>

#include <mail/wire/Mime.h>

#include <map>
#include <memory>
#include <string>
#include <vector>

#define LOCTEXT_NAMESPACE "Mail"

namespace Mail
{

	inline constexpr int UndoSeconds = 10;

	// To whom a letter goes: a contact, a colleague, or an address that is neither.
	struct FReceiver
	{
		std::string Name, Address;
		st_id Partner = 0, User = 0;
	};

	// In whose name letters go out, and through which mailbox; 0: through the company's server.
	struct FSender
	{
		std::string Name, Address, ReplyTo;
		st_id Mailbox = 0;
	};

	// What the letters of one message have in common.
	struct FWords
	{
		std::string_view Kind, Reason; // "customer", "automatic" when nobody wrote it, or "colleague" and why they are told
		std::string Subject, Body, Page;
		std::string Answers = {}; // the name of the letter it answers, where that is none of ours
		bool bToStranger = false; // it goes out by itself, to an address nobody here has written to
	};

	// The company a record is of; that of the work being done when it is of none.
	inline Strata::FRecordset CompanyOf(const Strata::FRecordset& Record)
	{
		const std::vector<std::string> Links = Record.Sudo().FieldsWith("->res.company");
		const bool bOfOne = std::find(Links.begin(), Links.end(), "company_id") != Links.end();
		const Strata::FRecordset Own = bOfOne ? Record.Sudo().Related("company_id") : Record.Env().Sudo().Company();
		return Own.IsEmpty() ? Record.Env().Sudo().Company() : Own;
	}

	// The address a company's letters come from; empty when none is set.
	inline std::string AddressOf(const Strata::FRecordset& Company)
	{
		const Strata::FEnv Root = Company.Env().Sudo();
		const Strata::FContextScope Scope = Root.WithCompany(Company);
		return std::string(Trimmed(Root.Setting("mail_from").AsStr()));
	}

	// The first server that sends for an address; none when there is none.
	inline Strata::FRecordset ServerFor(const Strata::FEnv& Env, std::string_view Address)
	{
		const Strata::FRecordset Servers = Env.Sudo()["ir.mail_server"];
		for (const Strata::FRecordset Server : Strata::Base::Search(Servers, Strata::FDomain()))
		{
			if (Strata::Cast<FIrMailServer>(Server).SendsFor(Address))
			{
				return Server;
			}
		}
		return Servers;
	}

	// Where answers are to go: to whoever wrote, and to the mailbox Strata reads, which puts them on the record.
	inline std::string AnswersTo(const Strata::FEnv& Root, const std::string& Writer)
	{
		const Strata::FRecordset Mailbox = Strata::Base::Search(Root["fetchmail.server"], Strata::FDomain().Limit(1));
		const std::string Read(Mailbox.IsEmpty() ? std::string_view() : Trimmed(Mailbox.Get("email").AsStr()));
		const std::string Own = Wire::IsAddress(Writer) && Writer != Read ? Writer : "";
		return Own + (Own.empty() || Read.empty() ? "" : ", ") + Read;
	}

	// The company's address as a sender: only one that is an address, and that a mail server sends for (F65). Else empty.
	inline std::string SendingAddress(const Strata::FEnv& Root, const std::string& Address)
	{
		return Wire::IsAddress(Address) && !ServerFor(Root, Address).IsEmpty() ? Address : "";
	}

	// In whose name the user's letters about a record go out. Their own mailbox first; for what Strata tells colleagues
	// always the company's address. No address: none can be sent.
	inline FSender SenderOf(const Strata::FRecordset& Record, bool bOwnMailbox)
	{
		const Strata::FEnv Root = Record.Env().Sudo();
		const Strata::FRecordset Author = Root["res.users"].Browse({Record.Env().Uid()}), Company = CompanyOf(Record);
		const std::string Name(Author.Get("name").AsStr());
		const Strata::FRecordset Own = Strata::Cast<FMailMailbox>(Record.Env()["mail.mailbox"]).ConnectedMailbox();
		if (bOwnMailbox && !Own.IsEmpty())
		{
			const std::string Address(Own.Get("email").AsStr()), Answers = AnswersTo(Root, Address);
			return {Name, Address, Answers == Address ? "" : Answers, Own.Id()};
		}
		const std::string Address = AddressOf(Company), Answers(Trimmed(Author.Get("email").AsStr()));
		return {Name + " (" + std::string(Company.Get("name").AsStr()) + ")", SendingAddress(Root, Address), AnswersTo(Root, Answers)};
	}

	// In the name of a company itself, for what goes out without anybody writing it. No address: none can be sent.
	inline FSender CompanySender(const Strata::FRecordset& Company)
	{
		const std::string Address = AddressOf(Company);
		const Strata::FEnv Root = Company.Env().Sudo();
		return {std::string(Company.Get("name").AsStr()), SendingAddress(Root, Address), AnswersTo(Root, "")};
	}

	inline Strata::TMethod<bool(int64_t, int64_t, std::string_view, std::string_view, std::string_view)> SendAutomatic{"_message_automatic"}; // MailWrite.h

	// Something to press in a letter: what stands on it, and where it leads.
	struct FButton
	{
		std::string Name, Address;
	};

	// A letter as a page: what was written, the buttons, and below them, smaller, who wrote it or what it is about.
	inline std::string PageOf(std::string_view Written, std::string_view Below, const std::vector<FButton>& Buttons = {})
	{
		std::string Out = R"(<div style="font-family:Arial,Helvetica,sans-serif;font-size:14px;line-height:1.5;color:#1f2430">)" + Wire::HtmlOfText(Written);
		for (const FButton& Button : Buttons)
		{
			Out += R"(<a style="display:inline-block;margin:0 8px 8px 0;padding:8px 16px;border-radius:6px;background:#4f46e5;color:#ffffff;text-decoration:none" href=")" + Wire::EscapeHtml(Button.Address) + "\">" + Wire::EscapeHtml(Button.Name) + "</a>";
		}
		Out += Below.empty() ? "" : R"(<p style="color:#5b6170">)" + Wire::HtmlOfText(Below) + "</p>";
		return Out + "</div>";
	}

} // namespace Mail

struct FMailMail : Strata::TModel<FMailMail>
{
	static constexpr auto _name = "mail.mail";
	static constexpr auto _description = "Outgoing Email";
	static constexpr auto _order = "id desc";
	static constexpr auto _rec_name = "email_to";
	static constexpr bool _by_code = true;

	// What it is about, and what it says: for nobody to read here, not even an administrator, who may have no business
	// with the record. On the record itself those who may open it see its messages.
	Strata::FChar ResModel = Char("res_model").String("Model").Required().Index().Secret();
	Strata::FInteger ResId = Integer("res_id").String("Record").Required().Index().Secret();
	Strata::FInteger MessageId = Integer("message_id").String("Message").Index().Secret();
	Strata::FChar Subject = Char("subject").Secret();
	Strata::FText Body = Text("body").Secret();
	Strata::FText Page = Text("page").Secret();
	Strata::FChar MessageRef = Char("message_ref").String("Name of the letter").Required().Index().Secret();
	Strata::FText References = Text("references").Secret();
	Strata::FInteger Takes = Integer("takes").Default(0).Secret(); // how often somebody took it, to send it or to take it back

	Strata::FChar Reason = Char("reason").Secret(); // of one to a colleague: why they are told, as in mail.notification
	// It went out by itself to an address nobody here had written to: of those only so many go out an hour (MailWrite.h).
	Strata::FBoolean ToStranger = Boolean("to_stranger").Default(false).Secret();

	Strata::FSelection Kind = Selection("kind", {{"customer", "To a customer"}, {"automatic", "To a customer, by itself"}, {"colleague", "To a colleague"}, {"returned", "Sent back"}, {"password", "A link to choose a password"}}).Required();
	Strata::FMany2one AuthorId = Many2one("author_id", "res.users").String("Written by").OnDelete(Strata::SetNull);
	Strata::FMany2one PartnerId = Many2one("partner_id", "res.partner").String("Contact").OnDelete(Strata::SetNull).Index();
	Strata::FMany2one UserId = Many2one("user_id", "res.users").String("Colleague").OnDelete(Strata::Cascade);
	Strata::FMany2one MailboxId = Many2one("mailbox_id", "mail.mailbox").String("Own mailbox").OnDelete(Strata::SetNull);
	Strata::FBoolean Own = Boolean("own").String("From the writer's own mailbox").Default(false);
	Strata::FChar FromName = Char("from_name").String("Sender");
	Strata::FChar EmailFrom = Char("email_from").String("From").Required();
	Strata::FChar ReplyTo = Char("reply_to").String("Answers go to");
	Strata::FChar ToName = Char("to_name").String("Name");
	Strata::FChar EmailTo = Char("email_to").String("To").Required();
	Strata::FSelection State = Selection("state", {{"outgoing", "Waiting"}, {"sent", "Sent"}, {"exception", "Not sent"}}).Required().Default("outgoing").Index();
	Strata::FDatetime SendAt = Datetime("send_at").String("Goes out").Required().Index();
	Strata::FInteger Tries = Integer("tries").String("Tried").Default(0);
	Strata::FText FailureReason = Text("failure_reason").String("What went wrong");

	// Those that surely did not go out are tried again, from now on. One that may have arrived, or is being sent at this
	// moment, is left as it is (`takes` is not 0): sent again, it could reach its readers twice (F64).
	STRATA_METHOD("retry", Retry)
	bool Retry_Implementation()
	{
		CheckAccess(Strata::EPerm::Write);
		const Strata::FRecordset Failed = Strata::Base::Search(Sudo(), Strata::FDomain{{"id", ST_IN, Strata::FValue::Ids(Ids())}, {"state", ST_EQ, "exception"}, {"takes", ST_EQ, int64_t{0}}});
		if (Failed.IsEmpty() && Strata::Base::SearchCount(Sudo(), Strata::FDomain{{"id", ST_IN, Strata::FValue::Ids(Ids())}, {"state", ST_EQ, "exception"}}) > 0)
		{
			throw Strata::FError(LOCTEXT("MayHaveArrived", "It may have arrived already, so it is not sent again: if it did not, write it anew."));
		}
		Strata::Base::Write(Failed, Env().Vals({{"state", "outgoing"}, {"takes", 0}, {"tries", 0}, {"failure_reason", Strata::FValue()}, {"send_at", Strata::Now()}}));
		WakeAt(Strata::Now());
		return true;
	}

	// Tells one person in their inbox what the letter is about, or that it did not arrive.
	void PutInInboxOf(st_id User, std::string_view Why) const
	{
		const Strata::FEnv Root = Env().Sudo();
		const Strata::FRecordset Letter = Sudo();
		if (User > 1)
		{ // the system reads no inbox
			Strata::Base::Create(Root["mail.notification"], Root.Vals({{"user_id", Strata::FValue::Ref(User)}, {"res_model", Letter.Get("res_model")}, {"res_id", Letter.Get("res_id")}, {"message_id", Letter.Get("message_id")}, {"reason", Root.Hold(Why)}, {"author_id", Letter.Get("author_id")}}));
		}
	}

	// Has the letters of that moment sent then.
	void WakeAt(Strata::FDatetimeValue At) const
	{
		Strata::Base::RunAt(Env().Sudo().Ref("mail.ir_cron_mail_send"), At);
	}

	// Writes the letters of one message, one for each receiver, to go out in some seconds.
	void Queue(const Strata::FRecordset& Record, st_id Message, const Mail::FSender& Sender, const std::vector<Mail::FReceiver>& To, const Mail::FWords& Words) const
	{
		const Strata::FEnv Root = Env().Sudo();
		const Strata::FDatetimeValue At = Strata::Now().AddSeconds(Mail::UndoSeconds);
		const auto Link = [](st_id Id)
		{
			return Id > 0 ? Strata::FValue::Ref(Id) : Strata::FValue();
		};
		std::vector<Strata::FVals> Rows;
		for (const Mail::FReceiver& One : To)
		{
			Rows.push_back(Root.Vals({{"res_model", Root.Hold(Record.Model())},
			                          {"res_id", Record.Id()},
			                          {"message_id", Message},
			                          {"kind", Root.Hold(Words.Kind)},
			                          {"reason", Root.Hold(Words.Reason)},
			                          {"to_stranger", Words.bToStranger},
			                          {"subject", Root.Hold(Words.Subject)},
			                          {"body", Root.Hold(Words.Body)},
			                          {"page", Root.Hold(Words.Page)},
			                          {"author_id", Link(Env().Uid())},
			                          {"message_ref", Root.Hold(Mail::Wire::MakeMessageId(Sender.Address))},
			                          {"references", Root.Hold(Words.Answers.empty() ? Earlier(Record, One.Address) : Words.Answers + " ")},
			                          {"mailbox_id", Link(Sender.Mailbox)},
			                          {"own", Sender.Mailbox != 0},
			                          {"from_name", Root.Hold(Sender.Name)},
			                          {"email_from", Root.Hold(Sender.Address)},
			                          {"reply_to", Root.Hold(Sender.ReplyTo)},
			                          {"partner_id", Link(One.Partner)},
			                          {"user_id", Link(One.User)},
			                          {"to_name", Root.Hold(One.Name)},
			                          {"email_to", Root.Hold(One.Address)},
			                          {"send_at", At}}));
		}
		Root["mail.mail"].CreateMany(Rows);
		WakeAt(At);
	}

	// Sends what is due, until nothing is. Run by "Send emails".
	STRATA_METHOD("_cron_send", SendDue)
	void SendDue_Implementation();

	// Tells colleagues by email what would otherwise stand in their inbox: those who chose that, who have an address, and
	// who may open the record, for a letter says what the message says. Gives who was told; the others' inbox has it.
	STRATA_METHOD("_tell_colleagues", TellColleagues)
	std::string TellColleagues_Implementation(std::string_view Of, int64_t Record, int64_t Message, std::string_view Reason, Strata::FValue People);

private:
	// The last letters about a record to an address: mail programs show the new one under them.
	std::string Earlier(const Strata::FRecordset& Record, std::string_view Address) const
	{
		std::string Out;
		for (const Strata::FRecordset One : Strata::Base::Search(Sudo(), Strata::FDomain{{"res_model", ST_EQ, Env().Hold(Record.Model())}, {"res_id", ST_EQ, Record.Id()}, {"email_to", ST_EQ, Env().Hold(Address)}}.Limit(10)))
		{
			Out.insert(0, std::string(One.Get("message_ref").AsStr()) + " ");
		}
		return Out;
	}
};

// Users get the links to choose a password by mail (src/login/PasswordLinks.cpp): an invitation, or one for who forgot theirs.
struct FMailUsers : Strata::TExtend<FMailUsers, Strata::FResUsers>
{
	// The letter goes out in the name of the user's company, to their own address. False when there is none of either, and
	// whoever asked passes the link on themselves.
	STRATA_METHOD("_send_password_link", SendPasswordLink)
	bool SendPasswordLink_Implementation(Strata::FSuper Super, std::string_view Address, std::string_view Kind);
	STRATA_METHOD("_sends_password_links", SendsPasswordLinks)
	bool SendsPasswordLinks_Implementation(Strata::FSuper Super);
};

#undef LOCTEXT_NAMESPACE
