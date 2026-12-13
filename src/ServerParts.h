// What the files of the remote interface share with each other and nobody else: Server.cpp and the
// Server*.cpp beside it. What a program that embeds the server uses is in Strata/Server.h.
#pragma once

#include <json.hpp>

#include "Core.h"
#include "Crypto.h"
#include "Exchange.h"
#include "Session.h"
#include "Strata/Server.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <condition_variable>
#include <deque>
#include <fstream>
#include <iostream>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <vector>

namespace Strata::Server
{

	using namespace Strata::Core;

	using FJson = nlohmann::ordered_json; // keeps fields in the order they were declared

	struct FProblem
	{ // a request that cannot be carried out, and the status to answer with
		int Status;
		std::string Message;
	};

	[[noreturn]] void Fail(int Status, std::string Message);

	FReply Reply(const FJson& Json, int Status = 200);

	FReply Problem(int Status, const std::string& Message);

	// A name the client sent, as shown back in a message.
	std::string Shown(std::string_view Text);

	// A request's environment is its user's: there is no way to make one without saying who
	// it is for, and none for the system (Host::NewEnvAs refuses user 1 and no one).
	// The environment of the request this thread is answering: what tells whether a model or a
	// field is there for the person asking (Core::KnowsModel, Core::FieldShown).
	extern thread_local Core::FEnv* GAsking;

	struct FRequest
	{
		explicit FRequest(const Core::Auth::FWho& Who)
			: Handle(Host::NewEnvAs(Who.Uid)), Env(Owner(Handle.get())), Before(GAsking)
		{
			GAsking = Env;
			if (!Who.bKey)
			{ // a session works in the companies it kept, or in the user's own until it chooses; a key in all of the user's
				Core::WorkIn(Env, Who.Companies, true);
			}
		}
		~FRequest()
		{
			GAsking = Before;
		}
		FRequest(const FRequest&) = delete;
		FRequest& operator=(const FRequest&) = delete;
		Core::FRequestNamesScope RequestNames; // what the request names that no code knows; before all that may hold such a name
		Host::FEnvPtr Handle;
		Core::FEnv* Env;
		Core::FEnv* Before;                   // the request this one was made inside of, if any
		bool bForm = false;                   // the values are a form still being filled in: all it holds, nothing to save
		std::deque<std::vector<st_id>> Lists; // id lists that values point at
		std::deque<FDomain> Domains;
		std::deque<st_domain> RawDomains;
		std::map<std::pair<const FModelClass*, st_id>, std::string> Names; // display names looked up so far

		FRecordset All(FModelClass* Model)
		{
			return FRecordset(Env->Raw(), st_rs{&Env->Cache(Model)->Abi, nullptr, 0, 0});
		}
	};

	[[noreturn]] void Raise(Core::FEnv* Env);

	FModelClass* FindModel(FRequest& Rq, const std::string& Name);

	// Whether the field is there for the person asking: not a secret one, and not one kept for
	// roles they hold none of.
	bool Seen(const FModelClass* Model, const Core::FField& Field);

	// What a path under /api that leads nowhere is answered with. The list of apps is not named:
	// it is the administrators', and for anyone else it is one of these paths.
	std::string NoSuchPath(const std::string& Name);

	// Requests run side by side. Installing, upgrading or removing an app changes tables and classes
	// under all of them, so it runs alone: it waits until those that are being answered are done, and
	// the ones that come meanwhile wait at the gate for it. Nobody is turned away or logged out.
	class FGate
	{
	public:
		void Enter()
		{
			std::unique_lock Lock(Mu);
			Moved.wait(Lock, [this]
			{ return !bAlone; });
			++Inside;
		}
		void Leave()
		{
			const std::lock_guard Lock(Mu);
			--Inside;
			Moved.notify_all();
		}
		// False when the others are not done within this time (a long job), or somebody else is changing the apps.
		bool Alone(std::chrono::milliseconds Patience)
		{
			std::unique_lock Lock(Mu);
			if (bAlone)
			{
				return false;
			}
			bAlone = true;
			if (Moved.wait_for(Lock, Patience, [this]
			{ return Inside == 0; }))
			{
				return true;
			}
			bAlone = false;
			Moved.notify_all();
			return false;
		}
		void Open()
		{
			const std::lock_guard Lock(Mu);
			bAlone = false;
			Moved.notify_all();
		}

