// The Help Desk: a letter that becomes a ticket and is thanked for, who is given it, the promises about time, the rating a
// customer gives without a login, silent tickets, and who sees what.
#include "worlds/LetterWorld.h"

#include <functional>
#include <helpdesk/HelpdeskTicket.h>

using namespace Strata;

// What an app beneath the Help Desk does with a record made of a letter: it notes whose letter it was.
static FStrings GMadeOfLetters;
// Outside the unnamed namespace: clang counts the method its macro makes there as unused.
struct FLetterNoted : TModel<FLetterNoted>
{
	static constexpr auto _inherit = "mail.alias.mixin";

	STRATA_METHOD("_message_made", NoteMade)
	void NoteMade_Implementation(FSuper Super, std::string_view Letter)
	{
		Super(Letter);
		GMadeOfLetters.push_back(Mail::FCame::From(Letter).Address);
	}
};

namespace
{
	using FValues = std::initializer_list<std::pair<std::string_view, FValue>>;

	TMethod<void()> CloseSilentTickets{"_cron_close_silent"};
	TMethod<void()> CheckTimePromises{"_cron_check_promises"};
	TMethod<void(std::string_view, std::string_view)> TakeRatingAnswer{"_open_answer"};

	// A company with email whose Help Desk has the team the app came with. `Sal` and `Sam` use the Help Desk.
	struct FDeskWorld : FInWorld
	{
		st_id Team = 0;
		FDeskWorld()
			: FInWorld({"sale", "thide", "tmail", "tnoted", "helpdesk"})
		{
			GMadeOfLetters.clear();
			AsSystem([&](FEnv& Env)
			{
				Team = Env.Ref("helpdesk.helpdesk_team1").Id();
				const st_id Role = Env.Ref("helpdesk.group_helpdesk_user").Id();
				Base::Write(Env["res.users"].Browse({Sal, Sam}), Env.Vals({{"group_ids", FValue::Ids(&Role, 1, ST_IDS_ADD)}}));
				Base::Write(Env["helpdesk.team"].Browse({Team}), Env.Vals({{"alias_name", "support@house.example"}, {"resource_calendar_id", FValue()}}));
				Cast<FIrConfigParameter>(Env["ir.config_parameter"]).SetParam("web.base.url", "https://erp.example.com");
				Env.Commit();
			});
		}
		static st_id Stage(const char* Name)
		{
			st_id Out = 0;
			AsSystem([&](FEnv& Env)
			{ Out = Env.Ref(std::string("helpdesk.stage_") + Name).Id(); });
			return Out;
		}
		static st_id Make(const char* Model, FValues Values)
		{
			st_id Out = 0;
			AsSystem([&](FEnv& Env)
			{
				Out = Base::Create(Env[Model], Env.Vals(Values)).Id();
				Env.Commit();
			});
			return Out;
		}
		st_id Ticket(FValues More = {}) const
		{
			st_id Out = 0;
			AsSystem([&](FEnv& Env)
			{
				FVals Vals = Env.Vals(More);
				Vals.Set("name", "It does not work");
				if (!Vals.Has("team_id"))
				{
					Vals.Set("team_id", FValue::Ref(Team));
				}
				Out = Base::Create(Env["helpdesk.ticket"], Vals).Id();
				Env.Commit();
			});
			return Out;
		}
		void Move(st_id TicketId, const char* To) const
		{
			Write("helpdesk.ticket", TicketId, {{"stage_id", FValue::Ref(Stage(To))}});
		}
		static std::string Of(const char* Model, st_id Id, const char* Field)
		{
			std::string Out;
			AsSystem([&](FEnv& Env)
			{ Out = Base::Worded(Env[Model].Browse({Id}), Field); });
			return Out;
		}
		static st_id Link(const char* Model, st_id Id, const char* Field)
		{
			st_id Out = 0;
			AsSystem([&](FEnv& Env)
			{ Out = Env[Model].Browse({Id}).Related(Field).Id(); });
			return Out;
		}
		static std::string Of(st_id TicketId, const char* Field)
		{
			return Of("helpdesk.ticket", TicketId, Field);
		}
		static st_id Latest(const char* Model = "helpdesk.ticket")
		{
			st_id Out = 0;
			AsSystem([&](FEnv& Env)
			{ Out = Base::Search(Env[Model], FDomain().OrderBy("id desc").Limit(1)).Id(); });
			return Out;
		}
		// What left for customers since the last time this was asked.
		std::vector<Mail::Wire::FLetter> Sent()
		{
			Deliver();
			std::vector<Mail::Wire::FLetter> Out;
			const auto All = Office.Taken();
			for (; Seen < All.size(); ++Seen)
			{
				Out.push_back(All[Seen].Letter());
			}
			return Out;
		}
		size_t Seen = 0;
	};

	// How long before now, in hours, as a moment.
	FDatetimeValue Ago(double Hours)
	{
		return Now().AddSeconds(-3600 * Hours);
	}
} // namespace

STRATA_STATIC_APP(AppTnoted, "tnoted", "1.0", "mail")
{
	App.Register<FLetterNoted>();
}

