// The remote interface: JSON over HTTP. See Strata/Server.h for the requests.
//
// Everything a client sends is checked against the models before it reaches
// them: names are looked up, never added, and each value is converted to the
// type its field or method argument has.
#ifdef _WIN32
#	ifndef NOMINMAX
#		define NOMINMAX
#	endif
#endif
#include <httplib.h>
#include <json.hpp>

#include "Core.h"
#include "Crypto.h"
#include "Exchange.h"
#include "Session.h"
#include "Strata/Server.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <iostream>
#include <condition_variable>
#include <fstream>
#include <mutex>
#include <optional>
#include <thread>

namespace Strata::Server
{

	using namespace Strata::Core;

	namespace
	{

		using FJson = nlohmann::ordered_json; // keeps fields in the order they were declared

		// ---- replies ----------------------------------------------------------------------

		struct FProblem
		{ // a request that cannot be carried out, and the status to answer with
			int Status;
			std::string Message;
		};
		[[noreturn]] void Fail(int Status, std::string Message)
		{
			throw FProblem{Status, std::move(Message)};
		}

		FReply Reply(const FJson& Json, int Status = 200)
		{
			FReply Reply;
			Reply.Status = Status;
			Reply.Body = Json.dump(-1, ' ', false, FJson::error_handler_t::replace); // text that is not UTF-8 never fails the reply
			return Reply;
		}
		FReply Problem(int Status, const std::string& Message)
		{
			FJson Error = FJson::object();
			Error["message"] = Message;
			FJson Json = FJson::object();
			Json["error"] = std::move(Error);
			return Reply(Json, Status);
		}

		// A name the client sent, as shown back in a message.
		std::string Shown(std::string_view Text)
		{
			return Text.size() > 80 ? std::string(Text.substr(0, 80)) + "..." : std::string(Text);
		}

		// ---- one request ------------------------------------------------------------------

		// A request's environment is its user's: there is no way to make one without saying who
		// it is for, and none for the system (Host::NewEnvAs refuses user 1 and no one).
		// The environment of the request this thread is answering: what tells whether a model or a
		// field is there for the person asking (Core::KnowsModel, Core::FieldShown).
		thread_local Core::FEnv* GAsking = nullptr;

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
			Host::FEnvPtr Handle;
			Core::FEnv* Env;
			Core::FEnv* Before;                   // the request this one was made inside of, if any
			std::deque<std::vector<st_id>> Lists; // id lists that values point at
			std::deque<FDomain> Domains;
			std::deque<st_domain> RawDomains;
			std::map<std::pair<const FModelClass*, st_id>, std::string> Names; // display names looked up so far

			FRecordset All(FModelClass* Model)
			{
				return FRecordset(Env->Raw(), st_rs{&Env->Cache(Model)->Abi, nullptr, 0, 0});
			}
		};

		[[noreturn]] void Raise(Core::FEnv* Env)
		{
			if (Env->Error.empty())
			{
				Env->Error = "the request failed";
			}
			Env->Rethrow();
		}

		FModelClass* FindModel(FRequest& Rq, const std::string& Name)
		{
			const st_name NameId = FindName(Name);
			FModelClass* Model = NameId ? Rq.Env->Reg->Get(NameId) : nullptr;
			if (!Model || !Core::KnowsModel(Rq.Env, Model))
			{ // a model the user is allowed nothing on is answered as one that does not exist
				Fail(404, "there is no model '" + Shown(Name) + "'");
			}
			return Model;
		}

		// Whether the field is there for the person asking: not a secret one, and not one kept for
		// roles they hold none of.
		bool Seen(const FModelClass* Model, const Core::FField& Field)
		{
			return GAsking && Core::FieldShown(GAsking, Model, Field);
		}

		// What a path under /api that leads nowhere is answered with. The list of apps is not named:
		// it is the administrators', and for anyone else it is one of these paths.
		std::string NoSuchPath(const std::string& Name)
		{
			return "there is no '" + Shown(Name) + "' under /api; there are /api/models, /api/menus and /api/actions/<id>";
		}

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
		FGate GGate;
		std::atomic<int> GPatience{GatePatience}; // milliseconds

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
		thread_local bool FInside::bHere = false;
		// An attempt to log in that sleeps out its delay is not inside meanwhile: a stranger who guesses passwords
		// would keep the apps from being changed, and everyone behind that change waiting.
		void StepOut(bool bAway)
		{
			if (!FInside::bHere)
			{
				return;
			}
			if (bAway)
			{
				GGate.Leave();
			}
			else
			{
				GGate.Enter();
			}
		}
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
		bool Administers()
		{
			return GAsking && Core::HoldsNamed(GAsking, {"base.group_system"});
		}

		int FindField(const FModelClass* Model, std::string_view Name)
		{
			const st_name NameId = FindName(Name);
			return NameId ? Model->Find(NameId) : -1;
		}

		const Core::FField& FieldOf(const FModelClass* Model, std::string_view Name)
		{
			const int Fi = FindField(Model, Name);
			if (Fi < 0 || !Seen(Model, Model->Fields[static_cast<size_t>(Fi)]))
			{ // every name a request gives comes through here: a secret field (a password, a key, a
				// token's hash) and one kept for other roles are answered as a field that does not exist
				Fail(400, Core::NoSuchField(Model, Shown(Name)));
			}
			return Model->Fields[static_cast<size_t>(Fi)];
		}

		FModelClass* TargetOf(FRequest& Rq, const Core::FField& Field)
		{
			return Field.Co ? Field.Co : (Field.Comodel ? Rq.Env->Reg->Get(Field.Comodel) : nullptr);
		}

		// ---- what the client sent, turned into values --------------------------------------

		// A record a request links to must be one its user may read: a link is not a way to reach
		// a record the rules hide, nor to learn that it exists (the refusal reads as for a missing one).
		void RequireLinkable(FRequest& Rq, FModelClass* Target, const st_id* Ids, uint32_t Count)
		{
			if (!Target || !Count)
			{
				return;
			}
			Core::RequireRight(Rq.Env, Target, ST_PERM_READ);
			if (Core::Ruled(Rq.Env, Target, ST_PERM_READ))
			{
				Core::RequireRows(Rq.Env, Target, ST_PERM_READ, std::vector<st_id>(Ids, Ids + Count));
			}
		}

		st_value IdList(FRequest& Rq, const FJson& Json, const std::string& What, uint32_t Type = ST_IDS)
		{
			if (!Json.is_array())
			{
				Fail(400, What + " expects a list of record ids");
			}
			std::vector<st_id>& List = Rq.Lists.emplace_back();
			for (const FJson& Item : Json)
			{
				if (!Item.is_number_integer())
				{
					Fail(400, What + " expects a list of record ids");
				}
				List.push_back(Item.get<int64_t>());
			}
			return FValue::Ids(List.data(), static_cast<uint32_t>(List.size()), Type).Raw;
		}

		st_value TextValue(const FJson& Json)
		{
			return FValue(std::string_view(Json.get_ref<const std::string&>())).Raw;
		}

		// A value whose type the request itself decides (search values, "any value" arguments).
		st_value Loose(FRequest& Rq, const FJson& Json, const std::string& What)
		{
			switch (Json.type())
			{
				case FJson::value_t::null:
					return st_value{};
				case FJson::value_t::boolean:
					return FValue(Json.get<bool>()).Raw;
				case FJson::value_t::number_integer:
				case FJson::value_t::number_unsigned:
					return FValue(Json.get<int64_t>()).Raw;
				case FJson::value_t::number_float:
					return FValue(Json.get<double>()).Raw;
				case FJson::value_t::string:
					return TextValue(Json);
				case FJson::value_t::array:
					return IdList(Rq, Json, What);
				case FJson::value_t::object:
				case FJson::value_t::binary:
				case FJson::value_t::discarded:
					break;
			}
			Fail(400, What + " cannot be an object");
		}

		FVals ValsFrom(FRequest& Rq, const FModelClass* Model, const FJson& Json, const std::string& What);

		// Changes to the records of a to-many field, written as Odoo writes them.
		st_value CommandList(FRequest& Rq, const Core::FField& Field, const FJson& Json, const std::string& What)
		{
			if (!Field.Co)
			{
				Fail(400, What + " refers to a model that is not installed");
			}
			const std::string Shape = What + " takes a list of record ids, or commands: [0, 0, {values}] creates, [1, id, {values}] updates, [2, id] deletes, [3, id] takes out, "
			                                 "[4, id] puts in, [5] empties, [6, 0, [ids]] replaces";
			auto* Commands = static_cast<st_command*>(Rq.Env->Arena.Alloc(sizeof(st_command) * Json.size()));
			uint32_t Count = 0;
			for (const FJson& Item : Json)
			{
				if (!Item.is_array() || Item.empty() || !Item[0].is_number_integer())
				{
					Fail(400, Shape);
				}
				st_command Command{};
				const int64_t Op = Item[0].get<int64_t>();
				Command.op = static_cast<uint32_t>(Op);
				const bool bHasId = Item.size() >= 2 && Item[1].is_number_integer() && Item[1].get<int64_t>() > 0;
				const bool bHasValues = Item.size() == 3 && Item[2].is_object();
				switch (Op)
				{
					case ST_CMD_CREATE:
						if (!bHasValues)
						{
							Fail(400, Shape);
						}
						Command.vals = ValsFrom(Rq, Field.Co, Item[2], What).Raw();
						break;
					case ST_CMD_UPDATE:
						if (!bHasId || !bHasValues)
						{
							Fail(400, Shape);
						}
						Command.id = Item[1].get<int64_t>();
						Command.vals = ValsFrom(Rq, Field.Co, Item[2], What).Raw();
						break;
					case ST_CMD_DELETE:
					case ST_CMD_UNLINK:
					case ST_CMD_LINK:
						if (!bHasId)
						{
							Fail(400, Shape);
						}
						Command.id = Item[1].get<int64_t>();
						if (Op == ST_CMD_LINK)
						{
							RequireLinkable(Rq, Field.Co, &Command.id, 1);
						}
						break;
					case ST_CMD_CLEAR:
						break;
					case ST_CMD_SET:
					{
						if (Item.size() != 3)
						{
							Fail(400, Shape);
						}
						const st_value List = IdList(Rq, Item[2], What);
						Command.ids = List.u.ids;
						Command.n = List.len;
						RequireLinkable(Rq, Field.Co, List.u.ids, List.len);
						break;
					}
					default:
						Fail(400, Shape);
				}
				Commands[Count++] = Command;
			}
			st_value Value{};
			Value.type = ST_COMMANDS;
			Value.len = Count;
			Value.u.p = Commands;
			return Value;
		}

		// A value for one field, as create and write take it.
		st_value ForField(FRequest& Rq, const FModelClass* Model, const Core::FField& Field, const FJson& Json)
		{
			const std::string What = "field '" + Model->NameS + "." + NameOf(Field.Name) + "'";
			if (Json.is_null())
			{
				return st_value{};
			}
			if (IsMany(Field.Type))
			{
				if (Json.is_object())
				{
					if (Json.size() == 1 && Json.contains("add"))
					{
						const st_value List = IdList(Rq, Json["add"], What, ST_IDS_ADD);
						RequireLinkable(Rq, TargetOf(Rq, Field), List.u.ids, List.len);
						return List;
					}
					if (Json.size() == 1 && Json.contains("remove"))
					{
						return IdList(Rq, Json["remove"], What, ST_IDS_REMOVE);
					}
					Fail(400, What + " expects a list of record ids, or {\"add\": [...]} or {\"remove\": [...]}");
				}
				if (Json.is_array() && !Json.empty() && Json[0].is_array())
				{
					return CommandList(Rq, Field, Json, What);
				}
				const st_value List = IdList(Rq, Json, What);
				RequireLinkable(Rq, TargetOf(Rq, Field), List.u.ids, List.len);
				return List;
			}
			switch (Field.Type)
			{
				case ST_F_BOOL:
					if (!Json.is_boolean())
					{
						Fail(400, What + " expects true or false");
					}
					return FValue(Json.get<bool>()).Raw;
				case ST_F_INT:
					if (!Json.is_number_integer())
					{
						Fail(400, What + " expects a whole number");
					}
					return FValue(Json.get<int64_t>()).Raw;
				case ST_F_FLOAT:
				case ST_F_MONETARY:
					if (!Json.is_number())
					{
						Fail(400, What + " expects a number");
					}
					return FValue(Json.get<double>()).Raw;
				case ST_F_DATE:
					if (!Json.is_string())
					{
						Fail(400, What + " expects a date, like \"2026-12-31\"");
					}
					return TextValue(Json);
				case ST_F_DATETIME:
					if (!Json.is_string())
					{
						Fail(400, What + " expects a date and time, like \"2026-12-31 23:59:59\"");
					}
					return TextValue(Json);
				case ST_F_BINARY:
				{
					std::string Bytes;
					if (!Json.is_string() || !Core::Crypto::FromBase64(Json.get_ref<const std::string&>(), Core::Crypto::EBase64::Standard, Bytes))
					{
						Fail(400, What + " expects its bytes as base64 text");
					}
					const st_blob* Kept = Rq.Env->Blob(Bytes);
					return FValue::Bytes(std::string_view(Kept->data, Kept->len)).Raw;
				}
				case ST_F_JSON:
				{ // any JSON, given as itself and not as text holding it
					const st_blob* Kept = Rq.Env->Blob(Json.dump());
					return FValue(std::string_view(Kept->data, Kept->len)).Raw;
				}
				case ST_F_MANY2ONE:
				{
					// A record id, or the {"id": ..., "name": ...} that reading the field gives.
					const FJson* Id = &Json;
					if (Json.is_object() && Json.contains("id"))
					{
						Id = &Json["id"];
					}
					if (!Id->is_number_integer())
					{
						Fail(400, What + " expects a record id");
					}
					const st_id Linked = Id->get<int64_t>();
					if (Linked > 0)
					{
						RequireLinkable(Rq, TargetOf(Rq, Field), &Linked, 1);
					}
					return Linked > 0 ? FValue::Ref(Linked).Raw : st_value{};
				}
				default:
					if (!Json.is_string())
					{
						Fail(400, What + " expects text");
					}
					return TextValue(Json);
			}
		}

