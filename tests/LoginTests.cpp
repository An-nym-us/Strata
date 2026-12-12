// Logins, sessions, passwords and API keys: who gets in, what ends a session, what slows a guesser.
#include "LoginWorld.h"

static void LoginTests()
{
	// That every path wants a session, and a chosen password, is walked in EveryModelTests.cpp.
	Run("logins: what is no session or key is no one, and a session is its user (L1)", [&]
	{
		FLoginWorld W;

		const Server::FHeaders None;
		CHECK_EQ(CodeOf(AskAs(None, "GET", "/api")), std::string("login_required"));
		CHECK_EQ(AskAs(None, "POST", "/api/session/logout", FJsonDoc::object()).Status, 200);
		CHECK_EQ(AskAs(None, "GET", "/api/session/logout").Status, 405);
		CHECK_EQ(AskAs(None, "GET", "/api/session/login").Status, 405);
		CHECK_EQ(AskAs(None, "GET", "/api/session/nothing").Status, 404);
		CHECK_EQ(AskAs(None, "GET", "/elsewhere").Status, 404);
		// A cookie that is no session's and a key that is no one's are no one.
		CHECK_EQ(AskAs(With("nothing"), "GET", "/api").Status, 401);
		CHECK_EQ(AskAs({{"Authorization", "Bearer 0123456789abcdef0123456789abcdef01234567"}}, "GET", "/api").Status, 401);
		CHECK_EQ(AskAs({{"Authorization", "Basic c2FsOnNhbA=="}}, "GET", "/api").Status, 401);

		const Server::FHeaders Sal = LogIn("sal", SalPw);
		CHECK(!Sal.empty());
		CHECK_EQ(AskAs(Sal, "GET", "/api").Status, 200);
		const FRemote Me = AskAs(Sal, "GET", "/api/session");
		CHECK(Me.Status == 200 && Me.Body["uid"] == W.Sal && Me.Body["login"] == "sal" && Me.Body["name"] == "sal" && Me.Body["company_id"] == W.Company);
		CHECK(Me.Body["is_admin"] == false && Me.Body["must_change_password"] == false);
		AsSystem([&](FEnv& Env)
		{
			CHECK(Me.Body["partner_id"] == Env["res.users"].Browse({W.Sal}).Related("partner_id").Id());
			CHECK(Me.Body["groups"] == IdList({Env.Ref("sale.group_sale_salesman").Id()}));
		});

		// Read among what a browser also sends: other headers, other cookies, one with a longer name, one with no value.
		const std::string Cookie = Sal.front().second, Token = Cookie.substr(Cookie.find('=') + 1);
		CHECK_EQ(AskAs({{"Accept", "*/*"}, {"COOKIE", "theme=dark;  session_id2=x; session_id; " + Cookie + "; last=1"}}, "GET", "/api").Status, 200);
		CHECK_EQ(AskAs({{"Cookie", "session_id"}}, "GET", "/api").Status, 401);
		CHECK_EQ(AskAs({{"Cookie", "xsession_id=" + Token}}, "GET", "/api").Status, 401);
		CHECK_EQ(AskAs({{"X-Copied", Cookie}}, "GET", "/api").Status, 401);
		CHECK_EQ(AskAs({{"Cookie", "session_ix=" + Token}}, "GET", "/api").Status, 401); // as many letters, another name
		CHECK_EQ(AskAs(Sal, "PUT", "/api/session", FJsonDoc::object()).Status, 405);
		// A body nested deeper than any request here needs is not read at all.
		CHECK_EQ(Server::Handle("POST", "/api/session/login", FJsonDoc{{"login", "sal"}, {"password", SalPw}, {"x", J("[[[[[[[[[1]]]]]]]]]")}}.dump(), {}).Status, 401);
		// Logging out takes the cookie back as well as the session.
		const Server::FReply Left = Server::Handle("POST", "/api/session/logout", "{}", Sal);
		CHECK(Has(Left.Header("Set-Cookie"), "session_id=; Path=/api; Max-Age=0"));
		CHECK_EQ(AskAs(Sal, "GET", "/api").Status, 401);
		// A user with no role may log in and know who they are, and no more.
		const Server::FHeaders Nia = LogIn("nia", NiaPw);
		CHECK_EQ(AskAs(Nia, "GET", "/api/session").Status, 200);
		CHECK_EQ(On(Nia, "sale.order", "search").Status, 404); // allowed nothing on it: for her it is not there
	});

	Run("logins: admin starts as admin/admin, reaches nothing until the password is changed, and the change ends every other session (L8)", [&]
	{
		FLoginWorld W(false);
		const Server::FReply First = In("admin", "admin");
		CHECK_EQ(First.Status, 200);
		CHECK(FJsonDoc::parse(First.Body)["must_change_password"] == true);
		const Server::FHeaders A = With(CookieSet(First, "session_id")), B = LogIn("admin", "admin");
		const FRemote Held = AskAs(A, "GET", "/api");
		CHECK_EQ(Held.Status, 403);
		CHECK_EQ(CodeOf(Held), std::string("password_change_required"));
		CHECK_EQ(AskAs(A, "GET", "/api/session").Status, 200);

		const auto Change = [](const Server::FHeaders& Who, const char* Old, const char* New)
		{ return Server::Handle("POST", "/api/session/password", FJsonDoc{{"old", Old}, {"new", New}}.dump(), Who); };
		const auto Choose = [](const Server::FHeaders& Who, const char* New)
		{ return Server::Handle("POST", "/api/session/password", FJsonDoc{{"new", New}}.dump(), Who); };
		for (const char* Weak : {"admin", "ADMIN", "short", "seven77", "", "\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9"})
		{ // the last is seven letters in fourteen bytes; none is worth the slow check against the old one
			Core::Auth::PasswordChecks();
			CHECK_EQ(Choose(A, Weak).Status, 422);
			CHECK_EQ(Core::Auth::PasswordChecks(), 0u);
		}
		CHECK_EQ(Choose({}, AdminPw).Status, 401);      // and never without the session
		CHECK_EQ(AskAs(A, "GET", "/api").Status, 403);  // nothing changed
		const Server::FReply Done = Choose(A, AdminPw); // the one just logged in with is not asked again
		CHECK(FJsonDoc::parse(Done.Body)["must_change_password"] == false);
		CHECK_EQ(Done.Status, 200);
		const Server::FHeaders Now = With(CookieSet(Done, "session_id"));
		CHECK_EQ(AskAs(Now, "GET", "/api").Status, 200);
		CHECK(AskAs(Now, "GET", "/api/session").Body["is_admin"] == true);
		CHECK_EQ(AskAs(A, "GET", "/api").Status, 401); // the session got a new token
		CHECK_EQ(AskAs(B, "GET", "/api").Status, 401); // and the other one is over
		CHECK(LogIn("admin", "admin").empty());
		CHECK(!LogIn("admin", AdminPw).empty());
		CHECK_EQ(Change(Now, AdminPw, AdminPw).Status, 422); // the old one again is no change
		// From now on the old one is wanted: an unlocked desk is not enough to take the account over.
		for (const Server::FReply& No : {Choose(Now, "another good one"), Change(Now, "", "another good one"), Change(Now, "not the old one", "another good one")})
		{
			CHECK(No.Status == 422 && Has(No.Body, "wrong_password"));
		}
		W.OwnClock();
		st_id AdminId = 0;
		AsSystem([&](FEnv& Env)
		{ AdminId = Env.Ref("base.user_admin").Id(); });
		// Asked past the route as well: only who must choose one is let off saying the old one.
		for (const st_id Uid : {AdminId, st_id(987654)})
		{
			const Core::Auth::FChange No = Core::Auth::ChooseFirstPassword(Uid, "another good one");
			CHECK(No.Result == Core::Auth::EResult::Refused && No.Token.empty() && !No.Why.empty());
		}
		CHECK(!LogIn("admin", AdminPw).empty());
		// A password someone gave them is changed the same way, and for another one.
		const Core::Auth::FChange Given = Core::Auth::GivePassword(AdminId, AdminPw, W.Sal, "given by the admin");
		CHECK(Given.Result == Core::Auth::EResult::Ok);
		const Server::FHeaders Sal = With(CookieSet(In("sal", "given by the admin"), "session_id"));
		const Server::FReply Same = Choose(Sal, "given by the admin");
		CHECK(Same.Status == 422 && Has(Same.Body, "the new password is the old one"));
		CHECK_EQ(Choose(Sal, "sal chose this one").Status, 200);
		CHECK(!LogIn("sal", "sal chose this one").empty());
		CHECK_EQ(AskAs(Now, "GET", "/api").Status, 200);
	});

	Run("logins: a forged, cut, changed, logged-out or expired token is no one's, and so are an archived user's and the stored hash (L2, L3, L10)", [&]
	{
		FLoginWorld W;
		const Server::FReply First = In("sal", SalPw, With("chosen-before"));
		const std::string Token = CookieSet(First, "session_id");
		CHECK(Token.size() >= 40);
		std::string SessionCookie, DeviceCookie;
		for (const auto& [Name, Value] : First.Headers)
		{
			(Value.rfind("session_id=", 0) == 0 ? SessionCookie : DeviceCookie) = Value;
		}
		CHECK(Has(SessionCookie, "; Path=/api;") && Has(SessionCookie, "HttpOnly") && Has(SessionCookie, "SameSite=Strict") && Has(SessionCookie, "Max-Age=604800"));
		CHECK(Has(DeviceCookie, "strata_device=") && Has(DeviceCookie, "; Path=/api/session;") && Has(DeviceCookie, "HttpOnly") && Has(DeviceCookie, "SameSite=Strict"));
		CHECK(!Has(First.Body, Token.c_str())); // the token travels in the cookie only

		CHECK_EQ(AskAs(With(Token), "GET", "/api").Status, 200);
		CHECK_EQ(AskAs(With("chosen-before"), "GET", "/api").Status, 401); // a session id chosen before the login is never taken up
		CHECK_EQ(AskAs(With(Token.substr(0, Token.size() - 1)), "GET", "/api").Status, 401);
		std::string Changed = Token;
		Changed[5] = Changed[5] == 'A' ? 'B' : 'A';
		CHECK_EQ(AskAs(With(Changed), "GET", "/api").Status, 401);
		CHECK_EQ(AskAs(With(Core::Crypto::Sha256Hex(Token)), "GET", "/api").Status, 401); // what the database holds is no token
		CHECK_EQ(AskAs(With(Core::Crypto::NewToken()), "GET", "/api").Status, 401);
		CHECK_EQ(AskAs(With(std::string(5000, 'a')), "GET", "/api").Status, 401);
		CHECK_EQ(AskAs({{"Cookie", "theme=dark; session_id=" + Token + "; other=1"}}, "GET", "/api").Status, 200);
		CHECK_EQ(AskAs({{"Cookie", "xsession_id=" + Token}}, "GET", "/api").Status, 401);

		const std::string Second = CookieSet(In("sal", SalPw), "session_id");
		CHECK(!Second.empty() && Second != Token); // a new token at every login
		CHECK_EQ(AskAs(With(Second), "POST", "/api/session/logout", FJsonDoc::object()).Status, 200);
		CHECK_EQ(AskAs(With(Second), "GET", "/api").Status, 401);
		CHECK_EQ(AskAs(With(Token), "GET", "/api").Status, 200); // the other session goes on

		// Nothing the database holds is the token.
		const auto LastSeen = [&](const std::string& Of, int64_t SecondsAgo)
		{
			AsSystem([&](FEnv& Env)
			{
				const FRecordset Row = Base::Search(Env["res.users.session"], FDomain{{"token_hash", ST_EQ, Core::Crypto::Sha256Hex(Of)}});
				CHECK_EQ(Row.Num(), 1u);
				Base::Write(Row, Env.Vals({{"last_seen", FValue(FDatetimeValue{FDatetimeValue::Now().Micros - SecondsAgo * 1000000})}}));
				Env.Commit();
			});
		};
		AsSystem([&](FEnv& Env)
		{
			const FRecordset Rows = Base::Search(Env["res.users.session"], FDomain());
			CHECK(Rows.Num() >= 2u);
			for (uint32_t Index = 0; Index < Rows.Num(); ++Index)
			{
				CHECK(!Has(std::string(Rows[Index].Get("token_hash").AsStr()), Token.c_str()));
			}
		});
		// Six days without use: still alive, and the use is noted. Eight: over, and the row goes.
		LastSeen(Token, 6 * 24 * 3600);
		CHECK_EQ(AskAs(With(Token), "GET", "/api").Status, 200);
		AsSystem([&](FEnv& Env)
		{
			const FRecordset Row = Base::Search(Env["res.users.session"], FDomain{{"token_hash", ST_EQ, Core::Crypto::Sha256Hex(Token)}});
			CHECK(Row.Num() == 1 && FDatetimeValue::Now().Micros - Row.Get("last_seen").AsDatetime().Micros < 60 * 1000000LL);
		});
		LastSeen(Token, 8 * 24 * 3600);
		CHECK_EQ(AskAs(With(Token), "GET", "/api").Status, 401);
		AsSystem([&](FEnv& Env)
		{ CHECK(Base::Search(Env["res.users.session"], FDomain{{"token_hash", ST_EQ, Core::Crypto::Sha256Hex(Token)}}).IsEmpty()); });

		// Archiving a user ends their sessions, and they do not come back with the user.
		const std::string Third = CookieSet(In("sal", SalPw), "session_id");
		CHECK_EQ(AskAs(With(Third), "GET", "/api").Status, 200);
		const auto Active = [&](bool bActive)
		{
			AsSystem([&](FEnv& Env)
			{
				Base::Write(Env["res.users"].Browse({W.Sal}), Env.Vals({{"active", bActive}}));
				Env.Commit();
			});
		};
		Active(false);
		CHECK_EQ(AskAs(With(Third), "GET", "/api").Status, 401);
		CHECK_EQ(In("sal", SalPw).Status, 401);
		Active(true);
		CHECK_EQ(AskAs(With(Third), "GET", "/api").Status, 401);
		W.OwnClock();
		CHECK_EQ(In("sal", SalPw).Status, 200);
		// So does a password someone else sets.
		const std::string Fourth = CookieSet(In("sal", SalPw), "session_id");
		AsSystem([&](FEnv& Env)
		{
			Base::Write(Env["res.users"].Browse({W.Sal}), Env.Vals({{"password", SalPw}}));
			Env.Commit();
		});
		CHECK_EQ(AskAs(With(Fourth), "GET", "/api").Status, 401);
	});

	Run("logins: an unknown login and a wrong password read and cost the same, and the system, an empty password and a user without one never get in (L4, L5)", [&]
	{
		FLoginWorld W;
		Core::Auth::PasswordChecks();
		const Server::FReply Unknown = In("nobody-here", "x");
		CHECK_EQ(Core::Auth::PasswordChecks(), uint64_t(1));
		const Server::FReply Wrong = In("nia", "not it");
		CHECK_EQ(Core::Auth::PasswordChecks(), uint64_t(1));
		CHECK(Unknown.Status == 401 && Wrong.Status == 401 && Unknown.Body == Wrong.Body);
		CHECK(Wrong.Headers.empty()); // no cookie for a refusal
		const std::pair<const char*, const char*> Never[] = {{"__system__", ""}, {"__system__", "admin"}, {"sam", ""}, {"sam", "anything"}, {"nia", ""}, {"", ""}, {"", "x"}, {"NIA", NiaPw}};
		for (const auto& [Login, Password] : Never)
		{
			const Server::FReply Reply = In(Login, Password);
			CHECK(Reply.Status == 401 && Reply.Body == Wrong.Body);
		}
		CHECK_EQ(Server::Handle("POST", "/api/session/login", R"({"login": ["nia"], "password": {"$ne": ""}})").Status, 401);
		CHECK_EQ(Server::Handle("POST", "/api/session/login", "not json").Status, 401);
		CHECK_EQ(Server::Handle("POST", "/api/session/login", "").Status, 401);
		CHECK_EQ(In("nia", std::string(2000, 'x')).Status, 401);
		W.OwnClock();
		CHECK_EQ(In("nia", NiaPw).Status, 200);
	});

	Run("logins: each wrong password doubles the wait up to 30 seconds, the right one is never refused, and a known browser is not slowed by others' guesses (L6)", [&]
	{
		FLoginWorld W;
		const std::string Device = CookieSet(In("sal", SalPw), "strata_device");
		CHECK(!Device.empty());
		for (int Index = 0; Index < 8; ++Index)
		{
			CHECK_EQ(In("sal", "a guess").Status, 401);
		}
		CHECK(W.Waits == (std::vector<double>{1, 2, 4, 8, 16, 30, 30})); // the first guess waits for nothing
		// The user at the browser they logged in from before: no wait, whatever others do to their login.
		W.Waits.clear();
		const Server::FReply Known = In("sal", SalPw, {{"Cookie", "strata_device=" + Device}});
		CHECK_EQ(Known.Status, 200);
		CHECK(W.Waits.empty());
		// That browser's own wrong guesses are counted for it alone.
		const std::string Next = CookieSet(Known, "strata_device");
		CHECK(!Next.empty() && Next != Device);
		CHECK_EQ(In("sal", "mistyped", {{"Cookie", "strata_device=" + Next}}).Status, 401);
		CHECK_EQ(In("sal", SalPw, {{"Cookie", "strata_device=" + Next}}).Status, 200);
		CHECK(W.Waits == (std::vector<double>{1}));
		// A device cookie that is used up, made up, or another user's is no help.
		W.Waits.clear();
		const std::string Nias = CookieSet(In("nia", NiaPw), "strata_device");
		for (const std::string& Cookie : {Device, std::string("made-up"), Nias})
		{
			CHECK_EQ(In("sal", "a guess", {{"Cookie", "strata_device=" + Cookie}}).Status, 401);
		}
		CHECK(W.Waits == (std::vector<double>{29, 30, 30})); // a second has passed since the last guess from elsewhere
		// From elsewhere the right password still gets in, after the wait already earned and no more.
		W.Waits.clear();
		CHECK_EQ(In("sal", SalPw).Status, 200);
		CHECK(W.Waits == (std::vector<double>{30}));
		// Getting in ends the count; and a count is forgotten after a quarter of an hour.
		W.Waits.clear();
		CHECK_EQ(In("sal", "a guess").Status, 401);
		CHECK_EQ(In("sal", "a guess").Status, 401);
		CHECK(W.Waits == (std::vector<double>{1}));
		W.Time += 16 * 60;
		W.Waits.clear();
		CHECK_EQ(In("sal", "a guess").Status, 401);
		CHECK(W.Waits.empty());
		CHECK_EQ(In("sal", "a guess").Status, 401);
		CHECK(W.Waits == (std::vector<double>{1})); // counted from one again, not from where it was
	});

	Run("logins: a fifth attempt that would have to wait is answered 503 at once, and the rest of the server goes on answering (L7)", [&]
	{
		FLoginWorld W;
		const Server::FHeaders Sal = LogIn("sal", SalPw);
		std::mutex Mu;
		std::condition_variable Go;
		bool bOpen = false;
		std::atomic<int> Sleeping{0}, Busy{0}, Refused{0};
		Core::Auth::SetClock([]
		{ return 5000.0; },
		                     [&](double)
		{
			++Sleeping;
			std::unique_lock Lock(Mu);
			Go.wait(Lock, [&]
			{ return bOpen; });
		});
		CHECK_EQ(In("nia", "a guess").Status, 401); // from here on, attempts on this login wait
		Core::Crypto::Argon2idMostAtOnce();
		std::vector<std::thread> Threads;
		std::string RetryAfter;
		std::mutex Note;
		for (int Index = 0; Index < 6; ++Index)
		{
			Threads.emplace_back([&]
			{
				const Server::FReply Reply = In("nia", "a guess");
				if (Reply.Status == 503)
				{
					std::lock_guard Lock(Note);
					RetryAfter = Reply.Header("Retry-After");
					++Busy;
				}
				else if (Reply.Status == 401)
				{
					++Refused;
				}
			});
		}
		for (int Tries = 0; Tries < 4000 && (Sleeping < 4 || Busy < 2); ++Tries)
		{
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
		}
		CHECK_EQ(Sleeping.load(), 4);
		CHECK_EQ(Busy.load(), 2);
		CHECK_EQ(RetryAfter, std::string("1"));
		CHECK_EQ(AskAs(Sal, "GET", "/api").Status, 200); // others are served meanwhile
		CHECK_EQ(In("sal", SalPw).Status, 200);          // and so is a login nobody is guessing at
		{
			std::lock_guard Lock(Mu);
			bOpen = true;
		}
		Go.notify_all();
		for (std::thread& Thread : Threads)
		{
			Thread.join();
		}
		CHECK_EQ(Refused.load(), 4);
		CHECK(Core::Crypto::Argon2idMostAtOnce() <= Core::Crypto::Argon2idAtOnce);
		W.OwnClock();
	});

	Run("logins: guesses at one's own password, once logged in, are held back too, wherever it is asked", [&]
	{
		FLoginWorld W;
		const Server::FHeaders Eva = LogIn("eva", EvaPw);
		const auto MakeKey = [&]
		{ return AskAs(Eva, "POST", "/api/session/apikeys", FJsonDoc{{"name", "more"}, {"password", "a guess"}}).Status; };
		std::mutex Mu;
		std::condition_variable Go;
		bool bOpen = false;
		std::atomic<int> Sleeping{0};
		Core::Auth::SetClock([]
		{ return 5000.0; },
		                     [&](double)
		{
			std::unique_lock Lock(Mu);
			++Sleeping;
			Go.wait(Lock, [&]
			{ return bOpen; });
		});
		CHECK_EQ(MakeKey(), 422); // from here on they wait
		std::vector<std::thread> Threads;
		for (int Index = 0; Index < 4; ++Index)
		{
			Threads.emplace_back(MakeKey);
		}
		for (int Tries = 0; Tries < 4000 && Sleeping < 4; ++Tries)
		{
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
		}
		CHECK_EQ(Sleeping.load(), 4);
		if (Sleeping == 4)
		{ // a fifth is turned away whichever way it comes; the password being right makes no difference
			CHECK_EQ(MakeKey(), 503);
			CHECK_EQ(AskAs(Eva, "POST", "/api/session/password", FJsonDoc{{"old", EvaPw}, {"new", "another good one"}}).Status, 503);
			CHECK_EQ(AskAs(Eva, "POST", "/api/session/password/give", FJsonDoc{{"id", W.Sal}, {"new", "something long"}, {"password", EvaPw}}).Status, 503);
		}
		{
			std::lock_guard Lock(Mu);
			bOpen = true;
		}
		Go.notify_all();
		for (std::thread& Thread : Threads)
		{
			Thread.join();
		}
		W.OwnClock();
		CHECK_EQ(LogIn("sal", SalPw).empty(), false); // nobody's password was changed
	});

	Run("logins: an API key is shown once and kept as a hash, works as its user, and stops when revoked, expired or its user must change password (L11, L12)", [&]
	{
		FLoginWorld W;
		const Server::FHeaders Sal = LogIn("sal", SalPw), Nia = LogIn("nia", NiaPw), Eva = LogIn("eva", EvaPw);
		const char* Keys = "/api/session/apikeys";
		CHECK_EQ(AskAs(Sal, "POST", Keys, J(R"({"name": "script", "password": "wrong"})")).Status, 422);
		CHECK_EQ(AskAs(Sal, "POST", Keys, FJsonDoc{{"password", SalPw}}).Status, 422); // a key has a name
		for (const char* Never : {"2001-01-01 00:00:00", "soon", "2031-02-30 00:00:00"})
		{
			CHECK_EQ(AskAs(Sal, "POST", Keys, FJsonDoc{{"name", "old"}, {"password", SalPw}, {"expiration", Never}}).Status, 422);
		}
		CHECK_EQ(AskAs(Sal, "GET", Keys).Body.size(), size_t(0));
		const FRemote Brief = AskAs(Sal, "POST", Keys, FJsonDoc{{"name", "brief"}, {"password", SalPw}, {"expiration", "2101-01-31 00:00:00"}});
		CHECK(Brief.Status == 200 && AskAs(Sal, "GET", Keys).Body[0]["expiration_date"] == "2101-01-31 00:00:00");
		for (const char* Whose : {"{}", R"({"id": "1"})", R"({"id": null})"})
		{ // which one is said with a number, or nothing is done
			CHECK_EQ(AskAs(Eva, "POST", "/api/session/apikeys/revoke", J(Whose)).Status, 422);
			CHECK_EQ(AskAs(Eva, "POST", "/api/session/apikeys/of", J(Whose)).Status, 422);
			CHECK_EQ(AskAs(Eva, "POST", "/api/session/password/give", J(Whose)).Status, 422);
		}
		CHECK_EQ(AskAs(Sal, "POST", "/api/session/apikeys/revoke", FJsonDoc{{"id", Brief.Body["id"]}}).Status, 200);
		const FRemote Made = AskAs(Sal, "POST", Keys, FJsonDoc{{"name", "script"}, {"password", SalPw}});
		CHECK_EQ(Made.Status, 200);
		const std::string Key = Made.Body.value("key", std::string());
		const st_id KeyId = Made.Body.value("id", int64_t(0));
		CHECK_EQ(Key.size(), size_t(40));
		const Server::FHeaders ByKey{{"Authorization", "Bearer " + Key}};

		// It works as sal: sal's order and no other.
		const FRemote Found = On(ByKey, "sale.order", "search");
		CHECK(Found.Status == 200 && Found.Body["ids"] == IdList({W.Own}));
		const FRemote Me = AskAs(ByKey, "GET", "/api/session");
		CHECK(Me.Status == 200 && Me.Body["uid"] == W.Sal);
		CHECK_EQ(AskAs({{"Authorization", "bearer " + Key}}, "GET", "/api").Status, 200);

		// Listed without the key; nothing kept is the key.
		const FRemote Listed = AskAs(Sal, "GET", Keys);
		CHECK(Listed.Status == 200 && Listed.Body.size() == 1 && Listed.Body[0]["name"] == "script" && Listed.Body[0]["id"] == KeyId);
		CHECK(!Has(Listed.Body.dump(), Key.c_str()) && !Has(Listed.Body.dump(), "sha256"));
		CHECK_EQ(AskAs(Nia, "GET", Keys).Body.size(), size_t(0));
		AsSystem([&](FEnv& Env)
		{
			const FRecordset Row = Env["res.users.apikeys"].Browse({KeyId});
			const std::string Kept(Row.Get("key").AsStr());
			CHECK(Kept == "$sha256$" + Core::Crypto::Sha256Hex(Key) && !Has(Kept, Key.c_str()));
			CHECK_EQ(std::string(Row.Get("index").AsStr()), Key.substr(0, 8));
		});

		// A key that leaked cannot make itself permanent.
		CHECK_EQ(AskAs(ByKey, "POST", "/api/session/password", FJsonDoc{{"old", SalPw}, {"new", "another good one"}}).Status, 403);
		CHECK_EQ(AskAs(ByKey, "POST", Keys, FJsonDoc{{"name", "more"}, {"password", SalPw}}).Status, 403);
		CHECK_EQ(AskAs(ByKey, "POST", "/api/session/apikeys/revoke", JF(R"({"id": #})", {KeyId})).Status, 403);
		CHECK_EQ(AskAs(ByKey, "GET", Keys).Status, 200);

		// Changed, cut or empty: no one.
		std::string Altered = Key;
		Altered[39] = Altered[39] == '0' ? '1' : '0';
		CHECK_EQ(AskAs({{"Authorization", "Bearer " + Altered}}, "GET", "/api").Status, 401);
		CHECK_EQ(AskAs({{"Authorization", "Bearer " + Key.substr(0, 39)}}, "GET", "/api").Status, 401);
		CHECK_EQ(AskAs({{"Authorization", "Bearer " + Key.substr(0, 8)}}, "GET", "/api").Status, 401);
		CHECK_EQ(AskAs({{"Authorization", "Bearer "}}, "GET", "/api").Status, 401);
		CHECK_EQ(AskAs({{"Authorization", "Digest " + Key}}, "GET", "/api").Status, 401); // as many letters, another word
		CHECK_EQ(AskAs({{"Authorization", "Bearer $sha256$" + Core::Crypto::Sha256Hex(Key)}}, "GET", "/api").Status, 401);

		// Past its date; of a user who must first choose a new password.
		const auto Set = [&](const char* Model, st_id Id, const char* Field, const FValue& Value)
		{
			AsSystem([&](FEnv& Env)
			{
				Base::Write(Env[Model].Browse({Id}), Env.Vals({{Field, Value}}));
				Env.Commit();
			});
		};
		Set("res.users.apikeys", KeyId, "expiration_date", FValue(FDatetimeValue{FDatetimeValue::Now().Micros - 1000000}));
		CHECK_EQ(AskAs(ByKey, "GET", "/api").Status, 401);
		Set("res.users.apikeys", KeyId, "expiration_date", FValue());
		CHECK_EQ(AskAs(ByKey, "GET", "/api").Status, 200);
		Set("res.users", W.Sal, "must_change_password", FValue(true));
		CHECK_EQ(AskAs(ByKey, "GET", "/api").Status, 401);
		Set("res.users", W.Sal, "must_change_password", FValue(false));
		CHECK_EQ(AskAs(ByKey, "GET", "/api").Status, 200);

		// Only its owner, or someone who manages users, takes it away.
		CHECK_EQ(AskAs(Nia, "POST", "/api/session/apikeys/revoke", JF(R"({"id": #})", {KeyId})).Status, 404);
		CHECK_EQ(AskAs(ByKey, "GET", "/api").Status, 200);
		CHECK_EQ(AskAs(Eva, "POST", "/api/session/apikeys/revoke", JF(R"({"id": #})", {KeyId})).Status, 200);
		CHECK_EQ(AskAs(ByKey, "GET", "/api").Status, 401);
		CHECK_EQ(AskAs(Sal, "GET", Keys).Body.size(), size_t(0));
	});

	Run("logins: a password set from the console is held to the same rules, logs the user in and ends their open sessions", [&]
	{
		FLoginWorld W;
		const Server::FHeaders Before = LogIn("nia", NiaPw);
		CHECK(!Before.empty());
		std::string Err;
		CHECK(!Core::Auth::SetPassword("nia", "short", Err) && Has(Err, "8 characters or more"));
		CHECK(!Core::Auth::SetPassword("nia", "nia", Err) && !Err.empty());
		CHECK(!Core::Auth::SetPassword("nobody-here", "long enough for anyone", Err) && Has(Err, "there is no user with the login 'nobody-here'"));
		CHECK(!Core::Auth::SetPassword("__system__", "long enough for anyone", Err)); // the system never logs in
		CHECK_EQ(AskAs(Before, "GET", "/api/session").Status, 200);                   // nothing changed so far
		CHECK(Core::Auth::SetPassword("nia", "set from the console", Err));
		CHECK_EQ(Err, std::string());
		CHECK_EQ(AskAs(Before, "GET", "/api/session").Status, 401);
		CHECK(LogIn("nia", NiaPw).empty());
		W.OwnClock();
		const Server::FReply Now = In("nia", "set from the console");
		CHECK(Now.Status == 200 && FJsonDoc::parse(Now.Body)["must_change_password"] == false);
		// It also gets an administrator past a password they were told to change and have lost.
		CHECK(Core::Auth::SetPassword("sam", "sam's from the console", Err));
		const Server::FReply Sam = In("sam", "sam's from the console");
		CHECK(Sam.Status == 200 && FJsonDoc::parse(Sam.Body)["must_change_password"] == false);
	});
}

static const FArea GArea("logins", {}, []
{
	LoginTests();
});
