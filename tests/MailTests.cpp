// The mail app: comments, notes and tracked changes on a record, who may read and write them, who
// is told, the activities planned on it, and what the top bar shows of both.
#include "LoginWorld.h"

using namespace Strata;

// Something only sales managers may read, the model itself included.
struct FMailSecret : TModel<FMailSecret>
{
	static constexpr auto _name = "tmail.secret";
	static constexpr auto _description = "Secret";

	FChar Name = Char("name");
};

// A margin on orders that only sales managers see, tracked by the chatter; and links to one and to many.
struct FMailOrder : TModel<FMailOrder>
{
	static constexpr auto _inherit = "sale.order";

	FFloat Margin = Float("t_margin").Groups("sale.group_sale_manager").Tracking();
	FChar Hint = Char("t_hint").Tracking();
	FMany2one SecretId = Many2one("t_secret_id", "tmail.secret").Tracking();
	FMany2one HelperId = Many2one("t_helper_id", "res.partner").Tracking();
	FMany2many HelperIds = Many2many("t_helper_ids", "res.partner").Tracking();
	FBoolean Sealed = Boolean("t_sealed").Default(false); // a sealed order is read, and changed by nobody

	// Makes a record of another model for the caller, as the system does on the way of other work.
	STRATA_METHOD("t_sport", MakeSport)
	int64_t MakeSport_Implementation()
	{
		return Base::Create(Env().Sudo()["tmail.sport"], Env().Vals({})).Id();
	}
	FRecordRule SealedRule = Rule("t_sealed_rule", NSLOCTEXT("Tests", "RuleSealed", "Orders that are not sealed"), FDomain{{"t_sealed", ST_NE, true}}).Global().Perms(EPerm::Write);
};
STRATA_STATIC_APP(AppTmail, "tmail", "1.0", "sale")
{
	App.Register<FMailSecret>();
	App.Data("security/ir.model.access.csv", "id,name,model_id:id,group_id:id,perm_read,perm_write,perm_create,perm_unlink\nsecret_manager,Secrets,model_tmail_secret,sale.group_sale_manager,1,1,1,1\nsport,Sports,model_tmail_sport,base.group_user,1,1,1,1\nsport_activity,Sport activities,model_tmail_sport_activity,base.group_user,1,1,1,1\nduo,Duos,model_tmail_duo,base.group_user,1,1,1,1\n");
	App.Register<FMailOrder>();
	App.Model("tmail.sport").Field("name", Char());
	App.Model("tmail.sport.activity").Field("name", Char()); // called so, and no planned work
	App.Model("tmail.duo").Inherit("mail.thread").Field("name", Char()).Field("first_ids", Many2many("res.users").Relation("tmail_duo_first").Assigns().Tracking()).Field("t_private", Char().Groups("sale.group_sale_manager").Tracking()).Field("second_id", Many2one("res.users").Assigns());
}

static TMethod<bool()> Subscribe{"message_subscribe"};

// The sales world with a session for each: sal and sam each see their own orders only, nia has no
// role, eva looks after the users; the manager sees every order.
struct FMailWorld : FLoginWorld
{
	Server::FHeaders AsSal, AsSam, AsNia, AsAdmin;
	FMailWorld()
		: FLoginWorld(true, {"sale", "thide", "tmail"})
	{
		AsSystem([&](FEnv& Env)
		{
			Base::Write(Env["res.users"].Browse({Sam}), Env.Vals({{"password", "sam's own password"}, {"must_change_password", false}}));
			const st_id Manager = Env.Ref("sale.group_sale_manager").Id();
			Base::Write(Env.Ref("base.user_admin"), Env.Vals({{"group_ids", FValue::Ids(&Manager, 1, ST_IDS_ADD)}}));
			Env.Commit();
		});
		AsSal = LogIn("sal", SalPw);
		AsSam = LogIn("sam", "sam's own password");
		AsNia = LogIn("nia", NiaPw);
		AsAdmin = LogIn("admin", AdminPw);
	}
	// What a call on records of a model gives; the arguments as they go over the wire.
	static FRemote Call(const Server::FHeaders& Who, const std::string& Model, const std::vector<st_id>& Ids, const std::string& Method, const FJsonDoc& Args = FJsonDoc::array())
	{
		return On(Who, Model, "call/" + Method, {{"ids", Ids}, {"args", Args}});
	}
	static FRemote Say(const Server::FHeaders& Who, st_id Order, const std::string& Text, const std::vector<st_id>& Named = {}, const char* Kind = "comment")
	{
		return Call(Who, "sale.order", {Order}, "message_post", {Text, Kind, Named});
	}
	// The messages of an order, the newest first, as `Who` reads them.
	static FJsonDoc Messages(const Server::FHeaders& Who, st_id Order)
	{
		return On(Who, "sale.order.message", "search", {{"domain", FJsonDoc::array({FJsonDoc::array({"res_id", "=", Order})})}, {"fields", {"kind", "body", "author_id", "mentions", "tracking", "edited_on", "activity"}}}).Body["records"];
	}
	static FJsonDoc Inbox(const Server::FHeaders& Who, bool bUnread = true)
	{
		return FJsonDoc::parse(Call(Who, "mail.notification", {}, "inbox", {bUnread, 0}).Body["result"].get<std::string>())["entries"];
	}
	static FJsonDoc Tray(const Server::FHeaders& Who, const char* Today)
	{
		return FJsonDoc::parse(Call(Who, "mail.notification", {}, "systray", {Today}).Body["result"].get<std::string>());
	}
	static bool Follows(st_id Order, st_id User)
	{
		bool bFollows = false;
		AsSystem([&](FEnv& Env)
		{ bFollows = Env["sale.order"].Browse({Order}).Related("message_follower_ids").Contains(User); });
		return bFollows;
	}
};