		FVals ValsFrom(FRequest& Rq, const FModelClass* Model, const FJson& Json, const std::string& What)
		{
			if (!Json.is_object())
			{
				Fail(400, What + " must be an object of field names and values, like {\"name\": \"Ada\"}");
			}
			FVals Vals(GApi->vals_new(Rq.Env->Raw()));
			for (auto It = Json.begin(); It != Json.end(); ++It)
			{
				const Core::FField& Field = FieldOf(Model, It.key());
				GApi->vals_set(Vals.Raw(), Field.Name, ForField(Rq, Model, Field, It.value()));
			}
			return Vals;
		}

		// A search path names a field, "id", or a walk through links ("line_ids.price").
		// It is checked here so that only names the models really have are ever kept.
		void CheckPath(FRequest& Rq, const FModelClass* Model, std::string_view Path)
		{
			for (int Depth = 0;; ++Depth)
			{
				if (Depth == 8)
				{
					Fail(400, "a search path goes through at most 8 fields");
				}
				const size_t Dot = Path.find('.');
				const std::string_view Head = Path.substr(0, Dot);
				if (Head == "id" && Dot == std::string_view::npos)
				{
					return;
				}
				const Core::FField& Field = FieldOf(Model, Head);
				if (Dot == std::string_view::npos)
				{
					return;
				}
				Model = TargetOf(Rq, Field);
				if (!Model)
				{
					Fail(400, "'" + Shown(Head) + "' does not lead to other records, so nothing can follow it in a search path");
				}
				Path = Path.substr(Dot + 1);
			}
		}

		st_op OpFrom(const FJson& Json)
		{
			const std::string& Text = Json.get_ref<const std::string&>();
			for (const auto& [Name, Op] : OpNames)
			{
				if (Text == Name)
				{
					return Op;
				}
			}
			Fail(400, "'" + Shown(Text) + "' is not a search operator; use =, !=, <, <=, >, >=, like, not like, ilike, not ilike, =like, =ilike, in, not in, child_of or parent_of");
		}

		FDomain& DomainFrom(FRequest& Rq, const FModelClass* Model, const FJson& Json, uint32_t Limit)
		{
			FDomain& Domain = Rq.Domains.emplace_back();
			if (!Json.is_null())
			{
				if (!Json.is_array())
				{
					Fail(400, "search conditions are a list, like [[\"name\", \"=\", \"Ada\"]]");
				}
				int64_t Open = 0; // conditions still owed to the "|", "&" and "!" read so far
				for (const FJson& Item : Json)
				{
					if (Open == 0)
					{
						Open = 1;
					}
					if (Item.is_string())
					{ // as Odoo writes them: "|" and "&" apply to the next two conditions, "!" to the next one
						const std::string& Sign = Item.get_ref<const std::string&>();
						if (Sign != "|" && Sign != "&" && Sign != "!")
						{
							Fail(400, "between search conditions only \"|\" (or), \"&\" (and) and \"!\" (not) may stand, each before what it applies to");
						}
						Domain.Operator(Sign == "|" ? ST_OR : (Sign == "&" ? ST_AND : ST_NOT));
						Open += Sign == "!" ? 0 : 1;
						continue;
					}
					--Open;
					if (!Item.is_array() || Item.size() != 3 || !Item[0].is_string() || !Item[1].is_string())
					{
						Fail(400, "a search condition is [field, operator, value], like [\"name\", \"=\", \"Ada\"]");
					}
					const std::string& Path = Item[0].get_ref<const std::string&>();
					CheckPath(Rq, Model, Path);
					const st_op Op = OpFrom(Item[1]);
					const std::string What = "the value searched for in '" + Shown(Path) + "'";
					const bool bLists = Op == ST_IN || Op == ST_NOT_IN;
					bool bValues = false; // a list of texts or other values, rather than of record ids
					for (size_t Index = 0; bLists && Item[2].is_array() && Index < Item[2].size(); ++Index)
					{
						bValues = bValues || !Item[2][Index].is_number_integer();
					}
					if (bValues)
					{ // one of these values: the same as so many "=" joined by "|"
						if (Op == ST_NOT_IN)
						{
							Domain.Operator(ST_NOT);
						}
						for (size_t Index = 1; Index < Item[2].size(); ++Index)
						{
							Domain.Operator(ST_OR);
						}
						for (const FJson& One : Item[2])
						{
							Domain.Where(Path, ST_EQ, FValue(Loose(Rq, One, What)));
						}
						continue;
					}
					// One id may stand for a list of one, as Odoo has it: ["user_ids", "in", 7].
					const bool bIds = bLists ? !Item[2].is_number_integer() : ((Op == ST_CHILD_OF || Op == ST_PARENT_OF) && Item[2].is_array());
					Domain.Where(Path, Op, FValue(bIds ? IdList(Rq, Item[2], What) : Loose(Rq, Item[2], What)));
				}
				if (Open != 0)
				{
					Fail(400, "the search conditions are incomplete: a \"|\", \"&\" or \"!\" has nothing after it to apply to");
				}
			}
			Domain.Limit(Limit);
			return Domain;
		}

		std::vector<st_id> IdsFrom(const FJson& In, bool bRequired)
		{
			std::vector<st_id> Ids;
			if (!In.contains("ids"))
			{
				if (bRequired)
				{
					Fail(400, "\"ids\" is missing: the list of record ids this applies to");
				}
				return Ids;
			}
			const FJson& Json = In["ids"];
			if (!Json.is_array())
			{
				Fail(400, "\"ids\" is a list of record ids");
			}
			for (const FJson& Item : Json)
			{
				if (!Item.is_number_integer() || Item.get<int64_t>() <= 0)
				{
					Fail(400, "\"ids\" is a list of record ids");
				}
				Ids.push_back(Item.get<int64_t>());
			}
			return Ids;
		}

		FRecordset RecordsFrom(FRequest& Rq, FModelClass* Model, const FJson& In, bool bRequired)
		{
			const std::vector<st_id> Ids = IdsFrom(In, bRequired);
			return FRecordset(Rq.Env->Raw(), Browse(Rq.Env, Rq.Env->Cache(Model), Ids.data(), static_cast<uint32_t>(Ids.size())));
		}

		void Only(const FJson& In, std::initializer_list<const char*> Known, const char* Action)
		{
			for (auto It = In.begin(); It != In.end(); ++It)
			{
				if (std::none_of(Known.begin(), Known.end(), [&](const char* Key)
				{ return It.key() == Key; }))
				{
					std::string List;
					for (const char* Key : Known)
					{
						List += (List.empty() ? "" : ", ") + std::string("\"") + Key + "\"";
					}
					Fail(400, "'" + Shown(It.key()) + "' is not understood by " + Action + ", which takes " + List);
				}
			}
		}

		// ---- values on their way out -------------------------------------------------------

		FJson IdArray(const st_id* Ids, uint32_t Count)
		{
			FJson Out = FJson::array();
			for (uint32_t Index = 0; Index < Count; ++Index)
			{
				Out.push_back(Ids[Index]);
			}
			return Out;
		}

		FJson Plain(const st_value& Value)
		{
			switch (Value.type)
			{
				case ST_BOOL:
					return Value.u.i != 0;
				case ST_INT:
				case ST_REF:
					return Value.u.i;
				case ST_FLOAT:
					return Value.u.f;
				case ST_STR:
					return std::string(Value.u.s, Value.len);
				case ST_DATE:
					return FDateValue{Value.u.i}.ToString();
				case ST_DATETIME:
					return FDatetimeValue{Value.u.i}.ToString();
				case ST_BYTES:
					return Core::Crypto::ToBase64(std::string_view(Value.u.s, Value.len), Core::Crypto::EBase64::Standard); // bytes travel in JSON as base64, as Odoo sends them
				case ST_IDS:
					return IdArray(Value.u.ids, Value.len);
				default:
					return nullptr;
			}
		}

		const std::string& DisplayName(FRequest& Rq, FModelClass* Model, st_id Id)
		{
			auto [It, Fresh] = Rq.Names.try_emplace({Model, Id});
			if (Fresh)
			{
				try
				{
					// The name of a linked record is shown also when the record itself is out of the
					// user's reach (Odoo reads it under sudo too): a link is not left as a bare number.
					It->second = std::string(Base::DisplayName(FRecordset(Rq.Env->Raw(), Browse(Rq.Env, Rq.Env->Cache(Model), &Id, 1)).Sudo()));
				}
				catch (const FError&)
				{ // the record is gone: the link is shown without a name
				}
			}
			return It->second;
		}

		FJson FieldValue(FRequest& Rq, FCache* Cache, uint32_t Row, uint32_t Slot)
		{
			const Core::FField& Field = Cache->Cls->Fields[Slot];
			if (IsMany(Field.Type) && Field.Co && Core::Narrowed(Rq.Env, Field.Co)) // untested (without "Field.Co"; without "Core::Narrowed): a list always has a model, and one that is not narrowed is only filtered in vain
			{                                                                       // a list names the records its reader may read and that are not archived, as in Odoo: the others are not counted either
				const st_rs Mine = Core::RelGet(Rq.Env, Cache, Row, Slot);
				if (!Rq.Env->Error.empty())
				{
					Raise(Rq.Env);
				}
				FJson Out = FJson::array();
				for (uint32_t Index = 0; Index < Mine.n; ++Index)
				{
					Out.push_back(Core::C(Mine.cache)->Ids[Mine.rows[Index]]);
				}
				return Out;
			}
			st_value Value{};
			if (!CellGet(Rq.Env, Cache, Row, Slot, &Value))
			{
				Raise(Rq.Env);
			}
			if (Value.type == ST_NULL)
			{
				return IsMany(Field.Type) ? FJson::array() : FJson(nullptr);
			}
			if (Value.type == ST_REF)
			{
				FJson Link = FJson::object();
				Link["id"] = Value.u.i;
				if (FModelClass* Target = TargetOf(Rq, Field))
				{
					Link["name"] = DisplayName(Rq, Target, Value.u.i);
				}
				return Link;
			}
			if (Field.Type == ST_F_JSON && Value.type == ST_STR)
			{
				FJson Document = FJson::parse(std::string_view(Value.u.s, Value.len), nullptr, false);
				return Document.is_discarded() ? FJson(nullptr) : Document;
			}
			return Plain(Value);
		}

		std::vector<uint32_t> SlotsFrom(const FModelClass* Model, const FJson* Fields)
		{
			std::vector<uint32_t> Slots;
			if (!Fields || Fields->is_null())
			{ // every field that is there for the person asking
				for (uint32_t Index = 0; Index < Model->Fields.size(); ++Index)
				{
					if (Seen(Model, Model->Fields[Index]))
					{
						Slots.push_back(Index);
					}
				}
				return Slots;
			}
			if (!Fields->is_array())
			{
				Fail(400, "\"fields\" is a list of field names");
			}
			for (const FJson& Name : *Fields)
			{
				if (!Name.is_string())
				{
					Fail(400, "\"fields\" is a list of field names");
				}
				const std::string& Text = Name.get_ref<const std::string&>();
				if (Text == "id")
				{
					continue; // always there
				}
				const Core::FField& Field = FieldOf(Model, Text);
				Slots.push_back(static_cast<uint32_t>(&Field - Model->Fields.data()));
			}
			return Slots;
		}

		FJson RecordsJson(FRequest& Rq, const st_rs& Rs, const std::vector<uint32_t>& Slots)
		{
			FJson Out = FJson::array();
			if (!Rs.cache)
			{
				return Out;
			}
			FCache* Cache = C(Rs.cache);
			// The edge's own check, whatever loaded these records: the user may read every one sent.
			// speed: after a search under the rules this asks nothing; after a method that read
			// under sudo it is one more query.
			Core::RequireReadable(Rq.Env, Cache, Rs);
			// speed: a JSON tree is built (a map node per field of every record) and then written out
			// as text. Writing the text straight from the cache's columns, with each field's name
			// looked up once and not per record, is the usual way to make search_read several times
			// faster on long lists.
			for (uint32_t Index = 0; Index < Rs.n; ++Index)
			{
				const uint32_t Row = Rs.rows[Index];
				FJson Record = FJson::object();
				Record["id"] = Cache->Ids[Row];
				for (uint32_t Slot : Slots)
				{
					Record[NameOf(Cache->Cls->Fields[Slot].Name)] = FieldValue(Rq, Cache, Row, Slot);
				}
				Out.push_back(std::move(Record));
			}
			return Out;
		}

		// ---- describing the models ---------------------------------------------------------

		const char* SigName(uint64_t Code)
		{
			switch (Code)
			{
				case ST_SIG_NOTHING:
					return "nothing";
				case ST_SIG_BOOL:
					return "boolean";
				case ST_SIG_INT:
					return "integer";
				case ST_SIG_FLOAT:
					return "float";
				case ST_SIG_TEXT:
					return "text";
				case ST_SIG_VALUE:
					return "value";
				case ST_SIG_VALS:
					return "values";
				case ST_SIG_RECORDS:
					return "records";
				case ST_SIG_DOMAIN:
					return "conditions";
				default:
					return "?";
			}
		}

