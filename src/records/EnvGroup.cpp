// Totals over groups of records (read_group): what to group by and what to add up, from an app's words to what storage is asked.
#include "access/Access.h"
#include "records/EnvParts.h"

#include <algorithm>
#include <map>
#include <set>

namespace Strata::Core
{

	namespace
	{

		// Whether records are grouped by the links of this field: a list of them, kept in a table.
		bool GroupsByLinks(const FField& Field)
		{
			return Field.Type == ST_F_MANY2MANY && !Field.Computed();
		}

		// Grouping by a list of links: by each record linked to. Those the user is not shown count
		// as no link, so that a group never tells of one.
		FStoreGroup ByLinks(FEnv* Env, const FModelClass* Model, const FField& Field, const std::vector<FStoreTerm>& Terms)
		{
			RequireShown(Env, Model, Field);
			FStoreGroup Group;
			const FField& Kept = KeptField(Model, Field, Group.Through);
			Group.Ftype = ST_F_MANY2ONE;
			Group.RelationTable = FRelSpec{Kept.RelationTableName, Kept.RelationColumn1, Kept.RelationColumn2};
			if (RulesMayHideRecords(Env, Field.LinkedModel)) // untested (always so): of a model without rules, and without archived records, everything is shown: asked for nothing
			{
				std::vector<st_id> Linked;
				for (const std::vector<FVal>& One : Env->Store().Group(Model->Table, Terms, {Group}, {}, {})) // access: Terms hold the record rules
				{
					if (!One[0].IsNull())
					{
						Linked.push_back(One[0].IntValue);
					}
				}
				Group.Only = ShownOf(Env, Field.LinkedModel, std::move(Linked));
			}
			return Group;
		}

		// The field a read_group names, for `Spec` ("amount:sum"): one the user is shown and the database has, with the model
		// or on the record it delegates to (the links there go to `Through`).
		const FField& FieldToGroupOrTotal(FEnv* Env, const FModelClass* Model, const std::string& Name, const std::string& Spec, FStorePath& Through)
		{
			const int Index = Model->Find(FindPermanentName(Name));
			if (Index < 0)
			{
				throw FError(NoSuchField(Model, Name));
			}
			const FField& Field = Model->Fields[static_cast<size_t>(Index)];
			RequireShown(Env, Model, Field);
			const FField& Kept = KeptField(Model, Field, Through);
			if (!Kept.Stored())
			{
				throw FError("'" + Spec + "': totals and groups work on fields stored with the record itself");
			}
			return Kept;
		}

		// What a read_group groups by: "state", "date:month", "tag_ids".
		FStoreGroup GroupBySpec(FEnv* Env, const FModelClass* Model, const std::string& Spec, const std::vector<FStoreTerm>& Terms)
		{
			const size_t Colon = Spec.find(':');
			// untested (>= as >): the first field of every model is its id, which is no list of links
			if (const int Links = Model->Find(FindPermanentName(Spec)); Links >= 0 && GroupsByLinks(Model->Fields[static_cast<size_t>(Links)]))
			{
				return ByLinks(Env, Model, Model->Fields[static_cast<size_t>(Links)], Terms);
			}
			FStoreGroup Group;
			const FField& Field = FieldToGroupOrTotal(Env, Model, Spec.substr(0, Colon), Spec, Group.Through);
			Group.Column = Field.Column;
			Group.Ftype = Field.Type;
			if (Group.Through.empty())
			{ // a link to a record on its way out is no link: its group would tell that the record is still there
				Group.NoneWhere = LinksToOneOnItsWayOut(Env, Field);
			}
			if (Colon != std::string::npos)
			{
				Group.Granularity = Spec.substr(Colon + 1);
				static const std::set<std::string> Known{"day", "week", "month", "quarter", "year"};
				const bool bHour = Field.Type == ST_F_DATETIME && Group.Granularity == "hour";
				if ((Field.Type != ST_F_DATE && Field.Type != ST_F_DATETIME) || (!Known.count(Group.Granularity) && !bHour))
				{
					throw FError("'" + Spec + "': a date can be grouped by day, week, month, quarter or year, a moment by hour as well; other fields take nothing after their name");
				}
				Group.Zone = Field.Type == ST_F_DATETIME ? ZoneOf(Env) : std::string();
			}
			return Group;
		}

		// What a read_group adds up: "__count", "amount:sum".
		FStoreAggregate TotalBySpec(FEnv* Env, const FModelClass* Model, const std::string& Spec)
		{
			FStoreAggregate Total;
			if (Spec == "__count")
			{
				return Total;
			}
			const size_t Colon = Spec.find(':');
			static const std::map<std::string, EAggregate> Known{{"sum", EAggregate::Sum}, {"avg", EAggregate::Average}, {"min", EAggregate::Least}, {"max", EAggregate::Most}, {"count", EAggregate::Filled}, {"count_distinct", EAggregate::Different}};
			const auto Which = Known.find(Colon == std::string::npos ? std::string() : Spec.substr(Colon + 1));
			if (Which == Known.end())
			{
				throw FError("'" + Spec + "': a total is written field:sum, field:avg, field:min, field:max, field:count or field:count_distinct, or __count");
			}
			Total.TotalKind = Which->second;
			const FField& Field = FieldToGroupOrTotal(Env, Model, Spec.substr(0, Colon), Spec, Total.Through);
			const bool bNumber = Field.Type == ST_F_INT || Field.Type == ST_F_FLOAT || Field.Type == ST_F_MONETARY;
			if ((Total.TotalKind == EAggregate::Sum || Total.TotalKind == EAggregate::Average) && !bNumber)
			{
				throw FError("'" + Spec + "': only numbers can be added up or averaged");
			}
			Total.Column = Field.Column;
			Total.Ftype = Field.Type;
			return Total;
		}

