// What a client sent, turned into values: every name looked up, every value converted to its field's type.
#include "ServerParts.h"

namespace Strata::Server
{

	namespace
	{

		// A record a request links to must be one its user may read: a link is not a way to reach
		// a record the rules hide, nor to learn that it exists (the refusal reads as for a missing one).
		void RequireLinkable(FRequest& ClientRequest, FModelClass* Target, const st_id* Ids, uint32_t Count)
		{
			if (!Target || !Count)
			{
				return;
			}
			Core::RequireRight(ClientRequest.Env, Target, ST_PERM_READ);
			if (Core::HasRecordRules(ClientRequest.Env, Target, ST_PERM_READ))
			{
				Core::RequireRows(ClientRequest.Env, Target, ST_PERM_READ, std::vector<st_id>(Ids, Ids + Count));
			}
		}

		st_value IdList(FRequest& ClientRequest, const FJson& Json, const std::string& What, uint32_t Type = ST_IDS)
		{
			if (!Json.is_array())
			{
				RefuseRequest(400, What + " expects a list of record ids");
			}
			std::vector<st_id>& List = ClientRequest.Lists.emplace_back();
			for (const FJson& Item : Json)
			{
				if (!Item.is_number_integer())
				{
					RefuseRequest(400, What + " expects a list of record ids");
				}
				List.push_back(Item.get<int64_t>());
			}
			return FValue::Ids(List.data(), static_cast<uint32_t>(List.size()), Type).Raw;
		}

		// Changes to the records of a to-many field, written as Odoo writes them. Every record they name is one the user
		// may read: what a form is told while it is filled in is worked out from them, before any right to write is asked.
		st_value CommandList(FRequest& ClientRequest, const Core::FField& Field, const FJson& Json, const std::string& What)
		{
			if (!Field.LinkedModel)
			{
				RefuseRequest(400, What + " refers to a model that is not installed");
			}
			const std::string Shape = What + " takes a list of record ids, or commands: [0, 0, {values}] creates, [1, id, {values}] updates, [2, id] deletes, [3, id] takes out, "
			                                 "[4, id] puts in, [5] empties, [6, 0, [ids]] replaces";
			auto* Commands = static_cast<st_command*>(ClientRequest.Env->Arena.Alloc(sizeof(st_command) * Json.size()));
			uint32_t Count = 0;
			for (const FJson& Item : Json)
			{
				if (!Item.is_array() || Item.empty() || !Item[0].is_number_integer())
				{
					RefuseRequest(400, Shape);
				}
				st_command Command{};
				const int64_t OperatorCode = Item[0].get<int64_t>();
				Command.op = static_cast<uint32_t>(OperatorCode);
				const bool bHasId = Item.size() >= 2 && Item[1].is_number_integer() && Item[1].get<int64_t>() > 0;
				const bool bHasValues = Item.size() == 3 && Item[2].is_object();
				switch (OperatorCode)
				{
					case ST_CMD_CREATE:
						if (!bHasValues)
						{
							RefuseRequest(400, Shape);
						}
						Command.vals = ValsFrom(ClientRequest, Field.LinkedModel, Item[2], What).Raw();
						break;
					case ST_CMD_UPDATE:
						if (!bHasId || !bHasValues)
						{
							RefuseRequest(400, Shape);
						}
						Command.id = Item[1].get<int64_t>();
						RequireLinkable(ClientRequest, Field.LinkedModel, &Command.id, 1);
						Command.vals = ValsFrom(ClientRequest, Field.LinkedModel, Item[2], What).Raw();
						break;
					case ST_CMD_DELETE:
					case ST_CMD_UNLINK:
					case ST_CMD_LINK:
						if (!bHasId)
						{
							RefuseRequest(400, Shape);
						}
						Command.id = Item[1].get<int64_t>();
						RequireLinkable(ClientRequest, Field.LinkedModel, &Command.id, 1);
						break;
					case ST_CMD_CLEAR:
						break;
					case ST_CMD_SET:
					{
						if (Item.size() != 3)
						{
							RefuseRequest(400, Shape);
						}
						const st_value List = IdList(ClientRequest, Item[2], What);
						Command.ids = List.u.ids;
						Command.n = List.len;
						RequireLinkable(ClientRequest, Field.LinkedModel, List.u.ids, List.len);
						break;
					}
					default:
						RefuseRequest(400, Shape);
				}
				Commands[Count++] = Command;
			}
			st_value Value{};
			Value.type = ST_COMMANDS;
			Value.len = Count;
			Value.u.p = Commands;
			return Value;
		}

