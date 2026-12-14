// The actions of the remote interface: search, read, create, write, unlink, call and the rest.
#include "ServerParts.h"

namespace Strata::Server
{

	namespace
	{

		// The "order" of a search, when it gives one.
		void OrderFrom(FDomain& Domain, const FJson& In)
		{
			if (In.contains("order"))
			{
				if (!In["order"].is_string())
				{
					RefuseRequest(400, "\"order\" is text, like \"name desc, id\"");
				}
				try
				{
					Domain.OrderBy(In["order"].get_ref<const std::string&>(), &MakeRequestName);
				}
				catch (const FError& Exception)
				{
					RefuseRequest(400, Exception.what());
				}
			}
		}

		// {"id": 7, "values": {...}}: a record and what changes on it.
		bool IsChange(const FJson& One)
		{
			return One.contains("id") && One["id"].is_number_integer() && One.contains("values"); // untested (without "One.contains("id")"): a name that is not there would be read
		}

		// The number one before (-1) or after (1) this one in an order.
		int64_t NeighbourNumber(int64_t Number, int64_t Step)
		{
			if (Number == (Step < 0 ? INT64_MIN : INT64_MAX))
			{
				throw FError("there is no number left to put a record there: give the records near it smaller numbers");
			}
			return Number + Step;
		}

