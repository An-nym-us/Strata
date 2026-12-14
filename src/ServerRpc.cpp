// Routing a request to its action, and JSON-RPC 2.0.
#include "ServerParts.h"

namespace Strata::Server
{

	FJson ParseBody(const std::string& Body)
	{
		if (Body.find_first_not_of(" \t\r\n") == std::string::npos)
		{
			return FJson::object();
		}
		FJson In;
		try
		{
			In = FJson::parse(Body);
		}
		catch (const FJson::parse_error& Exception)
		{
			RefuseRequest(400, "the request body is not valid JSON (the problem is at character " + std::to_string(Exception.byte) + ")");
		}
		if (!In.is_object())
		{
			RefuseRequest(400, "the request body must be a JSON object, like {\"ids\": [1]}");
		}
		return In;
	}

	void KeepChanges(FRequest& ClientRequest)
	{
		try
		{
			ClientRequest.Env->Commit();
		}
		catch (const FError& Exception)
		{
			RefuseRequest(409, Exception.what());
		}
	}

	bool RpcGuard(const std::function<void()>& Body, FRpcError& ErrorText)
	{
		try
		{
			Body();
			return true;
		}
		catch (const FProblem& Problem)
		{
			ErrorText = {Problem.Status == 404 || Problem.Status == 403 ? -32601 : Problem.Status == 409 ? -32001
			                                                                                             : -32602,
			             Problem.Message};
		}
		catch (const FFault& Exception)
		{ // a bug in an app: what went wrong is for the log, not for the client
			std::cerr << "strata server: a JSON-RPC call failed: " << Exception.what() << "\n";
			ErrorText = {-32603, "the server could not carry out the call"};
		}
		catch (const FError& Exception)
		{ // a model refused
			ErrorText = {-32000, Exception.what()};
		}
		catch (const FJson::exception&)
		{
			ErrorText = {-32602, "the params are not shaped the way this method expects"};
		}
		catch (const std::exception& Exception)
		{
			std::cerr << "strata server: a JSON-RPC call failed: " << Exception.what() << "\n";
			ErrorText = {-32603, "the server could not carry out the call"};
		}
		return false;
	}

	FJson RpcReply(const FJson& Id, const FJson* Result, const FRpcError* ErrorText)
	{
		FJson Json = FJson::object();
		Json["jsonrpc"] = "2.0";
		if (ErrorText)
		{
			FJson Item = FJson::object();
			Item["code"] = ErrorText->Code;
			Item["message"] = ErrorText->Message;
			Json["error"] = std::move(Item);
		}
		else
		{
			Json["result"] = *Result;
		}
		Json["id"] = Id;
		return Json;
	}

	namespace
	{

		// ---- JSON-RPC 2.0 ---------------------------------------------------------------------
		//
		// POST /api/rpc takes one call or a list of them (a batch):
		//   {"jsonrpc": "2.0", "id": 1, "method": "res.partner.search", "params": {"domain": [["name", "like", "A%"]]}}
		// "method" is "<model>.<action>", where the action is search, read, create,
		// write, unlink or a method of the model; "params" is what the plain route for
		// that action takes as its body. "info", "apps", "models" and "model" (with
		// {"model": ...}) describe the server.
		//
		// The calls of a batch run in the order given. On /api/rpc each is its own
		// transaction, so one can fail while the others are kept. On /api/rpc/atomic
		// the whole batch is one transaction: if a call fails, nothing is kept.

		FJson RpcRun(FRequest& ClientRequest, const std::string& Method, const FJson& Params)
		{
			if (!Params.is_object())
			{
				RefuseRequest(400, "\"params\" must be an object, like {\"ids\": [1]}");
			}
			const size_t DotAt = Method.rfind('.');
			if (DotAt == std::string::npos)
			{
				if (Method == "info")
				{
					return InfoJson(ClientRequest);
				}
				if (Method == "apps" && IsAdministrator())
				{
					return AppsJson();
				}
				if (Method == "models")
				{
					return ModelsJson(ClientRequest);
				}
				if (Method == "model")
				{
					if (!Params.contains("model") || !Params["model"].is_string())
					{
						RefuseRequest(400, "\"model\" is missing: the name of the model to describe");
					}
					return ModelJson(FindModel(ClientRequest, Params["model"].get_ref<const std::string&>()));
				}
				RefuseRequest(404, "there is no method '" + NameForMessage(Method) + "'; call '<model>.<action>', or info, models or model");
			}
			FModelClass* Model = FindModel(ClientRequest, Method.substr(0, DotAt));
			return RunActionInContext(ClientRequest, Model, Method.substr(DotAt + 1), Params);
		}

