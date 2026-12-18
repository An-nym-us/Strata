// Totals of records by group (read_group), and the groups of a board, which shows its empty columns as well.
#include "access/Access.h"
#include "models/Registry.h"
#include "records/Environment.h"
#include "server/ServerActions.h"
#include "server/ServerInput.h"
#include "server/ServerOutput.h"

#include <algorithm>
#include <set>
#include <vector>

namespace Strata::Server
{

	namespace
	{

		// The ids of the linked records that groups are of.
		std::vector<st_id> LinkedIds(const FJson& Groups)
		{
			std::vector<st_id> Ids;
			for (const FJson& Group : Groups)
			{
				if (Group[0].is_array())
				{
					Ids.push_back(Group[0][0].get<st_id>());
				}
			}
			return Ids;
		}

		// The records that are a board's columns, in their model's order: those that groups are of, and those the field's
		// group_expand method names besides.
		FRecordset ColumnsOf(const FRequest& ClientRequest, FModelClass* Model, const FField& Field, const FDomain& Domain, const FJson& Groups)
		{
			std::vector<st_id> Wanted = LinkedIds(Groups);
			if (Field.GroupExpandId)
			{
				const st_domain Raw = Domain.Raw();
				st_value Asked{};
				Asked.type = ST_PTR;
				Asked.u.p = &Raw;
				const st_value More = ClientRequest.All(Model).CallDynamic(Field.GroupExpand, {FValue(Asked)}).Raw;
				Wanted.insert(Wanted.end(), More.u.ids, More.u.ids + More.len);
			}
			return Base::Search(ClientRequest.All(Field.LinkedModel), FDomain{{"id", ST_IN, FValue::Ids(Wanted)}});
		}

		// Whether records of a model say that their column starts closed (Odoo's `fold`), as far as the person asking sees it.
		bool HasFold(const FModelClass* Model)
		{
			const Core::FField* const Fold = Model->FieldNamed(FindPermanentName("fold"));
			return Fold && Fold->Type == ST_F_BOOL && IsVisibleToUser(Model, *Fold);
		}

		// The groups whose key is as `Holds` says, in the order they have.
		template <class F>
		void AddWhere(FJson& Ordered, const FJson& Groups, const F& Holds)
		{
			for (const FJson& Group : Groups)
			{
				if (Holds(Group[0]))
				{
					Ordered.push_back(Group);
				}
			}
		}

		// A column without records: its key, the count of none, and no other totals.
		FJson EmptyGroup(FRequest& ClientRequest, FModelClass* Columns, st_id Id, size_t Totals)
		{
			FJson Empty = FJson::array({FJson::array({Id, ClientRequest.DisplayName(Columns, Id)}), 0});
			Empty.insert(Empty.end(), Totals - 1, FJson(nullptr));
			return Empty;
		}

