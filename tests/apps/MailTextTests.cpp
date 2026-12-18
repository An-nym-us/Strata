// Texts for emails, written once and used again (apps/mail/MailTemplate.h): who is offered which, how the fields named in them
// are filled in, in whose language, and that a letter shows nothing its writer may not see.
#include "worlds/LetterWorld.h"

#include <base/models/ir_wording.h>

using namespace Strata;

static TMethod<bool(int64_t, int64_t, std::string_view, std::string_view, std::string_view)> SendByItself{"_message_automatic"};

namespace
{
	struct FTextWorld : FOutWorld
	{
		st_id Thanks = 0;
		FTextWorld()
		{
			AsSystem([&](FEnv& Env)
			{
				Thanks = Base::Create(Env["mail.template"], Env.Vals({{"name", "Thanks"}, {"model", "sale.order"}, {"subject", "Order {{name}}"}, {"body", "Dear {{ partner_id.name }},\n{{user_id}} {{t_hint}} {{"}})).Id();
				Base::Create(Env["mail.template"], Env.Vals({{"name", "To a contact"}, {"model", "res.partner"}, {"body", "Hello"}}));
				Base::Create(Env["mail.template"], Env.Vals({{"name", "Old"}, {"model", "sale.order"}, {"body", "Hello"}, {"active", false}}));
				Env.Commit();
			});
		}
		void AddLanguage(const char* Lang, FValue Subject, const char* Body) const
		{
			AsSystem([&](FEnv& Env)
			{
				Base::Create(Env["mail.template.other"], Env.Vals({{"template_id", FValue::Ref(Thanks)}, {"lang", Lang}, {"subject", Subject}, {"body", Body}}));
				Env.Commit();
			});
		}
		// "subject|text", or what was wrong.
		std::string Filled(const Server::FHeaders& Who, st_id Order, const std::vector<st_id>& Partners = {}, st_id Template = 0) const
		{
			const FRemote Answer = Call(Who, "sale.order", {Order}, "message_text", {Template ? Template : Thanks, Partners});
			if (Answer.Status != 200)
			{
				return std::to_string(Answer.Status) + " " + Wrong(Answer.Body);
			}
			const FJsonDoc Text = FJsonDoc::parse(Answer.Body["result"].get<std::string>());
			return Text["subject"].get<std::string>() + "|" + Text["text"].get<std::string>();
		}
	};
} // namespace