static void LetterTests()
{
	Run("helpdesk: a letter to a team's address is a ticket, and its writer is thanked once, in an answer to it", []
	{
		FDeskWorld World;
		World.Comes(World.Letter("Dora <Dora@outside.example>", "The printer smokes", "Please help", "support@house.example"));
		const st_id Ticket = World.Latest();
		CHECK_EQ(World.Of(Ticket, "name"), "The printer smokes");
		CHECK_EQ(World.Of(Ticket, "team_id"), "Customer Care");
		CHECK_EQ(World.Of(Ticket, "stage_id"), "New");
		CHECK_EQ(World.Of(Ticket, "partner_name") + "|" + World.Of(Ticket, "partner_email") + "|" + World.Of(Ticket, "partner_id"), "Dora|dora@outside.example|");
		const std::string Number = World.Of(Ticket, "ticket_ref");
		CHECK_EQ(Number, "00001");
		const auto Sent = World.Sent();
		CHECK_EQ(Sent.size(), 1u);
		CHECK(Sent[0].To.at(0).Address == "dora@outside.example" && Sent[0].To[0].Name == "Dora" && Sent[0].From.Address == House);
		CHECK_EQ(Sent[0].Subject, "The printer smokes (#00001)");
		CHECK(Has(Sent[0].Text, "Its number is 00001.") && Has(Sent[0].Text, "Customer Care"));
		CHECK(Sent[0].bAutomatic);
		CHECK(Sent[0].References.size() == 1 && Has(Sent[0].References[0], "@outside.example"));
		CHECK_EQ(GMadeOfLetters, FStrings{"dora@outside.example"}); // whatever else is done with a new record still is
		// Her answer to it goes on the same ticket, and is not thanked for.
		auto Answer = World.Letter("dora@outside.example", "Re: The printer smokes", "It burns now");
		Answer.References = {Sent[0].MessageId};
		World.Comes(Answer);
		CHECK_EQ(World.Latest(), Ticket);
		CHECK(World.Sent().empty());
		AsSystem([&](FEnv& Env)
		{
			std::string Said;
			for (const FRecordset One : Base::Search(Env["helpdesk.ticket.message"], FDomain{{"res_id", ST_EQ, FValue::Ref(Ticket)}, {"kind", ST_EQ, "comment"}}.OrderBy("id")))
			{
				Said += std::string(One.Get("body").AsStr()).substr(0, 11) + "|";
			}
			CHECK_EQ(Said, "Please help|Hello,\n\nWe |It burns no|");
		});
	});

	Run("helpdesk: a machine is never thanked, a known customer is, in their language", []
	{
		FDeskWorld World;
		auto FromMachine = World.Letter("robot@outside.example", "Away", "I am away", "support@house.example");
		FromMachine.bAutomatic = true;
		World.Comes(FromMachine);
		CHECK_EQ(World.Of(World.Latest(), "name"), "Away");
		CHECK(World.Sent().empty());
		World.Make("mail.template.other", {{"template_id", FValue::Ref(World.Link("helpdesk.stage", World.Stage("new"), "template_id"))}, {"lang", "fr"}, {"subject", "Merci"}, {"body", "Bonjour"}});
		World.Write("res.partner", World.Partner, {{"lang", "fr"}});
		World.Comes(World.Letter("bob@customer.example", "A question", "Why?", "support@house.example"));
		CHECK_EQ(World.Of(World.Latest(), "partner_id") + "|" + World.Of(World.Latest(), "partner_name") + "|" + World.Of(World.Latest(), "partner_email"), "Bob|Bob|bob@customer.example");
		const auto Sent = World.Sent();
		CHECK(Sent.size() == 1 && Sent[0].Subject == "Merci" && Sent[0].Text == "Bonjour");
		// One somebody makes by hand is thanked for as well, when there is an address.
		World.Ticket({{"partner_id", FValue::Ref(World.Partner)}});
		CHECK_EQ(World.Sent().size(), 1u);
		World.Ticket();
		World.Ticket({{"partner_email", "not an address"}});
		CHECK(World.Sent().empty());
	});

	Run("helpdesk: of the contacts with a writer's address, a ticket takes one of its own company's, never another's", []
	{
		FDeskWorld World;
		const st_id Elsewhere = World.Make("res.company", {{"name", "Elsewhere"}, {"currency_id", FValue::Ref(World.Link("res.company", World.Company, "currency_id"))}});
		World.Write("res.partner", World.Partner, {{"company_ids", FValue::Ids(std::vector<st_id>{Elsewhere})}});
		World.Comes(World.Letter("bob@customer.example", "Only theirs", "Why?", "support@house.example"));
		CHECK_EQ(World.Of(World.Latest(), "name"), "Only theirs");
		CHECK_EQ(World.Of(World.Latest(), "partner_id") + "|" + World.Of(World.Latest(), "partner_email"), "|bob@customer.example");
		World.Make("res.partner", {{"name", "Bob Here"}, {"email", "bob@customer.example"}, {"company_ids", FValue::Ids(std::vector<st_id>{World.Company})}});
		World.Comes(World.Letter("bob@customer.example", "Ours", "Why?", "support@house.example"));
		CHECK_EQ(World.Of(World.Latest(), "name") + "|" + World.Of(World.Latest(), "partner_id"), "Ours|Bob Here");
	});

	Run("helpdesk: that the letter a ticket sent came back is seen among the letters", []
	{
		FDeskWorld World;
		World.Ticket({{"partner_email", "dora@outside.example"}});
		const auto Sent = World.Sent();
		CHECK_EQ(World.Letters(), FStrings{"sent 1 "});
		World.Box.Put("From: MAILER-DAEMON@outside.example\r\nTo: mail@house.example\r\nSubject: Undelivered\r\nMessage-ID: <back@outside.example>\r\nReturn-Path: <>\r\nContent-Type: multipart/report; boundary=b\r\n\r\n--b\r\nContent-Type: text/plain\r\n\r\nNo such person here.\r\n--b\r\nContent-Type: message/rfc822\r\n\r\nMessage-ID: " + Sent.at(0).MessageId + "\r\nSubject: x\r\n\r\nHello\r\n--b--\r\n");
		World.Fetch();
		CHECK_EQ(World.Letters(), FStrings{"exception 1 It came back: No such person here."});
		AsSystem([](FEnv& Env)
		{ CHECK_EQ(Base::SearchCount(Env["mail.notification"], FDomain{{"user_id", ST_EQ, FValue::Ref(1)}}), 0); }); // nobody wrote it, and the system reads no inbox
	});

	Run("helpdesk: a letter somebody sorts becomes a ticket only for one who may make tickets, and is thanked for", []
	{
		FDeskWorld World;
		AsSystem([&](FEnv& Env)
		{
			const st_id Sorter = Env.Ref("mail.group_mail_sorter").Id();
			Base::Write(Env["res.users"].Browse({World.Sal, World.Nia}), Env.Vals({{"group_ids", FValue::Ids(&Sorter, 1, ST_IDS_ADD)}}));
			Env.Commit();
		});
		World.Comes(World.Letter("bob@customer.example", "A question", "Why?"));
		const st_id Letter = World.Latest("mail.received");
		World.Write("mail.received", Letter, {{"new_kind", "helpdesk.ticket"}});
		CHECK(World.Call(LogIn("nia", NiaPw), "mail.received", {Letter}, "action_make").Status >= 400);
		CHECK_EQ(World.Latest(), 0);
		CHECK(World.Sent().empty());
		CHECK_EQ(World.Call(LogIn("sal", SalPw), "mail.received", {Letter}, "action_make").Status, 200);
		CHECK_EQ(World.Of(World.Latest(), "name"), "A question");
		const auto Sent = World.Sent();
		CHECK(Sent.size() == 1 && Sent[0].To.at(0).Address == "bob@customer.example" && Has(Sent[0].Text, "Its number is"));
		// A machine's letter made into a ticket by hand is not answered either (F52).
		auto FromMachine = World.Letter("bob@customer.example", "Away", "I am away"); // a known address: a stranger's is ignored
		FromMachine.bAutomatic = true;
		World.Comes(FromMachine);
		const st_id Machines = World.Latest("mail.received");
		World.Write("mail.received", Machines, {{"new_kind", "helpdesk.ticket"}});
		CHECK_EQ(World.Call(LogIn("sal", SalPw), "mail.received", {Machines}, "action_make").Status, 200);
		CHECK_EQ(World.Of(World.Latest(), "name"), "Away");
		CHECK(World.Sent().empty()); // what was sent before was taken above
	});

	Run("helpdesk: one address gets ten letters in two hours at the most, should two machines write to each other", []
	{
		FDeskWorld World;
		for (int Count = 0; Count < 12; ++Count)
		{
			World.Ticket({{"partner_email", "loop@outside.example"}});
		}
		World.Ticket({{"partner_email", "other@outside.example"}});
		CHECK_EQ(World.Sent().size(), 11u);
		CHECK_EQ(World.Of(World.Latest(), "ticket_ref"), "00013");
	});

	Run("helpdesk: without an address to send from, tickets are made and nobody is written to", []
	{
		FDeskWorld World;
		AsSystem([](FEnv& Env)
		{
			Env.SetSetting("mail_from", "");
			Env.Commit();
		});
		World.Ticket({{"partner_email", "dora@outside.example"}});
		CHECK(World.Letters().empty());
	});

	Run("helpdesk: a team's address is kept with it: changed, taken away, and gone with the team", []
	{
		FDeskWorld World;
		const auto Addresses = []
		{
			std::string Out;
			AsSystem([&](FEnv& Env)
			{
				for (const FRecordset One : Base::Search(Env["mail.alias"], FDomain().OrderBy("id")))
				{
					Out += std::string(One.Get("alias_name").AsStr()) + " " + std::string(One.Get("alias_defaults").AsStr()) + " " + std::string(One.Related("company_id").Get("name").AsStr()) + "|";
				}
			});
			return Out;
		};
		const std::string Ends = " {\"team_id\": " + std::to_string(World.Team) + "} My Company|";
		CHECK_EQ(Addresses(), "support@house.example" + Ends);
		World.Write("helpdesk.team", World.Team, {{"alias_name", " help@house.example "}});
		CHECK_EQ(Addresses(), "help@house.example" + Ends);
		// Changed among the addresses themselves it stays so, whatever else is changed on the team.
		World.Write("mail.alias", World.Link("helpdesk.team", World.Team, "alias_id"), {{"alias_name", "aid@house.example"}});
		World.Write("helpdesk.team", World.Team, {{"use_rating", true}});
		CHECK_EQ(Addresses(), "aid@house.example" + Ends);
		World.Write("helpdesk.team", World.Team, {{"name", "Care"}, {"alias_name", FValue()}});
		CHECK_EQ(Addresses(), "");
		const st_id Other = World.Make("helpdesk.team", {{"name", "Second"}, {"alias_name", "second@house.example"}});
		CHECK_EQ(Addresses(), "second@house.example {\"team_id\": " + std::to_string(Other) + "} My Company|");
		const st_id Elsewhere = World.Make("res.company", {{"name", "Elsewhere"}, {"currency_id", FValue::Ref(World.Link("res.company", World.Company, "currency_id"))}});
		World.Write("helpdesk.team", Other, {{"company_id", FValue::Ref(Elsewhere)}});
		CHECK(Has(Addresses(), "second@house.example") && Has(Addresses(), "Elsewhere"));
		AsSystem([&](FEnv& Env)
		{
			CHECK_EQ(Env["helpdesk.team"].Browse({Other}).Related("stage_ids").Num(), 5u);
			Base::Unlink(Env["helpdesk.team"].Browse({Other}));
			Env.Commit();
		});
		CHECK_EQ(Addresses(), "");
	});
}