		// A reference: "res.partner,5", or the {"model": ..., "id": ...} that reading the field gives.
		st_value ReferredFrom(FRequest& ClientRequest, const Core::FField& Field, const FJson& Json, const std::string& What)
		{
			Core::FReferred To;
			const auto Part = [&](const char* Name)
			{ return Json.is_object() ? Json.value(Name, FJson()) : FJson(); };
			if (const FJson Model = Part("model"), Id = Part("id"); Model.is_string() && Id.is_number_integer())
			{
				To.Model = Model.get<std::string>();
				To.Id = Id.get<int64_t>();
			}
			else if (!Json.is_string() || !Core::FReferred::Parse(Json.get_ref<const std::string&>(), To))
			{
				RefuseRequest(400, What + " expects a model and a record id: {\"model\": \"res.partner\", \"id\": 5}");
			}
			Core::RequireReferable(ClientRequest.Env, Field, To);
			const st_blob* Kept = ClientRequest.Env->Blob(To.Text());
			return FValue(std::string_view(Kept->data, Kept->len)).Raw;
		}

		// Records for a list: all of them, what to add or remove, or Odoo's commands.
		st_value ListFrom(FRequest& ClientRequest, const Core::FField& Field, const FJson& Json, const std::string& What)
		{
			if (Json.is_object())
			{
				if (Json.size() == 1 && Json.contains("add"))
				{
					const st_value List = IdList(ClientRequest, Json["add"], What, ST_IDS_ADD);
					RequireLinkable(ClientRequest, TargetOf(ClientRequest, Field), List.u.ids, List.len);
					return List;
				}
				if (Json.size() == 1 && Json.contains("remove"))
				{
					return IdList(ClientRequest, Json["remove"], What, ST_IDS_REMOVE);
				}
				RefuseRequest(400, What + " expects a list of record ids, or {\"add\": [...]} or {\"remove\": [...]}");
			}
			if (Json.is_array() && !Json.empty() && Json[0].is_array())
			{
				return CommandList(ClientRequest, Field, Json, What);
			}
			const st_value List = IdList(ClientRequest, Json, What);
			RequireLinkable(ClientRequest, TargetOf(ClientRequest, Field), List.u.ids, List.len);
			return List;
		}

		// A link: a record id, or the {"id": ..., "name": ...} that reading the field gives.
		st_value LinkFrom(FRequest& ClientRequest, const Core::FField& Field, const FJson& Json, const std::string& What)
		{
			const FJson& Id = Json.is_object() && Json.contains("id") ? Json["id"] : Json;
			if (!Id.is_number_integer())
			{
				RefuseRequest(400, What + " expects a record id");
			}
			const st_id Linked = Id.get<int64_t>();
			if (Linked <= 0)
			{
				return st_value{};
			}
			RequireLinkable(ClientRequest, TargetOf(ClientRequest, Field), &Linked, 1);
			return FValue::Ref(Linked).Raw;
		}

		std::string BytesFrom(const FJson& Json, const std::string& What)
		{
			std::string Bytes;
			if (!Json.is_string() || !Core::Crypto::FromBase64(Json.get_ref<const std::string&>(), Core::Crypto::EBase64::Standard, Bytes))
			{
				RefuseRequest(400, What + " expects its bytes as base64 text");
			}
			return Bytes;
		}

		// Refuses what is not written as text, saying what is expected.
		st_value TextFrom(const FJson& Json, const std::string& What, const char* Expected)
		{
			if (!Json.is_string())
			{
				RefuseRequest(400, What + " expects " + Expected);
			}
			return TextValue(Json);
		}

		// A value for one field, as create and write take it.
		st_value ForField(FRequest& ClientRequest, const FModelClass* Model, const Core::FField& Field, const FJson& Json)
		{
			const std::string What = "field '" + Model->NameText + "." + NameToText(Field.Name) + "'";
			if (Json.is_null())
			{
				return st_value{};
			}
			const auto Keep = [&](const std::string& Bytes)
			{
				const st_blob* Kept = ClientRequest.Env->Blob(Bytes);
				return std::string_view(Kept->data, Kept->len);
			};
			switch (Field.Type)
			{
				case ST_F_ONE2MANY:
				case ST_F_MANY2MANY:
					return ListFrom(ClientRequest, Field, Json, What);
				case ST_F_BOOL:
					if (!Json.is_boolean())
					{
						RefuseRequest(400, What + " expects true or false");
					}
					return FValue(Json.get<bool>()).Raw;
				case ST_F_INT:
					if (!Json.is_number_integer())
					{
						RefuseRequest(400, What + " expects a whole number");
					}
					return FValue(Json.get<int64_t>()).Raw;
				case ST_F_FLOAT:
				case ST_F_MONETARY:
					if (!Json.is_number())
					{
						RefuseRequest(400, What + " expects a number");
					}
					return FValue(Json.get<double>()).Raw;
				case ST_F_DATE:
					return TextFrom(Json, What, "a date, like \"2026-12-31\"");
				case ST_F_DATETIME:
					return TextFrom(Json, What, "a date and time, like \"2026-12-31 23:59:59\"");
				case ST_F_BINARY:
					return FValue::Bytes(Keep(BytesFrom(Json, What))).Raw;
				case ST_F_JSON: // any JSON, given as itself and not as text holding it
					return FValue(Keep(Json.dump())).Raw;
				case ST_F_MANY2ONE:
					return LinkFrom(ClientRequest, Field, Json, What);
				case ST_F_REFERENCE:
					return ReferredFrom(ClientRequest, Field, Json, What);
				default:
					return TextFrom(Json, What, "text");
			}
		}