		std::vector<uint64_t> ArgCodes(uint64_t Sig)
		{
			std::vector<uint64_t> Codes;
			for (Sig >>= 4; Sig; Sig >>= 4)
			{
				Codes.push_back(Sig & 15);
			}
			return Codes;
		}

		// Methods whose name starts with '_' are an app's own helpers. Records cannot
		// be passed as an argument from outside (the records a method runs on can).
		bool Remote(const std::string& Name, uint64_t Sig)
		{
			if (Name.empty() || Name[0] == '_')
			{
				return false;
			}
			for (uint64_t Code : ArgCodes(Sig))
			{
				if (Code == ST_SIG_RECORDS)
				{
					return false;
				}
			}
			return true;
		}

		FJson ValJson(const FVal& Value)
		{
			switch (Value.Type)
			{
				case ST_BOOL:
					return Value.IntValue != 0;
				case ST_INT:
				case ST_REF:
					return Value.IntValue;
				case ST_FLOAT:
					return Value.FloatValue;
				case ST_STR:
					return Value.StringValue;
				case ST_DATE:
				case ST_DATETIME:
					return Value.Text();
				default:
					return nullptr;
			}
		}

		// What a model shows people, in the language of the request (the context value
		// "lang"). The texts are keyed by model: "field.<name>" is a field's label,
		// "help.<name>" its help, "selection.<name>.<value>" a choice, "model" the
		// model's own description.
		std::string Shown(const FModelClass* Model, const std::string& Key, const std::string& Source)
		{
			if (Core::GLang.empty() || Source.empty())
			{
				return Source;
			}
			const std::string* Text = Core::TextFor(Core::GLang, Model->NameS, Key, Source);
			return Text ? *Text : Source;
		}

		FJson FieldJson(const FModelClass* Model, const Core::FField& Field)
		{
			FJson Json = FJson::object();
			const std::string Name = NameOf(Field.Name);
			Json["name"] = Name;
			Json["type"] = TypeName(Field.Type);
			Json["label"] = Shown(Model, "field." + Name, Field.Label);
			if (!Field.Help.empty())
			{
				Json["help"] = Shown(Model, "help." + Name, Field.Help);
			}
			Json["required"] = Field.Required();
			// A computed field is only read, unless a value set on it goes somewhere: a related field
			// declared with Readonly(false) (a company's name), or one with an inverse method.
			Json["readonly"] = (Field.Flags & ST_FF_READONLY) != 0 || (Field.Computed() && !Field.bWriteThrough && Field.InverseName.empty());
			Json["searchable"] = !Field.Computed() || Field.Stored();
			if (Field.Comodel)
			{
				Json["model"] = NameOf(Field.Comodel);
				if (Field.Type == ST_F_MANY2ONE && Field.Co && GAsking && Core::Allowed(GAsking, Field.Co, ST_PERM_READ))
				{ // the person asking may read such records: a screen can offer to open the one linked
					Json["open"] = true;
				}
				static const st_name ColorField = Intern("color");
				const int Color = Field.Co ? Field.Co->Find(ColorField) : -1;
				if (Color >= 0 && Field.Co->Fields[static_cast<size_t>(Color)].Type == ST_F_INT) // untested (>= as >): a model's first field is its name, not its colour
				{                                                                                // a tag, or a bar of a calendar, is drawn in the linked record's colour
					Json["colored"] = true;
				}
			}
			if (Field.Inverse)
			{
				Json["inverse"] = NameOf(Field.Inverse);
			}
			if (Field.Type == ST_F_MANY2ONE)
			{
				Json["on_delete"] = Field.Ondelete == ST_OD_CASCADE ? "cascade" : Field.Ondelete == ST_OD_RESTRICT ? "restrict"
				                                                                                                   : "set null";
			}
			if (!Field.Selection.empty())
			{
				FJson Choices = FJson::array();
				for (const auto& [Value, Label] : Field.Selection)
				{
					FJson Choice = FJson::object();
					Choice["value"] = Value;
					Choice["label"] = Shown(Model, "selection." + Name + "." + Value, Label);
					Choices.push_back(std::move(Choice));
				}
				Json["selection"] = std::move(Choices);
			}
			if (Field.bHasDefault)
			{
				Json["default"] = ValJson(Field.Def);
			}
			if (const Core::FRegistry::FSetting* Setting = GAsking ? GAsking->Reg->SettingOf(Field.Name) : nullptr; Setting && Setting->Model == Model)
			{ // a setting: whose it is (the database's, each company's, each user's), and that its value is never shown
				static constexpr const char* Levels[] = {"database", "company", "user"};
				Json["level"] = Levels[Setting->Level];
				Json["secret"] = Setting->bSecret;
			}
			if (Field.Digits >= 0)
			{
				Json["digits"] = Field.Digits;
			}
			if (Field.Size)
			{
				Json["size"] = Field.Size;
			}
			if (!Field.CurrencyField.empty())
			{
				Json["currency_field"] = Field.CurrencyField;
			}
			if (!Field.Domain.empty())
			{
				Json["domain"] = Field.Domain;
			}
			if (Field.Computed())
			{
				Json["computed"] = true;
				Json["stored"] = Field.Stored();
				Json["depends"] = Field.Depends;
				if (!Field.Related.empty())
				{
					std::string Path;
					for (st_name Step : Field.Related)
					{
						Path += (Path.empty() ? "" : ".") + NameOf(Step);
					}
					Json["related"] = Path;
				}
			}
			if (Field.bInherited)
			{
				Json["kept_on"] = NameOf(Field.ParentModel);
			}
			if (Administers())
			{
				Json["apps"] = Field.Apps;
			}
			return Json;
		}

		FJson ModelSummary(const FModelClass* Model)
		{
			FJson Json = FJson::object();
			Json["model"] = Model->NameS;
			Json["description"] = Shown(Model, "model", Model->Description);
			Json["order"] = Model->OrderSpec.empty() ? "id" : Model->OrderSpec;
			Json["abstract"] = Model->bAbstract;
			Json["transient"] = Model->bTransient;
			return Json;
		}

		// The models that are there for the person asking, each in a line.
		FJson ModelsJson(FRequest& Rq)
		{
			FJson Out = FJson::array();
			for (const auto& Model : Rq.Env->Reg->Models)
			{
				if (Core::KnowsModel(Rq.Env, Model.get()))
				{
					Out.push_back(ModelSummary(Model.get()));
				}
			}
			return Out;
		}

		// What the person asking may do with the model's records besides reading them, by the rights
		// of their roles: a client leaves out the buttons that would be refused. A record rule may
		// still refuse a single record; that is found when it is tried.
		FJson MayJson(const FModelClass* Model)
		{
			FJson Json = FJson::object();
			Json["create"] = GAsking && Core::Allowed(GAsking, Model, ST_PERM_CREATE);
			Json["write"] = GAsking && Core::Allowed(GAsking, Model, ST_PERM_WRITE);
			Json["unlink"] = GAsking && Core::Allowed(GAsking, Model, ST_PERM_UNLINK);
			return Json;
		}

		FJson ModelJson(const FModelClass* Model)
		{
			FJson Json = ModelSummary(Model);
			Json["may"] = MayJson(Model);
			if (Model->RecName)
			{
				Json["name_field"] = NameOf(Model->RecName);
			}
			FJson Fields = FJson::array();
			for (const Core::FField& Field : Model->Fields)
			{
				if (Seen(Model, Field))
				{ // a field that is not there for the person asking is not described
					Fields.push_back(FieldJson(Model, Field));
				}
			}
			Json["fields"] = std::move(Fields);
			FJson Methods = FJson::array();
			for (uint32_t Id = 1; Id < Model->ChainOwner.size(); ++Id)
			{
				if (Model->ChainOwner[Id].empty())
				{
					continue;
				}
				const uint64_t Sig = MethodSig(Id);
				const std::string Name = NameOf(MethodName(Id));
				FJson Method = FJson::object();
				Method["name"] = Name;
				FJson Args = FJson::array();
				for (uint64_t Code : ArgCodes(Sig))
				{
					Args.push_back(SigName(Code));
				}
				Method["args"] = std::move(Args);
				Method["returns"] = SigName(Sig & 15);
				Method["remote"] = Remote(Name, Sig);
				if (Administers())
				{
					Method["apps"] = Model->ChainOwner[Id]; // newest override first
				}
				Methods.push_back(std::move(Method));
			}
			Json["methods"] = std::move(Methods);
			return Json;
		}

		FJson InfoJson(FRequest& Rq)
		{
			FJson Json = FJson::object();
			Json["name"] = "strata";
			Json["interface"] = STRATA_ABI_VERSION;
			if (Administers())
			{
				FJson Apps = FJson::array();
				for (const FAppDef* AppDef : Rq.Env->Reg->Apps)
				{
					Apps.push_back(AppDef->Name);
				}
				Json["installed"] = std::move(Apps);
			}
			Json["default_limit"] = DefaultLimit;
			const FModelClass* const Inbox = Rq.Env->Reg->Get(FindName("mail.notification"));
			Json["inbox"] = Inbox && Allowed(Rq.Env, Inbox, ST_PERM_READ); // whether the top bar's bell and clock have something to show this person
			Json["languages"] = Host::Languages();                         // those the apps have texts for, besides the one they are written in
			return Json;
		}

		// Every app whose library is in the folder: its state ("installed", "off", "uninstalled", or
		// "refused" with the reason), the newer version that waits ("newer"), and which apps need it.
		FJson AppsJson()
		{
			FJson Out = FJson::array();
			const std::vector<Host::FAppInfo> Apps = Host::Apps();
			for (const Host::FAppInfo& Info : Apps)
			{
				FJson NeededBy = FJson::array(); // of those in use: they keep it from being removed
				for (const Host::FAppInfo& Other : Apps)
				{
					if (Other.State != "uninstalled" && std::find(Other.Depends.begin(), Other.Depends.end(), Info.Name) != Other.Depends.end())
					{
						NeededBy.push_back(Other.Name);
					}
				}
				Out.push_back({{"name", Info.Name}, {"version", Info.Version}, {"newer", Info.Newer}, {"summary", Info.Summary}, {"depends", Info.Depends}, {"needed_by", std::move(NeededBy)}, {"state", Info.State}, {"installed", Info.State == "installed"}});
			}
			for (const Host::FRefused& Each : Host::Refused())
			{
				Out.push_back({{"name", Each.Name}, {"state", "refused"}, {"why", Each.Why}, {"weak", Each.bWeak}, {"installed", false}});
			}
			return Out;
		}

		// POST /api/apps/look                  looks through the folder again, for new apps and newer versions
		// POST /api/apps/<app>/install         with the apps it needs
		// POST /api/apps/<app>/upgrade         to the newer version that waits; without one, its data files again
		// POST /api/apps/<app>/uninstall
		// POST /api/apps/<app>/run_anyway      a library that was refused for the protections it was built without
		// Only for administrators (Settings), to anyone else there is no such path. A library is never
		// taken from a request: only the folder on the server is looked at. Answers {"apps": [...], "found": [...]}.
		FReply ChangeApps(const Core::Auth::FWho& Who, const std::string& Method, const std::vector<std::string>& Parts)
		{
			{
				const FInside Inside;
				const FRequest Rq(Who);
				if (!Administers())
				{
					Fail(404, NoSuchPath(Parts[1]));
				}
			}
			if (Method != "POST")
			{
				Fail(405, "use POST to change the apps");
			}
			const std::string Action = Parts.back(), App = Parts.size() == 4 ? Parts[2] : "";
			FJson Out = FJson::object();
			std::string Err;
			bool bDone = false;
			const FAlone Alone;
			if (Parts.size() == 3 && Action == "look")
			{
				std::vector<std::string> Errors; // each is in the list too, as a refused library
				Out["found"] = Host::LookAgain(Errors);
				bDone = true;
			}
			else if (Action == "install" && !App.empty())
			{
				bDone = Host::Install({App}, Err);
			}
			else if (Action == "upgrade" && !App.empty())
			{
				bDone = Host::Upgrade({App}, Err);
			}
			else if (Action == "uninstall" && !App.empty())
			{
				bDone = Host::Uninstall(App, Err);
			}
			else if (Action == "run_anyway" && !App.empty())
			{
				bDone = Host::RunWeak(App, Err);
			}
			else
			{
				Fail(404, "under /api/apps there are look, <app>/install, <app>/upgrade, <app>/uninstall and <app>/run_anyway");
			}
			if (!bDone)
			{
				Fail(422, Err);
			}
			std::cerr << "strata server: user " << Who.Uid << ": apps, " << Action << " " << App << "\n"; // who changed what the server runs
			Out["apps"] = AppsJson();
			return Reply(Out);
		}

		// ---- the actions --------------------------------------------------------------------

		// The "order" of a search, when it gives one.
		void OrderFrom(FDomain& Domain, const FJson& In)
		{
			if (In.contains("order"))
			{
				if (!In["order"].is_string())
				{
					Fail(400, "\"order\" is text, like \"name desc, id\"");
				}
				try
				{
					Domain.OrderBy(In["order"].get<std::string>());
				}
				catch (const FError& Exception)
				{
					Fail(400, Exception.what());
				}
			}
		}