static void ChangeTests()
{
	Run("helpdesk: a change that has nothing to do with it leaves a ticket's customer, times and letters alone", []
	{
		FDeskWorld World;
		const st_id Ticket = World.Ticket({{"partner_id", FValue::Ref(World.Partner)}});
		CHECK_EQ(World.Sent().size(), 1u);
		World.Write("helpdesk.ticket", Ticket, {{"partner_name", "Bob at home"}, {"partner_email", "home@customer.example"}, {"date_last_stage_update", Ago(48)}});
		const std::string Came = World.Of(Ticket, "date_last_stage_update");
		World.Write("helpdesk.ticket", Ticket, {{"priority", "2"}});
		CHECK_EQ(World.Of(Ticket, "partner_name") + "|" + World.Of(Ticket, "partner_email"), "Bob at home|home@customer.example");
		CHECK_EQ(World.Of(Ticket, "date_last_stage_update"), Came);
		CHECK(World.Sent().empty()); // it came into its stage long ago
		World.Write("helpdesk.ticket", Ticket, {{"user_id", FValue::Ref(World.Sal)}});
		CHECK(!World.Of(Ticket, "assign_date").empty());
		World.Write("helpdesk.ticket", Ticket, {{"assign_date", Ago(30)}});
		const std::string Given = World.Of(Ticket, "assign_date");
		World.Write("helpdesk.ticket", Ticket, {{"user_id", FValue::Ref(World.Sam)}});
		CHECK_EQ(World.Of(Ticket, "assign_date"), Given); // the first time counts
		World.Move(Ticket, "in_progress");
		CHECK(World.Of(Ticket, "date_last_stage_update") != Came);
		// Another customer is another name and another address.
		World.Write("helpdesk.ticket", Ticket, {{"partner_id", FValue::Ref(World.Make("res.partner", {{"name", "Carl"}, {"email", "carl@customer.example"}}))}});
		CHECK_EQ(World.Of(Ticket, "partner_name") + "|" + World.Of(Ticket, "partner_email"), "Carl|carl@customer.example");
		// No customer any more: the name and the address stay, to write to.
		World.Write("helpdesk.ticket", Ticket, {{"partner_id", FValue()}});
		CHECK_EQ(World.Of(Ticket, "partner_name") + "|" + World.Of(Ticket, "partner_email") + "|" + World.Of(Ticket, "partner_id"), "Carl|carl@customer.example|");
	});

	Run("helpdesk: a new team has the stages the app came with, those that are still there", []
	{
		FDeskWorld World;
		AsSystem([](FEnv& Env)
		{
			Base::Unlink(Env.Ref("helpdesk.stage_on_hold"));
			Env.Commit();
		});
		const st_id Made = World.Make("helpdesk.team", {{"name", "Late"}});
		AsSystem([&](FEnv& Env)
		{ CHECK_EQ(Env["helpdesk.team"].Browse({Made}).Related("stage_ids").Num(), 4u); });
	});
}

static void AssignTests()
{
	Run("helpdesk: new tickets go to whoever has the fewest, open ones or ever, and nobody else's is taken away", []
	{
		FDeskWorld World;
		const auto Whose = [&World](st_id Ticket)
		{ return World.Of(Ticket, "user_id"); };
		CHECK_EQ(Whose(World.Ticket()), ""); // a team hands out only when told to
		World.Write("helpdesk.team", World.Team, {{"auto_assignment", true}, {"member_ids", FValue::Ids({World.Sal, World.Sam, World.Nia})}});
		const st_id First = World.Ticket(), Second = World.Ticket();
		CHECK_EQ(Whose(First) + Whose(Second), "salsam"); // nia does not use the Help Desk
		World.Move(Second, "solved");
		CHECK_EQ(Whose(World.Ticket()), "sam"); // sam has none open
		World.Write("helpdesk.team", World.Team, {{"assign_method", "randomly"}});
		CHECK_EQ(Whose(World.Ticket()), "sal"); // sam had two, sal one
		CHECK_EQ(Whose(World.Ticket({{"user_id", FValue::Ref(World.Sam)}})), "sam");
		World.Write("res.users", World.Sal, {{"active", false}});
		CHECK_EQ(Whose(World.Ticket()), "sam");
		// One that is closed already is given to nobody, and one whose person was taken off stays free no longer than that.
		CHECK_EQ(Whose(World.Ticket({{"stage_id", FValue::Ref(World.Stage("cancelled"))}})), "");
		World.Write("res.users", World.Sal, {{"active", true}});
		World.Write("helpdesk.team", World.Team, {{"member_ids", FValue::Ids(std::vector<st_id>())}});
		CHECK_EQ(Whose(World.Ticket()), "Administrator"); // without members: everybody who uses the Help Desk, its administrators as well
	});

	Run("helpdesk: by tag, tickets go to those who take the tag, also when it is given later", []
	{
		FDeskWorld World;
		const st_id Printers = World.Make("helpdesk.tag", {{"name", "Printers"}}), Doors = World.Make("helpdesk.tag", {{"name", "Doors"}});
		World.Make("helpdesk.tag.assignment", {{"team_id", FValue::Ref(World.Team)}, {"tag_id", FValue::Ref(Printers)}, {"user_ids", FValue::Ids({World.Sam})}});
		World.Write("helpdesk.team", World.Team, {{"auto_assignment", true}, {"assign_method", "tags"}, {"member_ids", FValue::Ids({World.Sal})}});
		const st_id Ticket = World.Ticket({{"tag_ids", FValue::Ids({Doors})}});
		CHECK_EQ(World.Of(Ticket, "user_id"), "");
		World.Write("helpdesk.ticket", Ticket, {{"tag_ids", FValue::Ids({Doors, Printers})}});
		CHECK_EQ(World.Of(Ticket, "user_id"), "sam");
		AsSystem([&](FEnv& Env)
		{ CHECK_ERROR("This tag is there already", Base::Create(Env["helpdesk.tag.assignment"], Env.Vals({{"team_id", FValue::Ref(World.Team)}, {"tag_id", FValue::Ref(Printers)}}))); });
	});

	Run("helpdesk: what a ticket took is counted in the team's hours, and an answer only once it is sent", []
	{
		FDeskWorld World;
		const st_id Ticket = World.Ticket({{"opened_on", Ago(5)}, {"partner_id", FValue::Ref(World.Partner)}});
		const auto Hours = [&](const char* Field)
		{
			double Out = 0;
			AsSystem([&](FEnv& Env)
			{ Out = Env["helpdesk.ticket"].Browse({Ticket}).Get(Field).AsFloat(); });
			return static_cast<double>(std::lround(Out * 10)) / 10.0;
		};
		CHECK_EQ(World.Of(Ticket, "assign_date"), "");
		CHECK_EQ(World.Call(World.AsSal, "helpdesk.ticket", {Ticket}, "assign_to_me").Status, 200);
		CHECK_EQ(World.Of(Ticket, "user_id"), "sal");
		CHECK_EQ(Hours("assign_hours"), 5.0);
		const std::string Assigned = World.Of(Ticket, "assign_date");
		World.Write("helpdesk.ticket", Ticket, {{"user_id", FValue::Ref(World.Sam)}});
		CHECK_EQ(World.Of(Ticket, "assign_date"), Assigned); // the first time counts
		World.Call(World.AsSal, "helpdesk.ticket", {Ticket}, "message_send", {FJsonDoc{{"body", "Who takes this?"}, {"kind", "note"}}.dump()});
		CHECK_EQ(World.Of(Ticket, "first_response_date"), "");
		const FJsonDoc ToBob{{"body", "Have you tried turning it off?"}, {"partners", {World.Partner}}};
		CHECK_EQ(World.Call(World.AsSal, "helpdesk.ticket", {Ticket}, "message_send", {ToBob.dump()}).Status, 200);
		CHECK_EQ(Hours("first_response_hours"), 5.0);
		World.Write("helpdesk.ticket", Ticket, {{"first_response_hours", 1.0}});
		World.Call(World.AsSal, "helpdesk.ticket", {Ticket}, "message_send", {ToBob.dump()});
		CHECK_EQ(Hours("first_response_hours"), 1.0); // the first answer is the first
		World.Move(Ticket, "solved");
		CHECK_EQ(Hours("close_hours"), 5.0);
		const std::string Closed = World.Of(Ticket, "close_date");
		CHECK(!Closed.empty());
		World.Write("helpdesk.ticket", Ticket, {{"close_hours", 2.0}});
		World.Move(Ticket, "cancelled"); // closed it was
		CHECK_EQ(Hours("close_hours"), 2.0);
		World.Move(Ticket, "in_progress");
		CHECK_EQ(World.Of(Ticket, "close_date"), "");
		CHECK_EQ(Hours("close_hours"), 0.0);
	});

	Run("helpdesk: in another team a ticket keeps a stage that team has, and starts anew otherwise", []
	{
		FDeskWorld World;
		const st_id Alike = World.Make("helpdesk.team", {{"name", "Alike"}}), Bare = World.Make("helpdesk.team", {{"name", "Bare"}, {"stage_ids", FValue::Ids({World.Stage("on_hold"), World.Stage("solved")})}});
		const st_id Ticket = World.Ticket();
		World.Move(Ticket, "in_progress");
		World.Write("helpdesk.ticket", Ticket, {{"team_id", FValue::Ref(Alike)}});
		CHECK_EQ(World.Of(Ticket, "stage_id"), "In Progress");
		World.Write("helpdesk.ticket", Ticket, {{"team_id", FValue::Ref(Bare)}});
		CHECK_EQ(World.Of(Ticket, "stage_id"), "On Hold");
		// Put into a stage its team does not have it stays there, with the team or later, until it changes team again.
		World.Write("helpdesk.ticket", Ticket, {{"team_id", FValue::Ref(World.Team)}});
		World.Write("helpdesk.ticket", Ticket, {{"team_id", FValue::Ref(Bare)}, {"stage_id", FValue::Ref(World.Stage("in_progress"))}});
		CHECK_EQ(World.Of(Ticket, "stage_id"), "In Progress");
		World.Write("helpdesk.ticket", Ticket, {{"name", "Still broken"}});
		CHECK_EQ(World.Of(Ticket, "stage_id"), "In Progress");
		const st_id Nothing = World.Make("helpdesk.team", {{"name", "Nothing"}, {"stage_ids", FValue::Ids(std::vector<st_id>())}});
		CHECK_EQ(World.Of(World.Ticket({{"team_id", FValue::Ref(Nothing)}}), "stage_id"), "");
	});
}

