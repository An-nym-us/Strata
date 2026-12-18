// AI agents over MCP: a read tool keeps the stored computed values the framework settles while it reads, as a plain read does.
#include "worlds/LoginWorld.h"

using namespace Strata;

// A reading whose kept value is worked out from one that is worked out on every read.
struct FMcpReading : TModel<FMcpReading>
{
	static constexpr auto _name = "tmcp.reading";
	static constexpr auto _description = "Reading";
	FInteger Base = Integer("base");
	FInteger Twice = Integer("twice").Compute("_compute_twice").Depends({"base"});
	FInteger Kept = Integer("kept").Compute("_compute_kept").Depends({"twice"}).Store();

	STRATA_METHOD("_compute_twice", ComputeTwice)
	void ComputeTwice_Implementation()
	{
		for (const FRecordset One : *this)
		{
			One.Set("twice", One.Get("base").AsInt() * 2);
		}
	}

	STRATA_METHOD("_compute_kept", ComputeKept)
	void ComputeKept_Implementation()
	{
		for (const FRecordset One : *this)
		{
			One.Set("kept", One.Get("twice").AsInt() * 10);
		}
	}
};

STRATA_STATIC_APP(AppTmcp, "tmcp", "1.0", "")
{
	App.Register<FMcpReading>();
	App.Data("security/ir.model.access.csv", "id,name,model_id:id,group_id:id,perm_read,perm_write,perm_create,perm_unlink\n"
	                                         "reading_user,reading,model_tmcp_reading,base.group_user,1,0,0,0\n");
}

namespace
{
	FJsonDoc Looking(const char* App)
	{
		return {{"app", App}, {"look", true}, {"change", false}, {"delete", false}};
	}

	// Makes an agent for somebody who is logged in, with only the right to look at one app.
	Server::FHeaders MadeAgent(const Server::FHeaders& Who, const char* Password, const char* App)
	{
		const FRemote Out = AskAs(Who, "POST", "/api/session/agents", {{"name", "Reader"}, {"password", Password}, {"apps", FJsonDoc::array({Looking(App)})}});
		CHECK_EQ(Out.Status, 200);
		return {{"Authorization", "Bearer " + Out.Body["key"].get<std::string>()}};
	}

	// What a tool answered: its JSON when it went well.
	FJsonDoc Use(const Server::FHeaders& Key, const char* Tool, const FJsonDoc& Given)
	{
		const FRemote Out = AskAs(Key, "POST", "/api/mcp", {{"jsonrpc", "2.0"}, {"id", 1}, {"method", "tools/call"}, {"params", {{"name", Tool}, {"arguments", Given}}}});
		CHECK_EQ(Out.Status, 200);
		CHECK(Out.Body["result"]["isError"] == false);
		return FJsonDoc::parse(Out.Body["result"]["content"][0]["text"].get<std::string>());
	}

	// The kept value storage now holds, read alone in an environment of its own.
	int64_t StoredKept(st_id Id)
	{
		int64_t Out = 0;
		AsSystem([&](FEnv& Env)
		{ Out = Env["tmcp.reading"].Browse({Id}).Get("kept").AsInt(); });
		return Out;
	}
} // namespace

static const FArea GArea("mcp", {&AppTmcp}, []
{
	Run("mcp: a read tool keeps the stored value it settled while reading", []
	{
		const FLoginWorld World(true, {"sale", "tmcp"});
		const Server::FHeaders Agent = MadeAgent(LogIn("sal", SalPw), SalPw, "tmcp");
		st_id Id = 0;
		AsSystem([&](FEnv& Env)
		{
			Id = Base::Create(Env["tmcp.reading"], Env.Vals({{"base", 1}})).Id();
			Env.Commit();
		});
		CHECK_EQ(StoredKept(Id), int64_t(20));
		PutRaw("tmcp_reading", Id, "base", FValue(int64_t(2))); // the kept value 20 is now out of date
		const FJsonDoc Got = Use(Agent, "read_records", {{"model", "tmcp.reading"}, {"ids", {Id}}, {"fields", {"twice", "kept"}}});
		CHECK_EQ(Got["records"][0]["twice"], FJsonDoc(4));
		CHECK_EQ(Got["records"][0]["kept"], FJsonDoc(40));
		CHECK_EQ(StoredKept(Id), int64_t(40));
	});
});