		FJson DoSearch(FRequest& Rq, FModelClass* Model, const FJson& In)
		{
			Only(In, {"domain", "limit", "offset", "order", "fields", "active_test"}, "search");
			uint32_t Limit = DefaultLimit;
			if (In.contains("limit"))
			{
				const FJson& Item = In["limit"];
				if (!Item.is_number_integer() || Item.get<int64_t>() < 0 || Item.get<int64_t>() > 1000000000)
				{
					Fail(400, "\"limit\" is a whole number; 0 means no limit");
				}
				Limit = static_cast<uint32_t>(Item.get<int64_t>());
			}
			// One record more than asked for is fetched, to tell whether there are more.
			static const FJson Everything; // no conditions
			FDomain& Domain = DomainFrom(Rq, Model, In.contains("domain") ? In["domain"] : Everything, Limit ? Limit + 1 : 0);
			if (In.contains("active_test") && In["active_test"] == false)
			{
				Domain.WithArchived();
			}
			if (In.contains("offset"))
			{
				const FJson& Item = In["offset"];
				if (!Item.is_number_integer() || Item.get<int64_t>() < 0 || Item.get<int64_t>() > 4000000000)
				{
					Fail(400, "\"offset\" is a whole number: how many records to skip");
				}
				Domain.Offset(static_cast<uint32_t>(Item.get<int64_t>()));
			}
			OrderFrom(Domain, In);
			st_rs Found = Base::Search(Rq.All(Model), Domain).Raw();
			const bool bMore = Limit && Found.n > Limit;
			if (bMore)
			{
				Found.n = Limit;
			}
			FJson Out = FJson::object();
			FJson Ids = FJson::array();
			for (uint32_t Index = 0; Index < Found.n; ++Index)
			{
				Ids.push_back(Found.cache->ids[Found.rows[Index]]);
			}
			Out["ids"] = std::move(Ids);
			Out["more"] = bMore; // the next page: the same search with "offset" raised, or with ["id", ">", <last id>] when in id order
			if (In.contains("fields"))
			{
				Out["records"] = RecordsJson(Rq, Found, SlotsFrom(Model, &In["fields"]));
			}
			return Out;
		}

		// How many records a search would find, without fetching them.
		FJson DoCount(FRequest& Rq, FModelClass* Model, const FJson& In)
		{
			Only(In, {"domain", "active_test", "limit"}, "count");
			static const FJson Everything;
			FDomain& Domain = DomainFrom(Rq, Model, In.contains("domain") ? In["domain"] : Everything, 0);
			if (In.contains("limit"))
			{ // no further than this: a list says "10,000+" without counting millions
				if (!In["limit"].is_number_unsigned() || In["limit"].get<uint64_t>() == 0 || In["limit"].get<uint64_t>() > UINT32_MAX)
				{
					Fail(400, "\"limit\" is the number to stop counting at, 1 or more");
				}
				Domain.Limit(In["limit"].get<uint32_t>());
			}
			if (In.contains("active_test") && In["active_test"] == false)
			{
				Domain.WithArchived();
			}
			FJson Out = FJson::object();
			Out["count"] = Base::SearchCount(Rq.All(Model), Domain);
			return Out;
		}

		FJson DoRead(FRequest& Rq, FModelClass* Model, const FJson& In)
		{
			Only(In, {"ids", "fields"}, "read");
			const FRecordset Records = RecordsFrom(Rq, Model, In, true);
			FJson Out = FJson::object();
			Out["records"] = RecordsJson(Rq, Records.Raw(), SlotsFrom(Model, In.contains("fields") ? &In["fields"] : nullptr));
			return Out;
		}

		FJson DoCreate(FRequest& Rq, FModelClass* Model, const FJson& In)
		{
			Only(In, {"values"}, "create");
			if (!In.contains("values"))
			{
				Fail(400, "\"values\" is missing: the field values of the new record");
			}
			if (In["values"].is_array())
			{ // a list of records: they are made together
				std::vector<st_vals*> Raw;
				for (const FJson& One : In["values"])
				{
					Raw.push_back(ValsFrom(Rq, Model, One, "each of \"values\"").Raw());
				}
				const st_rs Several = GApi->create_many(Rq.Env->Raw(), Rq.All(Model).Raw(), Raw.data(), static_cast<uint32_t>(Raw.size()));
				if (Rq.Env->Abi.error)
				{
					Raise(Rq.Env);
				}
				FJson Ids = FJson::array();
				for (uint32_t Index = 0; Index < Several.n; ++Index)
				{
					Ids.push_back(Several.cache->ids[Several.rows[Index]]);
				}
				FJson Out = FJson::object();
				Out["ids"] = std::move(Ids);
				return Out;
			}
			const FRecordset Made = Base::Create(Rq.All(Model), ValsFrom(Rq, Model, In["values"], "\"values\""));
			if (Made.IsEmpty())
			{
				throw FError("create did not return a record");
			}
			FJson Out = FJson::object();
			Out["id"] = Made.Id();
			return Out;
		}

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
		FJson DoExport(FRequest& Rq, FModelClass* Model, const FJson& In)
		{
			Only(In, {"ids", "domain", "active_test", "order", "fields", "format", "compatible"}, "export");
			if (In.contains("ids"))
			{
				return Exchanged([&]
				{ return Exchange::Export(Rq.Env, Model, RecordsFrom(Rq, Model, In, true), In); });
			}
			static const FJson Everything;
			FDomain& Domain = DomainFrom(Rq, Model, In.contains("domain") ? In["domain"] : Everything, 0);
			if (In.contains("active_test") && In["active_test"] == false) // untested (without "In.contains("active_test")"): what is not there is not false either
			{
				Domain.WithArchived();
			}
			OrderFrom(Domain, In);
			return Exchanged([&]
			{ return Exchange::Export(Rq.Env, Model, Base::Search(Rq.All(Model), Domain), In); });
		}

		FJson DoImport(FRequest& Rq, FModelClass* Model, const FJson& In)
		{
			Only(In, {"fields", "rows", "mode", "dates", "decimal", "tracking"}, "import");
			return Exchanged([&]
			{
				return Exchange::Import(Rq.Env, Model, In, [&Rq](const FModelClass* Of, const FJson& Values)
				{
					try
					{
						return ValsFrom(Rq, Of, Values, "a row");
					}
					catch (const FProblem& Problem)
					{ // about this row, not about the request
						throw FError(Problem.Message);
					}
				});
			});
		}

		// {"id": 7, "values": {...}}: a record and what changes on it.
		bool IsChange(const FJson& One)
		{
			return One.contains("id") && One["id"].is_number_integer() && One.contains("values"); // untested (without "One.contains("id")"): a name that is not there would be read
		}

		// The same values for several records, or, as "each", its own for each of them: all of it or nothing.
		FJson DoWrite(FRequest& Rq, FModelClass* Model, const FJson& In)
		{
			if (In.contains("each"))
			{
				Only(In, {"each"}, "write");
				if (!In["each"].is_array())
				{
					Fail(400, "\"each\" is a list of records and what changes on them, like [{\"id\": 7, \"values\": {\"name\": \"Ada\"}}]");
				}
				bool bAll = true;
				for (const FJson& One : In["each"])
				{
					if (One.size() != 2 || !IsChange(One))
					{
						Fail(400, "each of \"each\" is a record and what changes on it, like {\"id\": 7, \"values\": {\"name\": \"Ada\"}}");
					}
					bAll = DoWrite(Rq, Model, FJson{{"ids", FJson::array({One["id"]})}, {"values", One["values"]}})["ok"].get<bool>() && bAll;
				}
				return FJson{{"ok", bAll}};
			}
			Only(In, {"ids", "values"}, "write");
			if (!In.contains("values"))
			{
				Fail(400, "\"values\" is missing: the field values to change");
			}
			const FRecordset Records = RecordsFrom(Rq, Model, In, true);
			FJson Out = FJson::object();
			Out["ok"] = static_cast<bool>(Base::Write(Records, ValsFrom(Rq, Model, In["values"], "\"values\"")));
			return Out;
		}

		// The number one before (-1) or after (1) this one in an order.
		int64_t Beside(int64_t Number, int64_t Step)
		{
			if (Number == (Step < 0 ? INT64_MIN : INT64_MAX))
			{
				throw FError("there is no number left to put a record there: give the records near it smaller numbers");
			}
			return Number + Step;
		}

		// Records put in the order given, by a whole number field that keeps it. `moved`, a record that was
		// dragged, gets its new values first: {"id": 7, "values": {"stage_id": 3}}, all of it or nothing.
		// The list may be the first part of a longer one, so the last keeps its number and those above get
		// lower ones, and only where the order is not already right: what comes after them, which was not
		// sent, stays after them. Two with the same number keep the order they have by the model's own.
		FJson DoResequence(FRequest& Rq, FModelClass* Model, const FJson& In)
		{
			Only(In, {"ids", "field", "moved"}, "resequence");
			st_id Dragged = 0;
			if (In.contains("moved"))
			{
				const FJson& Moved = In["moved"];
				if (!IsChange(Moved))
				{
					Fail(400, "\"moved\" is the record dragged and what changes on it, like {\"id\": 7, \"values\": {\"stage_id\": 3}}");
				}
				Dragged = Moved["id"].get<st_id>();
				if (!Moved["values"].empty()) // untested (always so): no values change nothing
				{
					DoWrite(Rq, Model, FJson{{"ids", FJson::array({Moved["id"]})}, {"values", Moved["values"]}});
				}
			}
			const std::string Name = In.contains("field") && In["field"].is_string() ? In["field"].get<std::string>() : "sequence";
			const FRecordset Records = RecordsFrom(Rq, Model, In, false);
			const int Slot = Model->Find(FindName(Name));
			if (Slot < 0 || Model->Fields[static_cast<size_t>(Slot)].Type != ST_F_INT || !Seen(Model, Model->Fields[static_cast<size_t>(Slot)]))
			{
				Fail(400, "model '" + Model->NameS + "' keeps no order in a whole number field '" + Shown(Name) + "'");
			}
			const std::vector<st_id> Ids = Records.Ids();
			const FContextScope Archived = Records.Env().WithContext({{"active_test", false}});
			std::map<st_id, size_t> Place; // where each stands now
			for (const st_id Id : Base::Search(Records, FDomain{{"id", ST_IN, FValue::Ids(Records)}}).Ids())
			{
				Place.emplace(Id, Place.size());
			}
			int64_t Below = 0, BelowWas = 0; // the number the next one down has now, and had
			for (uint32_t Index = Records.Num(); Index-- > 0;)
			{
				const int64_t Was = Records[Index].Get(Name).AsInt();
				int64_t Number = Was;
				if (Index + 1 == Records.Num())
				{
					if (Index > 0 && Ids[Index] == Dragged)
					{ // dragged to the very end: after the one that was last
						Number = std::max(Was, Beside(Records[Index - 1].Get(Name).AsInt(), 1));
					}
				}
				else
				{
					const bool bInOrder = Place[Ids[Index]] < Place[Ids[Index + 1]];
					if (Was > Below || (Was == Below && !bInOrder))
					{
						Number = Was == BelowWas && bInOrder ? Below : Beside(Below, -1);
					}
				}
				if (Number != Was)
				{
					Base::Write(Records[Index], Records.Env().Vals({{Name, FValue(Number)}}));
				}
				Below = Number;
				BelowWas = Was;
			}
			return FJson{{"ok", true}};
		}

		FJson DoUnlink(FRequest& Rq, FModelClass* Model, const FJson& In)
		{
			Only(In, {"ids"}, "unlink");
			const FRecordset Records = RecordsFrom(Rq, Model, In, true);
			FJson Out = FJson::object();
			Out["ok"] = static_cast<bool>(Base::Unlink(Records));
			return Out;
		}

		FJson DoCall(FRequest& Rq, FModelClass* Model, const std::string& Name, const FJson& In)
		{
			Only(In, {"ids", "args"}, "call");
			const st_name NameId = FindName(Name);
			const uint32_t Id = NameId ? MethodFind(NameId) : 0;
			if (!Id || Id >= Model->Chains.size() || Model->Chains[Id].len == 0)
			{
				Fail(404, "model '" + Model->NameS + "' has no method '" + Shown(Name) + "'");
			}
			const uint64_t Sig = MethodSig(Id);
			if (Name[0] == '_')
			{
				Fail(403, "method '" + Name + "' is internal to its app (its name starts with '_') and cannot be called from outside");
			}

			static const FJson None = FJson::array();
			const FJson& Args = In.contains("args") ? In["args"] : None;
			const std::vector<uint64_t> Codes = ArgCodes(Sig);
			if (!Args.is_array() || Args.size() != Codes.size())
			{
				Fail(400, "method '" + Name + "' takes " + std::to_string(Codes.size()) + (Codes.size() == 1 ? " argument" : " arguments") +
				              ", given as the list \"args\"");
			}
			std::vector<st_value> Raw;
			for (size_t Index = 0; Index < Codes.size(); ++Index)
			{
				const FJson& Item = Args[Index];
				const std::string What = "argument " + std::to_string(Index + 1) + " of '" + Name + "'";
				st_value Value{};
				switch (Codes[Index])
				{
					case ST_SIG_BOOL:
						if (!Item.is_boolean())
						{
							Fail(400, What + " expects true or false");
						}
						Value = FValue(Item.get<bool>()).Raw;
						break;
					case ST_SIG_INT:
						if (!Item.is_number_integer())
						{
							Fail(400, What + " expects a whole number");
						}
						Value = FValue(Item.get<int64_t>()).Raw;
						break;
					case ST_SIG_FLOAT:
						if (!Item.is_number())
						{
							Fail(400, What + " expects a number");
						}
						Value = FValue(Item.get<double>()).Raw;
						break;
					case ST_SIG_TEXT:
						if (!Item.is_string())
						{
							Fail(400, What + " expects text");
						}
						Value = TextValue(Item);
						break;
					case ST_SIG_VALUE:
						Value = Loose(Rq, Item, What);
						break;
					case ST_SIG_VALS:
						Value.type = ST_PTR;
						Value.u.p = ValsFrom(Rq, Model, Item, What).Raw();
						break;
					case ST_SIG_DOMAIN:
						Rq.RawDomains.push_back(DomainFrom(Rq, Model, Item, 0).Raw());
						Value.type = ST_PTR;
						Value.u.p = &Rq.RawDomains.back();
						break;
					default:
						Fail(400, "method '" + Name + "' takes records as an argument, which a remote call cannot pass");
				}
				Raw.push_back(Value);
			}

			const FRecordset Self = RecordsFrom(Rq, Model, In, false);
			st_value Ret{};
			if (!GApi->call_dynamic(Rq.Env->Raw(), Self.Raw(), NameId, Raw.data(), static_cast<uint32_t>(Raw.size()), &Ret))
			{
				Raise(Rq.Env);
			}
			FJson Out = FJson::object();
			switch (Sig & 15)
			{
				case ST_SIG_BOOL:
					Out["result"] = Ret.u.i != 0;
					break;
				case ST_SIG_RECORDS:
					Out["result"] = Ret.type == ST_IDS ? IdArray(Ret.u.ids, Ret.len) : FJson::array();
					break;
				case ST_SIG_INT:
				case ST_SIG_FLOAT:
				case ST_SIG_TEXT:
				case ST_SIG_VALUE:
					Out["result"] = Plain(Ret);
					break;
				default:
					Out["result"] = nullptr;
					break;
			}
			return Out;
		}