// How a ticket stands with each promise: "promise status", the first made first, and altogether.
static std::string Stands(st_id Ticket)
{
	std::string Out;
	AsSystem([&](FEnv& Env)
	{
		CheckTimePromises(Env["helpdesk.sla.status"]);
		for (const FRecordset One : Base::Search(Env["helpdesk.sla.status"], FDomain{{"ticket_id", ST_EQ, FValue::Ref(Ticket)}}.OrderBy("id")))
		{
			Out += std::string(One.Related("sla_id").Get("name").AsStr()) + " " + std::string(One.Get("status").AsStr()) + ", ";
		}
		Out += Env["helpdesk.ticket"].Browse({Ticket}).Get("sla_state").AsStr();
		Env.Commit();
	});
	return Out;
}
// A promise of the world's team that a ticket reaches the stage within so many hours.
static st_id MakePromise(const FDeskWorld& World, const char* Name, st_id Stage, double Hours, FValues More = {})
{
	const st_id Made = World.Make("helpdesk.sla", {{"name", Name}, {"team_id", FValue::Ref(World.Team)}, {"stage_id", FValue::Ref(Stage)}, {"time", Hours}});
	World.Write("helpdesk.sla", Made, More);
	return Made;
}

static void PromiseTests()
{
	Run("helpdesk: a promise is for the tickets it names, kept in time and broken after it", []
	{
		FDeskWorld World;
		World.Write("helpdesk.team", World.Team, {{"use_sla", true}});
		const st_id Tag = World.Make("helpdesk.tag", {{"name", "Printers"}}), Urgent = World.Make("helpdesk.sla", {{"name", "Urgent"}, {"team_id", FValue::Ref(World.Team)}, {"priority", "3"}, {"stage_id", FValue::Ref(World.Stage("solved"))}, {"time", 4.0}});
		World.Make("helpdesk.sla", {{"name", "Printers"}, {"team_id", FValue::Ref(World.Team)}, {"tag_ids", FValue::Ids({Tag})}, {"stage_id", FValue::Ref(World.Stage("in_progress"))}, {"time", 2.0}});
		World.Make("helpdesk.sla", {{"name", "Bob"}, {"team_id", FValue::Ref(World.Team)}, {"partner_ids", FValue::Ids({World.Partner})}, {"stage_id", FValue::Ref(World.Stage("solved"))}, {"time", 8.0}});
		CHECK_EQ(Stands(World.Ticket()), "");
		const st_id Ticket = World.Ticket({{"opened_on", Ago(3)}, {"priority", "3"}});
		CHECK_EQ(Stands(Ticket), "Urgent ongoing, ongoing");
		CHECK(World.Of(Ticket, "sla_deadline") == World.Of("helpdesk.sla.status", World.Latest("helpdesk.sla.status"), "deadline") && !World.Of(Ticket, "sla_deadline").empty());
		World.Move(Ticket, "cancelled"); // beyond the stage promised
		CHECK_EQ(Stands(Ticket), "Urgent reached, reached");
		CHECK_EQ(World.Of(Ticket, "sla_deadline"), "");
		World.Move(Ticket, "new"); // opened again: it is not kept yet after all
		CHECK_EQ(Stands(Ticket), "Urgent ongoing, ongoing");
		// Less pressing it is under another promise, or none.
		World.Write("helpdesk.ticket", Ticket, {{"priority", "0"}});
		CHECK_EQ(Stands(Ticket), "");
		World.Write("helpdesk.ticket", Ticket, {{"tag_ids", FValue::Ids({Tag})}, {"partner_id", FValue::Ref(World.Partner)}});
		CHECK_EQ(Stands(Ticket), "Bob ongoing, Printers failed, failed"); // two hours were promised and three had passed
		World.Move(Ticket, "solved");
		CHECK_EQ(Stands(Ticket), "Bob reached, Printers failed, failed"); // broken stays broken
		// The time passes while nothing is done.
		const st_id Waits = World.Ticket({{"opened_on", Ago(3)}, {"priority", "3"}});
		CHECK_EQ(Stands(Waits), "Urgent ongoing, ongoing");
		AsSystem([&](FEnv& Env)
		{
			Base::Write(Base::Search(Env["helpdesk.sla.status"], FDomain{{"ticket_id", ST_EQ, FValue::Ref(Waits)}}), Env.Vals({{"deadline", Ago(1)}}));
			Base::Write(Env["helpdesk.ticket"].Browse({Waits}), Env.Vals({{"opened_on", Ago(5)}}));
			Env.Commit();
		});
		CHECK_EQ(Stands(Waits), "Urgent failed, failed");
		// A promise that is put away is not made to new tickets, and nothing is promised by a team that does not.
		World.Write("helpdesk.sla", Urgent, {{"active", false}});
		CHECK_EQ(Stands(World.Ticket({{"priority", "3"}})), "");
		World.Write("helpdesk.sla", Urgent, {{"active", true}});
		World.Write("helpdesk.team", World.Team, {{"use_sla", false}});
		CHECK_EQ(Stands(World.Ticket({{"priority", "3"}})), "");
		AsSystem([&](FEnv& Env)
		{ CHECK_ERROR("leaves some time", Base::Write(Env["helpdesk.sla"].Browse({Urgent}), Env.Vals({{"time", 0.0}}))); });
	});

	Run("helpdesk: a promise that is settled stays as it is, and one that is open goes when it is not for the ticket any more", []
	{
		FDeskWorld World;
		World.Write("helpdesk.team", World.Team, {{"use_sla", true}});
		const st_id Start = MakePromise(World, "Began", World.Stage("in_progress"), 8), End = MakePromise(World, "Ended", World.Stage("solved"), 4);
		const st_id Ticket = World.Ticket({{"opened_on", Ago(1)}});
		World.Move(Ticket, "in_progress");
		CHECK_EQ(Stands(Ticket), "Began reached, Ended ongoing, ongoing");
		World.Write("helpdesk.ticket", Ticket, {{"opened_on", Ago(30)}});
		World.Write("helpdesk.ticket", Ticket, {{"user_id", FValue::Ref(World.Sam)}});
		CHECK_EQ(Stands(Ticket), "Began reached, Ended failed, failed"); // kept in time is kept, however long ago it is
		// Broken stays broken, and shows until when it was to be kept.
		const std::string Until = World.Of("helpdesk.sla.status", World.Latest("helpdesk.sla.status"), "deadline");
		World.Write("helpdesk.ticket", Ticket, {{"opened_on", Ago(2)}});
		World.Write("helpdesk.ticket", Ticket, {{"user_id", FValue::Ref(World.Sal)}});
		CHECK_EQ(Stands(Ticket), "Began reached, Ended failed, failed");
		CHECK_EQ(World.Of("helpdesk.sla.status", World.Latest("helpdesk.sla.status"), "deadline"), Until);
		World.Write("helpdesk.ticket", Ticket, {{"priority", "1"}});
		CHECK_EQ(Stands(Ticket), "Began reached, Ended failed, failed"); // neither is for this priority
		// One that is open goes: with the promise put away, and with the team.
		const st_id Second = World.Ticket(), Third = World.Ticket();
		const st_id Other = World.Make("helpdesk.team", {{"name", "Other"}, {"use_sla", true}});
		World.Write("helpdesk.ticket", Second, {{"team_id", FValue::Ref(Other)}});
		CHECK_EQ(Stands(Second), "");
		World.Write("helpdesk.sla", Start, {{"active", false}});
		World.Write("helpdesk.ticket", Third, {{"user_id", FValue::Ref(World.Sal)}});
		CHECK_EQ(Stands(Third), "Ended ongoing, ongoing");
		World.Write("helpdesk.sla", End, {{"active", false}});
		World.Write("helpdesk.ticket", Third, {{"user_id", FValue::Ref(World.Sam)}});
		CHECK_EQ(Stands(Third), "");
	});

	Run("helpdesk: of several promises the next to end is shown, and a ticket in no stage has reached none", []
	{
		FDeskWorld World;
		World.Write("helpdesk.team", World.Team, {{"use_sla", true}});
		MakePromise(World, "A six", World.Stage("solved"), 6);
		MakePromise(World, "B four", World.Stage("solved"), 4);
		MakePromise(World, "C eight", World.Stage("solved"), 8);
		const st_id Ticket = World.Ticket();
		CHECK_EQ(Stands(Ticket), "A six ongoing, B four ongoing, C eight ongoing, ongoing");
		AsSystem([&](FEnv& Env)
		{
			const FRecordset One = Env["helpdesk.ticket"].Browse({Ticket});
			CHECK_EQ(One.Get("sla_deadline").AsDatetime().Micros - One.Get("opened_on").AsDatetime().Micros, int64_t{4} * 3600 * 1000000);
		});
		const st_id First = World.Make("helpdesk.stage", {{"name", "First"}, {"sequence", int64_t{-5}}}), Bare = World.Make("helpdesk.team", {{"name", "Bare"}, {"use_sla", true}, {"stage_ids", FValue::Ids(std::vector<st_id>())}});
		World.Make("helpdesk.sla", {{"name", "Begin"}, {"team_id", FValue::Ref(Bare)}, {"stage_id", FValue::Ref(First)}});
		CHECK_EQ(Stands(World.Ticket({{"team_id", FValue::Ref(Bare)}})), "Begin ongoing, ongoing");
	});

	Run("helpdesk: the time in a stage that does not count is added to the promise", []
	{
		FDeskWorld World;
		World.Write("helpdesk.team", World.Team, {{"use_sla", true}});
		World.Make("helpdesk.sla", {{"name", "Day"}, {"team_id", FValue::Ref(World.Team)}, {"stage_id", FValue::Ref(World.Stage("solved"))}, {"time", 4.0}, {"exclude_stage_ids", FValue::Ids({World.Stage("on_hold")})}});
		const st_id Ticket = World.Ticket({{"opened_on", Ago(3)}});
		const st_id Status = World.Latest("helpdesk.sla.status");
		const auto Since = [&]
		{ return World.Of("helpdesk.sla.status", Status, "paused_since"); };
		CHECK_EQ(Since(), "");
		World.Move(Ticket, "on_hold");
		CHECK_EQ(World.Of(Ticket, "sla_deadline") + World.Of("helpdesk.sla.status", Status, "deadline"), ""); // while it waits no time runs
		CHECK_EQ(World.Of(Ticket, "sla_state"), "In Time");
		CHECK(!Since().empty());
		World.Write("helpdesk.sla.status", Status, {{"paused_since", Ago(2.5)}});
		const std::string Waiting = Since();
		World.Write("helpdesk.ticket", Ticket, {{"user_id", FValue::Ref(World.Sam)}}); // somebody takes it meanwhile
		CHECK_EQ(Since(), Waiting);
		World.Write("helpdesk.ticket", Ticket, {{"opened_on", Ago(6)}});
		World.Move(Ticket, "in_progress");
		AsSystem([&](FEnv& Env)
		{
			const FRecordset Row = Env["helpdesk.sla.status"].Browse({Status});
			CHECK_EQ(std::lround(Row.Get("paused_hours").AsFloat() * 10), 25);
			CHECK(Row.Get("paused_since").IsNull());
			const double Left = static_cast<double>(Row.Get("deadline").AsDatetime().Micros - Now().Micros) / 3.6e9;
			CHECK_EQ(std::lround(Left * 10), 5); // six hours gone, four promised and two and a half waited
		});
		CHECK_EQ(World.Of(Ticket, "sla_state"), "In Time");
	});
}