		FReply AnswerJsonRpc(const Core::Auth::FWho& Who, const std::string& Body, bool bAtomic)
		{
			static const FJson NoId = nullptr, NoParams = FJson::object();
			FJson In;
			try
			{
				In = FJson::parse(Body);
			}
			catch (const FJson::parse_error& Exception)
			{
				const FRpcError ErrorText{-32700, "the request is not valid JSON (the problem is at character " + std::to_string(Exception.byte) + ")"};
				return Reply(RpcReply(NoId, nullptr, &ErrorText));
			}
			const bool bBatch = In.is_array();
			if (bBatch && In.empty())
			{
				const FRpcError ErrorText{-32600, "a batch needs at least one call"};
				return Reply(RpcReply(NoId, nullptr, &ErrorText));
			}
			const size_t Count = bBatch ? In.size() : 1;

			struct FOutcome
			{
				const FJson* Id = &NoId;
				bool bAnswer = true; // false for a notification: a call without "id" gets no reply
				bool bRan = false, bOk = false;
				FJson Result;
				FRpcError ErrorText{0, ""};
			};
			std::vector<FOutcome> Outcomes(Count);

			// One call: checks its shape, then runs it in `ClientRequest`.
			const auto RunOne = [&](size_t Index, FRequest* Shared)
			{
				const FJson& Call = bBatch ? In[Index] : In;
				FOutcome& Outcome = Outcomes[Index];
				if (!Call.is_object() || !Call.contains("jsonrpc") || Call["jsonrpc"] != "2.0" || !Call.contains("method") || !Call["method"].is_string() ||
				    (Call.contains("id") && !Call["id"].is_string() && !Call["id"].is_number() && !Call["id"].is_null()))
				{
					if (Call.is_object() && Call.contains("id") && (Call["id"].is_string() || Call["id"].is_number()))
					{
						Outcome.Id = &Call["id"];
					}
					Outcome.ErrorText = {-32600, "a call looks like {\"jsonrpc\": \"2.0\", \"id\": 1, \"method\": \"res.partner.search\", \"params\": {}}"};
					return;
				}
				Outcome.bAnswer = Call.contains("id");
				if (Outcome.bAnswer)
				{
					Outcome.Id = &Call["id"];
				}
				const FJson& Params = Call.contains("params") ? Call["params"] : NoParams;
				Outcome.bRan = true;
				Outcome.bOk = RpcGuard(
					[&]
				{
					if (Shared)
					{
						Outcome.Result = RpcRun(*Shared, Call["method"].get_ref<const std::string&>(), Params);
					}
					else
					{
						FRequest ClientRequest(Who); // its own environment and transaction
						Outcome.Result = RpcRun(ClientRequest, Call["method"].get_ref<const std::string&>(), Params);
						KeepChanges(ClientRequest);
					}
				},
					Outcome.ErrorText);
			};

			if (!bAtomic)
			{
				for (size_t Index = 0; Index < Count; ++Index)
				{
					RunOne(Index, nullptr);
				}
			}
			else
			{
				size_t Failed = Count;
				FRpcError All{0, ""};
				const bool bUp = RpcGuard(
					[&]
				{
					FRequest ClientRequest(Who); // one environment and one transaction for the whole batch
					for (size_t Index = 0; Index < Count && Failed == Count; ++Index)
					{
						RunOne(Index, &ClientRequest);
						if (!Outcomes[Index].bOk)
						{
							Failed = Index;
						}
					}
					if (Failed == Count)
					{
						KeepChanges(ClientRequest);
					}
				},
					All);
				if (!bUp)
				{ // the environment could not be opened, or the changes could not be saved
					for (FOutcome& Outcome : Outcomes)
					{
						Outcome.bOk = false;
						Outcome.ErrorText = All;
					}
				}
				else if (Failed < Count)
				{
					for (size_t Index = 0; Index < Count; ++Index)
					{
						if (Index == Failed)
						{
							continue;
						}
						Outcomes[Index].bOk = false;
						Outcomes[Index].ErrorText = {-32002, std::string(Index < Failed ? "not kept" : "not run") + ": call " + std::to_string(Failed + 1) +
						                                         " of this batch failed, and the batch is all-or-nothing"};
					}
				}
			}

			FJson Out = FJson::array();
			for (const FOutcome& Outcome : Outcomes)
			{
				if (Outcome.bAnswer)
				{
					Out.push_back(RpcReply(*Outcome.Id, &Outcome.Result, Outcome.bOk ? nullptr : &Outcome.ErrorText));
				}
			}
			if (Out.empty())
			{ // only notifications: there is nothing to say
				FReply None;
				None.Status = 204;
				return None;
			}
			return Reply(bBatch ? Out : Out[0]);
		}

	} // namespace