		// Values a method gave for a record of `Model` (defaults, what an onchange sets), without the
		// fields that are not there for the person asking.
		FJson ValsJson(FRequest& ClientRequest, const FModelClass* Model, const FVals& Vals)
		{
			FJson Out = FJson::object();
			if (Vals.Raw())
			{
				for (const auto& [Key, Value] : reinterpret_cast<const FValsObj*>(Vals.Raw())->Items)
				{
					const int FieldPosition = Model->Find(Key);
					if (FieldPosition < 0) // untested: the values of a record are its fields'
					{
						continue;
					}
					const FField& Field = Model->Fields[static_cast<size_t>(FieldPosition)];
					if (!IsVisibleToUser(Model, Field))
					{
						continue;
					}
					Out[NameToText(Key)] = Field.Type == ST_F_REFERENCE ? ReferredJson(ClientRequest, Value) : Value.type == ST_IDS ? IdArray(Value.u.ids, Value.len)
					                                                                                                                : ValueToJson(Value);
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

		FVals ValsOrNone(FRequest& ClientRequest, FModelClass* Model, const FJson& In)
		{
			return In.contains("values") ? ValsFrom(ClientRequest, Model, In["values"], "\"values\"") : FVals(GApi->vals_new(ClientRequest.Env->Raw()));
		}

		// Groups as a board's columns: the empty ones the field's group_expand method names join, all in
		// its order, after the one of records without a value. "folded" says which start closed (Odoo's `fold`).
		void AddEmptyGroups(FRequest& ClientRequest, FModelClass* Model, const std::string& Key, const FDomain& Domain, size_t Totals, FJson& Groups, FJson& Out)
		{
			const int Slot = Model->Find(FindPermanentName(Key));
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
				const st_value More = ClientRequest.All(Model).CallDynamic(Field->GroupExpand, {FValue(Asked)}).Raw;
				Wanted.insert(Wanted.end(), More.u.ids, More.u.ids + More.len);
			}
			const FRecordset Columns = Base::Search(ClientRequest.All(Field->LinkedModel), FDomain{{"id", ST_IN, FValue::Ids(Wanted)}});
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
			const int Fold = Field->LinkedModel->Find(FindPermanentName("fold"));
			const bool bFolds = Fold >= 0 && Field->LinkedModel->Fields[static_cast<size_t>(Fold)].Type == ST_F_BOOL && IsVisibleToUser(Field->LinkedModel, Field->LinkedModel->Fields[static_cast<size_t>(Fold)]);
			for (uint32_t Index = 0; Index < Columns.Num(); ++Index)
			{
				const st_id Id = Columns.Id(Index);
				Placed.insert(Id);
				if (std::find(Ids.begin(), Ids.end(), Id) == Ids.end())
				{
					FJson Empty = FJson::array({FJson::array({Id, DisplayName(ClientRequest, Field->LinkedModel, Id)}), 0});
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

		// The texts under "groupby" or "aggregates" of a request; none when it has no such key.
		std::vector<std::string> SpecTexts(const FJson& In, const char* Key)
		{
			std::vector<std::string> Texts;
			if (!In.contains(Key))
			{
				return Texts;
			}
			if (!In[Key].is_array())
			{
				RefuseRequest(400, std::string("\"") + Key + "\" is a list of texts, like [\"partner_id\", \"date_order:month\"] or [\"amount_total:sum\", \"__count\"]");
			}
			for (const FJson& Item : In[Key])
			{
				if (!Item.is_string())
				{
					RefuseRequest(400, std::string("\"") + Key + "\" is a list of texts");
				}
				Texts.push_back(Item.get<std::string>());
			}
			return Texts;
		}

		// Which records a read_group looks at, and which of the groups it gives, in which order.
		FDomain& GroupsWanted(FRequest& ClientRequest, const FModelClass* Model, const FJson& In, const std::vector<std::string>& KeyTexts, const std::vector<std::string>& TotalTexts)
		{
			static const FJson Everything;
			uint32_t Limit = 0;
			if (In.contains("limit"))
			{
				if (!In["limit"].is_number_integer() || In["limit"].get<int64_t>() < 0 || In["limit"].get<int64_t>() > 1000000000)
				{
					RefuseRequest(400, "\"limit\" is a whole number; 0 means no limit");
				}
				Limit = static_cast<uint32_t>(In["limit"].get<int64_t>());
			}
			FDomain& Domain = DomainFrom(ClientRequest, Model, In.contains("domain") ? In["domain"] : Everything, Limit);
			if (In.contains("offset"))
			{
				if (!In["offset"].is_number_integer() || In["offset"].get<int64_t>() < 0 || In["offset"].get<int64_t>() > 4000000000)
				{
					RefuseRequest(400, "\"offset\" is a whole number: how many groups to skip");
				}
				Domain.Offset(static_cast<uint32_t>(In["offset"].get<int64_t>()));
			}
			if (In.contains("order"))
			{ // "amount:sum desc": the groups with the most first
				if (!In["order"].is_string())
				{
					RefuseRequest(400, "\"order\" is a text, like \"amount_total:sum desc\"");
				}
				const std::string& Order = In["order"].get_ref<const std::string&>();
				const std::string By = Order.substr(0, Order.find_first_of(" ,"));
				if (std::find(KeyTexts.begin(), KeyTexts.end(), By) == KeyTexts.end() && std::find(TotalTexts.begin(), TotalTexts.end(), By) == TotalTexts.end())
				{
					RefuseRequest(400, "\"order\" names one of the \"groupby\" or \"aggregates\" asked for, not '" + NameForMessage(By) + "'");
				}
				Domain.OrderBy(Order, &MakeRequestName);
			}
			return Domain;
		}

		// The groups as the client gets them: a list for each, its keys first and its totals after them.
		FJson GroupLines(FRequest& ClientRequest, const FModelClass* Model, const std::vector<std::string>& KeyTexts, const st_value* Cells, uint32_t Rows, size_t Width)
		{
			FJson Groups = FJson::array();
			for (uint32_t Row = 0; Row < Rows; ++Row)
			{
				FJson Line = FJson::array();
				for (size_t Column = 0; Column < Width; ++Column)
				{
					const st_value& Cell = Cells[Row * Width + Column];
					// untested (without "Column < KeyTexts.size()"; < as <=): no total is a link
					if (Cell.type == ST_REF && Column < KeyTexts.size())
					{ // a link: the record's id and its name, as a list shows it
						const int Index = Model->Find(FindPermanentName(KeyTexts[Column].substr(0, KeyTexts[Column].find(':'))));
						FModelClass* Others = Index >= 0 ? Model->Fields[static_cast<size_t>(Index)].LinkedModel : nullptr;
						Line.push_back(FJson::array({Cell.u.i, Others ? DisplayName(ClientRequest, Others, Cell.u.i) : std::string()}));
						continue;
					}
					Line.push_back(ValueToJson(Cell));
				}
				Groups.push_back(std::move(Line));
			}
			return Groups;
		}

	} // namespace

	FJson DoSearch(FRequest& ClientRequest, FModelClass* Model, const FJson& In)
	{
		RefuseUnknownKeys(In, {"domain", "limit", "offset", "order", "fields", "active_test"}, "search");
		uint32_t Limit = DefaultLimit;
		if (In.contains("limit"))
		{
			const FJson& Item = In["limit"];
			if (!Item.is_number_integer() || Item.get<int64_t>() < 0 || Item.get<int64_t>() > 1000000000)
			{
				RefuseRequest(400, "\"limit\" is a whole number; 0 means no limit");
			}
			Limit = static_cast<uint32_t>(Item.get<int64_t>());
		}
		// One record more than asked for is fetched, to tell whether there are more.
		static const FJson Everything; // no conditions
		FDomain& Domain = DomainFrom(ClientRequest, Model, In.contains("domain") ? In["domain"] : Everything, Limit ? Limit + 1 : 0);
		if (In.contains("active_test") && In["active_test"] == false)
		{
			Domain.WithArchived();
		}
		if (In.contains("offset"))
		{
			const FJson& Item = In["offset"];
			if (!Item.is_number_integer() || Item.get<int64_t>() < 0 || Item.get<int64_t>() > 4000000000)
			{
				RefuseRequest(400, "\"offset\" is a whole number: how many records to skip");
			}
			Domain.Offset(static_cast<uint32_t>(Item.get<int64_t>()));
		}
		OrderFrom(Domain, In);
		st_rs Found = Base::Search(ClientRequest.All(Model), Domain).Raw();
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
			Out["records"] = RecordsJson(ClientRequest, Found, SlotsFrom(Model, &In["fields"]));
		}
		return Out;
	}

	// How many records a search would find, without fetching them.
	FJson DoCount(FRequest& ClientRequest, FModelClass* Model, const FJson& In)
	{
		RefuseUnknownKeys(In, {"domain", "active_test", "limit"}, "count");
		static const FJson Everything;
		FDomain& Domain = DomainFrom(ClientRequest, Model, In.contains("domain") ? In["domain"] : Everything, 0);
		if (In.contains("limit"))
		{ // no further than this: a list says "10,000+" without counting millions
			if (!In["limit"].is_number_unsigned() || In["limit"].get<uint64_t>() == 0 || In["limit"].get<uint64_t>() > UINT32_MAX)
			{
				RefuseRequest(400, "\"limit\" is the number to stop counting at, 1 or more");
			}
			Domain.Limit(In["limit"].get<uint32_t>());
		}
		if (In.contains("active_test") && In["active_test"] == false)
		{
			Domain.WithArchived();
		}
		FJson Out = FJson::object();
		Out["count"] = Base::SearchCount(ClientRequest.All(Model), Domain);
		return Out;
	}

	FJson DoRead(FRequest& ClientRequest, FModelClass* Model, const FJson& In)
	{
		RefuseUnknownKeys(In, {"ids", "fields"}, "read");
		const FRecordset Records = RecordsFrom(ClientRequest, Model, In, true);
		FJson Out = FJson::object();
		Out["records"] = RecordsJson(ClientRequest, Records.Raw(), SlotsFrom(Model, In.contains("fields") ? &In["fields"] : nullptr));
		return Out;
	}

	FJson DoCreate(FRequest& ClientRequest, FModelClass* Model, const FJson& In)
	{
		RefuseUnknownKeys(In, {"values"}, "create");
		if (!In.contains("values"))
		{
			RefuseRequest(400, "\"values\" is missing: the field values of the new record");
		}
		if (In["values"].is_array())
		{ // a list of records: they are made together
			std::vector<st_vals*> Raw;
			for (const FJson& One : In["values"])
			{
				Raw.push_back(ValsFrom(ClientRequest, Model, One, "each of \"values\"").Raw());
			}
			const st_rs Several = GApi->create_many(ClientRequest.Env->Raw(), ClientRequest.All(Model).Raw(), Raw.data(), static_cast<uint32_t>(Raw.size()));
			if (ClientRequest.Env->Abi.error)
			{
				ThrowPendingError(ClientRequest.Env);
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
		const FRecordset Made = Base::Create(ClientRequest.All(Model), ValsFrom(ClientRequest, Model, In["values"], "\"values\""));
		if (Made.IsEmpty())
		{
			throw FError("create did not return a record");
		}
		FJson Out = FJson::object();
		Out["id"] = Made.Id();
		return Out;
	}

	// The records named, or all those a search finds, as a file; see Exchange.h.
	FJson DoExport(FRequest& ClientRequest, FModelClass* Model, const FJson& In)
	{
		RefuseUnknownKeys(In, {"ids", "domain", "active_test", "order", "fields", "format", "compatible"}, "export");
		if (In.contains("ids"))
		{
			return AnswerExchange([&]
			{ return Exchange::Export(ClientRequest.Env, Model, RecordsFrom(ClientRequest, Model, In, true), In); });
		}
		static const FJson Everything;
		FDomain& Domain = DomainFrom(ClientRequest, Model, In.contains("domain") ? In["domain"] : Everything, 0);
		if (In.contains("active_test") && In["active_test"] == false) // untested (without "In.contains("active_test")"): what is not there is not false either
		{
			Domain.WithArchived();
		}
		OrderFrom(Domain, In);
		return AnswerExchange([&]
		{ return Exchange::Export(ClientRequest.Env, Model, Base::Search(ClientRequest.All(Model), Domain), In); });
	}

	FJson DoImport(FRequest& ClientRequest, FModelClass* Model, const FJson& In)
	{
		RefuseUnknownKeys(In, {"fields", "rows", "mode", "dates", "decimal", "tracking"}, "import");
		return AnswerExchange([&]
		{
			return Exchange::Import(ClientRequest.Env, Model, In, [&ClientRequest](const FModelClass* Of, const FJson& Values)
			{
				try
				{
					return ValsFrom(ClientRequest, Of, Values, "a row");
				}
				catch (const FProblem& Problem)
				{ // about this row, not about the request
					throw FError(Problem.Message);
				}
			});
		});
	}

	// The same values for several records, or, as "each", its own for each of them: all of it or nothing.
	FJson DoWrite(FRequest& ClientRequest, FModelClass* Model, const FJson& In)
	{
		if (In.contains("each"))
		{
			RefuseUnknownKeys(In, {"each"}, "write");
			if (!In["each"].is_array())
			{
				RefuseRequest(400, "\"each\" is a list of records and what changes on them, like [{\"id\": 7, \"values\": {\"name\": \"Ada\"}}]");
			}
			bool bAll = true;
			for (const FJson& One : In["each"])
			{
				if (One.size() != 2 || !IsChange(One))
				{
					RefuseRequest(400, "each of \"each\" is a record and what changes on it, like {\"id\": 7, \"values\": {\"name\": \"Ada\"}}");
				}
				bAll = DoWrite(ClientRequest, Model, FJson{{"ids", FJson::array({One["id"]})}, {"values", One["values"]}})["ok"].get<bool>() && bAll;
			}
			return FJson{{"ok", bAll}};
		}
		RefuseUnknownKeys(In, {"ids", "values"}, "write");
		if (!In.contains("values"))
		{
			RefuseRequest(400, "\"values\" is missing: the field values to change");
		}
		const FRecordset Records = RecordsFrom(ClientRequest, Model, In, true);
		FJson Out = FJson::object();
		Out["ok"] = static_cast<bool>(Base::Write(Records, ValsFrom(ClientRequest, Model, In["values"], "\"values\"")));
		return Out;
	}

	// Records put in the order given, by a whole number field that keeps it. `moved`, a record that was
	// dragged, gets its new values first: {"id": 7, "values": {"stage_id": 3}}, all of it or nothing.
	// The list may be the first part of a longer one, so the last keeps its number and those above get
	// lower ones, and only where the order is not already right: what comes after them, which was not
	// sent, stays after them. Two with the same number keep the order they have by the model's own.
	FJson DoResequence(FRequest& ClientRequest, FModelClass* Model, const FJson& In)
	{
		RefuseUnknownKeys(In, {"ids", "field", "moved"}, "resequence");
		st_id Dragged = 0;
		if (In.contains("moved"))
		{
			const FJson& Moved = In["moved"];
			if (!IsChange(Moved))
			{
				RefuseRequest(400, "\"moved\" is the record dragged and what changes on it, like {\"id\": 7, \"values\": {\"stage_id\": 3}}");
			}
			Dragged = Moved["id"].get<st_id>();
			if (!Moved["values"].empty()) // untested (always so): no values change nothing
			{
				DoWrite(ClientRequest, Model, FJson{{"ids", FJson::array({Moved["id"]})}, {"values", Moved["values"]}});
			}
		}
		const std::string Name = In.contains("field") && In["field"].is_string() ? In["field"].get<std::string>() : "sequence";
		const FRecordset Records = RecordsFrom(ClientRequest, Model, In, false);
		const int Slot = Model->Find(FindPermanentName(Name));
		if (Slot < 0 || Model->Fields[static_cast<size_t>(Slot)].Type != ST_F_INT || !IsVisibleToUser(Model, Model->Fields[static_cast<size_t>(Slot)]))
		{
			RefuseRequest(400, "model '" + Model->NameText + "' keeps no order in a whole number field '" + NameForMessage(Name) + "'");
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
					Number = std::max(Was, NeighbourNumber(Records[Index - 1].Get(Name).AsInt(), 1));
				}
			}
			else
			{
				const bool bInOrder = Place[Ids[Index]] < Place[Ids[Index + 1]];
				if (Was > Below || (Was == Below && !bInOrder))
				{
					Number = Was == BelowWas && bInOrder ? Below : NeighbourNumber(Below, -1);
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

	FJson DoUnlink(FRequest& ClientRequest, FModelClass* Model, const FJson& In)
	{
		RefuseUnknownKeys(In, {"ids"}, "unlink");
		const FRecordset Records = RecordsFrom(ClientRequest, Model, In, true);
		FJson Out = FJson::object();
		Out["ok"] = static_cast<bool>(Base::Unlink(Records));
		return Out;
	}

	FJson DoCall(FRequest& ClientRequest, FModelClass* Model, const std::string& Name, const FJson& In)
	{
		RefuseUnknownKeys(In, {"ids", "args"}, "call");
		const st_name NameId = FindPermanentName(Name);
		const uint32_t Id = NameId ? MethodFind(NameId) : 0;
		if (!Id || Id >= Model->Chains.size() || Model->Chains[Id].len == 0)
		{
			RefuseRequest(404, "model '" + Model->NameText + "' has no method '" + NameForMessage(Name) + "'");
		}
		const uint64_t MethodSignature = MethodSig(Id);
		if (Name[0] == '_')
		{
			RefuseRequest(403, "method '" + Name + "' is internal to its app (its name starts with '_') and cannot be called from outside");
		}

		static const FJson None = FJson::array();
		const FJson& Args = In.contains("args") ? In["args"] : None;
		const std::vector<uint64_t> Codes = ArgCodes(MethodSignature);
		if (!Args.is_array() || Args.size() != Codes.size())
		{
			RefuseRequest(400, "method '" + Name + "' takes " + std::to_string(Codes.size()) + (Codes.size() == 1 ? " argument" : " arguments") +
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
						RefuseRequest(400, What + " expects true or false");
					}
					Value = FValue(Item.get<bool>()).Raw;
					break;
				case ST_SIG_INT:
					if (!Item.is_number_integer())
					{
						RefuseRequest(400, What + " expects a whole number");
					}
					Value = FValue(Item.get<int64_t>()).Raw;
					break;
				case ST_SIG_FLOAT:
					if (!Item.is_number())
					{
						RefuseRequest(400, What + " expects a number");
					}
					Value = FValue(Item.get<double>()).Raw;
					break;
				case ST_SIG_TEXT:
					if (!Item.is_string())
					{
						RefuseRequest(400, What + " expects text");
					}
					Value = TextValue(Item);
					break;
				case ST_SIG_VALUE:
					Value = ValueOfAnyType(ClientRequest, Item, What);
					break;
				case ST_SIG_VALS:
					Value.type = ST_PTR;
					Value.u.p = ValsFrom(ClientRequest, Model, Item, What).Raw();
					break;
				case ST_SIG_DOMAIN:
					ClientRequest.RawDomains.push_back(DomainFrom(ClientRequest, Model, Item, 0).Raw());
					Value.type = ST_PTR;
					Value.u.p = &ClientRequest.RawDomains.back();
					break;
				default:
					RefuseRequest(400, "method '" + Name + "' takes records as an argument, which a remote call cannot pass");
			}
			Raw.push_back(Value);
		}

		const FRecordset Self = RecordsFrom(ClientRequest, Model, In, false);
		st_value Returned{};
		if (!GApi->call_dynamic(ClientRequest.Env->Raw(), Self.Raw(), NameId, Raw.data(), static_cast<uint32_t>(Raw.size()), &Returned))
		{
			ThrowPendingError(ClientRequest.Env);
		}
		FJson Out = FJson::object();
		switch (MethodSignature & 15)
		{
			case ST_SIG_BOOL:
				Out["result"] = Returned.u.i != 0;
				break;
			case ST_SIG_RECORDS:
				Out["result"] = Returned.type == ST_IDS ? IdArray(Returned.u.ids, Returned.len) : FJson::array();
				break;
			case ST_SIG_INT:
			case ST_SIG_FLOAT:
			case ST_SIG_TEXT:
			case ST_SIG_VALUE:
				Out["result"] = ValueToJson(Returned);
				break;
			default:
				Out["result"] = nullptr;
				break;
		}
		return Out;
	}

	FJson DoCopy(FRequest& ClientRequest, FModelClass* Model, const FJson& In)
	{
		RefuseUnknownKeys(In, {"ids", "values"}, "copy");
		const FRecordset Records = RecordsFrom(ClientRequest, Model, In, true);
		FJson Out = FJson::object();
		Out["ids"] = IdsJson(Base::Copy(Records, ValsOrNone(ClientRequest, Model, In)));
		return Out;
	}

	FJson DoDefaultGet(FRequest& ClientRequest, FModelClass* Model, const FJson& In)
	{
		RefuseUnknownKeys(In, {}, "default_get");
		FJson Out = FJson::object();
		Out["values"] = ValsJson(ClientRequest, Model, Base::DefaultGet(ClientRequest.All(Model)));
		return Out;
	}

	FJson DoNameSearch(FRequest& ClientRequest, FModelClass* Model, const FJson& In)
	{
		RefuseUnknownKeys(In, {"name", "domain", "limit"}, "name_search");
		static const FJson Everything;
		std::string Name;
		if (In.contains("name"))
		{
			if (!In["name"].is_string())
			{
				RefuseRequest(400, "\"name\" is the text to look for");
			}
			Name = In["name"].get<std::string>();
		}
		int64_t Limit = 100;
		if (In.contains("limit"))
		{
			if (!In["limit"].is_number_integer() || In["limit"].get<int64_t>() < 0 || In["limit"].get<int64_t>() > 1000000)
			{
				RefuseRequest(400, "\"limit\" is a whole number; 0 means no limit");
			}
			Limit = In["limit"].get<int64_t>();
		}
		const FDomain& Conditions = DomainFrom(ClientRequest, Model, In.contains("domain") ? In["domain"] : Everything, 0);
		const FRecordset Found = Base::NameSearch(ClientRequest.All(Model), Name, Conditions, Limit);
		FJson Out = FJson::object();
		FJson Pairs = FJson::array();
		for (uint32_t Index = 0; Index < Found.Num(); ++Index)
		{
			Pairs.push_back(FJson::array({Found.Id(Index), std::string(Base::DisplayName(Found[Index]))}));
		}
		Out["result"] = std::move(Pairs);
		return Out;
	}

	FJson DoOnchange(FRequest& ClientRequest, FModelClass* Model, const FJson& In)
	{
		RefuseUnknownKeys(In, {"id", "values", "field"}, "onchange");
		FRecordset Record = ClientRequest.All(Model);
		if (In.contains("id") && !In["id"].is_null())
		{
			if (!In["id"].is_number_integer())
			{
				RefuseRequest(400, "\"id\" is the id of the record being edited; leave it out for a new record");
			}
			const st_id Id = In["id"].get<int64_t>();
			Record = FRecordset(ClientRequest.Env->Raw(), Browse(ClientRequest.Env, ClientRequest.Env->Cache(Model), &Id, 1));
		}
		// An onchange runs the model's methods on what the form holds: only for someone who
		// could save the form. For a record that exists, they must be able to read and change it.
		Core::RequireRight(ClientRequest.Env, Model, Record.IsEmpty() ? ST_PERM_CREATE : ST_PERM_WRITE);
		for (const uint32_t Perm : {uint32_t(ST_PERM_READ), uint32_t(ST_PERM_WRITE)})
		{
			if (!Record.IsEmpty() && Core::HasRecordRules(ClientRequest.Env, Model, Perm))
			{
				Core::RequireRows(ClientRequest.Env, Model, Perm, {Record.Id()});
			}
		}
		std::string Field;
		if (In.contains("field"))
		{
			if (!In["field"].is_string())
			{
				RefuseRequest(400, "\"field\" is the name of the field that was changed");
			}
			Field = In["field"].get<std::string>();
			FieldOf(Model, Field); // a name the model does not have, or not for this user, is refused here
		}
		ClientRequest.bForm = true;
		const FVals Held = ValsOrNone(ClientRequest, Model, In);
		ClientRequest.bForm = false; // a batch goes on with the same request
		FJson Out = FJson::object();
		Out["value"] = ValsJson(ClientRequest, Model, Base::Onchange(Record, Held, Field));
		return Out;
	}

	FJson DoExists(FRequest& ClientRequest, FModelClass* Model, const FJson& In)
	{
		RefuseUnknownKeys(In, {"ids"}, "exists");
		FJson Out = FJson::object();
		Out["ids"] = IdsJson(RecordsFrom(ClientRequest, Model, In, true).Exists());
		return Out;
	}

	FJson DoReadGroup(FRequest& ClientRequest, FModelClass* Model, const FJson& In)
	{
		RefuseUnknownKeys(In, {"domain", "groupby", "aggregates", "limit", "offset", "expand", "order"}, "read_group");
		const std::vector<std::string> KeyTexts = SpecTexts(In, "groupby");
		std::vector<std::string> TotalTexts = SpecTexts(In, "aggregates");
		if (TotalTexts.empty())
		{
			TotalTexts.push_back("__count");
		}
		std::vector<st_name> Keys, Totals;
		for (const std::string& Text : KeyTexts)
		{
			Keys.push_back(MakeRequestName(Text));
		}
		for (const std::string& Text : TotalTexts)
		{
			Totals.push_back(MakeRequestName(Text));
		}
		FDomain& Domain = GroupsWanted(ClientRequest, Model, In, KeyTexts, TotalTexts);
		const st_domain Raw = Domain.Raw();
		const st_value* Cells = nullptr;
		uint32_t Rows = 0;
		if (!GApi->read_group(ClientRequest.Env->Raw(), ClientRequest.All(Model).Raw(), &Raw, Keys.data(), static_cast<uint32_t>(Keys.size()), Totals.data(), static_cast<uint32_t>(Totals.size()), &Cells, &Rows))
		{
			ThrowPendingError(ClientRequest.Env);
		}
		FJson Groups = GroupLines(ClientRequest, Model, KeyTexts, Cells, Rows, Keys.size() + Totals.size());
		FJson Out = FJson::object();
		if (In.contains("expand"))
		{
			if (!In["expand"].is_boolean() || Keys.size() != 1 || In.contains("limit") || In.contains("offset"))
			{
				RefuseRequest(400, "\"expand\" is true or false, for one \"groupby\" and no \"limit\" or \"offset\"");
			}
			if (In["expand"].get<bool>())
			{
				AddEmptyGroups(ClientRequest, Model, KeyTexts[0], Domain, Totals.size(), Groups, Out);
			}
		}
		Out["groupby"] = KeyTexts;
		Out["aggregates"] = TotalTexts;
		Out["groups"] = std::move(Groups);
		return Out;
	}

} // namespace Strata::Server