		// One value of a group as apps get it; `bLink`: it is the number of a record they are grouped by.
		st_value GroupCell(FEnv* Env, const FVal& Value, bool bLink)
		{
			st_value Cell = Value.View();
			if (Cell.type == ST_STR || Cell.type == ST_BYTES)
			{
				Cell.u.s = Env->Blob(std::string_view(Cell.u.s, Cell.len))->data;
			}
			if (Cell.type == ST_INT && bLink)
			{
				Cell.type = ST_REF;
			}
			return Cell;
		}

		// The slice of the groups a read_group asks for, and their order: by what they are grouped by, or by a total.
		FStorePage GroupPage(const st_domain& Domain, const st_name* GroupBy, uint32_t GroupCount, const st_name* Aggregates, uint32_t AggregateCount)
		{
			FStorePage Page;
			Page.Limit = Domain.limit;
			Page.Offset = Domain.offset;
			for (uint32_t Index = 0; Index < Domain.norder; ++Index)
			{
				const st_name Wanted = Domain.order[Index].field;
				const auto Column = std::find(Aggregates, Aggregates + AggregateCount, Wanted) - Aggregates;
				const auto Key = std::find(GroupBy, GroupBy + GroupCount, Wanted) - GroupBy;
				if (Column == AggregateCount && Key == GroupCount)
				{
					throw FError("groups are ordered by what they are grouped by or by a total that is asked for, not by '" + NameToText(Wanted) + "'");
				}
				Page.ByResult.emplace_back(static_cast<uint32_t>(Key == GroupCount ? GroupCount + Column : Key), Domain.order[Index].desc != 0);
			}
			return Page;
		}

		int STRATA_CALL ApiReadGroup(st_env* RawEnv, st_rs ModelRs, const st_domain* Domain, const st_name* GroupBy, uint32_t GroupCount, const st_name* Aggregates,
		                             uint32_t AggregateCount, const st_value** Cells, uint32_t* RowCount)
		{
			return ReadGroupingSets(RawEnv, ModelRs, Domain, GroupBy, GroupCount, Aggregates, AggregateCount, {}, Cells, RowCount);
		}

	} // namespace

	int ReadGroupingSets(st_env* RawEnv, st_rs ModelRs, const st_domain* Domain, const st_name* GroupBy, uint32_t GroupCount, const st_name* Aggregates, uint32_t AggregateCount,
	                     const std::vector<uint64_t>& Sets, const st_value** Cells, uint32_t* RowCount)
	{
		const FEntry Env = Enter(RawEnv);
		try
		{
			FModelClass* Model = CacheOf(ModelRs.cache)->ModelClass;
			Flush(Env); // before the conditions, as for a search
			const std::vector<FStoreTerm> Terms = SearchTerms(Env, Model, *Domain);
			std::vector<FStoreGroup> By;
			std::vector<FStoreAggregate> Totals;
			for (uint32_t Index = 0; Index < GroupCount; ++Index)
			{
				By.push_back(GroupBySpec(Env, Model, NameToText(GroupBy[Index]), Terms));
			}
			for (uint32_t Index = 0; Index < AggregateCount; ++Index)
			{
				Totals.push_back(TotalBySpec(Env, Model, NameToText(Aggregates[Index])));
			}
			// access: SearchTerms added the record rules
			FStorePage Page = GroupPage(*Domain, GroupBy, GroupCount, Aggregates, AggregateCount);
			Page.Sets = Sets;
			const std::vector<std::vector<FVal>> Found = Env->Store().Group(Model->Table, Terms, By, Totals, Page);
			const size_t Before = Sets.empty() ? 0 : 1, Width = Before + By.size() + Totals.size(); // with sets, the set's place first
			auto* Out = static_cast<st_value*>(Env->Arena.Alloc(sizeof(st_value) * std::max<size_t>(1, Found.size() * Width)));
			for (size_t Row = 0; Row < Found.size(); ++Row)
			{
				for (size_t Column = 0; Column < Width; ++Column)
				{
					const bool bLink = Column - Before < By.size() && By[Column - Before].Ftype == ST_F_MANY2ONE; // the set's place wraps round to far past By
					Out[Row * Width + Column] = GroupCell(Env, Found[Row][Column], bLink);
				}
			}
			*Cells = Out;
			*RowCount = static_cast<uint32_t>(Found.size());
			return 1;
		}
		catch (const std::exception& Exception)
		{
			Env->Fail(Exception);
		}
		return 0;
	}

	void FillGroupApi(st_host_api& Api)
	{
		Api.read_group = &ApiReadGroup;
	}

} // namespace Strata::Core