	std::vector<std::string> SplitPath(const std::string& Path)
	{
		std::vector<std::string> Parts;
		size_t At = 0;
		const size_t End = std::min(Path.find('?'), Path.size());
		while (At < End)
		{
			size_t Next = Path.find('/', At);
			if (Next == std::string::npos || Next > End)
			{
				Next = End;
			}
			if (Next > At)
			{
				Parts.push_back(Path.substr(At, Next - At));
			}
			At = Next + 1;
		}
		return Parts;
	}

	// The first words after /api in the paths there are, besides /api/session, with what may follow.
	const std::map<std::string, std::vector<std::string>>& KnownPaths()
	{
		static const std::map<std::string, std::vector<std::string>> Names{
			{"actions", {"/<id>"}}, {"apps", {"", "/look", "/<app>/install", "/<app>/upgrade", "/<app>/what_goes", "/<app>/uninstall", "/<app>/run_anyway"}}, {"mcp", {""}}, {"menus", {""}}, {"models", {"", "/<model>", "/<model>/call/<method>"}}, {"rpc", {"", "/atomic"}}, {"sheets", {"/read", "/write"}}};
		return Names;
	}

	namespace
	{

		// JSON-RPC, at /api/rpc and /api/rpc/atomic.
		FReply AnswerRpcPath(const Core::Auth::FWho& Who, bool bPost, const std::vector<std::string>& Parts, const std::string& Body)
		{
			const bool bAtomic = Parts.size() == 3 && Parts[2] == "atomic";
			if (Parts.size() > 2 && !bAtomic)
			{
				RefuseRequest(404, "JSON-RPC lives at /api/rpc and /api/rpc/atomic");
			}
			if (!bPost)
			{
				RefuseRequest(405, "use POST for JSON-RPC");
			}
			return AnswerJsonRpc(Who, Body, bAtomic);
		}

		// What a client shows first; POST them with {"context": {"lang": ...}} for another language.
		FReply AnswerFirstScreens(const Core::Auth::FWho& Who, bool bPost, const std::vector<std::string>& Parts, const std::string& Body)
		{
			const FJson In = bPost && !Body.empty() ? ParseBody(Body) : FJson::object();
			const FSpoken Language(In);
			FRequest ClientRequest(Who);
			if (Parts[1] == "apps" && !IsAdministrator())
			{
				RefuseRequest(404, NoSuchPath(Parts[1]));
			}
			return Reply(Parts[1] == "menus" ? MenusJson(ClientRequest) : Parts[1] == "apps" ? AppsJson()
			                                                                                 : ActionJson(ClientRequest, Parts[2]));
		}

		// Turns a file into rows and rows into a file: no record is asked for.
		FReply AnswerSheets(bool bPost, const std::vector<std::string>& Parts, const std::string& Body)
		{
			if (!bPost)
			{
				RefuseRequest(405, "use POST for files");
			}
			const FJson In = ParseBody(Body);
			const FSpoken Language(In);
			Parts[2] == "read" ? RefuseUnknownKeys(In, {"data", "sheet", "separator", "context"}, "read") : RefuseUnknownKeys(In, {"name", "rows", "format", "context"}, "write");
			return Reply(AnswerExchange([&]
			{ return Parts[2] == "read" ? Exchange::ReadFile(In) : Exchange::MakeFile(In); }));
		}