static void MessageTests()
{
	Run("chatter: who follows a new record is who made it and who it is given to, and the system is nobody", [&]
	{
		const FMailWorld W;
		const auto Followers = [](const FRecordset& Record)
		{
			const FRecordset All = Record.Sudo();
			const auto Archived = All.Env().WithContext({{"active_test", false}}); // the system user is archived
			return Sorted(All.Related("message_follower_ids").Ids());
		};
		AsSystem([&](FEnv& Env)
		{
			CHECK_EQ(Followers(Base::Create(Env["tmail.duo"], Env.Vals({{"name", "nobody's"}}))), std::vector<st_id>{});
			CHECK_EQ(Followers(Base::Create(Env["tmail.duo"], Env.Vals({{"name", "sal's"}, {"second_id", FValue::Ref(W.Sal)}}))), std::vector<st_id>{W.Sal});
			CHECK_EQ(Followers(Base::Create(Env["tmail.duo"], Env.Vals({{"name", "nia's"}, {"second_id", FValue::Ref(W.Nia)}}))), std::vector<st_id>{}); // who cannot open it follows nothing
			// The first is said as a command, which only the record itself can tell; the second plainly.
			const st_id Sam = W.Sam;
			CHECK_EQ(Followers(Base::Create(Env["tmail.duo"], Env.Vals({{"first_ids", FValue::Ids(&Sam, 1, ST_IDS_ADD)}, {"second_id", FValue::Ref(W.Sal)}}))), Sorted({W.Sal, W.Sam}));
			const FRecordset Later = Base::Create(Env["tmail.duo"], Env.Vals({{"name", "given later"}}));
			Base::Write(Later, Env.Vals({{"second_id", FValue::Ref(1)}})); // given to the system: it follows nothing
			CHECK_EQ(Followers(Later), std::vector<st_id>{});
			Base::Write(Later, Env.Vals({{"second_id", FValue::Ref(W.Eva)}}));
			CHECK_EQ(Followers(Later), std::vector<st_id>{W.Eva});
		});
		const Host::FEnvPtr Handle = Host::NewEnvAs(W.Sal);
		const FEnv Env = FEnv(Handle.get()).Sudo();
		CHECK_EQ(Followers(Base::Create(Env["tmail.duo"], Env.Vals({{"name", "mine"}}))), std::vector<st_id>{W.Sal});
		CHECK_EQ(Followers(Base::Create(Env["tmail.duo"], Env.Vals({{"name", "as said"}, {"message_follower_ids", FValue::Ids({W.Eva})}}))), std::vector<st_id>{W.Eva});
	});

	Run("chatter: at most a hundred unread are counted, those out of reach left out, and a name that is gone tells nobody", [&]
	{
		const FMailWorld W;
		const FRemote Odd = W.Say(W.AsAdmin, W.Own, "@ nobody", {987654});
		CHECK_EQ(Odd.Status, 200);
		AsSystem([&](FEnv& Env)
		{
			const FRecordset Second = Base::Create(Env["sale.order"], Env.Vals({{"name", "O-second"}, {"partner_id", FValue::Ref(W.Partner)}, {"user_id", FValue::Ref(W.Sal)}}));
			const auto Post = [](const FRecordset& Order, int Times)
			{
				for (int At = 0; At < Times; ++At)
				{
					Order.CallDynamic("message_post", {FValue("word"), FValue("comment"), FValue::Ids(std::vector<st_id>{})});
				}
			};
			Base::Write(Env["sale.order"].Browse({W.Own}), Env.Vals({{"message_follower_ids", FValue::Ids({W.Sal})}}));
			Post(Env["sale.order"].Browse({W.Own}), 103);
			Post(Second, 2);
			Base::Write(Second, Env.Vals({{"user_id", FValue::Ref(W.Sam)}}));
			Env.Commit();
		});
		CHECK_EQ(W.Tray(W.AsSal, "2026-12-12")["unread"], 100);
		CHECK_EQ(W.Inbox(W.AsSal).size(), 50u);
	});

	Run("chatter: a message is read and written by whoever may open its record, and nobody else", [&]
	{
		const FMailWorld W;
		const FRemote Said = W.Say(W.AsSal, W.Own, "  Ready to go  \n");
		CHECK(Said.Status == 200 && Said.Body["result"].is_number_integer());
		const FJsonDoc Mine = W.Messages(W.AsSal, W.Own);
		CHECK_EQ(Mine.size(), 1u);
		CHECK(Mine[0]["body"] == "Ready to go" && Mine[0]["kind"] == "comment" && Mine[0]["author_id"]["name"] == "sal" && Mine[0]["edited_on"].is_null());
		CHECK_EQ(W.Messages(W.AsAdmin, W.Own).size(), 1u); // the manager sees every order
		CHECK_EQ(W.Messages(W.AsSam, W.Own).size(), 0u);   // not sam's order: nothing is there
		CHECK_EQ(W.Say(W.AsSam, W.Own, "hello").Status, 403);
		CHECK_EQ(On(W.AsNia, "sale.order.message", "search", {{"domain", FJsonDoc::array()}}).Status, 404); // may read no order: there is no such model
		CHECK_EQ(W.Say(W.AsNia, W.Own, "hello").Status, 404);
		CHECK_EQ(W.Say(W.AsSal, W.Own, " \n ").Status, 422);
		CHECK_EQ(W.Say(W.AsSal, W.Own, "x", {}, "change").Status, 422);
		// Not by the ordinary way, the administrator included: nobody writes in another's name.
		for (const Server::FHeaders& Who : {W.AsSal, W.AsAdmin})
		{
			CHECK_EQ(On(Who, "sale.order.message", "create", {{"values", {{"res_id", W.Own}, {"body", "forged"}, {"author_id", W.Sam}}}}).Status, 403);
			CHECK_EQ(On(Who, "sale.order.message", "write", {{"ids", {Mine[0]["id"]}}, {"values", {{"body", "forged"}}}}).Status, 403);
			CHECK_EQ(On(Who, "sale.order.message", "unlink", {{"ids", {Mine[0]["id"]}}}).Status, 403);
		}
		CHECK_EQ(W.Messages(W.AsSal, W.Own)[0]["body"], "Ready to go");
	});

	Run("chatter: one changes and takes back one's own words only", [&]
	{
		const FMailWorld W;
		const int64_t Mine = W.Say(W.AsSal, W.Own, "Frist").Body["result"];
		const int64_t Theirs = W.Say(W.AsAdmin, W.Own, "@sal A word", {W.Sal}, "note").Body["result"];
		CHECK_EQ(W.Call(W.AsSal, "sale.order", {W.Own}, "message_update", {Mine, "First", FJsonDoc::array()}).Status, 200);
		CHECK_EQ(W.Call(W.AsSal, "sale.order", {W.Own}, "message_update", {Theirs, "Mine now", FJsonDoc::array()}).Status, 403);
		CHECK_EQ(W.Call(W.AsSal, "sale.order", {W.Own}, "message_delete", {Theirs}).Status, 403);
		CHECK_EQ(W.Call(W.AsAdmin, "sale.order", {W.Other}, "message_delete", {Theirs}).Status, 403); // it is not on that order
		FJsonDoc Now = W.Messages(W.AsSal, W.Own);
		CHECK(Now[1]["body"] == "First" && !Now[1]["edited_on"].is_null() && Now[0]["body"] == "@sal A word");
		CHECK_EQ(W.Inbox(W.AsSal).size(), 2u);
		CHECK_EQ(W.Call(W.AsAdmin, "sale.order", {W.Own}, "message_delete", {Theirs}).Status, 200);
		CHECK_EQ(W.Messages(W.AsSal, W.Own).size(), 1u);
		CHECK_EQ(W.Inbox(W.AsSal, false).size(), 1u); // nothing points at what is gone: only the order given to them is left
	});

	Run("chatter: a write tells each tracked field's old and new value, once, in a message of its own", [&]
	{
		const FMailWorld W;
		CHECK_EQ(On(W.AsAdmin, "sale.order", "write", {{"ids", {W.Own}}, {"values", {{"state", "sale"}, {"user_id", W.Sam}, {"amount", 5.0}}}}).Status, 200);
		const FJsonDoc Told = W.Messages(W.AsAdmin, W.Own);
		CHECK_EQ(Told.size(), 2u); // the amount is not tracked
		std::map<std::string, FJsonDoc> Changes;
		for (const FJsonDoc& Message : Told)
		{
			CHECK(Message["kind"] == "change" && Message["author_id"]["id"] != W.Sal && Message["tracking"].size() == 1);
			Changes[Message["tracking"][0]["field"]] = Message["tracking"][0];
		}
		CHECK_EQ(Changes.size(), 2u);
		CHECK(Changes["state"]["old"] == "draft" && Changes["state"]["new"] == "sale");
		CHECK(Changes["user_id"]["old"] == FJsonDoc({{"id", W.Sal}, {"name", "sal"}}) && Changes["user_id"]["new"]["name"] == "sam");
		CHECK_EQ(On(W.AsAdmin, "sale.order", "write", {{"ids", {W.Own}}, {"values", {{"state", "sale"}}}}).Status, 200);
		CHECK_EQ(W.Messages(W.AsAdmin, W.Own).size(), 2u); // nothing is different: nothing is said
		// A link emptied, and given again: either side of a change may be nothing.
		CHECK_EQ(On(W.AsAdmin, "sale.order", "write", {{"ids", {W.Own}}, {"values", {{"user_id", nullptr}}}}).Status, 200);
		CHECK_EQ(W.Messages(W.AsAdmin, W.Own)[0]["tracking"], FJsonDoc::array({{{"field", "user_id"}, {"old", {{"id", W.Sam}, {"name", "sam"}}}, {"new", nullptr}}}));
		CHECK_EQ(On(W.AsAdmin, "sale.order", "write", {{"ids", {W.Own}}, {"values", {{"user_id", W.Sal}}}}).Status, 200);
		CHECK_EQ(W.Messages(W.AsAdmin, W.Own)[0]["tracking"], FJsonDoc::array({{{"field", "user_id"}, {"old", nullptr}, {"new", {{"id", W.Sal}, {"name", "sal"}}}}}));
		AsSystem([&](FEnv& Env)
		{
			const auto Quiet = Env.WithContext({{"tracking_disable", true}});
			Base::Write(Env["sale.order"].Browse({W.Own}), Env.Vals({{"state", "draft"}}));
			CHECK_EQ(Env["sale.order"].Browse({W.Own}).Related("message_ids").Num(), 4u);
		});
	});

	Run("chatter: many records changed at once each have their own message", [&]
	{
		const FMailWorld W;
		CHECK_EQ(On(W.AsAdmin, "sale.order", "write", {{"ids", {W.Own, W.Other}}, {"values", {{"state", "sale"}}}}).Status, 200);
		CHECK(W.Messages(W.AsAdmin, W.Own).size() == 1 && W.Messages(W.AsAdmin, W.Other).size() == 1);
	});

	Run("chatter: a change of a field kept for some roles is told to those roles only", [&]
	{
		const FMailWorld W;
		CHECK_EQ(On(W.AsAdmin, "sale.order", "write", {{"ids", {W.Own}}, {"values", {{"state", "sale"}, {"t_margin", 12.5}}}}).Status, 200);
		// One message for each field: the one about the margin is in no answer to who may not see the margin.
		const FJsonDoc Alls = W.Messages(W.AsAdmin, W.Own), Sals = W.Messages(W.AsSal, W.Own);
		CHECK(Alls.size() == 2 && Sals.size() == 1 && Sals[0]["tracking"][0]["field"] == "state");
		const FJsonDoc Kept = Alls[Alls[0]["tracking"][0]["field"] == "t_margin" ? 0 : 1];
		CHECK_EQ(Kept["tracking"][0]["new"], 12.5);
		const auto Counted = [&](const Server::FHeaders& Who)
		{ return On(Who, "sale.order.message", "count", {{"domain", FJsonDoc::array({FJsonDoc::array({"res_id", "=", W.Own})})}}).Body["count"]; };
		CHECK(Counted(W.AsAdmin) == 2 && Counted(W.AsSal) == 1);
		const auto ById = [&](const Server::FHeaders& Who, st_id Id)
		{ return On(Who, "sale.order.message", "read", {{"ids", {Id}}, {"fields", {"kind"}}}); };
		const FRemote Hidden = ById(W.AsSal, Kept["id"].get<st_id>()), Missing = ById(W.AsSal, 999999);
		CHECK(ById(W.AsAdmin, Kept["id"].get<st_id>()).Status == 200 && Hidden.Status != 200 && Hidden.Status == Missing.Status);
		const FRemote Read = On(W.AsSal, "sale.order.message", "search_read", {{"domain", FJsonDoc::array()}}); // every field
		CHECK(!Has(Read.Body.dump(), "t_margin") && Has(Read.Body.dump(), "draft"));
		CHECK_EQ(On(W.AsSal, "sale.order.message", "search", {{"domain", FJsonDoc::array()}, {"fields", {"changes"}}}).Status, 400);
	});

	Run("chatter: on a model with no rules of its own, too, a change of a field kept for some roles is in no answer to the others", [&]
	{
		const FMailWorld W;
		const FRemote Made = On(W.AsAdmin, "tmail.duo", "create", {{"values", {{"name", "plain"}}}});
		const st_id Duo = Made.Body["id"].get<st_id>();
		CHECK_EQ(On(W.AsAdmin, "tmail.duo", "write", {{"ids", {Duo}}, {"values", {{"t_private", "for managers"}}}}).Status, 200);
		const auto Told = [&](const Server::FHeaders& Who)
		{ return On(Who, "tmail.duo.message", "search", {{"domain", FJsonDoc::array({FJsonDoc::array({"res_id", "=", Duo})})}, {"fields", {"tracking"}}}).Body["records"]; };
		CHECK(Told(W.AsAdmin).size() == 1 && Told(W.AsAdmin)[0]["tracking"][0]["new"] == "for managers");
		CHECK_EQ(On(W.AsSal, "tmail.duo", "read", {{"ids", {Duo}}, {"fields", {"name"}}}).Status, 200);
		CHECK(Told(W.AsSal).empty());
	});

	Run("chatter: the messages go with the record, and its inbox entries with it", [&]
	{
		const FMailWorld W;
		CHECK_EQ(W.Say(W.AsAdmin, W.Own, "@sal look", {W.Sal}).Status, 200);
		CHECK_EQ(W.Inbox(W.AsSal).size(), 2u); // given to them when it was made, and named in it
		AsSystem([&](FEnv& Env)
		{
			Base::Unlink(Env["sale.order"].Browse({W.Own}));
			Env.Commit();
			CHECK_EQ(Base::SearchCount(Env["sale.order.message"], FDomain()), 0);
			CHECK_EQ(Base::SearchCount(Env["mail.notification"], FDomain()), 1); // sam's own order's
		});
	});

	Run("chatter: whoever may delete a record takes its messages along, though nobody may delete a message", [&]
	{
		const FMailWorld W;
		CHECK_EQ(W.Say(W.AsAdmin, W.Own, "a word").Status, 200);
		CHECK_EQ(On(W.AsAdmin, "sale.order", "unlink", {{"ids", {W.Own}}}).Status, 200);
		AsSystem([&](FEnv& Env)
		{ CHECK_EQ(Base::SearchCount(Env["sale.order.message"], FDomain()), 0); });
	});
}

