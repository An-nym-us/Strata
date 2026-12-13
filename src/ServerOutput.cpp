// Values on their way out to a client, as JSON.
#include "ServerParts.h"

namespace Strata::Server
{

	namespace
	{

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

	} // namespace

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
				Record[NameToText(Cache->Cls->Fields[Slot].Name)] = FieldValue(Rq, Cache, Row, Slot);
			}
			Out.push_back(std::move(Record));
		}
		return Out;
	}

} // namespace Strata::Server