		// A search path names a field, "id", or a walk through links ("line_ids.price").
		// It is checked here so that only names the models really have are ever kept.
		void CheckPath(FRequest& ClientRequest, const FModelClass* Model, std::string_view Path)
		{
			for (int Depth = 0;; ++Depth)
			{
				if (Depth == 8)
				{
					RefuseRequest(400, "a search path goes through at most 8 fields");
				}
				const size_t DotAt = Path.find('.');
				const std::string_view Head = Path.substr(0, DotAt);
				if (Head == "id" && DotAt == std::string_view::npos)
				{
					return;
				}
				const Core::FField& Field = FieldOf(Model, Head);
				if (DotAt == std::string_view::npos)
				{
					return;
				}
				Model = TargetOf(ClientRequest, Field);
				if (!Model)
				{
					RefuseRequest(400, "'" + NameForMessage(Head) + "' does not lead to other records, so nothing can follow it in a search path");
				}
				Path = Path.substr(DotAt + 1);
			}
		}

		st_op OpFrom(const FJson& Json)
		{
			const std::string& Text = Json.get_ref<const std::string&>();
			for (const auto& [Name, OperatorCode] : OpNames)
			{
				if (Text == Name)
				{
					return OperatorCode;
				}
			}
			RefuseRequest(400, "'" + NameForMessage(Text) + "' is not a search operator; use =, !=, <, <=, >, >=, like, not like, ilike, not ilike, =like, =ilike, in, not in, child_of or parent_of");
		}

		std::vector<st_id> IdsFrom(const FJson& In, bool bRequired)
		{
			std::vector<st_id> Ids;
			if (!In.contains("ids"))
			{
				if (bRequired)
				{
					RefuseRequest(400, "\"ids\" is missing: the list of record ids this applies to");
				}
				return Ids;
			}
			const FJson& Json = In["ids"];
			if (!Json.is_array())
			{
				RefuseRequest(400, "\"ids\" is a list of record ids");
			}
			for (const FJson& Item : Json)
			{
				if (!Item.is_number_integer() || Item.get<int64_t>() <= 0)
				{
					RefuseRequest(400, "\"ids\" is a list of record ids");
				}
				Ids.push_back(Item.get<int64_t>());
			}
			return Ids;
		}

	} // namespace

	st_value TextValue(const FJson& Json)
	{
		return FValue(std::string_view(Json.get_ref<const std::string&>())).Raw;
	}

