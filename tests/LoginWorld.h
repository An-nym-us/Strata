// The world the login, wire, settings and company tests start from: the sale app, users of each kind
// with a password, an order of two salespeople each, and a clock of the tests' own.
#pragma once

#include "Harness.h"

inline const char* const SalPw = "sal's own password";
inline const char* const NiaPw = "nia's own password";
inline const char* const EvaPw = "eva's own password";
inline const char* const AdminPw = "a good new password";

// Runs `Body` as the system, in an environment of its own.
inline void AsSystem(const std::function<void(FEnv&)>& Body)
{
	auto Handle = Host::NewEnv();
	FEnv Env(Handle.get());
	Body(Env);
}
// The headers of a request that carries this session's token.
inline Server::FHeaders With(const std::string& Token)
{
	return Server::FHeaders{{"Cookie", "session_id=" + Token}};
}
// The answer to a login.
inline Server::FReply In(const std::string& Login, const std::string& Password, const Server::FHeaders& Headers = {})
{
	return Server::Handle("POST", "/api/session/login", FJsonDoc{{"login", Login}, {"password", Password}}.dump(), Headers);
}
// Asks for an action on a model as someone.
inline FRemote On(const Server::FHeaders& Who, const std::string& Model, const std::string& Action, const FJsonDoc& Body = FJsonDoc::object())
{
	return AskAs(Who, "POST", "/api/models/" + Model + "/" + Action, Body);
}

// Made new at the start of each test. The administrator has AdminPw, unless the test asks for the
// database as it is first made (admin/admin, to be changed).
struct FLoginWorld
{
	st_id Sal = 0, Sam = 0, Nia = 0, Eva = 0;             // a salesperson with a password, one without, no role, manages users
	st_id Own = 0, Other = 0, OwnLine = 0, OtherLine = 0; // sal's order and sam's, with a line each
	st_id Partner = 0, Company = 0;
	double Time = 1000;        // the slowdown's clock is the tests': a wait is noted and passes at once
	std::vector<double> Waits; // what it made callers wait

	explicit FLoginWorld(bool bAdminKnown = true)
	{
		Begin({"sale", "thide"});
		OwnClock();
		AsSystem([&](FEnv& Env)
		{
			Company = Env.Ref("base.main_company").Id();
			const st_id Salesman = Env.Ref("sale.group_sale_salesman").Id();
			const auto User = [&](const char* Login, const std::vector<st_id>& Roles, const char* Password)
			{
				return Base::Create(Env["res.users"], Env.Vals({{"name", Login},
				                                                {"login", Login},
				                                                {"password", Password ? FValue(std::string_view(Password)) : FValue()},
				                                                {"group_ids", FValue::Ids(Roles)},
				                                                {"company_id", FValue::Ref(Company)},
				                                                {"company_ids", FValue::Ids({Company})}}))
				    .Id();
			};
			Sal = User("sal", {Salesman}, SalPw);
			Sam = User("sam", {Salesman}, nullptr);
			Nia = User("nia", {}, NiaPw);
			Eva = User("eva", {Env.Ref("base.group_erp_manager").Id()}, EvaPw);
			Partner = Base::Create(Env["res.partner"], Env.Vals({{"name", "Customer"}})).Id();
			const auto Order = [&](const char* Name, st_id User, double Price, st_id& Line)
			{
				const st_id Id = Base::Create(Env["sale.order"], Env.Vals({{"name", Name}, {"partner_id", FValue::Ref(Partner)}, {"user_id", FValue::Ref(User)}, {"company_id", FValue::Ref(Company)}})).Id();
				Line = Base::Create(Env["sale.order.line"], Env.Vals({{"name", "line"}, {"order_id", FValue::Ref(Id)}, {"price", Price}})).Id();
				return Id;
			};
			Own = Order("O-own", Sal, 10.0, OwnLine);
			Other = Order("O-other", Sam, 777.25, OtherLine);
			if (bAdminKnown)
			{
				Base::Write(Env.Ref("base.user_admin"), Env.Vals({{"password", AdminPw}, {"must_change_password", false}}));
			}
			Env.Commit();
		});
	}
	FLoginWorld(const FLoginWorld&) = delete;
	FLoginWorld& operator=(const FLoginWorld&) = delete;
	~FLoginWorld()
	{
		Core::Auth::SetClock(nullptr, nullptr);
	}
	// Forgets the waits so far and who made them.
	void OwnClock()
	{
		Waits.clear();
		Core::Auth::SetClock([this]
		{ return Time; },
		                     [this](double Wait)
		{
			Waits.push_back(Wait);
			Time += Wait;
		});
	}
};
