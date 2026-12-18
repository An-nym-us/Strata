// Rows and links held back (PostgresHeldRows.h): how they are put together, changed while they wait, and sent.

#include "storage/PostgresHeldRows.h"

#include <algorithm>

namespace Strata::Core
{

	void FHeldRows::EndBatch(bool bKeep)
	{
		if (BatchDepth == 0)
		{
			return; // a rollback ended it
		}
		--BatchDepth;
		if (BatchDepth == 0)
		{
			if (bKeep)
			{
				Send();
			}
			else
			{
				Forget();
			}
		}
	}

	void FHeldRows::AddRow(const std::string& Table, st_id Id, const FRow& Row, const std::vector<std::string>& Links)
	{
		const size_t At = GroupFor(Table, Row, Links);
		std::vector<FVal> Line;
		Line.reserve(Row.size() + 1);
		Line.push_back(FVal::OfInt(Id));
		for (const auto& [Key, Value] : Row)
		{
			Line.push_back(Value);
		}
		Places[Table][Id] = {At, Groups[At].Rows.size()};
		Groups[At].Rows.push_back(std::move(Line));
		if (Groups[At].Rows.size() >= MostHeld) // untested: how much memory is used meanwhile, and nothing else
		{
			Send();
		}
	}

	// A row joins those of its table, unless something it links to is held after those:
	// orders and their lines made in turn go out as two groups, not as thousands.
	size_t FHeldRows::GroupFor(const std::string& Table, const FRow& Row, const std::vector<std::string>& Links)
	{
		std::string Shape;
		for (const auto& [Key, Value] : Row)
		{
			Shape += Key;
			Shape += ',';
		}
		for (size_t Back = Groups.size(); Back-- > 0;) // untested: only more groups, so slower
		{
			if (Groups[Back].Table == Table && Groups[Back].Shape == Shape) // untested (never so): only more groups, so slower
			{
				return Back; // untested: only more groups, so slower
			}
			if (std::find(Links.begin(), Links.end(), Groups[Back].Table) != Links.end()) // untested (always so): only more groups, so slower
			{
				break;
			}
		}
		FRowGroup Group;
		Group.Table = Table;
		Group.Shape = std::move(Shape);
		for (const auto& [Key, Value] : Row)
		{
			Group.Columns.push_back(Key);
		}
		Groups.push_back(std::move(Group));
		return Groups.size() - 1;
	}

	bool FHeldRows::ChangeRow(const std::string& Table, st_id Id, const std::vector<std::string>& Columns, const std::vector<FVal>& Values)
	{
		const std::unordered_map<st_id, FPlace>& Rows = Places[Table];
		const auto At = Rows.find(Id);
		if (At == Rows.end()) // untested (always so): the rows are then sent and changed in the database, which is only slower
		{
			return false;
		}
		FRowGroup& Group = Groups[At->second.Group];
		std::vector<size_t> Positions; // beside Columns; the id is the row's first value
		for (const std::string& Column : Columns)
		{
			const auto Found = std::find(Group.Columns.begin(), Group.Columns.end(), Column);
			if (Found == Group.Columns.end()) // untested: a held row carries every stored column of its model
			{
				return false; // untested: a held row carries every stored column of its model
			}
			Positions.push_back(static_cast<size_t>(Found - Group.Columns.begin()) + 1);
		}
		for (const FVal& Value : Values)
		{
			if (IsLinkedLater(Value, At->second.Group)) // untested (always so): the rows are then sent and changed in the database, which is only slower
			{
				return false;
			}
		}
		for (size_t Index = 0; Index < Positions.size(); ++Index)
		{
			Group.Rows[At->second.Row][Positions[Index]] = Values[Index];
		}
		return true;
	}

	// Is the value a link to a row that goes out after those of this group? Both have to be there first.
	bool FHeldRows::IsLinkedLater(const FVal& Value, size_t Group) const
	{
		for (const auto& [OtherTable, Others] : Places)
		{
			const auto Linked = Value.Type == ST_REF ? Others.find(Value.IntValue) : Others.end();
			const size_t LinkedGroup = Linked == Others.end() ? 0 : Linked->second.Group;
			if (LinkedGroup > Group) // untested (always so; > as >=): the rows are then sent and changed in the database, which is only slower
			{
				return true;
			}
		}
		return false;
	}