		// Values a method gave for a record of `Model` (defaults, what an onchange sets), without the
		// fields that are not there for the person asking.
		FJson ValsJson(const FModelClass* Model, const FVals& Vals)
		{
			FJson Out = FJson::object();
			if (Vals.Raw())
			{
				for (const auto& [Key, Value] : reinterpret_cast<const FValsObj*>(Vals.Raw())->Items)
				{
					if (const int Fi = Model->Find(Key); Fi >= 0 && !Seen(Model, Model->Fields[static_cast<size_t>(Fi)])) // untested (without "Fi >= 0"): the values of a record are its fields'
					{
						continue;
					}
					Out[NameOf(Key)] = Value.type == ST_IDS ? IdArray(Value.u.ids, Value.len) : Plain(Value);
				}
			}
			return Out;
		}
		FJson IdsJson(const FRecordset& Records)
		{
			FJson Out = FJson::array();
			for (uint32_t Index = 0; Index < Records.Num(); ++Index)
			{
				Out.push_back(Records.Id(Index));
			}
			return Out;
		}
		FVals ValsOrNone(FRequest& Rq, FModelClass* Model, const FJson& In)
		{
			return In.contains("values") ? ValsFrom(Rq, Model, In["values"], "\"values\"") : FVals(GApi->vals_new(Rq.Env->Raw()));
		}

		FJson DoCopy(FRequest& Rq, FModelClass* Model, const FJson& In)
		{
			Only(In, {"ids", "values"}, "copy");
			const FRecordset Records = RecordsFrom(Rq, Model, In, true);
			FJson Out = FJson::object();
			Out["ids"] = IdsJson(Base::Copy(Records, ValsOrNone(Rq, Model, In)));
			return Out;
		}

		FJson DoDefaultGet(FRequest& Rq, FModelClass* Model, const FJson& In)
		{
			Only(In, {}, "default_get");
			FJson Out = FJson::object();
			Out["values"] = ValsJson(Model, Base::DefaultGet(Rq.All(Model)));
			return Out;
		}

		FJson DoNameSearch(FRequest& Rq, FModelClass* Model, const FJson& In)
		{
			Only(In, {"name", "domain", "limit"}, "name_search");
			static const FJson Everything;
			std::string Name;
			if (In.contains("name"))
			{
				if (!In["name"].is_string())
				{
					Fail(400, "\"name\" is the text to look for");
				}
				Name = In["name"].get<std::string>();
			}
			int64_t Limit = 100;
			if (In.contains("limit"))
			{
				if (!In["limit"].is_number_integer() || In["limit"].get<int64_t>() < 0 || In["limit"].get<int64_t>() > 1000000)
				{
					Fail(400, "\"limit\" is a whole number; 0 means no limit");
				}
				Limit = In["limit"].get<int64_t>();
			}
			const FDomain& Conditions = DomainFrom(Rq, Model, In.contains("domain") ? In["domain"] : Everything, 0);
			const FRecordset Found = Base::NameSearch(Rq.All(Model), Name, Conditions, Limit);
			FJson Out = FJson::object();
			FJson Pairs = FJson::array();
			for (uint32_t Index = 0; Index < Found.Num(); ++Index)
			{
				Pairs.push_back(FJson::array({Found.Id(Index), std::string(Base::DisplayName(Found[Index]))}));
			}
			Out["result"] = std::move(Pairs);
			return Out;
		}

		FJson DoOnchange(FRequest& Rq, FModelClass* Model, const FJson& In)
		{
			Only(In, {"id", "values", "field"}, "onchange");
			FRecordset Record = Rq.All(Model);
			if (In.contains("id") && !In["id"].is_null())
			{
				if (!In["id"].is_number_integer())
				{
					Fail(400, "\"id\" is the id of the record being edited; leave it out for a new record");
				}
				const st_id Id = In["id"].get<int64_t>();
				Record = FRecordset(Rq.Env->Raw(), Browse(Rq.Env, Rq.Env->Cache(Model), &Id, 1));
			}
			// An onchange runs the model's methods on what the form holds: only for someone who
			// could save the form. For a record that exists, they must be able to read and change it.
			Core::RequireRight(Rq.Env, Model, Record.IsEmpty() ? ST_PERM_CREATE : ST_PERM_WRITE);
			for (const uint32_t Perm : {uint32_t(ST_PERM_READ), uint32_t(ST_PERM_WRITE)})
			{
				if (!Record.IsEmpty() && Core::Ruled(Rq.Env, Model, Perm))
				{
					Core::RequireRows(Rq.Env, Model, Perm, {Record.Id()});
				}
			}
			std::string Field;
			if (In.contains("field"))
			{
				if (!In["field"].is_string())
				{
					Fail(400, "\"field\" is the name of the field that was changed");
				}
				Field = In["field"].get<std::string>();
				FieldOf(Model, Field); // a name the model does not have, or not for this user, is refused here
			}
			FJson Out = FJson::object();
			Out["value"] = ValsJson(Model, Base::Onchange(Record, ValsOrNone(Rq, Model, In), Field));
			return Out;
		}

		FJson DoExists(FRequest& Rq, FModelClass* Model, const FJson& In)
		{
			Only(In, {"ids"}, "exists");
			FJson Out = FJson::object();
			Out["ids"] = IdsJson(RecordsFrom(Rq, Model, In, true).Exists());
			return Out;
		}

		// Groups as a board's columns: the empty ones the field's group_expand method names join, all in
		// its order, after the one of records without a value. "folded" says which start closed (Odoo's `fold`).
		void Expand(FRequest& Rq, FModelClass* Model, const std::string& Key, const FDomain& Domain, size_t Totals, FJson& Groups, FJson& Out)
		{
			const int Slot = Model->Find(FindName(Key));
			const FField* Field = Slot < 0 ? nullptr : &Model->Fields[static_cast<size_t>(Slot)];
			Out["folded"] = FJson::array();
			if (!Field || Field->Type != ST_F_MANY2ONE)
			{
				return; // a choice's columns are known to the client; a date's are those that have records
			}
			std::vector<st_id> Ids;
			for (const FJson& Group : Groups)
			{
				if (Group[0].is_array())
				{
					Ids.push_back(Group[0][0].get<st_id>());
				}
			}
			std::vector<st_id> Wanted = Ids;
			if (Field->GroupExpandId)
			{
				const st_domain Raw = Domain.Raw();
				st_value Asked{};
				Asked.type = ST_PTR;
				Asked.u.p = &Raw;
				const st_value More = Rq.All(Model).CallDynamic(Field->GroupExpand, {FValue(Asked)}).Raw;
				Wanted.insert(Wanted.end(), More.u.ids, More.u.ids + More.len);
			}
			const FRecordset Columns = Base::Search(Rq.All(Field->Co), FDomain{{"id", ST_IN, FValue::Ids(Wanted)}});
			FJson Ordered = FJson::array();
			std::set<st_id> Placed;
			const auto Take = [&](const auto& Holds)
			{
				for (const FJson& Group : Groups)
				{
					if (Holds(Group[0]))
					{
						Ordered.push_back(Group);
					}
				}
			};
			Take([](const FJson& At)
			{ return !At.is_array(); });
			const int Fold = Field->Co->Find(FindName("fold"));
			const bool bFolds = Fold >= 0 && Field->Co->Fields[static_cast<size_t>(Fold)].Type == ST_F_BOOL && Seen(Field->Co, Field->Co->Fields[static_cast<size_t>(Fold)]);
			for (uint32_t Index = 0; Index < Columns.Num(); ++Index)
			{
				const st_id Id = Columns.Id(Index);
				Placed.insert(Id);
				if (std::find(Ids.begin(), Ids.end(), Id) == Ids.end())
				{
					FJson Empty = FJson::array({FJson::array({Id, DisplayName(Rq, Field->Co, Id)}), 0});
					Empty.insert(Empty.end(), Totals - 1, FJson(nullptr));
					Groups.push_back(std::move(Empty));
				}
				Take([Id](const FJson& At)
				{ return At.is_array() && At[0] == Id; });
				if (bFolds && Columns[Index].Get("fold").AsBool())
				{
					Out["folded"].push_back(Id);
				}
			}
			Take([&](const FJson& At)
			{ return At.is_array() && Placed.count(At[0].get<st_id>()) == 0; }); // records in a column the method did not name are not hidden
			Groups = std::move(Ordered);
		}

		FJson DoReadGroup(FRequest& Rq, FModelClass* Model, const FJson& In)
		{
			Only(In, {"domain", "groupby", "aggregates", "limit", "offset", "expand", "order"}, "read_group");
			static const FJson Everything;
			std::vector<std::string> KeyTexts, TotalTexts;
			const auto Names = [&](const char* Key, std::vector<std::string>& Texts)
			{
				if (!In.contains(Key))
				{
					return;
				}
				if (!In[Key].is_array())
				{
					Fail(400, std::string("\"") + Key + "\" is a list of texts, like [\"partner_id\", \"date_order:month\"] or [\"amount_total:sum\", \"__count\"]");
				}
				for (const FJson& Item : In[Key])
				{
					if (!Item.is_string())
					{
						Fail(400, std::string("\"") + Key + "\" is a list of texts");
					}
					Texts.push_back(Item.get<std::string>());
				}
			};
			Names("groupby", KeyTexts);
			Names("aggregates", TotalTexts);
			if (TotalTexts.empty())
			{
				TotalTexts.push_back("__count");
			}
			std::vector<st_name> Keys, Totals;
			for (const std::string& Text : KeyTexts)
			{
				Keys.push_back(Intern(Text));
			}
			for (const std::string& Text : TotalTexts)
			{
				Totals.push_back(Intern(Text));
			}
			uint32_t Limit = 0;
			if (In.contains("limit"))
			{
				if (!In["limit"].is_number_integer() || In["limit"].get<int64_t>() < 0 || In["limit"].get<int64_t>() > 1000000000)
				{
					Fail(400, "\"limit\" is a whole number; 0 means no limit");
				}
				Limit = static_cast<uint32_t>(In["limit"].get<int64_t>());
			}
			FDomain& Domain = DomainFrom(Rq, Model, In.contains("domain") ? In["domain"] : Everything, Limit);
			if (In.contains("offset"))
			{
				if (!In["offset"].is_number_integer() || In["offset"].get<int64_t>() < 0 || In["offset"].get<int64_t>() > 4000000000)
				{
					Fail(400, "\"offset\" is a whole number: how many groups to skip");
				}
				Domain.Offset(static_cast<uint32_t>(In["offset"].get<int64_t>()));
			}
			if (In.contains("order"))
			{ // "amount:sum desc": the groups with the most first
				if (!In["order"].is_string())
				{
					Fail(400, "\"order\" is a text, like \"amount_total:sum desc\"");
				}
				const std::string& Order = In["order"].get_ref<const std::string&>();
				const std::string By = Order.substr(0, Order.find_first_of(" ,"));
				if (std::find(KeyTexts.begin(), KeyTexts.end(), By) == KeyTexts.end() && std::find(TotalTexts.begin(), TotalTexts.end(), By) == TotalTexts.end())
				{
					Fail(400, "\"order\" names one of the \"groupby\" or \"aggregates\" asked for, not '" + Shown(By) + "'");
				}
				Domain.OrderBy(Order);
			}
			const st_domain Raw = Domain.Raw();
			const st_value* Cells = nullptr;
			uint32_t Rows = 0;
			if (!GApi->read_group(Rq.Env->Raw(), Rq.All(Model).Raw(), &Raw, Keys.data(), static_cast<uint32_t>(Keys.size()), Totals.data(), static_cast<uint32_t>(Totals.size()), &Cells, &Rows))
			{
				Raise(Rq.Env);
			}
			const size_t Width = Keys.size() + Totals.size();
			FJson Groups = FJson::array();
			for (uint32_t Row = 0; Row < Rows; ++Row)
			{
				FJson Line = FJson::array();
				for (size_t Column = 0; Column < Width; ++Column)
				{
					const st_value& Cell = Cells[Row * Width + Column];
					if (Cell.type == ST_REF && Column < Keys.size())
					{ // a link: the record's id and its name, as a list shows it
						const int Index = Model->Find(Intern(KeyTexts[Column].substr(0, KeyTexts[Column].find(':'))));
						FModelClass* Others = Index >= 0 ? Model->Fields[static_cast<size_t>(Index)].Co : nullptr;
						Line.push_back(FJson::array({Cell.u.i, Others ? DisplayName(Rq, Others, Cell.u.i) : std::string()}));
						continue;
					}
					Line.push_back(Plain(Cell));
				}
				Groups.push_back(std::move(Line));
			}
			FJson Out = FJson::object();
			if (In.contains("expand"))
			{
				if (!In["expand"].is_boolean() || Keys.size() != 1 || In.contains("limit") || In.contains("offset"))
				{
					Fail(400, "\"expand\" is true or false, for one \"groupby\" and no \"limit\" or \"offset\"");
				}
				if (In["expand"].get<bool>())
				{
					Expand(Rq, Model, KeyTexts[0], Domain, Totals.size(), Groups, Out);
				}
			}
			Out["groupby"] = KeyTexts;
			Out["aggregates"] = TotalTexts;
			Out["groups"] = std::move(Groups);
			return Out;
		}