static void TellingTests()
{
	Run("chatter: the people named and the followers are told, each once, if they may open the record", [&]
	{
		const FMailWorld W;
		CHECK(W.Follows(W.Own, W.Sal)); // it was given to sal when it was made
		CHECK_EQ(W.Inbox(W.AsSal).size(), 1u);
		CHECK_EQ(W.Inbox(W.AsSal)[0]["reason"], "assigned");
		CHECK_EQ(W.Call(W.AsSal, "mail.notification", {}, "mark_all_read").Status, 200);
		CHECK(W.Inbox(W.AsSal).empty() && W.Inbox(W.AsSal, false).size() == 1);

		CHECK_EQ(W.Say(W.AsAdmin, W.Own, "@sal and @sam, see here", {W.Sal, W.Sam}).Status, 200);
		const FJsonDoc Sals = W.Inbox(W.AsSal);
		CHECK_EQ(Sals.size(), 1u); // named and a follower: told once, as named
		CHECK(Sals[0]["reason"] == "mention" && Sals[0]["body"] == "@sal and @sam, see here" && Sals[0]["record"] == "O-own" && Sals[0]["model"] == "sale.order" && Sals[0]["res_id"] == W.Own);
		CHECK(Sals[0]["mentions"] == FJsonDoc::array({{{"id", W.Sal}, {"name", "sal"}}})); // sam may not open it, so was not named at all
		CHECK_EQ(W.Inbox(W.AsSam, false).size(), 1u);                                      // only their own order

		CHECK_EQ(W.Say(W.AsSal, W.Own, "done").Status, 200);
		CHECK_EQ(W.Inbox(W.AsSal).size(), 1u);                // not told of what one wrote oneself
		CHECK_EQ(W.Inbox(W.AsAdmin)[0]["reason"], "comment"); // who comments follows from then on
		CHECK_EQ(W.Say(W.AsSal, W.Own, "for us", {}, "note").Status, 200);
		CHECK_EQ(W.Inbox(W.AsAdmin).size(), 1u); // a note tells only who is named in it

		CHECK_EQ(W.Say(W.AsSal, W.Own, "nobody is named", {W.Sal, 2}, "note").Status, 200);
		CHECK(W.Messages(W.AsSal, W.Own)[0]["mentions"].empty()); // a person the text does not name
		CHECK_EQ(W.Inbox(W.AsAdmin).size(), 1u);
	});

	Run("chatter: following is one's own choice, and a record given to somebody is followed by them", [&]
	{
		const FMailWorld W;
		CHECK_EQ(W.Call(W.AsSal, "sale.order", {W.Own}, "message_unsubscribe").Status, 200);
		CHECK(!W.Follows(W.Own, W.Sal));
		CHECK_EQ(W.Call(W.AsSal, "sale.order", {W.Own}, "message_subscribe").Status, 200);
		CHECK(W.Follows(W.Own, W.Sal));
		CHECK_EQ(W.Call(W.AsSam, "sale.order", {W.Own}, "message_subscribe").Status, 403);
		CHECK_EQ(W.Call(W.AsSam, "sale.order", {W.Own}, "message_unsubscribe").Status, 403);
		CHECK(!W.Follows(W.Own, W.Sam));
		CHECK_EQ(On(W.AsAdmin, "sale.order", "write", {{"ids", {W.Own}}, {"values", {{"user_id", W.Sam}}}}).Status, 200);
		CHECK(W.Follows(W.Own, W.Sam) && W.Follows(W.Own, W.Sal));
		const FJsonDoc Sams = W.Inbox(W.AsSam);
		CHECK(Sams.size() == 2 && Sams[0]["reason"] == "assigned" && Sams[0]["res_id"] == W.Own && Sams[0]["body"] == "");
		// The order left sal's sight: what their inbox held of it is not there any more, nor counted.
		CHECK(W.Inbox(W.AsSal).empty() && W.Tray(W.AsSal, "2026-12-12")["unread"] == 0);
	});

	Run("chatter: only people who may open the record are offered to be named", [&]
	{
		const FMailWorld W;
		const auto Offered = [&](const Server::FHeaders& Who, const char* Text)
		{ return W.Call(Who, "sale.order", {W.Own}, "mention_suggestions", {Text}); };
		CHECK_EQ(Offered(W.AsSal, "sa").Body.dump(), FJsonDoc({{"result", FJsonDoc::array({{{"id", W.Sal}, {"name", "sal"}}}).dump()}}).dump());
		CHECK_EQ(FJsonDoc::parse(Offered(W.AsSal, "").Body["result"].get<std::string>()).size(), 2u); // sal and the administrator, not the system
		CHECK_EQ(Offered(W.AsSam, "").Status, 403);
		// Whoever may read orders through a role built on the salesperson's counts too; and when everybody may, everybody does.
		AsSystem([&](FEnv& Env)
		{
			const st_id Manager = Env.Ref("sale.group_sale_manager").Id();
			const st_id Chief = Base::Create(Env["res.groups"], Env.Vals({{"name", "Chief"}, {"implied_ids", FValue::Ids({Manager})}})).Id();
			const st_id Head = Base::Create(Env["res.groups"], Env.Vals({{"name", "Head"}, {"implied_ids", FValue::Ids({Chief})}})).Id();
			Base::Write(Env["res.users"].Browse({W.Nia}), Env.Vals({{"group_ids", FValue::Ids(&Head, 1, ST_IDS_ADD)}}));
			Env.Commit();
		});
		const auto Names = [&](const char* Text)
		{ return Offered(W.AsSal, Text).Body["result"].get<std::string>(); };
		CHECK(Has(Names("nia"), "nia") && !Has(Names("eva"), "eva"));
		AsSystem([&](FEnv& Env)
		{
			Base::Create(Env["ir.model.access"], Env.Vals({{"name", "orders, for all"}, {"model_id", FValue::Ref(Env.Ref("sale.model_sale_order").Id())}, {"perm_read", true}}));
			Env.Commit();
		});
		CHECK(Has(Names("eva"), "eva"));
	});

	Run("chatter: what a person may not see is not told by asking in another way", [&]
	{
		const FMailWorld W;
		// A record that is not there and one out of reach are refused in the same words.
		constexpr st_id Nowhere = 999999;
		const auto Same = [&](const FRemote& Hidden, const FRemote& Absent) { // but for the number, which the asker gave
			std::string Said = Absent.Body.dump();
			if (const size_t At = Said.find(std::to_string(Nowhere)); At != std::string::npos)
			{
				Said.replace(At, 6, std::to_string(W.Own));
			}
			return Hidden.Status == 403 && Absent.Status == 403 && Hidden.Body.dump() == Said;
		};
		CHECK(Same(On(W.AsSam, "sale.order", "write", {{"ids", {W.Own}}, {"values", {{"state", "sale"}}}}), On(W.AsSam, "sale.order", "write", {{"ids", {Nowhere}}, {"values", {{"state", "sale"}}}})));
		const FJsonDoc Planned = On(W.AsSal, "sale.order.activity", "create", {{"values", {{"res_id", W.Own}, {"summary", "Call"}}}}).Body;
		CHECK(Same(W.Call(W.AsSam, "sale.order.activity", {Planned["id"]}, "action_feedback", {""}), W.Call(W.AsSam, "sale.order.activity", {Nowhere}, "action_feedback", {""})));
		// An activity is not moved to a record one may read but not change, as it is not made there.
		st_id Sealed = 0;
		AsSystem([&](FEnv& Env)
		{
			Sealed = Base::Copy(Env["sale.order"].Browse({W.Own}), Env.Vals({{"user_id", FValue::Ref(W.Sal)}, {"t_sealed", true}})).Id();
			Env.Commit();
		});
		CHECK_EQ(On(W.AsSal, "sale.order.activity", "create", {{"values", {{"res_id", Sealed}, {"summary", "Call"}}}}).Status, 403);
		CHECK_EQ(On(W.AsSal, "sale.order.activity", "write", {{"ids", {Planned["id"]}}, {"values", {{"res_id", Sealed}}}}).Status, 403);
		CHECK_EQ(On(W.AsSal, "sale.order.activity", "write", {{"ids", {Planned["id"]}}, {"values", {{"res_id", W.Own}, {"summary", "Write"}}}}).Status, 200);
		CHECK_EQ(On(W.AsSal, "sale.order.activity", "write", {{"ids", {Planned["id"]}}, {"values", {{"user_id", W.Sal}}}}).Status, 200); // another link's number is no order
		// Nobody signs another up, or off, by writing the list of followers.
		for (const char* How : {R"([[4, #]])", R"([[6, 0, [#]]])", R"([#])"})
		{
			CHECK_EQ(On(W.AsSal, "sale.order", "write", {{"ids", {W.Own}}, {"values", {{"message_follower_ids", JF(How, {W.Sam})}}}}).Status, 422);
		}
		CHECK(!W.Follows(W.Own, W.Sam));
		{ // nor does code that runs as a person, where the server's own refusal of read-only fields is not asked
			const auto Handle = Host::NewEnvAs(W.Sal);
			const FEnv Env(Handle.get());
			bool bRefused = false;
			try
			{
				Base::Write(Env["sale.order"].Browse({W.Own}), Env.Vals({{"message_follower_ids", FValue::Ids(&W.Sam, 1, ST_IDS_ADD)}}));
			}
			catch (const FAccessError&)
			{
				bRefused = true;
			}
			CHECK(bRefused);
		}
	});

	Run("chatter: following leaves the record as it was", [&]
	{
		const FMailWorld W;
		const auto Last = [&]
		{
			std::pair<int64_t, int64_t> Out;
			AsSystem([&](FEnv& Env)
			{
				const FRecordset Order = Env["sale.order"].Browse({W.Own});
				Out = {Order.Get("write_uid").AsInt(), Order.Get("write_date").AsDatetime().Micros};
			});
			return Out;
		};
		const auto Before = Last();
		CHECK_EQ(W.Call(W.AsAdmin, "sale.order", {W.Own}, "message_subscribe").Status, 200);
		CHECK(W.Follows(W.Own, 2));
		CHECK(Last() == Before);
	});

	Run("chatter: a change of a link is told in full to whoever may see the field, though they may not open what it names", [&]
	{
		const FMailWorld W;
		st_id Hidden = 0, Plain = 0;
		AsSystem([&](FEnv& Env)
		{
			const st_id Other = Base::Create(Env["res.company"], Env.Vals({{"name", "Elsewhere"}, {"currency_id", Env.Ref("base.main_company").Get("currency_id")}})).Id();
			Hidden = Base::Create(Env["res.partner"], Env.Vals({{"name", "Secret customer"}})).Id();
			Plain = Base::Create(Env["res.partner"], Env.Vals({{"name", "Plain customer"}})).Id();
			const FRecordset Order = Env["sale.order"].Browse({W.Own});
			Base::Write(Order, Env.Vals({{"partner_id", FValue::Ref(Hidden)}}));
			Base::Write(Order, Env.Vals({{"partner_id", FValue::Ref(Plain)}}));
			Base::Write(Env["res.partner"].Browse({Hidden}), Env.Vals({{"company_ids", FValue::Ids({Other})}}));
			Env.Commit();
		});
		const auto Told = [&](const Server::FHeaders& Who)
		{ return W.Messages(Who, W.Own)[0]["tracking"]; };
		const FJsonDoc Sals = Told(W.AsSal);
		CHECK_EQ(On(W.AsSal, "res.partner", "read", {{"ids", {Hidden}}, {"fields", {"name"}}}).Status, 403);
		CHECK(Sals.size() == 1 && Sals[0]["old"]["name"] == "Secret customer" && Sals[0]["new"]["name"] == "Plain customer");
	});

	Run("chatter: a change is told the same to every reader of its field, a list as well as a single link", [&]
	{
		const FMailWorld W;
		st_id Hidden = 0, Plain = 0, Open = 0;
		AsSystem([&](FEnv& Env)
		{
			const st_id Other = Base::Create(Env["res.company"], Env.Vals({{"name", "Elsewhere"}, {"currency_id", Env.Ref("base.main_company").Get("currency_id")}})).Id();
			Hidden = Base::Create(Env["res.partner"], Env.Vals({{"name", "Secret customer"}})).Id();
			Plain = Base::Create(Env["res.partner"], Env.Vals({{"name", "Plain customer"}})).Id();
			Open = Base::Create(Env["res.partner"], Env.Vals({{"name", "Open customer"}})).Id();
			const FRecordset Order = Env["sale.order"].Browse({W.Own});
			const st_id Secret = Base::Create(Env["tmail.secret"], Env.Vals({{"name", "The plan"}})).Id();
			for (const FValue& Customer : {FValue::Ref(Hidden), FValue::Ref(0), FValue::Ref(Plain)})
			{
				Base::Write(Order, Env.Vals({{"t_helper_id", Customer}}));
			}
			// Given out of order: a list is compared and shown in one order.
			Base::Write(Order, Env.Vals({{"t_helper_ids", FValue::Ids({Open, Hidden, Plain})}}));
			Base::Write(Order, Env.Vals({{"t_helper_ids", FValue::Ids({Plain, Open, Hidden})}}));
			Base::Write(Order, Env.Vals({{"t_helper_ids", FValue::Ids({Open})}}));
			Base::Write(Order, Env.Vals({{"t_secret_id", FValue::Ref(Secret)}}));
			Base::Write(Order, Env.Vals({{"t_secret_id", FValue::Ref(0)}}));
			Base::Write(Order, Env.Vals({{"t_hint", ""}})); // nothing, said in another way
			Base::Write(Env["res.partner"].Browse({Hidden}), Env.Vals({{"company_ids", FValue::Ids({Other})}}));
			Env.Commit();
		});
		const auto Link = [](st_id Id, const char* Name)
		{ return FJsonDoc{{"id", Id}, {"name", Name}}; };
		const auto One = [](const char* Field, const FJsonDoc& Old, const FJsonDoc& New)
		{ return FJsonDoc::array({{{"field", Field}, {"old", Old}, {"new", New}}}); };
		const FJsonDoc None = FJsonDoc::array(), Null = nullptr;
		const FJsonDoc HiddenOne = Link(Hidden, "Secret customer"), PlainOne = Link(Plain, "Plain customer"), OpenOne = Link(Open, "Open customer");
		const auto Told = [&](const Server::FHeaders& Who)
		{
			FJsonDoc Out = FJsonDoc::array();
			for (const FJsonDoc& Message : W.Messages(Who, W.Own))
			{
				Out.push_back(Message["tracking"]);
			}
			return Out;
		};
		// The newest first. Sal may open neither the secret customer nor any plan, and reads what the administrator reads.
		const FJsonDoc Sals = Told(W.AsSal), Alls = Told(W.AsAdmin);
		CHECK_EQ(Sals.size(), 7u);
		CHECK_EQ(Sals, Alls);
		CHECK_EQ(Sals[0][0]["old"]["name"], "The plan");
		CHECK_EQ(Sals[2], One("t_helper_ids", {HiddenOne, PlainOne, OpenOne}, FJsonDoc::array({OpenOne})));
		CHECK_EQ(Sals[3], One("t_helper_ids", None, {HiddenOne, PlainOne, OpenOne}));
		CHECK_EQ(Sals[5], One("t_helper_id", HiddenOne, Null));
		CHECK_EQ(Sals[6], One("t_helper_id", Null, HiddenOne));
	});

	Run("chatter: its methods are for one record, say that they did it, and tell who is named afterwards", [&]
	{
		const FMailWorld W;
		const auto Did = [&](const Server::FHeaders& Who, const char* Method, const FJsonDoc& Args = FJsonDoc::array())
		{ return W.Call(Who, "sale.order", {W.Own}, Method, Args).Body["result"] == true; };
		CHECK_EQ(W.Call(W.AsAdmin, "sale.order", {W.Own, W.Other}, "message_post", {"both", "comment", FJsonDoc::array()}).Status, 422);
		CHECK_EQ(W.Call(W.AsAdmin, "sale.order", {W.Own, W.Other}, "mention_suggestions", {""}).Status, 422);
		const int64_t Note = W.Say(W.AsAdmin, W.Own, "Look at this", {}, "note").Body["result"];
		const size_t Before = W.Inbox(W.AsSal).size();
		CHECK(Did(W.AsAdmin, "message_update", {Note, "Look at this, @sal", {W.Sal}}));
		CHECK_EQ(W.Inbox(W.AsSal).size(), Before + 1);
		CHECK_EQ(W.Inbox(W.AsSal)[0]["reason"], "mention");
		CHECK(Did(W.AsAdmin, "message_update", {Note, "Look at that, @sal", {W.Sal}}));
		CHECK_EQ(W.Inbox(W.AsSal).size(), Before + 1); // named before: not told again
		CHECK(Did(W.AsAdmin, "message_delete", {Note}));
		CHECK(Did(W.AsSal, "message_subscribe") && Did(W.AsSal, "message_unsubscribe"));
		// Who makes a record follows it, though it is for somebody else.
		const FRemote Made = On(W.AsAdmin, "sale.order", "create", {{"values", {{"name", "O-made"}, {"partner_id", 1}, {"user_id", W.Sal}}}});
		CHECK(W.Follows(Made.Body["id"], 2) && W.Follows(Made.Body["id"], W.Sal));
		// Nobody signs others up while making one; and code that says so in the context makes one that nobody follows.
		CHECK_EQ(On(W.AsAdmin, "sale.order", "create", {{"values", {{"name", "O-for"}, {"partner_id", 1}, {"message_follower_ids", {W.Sam}}}}}).Status, 422);
		AsSystem([&](FEnv& Env)
		{
			const auto Order = [&](const char* Name)
			{ return Base::Create(Env["sale.order"], Env.Vals({{"name", Name}, {"partner_id", FValue::Ref(1)}, {"user_id", FValue::Ref(W.Sal)}})).Related("message_follower_ids").Ids(); };
			CHECK(Order("O-system") == std::vector<st_id>{W.Sal}); // whom it was given to, and not the system
			const auto Quiet = Env.WithContext({{"mail_create_nosubscribe", true}});
			CHECK(Order("O-quiet").empty());
		});
		// Somebody who cannot open the record is not told that it is theirs now: no line is kept for them either.
		CHECK_EQ(On(W.AsAdmin, "sale.order", "write", {{"ids", {W.Own}}, {"values", {{"user_id", W.Nia}}}}).Status, 200);
		AsSystem([&](FEnv& Env)
		{ CHECK_EQ(Base::SearchCount(Env["mail.notification"], FDomain{{"user_id", ST_EQ, FValue::Ref(W.Nia)}}), 0); });
		// Who may read no order at all is refused as for an order that is not there.
		const auto Handle = Host::NewEnvAs(W.Nia);
		const FEnv Nias(Handle.get());
		CHECK_ERROR("does not exist, or you may not read it", Nias["sale.order"].Browse({W.Own}).Call(Subscribe));
	});

	Run("chatter: an inbox is read past entries that cannot be shown", [&]
	{
		const FMailWorld W;
		AsSystem([&](FEnv& Env)
		{
			std::vector<FVals> Rows;
			for (int Count = 0; Count < 230; ++Count)
			{
				Rows.push_back(Env.Vals({{"user_id", FValue::Ref(W.Sal)}, {"res_model", (Count % 2) ? "sale.order" : "no.such.model"}, {"res_id", int64_t(999999)}, {"reason", "mention"}}));
			}
			Env["mail.notification"].CreateMany(Rows);
			Env.Commit();
		});
		CHECK_EQ(W.Inbox(W.AsSal).size(), 1u);
		CHECK_EQ(W.Tray(W.AsSal, "2026-12-12")["unread"], 1);
		for (int Count = 0; Count < 60; ++Count)
		{
			AsSystem([&](FEnv& Env)
			{
				Base::Create(Env["mail.notification"], Env.Vals({{"user_id", FValue::Ref(W.Sal)}, {"res_model", "sale.order"}, {"res_id", W.Own}, {"reason", "mention"}}));
				Env.Commit();
			});
		}
		const auto Page = [&](const FJsonDoc& Before)
		{ return FJsonDoc::parse(W.Call(W.AsSal, "mail.notification", {}, "inbox", {true, Before}).Body["result"].get<std::string>()); };
		const FJsonDoc First = Page(0);
		CHECK(First["entries"].size() == 50 && First["more"] == true);
		const FJsonDoc Rest = Page(First["entries"][49]["id"]);
		CHECK(Rest["entries"].size() == 11 && Rest["more"] == false);
	});

	Run("chatter: an inbox is its owner's alone, and only looked at", [&]
	{
		const FMailWorld W;
		const st_id Entry = W.Inbox(W.AsSal)[0]["id"];
		CHECK_EQ(On(W.AsSam, "mail.notification", "read", {{"ids", {Entry}}}).Status, 403);
		CHECK(On(W.AsSal, "mail.notification", "search", FJsonDoc::object()).Body["records"].empty()); // nor one's own: they would tell of records one has lost
		CHECK_EQ(W.Call(W.AsSam, "mail.notification", {Entry}, "mark_read").Status, 403);
		CHECK_EQ(On(W.AsSal, "mail.notification", "write", {{"ids", {Entry}}, {"values", {{"is_read", true}}}}).Status, 403);
		CHECK_EQ(On(W.AsSal, "mail.notification", "create", {{"values", {{"user_id", W.Sam}, {"res_model", "sale.order"}, {"res_id", W.Own}, {"reason", "mention"}}}}).Status, 403);
		CHECK_EQ(W.Call(W.AsSal, "mail.notification", {Entry}, "mark_read").Status, 200);
		CHECK_EQ(W.Tray(W.AsSal, "2026-12-12")["unread"], 0);
		CHECK_EQ(W.Tray(W.AsSam, "2026-12-12")["unread"], 1);
	});
}