		// Descriptions of what there is: nothing changes.
		FReply AnswerDescriptions(const Core::Auth::FWho& Who, bool bGet, const std::vector<std::string>& Parts)
		{
			FRequest ClientRequest(Who);
			FJson Out;
			if (Parts.size() == 1)
			{
				Out = InfoJson(ClientRequest);
			}
			else if (Parts.size() == 2 && Parts[1] == "models")
			{
				Out = ModelsJson(ClientRequest);
			}
			else if (Parts.size() == 3 && Parts[1] == "models")
			{
				Out = ModelJson(FindModel(ClientRequest, Parts[2]));
			}
			else
			{
				RefuseRequest(404, NoSuchPath(Parts[1]));
			}
			if (!bGet)
			{
				RefuseRequest(405, "use GET to read a description");
			}
			return Reply(Out);
		}

		// An action on a model's records.
		FReply AnswerAction(const Core::Auth::FWho& Who, bool bPost, const std::vector<std::string>& Parts, const std::string& Body)
		{
			FRequest ClientRequest(Who);
			if (Parts[1] != "models")
			{
				RefuseRequest(404, NoSuchPath(Parts[1]));
			}

			FModelClass* Model = FindModel(ClientRequest, Parts[2]);
			const std::string& Action = Parts[3];
			const bool bCall = Action == "call" && Parts.size() == 5;
			const bool bPlainAction = Parts.size() == 4 && BuiltIn().count(Action) > 0;
			if (!bCall && !bPlainAction)
			{
				RefuseRequest(404, "a model has search, search_read, count, read, create, write, unlink, copy, default_get, fields_get, get_views, name_search, onchange, exists, read_group, resequence, export, import and call/<method>; there is no '" + NameForMessage(Action) + "'");
			}
			if (!bPost)
			{
				RefuseRequest(405, "use POST for '" + Action + "'");
			}

			const FJson In = ParseBody(Body);
			const FJson Out = RunActionInContext(ClientRequest, Model, bCall ? "call/" + Parts[4] : Action, In); // a call takes a context like any action
			KeepChanges(ClientRequest);
			return Reply(Out);
		}

	} // namespace

	FReply Route(const Core::Auth::FWho& Who, const std::string& Method, const std::string& Path, const std::string& Body)
	{
		const std::vector<std::string> Parts = SplitPath(Path);
		if (Parts.empty() || Parts[0] != "api")
		{
			RefuseRequest(404, "nothing lives here; the interface is under /api");
		}
		const bool bGet = Method == "GET", bPost = Method == "POST";
		if (!bGet && !bPost)
		{
			RefuseRequest(405, "use GET or POST");
		}
		// A path missing from KnownPaths() is never reached, so no path can be left off the list the tests walk.
		// untested: the code below says the same of every path that is in neither
		if (Parts.size() >= 2 && !KnownPaths().count(Parts[1]))
		{
			RefuseRequest(404, NoSuchPath(Parts[1])); // untested: as above
		}
		if (Parts.size() >= 2 && Parts[1] == "rpc")
		{
			return AnswerRpcPath(Who, bPost, Parts, Body);
		}

		if ((Parts.size() == 2 && (Parts[1] == "menus" || Parts[1] == "apps")) || (Parts.size() == 3 && Parts[1] == "actions"))
		{
			return AnswerFirstScreens(Who, bPost, Parts, Body);
		}

		if (Parts.size() == 3 && Parts[1] == "sheets" && (Parts[2] == "read" || Parts[2] == "write"))
		{
			return AnswerSheets(bPost, Parts, Body);
		}

		if (Parts.size() <= 3)
		{
			return AnswerDescriptions(Who, bGet, Parts);
		}

		return AnswerAction(Who, bPost, Parts, Body);
	}

} // namespace Strata::Server