		// Groups as a board's columns: the empty ones the field's group_expand method names join, all in
		// its order, after the one of records without a value. "folded" says which start closed (Odoo's `fold`).
		void AddEmptyGroups(FRequest& ClientRequest, FModelClass* Model, const std::string& Key, const FDomain& Domain, size_t Totals, FJson& Groups, FJson& Out)
		{
			const FField* const Field = Model->FieldNamed(FindPermanentName(Key));
			Out["folded"] = FJson::array();
			if (!Field || Field->Type != ST_F_MANY2ONE)
			{
				return; // a choice's columns are known to the client; a date's are those that have records
			}
			const FRecordset Columns = ColumnsOf(ClientRequest, Model, *Field, Domain, Groups);
			FJson Ordered = FJson::array();
			AddWhere(Ordered, Groups, [](const FJson& At)
			{ return !At.is_array(); });
			const bool bFolds = HasFold(Field->LinkedModel);
			std::set<st_id> Placed;
			for (uint32_t Index = 0; Index < Columns.Num(); ++Index)
			{
				const st_id Id = Columns.Id(Index);
				Placed.insert(Id);
				const size_t Before = Ordered.size();
				AddWhere(Ordered, Groups, [Id](const FJson& At)
				{ return At.is_array() && At[0] == Id; });
				if (Ordered.size() == Before)
				{
					Ordered.push_back(EmptyGroup(ClientRequest, Field->LinkedModel, Id, Totals));
				}
				if (bFolds && Columns[Index].Get("fold").AsBool())
				{
					Out["folded"].push_back(Id);
				}
			}
			AddWhere(Ordered, Groups, [&](const FJson& At)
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
			const uint32_t Limit = static_cast<uint32_t>(NumberUnder(In, "limit", 1000000000, "\"limit\" is a whole number; 0 means no limit").value_or(0));
			FDomain& Domain = DomainUnder(ClientRequest, Model, In, Limit);
			if (const std::optional<int64_t> Offset = NumberUnder(In, "offset", 4000000000, "\"offset\" is a whole number: how many groups to skip"))
			{
				Domain.Offset(static_cast<uint32_t>(*Offset));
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
			std::vector<FModelClass*> Linked(KeyTexts.size(), nullptr); // the model each key leads to, if it is a link
			for (size_t Column = 0; Column < KeyTexts.size(); ++Column)
			{
				const int Index = Model->Find(FindPermanentName(KeyTexts[Column].substr(0, KeyTexts[Column].find(':'))));
				Linked[Column] = Index >= 0 ? Model->Fields[static_cast<size_t>(Index)].LinkedModel : nullptr;
				std::vector<st_id> Ids;
				for (uint32_t Row = 0; Linked[Column] && Row < Rows; ++Row)
				{
					if (Cells[Row * Width + Column].type == ST_REF)
					{
						Ids.push_back(Cells[Row * Width + Column].u.i);
					}
				}
				if (!Ids.empty())
				{
					ClientRequest.KnowNames(Linked[Column], Ids); // speed: one question for all the names, not one for each group
				}
			}
			for (uint32_t Row = 0; Row < Rows; ++Row)
			{
				FJson Line = FJson::array();
				for (size_t Column = 0; Column < Width; ++Column)
				{
					const st_value& Cell = Cells[Row * Width + Column];
					// untested (without "Column < KeyTexts.size()"; < as <=): no total is a link
					if (Cell.type == ST_REF && Column < KeyTexts.size())
					{ // a link: the record's id and its name, as a list shows it
						FModelClass* Others = Linked[Column];
						Line.push_back(FJson::array({Cell.u.i, Others ? ClientRequest.DisplayName(Others, Cell.u.i) : std::string()}));
						continue;
					}
					Line.push_back(ValueToJson(Cell));
				}
				Groups.push_back(std::move(Line));
			}
			return Groups;
		}

		// The sets of "grouping_sets", each as bits of the groupings of "groupby" it names (the first the lowest).
		std::vector<uint64_t> SetsWanted(const FJson& In, const std::vector<std::string>& KeyTexts)
		{
			const char* Shape = "\"grouping_sets\" is a list of 1 to 64 lists, each of what \"groupby\" names, like [[], [\"state\"], [\"state\", \"user_id\"]], "
								"with neither \"order\", \"offset\" nor \"expand\"";
			// Whatever is not a list is refused below, as a set that is not one.
			if (In["grouping_sets"].empty() || In["grouping_sets"].size() > 64 || In.contains("order") || In.contains("offset") || In.contains("expand"))
			{
				RefuseRequest(400, Shape);
			}
			std::vector<uint64_t> Sets;
			for (const FJson& Set : In["grouping_sets"])
			{
				uint64_t Bits = 0;
				for (const FJson& Item : Set.is_array() ? Set : FJson::array({nullptr}))
				{
					const auto Found = Item.is_string() ? std::find(KeyTexts.begin(), KeyTexts.end(), Item.get<std::string>()) : KeyTexts.end();
					if (Found == KeyTexts.end())
					{
						RefuseRequest(400, Shape);
					}
					Bits |= uint64_t{1} << (Found - KeyTexts.begin());
				}
				Sets.push_back(Bits);
			}
			return Sets;
		}

		// Odoo's formatted_read_grouping_sets: the groups of every set, read in one pass. {"sets": [the lines of each set:
		// its own groupings, then the totals], "more": whether "limit" cut them}.
		FJson GroupingSets(FRequest& ClientRequest, FModelClass* Model, const FJson& In, const std::vector<std::string>& KeyTexts, const std::vector<st_name>& Keys,
		                   const std::vector<st_name>& Totals)
		{
			const std::vector<uint64_t> Sets = SetsWanted(In, KeyTexts);
			const uint32_t Limit = static_cast<uint32_t>(NumberUnder(In, "limit", 1000000, "\"limit\" is a whole number of lines in all; 0 means no limit").value_or(0));
			const st_domain Raw = DomainUnder(ClientRequest, Model, In, Limit ? Limit + 1 : 0).Raw();
			const st_value* Cells = nullptr;
			uint32_t Rows = 0;
			if (!Core::ReadGroupingSets(ClientRequest.Env()->Raw(), ClientRequest.All(Model).Raw(), &Raw, Keys.data(), static_cast<uint32_t>(Keys.size()), Totals.data(),
			                            static_cast<uint32_t>(Totals.size()), Sets, &Cells, &Rows))
			{
				ClientRequest.ThrowPendingError();
			}
			std::vector<std::string> Columns{""}; // the set's place stands first, and leads to no model
			Columns.insert(Columns.end(), KeyTexts.begin(), KeyTexts.end());
			const bool bMore = Limit && Rows > Limit;
			FJson Lines = GroupLines(ClientRequest, Model, Columns, Cells, bMore ? Limit : Rows, Columns.size() + Totals.size());
			FJson Out = {{"sets", FJson::array()}, {"more", bMore}};
			for (size_t Place = 0; Place < Sets.size(); ++Place)
			{
				Out["sets"].push_back(FJson::array());
			}
			for (FJson& Line : Lines)
			{
				const uint64_t Bits = Sets[Line[0].get<size_t>()];
				FJson Own = FJson::array();
				for (size_t Column = 1; Column < Line.size(); ++Column)
				{
					if (Column > KeyTexts.size() || (Bits >> (Column - 1) & 1))
					{
						Own.push_back(std::move(Line[Column]));
					}
				}
				Out["sets"][Line[0].get<size_t>()].push_back(std::move(Own));
			}
			return Out;
		}

	} // namespace

	FJson DoReadGroup(FRequest& ClientRequest, FModelClass* Model, const FJson& In)
	{
		RefuseUnknownKeys(In, {"domain", "groupby", "aggregates", "limit", "offset", "expand", "order", "grouping_sets"}, "read_group");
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
		if (In.contains("grouping_sets"))
		{
			return GroupingSets(ClientRequest, Model, In, KeyTexts, Keys, Totals);
		}
		FDomain& Domain = GroupsWanted(ClientRequest, Model, In, KeyTexts, TotalTexts);
		const st_domain Raw = Domain.Raw();
		const st_value* Cells = nullptr;
		uint32_t Rows = 0;
		if (!GApi->read_group(ClientRequest.Env()->Raw(), ClientRequest.All(Model).Raw(), &Raw, Keys.data(), static_cast<uint32_t>(Keys.size()), Totals.data(), static_cast<uint32_t>(Totals.size()), &Cells, &Rows))
		{
			ClientRequest.ThrowPendingError();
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
		Out["groups"] = std::move(Groups);
		return Out;
	}

} // namespace Strata::Server