static void QuietTests()
{
	Run("chatter: one's own words are out of reach with the record they stand on, and are changed one record at a time", [&]
	{
		const FMailWorld W;
		const int64_t Again = W.Say(W.AsSal, W.Own, "Before").Body["result"];
		CHECK_EQ(W.Call(W.AsAdmin, "sale.order", {W.Own, W.Other}, "message_delete", {Again}).Status, 422);
		CHECK_EQ(On(W.AsAdmin, "sale.order", "write", {{"ids", {W.Own}}, {"values", {{"user_id", W.Sam}}}}).Status, 200);
		CHECK_EQ(W.Call(W.AsSal, "sale.order", {W.Own}, "message_update", {Again, "After", FJsonDoc::array()}).Status, 403);
		CHECK_EQ(W.Call(W.AsSal, "sale.order", {W.Own}, "message_delete", {Again}).Status, 403);
		const FJsonDoc Left = W.Messages(W.AsAdmin, W.Own);
		CHECK(Left.size() == 2 && Left[1]["body"] == "Before"); // and the change of hands
	});

	Run("chatter: who follows a new record, and who is told of it, however it is made", [&]
	{
		const FMailWorld W;
		const auto Make = [&](const FJsonDoc& More, const FJsonDoc& Context = FJsonDoc::object())
		{
			FJsonDoc Values{{"partner_id", nullptr}};
			AsSystem([&](FEnv& Env)
			{ Values["partner_id"] = Env["sale.order"].Browse({W.Own}).Get("partner_id").AsInt(); });
			Values.update(More);
			return On(W.AsAdmin, "sale.order", "create", {{"values", Values}, {"context", Context}});
		};
		constexpr st_id Admin = 2;
		CHECK_EQ(Make({{"user_id", W.Sal}, {"message_follower_ids", FJsonDoc::array({W.Sam})}}).Status, 422); // nobody is signed up by another
		const size_t Told = W.Inbox(W.AsSal).size();
		const st_id Plain = Make({{"user_id", W.Sal}}).Body["id"];
		CHECK(W.Follows(Plain, W.Sal) && W.Follows(Plain, Admin) && !W.Follows(Plain, W.Sam) && !W.Follows(Plain, 1));
		CHECK_EQ(W.Inbox(W.AsSal).size(), Told + 1);
		const st_id ByDefault = Make(FJsonDoc::object(), {{"default_user_id", W.Sal}}).Body["id"]; // said by the context
		CHECK(W.Follows(ByDefault, W.Sal) && W.Follows(ByDefault, Admin));
		CHECK_EQ(W.Inbox(W.AsSal).size(), Told + 2);
		const size_t Own = W.Inbox(W.AsAdmin, false).size();
		CHECK(W.Follows(Make({{"user_id", Admin}}).Body["id"], Admin));
		CHECK_EQ(W.Inbox(W.AsAdmin, false).size(), Own); // not told of what one gave oneself
		const st_id Silent = Make({{"user_id", W.Sal}}, {{"mail_create_nosubscribe", true}}).Body["id"];
		CHECK(!W.Follows(Silent, W.Sal) && !W.Follows(Silent, Admin));
		CHECK_EQ(W.Inbox(W.AsSal).size(), Told + 2);
		// Keeping a change out of the history is not a client's to ask for in a context. An import
		// may leave it out, as in Odoo, and notes it when the person asks for that.
		CHECK_EQ(Make({{"user_id", W.Sal}}, {{"tracking_disable", true}}).Status, 403);
		CHECK_EQ(On(W.AsAdmin, "sale.order", "write", {{"ids", {Silent}}, {"values", {{"user_id", W.Sam}}}, {"context", {{"tracking_disable", false}}}}).Status, 403);
		const auto Import = [&](const FJsonDoc& Row, bool bTell)
		{
			return On(W.AsAdmin, "sale.order", "import", {{"fields", {".id", "partner_id/.id", "user_id/.id"}}, {"rows", FJsonDoc::array({Row})}, {"mode", "save"}, {"tracking", bTell}});
		};
		const std::string Partner = std::to_string(On(W.AsAdmin, "sale.order", "read", {{"ids", {Silent}}, {"fields", {"partner_id"}}}).Body["records"][0]["partner_id"]["id"].get<st_id>());
		const size_t Before = W.Messages(W.AsAdmin, Silent).size();
		CHECK_EQ(Import({std::to_string(Silent), Partner, std::to_string(W.Sam)}, false).Body["updated"], 1);
		CHECK_EQ(W.Messages(W.AsAdmin, Silent).size(), Before);
		CHECK_EQ(Import({std::to_string(Silent), Partner, std::to_string(W.Sal)}, true).Body["updated"], 1);
		const FJsonDoc Noted = W.Messages(W.AsAdmin, Silent);
		CHECK(Noted.size() == Before + 1 && Noted[0]["tracking"][0]["field"] == "user_id" && Noted[0]["tracking"][0]["new"]["id"] == W.Sal);
		const size_t Told2 = W.Inbox(W.AsSal).size();
		const size_t Orders = On(W.AsAdmin, "sale.order", "search", FJsonDoc::object()).Body["ids"].size();
		CHECK_EQ(Import({"", Partner, std::to_string(W.Sal)}, false).Body["created"], 1); // made by an import: nobody follows, nobody is told
		CHECK_EQ(W.Inbox(W.AsSal).size(), Told2);
		CHECK_EQ(Import({"", Partner, std::to_string(W.Sal)}, true).Body["created"], 1); // unless the person asked for it
		CHECK_EQ(W.Inbox(W.AsSal).size(), Told2 + 1);
		CHECK_EQ(On(W.AsAdmin, "sale.order", "search", FJsonDoc::object()).Body["ids"].size(), Orders + 2);
		// Made by the system, for nobody: nobody follows it.
		AsSystem([&](FEnv& Env)
		{
			const FRecordset Made = Base::Create(Env["sale.order"], Env.Vals({{"partner_id", Env["sale.order"].Browse({W.Own}).Get("partner_id")}, {"user_id", FValue()}}));
			CHECK(Made.Related("message_follower_ids").IsEmpty());
			Base::Write(Made, Env.Vals({{"user_id", FValue::Ref(1)}}));
			CHECK(Made.Related("message_follower_ids").IsEmpty()); // given to the system, which follows nothing
		});
	});

	Run("chatter: the tray and the inbox of one who may read none of it are empty, and in the order of their days for the others", [&]
	{
		const FMailWorld W;
		AsSystem([&](FEnv& Env) { // as they are left when a role was taken away
			Base::Write(Env["res.users"].Browse({W.Nia}), Env.Vals({{"group_ids", FValue::Ids({Env.Ref("base.group_user").Id()})}}));
			Base::Create(Env["mail.notification"], Env.Vals({{"user_id", FValue::Ref(W.Nia)}, {"res_model", "sale.order"}, {"res_id", W.Own}, {"reason", "mention"}}));
			const st_id Partner = Env["sale.order"].Browse({W.Own}).Get("partner_id").AsInt();
			for (const auto& [Model, Id, Day] : std::vector<std::tuple<const char*, st_id, const char*>>{{"res.partner.activity", Partner, "2026-12-11"}, {"sale.order.activity", W.Own, "2026-12-10"}, {"res.partner.activity", Partner, "2026-12-09"}, {"sale.order.activity", W.Own, "2026-12-12"}})
			{
				Base::Create(Env[Model], Env.Vals({{"res_id", FValue::Ref(Id)}, {"user_id", FValue::Ref(W.Sal)}, {"date_deadline", Day}, {"summary", Day}}));
			}
			Env.Commit();
		});
		// Who may do nothing but export is no user of the chatter: no bell, no clock, and no word of the model behind them.
		AsSystem([&](FEnv& Env)
		{
			Base::Create(Env["res.users"], Env.Vals({{"name", "Exporter"}, {"login", "exporter"}, {"password", "exporter's own"}, {"must_change_password", false}, {"group_ids", FValue::Ids({Env.Ref("base.group_allow_export").Id()})}}));
			Env.Commit();
		});
		const Server::FHeaders Exporter = LogIn("exporter", "exporter's own");
		CHECK_EQ(AskAs(Exporter, "GET", "/api").Body["inbox"], false);
		CHECK_EQ(AskAs(W.AsNia, "GET", "/api").Body["inbox"], true);
		CHECK_EQ(W.Call(Exporter, "mail.notification", {}, "systray", {"2026-12-12"}).Status, 404);
		CHECK(W.Inbox(W.AsNia).empty() && W.Tray(W.AsNia, "2026-12-12")["unread"] == 0 && W.Tray(W.AsNia, "2026-12-12")["activities"].empty());
		std::string Days;
		const FJsonDoc Tray = W.Tray(W.AsSal, "2026-12-12");
		for (const FJsonDoc& One : Tray["activities"])
		{
			Days += One["date"].get<std::string>().substr(8) + " ";
		}
		CHECK_EQ(Days, "09 10 11 12 ");
	});

	Run("chatter: an inbox of exactly one page has no more", [&]
	{
		const FMailWorld W;
		AsSystem([&](FEnv& Env)
		{
			Env["mail.notification"].CreateMany(std::vector<FVals>(49, Env.Vals({{"user_id", FValue::Ref(W.Sal)}, {"res_model", "sale.order"}, {"res_id", W.Own}, {"reason", "mention"}})));
			Env.Commit();
		});
		const auto Page = [&]
		{ return FJsonDoc::parse(W.Call(W.AsSal, "mail.notification", {}, "inbox", {true, 0}).Body["result"].get<std::string>()); };
		CHECK(Page()["entries"].size() == 50 && Page()["more"] == false);
		AsSystem([&](FEnv& Env)
		{
			Env["mail.notification"].CreateMany(std::vector<FVals>(70, Env.Vals({{"user_id", FValue::Ref(W.Sal)}, {"res_model", "sale.order"}, {"res_id", W.Own}, {"reason", "mention"}})));
			Env.Commit();
		});
		CHECK_EQ(W.Tray(W.AsSal, "2026-12-12")["unread"], 100); // counted no further
		CHECK(Page()["entries"].size() == 50 && Page()["more"] == true);
	});
}