	// A value whose type the request itself decides (search values, "any value" arguments).
	st_value ValueOfAnyType(FRequest& ClientRequest, const FJson& Json, const std::string& What)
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
				return IdList(ClientRequest, Json, What);
			case FJson::value_t::object:
			case FJson::value_t::binary:
			case FJson::value_t::discarded:
				break;
		}
		RefuseRequest(400, What + " cannot be an object");
	}

	// Refuses a value for a read-only field: those are an app's own code's to set (the owner, night 1).
	// Every value a client sends to be saved comes through here: created, written, copied, imported,
	// given to a method, or on a line of a list. A worked-out field has a refusal of its own, and what
	// a client says of who made or changed a record is left aside without a word, both in the core.
	static void RequireSettable(const FRequest& ClientRequest, const FModelClass* Model, const Core::FField& Field)
	{
		if (!ClientRequest.bForm && (Field.Flags & ST_FF_READONLY) && !Field.Computed() && !Model->IsLogField(static_cast<int>(Field.Slot)))
		{
			throw FError("'" + Field.Label + "' on " + Model->Description + " is read-only: it cannot be set from outside");
		}
	}

	FVals ValsFrom(FRequest& ClientRequest, const FModelClass* Model, const FJson& Json, const std::string& What)
	{
		if (!Json.is_object())
		{
			RefuseRequest(400, What + " must be an object of field names and values, like {\"name\": \"Ada\"}");
		}
		FVals Vals(GApi->vals_new(ClientRequest.Env->Raw()));
		for (auto FoundEntry = Json.begin(); FoundEntry != Json.end(); ++FoundEntry)
		{
			const Core::FField& Field = FieldOf(Model, FoundEntry.key());
			RequireSettable(ClientRequest, Model, Field);
			GApi->vals_set(Vals.Raw(), Field.Name, ForField(ClientRequest, Model, Field, FoundEntry.value()));
		}
		return Vals;
	}

	FDomain& DomainFrom(FRequest& ClientRequest, const FModelClass* Model, const FJson& Json, uint32_t Limit)
	{
		FDomain& Domain = ClientRequest.Domains.emplace_back();
		if (!Json.is_null())
		{
			if (!Json.is_array())
			{
				RefuseRequest(400, "search conditions are a list, like [[\"name\", \"=\", \"Ada\"]]");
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
						RefuseRequest(400, "between search conditions only \"|\" (or), \"&\" (and) and \"!\" (not) may stand, each before what it applies to");
					}
					Domain.Operator(Sign == "|" ? ST_OR : (Sign == "&" ? ST_AND : ST_NOT));
					Open += Sign == "!" ? 0 : 1;
					continue;
				}
				--Open;
				if (!Item.is_array() || Item.size() != 3 || !Item[0].is_string() || !Item[1].is_string())
				{
					RefuseRequest(400, "a search condition is [field, operator, value], like [\"name\", \"=\", \"Ada\"]");
				}
				const std::string& Path = Item[0].get_ref<const std::string&>();
				CheckPath(ClientRequest, Model, Path);
				const st_op OperatorCode = OpFrom(Item[1]);
				const std::string What = "the value searched for in '" + NameForMessage(Path) + "'";
				const bool bLists = OperatorCode == ST_IN || OperatorCode == ST_NOT_IN;
				bool bValues = false; // a list of texts or other values, rather than of record ids
				for (size_t Index = 0; bLists && Item[2].is_array() && Index < Item[2].size(); ++Index)
				{
					bValues = bValues || !Item[2][Index].is_number_integer();
				}
				if (bValues)
				{ // one of these values: the same as so many "=" joined by "|"
					if (OperatorCode == ST_NOT_IN)
					{
						Domain.Operator(ST_NOT);
					}
					for (size_t Index = 1; Index < Item[2].size(); ++Index)
					{
						Domain.Operator(ST_OR);
					}
					for (const FJson& One : Item[2])
					{
						Domain.WhereNamed(MakeRequestName(Path), ST_EQ, FValue(ValueOfAnyType(ClientRequest, One, What)));
					}
					continue;
				}
				// One id may stand for a list of one, as Odoo has it: ["user_ids", "in", 7].
				const bool bIds = bLists ? !Item[2].is_number_integer() : ((OperatorCode == ST_CHILD_OF || OperatorCode == ST_PARENT_OF) && Item[2].is_array());
				Domain.WhereNamed(MakeRequestName(Path), OperatorCode, FValue(bIds ? IdList(ClientRequest, Item[2], What) : ValueOfAnyType(ClientRequest, Item[2], What)));
			}
			if (Open != 0)
			{
				RefuseRequest(400, "the search conditions are incomplete: a \"|\", \"&\" or \"!\" has nothing after it to apply to");
			}
		}
		Domain.Limit(Limit);
		return Domain;
	}

	FRecordset RecordsFrom(FRequest& ClientRequest, FModelClass* Model, const FJson& In, bool bRequired)
	{
		const std::vector<st_id> Ids = IdsFrom(In, bRequired);
		return FRecordset(ClientRequest.Env->Raw(), Browse(ClientRequest.Env, ClientRequest.Env->Cache(Model), Ids.data(), static_cast<uint32_t>(Ids.size())));
	}

	void RefuseUnknownKeys(const FJson& In, std::initializer_list<const char*> Known, const char* Action)
	{
		for (auto FoundEntry = In.begin(); FoundEntry != In.end(); ++FoundEntry)
		{
			if (std::none_of(Known.begin(), Known.end(), [&](const char* Key)
			{ return FoundEntry.key() == Key; }))
			{
				std::string List;
				for (const char* Key : Known)
				{
					List += (List.empty() ? "" : ", ") + std::string("\"") + Key + "\"";
				}
				RefuseRequest(400, "'" + NameForMessage(FoundEntry.key()) + "' is not understood by " + Action + ", which takes " + List);
			}
		}
	}

} // namespace Strata::Server
