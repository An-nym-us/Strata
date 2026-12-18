// Keeping parent_path (ParentPaths.h): written when a record is made or moved, read for child_of and parent_of, and filled
// in for the records of a model that has just begun to keep it. The paths hold digits and "/" alone, so a path followed by
// "%" is a pattern that means what it says; it goes to the database as a value, never as part of the statement.
#include "models/ParentPaths.h"

#include <Strata/Sdk.h>

#include <algorithm>
#include <charconv>
#include <unordered_map>
#include <unordered_set>

namespace Strata::Core
{

	namespace
	{

		const std::string& PathColumn(const FModelClass& Model)
		{
			return Model.Fields[static_cast<size_t>(Model.ParentPathSlot)].Column;
		}
		const std::string& ParentColumn(const FModelClass& Model)
		{
			return Model.Fields[static_cast<size_t>(Model.TreeParentSlot)].Column;
		}

		// The paths the records have now, by id. A record that is not there, or has no path yet, has none here.
		std::unordered_map<st_id, std::string> PathsOf(IStore& Store, const FModelClass& Model, const std::vector<st_id>& Ids)
		{
			std::unordered_map<st_id, std::string> Paths;
			// access: the callers ask: a move only after the parent may be written, a search only where the user may read every record
			const std::vector<std::vector<FVal>> Rows = Store.Read(Model.Table, Ids, {PathColumn(Model)});
			for (size_t Index = 0; Index < Ids.size() && Index < Rows.size(); ++Index)
			{
				if (!Rows[Index].empty() && Rows[Index][0].IsText()) // untested (without): a path is empty only between a record's insert and the writing of its path, in one step
				{
					Paths.emplace(Ids[Index], Rows[Index][0].StringValue);
				}
			}
			return Paths;
		}

		std::string PathOf(IStore& Store, const FModelClass& Model, st_id Id)
		{
			const std::unordered_map<st_id, std::string> Paths = PathsOf(Store, Model, {Id});
			const auto Found = Paths.find(Id);
			// untested: every record has its path from the moment it is made, and FillParentPaths gives one to those from before
			if (Found == Paths.end())
			{
				// untested: as above
				throw FError("record " + std::to_string(Id) + " of '" + Model.NameText + "' has no place in its tree");
			}
			return Found->second;
		}

		// The records of a path, from the top: "1/5/12/" holds 1, 5 and 12.
		std::vector<st_id> IdsInPath(std::string_view Path)
		{
			std::vector<st_id> Ids;
			while (!Path.empty())
			{
				st_id Id = 0;
				const auto [End, Problem] = std::from_chars(Path.data(), Path.data() + Path.size(), Id);
				// untested: the host writes every path, of digits and "/" alone
				if (Problem != std::errc())
				{
					// untested: as above
					break;
				}
				Ids.push_back(Id);
				Path = Path.substr(std::min(Path.size(), static_cast<size_t>(End - Path.data()) + 1)); // the number and the "/" after it
			}
			return Ids;
		}

		// The records whose path starts with this one: the record it is of, and all below it.
		FStoreTerm StartingWith(const FModelClass& Model, const std::string& Path)
		{
			FStoreTerm Term;
			Term.Column = PathColumn(Model);
			Term.OperatorCode = ST_EQ_LIKE;
			Term.Value = FVal::OfStr(Path + "%");
			return Term;
		}

		FStoreTerm IsEmpty(const std::string& Column)
		{
			FStoreTerm Term;
			Term.Column = Column;
			Term.OperatorCode = ST_EQ;
			return Term;
		}

		void WritePaths(IStore& Store, const FModelClass& Model, const std::vector<st_id>& Ids, const std::vector<std::string>& Paths)
		{
			std::vector<std::vector<FVal>> Rows;
			Rows.reserve(Paths.size());
			for (const std::string& Path : Paths)
			{
				Rows.push_back({FVal::OfStr(Path)});
			}
			Store.UpdateRows(Model.Table, {PathColumn(Model)}, Ids, Rows);
		}

	} // namespace

	std::string NewParentPath(IStore& Store, const FModelClass& Model, st_id Id, st_id Parent)
	{
		return (Parent ? PathOf(Store, Model, Parent) : std::string()) + std::to_string(Id) + "/";
	}