// A second company beside the mail world's: bob works in South alone, duo in both, and one record
// is given to sal and bob.
struct FSouth
{
	st_id South = 0, Bob = 0, Duo = 0, Shared = 0;
	Server::FHeaders AsBob, AsDuo;
	explicit FSouth(const FMailWorld& W)
	{
		AsSystem([&](FEnv& Env)
		{
			South = Base::Create(Env["res.company"], Env.Vals({{"name", "South"}, {"currency_id", FValue::Ref(Env.Ref("base.USD").Id())}})).Id();
			const auto User = [&](const char* Login, const std::vector<st_id>& Companies)
			{
				return Base::Create(Env["res.users"], Env.Vals({{"name", Login}, {"login", Login}, {"password", SalPw}, {"group_ids", FValue::Ids({Env.Ref("sale.group_sale_salesman").Id()})}, {"company_id", FValue::Ref(South)}, {"company_ids", FValue::Ids(Companies)}})).Id();
			};
			Bob = User("bob", {South});
			Duo = User("duo", {W.Company, South});
			Shared = Base::Create(Env["tmail.duo"], Env.Vals({{"name", "shared"}, {"first_ids", FValue::Ids({W.Sal, Bob})}})).Id();
			Env.Commit();
		});
		AsBob = LogIn("bob", SalPw);
		AsDuo = LogIn("duo", SalPw);
	}
};