	private:
		std::mutex Mu;
		std::condition_variable Moved;
		int Inside = 0;
		bool bAlone = false;
	};

	extern FGate GGate;
	extern std::atomic<int> GPatience; // milliseconds

	// Work that goes on beside other work: a request, a scheduled job.
	struct FInside
	{
		static thread_local bool bHere; // this thread is inside
		FInside()
		{
			GGate.Enter();
			bHere = true;
		}
		~FInside()
		{
			bHere = false;
			GGate.Leave();
		}
		FInside(const FInside&) = delete;
		FInside& operator=(const FInside&) = delete;
	};

	// An attempt to log in that sleeps out its delay is not inside meanwhile: a stranger who guesses passwords
	// would keep the apps from being changed, and everyone behind that change waiting.
	void StepOut(bool bAway);

	struct FAlone
	{
		FAlone()
		{
			if (!GGate.Alone(std::chrono::milliseconds(GPatience)))
			{
				Fail(503, "the server is busy with work that takes long, or somebody else is changing the apps: try again in a moment");
			}
		}
		~FAlone()
		{
			GGate.Open();
		}
		FAlone(const FAlone&) = delete;
		FAlone& operator=(const FAlone&) = delete;
	};

	// Whether the person asking administers the database (Settings). Only they are told which apps
	// there are, and which app gave a field or a method.
	bool Administers();

	const Core::FField& FieldOf(const FModelClass* Model, std::string_view Name);

	FModelClass* TargetOf(FRequest& Rq, const Core::FField& Field);

	st_value TextValue(const FJson& Json);

	// A value whose type the request itself decides (search values, "any value" arguments).
	st_value Loose(FRequest& Rq, const FJson& Json, const std::string& What);

	FVals ValsFrom(FRequest& Rq, const FModelClass* Model, const FJson& Json, const std::string& What);

	FDomain& DomainFrom(FRequest& Rq, const FModelClass* Model, const FJson& Json, uint32_t Limit);

	FRecordset RecordsFrom(FRequest& Rq, FModelClass* Model, const FJson& In, bool bRequired);

	void Only(const FJson& In, std::initializer_list<const char*> Known, const char* Action);

	FJson IdArray(const st_id* Ids, uint32_t Count);

	FJson Plain(const st_value& Value);

	const std::string& DisplayName(FRequest& Rq, FModelClass* Model, st_id Id);

	std::vector<uint32_t> SlotsFrom(const FModelClass* Model, const FJson* Fields);

	FJson RecordsJson(FRequest& Rq, const st_rs& Rs, const std::vector<uint32_t>& Slots);

	std::vector<uint64_t> ArgCodes(uint64_t Sig);

	// What a model shows people, in the language of the request (the context value
	// "lang"). The texts are keyed by model: "field.<name>" is a field's label,
	// "help.<name>" its help, "selection.<name>.<value>" a choice, "model" the
	// model's own description.
	std::string Shown(const FModelClass* Model, const std::string& Key, const std::string& Source);

	// The models that are there for the person asking, each in a line.
	FJson ModelsJson(FRequest& Rq);

	// What the person asking may do with the model's records besides reading them, by the rights
	// of their roles: a client leaves out the buttons that would be refused. A record rule may
	// still refuse a single record; that is found when it is tried.
	FJson MayJson(const FModelClass* Model);

	FJson ModelJson(const FModelClass* Model);

	FJson InfoJson(FRequest& Rq);

	// Every app whose library is in the folder: its state ("installed", "off", "uninstalled", or
	// "refused" with the reason), the newer version that waits ("newer"), and which apps need it.
	FJson AppsJson();

	// POST /api/apps/look                  looks through the folder again, for new apps and newer versions
	// POST /api/apps/<app>/install         with the apps it needs
	// POST /api/apps/<app>/upgrade         to the newer version that waits; without one, its data files again
	// POST /api/apps/<app>/what_goes       what uninstalling it would delete; changes nothing
	// POST /api/apps/<app>/uninstall       {"confirm": "<app>"}: the app and all it keeps
	// POST /api/apps/<app>/run_anyway      a library that was refused for the protections it was built without
	// Only for administrators (Settings), to anyone else there is no such path. A library is never
	// taken from a request: only the folder on the server is looked at. Answers {"apps": [...], "found": [...]}.
	FReply ChangeApps(const Core::Auth::FWho& Who, const std::string& Method, const std::vector<std::string>& Parts, const std::string& Body);