		// ---- menus and actions: where a client starts ------------------------------------------

		std::string TextOf(const FRecordset& Record, std::string_view Field)
		{
			const FValue Value = Record.Get(Field);
			return Value.IsNull() ? std::string() : std::string(Value.AsStr());
		}

		// The names of a model's records that came from data files, by record: "sale.menu_root".
		// A menu or an action is translated under that name.
		std::map<st_id, std::string> ExternalIds(const Strata::FEnv& Env, const char* Model)
		{
			std::map<st_id, std::string> Out;
			// External ids are the administrators' to read; the ones of menus and actions name their texts for every user.
			const FRecordset Rows = Base::Search(Env.Sudo()["ir.model.data"], FDomain{{"model", ST_EQ, Model}});
			for (uint32_t Index = 0; Index < Rows.Num(); ++Index)
			{
				Out[static_cast<st_id>(Rows[Index].Get("res_id").AsInt())] = TextOf(Rows[Index], "module") + "." + TextOf(Rows[Index], "name");
			}
			return Out;
		}

		std::string NamedIn(const std::map<st_id, std::string>& Keys, const char* Model, st_id Id, const std::string& Source)
		{
			const auto Key = Keys.find(Id);
			const std::string* Text = Key == Keys.end() || Core::GLang.empty() ? nullptr : Core::TextFor(Core::GLang, Model, Key->second, Source);
			return Text ? *Text : Source;
		}

		// The model a window action opens, if the person asking may read it: only then is the action
		// there for them. Null for an action that is gone, too.
		const FModelClass* Opens(FRequest& Rq, const FRecordset& Action)
		{
			if (Action.IsEmpty())
			{
				return nullptr;
			}
			const st_name Name = FindName(TextOf(Action, "res_model"));
			const FModelClass* Model = Name ? Rq.Env->Reg->Get(Name) : nullptr;
			return Model && Core::Allowed(Rq.Env, Model, ST_PERM_READ) ? Model : nullptr;
		}

		// The menu, as a tree: [{"id", "name", "sequence", "action": {"model", "id", "res_model"} or null, "children": [...]}].
		// Only what is there for the person asking: an entry kept for roles they hold none of is left
		// out with everything under it, so is one that opens records they may not read, and so is one
		// that opens nothing and has nothing left under it. The menu itself is read as the system,
		// as views are: what a user gets of it is decided here, not by rights on ir.ui.menu.
		FJson MenusJson(FRequest& Rq)
		{
			const Strata::FEnv Env = Strata::FEnv(Rq.Env->Raw()).Sudo();
			const std::map<st_id, std::string> Keys = ExternalIds(Env, "ir.ui.menu");
			const FRecordset Menus = Base::Search(Env["ir.ui.menu"], FDomain().OrderBy("sequence, id"));
			const FRecordset Actions = Env["ir.actions.act_window"];
			std::set<st_id> Opening; // entries with an action the user may use
			std::map<st_id, FJson> Nodes;
			std::map<st_id, std::vector<st_id>> Children;
			for (uint32_t Index = 0; Index < Menus.Num(); ++Index)
			{
				const FRecordset Menu = Menus[Index];
				FJson Node = FJson::object();
				Node["id"] = Menu.Id();
				Node["name"] = NamedIn(Keys, "ir.ui.menu", Menu.Id(), TextOf(Menu, "name"));
				Node["sequence"] = Menu.Get("sequence").AsInt();
				const std::string Icon = TextOf(Menu, "web_icon"), Action = TextOf(Menu, "action");
				if (!Icon.empty())
				{
					Node["web_icon"] = Icon;
				}
				const size_t Comma = Action.find(',');
				Node["action"] = nullptr;
				if (!Core::HoldsAny(Rq.Env, Menu.Related("group_ids").Ids()) && !Menu.Related("group_ids").IsEmpty())
				{
					continue; // not for this user: nothing under it is reached either
				}
				if (Comma != std::string::npos)
				{
					const st_id ActionId = Core::WholeNumber(std::string_view(Action).substr(Comma + 1)).value_or(0);
					const FModelClass* Opened = Action.substr(0, Comma) == "ir.actions.act_window" ? Opens(Rq, Actions.Browse({ActionId}).Exists()) : nullptr;
					if (!Opened)
					{
						continue;
					}
					Node["action"] = FJson{{"model", Action.substr(0, Comma)}, {"id", ActionId}, {"res_model", Opened->NameS}};
					Opening.insert(Menu.Id());
				}
				Nodes[Menu.Id()] = std::move(Node);
				const FValue Parent = Menu.Get("parent_id");
				Children[Parent.IsNull() ? 0 : static_cast<st_id>(Parent.AsInt())].push_back(Menu.Id());
			}
			const std::function<FJson(st_id)> Below = [&](st_id Parent)
			{
				FJson Out = FJson::array();
				for (const st_id Id : Children[Parent])
				{
					FJson Node = Nodes[Id];
					Node["children"] = Below(Id);
					if (Opening.count(Id) || !Node["children"].empty())
					{ // an entry that opens nothing and holds nothing is not shown
						Out.push_back(std::move(Node));
					}
				}
				return Out;
			};
			return Below(0);
		}

		// A window action, ready for a client: its conditions and context as JSON, its kinds of view as a list.
		FJson ActionJson(FRequest& Rq, const std::string& IdText)
		{
			const Strata::FEnv Env(Rq.Env->Raw());
			const st_id Id = Core::WholeNumber(IdText).value_or(0);
			const FRecordset Action = Env.Sudo()["ir.actions.act_window"].Browse({Id}).Exists();
			if (!Opens(Rq, Action))
			{ // the same answer for an action that is gone and for one that opens what the user may not read
				Fail(404, "there is no window action with id " + Shown(IdText));
			}
			FJson Out = FJson::object();
			Out["id"] = Id;
			Out["type"] = "ir.actions.act_window";
			Out["name"] = NamedIn(ExternalIds(Env, "ir.actions.act_window"), "ir.actions.act_window", Id, TextOf(Action, "name"));
			Out["res_model"] = TextOf(Action, "res_model");
			Out["target"] = TextOf(Action, "target");
			Out["limit"] = Action.Get("limit").AsInt();
			Out["res_id"] = Action.Get("res_id").AsInt() ? FJson(Action.Get("res_id").AsInt()) : FJson(nullptr);
			Out["help"] = TextOf(Action, "help");
			const FValue ViewId = Action.Get("view_id"), SearchViewId = Action.Get("search_view_id");
			Out["search_view_id"] = SearchViewId.IsNull() ? FJson(nullptr) : FJson(SearchViewId.AsInt());
			FJson Modes = FJson::array(), Views = FJson::array();
			const std::string ViewMode = TextOf(Action, "view_mode");
			for (size_t At = 0; At <= ViewMode.size();)
			{
				const size_t End = std::min(ViewMode.find(',', At), ViewMode.size());
				std::string Mode = ViewMode.substr(At, End - At);
				Mode.erase(std::remove(Mode.begin(), Mode.end(), ' '), Mode.end());
				if (!Mode.empty())
				{
					Mode = Mode == "tree" ? "list" : Mode; // what Odoo called a list until version 17
					// The action's own view is for the first kind it offers.
					Views.push_back(FJson::array({Modes.empty() && !ViewId.IsNull() ? FJson(ViewId.AsInt()) : FJson(nullptr), Mode}));
					Modes.push_back(Mode);
				}
				At = End + 1;
			}
			Out["view_mode"] = std::move(Modes);
			Out["views"] = std::move(Views);
			for (const char* Name : {"domain", "context"})
			{
				const std::string Written = TextOf(Action, Name);
				std::string Json;
				Out[Name] = Written.empty() ? (std::string_view(Name) == "domain" ? FJson::array() : FJson::object()) : Core::PythonToJson(Written, Json) ? FJson::parse(Json)
				                                                                                                                                          : FJson(nullptr);
				Out[std::string(Name) + "_text"] = Written;
			}
			return Out;
		}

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

		const std::set<std::string>& BuiltIn()
		{
			static const std::set<std::string> Names{"search", "count", "read", "create", "write", "unlink", "copy", "default_get", "name_search",
			                                         "onchange", "exists", "search_read", "fields_get", "read_group", "get_views", "resequence", "export", "import"};
			return Names;
		}

		FJson ActOn(FRequest& Rq, FModelClass* Model, const std::string& Action, const FJson& In);

		// The context a request gave, in force for as long as this lives, and marked as the
		// request's own (FEnv::Asked): what it says is the sender's choice, not the server's.
		struct FAskedContext
		{
			Core::FEnv* Env;
			size_t Was;
			uint32_t Mark;
			FAskedContext(Core::FEnv* Of, const FVals& Values) : Env(Of), Was(Of->Asked), Mark(GApi->context_push(Of->Raw(), Values.Raw()))
			{
				Env->Asked = Mark;
			}
			FAskedContext(const FAskedContext&) = delete;
			FAskedContext& operator=(const FAskedContext&) = delete;
			~FAskedContext()
			{
				Env->Asked = Was; // untested: only a batch whose next call's own code sets a default in the same place would show it
				GApi->context_pop(Env->Raw(), Mark);
			}
		};

		// Any action may come with "context": what travels with the work, as in Odoo
		// ({"active_test": false, "default_partner_id": 7, "date": "2026-01-31"}).
		FJson Act(FRequest& Rq, FModelClass* Model, const std::string& Action, const FJson& In)
		{
			if (!In.is_object() || !In.contains("context"))
			{
				return ActOn(Rq, Model, Action, In);
			}
			const FJson& Given = In["context"];
			if (!Given.is_object())
			{
				Fail(400, "\"context\" is an object, like {\"active_test\": false}");
			}
			FVals Values(GApi->vals_new(Rq.Env->Raw()));
			for (auto Item = Given.begin(); Item != Given.end(); ++Item)
			{
				if (Item.key() == "uid" || Item.key() == "su" || Item.key() == "superuser")
				{ // who a request is for is its session's business alone
					Fail(403, "\"" + Item.key() + "\" cannot be given in the context: a request works for the user who is logged in");
				}
				if (Item.key() == "tracking_disable")
				{ // only the server's own code and apps may keep a change out of a record's history
					Fail(403, "\"tracking_disable\" cannot be given in the context: what changes is always noted");
				}
				if (Item.value().is_array() || Item.value().is_object())
				{
					continue; // lists and objects in a context are for the client; allowed_company_ids alone is read, below
				}
				Values.Set(Item.key(), FValue(Loose(Rq, Item.value(), "\"" + Item.key() + "\" in the context")));
			}
			const FAskedContext Pushed(Rq.Env, Values);
			struct FWorking
			{ // the companies the request worked in before this action said its own
				Core::FEnv* Env;
				std::vector<st_id> Was;
				~FWorking()
				{
					Env->Working = std::move(Was);
				}
			} Working{Rq.Env, Rq.Env->Working};
			if (Given.contains("allowed_company_ids"))
			{ // Odoo's key: the companies to work in for this action, the current one first; none: all of the user's
				const FJson& List = Given["allowed_company_ids"];
				if (!List.is_array() || !std::all_of(List.begin(), List.end(), [](const FJson& One)
				{ return One.is_number_integer(); }))
				{
					Fail(400, "\"allowed_company_ids\" in the context is a list of company ids, the one to work in first");
				}
				Core::WorkIn(Rq.Env, List.get<std::vector<st_id>>());
			}
			if (Given.contains("company_id"))
			{ // a company that is not one of the user's is refused here, before anything is done for it
				Strata::FEnv(Rq.Env->Raw()).Company();
			}
			FJson Rest = In;
			Rest.erase("context");
			return ActOn(Rq, Model, Action, Rest);
		}