// With several companies a person learns of the users who work where they are working, and of no others.
static void CompanyUsersTests()
{
	Run("companies: the list of users, and a list of users on a record, hold those of the companies one is working in; the others stay where they are", [&]
	{
		const FMailWorld W;
		MultiCompany(true);
		const FSouth S(W);
		const st_id South = S.South, Bob = S.Bob, Duo = S.Duo, Shared = S.Shared;
		const Server::FHeaders AsBob = S.AsBob, AsDuo = S.AsDuo, AsEva = LogIn("eva", EvaPw);
		const auto Users = [&](const Server::FHeaders& Who, const FJsonDoc& Context = FJsonDoc::object())
		{
			const std::vector<st_id> Found = On(Who, "res.users", "search", {{"context", Context}}).Body["ids"];
			return std::set<st_id>(Found.begin(), Found.end());
		};
		const std::set<st_id> Sals = Users(W.AsSal), Duos = Users(AsDuo, {{"allowed_company_ids", {W.Company, South}}}), Evas = Users(AsEva);
		CHECK(Sals.count(W.Sal) && Sals.count(W.Sam) && Sals.count(Duo) && !Sals.count(Bob));
		CHECK(Users(AsBob) == (std::set<st_id>{Bob, Duo}));
		CHECK(Duos.count(W.Sal) && Duos.count(Bob));
		CHECK(Users(AsDuo, {{"allowed_company_ids", {South}}}) == (std::set<st_id>{Bob, Duo})); // where they are working now, not wherever they could
		CHECK(Evas.count(Bob) && Evas.count(W.Sal));                                            // who manages users finds them all, though working in one company
		// By its id, by its name or in a count, a user out of reach is one that is not there.
		CHECK_EQ(On(W.AsSal, "res.users", "read", {{"ids", {Bob}}, {"fields", {"login"}}}).Status, 403);
		CHECK(On(W.AsSal, "res.users", "name_search", {{"name", "bob"}}).Body["result"].empty());
		CHECK_EQ(On(W.AsSal, "res.users", "count", {{"domain", FJsonDoc::array({FJsonDoc::array({"login", "=", "bob"})})}}).Body["count"], 0);
		// A list on a record: bob is not in it for sal, and is still on the record after sal saved it.
		const auto First = [&](const Server::FHeaders& Who, const FJsonDoc& Context = FJsonDoc::object())
		{
			const std::vector<st_id> Listed = On(Who, "tmail.duo", "read", {{"ids", {Shared}}, {"fields", {"first_ids"}}, {"context", Context}}).Body["records"][0]["first_ids"];
			return std::set<st_id>(Listed.begin(), Listed.end());
		};
		const auto Kept = [&]
		{
			std::vector<st_id> Out;
			AsSystem([&](FEnv& Env)
			{ Out = Sorted(Env["tmail.duo"].Browse({Shared}).Related("first_ids").Ids()); });
			return Out;
		};
		CHECK(First(W.AsSal) == (std::set<st_id>{W.Sal}));
		CHECK(First(AsBob) == (std::set<st_id>{Bob}));
		CHECK(First(AsDuo, {{"allowed_company_ids", {W.Company, South}}}) == (std::set<st_id>{W.Sal, Bob}));
		CHECK_EQ(On(W.AsSal, "tmail.duo", "write", {{"ids", {Shared}}, {"values", {{"first_ids", FJsonDoc::array({FJsonDoc::array({6, 0, FJsonDoc::array({W.Sal, W.Sam})})})}}}}).Status, 200);
		CHECK_EQ(Kept(), Sorted({W.Sal, W.Sam, Bob}));
		CHECK_EQ(On(W.AsSal, "tmail.duo", "write", {{"ids", {Shared}}, {"values", {{"first_ids", FJsonDoc::array({FJsonDoc::array({5})})}}}}).Status, 200);
		CHECK_EQ(Kept(), std::vector<st_id>{Bob});
		CHECK_EQ(On(W.AsSal, "tmail.duo", "write", {{"ids", {Shared}}, {"values", {{"first_ids", FJsonDoc::array({FJsonDoc::array({4, Bob})})}}}}).Status, 403); // and is not sal's to put there
	});
}