static void Tests()
{
	Run("email texts: those of a kind of record are offered on it, and filled in from it", []
	{
		const FTextWorld World;
		CHECK_EQ(World.Receivers(World.AsSal, World.Own)["texts"], FJsonDoc::array({{{"id", World.Thanks}, {"name", "Thanks"}}}));
		CHECK_EQ(World.Filled(World.AsSal, World.Own), "Order O-own|Dear Bob,\nsal \xE2\x80\xA6 {{");
		CHECK(Has(World.Filled(World.AsSal, World.Own, {}, World.Thanks + 1), "not there any more"));                    // one of another kind of record
		CHECK(Has(World.Filled(World.AsSal, World.Own, {}, World.Thanks + 2), "not there any more"));                    // one put away
		CHECK_EQ(On(World.AsSal, "mail.template", "read", {{"ids", {World.Thanks}}, {"fields", {"name"}}}).Status, 404); // the texts themselves are the Settings role's
	});

	Run("email texts: a letter shows nothing its writer may not see", []
	{
		const FTextWorld World;
		World.Write("mail.template", World.Thanks, {{"subject", FValue()}, {"body", "{{t_margin}} {{partner_id.name}}"}});
		World.Write("sale.order", World.Own, {{"t_margin", 2.5}});
		CHECK_EQ(World.Filled(World.AsSal, World.Own), "|\xE2\x80\xA6 Bob");
		CHECK(World.Filled(World.AsAdmin, World.Own).starts_with("|2.5 "));
		CHECK_EQ(World.Filled(World.AsNia, World.Own).substr(0, 3), "404");
	});

	Run("email texts: a letter is in the language of whom it goes to", []
	{
		const FTextWorld World;
		World.AddLanguage("fr", FValue(), "Cher {{partner_id.name}}");
		World.AddLanguage("fr_BE", "Commande {{name}}", "Bonjour {{partner_id.name}}");
		st_id Eve = 0;
		AsSystem([&](FEnv& Env)
		{
			Eve = Base::Create(Env["res.partner"], Env.Vals({{"name", "Eve"}, {"lang", "fr_BE"}})).Id();
			Env.Commit();
		});
		CHECK(Has(World.Filled(World.AsSal, World.Own), "Dear Bob"));
		CHECK_EQ(World.Filled(World.AsSal, World.Own, {World.Partner, Eve}), "Commande O-own|Bonjour Bob"); // the first who has a language
		World.Write("res.partner", World.Partner, {{"lang", "fr_FR"}});
		CHECK_EQ(World.Filled(World.AsSal, World.Own), "Order O-own|Cher Bob");
		CHECK_EQ(World.Filled(World.AsSal, World.Own, {Eve}), "Commande O-own|Bonjour Bob");
		World.AddLanguage("nl_BE", FValue(), "Dag {{partner_id.name}}");
		World.AddLanguage("nl", FValue(), "Beste {{partner_id.name}}"); // whichever was written first
		World.Write("res.partner", World.Partner, {{"lang", "nl_BE"}});
		CHECK_EQ(World.Filled(World.AsSal, World.Own), "Order O-own|Dag Bob");
		World.Write("res.partner", World.Partner, {{"lang", "frx"}}); // not French with a country
		CHECK(Has(World.Filled(World.AsSal, World.Own), "Dear Bob"));
	});

	Run("email texts: one goes out by itself for one record, and not without a text or an address", []
	{
		const FTextWorld World;
		AsSystem([&](FEnv& Env)
		{
			const FRecordset Order = Env["sale.order"].Browse({World.Own});
			CHECK(!SendByItself(Order, World.Thanks + 1000, World.Partner, "Bob", "bob@customer.example", ""));
			CHECK(!SendByItself(Order, World.Thanks, World.Partner, "Bob", "bob", ""));
			const std::vector<st_id> Both{Base::Create(Env["tmail.duo"], Env.Vals({{"name", "one"}})).Id(), Base::Create(Env["tmail.duo"], Env.Vals({{"name", "two"}})).Id()};
			CHECK_ERROR("expected one record", SendByItself(Env["tmail.duo"].Browse(Both), World.Thanks, 0, "Bob", "bob@customer.example", ""));
			CHECK(Base::Search(Env["mail.mail"], FDomain()).IsEmpty());
			CHECK(SendByItself(Order, World.Thanks, World.Partner, "Bob", " bob@customer.example ", ""));
			CHECK_EQ(Base::Search(Env["mail.mail"], FDomain()).Get("kind").AsStr(), "automatic");
		});
	});

	Run("email texts: by themselves only thirty an hour go to addresses nobody here has written to", []
	{
		const FTextWorld World;
		World.SendToBob(); // somebody here has written to Bob
		const auto Sent = [&](const std::string& Address)
		{
			bool bSent = false;
			AsSystem([&](FEnv& Env)
			{
				bSent = SendByItself(Env["sale.order"].Browse({World.Own}), World.Thanks, 0, "", Env.Hold(Address), "");
				Env.Commit();
			});
			return bSent;
		};
		std::vector<st_id> ByThemselves;
		const auto Letters = [&]
		{
			AsSystem([&](FEnv& Env)
			{ ByThemselves = Base::Search(Env["mail.mail"], FDomain{{"kind", ST_EQ, "automatic"}}.OrderBy("id")).Ids(); });
			return ByThemselves.size();
		};
		for (int Nth = 0; Nth < 30; ++Nth)
		{
			CHECK(Sent("made-up" + std::to_string(Nth) + "@stranger.example"));
		}
		CHECK(!Sent("one-more@stranger.example") && Letters() == 30);
		CHECK(Sent("bob@customer.example") && Letters() == 31);
		PutRaw("mail_mail", ByThemselves.at(0), "create_date", FValue(Now().AddSeconds(-3601))); // an hour later one of them counts no more
		CHECK(Sent("one-more@stranger.example") && !Sent("yet-another@stranger.example"));
	});

	Run("email texts: there is no example of records its reader may not open, or of an app that is gone", []
	{
		const FTextWorld World;
		AsSystem([&](FEnv& Env)
		{
			const st_id Role = Env.Ref("base.group_system").Id();
			Base::Write(Env["res.users"].Browse({World.Nia}), Env.Vals({{"group_ids", FValue::Ids({Role})}}));
			Env.Commit();
		});
		const auto Example = [&](const Server::FHeaders& Who)
		{
			const FRemote Answer = On(Who, "mail.template", "read", {{"ids", {World.Thanks}}, {"fields", {"example"}}});
			CHECK_EQ(Answer.Status, 200);
			return Answer.Body["records"][0]["example"];
		};
		CHECK(Example(LogIn("nia", NiaPw)).is_null());
		CHECK(!Example(World.AsAdmin).is_null());
		PutRaw("mail_template", World.Thanks, "model", "gone.model");
		CHECK(Example(World.AsAdmin).is_null());
	});

	Run("email texts: only fields there are can be named, and the example reads as the latest record does", []
	{
		const FTextWorld World;
		AsSystem([&](FEnv& Env)
		{
			const FRecordset Thanks = Env["mail.template"].Browse({World.Thanks});
			const FRecordset Latest = Base::Search(Env["sale.order"], FDomain{}.OrderBy("id desc").Limit(1));
			CHECK(Thanks.Get("example").AsStr().starts_with("Order " + std::string(Latest.Get("name").AsStr()) + "\n\nDear "));
			Base::Write(Thanks, Env.Vals({{"subject", FValue()}}));
			CHECK(Thanks.Get("example").AsStr().starts_with(std::string(Base::DisplayName(Latest)) + "\n\nDear "));
			CHECK(Base::Search(Env["tmail.ticket"], FDomain()).IsEmpty());
			CHECK(Base::Create(Env["mail.template"], Env.Vals({{"name", "None yet"}, {"model", "tmail.ticket"}, {"body", "Hello"}})).Get("example").IsNull());
			const FRecordset Admin = Env.Ref("base.user_admin");
			CHECK(!Admin.Sudo().Get("password").AsStr().empty());
			CHECK(Base::Worded(Admin.Sudo(), "password").empty()); // also for the system, which fills letters that go by themselves
			CHECK(!Base::Worded(Admin.Sudo(), "login").empty());
			Env.Commit();
		});
		for (const char* Text : {"{{no_such}}", "{{}}", "{{partner_id.no_such}}", "{{user_id.password}}"})
		{
			for (const char* Field : {"subject", "body"})
			{
				CHECK_ERROR("names a field there is not", World.Write("mail.template", World.Thanks, {{Field, Text}}));
			}
			CHECK_ERROR("names a field there is not", World.AddLanguage("de", FValue(), Text));
			CHECK_ERROR("names a field there is not", World.AddLanguage("de", Text, "Hallo"));
		}
	});

	Run("email texts: by themselves ten go to one address in two hours, and the eleventh not", []
	{
		const FTextWorld World;
		World.SendToBob(); // somebody here has written to Bob
		const auto Sent = [&](const std::string& Address)
		{
			bool bSent = false;
			AsSystem([&](FEnv& Env)
			{
				bSent = SendByItself(Env["sale.order"].Browse({World.Own}), World.Thanks, 0, "", Env.Hold(Address), "");
				Env.Commit();
			});
			return bSent;
		};
		for (int Nth = 0; Nth < 10; ++Nth)
		{
			CHECK(Sent("bob@customer.example"));
		}
		CHECK(!Sent("bob@customer.example"));
	});

	Run("email texts: by themselves nothing goes out when the company has no address to send from", []
	{
		const FTextWorld World;
		AsSystem([](FEnv& Env)
		{
			Env.SetSetting("mail_from", "");
			Env.Commit();
		});
		AsSystem([&](FEnv& Env)
		{
			CHECK(!SendByItself(Env["sale.order"].Browse({World.Own}), World.Thanks, 0, "", "bob@customer.example", ""));
			CHECK(Base::Search(Env["mail.mail"], FDomain()).IsEmpty());
		});
	});
}

static const FArea GArea("email texts", {}, []
{ Tests(); });