	FJson DoSearch(FRequest& Rq, FModelClass* Model, const FJson& In);

	// How many records a search would find, without fetching them.
	FJson DoCount(FRequest& Rq, FModelClass* Model, const FJson& In);

	FJson DoRead(FRequest& Rq, FModelClass* Model, const FJson& In);

	FJson DoCreate(FRequest& Rq, FModelClass* Model, const FJson& In);

	// Runs one of Exchange.h's functions; a request it calls malformed is answered as any other.
	template <class F>
	FJson Exchanged(const F& Body)
	{
		try
		{
			return Body();
		}
		catch (const Exchange::FMalformed& Exception)
		{
			Fail(400, Exception.what());
		}
	}

	// The records named, or all those a search finds, as a file; see Exchange.h.
	FJson DoExport(FRequest& Rq, FModelClass* Model, const FJson& In);

	FJson DoImport(FRequest& Rq, FModelClass* Model, const FJson& In);

	// The same values for several records, or, as "each", its own for each of them: all of it or nothing.
	FJson DoWrite(FRequest& Rq, FModelClass* Model, const FJson& In);

	// Records put in the order given, by a whole number field that keeps it. `moved`, a record that was
	// dragged, gets its new values first: {"id": 7, "values": {"stage_id": 3}}, all of it or nothing.
	// The list may be the first part of a longer one, so the last keeps its number and those above get
	// lower ones, and only where the order is not already right: what comes after them, which was not
	// sent, stays after them. Two with the same number keep the order they have by the model's own.
	FJson DoResequence(FRequest& Rq, FModelClass* Model, const FJson& In);

	FJson DoUnlink(FRequest& Rq, FModelClass* Model, const FJson& In);

	FJson DoCall(FRequest& Rq, FModelClass* Model, const std::string& Name, const FJson& In);

	FJson DoCopy(FRequest& Rq, FModelClass* Model, const FJson& In);

	FJson DoDefaultGet(FRequest& Rq, FModelClass* Model, const FJson& In);

	FJson DoNameSearch(FRequest& Rq, FModelClass* Model, const FJson& In);

	FJson DoOnchange(FRequest& Rq, FModelClass* Model, const FJson& In);

	FJson DoExists(FRequest& Rq, FModelClass* Model, const FJson& In);

	FJson DoReadGroup(FRequest& Rq, FModelClass* Model, const FJson& In);

	// The menu, as a tree: [{"id", "name", "sequence", "action": {"model", "id", "res_model"} or null, "children": [...]}].
	// Only what is there for the person asking: an entry kept for roles they hold none of is left
	// out with everything under it, so is one that opens records they may not read, and so is one
	// that opens nothing and has nothing left under it. The menu itself is read as the system,
	// as views are: what a user gets of it is decided here, not by rights on ir.ui.menu.
	FJson MenusJson(FRequest& Rq);

	// A window action, ready for a client: its conditions and context as JSON, its kinds of view as a list.
	FJson ActionJson(FRequest& Rq, const std::string& IdText);

	// The language a request asks for with {"context": {"lang": "fr"}}, for the routes that are not about one model.
	struct FSpoken
	{
		std::string Before = Core::GLang;
		explicit FSpoken(const FJson& In)
		{
			if (In.is_object() && In.contains("context") && In["context"].is_object() && In["context"].contains("lang") && In["context"]["lang"].is_string())
			{
				Core::GLang = In["context"]["lang"].get<std::string>();
			}
		}
		~FSpoken()
		{
			Core::GLang = Before;
		}
	};

	const std::set<std::string>& BuiltIn();

	// Any action may come with "context": what travels with the work, as in Odoo
	// ({"active_test": false, "default_partner_id": 7, "date": "2026-01-31"}).
	FJson Act(FRequest& Rq, FModelClass* Model, const std::string& Action, const FJson& In);

	std::vector<std::string> SplitPath(const std::string& Path);

	// The first words after /api in the paths there are, besides /api/session, with what may follow.
	const std::map<std::string, std::vector<std::string>>& Top();

	FReply Route(const Core::Auth::FWho& Who, const std::string& Method, const std::string& Path, const std::string& Body);

} // namespace Strata::Server