// The owner's answers of 2026-12-12 on companies: nobody is locked out of one by a list kept by hand.
static void CompanyKeepingTests()
{
	const auto CompaniesOf = [](st_id User)
	{
		std::set<st_id> Out;
		AsSystem([&](FEnv& Env)
		{
			const std::vector<st_id> Theirs = Env["res.users"].Browse({User}).Related("company_ids").Ids();
			Out.insert(Theirs.begin(), Theirs.end());
		});
		return Out;
	};
	const auto Write = [](const Server::FHeaders& Who, const char* Model, st_id Id, const FJsonDoc& Values)
	{ return On(Who, Model, "write", {{"ids", {Id}}, {"values", Values}}); };

	Run("companies: a number sequence of another company is in no answer to who does not work there; the Settings role reads them all", [&]
	{
		const FMailWorld W;
		MultiCompany(true);
		const FSouth S(W);
		AsSystem([&](FEnv& Env)
		{
			Base::Create(Env["ir.sequence"], Env.Vals({{"name", "South orders"}, {"code", "t.south"}, {"company_id", FValue::Ref(S.South)}}));
			Base::Create(Env["ir.sequence"], Env.Vals({{"name", "Shared numbers"}, {"code", "t.any"}}));
			Env.Commit();
		});
		const auto Names = [&](const Server::FHeaders& Who)
		{ return On(Who, "ir.sequence", "search", {{"domain", FJsonDoc::array({FJsonDoc::array({"code", "in", {"t.south", "t.any"}})})}, {"fields", {"name"}}}).Body["records"].dump(); };
		CHECK(Has(Names(W.AsSal), "Shared numbers") && !Has(Names(W.AsSal), "South"));
		CHECK(Has(Names(S.AsBob), "Shared numbers") && Has(Names(S.AsBob), "South orders"));
		CHECK(Has(Names(W.AsAdmin), "South orders")); // working in the first company alone
		const auto Next = [&](const Server::FHeaders& Who)
		{ return On(Who, "ir.sequence", "call/next_by_code", {{"args", {"t.south"}}}).Body["result"]; };
		CHECK(Next(W.AsSal) == "" && Next(S.AsBob) == "1");
	});

	Run("companies: who is ticked for all of them works in each, also one made later, whatever is saved; only the Settings role ticks", [&]
	{
		const FMailWorld W;
		MultiCompany(true);
		const FSouth S(W);
		const Server::FHeaders AsEva = LogIn("eva", EvaPw);
		const FRemote ByEva = Write(AsEva, "res.users", W.Sal, {{"all_companies", true}});
		CHECK(ByEva.Status == 403 && Has(ByEva.Body.dump(), "Only the Settings role") && CompaniesOf(W.Sal) == (std::set<st_id>{W.Company}));
		CHECK_EQ(Write(AsEva, "res.users", W.Sal, {{"all_companies", false}, {"name", "Sal"}}).Status, 200); // nothing of it changes
		CHECK_EQ(On(AsEva, "res.users", "create", {{"values", {{"name", "Zed"}, {"login", "zed"}, {"all_companies", false}}}}).Status, 200);
		st_id Old = 0; // a company that is archived for now
		AsSystem([&](FEnv& Env)
		{
			const FRecordset Made = Base::Create(Env["res.company"], Env.Vals({{"name", "Old"}, {"currency_id", FValue::Ref(Env.Ref("base.USD").Id())}}));
			Base::Write(Made, Env.Vals({{"active", false}}));
			Old = Made.Id();
			Env.Commit();
		});
		CHECK_EQ(Write(W.AsAdmin, "res.users", W.Sal, {{"all_companies", true}}).Status, 200);
		CHECK(CompaniesOf(W.Sal) == (std::set<st_id>{W.Company, S.South}));
		// Ticked, the rest of them is still for who manages users to change; the tick is not, for any of several.
		CHECK_EQ(Write(AsEva, "res.users", W.Sal, {{"name", "Sal again"}, {"all_companies", true}}).Status, 200);
		CHECK_EQ(Write(AsEva, "res.users", W.Sal, {{"name", "Sal"}}).Status, 200);
		CHECK_EQ(On(AsEva, "res.users", "write", {{"ids", {W.Sal, W.Sam}}, {"values", {{"all_companies", false}}}}).Status, 403);
		const st_id North = On(W.AsAdmin, "res.company", "create", {{"values", {{"name", "North"}, {"currency_id", 1}}}}).Body["id"].get<st_id>();
		st_id East = 0;
		AsSystem([&](FEnv& Env)
		{
			East = Base::Create(Env["res.company"], Env.Vals({{"name", "East"}, {"currency_id", FValue::Ref(Env.Ref("base.USD").Id())}})).Id();
			Env.Commit();
		});
		CHECK(CompaniesOf(W.Sal) == (std::set<st_id>{W.Company, S.South, North, East}));
		CHECK_EQ(Write(W.AsAdmin, "res.company", Old, {{"active", true}}).Status, 200); // and one that comes back
		const std::set<st_id> All{W.Company, S.South, North, East, Old};
		CHECK(CompaniesOf(W.Sal) == All && CompaniesOf(S.Bob) == (std::set<st_id>{S.South}));
		// A list that leaves some out, from either side, changes nothing for them.
		CHECK_EQ(Write(W.AsAdmin, "res.users", W.Sal, {{"company_ids", {W.Company}}}).Status, 200);
		CHECK_EQ(Write(W.AsAdmin, "res.company", East, {{"user_ids", FJsonDoc::array()}}).Status, 200);
		CHECK(CompaniesOf(W.Sal) == All);
		// One made ticked has them all from the start, and one made so by somebody else is refused.
		const FJsonDoc Ann{{"name", "Ann"}, {"login", "ann"}, {"all_companies", true}};
		CHECK_EQ(On(AsEva, "res.users", "create", {{"values", Ann}}).Status, 403);
		const FRemote Made = On(W.AsAdmin, "res.users", "create", {{"values", Ann}});
		CHECK(Made.Status == 200 && CompaniesOf(Made.Body["id"].get<st_id>()) == All);
		// Unticked, they keep what they have and the list is theirs to change again.
		CHECK_EQ(Write(W.AsAdmin, "res.users", W.Sal, {{"all_companies", false}}).Status, 200);
		CHECK(CompaniesOf(W.Sal) == All);
		CHECK_EQ(Write(W.AsAdmin, "res.users", W.Sal, {{"company_ids", {W.Company}}}).Status, 200);
		CHECK(CompaniesOf(W.Sal) == (std::set<st_id>{W.Company}));
	});

	Run("companies: nothing takes the last active user out of a company that had one", [&]
	{
		const FMailWorld W;
		MultiCompany(true);
		const FSouth S(W);
		const auto Refused = [](const FRemote& Answer)
		{ return Answer.Status != 200 && Has(Answer.Body.dump(), "This would leave South with nobody"); };
		// Two work in South: one of them may go.
		CHECK_EQ(Write(W.AsAdmin, "res.users", S.Bob, {{"company_id", W.Company}, {"company_ids", {W.Company}}}).Status, 200);
		CHECK_EQ(Write(W.AsAdmin, "res.users", S.Duo, {{"company_id", W.Company}}).Status, 200); // still in both
		// Now duo is the last: taken off from either side, archived or deleted, South would be nobody's.
		CHECK(Refused(Write(W.AsAdmin, "res.users", S.Duo, {{"company_ids", {W.Company}}})));
		CHECK(Refused(Write(W.AsAdmin, "res.company", S.South, {{"user_ids", FJsonDoc::array()}})));
		CHECK(Refused(Write(W.AsAdmin, "res.users", S.Duo, {{"active", false}})));
		CHECK(Refused(On(W.AsAdmin, "res.users", "unlink", {{"ids", {S.Duo}}})));
		CHECK(CompaniesOf(S.Duo) == (std::set<st_id>{W.Company, S.South}));
		AsSystem([&](FEnv& Env)
		{ CHECK(Env["res.users"].Browse({S.Duo}).Get("active").AsBool()); });
		// With somebody else there, duo goes.
		CHECK_EQ(Write(W.AsAdmin, "res.company", S.South, {{"user_ids", {S.Bob, S.Duo}}}).Status, 200);
		CHECK_EQ(Write(W.AsAdmin, "res.users", S.Duo, {{"company_ids", {W.Company}}}).Status, 200);
		CHECK(Refused(Write(W.AsAdmin, "res.users", S.Bob, {{"active", false}})));
		// The system is not held to it: an importer or an upgrade puts things right in its own order.
		AsSystem([&](FEnv& Env)
		{
			Base::Write(Env["res.users"].Browse({S.Bob}), Env.Vals({{"active", false}}));
			Env.Commit();
			CHECK(!Env["res.users"].Browse({S.Bob}).Get("active").AsBool());
		});
	});
}