		// The built-in actions come first; any other name is a method of the model.
		FJson ActOn(FRequest& Rq, FModelClass* Model, const std::string& Action, const FJson& In)
		{
			if (Action.rfind("call/", 0) == 0)
			{
				return DoCall(Rq, Model, Action.substr(5), In);
			}
			if (Action == "copy")
			{
				return DoCopy(Rq, Model, In);
			}
			if (Action == "default_get")
			{
				return DoDefaultGet(Rq, Model, In);
			}
			if (Action == "name_search")
			{
				return DoNameSearch(Rq, Model, In);
			}
			if (Action == "onchange")
			{
				return DoOnchange(Rq, Model, In);
			}
			if (Action == "exists")
			{
				return DoExists(Rq, Model, In);
			}
			if (Action == "read_group")
			{
				return DoReadGroup(Rq, Model, In);
			}
			if (Action == "get_views")
			{ // what a client needs to draw a model: its views, each with every app's changes applied, and its fields
				Only(In, {"views"}, "get_views");
				static const char* const Shape = "\"views\" is a list of [view id or false, type], like [[false, \"list\"], [false, \"form\"]]";
				const FJson Asked = In.contains("views") ? In["views"] : FJson::parse(R"([[false, "list"], [false, "form"], [false, "search"]])");
				if (!Asked.is_array())
				{
					Fail(400, Shape);
				}
				FJson Views = FJson::object();
				for (const FJson& One : Asked)
				{
					if (!One.is_array() || One.size() != 2 || !One[1].is_string() || !(One[0].is_number_integer() || One[0].is_boolean() || One[0].is_null()))
					{
						Fail(400, Shape);
					}
					const FVals Got = Base::GetView(Rq.All(Model), One[0].is_number_integer() ? One[0].get<int64_t>() : int64_t(0), One[1].get<std::string>());
					FJson View = FJson::object();
					View["arch"] = std::string(Got.Get("arch").AsStr());
					View["id"] = Got.Get("id").AsInt() ? FJson(Got.Get("id").AsInt()) : FJson(nullptr);
					Views[std::string(Got.Get("type").AsStr())] = std::move(View);
				}
				FJson Out = FJson::object();
				Out["model"] = Model->NameS;
				Out["views"] = std::move(Views);
				Out["may"] = MayJson(Model);
				Out["fields"] = ModelJson(Model)["fields"];
				return Out;
			}
			if (Action == "fields_get")
			{
				Only(In, {}, "fields_get");
				FJson Out = FJson::object();
				Out["fields"] = ModelJson(Model)["fields"];
				return Out;
			}
			if (Action == "search_read")
			{ // a search that always gives the records; without "fields", all of them
				FJson With = In.is_object() ? In : FJson::object();
				if (!With.contains("fields"))
				{
					FJson All = FJson::array();
					for (const FField& Field : Model->Fields)
					{
						if (Seen(Model, Field))
						{
							All.push_back(NameOf(Field.Name));
						}
					}
					With["fields"] = std::move(All);
				}
				return DoSearch(Rq, Model, With);
			}
			if (Action == "search")
			{
				return DoSearch(Rq, Model, In);
			}
			if (Action == "count")
			{
				return DoCount(Rq, Model, In);
			}
			if (Action == "read")
			{
				return DoRead(Rq, Model, In);
			}
			if (Action == "create")
			{
				return DoCreate(Rq, Model, In);
			}
			if (Action == "write")
			{
				return DoWrite(Rq, Model, In);
			}
			if (Action == "resequence")
			{
				return DoResequence(Rq, Model, In);
			}
			if (Action == "export")
			{
				return DoExport(Rq, Model, In);
			}
			if (Action == "import")
			{
				return DoImport(Rq, Model, In);
			}
			if (Action == "unlink")
			{
				return DoUnlink(Rq, Model, In);
			}
			return DoCall(Rq, Model, Action, In);
		}

		// ---- finding the action for a request ------------------------------------------------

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