	void FHeldRows::AddLinks(const FRelSpec& RelationTable, st_id FirstId, const std::vector<st_id>& SecondIds)
	{
		auto Group = std::find_if(LinkGroups.begin(), LinkGroups.end(), [&](const FLinkGroup& One)
		{ return One.RelationTable.Table == RelationTable.Table && One.RelationTable.HolderColumn == RelationTable.HolderColumn; }); // untested (never so): only more groups, so slower
		if (Group == LinkGroups.end())                                                                                               // untested (always so): only more groups, so slower
		{
			Group = LinkGroups.insert(Group, FLinkGroup{RelationTable, {}, {}});
		}
		Group->FirstIds.insert(Group->FirstIds.end(), SecondIds.size(), FirstId);
		Group->SecondIds.insert(Group->SecondIds.end(), SecondIds.begin(), SecondIds.end());
	}

	void FHeldRows::SendAll()
	{
		const std::vector<FRowGroup> Work = std::move(Groups);
		const std::vector<FLinkGroup> Links = std::move(LinkGroups);
		Forget();
		for (const FRowGroup& Group : Work)
		{
			if (Group.Rows.size() < CopyFrom || !CopyRows(Group)) // untested: the two ways put in the same rows, at different speeds
			{
				InsertRows(Group);
			}
		}
		for (const FLinkGroup& Group : Links)
		{
			InsertLinks(Group);
		}
	}

	// The columns of a held group, the id first, as a statement names them.
	FSql FHeldRows::NamesOf(const FRowGroup& Group) const
	{
		FSql Names = "id";
		for (const std::string& Column : Group.Columns)
		{
			Names += "," + Connection.QuotedName(Column);
		}
		return Names;
	}

	// A few rows: one statement that stays prepared. Each column travels as one array, so the
	// statement is the same whatever the number of rows.
	void FHeldRows::InsertRows(const FRowGroup& Group)
	{
		const size_t Width = Group.Columns.size() + 1;
		FSql Select = "v.c0::bigint", Aliases = "c0", Arrays = "$1::text[]";
		for (size_t Column = 1; Column < Width; ++Column)
		{
			const FSql Alias = "c" + FSql::Number(static_cast<int64_t>(Column));
			Select += ", v." + Alias + Types.CastTo(Group.Table, Group.Columns[Column - 1]);
			Aliases += ", " + Alias;
			Arrays += ", " + FSql::Parameter(Column + 1) + "::text[]";
		}
		FParams Params;
		for (size_t Column = 0; Column < Width; ++Column)
		{
			Params.AddColumn(Group.Rows, 0, Group.Rows.size(), Column);
		}
		Connection.RunPrepared("INSERT INTO " + Connection.QuotedName(Group.Table) + " (" + NamesOf(Group) + ") SELECT " + Select + " FROM unnest(" + Arrays + ") AS v(" + Aliases + ")", Params, "inserting records");
	}

	// Many rows: PostgreSQL's fast road for loading a table, COPY in binary form. Measured with
	// 300,000 tasks, ten indexes on the table: 12 s, against 16.5 s for COPY in text form.
	// False: a column or a value has no binary form here, and nothing was sent.
	bool FHeldRows::CopyRows(const FRowGroup& Group)
	{
		std::vector<Wire::EForm> Forms{Wire::EForm::Int8};
		for (const std::string& Column : Group.Columns)
		{
			Forms.push_back(Wire::FormOf(Types.TypeOf(Group.Table, Column)));
		}
		// What COPY expects around the rows: a signature, two empty words; at the end a row of -1 columns.
		std::string Data("PGCOPY\n\377\r\n\0\0\0\0\0\0\0\0\0", 19);
		for (const std::vector<FVal>& Row : Group.Rows)
		{
			Wire::Put(Data, static_cast<int16_t>(Row.size()));
			for (size_t Column = 0; Column < Row.size(); ++Column)
			{
				if (!Wire::PutValue(Data, Forms[Column], Row[Column])) // untested (always so): the other way is taken, with the same rows
				{
					return false;
				}
			}
		}
		Wire::Put(Data, int16_t(-1)); // untested: PostgreSQL takes the end of the data for the end as well
		Connection.CopyIn("COPY " + Connection.QuotedName(Group.Table) + " (" + NamesOf(Group) + ") FROM STDIN (FORMAT binary)", Data, "inserting records");
		return true;
	}

	void FHeldRows::InsertLinks(const FLinkGroup& Group)
	{
		const FRelSpec& RelationTable = Group.RelationTable;
		FParams Params;
		Params.AddIds(Group.FirstIds);
		Params.AddIds(Group.SecondIds);
		Connection.RunPrepared("INSERT INTO " + Connection.QuotedName(RelationTable.Table) + " (" + Connection.QuotedName(RelationTable.HolderColumn) + ", " + Connection.QuotedName(RelationTable.LinkedColumn) +
		                           ") SELECT * FROM unnest($1::bigint[], $2::bigint[]) ON CONFLICT DO NOTHING",
		                       Params, "adding links");
	}

} // namespace Strata::Core