	std::vector<std::pair<st_id, std::string>> MoveParentPaths(IStore& Store, const FModelClass& Model, const std::vector<st_id>& Ids, st_id Parent)
	{
		const std::string Top = Parent ? PathOf(Store, Model, Parent) : std::string();
		for (const auto& [Id, Was] : PathsOf(Store, Model, Ids))
		{ // all are asked before any moves, so that a refusal leaves every path as it was
			if (Top.starts_with(Was))
			{
				throw FError("a record of '" + Model.Description + "' cannot be put below itself, nor below one of those under it");
			}
		}
		std::vector<std::pair<st_id, std::string>> Changed;
		for (const st_id Id : Ids)
		{ // one after another: a record moved earlier may stand below a later one, and its path is read as it is by then
			const std::string Was = PathOf(Store, Model, Id);
			const std::string Now = Top + std::to_string(Id) + "/";
			// untested: a shortcut: moved again where it is, every path comes out as it was
			if (Now == Was)
			{
				// untested: as above
				continue;
			}
			std::vector<st_id> Moving;
			std::vector<std::vector<FVal>> Rows;
			// speed: one search a record moved, as in Odoo; many records moved together could share one
			// access: as PathsOf: the move was allowed, and the records below go with the ones moved
			Store.SearchRead(Model.Table, {StartingWith(Model, Was)}, FStorePage{}, {PathColumn(Model)}, Moving, Rows);
			std::vector<std::string> Paths;
			for (size_t Index = 0; Index < Moving.size(); ++Index)
			{
				Paths.push_back(Now + Rows[Index][0].StringValue.substr(Was.size()));
				Changed.emplace_back(Moving[Index], Paths.back());
			}
			WritePaths(Store, Model, Moving, Paths);
		}
		return Changed;
	}

	std::vector<st_id> TreeByPath(IStore& Store, const FModelClass& Model, const std::vector<st_id>& Ids, bool bBelow)
	{
		const std::unordered_map<st_id, std::string> Paths = PathsOf(Store, Model, Ids);
		if (Paths.empty()) // untested (never so): a shortcut: of no paths, the "any" of none and the walk up find nothing either
		{
			return {};
		}
		if (bBelow)
		{
			FStoreTerm AnyOf;
			AnyOf.Group = FStoreTerm::Any;
			for (const auto& [Id, Path] : Paths)
			{
				AnyOf.Parts.push_back(StartingWith(Model, Path));
			}
			// speed: one condition a record asked about; the paths that start with another one asked could be left out
			// access: TreeIds uses this only where the user may read every record of the model (no record rules)
			return Store.Search(Model.Table, {AnyOf}, FStorePage{});
		}
		std::vector<st_id> Above;
		std::unordered_set<st_id> Seen;
		for (const auto& [Id, Path] : Paths)
		{
			for (const st_id Up : IdsInPath(Path))
			{
				if (Seen.insert(Up).second) // untested (always so): an id twice in the list finds what once does; it is kept short
				{
					Above.push_back(Up);
				}
			}
		}
		return Above;
	}

	void FillParentPaths(IStore& Store, const FModelClass& Model)
	{
		// access: none, the tables are being made, before any request
		if (Store.Count(Model.Table, {IsEmpty(PathColumn(Model))}, 1) == 0) // untested (never so): a shortcut: filled again, every path comes out as it was
		{
			return;
		}
		// From the top down, a level at a time: the records under no other, then those under them, and so on.
		// access: none, as above
		std::vector<st_id> Level = Store.Search(Model.Table, {IsEmpty(ParentColumn(Model))}, FStorePage{});
		std::unordered_map<st_id, std::string> Paths;
		for (const st_id Id : Level)
		{
			Paths.emplace(Id, std::to_string(Id) + "/");
		}
		while (!Level.empty())
		{
			std::vector<std::string> Written;
			for (const st_id Id : Level)
			{
				Written.push_back(Paths.at(Id));
			}
			WritePaths(Store, Model, Level, Written);
			std::unordered_map<st_id, std::string> Next;
			std::vector<st_id> NextLevel;
			// access: none, as above
			for (const auto& [Above, Below] : Store.Children(Model.Table, ParentColumn(Model), Level))
			{
				if (Next.emplace(Below, Paths.at(Above) + std::to_string(Below) + "/").second)
				{
					NextLevel.push_back(Below);
				}
			}
			Paths = std::move(Next);
			Level = std::move(NextLevel);
		}
		// review: records that stand in a circle of parents are reached from no top; each is put at the top of a tree of its
		// own, so that the next start does not do this again. child_of then finds only the record itself below them
		// access: none, as above
		std::vector<st_id> Left = Store.Search(Model.Table, {IsEmpty(PathColumn(Model))}, FStorePage{});
		std::vector<std::string> Own;
		for (const st_id Id : Left)
		{
			Own.push_back(std::to_string(Id) + "/");
		}
		WritePaths(Store, Model, Left, Own);
	}

} // namespace Strata::Core