		FJson Parse(const std::string& Body)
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
				Fail(400, "the request body is not valid JSON (the problem is at character " + std::to_string(Exception.byte) + ")");
			}
			if (!In.is_object())
			{
				Fail(400, "the request body must be a JSON object, like {\"ids\": [1]}");
			}
			return In;
		}

		// Nothing a request did is kept unless this succeeds.
		void Commit(FRequest& Rq)
		{
			try
			{
				Rq.Env->Commit();
			}
			catch (const FError& Exception)
			{
				Fail(409, Exception.what());
			}
		}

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

		struct FRpcError
		{
			int Code;
			std::string Message;
		};

		// Runs `Body`, turning whatever stops it into a JSON-RPC error. False if it was stopped.
		template <class F>
		bool RpcGuard(F&& Body, FRpcError& Err)
		{
			try
			{
				Body();
				return true;
			}
			catch (const FProblem& Problem)
			{
				Err = {Problem.Status == 404 || Problem.Status == 403 ? -32601 : Problem.Status == 409 ? -32001
				                                                                                       : -32602,
				       Problem.Message};
			}
			catch (const FError& Exception)
			{ // a model refused
				Err = {-32000, Exception.what()};
			}
			catch (const FJson::exception&)
			{
				Err = {-32602, "the params are not shaped the way this method expects"};
			}
			catch (const std::exception& Exception)
			{
				std::cerr << "strata server: a JSON-RPC call failed: " << Exception.what() << "\n";
				Err = {-32603, "the server could not carry out the call"};
			}
			return false;
		}

		FJson RpcReply(const FJson& Id, const FJson* Result, const FRpcError* Err)
		{
			FJson Json = FJson::object();
			Json["jsonrpc"] = "2.0";
			if (Err)
			{
				FJson Item = FJson::object();
				Item["code"] = Err->Code;
				Item["message"] = Err->Message;
				Json["error"] = std::move(Item);
			}
			else
			{
				Json["result"] = *Result;
			}
			Json["id"] = Id;
			return Json;
		}

		FJson RpcRun(FRequest& Rq, const std::string& Method, const FJson& Params)
		{
			if (!Params.is_object())
			{
				Fail(400, "\"params\" must be an object, like {\"ids\": [1]}");
			}
			const size_t Dot = Method.rfind('.');
			if (Dot == std::string::npos)
			{
				if (Method == "info")
				{
					return InfoJson(Rq);
				}
				if (Method == "apps" && Administers())
				{
					return AppsJson();
				}
				if (Method == "models")
				{
					return ModelsJson(Rq);
				}
				if (Method == "model")
				{
					if (!Params.contains("model") || !Params["model"].is_string())
					{
						Fail(400, "\"model\" is missing: the name of the model to describe");
					}
					return ModelJson(FindModel(Rq, Params["model"].get_ref<const std::string&>()));
				}
				Fail(404, "there is no method '" + Shown(Method) + "'; call '<model>.<action>', or info, models or model");
			}
			FModelClass* Model = FindModel(Rq, Method.substr(0, Dot));
			return Act(Rq, Model, Method.substr(Dot + 1), Params);
		}

		FReply Rpc(const Core::Auth::FWho& Who, const std::string& Body, bool bAtomic)
		{
			static const FJson NoId = nullptr, NoParams = FJson::object();
			FJson In;
			try
			{
				In = FJson::parse(Body);
			}
			catch (const FJson::parse_error& Exception)
			{
				const FRpcError Err{-32700, "the request is not valid JSON (the problem is at character " + std::to_string(Exception.byte) + ")"};
				return Reply(RpcReply(NoId, nullptr, &Err));
			}
			const bool bBatch = In.is_array();
			if (bBatch && In.empty())
			{
				const FRpcError Err{-32600, "a batch needs at least one call"};
				return Reply(RpcReply(NoId, nullptr, &Err));
			}
			const size_t Count = bBatch ? In.size() : 1;

			struct FOutcome
			{
				const FJson* Id = &NoId;
				bool bAnswer = true; // false for a notification: a call without "id" gets no reply
				bool bRan = false, bOk = false;
				FJson Result;
				FRpcError Err{0, ""};
			};
			std::vector<FOutcome> Outcomes(Count);

			// One call: checks its shape, then runs it in `Rq`.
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
					Outcome.Err = {-32600, "a call looks like {\"jsonrpc\": \"2.0\", \"id\": 1, \"method\": \"res.partner.search\", \"params\": {}}"};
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
						FRequest Rq(Who); // its own environment and transaction
						Outcome.Result = RpcRun(Rq, Call["method"].get_ref<const std::string&>(), Params);
						Commit(Rq);
					}
				},
					Outcome.Err);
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
					FRequest Rq(Who); // one environment and one transaction for the whole batch
					for (size_t Index = 0; Index < Count && Failed == Count; ++Index)
					{
						RunOne(Index, &Rq);
						if (!Outcomes[Index].bOk)
						{
							Failed = Index;
						}
					}
					if (Failed == Count)
					{
						Commit(Rq);
					}
				},
					All);
				if (!bUp)
				{ // the environment could not be opened, or the changes could not be saved
					for (FOutcome& Outcome : Outcomes)
					{
						Outcome.bOk = false;
						Outcome.Err = All;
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
						Outcomes[Index].Err = {-32002, std::string(Index < Failed ? "not kept" : "not run") + ": call " + std::to_string(Failed + 1) +
						                                   " of this batch failed, and the batch is all-or-nothing"};
					}
				}
			}

			FJson Out = FJson::array();
			for (const FOutcome& Outcome : Outcomes)
			{
				if (Outcome.bAnswer)
				{
					Out.push_back(RpcReply(*Outcome.Id, &Outcome.Result, Outcome.bOk ? nullptr : &Outcome.Err));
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

		// The first words after /api in the paths there are, besides /api/session, with what may follow.
		const std::map<std::string, std::vector<std::string>>& Top()
		{
			static const std::map<std::string, std::vector<std::string>> Names{
				{"actions", {"/<id>"}}, {"apps", {"", "/look", "/<app>/install", "/<app>/upgrade", "/<app>/uninstall", "/<app>/run_anyway"}}, {"menus", {""}}, {"models", {"", "/<model>", "/<model>/call/<method>"}}, {"rpc", {"", "/atomic"}}, {"sheets", {"/read", "/write"}}};
			return Names;
		}

		FReply Route(const Core::Auth::FWho& Who, const std::string& Method, const std::string& Path, const std::string& Body)
		{
			const std::vector<std::string> Parts = SplitPath(Path);
			if (Parts.empty() || Parts[0] != "api")
			{
				Fail(404, "nothing lives here; the interface is under /api");
			}
			const bool bGet = Method == "GET", bPost = Method == "POST";
			if (!bGet && !bPost)
			{
				Fail(405, "use GET or POST");
			}
			// A path missing from Top() is never reached, so no path can be left off the list the tests walk.
			// untested: the code below says the same of every path that is in neither
			if (Parts.size() >= 2 && !Top().count(Parts[1]))
			{
				Fail(404, NoSuchPath(Parts[1])); // untested: as above
			}
			if (Parts.size() >= 2 && Parts[1] == "rpc")
			{
				const bool bAtomic = Parts.size() == 3 && Parts[2] == "atomic";
				if (Parts.size() > 2 && !bAtomic)
				{
					Fail(404, "JSON-RPC lives at /api/rpc and /api/rpc/atomic");
				}
				if (!bPost)
				{
					Fail(405, "use POST for JSON-RPC");
				}
				return Rpc(Who, Body, bAtomic);
			}

			if ((Parts.size() == 2 && Parts[1] == "menus") || (Parts.size() == 3 && Parts[1] == "actions"))
			{ // where a client starts; POST them with {"context": {"lang": ...}} for another language
				const FJson In = bPost && !Body.empty() ? Parse(Body) : FJson::object();
				const FSpoken Language(In);
				FRequest Rq(Who);
				return Reply(Parts[1] == "menus" ? MenusJson(Rq) : ActionJson(Rq, Parts[2]));
			}

			if (Parts.size() == 3 && Parts[1] == "sheets" && (Parts[2] == "read" || Parts[2] == "write"))
			{ // turns a file into rows and rows into a file: no record is asked for
				if (!bPost)
				{
					Fail(405, "use POST for files");
				}
				const FJson In = Parse(Body);
				const FSpoken Language(In);
				Parts[2] == "read" ? Only(In, {"data", "sheet", "separator", "context"}, "read") : Only(In, {"name", "rows", "format", "context"}, "write");
				return Reply(Exchanged([&]
				{ return Parts[2] == "read" ? Exchange::ReadFile(In) : Exchange::MakeFile(In); }));
			}

			FRequest Rq(Who);
			if (Parts.size() <= 3)
			{ // descriptions: nothing changes
				FJson Out;
				if (Parts.size() == 1)
				{
					Out = InfoJson(Rq);
				}
				else if (Parts.size() == 2 && Parts[1] == "apps" && Administers())
				{
					Out = AppsJson();
				}
				else if (Parts.size() == 2 && Parts[1] == "models")
				{
					Out = ModelsJson(Rq);
				}
				else if (Parts.size() == 3 && Parts[1] == "models")
				{
					Out = ModelJson(FindModel(Rq, Parts[2]));
				}
				else
				{
					Fail(404, NoSuchPath(Parts[1]));
				}
				if (!bGet)
				{
					Fail(405, "use GET to read a description");
				}
				return Reply(Out);
			}

			if (Parts[1] != "models")
			{
				Fail(404, NoSuchPath(Parts[1]));
			}
			FModelClass* Model = FindModel(Rq, Parts[2]);
			const std::string& Action = Parts[3];
			const bool bCall = Action == "call" && Parts.size() == 5;
			const bool bPlainAction = Parts.size() == 4 && BuiltIn().count(Action) > 0;
			if (!bCall && !bPlainAction)
			{
				Fail(404, "a model has search, search_read, count, read, create, write, unlink, copy, default_get, fields_get, get_views, name_search, onchange, exists, read_group, resequence, export, import and call/<method>; there is no '" + Shown(Action) + "'");
			}
			if (!bPost)
			{
				Fail(405, "use POST for '" + Action + "'");
			}

			const FJson In = Parse(Body);
			const FJson Out = Act(Rq, Model, bCall ? "call/" + Parts[4] : Action, In); // a call takes a context like any action
			Commit(Rq);
			return Reply(Out);
		}

		// ---- who may ask -----------------------------------------------------------------------

		// "localhost", "127.0.0.1:8700", "[::1]:8700": this computer, with or without a port.
		bool LocalAuthority(const std::string& Given)
		{
			const std::string Address = Lower(Given);
			std::string Name, Rest;
			if (!Address.empty() && Address[0] == '[')
			{
				const size_t End = Address.find(']');
				if (End == std::string::npos)
				{
					return false;
				}
				Name = Address.substr(0, End + 1);
				Rest = Address.substr(End + 1);
			}
			else
			{
				const size_t End = Address.find(':');
				Name = Address.substr(0, End);
				Rest = End == std::string::npos ? "" : Address.substr(End);
			}
			if (Name != "localhost" && Name != "127.0.0.1" && Name != "[::1]")
			{
				return false;
			}
			if (Rest.empty())
			{
				return true;
			}
			if (Rest[0] != ':' || Rest.size() < 2 || Rest.size() > 6)
			{
				return false;
			}
			return std::all_of(Rest.begin() + 1, Rest.end(), [](unsigned char Ch)
			{ return std::isdigit(Ch) != 0; });
		}

		bool LocalOrigin(const std::string& Origin)
		{
			for (const char* Scheme : {"http://", "https://"})
			{
				if (Origin.rfind(Scheme, 0) == 0)
				{
					return LocalAuthority(Origin.substr(std::strlen(Scheme)));
				}
			}
			return false;
		}

		bool LocalAddress(const std::string& Address)
		{
			return Address == "127.0.0.1" || Address == "localhost" || Address == "::1";
		}

		void Send(httplib::Response& Res, const FReply& Reply)
		{
			Res.status = Reply.Status;
			for (const auto& [Name, Value] : Reply.Headers)
			{ // cookies, and when to try again
				Res.set_header(Name, Value);
			}
			Res.set_header("X-Content-Type-Options", "nosniff"); // JSON is JSON, whatever a browser thinks it looks like
			Res.set_header("Cache-Control", "no-store");         // answers hold records: no cache keeps them
			Res.set_content(Reply.Body, "application/json");
		}

	} // namespace

	// ---- the public functions ----------------------------------------------------------------

	std::string FReply::Header(const std::string& Name) const
	{
		for (const auto& [Key, Value] : Headers)
		{
			if (Lower(Key) == Lower(Name))
			{
				return Value;
			}
		}
		return std::string();
	}

	std::vector<std::string> Paths()
	{
		std::vector<std::string> Out{"/api"};
		for (const auto& [First, Rest] : Top())
		{
			for (const std::string& More : Rest)
			{
				Out.push_back("/api/" + First + More);
			}
		}
		for (const std::string& Action : BuiltIn())
		{
			Out.push_back("/api/models/<model>/" + Action);
		}
		for (const std::string& More : Session::Known())
		{
			Out.push_back("/api/session" + (More.empty() ? "" : "/" + More));
		}
		return Out;
	}

	void SetGatePatience(int Milliseconds)
	{
		GPatience = Milliseconds;
	}

	FReply Handle(const std::string& Method, const std::string& Path, const std::string& Body, const FHeaders& In)
	{
		try
		{
			if (Core::NestedDeeperThan(Body, Core::DeepestJson))
			{ // the functions that read a request call themselves once per level (values inside commands inside values)
				return Problem(400, "the request body is nested more than " + std::to_string(Core::DeepestJson) + " deep");
			}
			// Every request is somebody's. Only the session routes can be reached without
			// being logged in, and a user who must choose a new password reaches nothing else.
			const std::vector<std::string> Parts = SplitPath(Path);
			Core::Auth::OnWaiting = &StepOut;
			std::optional<FInside> Inside(std::in_place);
			if (Parts.size() >= 2 && Parts[0] == "api" && Parts[1] == "session")
			{
				return Session::Route(Method, Parts, Body, In);
			}
			if (Parts.empty() || Parts[0] != "api")
			{
				return Problem(404, "nothing lives here; the interface is under /api");
			}
			const Core::Auth::FWho Who = Session::Identify(In);
			if (!Who.Uid)
			{
				return Session::LoginFirst();
			}
			if (Who.bMustChange)
			{
				return Session::ChangeFirst();
			}
			const bool bApps = Parts.size() > 2 && Parts[1] == "apps";
			if (bApps)
			{ // it goes in by itself, and then waits until nobody is inside
				Inside.reset();
			}
			FReply Out = bApps ? ChangeApps(Who, Method, Parts) : Route(Who, Method, Path, Body);
			// untested (always so; never so): whoever is inside goes out and in again; outside, only the cookie is made
			if (bApps)
			{
				Inside.emplace(); // untested: see above
			}
			Session::Renew(Out, Who, In);
			return Out;
		}
		catch (const FProblem& Refusal)
		{
			return Problem(Refusal.Status, Refusal.Message);
		}
		catch (const FAccessError& Exception)
		{ // Odoo's AccessError: the user may not do this
			return Problem(403, Exception.what());
		}
		catch (const FError& Exception)
		{ // a model refused: a missing value, a delete rule, an app's own check
			return Problem(422, Exception.what());
		}
		catch (const FJson::exception&)
		{
			return Problem(400, "the request is not shaped the way this action expects");
		}
		catch (const std::exception& Exception)
		{
			std::cerr << "strata server: " << Method << " " << Path << " failed: " << Exception.what() << "\n";
			return Problem(500, "the server could not carry out the request");
		}
		catch (...)
		{
			return Problem(500, "the server could not carry out the request");
		}
	}

	struct FServer::FImpl
	{
		httplib::Server Http;
		std::thread Thread;
		int Port = 0;
		// The scheduled jobs, when StartJobs() was called.
		std::thread Jobs;
		std::mutex JobsMu;
		std::condition_variable JobsWake;
		bool bJobsStop = false;
		std::string Client; // the folder of pages ServeClient() was given
	};

	FServer::FServer()
		: Impl(std::make_unique<FImpl>())
	{
	}
	FServer::~FServer()
	{
		Stop();
	}
	int FServer::Port() const
	{
		return Impl->Port;
	}

	bool FServer::Start(const std::string& Address, int Port, std::string& Err)
	{
		if (Impl->Thread.joinable())
		{
			Err = "the server is already running";
			return false;
		}
		if (!LocalAddress(Address))
		{
			Err = "Strata has no encrypted connections (HTTPS) yet, so the server only listens on this computer: use 127.0.0.1";
			return false;
		}
		if (!Core::Crypto::SelfTest(Err))
		{
			Err = "the server does not start: " + Err;
			return false;
		}
		Host::Api(); // the runtime is up before the first request arrives
		httplib::Server& Http = Impl->Http;
		Http.set_payload_max_length(size_t(32) * 1024 * 1024); // room for a large batch
		// A login attempt that waits out a wrong password holds its thread asleep, and at most
		// 2 * MostWaiting do at once: that many threads are added, so they are never all there are.
		Http.new_task_queue = []
		{
			return new httplib::ThreadPool(CPPHTTPLIB_THREAD_POOL_COUNT + 2 * Core::Auth::MostWaiting);
		};

		Http.set_pre_routing_handler([](const httplib::Request& Req, httplib::Response& Res)
		{
			using FResult = httplib::Server::HandlerResponse;
			// A web page on another site can make the browser send requests here. Those are refused:
			// by the name the request was addressed to, and by the site the page came from.
			if (!LocalAuthority(Req.get_header_value("Host")))
			{
				Send(Res, Problem(403, "this server only answers requests addressed to this computer"));
				return FResult::Handled;
			}
			const std::string Origin = Req.get_header_value("Origin");
			if (!Origin.empty())
			{
				if (!LocalOrigin(Origin))
				{
					Send(Res, Problem(403, "requests made by pages of other websites are refused"));
					return FResult::Handled;
				}
				Res.set_header("Access-Control-Allow-Origin", Origin);
				Res.set_header("Vary", "Origin");
			}
			if (Req.method == "OPTIONS")
			{ // a browser asking whether a page served from this computer may call
				Res.set_header("Access-Control-Allow-Methods", "GET, POST, OPTIONS");
				Res.set_header("Access-Control-Allow-Headers", "Content-Type");
				Res.set_header("Access-Control-Max-Age", "600");
				Res.status = 204;
				return FResult::Handled;
			}
			if (Req.method == "POST" && Lower(Req.get_header_value("Content-Type")).rfind("application/json", 0) != 0)
			{
				Send(Res, Problem(415, "send the request body as JSON, with the header Content-Type: application/json"));
				return FResult::Handled;
			}
			return FResult::Unhandled;
		});
		if (!Impl->Client.empty())
		{ // the web client's pages: files are looked for first, so /api stays what it is
			Http.set_mount_point("/", Impl->Client);
			Http.set_file_request_handler([](const httplib::Request& Req, httplib::Response& Res)
			{
				// What the browser may do with the client's pages: run only the scripts that came from this
				// server (so text that reached a screen can never run as code), load nothing from elsewhere,
				// send what it reads to nowhere else, and never show the pages inside another site's frame.
				Res.set_header("Content-Security-Policy", "default-src 'self'; script-src 'self'; style-src 'self' 'unsafe-inline'; img-src 'self' data:; "
				                                          "connect-src 'self'; object-src 'none'; base-uri 'none'; form-action 'self'; frame-ancestors 'none'");
				Res.set_header("X-Content-Type-Options", "nosniff");
				Res.set_header("X-Frame-Options", "DENY");
				Res.set_header("Referrer-Policy", "no-referrer");
				// The page names its scripts by their content, so they may be kept; the page itself is asked for each time,
				// or a browser would go on showing the client as it was before it was built again.
				if (Req.path.rfind("/assets/", 0) != 0)
				{
					Res.set_header("Cache-Control", "no-cache");
				}
			});
		}
		const auto Serve = [](const httplib::Request& Req, httplib::Response& Res)
		{
			FHeaders In;
			for (const char* Name : {"Cookie", "Authorization"})
			{
				if (Req.has_header(Name))
				{
					In.emplace_back(Name, Req.get_header_value(Name));
				}
			}
			Send(Res, Handle(Req.method, Req.path, Req.body, In));
		};
		Http.Get(".*", Serve);
		Http.Post(".*", Serve);
		Http.set_error_handler([](const httplib::Request&, httplib::Response& Res)
		{
			if (Res.body.empty())
			{
				Send(Res, Problem(Res.status, Res.status == 413 ? "the request is too large" : Res.status == 404 ? "nothing lives here; the interface is under /api"
				                                                                                                 : "the request could not be handled"));
			}
		});

		Impl->Port = Port ? (Http.bind_to_port(Address, Port) ? Port : -1) : Http.bind_to_any_port(Address);
		if (Impl->Port <= 0)
		{
			Impl->Port = 0;
			Err = "could not listen on " + Address + (Port ? ":" + std::to_string(Port) : "") + " (is another program using that port?)";
			return false;
		}
		Impl->Thread = std::thread([this]
		{ Impl->Http.listen_after_bind(); });
		Http.wait_until_ready();
		return true;
	}

	bool FServer::ServeClient(const std::string& Folder, std::string& Err)
	{
		if (Impl->Thread.joinable())
		{
			Err = "the pages to serve are named before the server starts";
			return false;
		}
		if (!std::ifstream(Folder + "/index.html").good())
		{
			Err = "there is no index.html in " + Folder + " (build the web client first: npm run build, in the client folder)";
			return false;
		}
		Impl->Client = Folder;
		return true;
	}

	void FServer::StartJobs(int EverySeconds)
	{
		if (Impl->Jobs.joinable())
		{
			return;
		}
		Impl->bJobsStop = false;
		Impl->Jobs = std::thread([this, EverySeconds]
		{
			std::unique_lock Lock(Impl->JobsMu);
			int64_t Waited = 0;
			while (!Impl->JobsWake.wait_for(Lock, std::chrono::seconds(EverySeconds), [this]
			{ return Impl->bJobsStop; }))
			{
				Lock.unlock();
				std::string Problems;
				try
				{
					const FInside Inside;
					Host::RunDueJobs(Problems);
					Waited += EverySeconds;
					if (Waited >= 3600)
					{ // once an hour: wizards' records that nobody needs any more
						Waited = 0;
						Host::Vacuum(3600);
					}
				}
				catch (const std::exception& Exception)
				{
					Problems = Exception.what();
				}
				if (!Problems.empty())
				{
					std::fprintf(stderr, "[strata error] %s\n", Problems.c_str());
				}
				Lock.lock();
			}
		});
	}

	void FServer::Wait()
	{
		if (Impl->Thread.joinable())
		{
			Impl->Thread.join();
		}
		if (Impl->Jobs.joinable())
		{
			{
				std::lock_guard Lock(Impl->JobsMu);
				Impl->bJobsStop = true;
			}
			Impl->JobsWake.notify_all();
			Impl->Jobs.join();
		}
	}

	void FServer::RequestStop()
	{
		Impl->Http.stop();
	}

	void FServer::Stop()
	{
		RequestStop();
		Wait();
	}

	FReply Request(const std::string& Address, int Port, const std::string& Method, const std::string& Path, const std::string& Body,
	               const FHeaders& Headers, const std::string& ContentType)
	{
		FReply Out;
		httplib::Client Client(Address, Port);
		Client.set_connection_timeout(5, 0);
		Client.set_read_timeout(60, 0);
		httplib::Headers Sent;
		for (const auto& [Key, Value] : Headers)
		{
			Sent.emplace(Key, Value);
		}
		const httplib::Result Result = Method == "GET"       ? Client.Get(Path, Sent)
		                               : Method == "OPTIONS" ? Client.Options(Path, Sent)
		                                                     : Client.Post(Path, Sent, Body, ContentType);
		if (!Result)
		{
			Out.Status = 0;
			Out.Body = httplib::to_string(Result.error());
			return Out;
		}
		Out.Status = Result->status;
		Out.Body = Result->body;
		for (const auto& [Key, Value] : Result->headers)
		{
			Out.Headers.emplace_back(Key, Value);
		}
		return Out;
	}

} // namespace Strata::Server
