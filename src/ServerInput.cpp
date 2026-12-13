// What a client sent, turned into values: every name looked up, every value converted to its field's type.
#include "ServerParts.h"

namespace Strata::Server
{

	namespace
	{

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
			const std::string What = "field '" + Model->NameS + "." + NameToText(Field.Name) + "'";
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

	} // namespace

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

	// Refuses a value for a read-only field: those are an app's own code's to set (the owner, night 1).
	// Every value a client sends to be saved comes through here: created, written, copied, imported,
	// given to a method, or on a line of a list. A worked-out field has a refusal of its own, and what
	// a client says of who made or changed a record is left aside without a word, both in the core.
	static void RequireSettable(const FRequest& Rq, const FModelClass* Model, const Core::FField& Field)
	{
		if (!Rq.bForm && (Field.Flags & ST_FF_READONLY) && !Field.Computed() && !Model->IsLogField(static_cast<int>(Field.Slot)))
		{
			throw FError("'" + Field.Label + "' on " + Model->Description + " is read-only: it cannot be set from outside");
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
			RequireSettable(Rq, Model, Field);
			GApi->vals_set(Vals.Raw(), Field.Name, ForField(Rq, Model, Field, It.value()));
		}
		return Vals;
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
						Domain.WhereNamed(MakeRequestName(Path), ST_EQ, FValue(Loose(Rq, One, What)));
					}
					continue;
				}
				// One id may stand for a list of one, as Odoo has it: ["user_ids", "in", 7].
				const bool bIds = bLists ? !Item[2].is_number_integer() : ((Op == ST_CHILD_OF || Op == ST_PARENT_OF) && Item[2].is_array());
				Domain.WhereNamed(MakeRequestName(Path), Op, FValue(bIds ? IdList(Rq, Item[2], What) : Loose(Rq, Item[2], What)));
			}
			if (Open != 0)
			{
				Fail(400, "the search conditions are incomplete: a \"|\", \"&\" or \"!\" has nothing after it to apply to");
			}
		}
		Domain.Limit(Limit);
		return Domain;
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

} // namespace Strata::Server