// What the chatter says of people, and what a request's context may put into a new record.
static void CompanyChatterTests()
{
	Run("companies: the change log tells a change in full; the names in a message hold nobody of another company", [&]
	{
		const FMailWorld W;
		MultiCompany(true);
		const FSouth S(W);
		const FJsonDoc Both = {{"allowed_company_ids", {W.Company, S.South}}};
		const auto Notes = [&](const Server::FHeaders& Who, const FJsonDoc& Context = FJsonDoc::object())
		{
			return On(Who, "tmail.duo.message", "search", {{"domain", FJsonDoc::array({FJsonDoc::array({"res_id", "=", S.Shared})})}, {"fields", {"body", "mentions", "tracking"}}, {"context", Context}}).Body["records"];
		};
		const auto IdsIn = [](const FJsonDoc& List)
		{
			std::set<st_id> Out;
			for (const FJsonDoc& One : List)
			{
				Out.insert(One["id"].get<st_id>());
			}
			return Out;
		};
		// A list of users that changed: bob is on it, and the change is told as it was to all who read the record.
		CHECK_EQ(On(S.AsDuo, "tmail.duo", "write", {{"ids", {S.Shared}}, {"values", {{"first_ids", {{"add", {S.Duo}}}}}}, {"context", Both}}).Status, 200);
		CHECK(IdsIn(Notes(S.AsDuo, Both)[0]["tracking"][0]["new"]) == (std::set<st_id>{W.Sal, S.Bob, S.Duo}));
		CHECK(IdsIn(Notes(W.AsSal)[0]["tracking"][0]["new"]) == (std::set<st_id>{W.Sal, S.Bob, S.Duo}));
		CHECK(IdsIn(Notes(W.AsSal)[0]["tracking"][0]["old"]) == (std::set<st_id>{W.Sal, S.Bob}));
		CHECK(IdsIn(Notes(S.AsBob)[0]["tracking"][0]["new"]) == (std::set<st_id>{W.Sal, S.Bob, S.Duo}));
		// A message that names both: each reader gets those they may see, in the record and in the inbox.
		CHECK_EQ(On(S.AsDuo, "tmail.duo", "call/message_post", {{"ids", {S.Shared}}, {"args", {"@bob and @sal, look", "comment", {S.Bob, W.Sal}}}, {"context", Both}}).Status, 200);
		CHECK(IdsIn(Notes(S.AsDuo, Both)[0]["mentions"]) == (std::set<st_id>{W.Sal, S.Bob}));
		CHECK(IdsIn(Notes(W.AsSal)[0]["mentions"]) == (std::set<st_id>{W.Sal}));
		CHECK(IdsIn(W.Inbox(W.AsSal)[0]["mentions"]) == (std::set<st_id>{W.Sal}));
		CHECK(IdsIn(W.Inbox(S.AsBob)[0]["mentions"]) == (std::set<st_id>{S.Bob}));
	});

	Run("context: a default a request gives is held to what a value is, and says nothing in what the system writes for it", [&]
	{
		const FMailWorld W;
		MultiCompany(true);
		const FSouth S(W);
		const auto Make = [&](const FJsonDoc& Values, const FJsonDoc& Context)
		{ return On(W.AsSal, "tmail.duo", "create", {{"values", Values}, {"context", Context}}); };
		// A link to a user of another company: refused as the same link given as a value is.
		const FRemote Given = Make({{"name", "x"}, {"second_id", S.Bob}}, FJsonDoc::object()), Slipped = Make({{"name", "x"}}, {{"default_second_id", S.Bob}});
		CHECK(Given.Status != 200 && Slipped.Status == Given.Status && Slipped.Body == Given.Body);
		const FRemote Fine = Make({{"name", "x"}}, {{"default_second_id", W.Sam}});
		CHECK(Fine.Status == 200 && On(W.AsSal, "tmail.duo", "read", {{"ids", {Fine.Body["id"]}}, {"fields", {"second_id"}}}).Body["records"][0]["second_id"]["id"] == W.Sam);
		// A field kept for another role takes no default from somebody it is not shown to.
		const FJsonDoc Partner = On(W.AsSal, "sale.order", "read", {{"ids", {W.Own}}, {"fields", {"partner_id"}}}).Body["records"][0]["partner_id"]["id"];
		const FRemote Order = On(W.AsSal, "sale.order", "create", {{"values", {{"partner_id", Partner}}}, {"context", {{"default_t_margin", 5.0}, {"default_t_hint", "said"}}}});
		const FJsonDoc Read = On(W.AsAdmin, "sale.order", "read", {{"ids", {Order.Body["id"]}}, {"fields", {"t_margin", "t_hint"}}}).Body["records"][0];
		CHECK(Order.Status == 200 && Read["t_margin"].is_null() && Read["t_hint"] == "said");
		// A link to a model they may read nothing of is refused as the value is.
		st_id Secret = 0;
		AsSystem([&](FEnv& Env)
		{
			Secret = Base::Create(Env["tmail.secret"], Env.Vals({{"name", "The plan"}})).Id();
			Env.Commit();
		});
		const FRemote Plain = On(W.AsSal, "sale.order", "create", {{"values", {{"partner_id", Partner}, {"t_secret_id", Secret}}}});
		const FRemote Sly = On(W.AsSal, "sale.order", "create", {{"values", {{"partner_id", Partner}}}, {"context", {{"default_t_secret_id", Secret}}}});
		CHECK(Plain.Status != 200 && Sly.Status == Plain.Status && Sly.Body == Plain.Body);
		// A record the system makes for them on the way, whatever its model, takes nothing from it.
		const FRemote Sport = On(W.AsSal, "sale.order", "call/t_sport", {{"ids", {W.Own}}, {"context", {{"default_name", "forged"}}}});
		AsSystem([&](FEnv& Env)
		{ CHECK(Sport.Status == 200 && Env["tmail.sport"].Browse({Sport.Body["result"].get<st_id>()}).Get("name").IsNull()); });
		// What the system writes on the way (the message, the inbox entries) takes nothing from it.
		const size_t BobHad = W.Inbox(S.AsBob).size();
		const FJsonDoc Forged = {{"default_changes", R"([{"field":"name","old":"a","new":"b"}])"}, {"default_is_read", true}, {"default_edited_on", "2020-01-01 00:00:00"}};
		CHECK_EQ(On(W.AsSal, "tmail.duo", "call/message_post", {{"ids", {S.Shared}}, {"args", {"plain words", "comment", FJsonDoc::array()}}, {"context", Forged}}).Status, 200);
		const FJsonDoc Said = On(W.AsSal, "tmail.duo.message", "search", {{"domain", FJsonDoc::array({FJsonDoc::array({"res_id", "=", S.Shared})})}, {"fields", {"body", "tracking", "edited_on"}}}).Body["records"][0];
		CHECK(Said["body"] == "plain words" && Said["tracking"].empty() && !Said["edited_on"].is_string());
		CHECK_EQ(W.Inbox(S.AsBob).size(), BobHad + 1); // unread, as any other
	});

	Run("chatter: an inbox entry about a record one can no longer open is not one's to mark, like one that is not there", [&]
	{
		const FMailWorld W;
		st_id Lost = 0;
		AsSystem([&](FEnv& Env)
		{
			Lost = Base::Create(Env["mail.notification"], Env.Vals({{"user_id", FValue::Ref(W.Sal)}, {"res_model", "sale.order"}, {"res_id", W.Other}, {"reason", "mention"}})).Id();
			Env.Commit();
		});
		const FRemote OnLost = W.Call(W.AsSal, "mail.notification", {Lost}, "mark_read"), OnNone = W.Call(W.AsSal, "mail.notification", {Lost + 1000}, "mark_read");
		CHECK(OnLost.Status == 403 && OnNone.Status == OnLost.Status && OnNone.Body == OnLost.Body);
		AsSystem([&](FEnv& Env)
		{ CHECK(!Env["mail.notification"].Browse({Lost}).Get("is_read").AsBool()); });
	});
}

static void ActivityTests()
{
	Run("activities: planned by whoever may change the record, on what they may open, for who may open it", [&]
	{
		const FMailWorld W;
		const auto Plan = [&](const Server::FHeaders& Who, st_id Order, st_id For, const char* Day)
		{ return On(Who, "sale.order.activity", "create", {{"values", {{"res_id", Order}, {"user_id", For}, {"date_deadline", Day}, {"summary", "Ring them"}}}}); };
		CHECK_EQ(Plan(W.AsSal, W.Own, W.Sal, "2026-12-10").Status, 200);
		CHECK_EQ(Plan(W.AsSal, W.Other, W.Sal, "2026-12-10").Status, 403);
		CHECK_EQ(Plan(W.AsNia, W.Own, W.Nia, "2026-12-10").Status, 404);
		const FRemote Refused = Plan(W.AsAdmin, W.Own, W.Sam, "2026-12-10");
		CHECK(Refused.Status == 422 && Has(Refused.Body.dump(), "sam cannot open this record"));
		CHECK_EQ(Plan(W.AsAdmin, W.Own, W.Sal, "2026-12-12").Status, 200);
		CHECK_EQ(Plan(W.AsAdmin, W.Own, W.Sal, "2026-12-13").Status, 200);
		const FJsonDoc Order = On(W.AsSal, "sale.order", "read", {{"ids", {W.Own}}, {"fields", {"activity_ids", "activity_date_deadline"}}}).Body["records"][0];
		CHECK(Order["activity_ids"].size() == 3 && Order["activity_date_deadline"] == "2026-12-10");

		const FJsonDoc Tray = W.Tray(W.AsSal, "2026-12-12");
		CHECK(Tray["late"] == 1 && Tray["today"] == 1 && Tray["planned"] == 1 && Tray["activities"].size() == 3);
		const FJsonDoc& First = Tray["activities"][0];
		CHECK(First["date"] == "2026-12-10" && First["type"] == "Call" && First["icon"] == "call" && First["record"] == "O-own" && First["res_id"] == W.Own && First["model"] == "sale.order" && First["summary"] == "Ring them");
		CHECK(W.Tray(W.AsSam, "2026-12-12")["activities"].empty());
		CHECK_EQ(W.Call(W.AsSal, "mail.notification", {}, "systray", {"today"}).Status, 422);
	});

	Run("activities: ticked off with a word about it, which the chatter keeps", [&]
	{
		const FMailWorld W;
		const st_id Id = On(W.AsAdmin, "sale.order.activity", "create", {{"values", {{"res_id", W.Own}, {"user_id", W.Sal}, {"summary", "Ring them"}}}}).Body["id"];
		CHECK_EQ(W.Call(W.AsSam, "sale.order.activity", {Id}, "action_feedback", {"hm"}).Status, 403);
		CHECK_EQ(W.Call(W.AsSal, "sale.order.activity", {Id}, "action_feedback", {" They said yes "}).Status, 200);
		CHECK_EQ(On(W.AsSal, "sale.order.activity", "count").Body["count"], 0);
		const FJsonDoc Said = W.Messages(W.AsSal, W.Own);
		CHECK(Said.size() == 1 && Said[0]["kind"] == "done" && Said[0]["body"] == "Call: Ring them\nThey said yes" && Said[0]["author_id"]["name"] == "sal");
		CHECK(Said[0]["activity"] == FJsonDoc({{"type", "Call"}, {"icon", "call"}, {"summary", "Ring them"}, {"feedback", "They said yes"}}));
	});
}

static void ViewTests()
{
	Run("chatter: a form or an activity view of a model without one is refused, and one nobody wrote has it by itself", [&]
	{
		Begin({"project"});
		AsSystem([&](FEnv& Env)
		{
			const auto View = [&](const char* Model, const char* Arch)
			{ Base::Create(Env["ir.ui.view"], Env.Vals({{"name", "trial"}, {"model", Model}, {"arch_db", Arch}})); };
			View("project.task", "<form><sheet/><chatter/></form>");
			View("project.task", "<activity><field name=\"name\"/></activity>");
			CHECK_ERROR("has no chatter", View("project.tags", "<form><sheet/><chatter/></form>"));
			CHECK_ERROR("has no activities", View("project.tags", "<activity/>"));
			CHECK_ERROR("has no field 'nope'", View("project.task", "<activity><field name=\"nope\"/></activity>"));
		});
		const auto Made = [&](const char* Model, const char* Kind)
		{ return Post(std::string("/api/models/") + Model + "/get_views", {{"views", {{false, Kind}}}}); };
		const std::string Form = Made("res.partner.category", "form").Body.dump(), Activity = Made("res.partner", "activity").Body.dump();
		CHECK(!Has(Form, "chatter") && Has(Activity, "<activity"));
		CHECK_EQ(Made("project.tags", "activity").Status, 422);
		AsSystem([&](FEnv& Env)
		{
			Base::Unlink(Base::Search(Env["ir.ui.view"], FDomain{{"model", ST_EQ, "project.project"}, {"type", ST_EQ, "form"}}));
			Env.Commit();
		});
		const std::string Own = Made("project.project", "form").Body["views"].dump();
		CHECK(Has(Own, "<chatter") && !Has(Own, "message_ids") && !Has(Own, "activity_ids"));
		CHECK_EQ(Get("/api").Body["inbox"], true);
		Begin({});
		CHECK_EQ(Get("/api").Body["inbox"], false);
	});
}

static const FArea GArea("mail", {&AppTmail}, []
{
	MessageTests();
	TellingTests();
	QuietTests();
	CompanyUsersTests();
	CompanyKeepingTests();
	CompanyChatterTests();
	ActivityTests();
	ViewTests();
});