static void RatingTests()
{
	Run("helpdesk: a solved ticket asks for a rating, which needs no login and is asked for until it is given", []
	{
		FDeskWorld World;
		const st_id Ticket = World.Ticket({{"partner_name", "Dora"}, {"partner_email", "dora@outside.example"}});
		CHECK_EQ(World.Sent().size(), 1u);
		World.Move(Ticket, "in_progress");
		CHECK(World.Sent().empty()); // that stage has nothing to say
		World.Move(Ticket, "solved");
		auto Sent = World.Sent();
		CHECK_EQ(Sent.size(), 1u);
		CHECK_EQ(Sent[0].Subject, "Solved: It does not work (#00001)");
		const std::string Text = Sent[0].Text, Before = "https://erp.example.com";
		const size_t At = Text.find(Before + "/open/");
		CHECK(At != std::string::npos && Has(Text, "/okay") && Has(Text, "/bad"));
		CHECK(Has(Sent[0].Html, "/good\">"));
		const std::string Good = Text.substr(At + Before.size(), Text.find_first_of("\r\n", At) - At - Before.size());
		CHECK(Good.ends_with("/good"));
		const auto Ask = [](const char* Method, const std::string& Path, const std::string& Body = "")
		{ return Server::Handle(Method, Path, Body, {}); };
		const Server::FReply Page = Ask("GET", Good);
		CHECK(Page.Status == 200 && Has(Page.Body, "How did we do?") && Has(Page.Body, "It does not work"));
		CHECK_EQ(World.Of(Ticket, "rating"), ""); // looking at it, as mail programs do, says nothing yet
		CHECK_EQ(Ask("POST", Good, "choice=good&comment=Quick+and+kind").Status, 200);
		CHECK_EQ(World.Of(Ticket, "rating") + "|" + World.Of(Ticket, "rating_text"), "Satisfied|Quick and kind");
		CHECK(!World.Of(Ticket, "rating_date").empty());
		const auto Comments = [&](const char* Words)
		{
			int64_t Count = 0;
			AsSystem([&](FEnv& Env)
			{ Count = Base::SearchCount(Env["helpdesk.ticket.message"], FDomain{{"res_id", ST_EQ, FValue::Ref(Ticket)}, {"body", ST_EQ, Words}, {"from_name", ST_EQ, "Dora"}}); });
			return Count;
		};
		CHECK_EQ(Comments("Quick and kind"), 1);
		CHECK_EQ(Ask("POST", Good, "choice=bad&comment=Quick+and+kind").Status, 409); // a rating is given once (the owner, 2026-12-15)
		CHECK_EQ(World.Of(Ticket, "rating"), "Satisfied");
		CHECK_EQ(Comments("Quick and kind"), 1);
		// It is solved a second time: the customer has said what they think.
		World.Move(Ticket, "new");
		World.Move(Ticket, "solved");
		for (const auto& Letter : World.Sent())
		{
			CHECK(!Has(Letter.Text, "/open/"));
		}
		World.Write("helpdesk.team", World.Team, {{"use_rating", false}});
		World.Move(World.Ticket({{"partner_email", "eve@outside.example"}}), "solved");
		Sent = World.Sent();
		CHECK(Sent.size() == 2 && !Has(Sent[1].Text, "/open/"));
	});

	Run("helpdesk: solving again while a rating link is open makes no second link, and an old link cannot change the rating", []
	{
		FDeskWorld World;
		const st_id Ticket = World.Ticket({{"partner_name", "Dora"}, {"partner_email", "dora@outside.example"}});
		const auto Welcome = World.Sent();
		CHECK(Welcome.size() == 1u && !Has(Welcome[0].Text, "/open/")); // New does not ask for a rating
		World.Move(Ticket, "solved");
		auto Sent = World.Sent();
		CHECK_EQ(Sent.size(), 1u);
		const std::string Before = "https://erp.example.com";
		const size_t At = Sent[0].Text.find(Before + "/open/");
		CHECK(At != std::string::npos);
		const std::string Good = Sent[0].Text.substr(At + Before.size(), Sent[0].Text.find_first_of("\r\n", At) - At - Before.size());
		CHECK(Good.ends_with("/good"));
		const auto Links = [&]()
		{
			int64_t Count = 0;
			AsSystem([&](FEnv& Env)
			{ Count = Base::SearchCount(Env["ir.open.link"], FDomain{{"res_model", ST_EQ, "helpdesk.ticket"}, {"res_id", ST_EQ, Ticket}}); });
			return Count;
		};
		CHECK_EQ(Links(), 1);
		World.Move(Ticket, "new");
		World.Move(Ticket, "solved");
		for (const auto& Letter : World.Sent())
		{
			CHECK(!Has(Letter.Text, "/open/")); // the link that is already open is not given twice
		}
		CHECK_EQ(Links(), 1);
		std::string Old;
		AsSystem([&](FEnv& Env)
		{
			Old = std::string(Base::OpenLinkTo(Env["helpdesk.ticket"].Browse({Ticket}), 30));
			Env.Commit();
		});
		CHECK(Old.starts_with(Before + "/open/"));
		Old = Old.substr(Before.size());
		CHECK_EQ(Links(), 2); // an older link from before this was guarded
		const auto Ask = [](const char* Method, const std::string& Path, const std::string& Body = "")
		{ return Server::Handle(Method, Path, Body, {}); };
		CHECK_EQ(Ask("POST", Good, "choice=good&comment=Quick+and+kind").Status, 200);
		CHECK_EQ(World.Of(Ticket, "rating") + "|" + World.Of(Ticket, "rating_text"), "Satisfied|Quick and kind");
		CHECK_EQ(Ask("POST", Old + "/bad", "choice=bad&comment=Changed").Status, 200);
		CHECK_EQ(World.Of(Ticket, "rating") + "|" + World.Of(Ticket, "rating_text"), "Satisfied|Quick and kind");
		World.Move(Ticket, "new");
		World.Move(Ticket, "solved");
		for (const auto& Letter : World.Sent())
		{
			CHECK(!Has(Letter.Text, "/open/"));
		}
		CHECK_EQ(Links(), 2);
	});

	Run("helpdesk: only an unanswered, current rating link stops another from being given", []
	{
		FDeskWorld World;
		const st_id Ticket = World.Ticket({{"partner_name", "Dora"}, {"partner_email", "dora@outside.example"}});
		World.Sent();
		const auto AskAgain = [&]()
		{
			World.Move(Ticket, "new");
			World.Move(Ticket, "solved");
			for (const auto& Letter : World.Sent())
			{
				if (Has(Letter.Text, "/open/"))
				{
					return true;
				}
			}
			return false;
		};
		World.Move(Ticket, "solved");
		World.Sent(); // the first ask carries the link
		CHECK(!AskAgain());
		CHECK_EQ(World.Of(Ticket, "rating"), "");
		AsSystem([&](FEnv& Env)
		{
			const FRecordset Links = Base::Search(Env["ir.open.link"], FDomain{{"res_model", ST_EQ, "helpdesk.ticket"}, {"res_id", ST_EQ, Ticket}});
			CHECK_EQ(Links.Num(), 1u);
			Base::Write(Links, Env.Vals({{"answered", Now()}})); // answered without a rating
			Env.Commit();
		});
		CHECK(AskAgain()); // an answered link is not open
		AsSystem([&](FEnv& Env)
		{
			const FRecordset Links = Base::Search(Env["ir.open.link"], FDomain{{"res_model", ST_EQ, "helpdesk.ticket"}, {"res_id", ST_EQ, Ticket}});
			CHECK_EQ(Links.Num(), 2u);
			Base::Write(Links, Env.Vals({{"until", Now().AddSeconds(-1)}})); // both ended
			Env.Commit();
		});
		CHECK(AskAgain()); // an ended link is not open, and is cleared away
		AsSystem([&](FEnv& Env)
		{
			const FRecordset Links = Base::Search(Env["ir.open.link"], FDomain{{"res_model", ST_EQ, "helpdesk.ticket"}, {"res_id", ST_EQ, Ticket}});
			CHECK_EQ(Links.Num(), 1u);
		});
	});

	Run("helpdesk: without an address of its own on the web the company asks for no rating", []
	{
		FDeskWorld World;
		AsSystem([](FEnv& Env)
		{
			Cast<FIrConfigParameter>(Env["ir.config_parameter"]).SetParam("web.base.url", "");
			Env.Commit();
		});
		World.Move(World.Ticket({{"partner_email", "dora@outside.example"}}), "solved");
		const auto Sent = World.Sent();
		CHECK(Sent.size() == 2 && Has(Sent[1].Subject, "Solved") && !Has(Sent[1].Text, "/good") && !Has(Sent[1].Html, "/good"));
	});

	Run("helpdesk: a rating is kept once, with its comment posted once when first given", []
	{
		FDeskWorld World;
		const auto Answer = [](st_id Ticket, const char* Choice, const char* Comment)
		{
			AsSystem([&](FEnv& Env)
			{
				TakeRatingAnswer(Env["helpdesk.ticket"].Browse({Ticket}), Choice, Comment);
				Env.Commit();
			});
		};
		const auto Comments = [](st_id Ticket)
		{
			int64_t Count = 0;
			AsSystem([&](FEnv& Env)
			{
				Count = Base::SearchCount(Env["helpdesk.ticket.message"], FDomain{{"res_id", ST_EQ, FValue::Ref(Ticket)}, {"from_name", ST_EQ, "Dora"}, {"email_from", ST_EQ, "dora@outside.example"}});
			});
			return Count;
		};
		const st_id Silent = World.Ticket({{"partner_name", "Dora"}, {"partner_email", "dora@outside.example"}});
		Answer(Silent, "good", "");
		CHECK_EQ(World.Of(Silent, "rating") + "|" + World.Of(Silent, "rating_text"), "Satisfied|");
		CHECK_EQ(Comments(Silent), 0);
		Answer(Silent, "okay", "Quick and kind");
		CHECK_EQ(World.Of(Silent, "rating") + "|" + World.Of(Silent, "rating_text"), "Satisfied|");
		CHECK_EQ(Comments(Silent), 0); // a later answer changes neither the rating nor the messages
		const st_id Told = World.Ticket({{"partner_name", "Dora"}, {"partner_email", "dora@outside.example"}});
		Answer(Told, "okay", "Quick and kind");
		CHECK_EQ(World.Of(Told, "rating") + "|" + World.Of(Told, "rating_text"), "Okay|Quick and kind");
		CHECK_EQ(Comments(Told), 1);
		Answer(Told, "bad", "Changed my mind");
		CHECK_EQ(World.Of(Told, "rating") + "|" + World.Of(Told, "rating_text"), "Okay|Quick and kind");
		CHECK_EQ(Comments(Told), 1);
	});

	Run("helpdesk: a stage writes only with a text for tickets", []
	{
		FDeskWorld World;
		AsSystem([&](FEnv& Env)
		{
			const FRecordset Text = Base::Create(Env["mail.template"], Env.Vals({{"name", "Other"}, {"model", "sale.order"}, {"body", "Hello"}}));
			CHECK_ERROR("for other records than tickets", Base::Write(Env.Ref("helpdesk.stage_new"), Env.Vals({{"template_id", FValue::Ref(Text.Id())}})));
		});
	});

	Run("helpdesk: tickets nobody said a word on for days are closed, the others stay", []
	{
		FDeskWorld World;
		const auto Still = [&World](const char* Stage, double Days)
		{
			const st_id Ticket = World.Ticket({{"stage_id", FValue::Ref(World.Stage(Stage))}});
			World.Write("helpdesk.ticket", Ticket, {{"date_last_stage_update", Ago(24 * Days)}});
			return Ticket;
		};
		const auto Night = []
		{
			AsSystem([](FEnv& Env)
			{
				CloseSilentTickets(Env["helpdesk.ticket"]);
				Env.Commit();
			});
		};
		const st_id Old = Still("in_progress", 8), Fresh = Still("in_progress", 6), Done = Still("cancelled", 30), Held = Still("on_hold", 8), Spoken = Still("in_progress", 8);
		World.Call(World.AsSal, "helpdesk.ticket", {Spoken}, "message_post", {"Still on it", "note", FJsonDoc::array()});
		Night();
		CHECK_EQ(World.Of(Old, "stage_id"), "In Progress"); // only for teams that want it
		World.Write("helpdesk.team", World.Team, {{"auto_close_ticket", true}, {"from_stage_ids", FValue::Ids({World.Stage("in_progress")})}});
		Night();
		CHECK_EQ(World.Of(Old, "stage_id") + "|" + World.Of(Fresh, "stage_id") + "|" + World.Of(Done, "stage_id") + "|" + World.Of(Held, "stage_id") + "|" + World.Of(Spoken, "stage_id"), "Solved|In Progress|Cancelled|On Hold|In Progress");
		World.Write("helpdesk.team", World.Team, {{"from_stage_ids", FValue::Ids(std::vector<st_id>())}, {"to_stage_id", FValue::Ref(World.Stage("cancelled"))}});
		Night();
		CHECK_EQ(World.Of(Held, "stage_id"), "Cancelled");
		World.Write("helpdesk.team", World.Team, {{"stage_ids", FValue::Ids({World.Stage("in_progress")})}, {"to_stage_id", FValue()}, {"auto_close_day", int64_t{1}}});
		Night();
		CHECK_EQ(World.Of(Fresh, "stage_id"), "In Progress"); // no closed stage to move to
	});
}

