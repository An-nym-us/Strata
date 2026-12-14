// Values on their way out to a client, as JSON.
#include "ServerParts.h"

namespace Strata::Server
{

	namespace
	{

		FJson FieldValue(FRequest& ClientRequest, FCache* Cache, uint32_t Row, uint32_t Slot)
		{
			const Core::FField& Field = Cache->ModelClass->Fields[Slot];
			if (IsMany(Field.Type) && Field.LinkedModel && Core::RulesMayHideRecords(ClientRequest.Env, Field.LinkedModel)) // untested (without "Field.LinkedModel"; without "Core::RulesMayHideRecords(ClientRequest.Env, Field.LinkedModel)"): a list always has a model, and one that is not narrowed is only filtered in vain
			{                                                                                                               // a list names the records its reader may read and that are not archived, as in Odoo: the others are not counted either
				const st_rs Mine = Core::ReadLinked(ClientRequest.Env, Cache, Row, Slot);
				if (!ClientRequest.Env->Error.empty())
				{
					ThrowPendingError(ClientRequest.Env);
				}
				FJson Out = FJson::array();
				for (uint32_t Index = 0; Index < Mine.n; ++Index)
				{
					Out.push_back(Core::CacheOf(Mine.cache)->Ids[Mine.rows[Index]]);
				}
				return Out;
			}
			st_value Value{};
			if (!CellGet(ClientRequest.Env, Cache, Row, Slot, &Value))
			{
				ThrowPendingError(ClientRequest.Env);
			}
			if (Value.type == ST_NULL)
			{
				return IsMany(Field.Type) ? FJson::array() : FJson(nullptr);
			}
			if (Value.type == ST_REF)
			{
				FJson Link = FJson::object();
				Link["id"] = Value.u.i;
				if (FModelClass* Target = TargetOf(ClientRequest, Field))
				{
					Link["name"] = DisplayName(ClientRequest, Target, Value.u.i);
				}
				return Link;
			}
			if (Field.Type == ST_F_REFERENCE)
			{
				return ReferredJson(ClientRequest, Value);
			}
			if (Field.Type == ST_F_JSON && Value.type == ST_STR)
			{
				FJson Document = FJson::parse(std::string_view(Value.u.s, Value.len), nullptr, false);
				return Document.is_discarded() ? FJson(nullptr) : Document;
			}
			return ValueToJson(Value);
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

	FJson ValueToJson(const st_value& Value)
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

	FJson ReferredJson(FRequest& ClientRequest, const st_value& Value)
	{
		Core::FReferred To;
		FModelClass* Model = nullptr;
		if (Core::FReferred::Parse(Core::FVal::From(Value).StringValue, To))
		{
			Model = ClientRequest.Env->ModelRegistry->Get(Core::FindPermanentName(To.Model));
		}
		// speed: one question per record named; a list of many could ask for all of them at once.
		if (!Model || FRecordset(ClientRequest.Env->Raw(), Browse(ClientRequest.Env, ClientRequest.Env->Cache(Model), &To.Id, 1)).Sudo().Exists().IsEmpty())
		{
			return nullptr; // the record is gone, or its model with the app that had it
		}
		return FJson{{"model", To.Model}, {"id", To.Id}, {"name", DisplayName(ClientRequest, Model, To.Id)}};
	}

	const std::string& DisplayName(FRequest& ClientRequest, FModelClass* Model, st_id Id)
	{
		auto [FoundEntry, Fresh] = ClientRequest.Names.try_emplace({Model, Id});
		if (Fresh)
		{
			try
			{
				// The name of a linked record is shown also when the record itself is out of the
				// user's reach (Odoo reads it under sudo too): a link is not left as a bare number.
				FoundEntry->second = std::string(Base::DisplayName(FRecordset(ClientRequest.Env->Raw(), Browse(ClientRequest.Env, ClientRequest.Env->Cache(Model), &Id, 1)).Sudo()));
			}
			catch (const FError&)
			{ // the record is gone: the link is shown without a name
			}
		}
		return FoundEntry->second;
	}

	std::vector<uint32_t> SlotsFrom(const FModelClass* Model, const FJson* Fields)
	{
		std::vector<uint32_t> Slots;
		if (!Fields || Fields->is_null())
		{ // every field that is there for the person asking
			for (uint32_t Index = 0; Index < Model->Fields.size(); ++Index)
			{
				if (IsVisibleToUser(Model, Model->Fields[Index]))
				{
					Slots.push_back(Index);
				}
			}
			return Slots;
		}
		if (!Fields->is_array())
		{
			RefuseRequest(400, "\"fields\" is a list of field names");
		}
		for (const FJson& Name : *Fields)
		{
			if (!Name.is_string())
			{
				RefuseRequest(400, "\"fields\" is a list of field names");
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

	FJson RecordsJson(FRequest& ClientRequest, const st_rs& RawRecords, const std::vector<uint32_t>& Slots)
	{
		FJson Out = FJson::array();
		if (!RawRecords.cache)
		{
			return Out;
		}
		FCache* Cache = CacheOf(RawRecords.cache);
		// The edge's own check, whatever loaded these records: the user may read every one sent.
		// speed: after a search under the rules this asks nothing; after a method that read
		// under sudo it is one more query.
		Core::RequireReadable(ClientRequest.Env, Cache, RawRecords);
		// speed: a JSON tree is built (a map node per field of every record) and then written out
		// as text. Writing the text straight from the cache's columns, with each field's name
		// looked up once and not per record, is the usual way to make search_read several times
		// faster on long lists.
		for (uint32_t Index = 0; Index < RawRecords.n; ++Index)
		{
			const uint32_t Row = RawRecords.rows[Index];
			FJson Record = FJson::object();
			Record["id"] = Cache->Ids[Row];
			for (uint32_t Slot : Slots)
			{
				Record[NameToText(Cache->ModelClass->Fields[Slot].Name)] = FieldValue(ClientRequest, Cache, Row, Slot);
			}
			Out.push_back(std::move(Record));
		}
		return Out;
	}

} // namespace Strata::Server