static void SightTests()
{
	Run("helpdesk: a team of its members only is hidden from others, but for the tickets they were given", []
	{
		FDeskWorld World;
		const st_id Quiet = World.Make("helpdesk.team", {{"name", "Quiet"}, {"privacy_visibility", "invited_internal"}, {"member_ids", FValue::Ids({World.Sal})}, {"use_sla", true}});
		World.Make("helpdesk.sla", {{"name", "Day"}, {"team_id", FValue::Ref(Quiet)}, {"stage_id", FValue::Ref(World.Stage("solved"))}});
		const st_id Open = World.Ticket(), Hidden = World.Ticket({{"team_id", FValue::Ref(Quiet)}}), Given = World.Ticket({{"team_id", FValue::Ref(Quiet)}, {"user_id", FValue::Ref(World.Sam)}});
		const auto Count = [](const Server::FHeaders& Who, const char* Model)
		{
			const FRemote Answer = On(Who, Model, "search", {{"domain", FJsonDoc::array()}, {"fields", {"id"}}});
			return Answer.Status == 200 ? static_cast<int>(Answer.Body["records"].size()) : -Answer.Status;
		};
		CHECK_EQ(Count(World.AsSal, "helpdesk.ticket"), 3);
		CHECK_EQ(Count(World.AsSam, "helpdesk.ticket"), 2);
		CHECK_EQ(Count(World.AsAdmin, "helpdesk.ticket"), 3);
		CHECK_EQ(Count(World.AsNia, "helpdesk.ticket"), -404);
		CHECK_EQ(Count(World.AsSal, "helpdesk.team"), 2);
		CHECK_EQ(Count(World.AsSam, "helpdesk.team"), 1);
		CHECK_EQ(Count(World.AsAdmin, "helpdesk.team"), 2);
		CHECK_EQ(Count(World.AsSal, "helpdesk.sla.status"), 2);
		CHECK_EQ(Count(World.AsSam, "helpdesk.sla.status"), 1);
		CHECK_EQ(Count(World.AsAdmin, "helpdesk.sla.status"), 2);
		World.Make("helpdesk.tag.assignment", {{"team_id", FValue::Ref(Quiet)}, {"tag_id", FValue::Ref(World.Make("helpdesk.tag", {{"name", "Secret"}}))}});
		for (const char* Part : {"helpdesk.sla", "helpdesk.tag.assignment"})
		{
			CHECK_EQ(Count(World.AsSal, Part), 1);
			CHECK_EQ(Count(World.AsSam, Part), 0);
			CHECK_EQ(Count(World.AsAdmin, Part), 1);
		}
		CHECK(On(World.AsSam, "helpdesk.ticket", "write", {{"ids", {Hidden}}, {"values", {{"name", "mine"}}}}).Status != 200);
		CHECK_EQ(On(World.AsSam, "helpdesk.ticket", "write", {{"ids", {Open, Given}}, {"values", {{"name", "mine"}}}}).Status, 200);
		CHECK_EQ(On(World.AsSal, "helpdesk.ticket", "unlink", {{"ids", {Open}}}).Status, 403);
		CHECK(On(World.AsSal, "helpdesk.sla.status", "write", {{"ids", {World.Latest("helpdesk.sla.status")}}, {"values", {{"status", "reached"}}}}).Status >= 400);
		CHECK(On(World.AsAdmin, "helpdesk.ticket", "write", {{"ids", {Open}}, {"values", {{"rating", "good"}}}}).Status >= 400); // only the customer rates
	});

	Run("helpdesk: the team's card counts what is open, urgent, late, closed and how people liked it", []
	{
		FDeskWorld World;
		World.Write("helpdesk.team", World.Team, {{"use_sla", true}});
		World.Make("helpdesk.sla", {{"name", "Day"}, {"team_id", FValue::Ref(World.Team)}, {"stage_id", FValue::Ref(World.Stage("solved"))}, {"time", 2.0}, {"priority", "3"}});
		const st_id Other = World.Make("helpdesk.team", {{"name", "Other"}});
		const auto Card = [](st_id Team)
		{
			std::string Out;
			AsSystem([&](FEnv& Env)
			{
				for (const char* Field : {"open_ticket_count", "unassigned_tickets", "urgent_ticket", "sla_failed", "ticket_closed", "success_rate", "rating_percentage"})
				{
					Out += std::to_string(Env["helpdesk.team"].Browse({Team}).Get(Field).AsInt()) + " ";
				}
			});
			return Out;
		};
		CHECK_EQ(Card(World.Team), "0 0 0 0 0 0 0 ");
		World.Ticket({{"user_id", FValue::Ref(World.Sal)}});
		World.Ticket({{"priority", "3"}, {"opened_on", Ago(3)}});
		const st_id Kept = World.Ticket({{"priority", "3"}}), Second = World.Ticket({{"priority", "3"}});
		World.Move(Kept, "solved");
		World.Move(Second, "solved");
		World.Write("helpdesk.ticket", Kept, {{"rating", "good"}, {"rating_date", Ago(1)}});
		World.Write("helpdesk.ticket", Second, {{"rating", "bad"}, {"rating_date", Ago(2)}});
		CHECK_EQ(Card(World.Team), "2 1 1 1 2 67 50 ");
		World.Write("helpdesk.ticket", Second, {{"rating_date", Ago(24 * 31)}, {"close_date", Ago(24 * 8)}}); // long ago
		CHECK_EQ(Card(World.Team), "2 1 1 1 1 67 100 ");
		CHECK_EQ(Card(Other), "0 0 0 0 0 0 0 ");
	});

	Run("helpdesk: a new ticket is for the team its maker works in, and the board has that team's stages", []
	{
		FDeskWorld World;
		const st_id Own = World.Make("helpdesk.team", {{"name", "Own"}, {"member_ids", FValue::Ids({World.Sam})}, {"stage_ids", FValue::Ids({World.Stage("new"), World.Stage("solved")})}, {"sequence", int64_t{20}}});
		CHECK_EQ(On(World.AsSal, "helpdesk.ticket", "create", {{"values", {{"name", "a"}}}}).Status, 200);
		CHECK_EQ(World.Of(World.Latest(), "team_id") + "|" + World.Of(World.Latest(), "stage_id"), "Customer Care|New");
		CHECK_EQ(On(World.AsSam, "helpdesk.ticket", "create", {{"values", {{"name", "b"}}}}).Status, 200);
		CHECK_EQ(World.Of(World.Latest(), "team_id"), "Own");
		const FRemote Board = On(World.AsSam, "helpdesk.ticket", "read_group", {{"domain", {{"team_id", "=", Own}}}, {"groupby", {"stage_id"}}, {"expand", true}});
		CHECK_EQ(Board.Body["groups"].size(), 2u); // one of them without a ticket
		AsSystem([&](FEnv& Env)
		{
			Base::Write(Env["helpdesk.team"].Browse({World.Team, Own}), Env.Vals({{"active", false}}));
			CHECK_ERROR("", Base::Create(Env["helpdesk.ticket"], Env.Vals({{"name", "c"}})));
		});
	});

	Run("helpdesk: a board without one team gives the stages of every team its reader may use, each once", []
	{
		FDeskWorld World;
		st_id Shared = 0, NoTeam = 0, Hidden = 0, Foreign = 0, Second = 0;
		AsSystem([&](FEnv& Env)
		{
			Shared = Base::Create(Env["helpdesk.stage"], Env.Vals({{"name", "Shared"}, {"sequence", 10}})).Id();
			NoTeam = Base::Create(Env["helpdesk.stage"], Env.Vals({{"name", "Loose"}, {"sequence", 20}})).Id();
			Hidden = Base::Create(Env["helpdesk.stage"], Env.Vals({{"name", "Hidden"}, {"sequence", 11}})).Id();
			Foreign = Base::Create(Env["helpdesk.stage"], Env.Vals({{"name", "Foreign"}, {"sequence", 12}})).Id();
			Second = Base::Create(Env["helpdesk.team"], Env.Vals({{"name", "Second"}, {"stage_ids", FValue::Ids({Shared})}})).Id();
			Base::Create(Env["helpdesk.team"], Env.Vals({{"name", "Private"}, {"privacy_visibility", "invited_internal"}, {"member_ids", FValue::Ids({World.Sal})}, {"stage_ids", FValue::Ids({Hidden})}}));
			const st_id Currency = Env["res.company"].Browse({Env.Ref("base.main_company").Id()}).Get("currency_id").AsInt();
			const st_id South = Base::Create(Env["res.company"], Env.Vals({{"name", "South"}, {"currency_id", FValue::Ref(Currency)}})).Id();
			Base::Create(Env["helpdesk.team"], Env.Vals({{"name", "Abroad"}, {"company_id", FValue::Ref(South)}, {"stage_ids", FValue::Ids({Foreign})}}));
			Base::Write(Env["helpdesk.team"].Browse({World.Team}), Env.Vals({{"stage_ids", FValue::Ids(&Shared, 1, ST_IDS_ADD)}}));
			Env.Commit();
		});
		const auto Board = [](const Server::FHeaders& Who, const FJsonDoc& Domain)
		{
			const FRemote Answer = On(Who, "helpdesk.ticket", "read_group", {{"domain", Domain}, {"groupby", {"stage_id"}}, {"expand", true}});
			CHECK_EQ(Answer.Status, 200);
			return Answer.Body;
		};
		const FJsonDoc Open = ParseJsonWithIds(R"([["stage_id.fold", "=", false]])", {});
		const std::vector<st_id> DefaultStages = {World.Stage("new"), World.Stage("in_progress"), World.Stage("on_hold"), World.Stage("solved"), World.Stage("cancelled"), Shared};
		// Sam reads the two internal teams: Shared, used by both, is one column; Private's Hidden and Abroad's Foreign do not show.
		const FJsonDoc Mine = Board(World.AsSam, Open);
		CHECK_EQ(Mine["groups"], ParseJsonWithIds(R"([[[#, "New"], 0], [[#, "In Progress"], 0], [[#, "On Hold"], 0], [[#, "Solved"], 0], [[#, "Cancelled"], 0], [[#, "Shared"], 0]])", {DefaultStages[0], DefaultStages[1], DefaultStages[2], DefaultStages[3], DefaultStages[4], DefaultStages[5]}));
		CHECK_EQ(Mine["folded"], ParseJsonWithIds("[#, #]", {DefaultStages[3], DefaultStages[4]}));
		// Sal is a member of Private: its Hidden stage is his to see.
		const FJsonDoc AllMine = Board(World.AsSal, Open);
		CHECK_EQ(AllMine["groups"], ParseJsonWithIds(R"([[[#, "New"], 0], [[#, "In Progress"], 0], [[#, "On Hold"], 0], [[#, "Solved"], 0], [[#, "Cancelled"], 0], [[#, "Shared"], 0], [[#, "Hidden"], 0]])", {DefaultStages[0], DefaultStages[1], DefaultStages[2], DefaultStages[3], DefaultStages[4], DefaultStages[5], Hidden}));
		CHECK_EQ(AllMine["folded"], ParseJsonWithIds("[#, #]", {DefaultStages[3], DefaultStages[4]}));
		// One team named: only its stages, in their order.
		const FJsonDoc Named = Board(World.AsSam, ParseJsonWithIds(R"([["team_id", "=", #]])", {World.Team}));
		CHECK_EQ(Named["groups"], ParseJsonWithIds(R"([[[#, "New"], 0], [[#, "In Progress"], 0], [[#, "On Hold"], 0], [[#, "Solved"], 0], [[#, "Cancelled"], 0], [[#, "Shared"], 0]])", {DefaultStages[0], DefaultStages[1], DefaultStages[2], DefaultStages[3], DefaultStages[4], DefaultStages[5]}));
		CHECK_EQ(Named["folded"], ParseJsonWithIds("[#, #]", {DefaultStages[3], DefaultStages[4]}));
		const FJsonDoc SecondOnly = Board(World.AsSam, ParseJsonWithIds(R"([["team_id", "=", #]])", {Second}));
		CHECK_EQ(SecondOnly["groups"], ParseJsonWithIds(R"([[[#, "Shared"], 0]])", {Shared}));
		CHECK_EQ(SecondOnly["folded"], FJsonDoc::array());
		// A filter on the user beside the team's own condition keeps its stages as the columns.
		const FJsonDoc Filtered = Board(World.AsSam, ParseJsonWithIds(R"([["team_id", "=", #], ["user_id", "=", #]])", {World.Team, World.Sam}));
		CHECK_EQ(Filtered["groups"], ParseJsonWithIds(R"([[[#, "New"], 0], [[#, "In Progress"], 0], [[#, "On Hold"], 0], [[#, "Solved"], 0], [[#, "Cancelled"], 0], [[#, "Shared"], 0]])", {DefaultStages[0], DefaultStages[1], DefaultStages[2], DefaultStages[3], DefaultStages[4], DefaultStages[5]}));
		// A stage no team uses is left out until a ticket is in it.
		World.Ticket({{"stage_id", FValue::Ref(NoTeam)}});
		const FJsonDoc WithNoTeam = Board(World.AsSam, Open);
		CHECK_EQ(WithNoTeam["groups"], ParseJsonWithIds(R"([[[#, "New"], 0], [[#, "In Progress"], 0], [[#, "On Hold"], 0], [[#, "Solved"], 0], [[#, "Cancelled"], 0], [[#, "Shared"], 0], [[#, "Loose"], 1]])", {DefaultStages[0], DefaultStages[1], DefaultStages[2], DefaultStages[3], DefaultStages[4], DefaultStages[5], NoTeam}));
	});
}

static const FArea GArea("helpdesk", {&AppTnoted}, []
{
	LetterTests();
	ChangeTests();
	AssignTests();
	PromiseTests();
	RatingTests();
	SightTests();
});
