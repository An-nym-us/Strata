// Records as a file (Exchange.h): the fields that were asked for, also through links, a line for each record of a list.
#include "access/Access.h"
#include "basics/Crypto.h"
#include "exchange/Columns.h"
#include "exchange/RequestParts.h"

#include <Strata/BaseModels.h>

#include <algorithm>
#include <unordered_map>

#define LOCTEXT_NAMESPACE "Exchange"

namespace Strata::Server::Exchange
{
	using namespace Strata::Core;

	namespace
	{
		using EKind = Sheets::FCell::EKind;

		// The external id of a record ("base.main_partner"); empty when it has none.
		std::string ExternalId(const FRecordset& Record)
		{
			const FRecordset Rows = Base::Search(Record.Env().Sudo()["ir.model.data"], FDomain{{"model", ST_EQ, Record.Model()}, {"res_id", ST_EQ, static_cast<int64_t>(Record.Id())}}.OrderBy("id").Limit(1));
			return Rows.IsEmpty() ? std::string() : std::string(Rows.Get("module").AsStr()) + "." + std::string(Rows.Get("name").AsStr());
		}

		// Makes the lines of records for the columns that were asked for.
		class FExport
		{
		public:
			explicit FExport(Core::FEnv* InEnv)
				: Env(InEnv), Clock(ClockOf(InEnv))
			{
			}

			// Adds the lines of these records to `Rows`, telling `Progress` (when there is one) how many records are behind.
			void AddLines(const FRecordset& Records, const FModelClass* Model, const std::vector<FColumn>& Columns, std::vector<Sheets::FRow>& Rows, const FProgress& Progress) const
			{
				if (!Records.IsEmpty()) // untested: only faster
				{
					LoadTogether(Records, Model, Columns); // untested: only faster
				}
				// Counted before anything is made: lists in lists can make millions of lines, and a refusal is to cost no more than
				// the records it reads.
				FCounted Counted;
				const size_t Most = Sheets::MostWritten / std::max<size_t>(1, Columns.size()) + 1;
				size_t Total = Rows.size();
				for (uint32_t Index = 0; Index < Records.Num(); ++Index)
				{
					Total += CountLines(Records[Index], Model, Columns, std::string(), Most, Counted);
					RequireFewLines(Total, Columns.size());
				}
				// speed: every row and then the whole file are in memory at once (200,000 records: 5 s, 240 MB); a file written as it is read would need neither.
				for (uint32_t Index = 0; Index < Records.Num(); ++Index)
				{
					for (Sheets::FRow& Line : Lines(Records[Index], Model, Columns, Columns.size()))
					{
						Rows.push_back(std::move(Line));
					}
					if (Progress)
					{
						Progress(Index + 1, Records.Num());
					}
				}
			}

		private:
			Core::FEnv* const Env;
			const std::chrono::time_zone* const Clock;
			// Lines already counted, by the way to a record and its id ("stop_ids/trip_id/7"): the same records come back in lists in lists.
			using FCounted = std::unordered_map<std::string, size_t>;

			// How many lines Lines() makes of a record, the same way, without making them; counting stops past `Most`.
			size_t CountLines(const FRecordset& Record, const FModelClass* Model, const std::vector<FColumn>& Columns, const std::string& Way, size_t Most, FCounted& Counted) const
			{
				const std::string Key = Way + std::to_string(Record.Id());
				if (const auto Found = Counted.find(Key); Found != Counted.end())
				{
					return Found->second;
				}
				size_t Count = 1;
				for (const auto& [Name, Rest] : ColumnsThroughLinks(Columns))
				{
					const FRecordset Linked = Record.Related(Name);
					size_t Theirs = 0;
					for (uint32_t Index = 0; Index < Linked.Num() && Theirs <= Most; ++Index)
					{
						try
						{
							RequireReadable(Env, CacheOf(Linked[Index].Raw().cache), Linked[Index].Raw());
							Theirs += CountLines(Linked[Index], FieldOf(Env, Model, Name).LinkedModel, Rest, Way + Name + "/", Most, Counted);
						}
						catch (const FAccessError&)
						{ // a record the person may not open makes no line, as in Lines()
						}
					}
					Count = std::max(Count, Theirs);
				}
				Counted.emplace(Key, Count);
				return Count;
			}

			// Lists in lists make lines without end: it is stopped while they are made.
			static void RequireFewLines(size_t Lines, size_t Width)
			{
				if (Lines * Width > Sheets::MostWritten) // untested (> as >=): one value more or less
				{
					throw FError(FLocText::Format(LOCTEXT("TooMuch", "This would be more than {0} values. Choose fewer records or fewer fields."), static_cast<int64_t>(Sheets::MostWritten)));
				}
			}

			// One value of a record as a cell.
			Sheets::FCell Cell(const FRecordset& Record, const FModelClass* Model, const FField& Field) const
			{
				const std::string Name = NameToText(Field.Name);
				const FValue Value = Record.Get(Name);
				if (Value.IsNull())
				{
					return {};
				}
				switch (Field.Type)
				{
					case ST_F_BOOL:
						return {Value.AsBool() ? "1" : "0", EKind::Logical};
					case ST_F_INT:
						return {std::to_string(Value.AsInt()), EKind::Number};
					case ST_F_FLOAT:
					case ST_F_MONETARY:
						return {Sheets::NumberText(Value.AsFloat()), EKind::Number};
					case ST_F_DATE:
						return {Value.AsDate().ToString(), EKind::Date};
					case ST_F_DATETIME:
					{
						FDatetimeValue At = Value.AsDatetime();
						if (Clock)
						{
							At.Micros = Clock->to_local(std::chrono::sys_time<std::chrono::microseconds>(std::chrono::microseconds(At.Micros))).time_since_epoch().count();
						}
						return {At.ToString(), EKind::Moment};
					}
					case ST_F_SELECTION:
						for (const auto& [Choice, Shown] : Field.Selection)
						{
							if (Value.AsStr() == Choice)
							{
								return {DeclaredText(Model, "selection." + Name + "." + Choice, Shown), EKind::Text};
							}
						}
						return {std::string(Value.AsStr()), EKind::Text};
					case ST_F_REFERENCE:
					case ST_F_MANY2ONE: // the name of a linked record is shown whoever may open it, as on the screens
						return {std::string(Base::DisplayName(Record.Sudo().Related(Name))), EKind::Text};
					case ST_F_ONE2MANY:
					case ST_F_MANY2MANY:
					{
						std::string Out;
						const FRecordset Linked = Record.Related(Name);
						for (uint32_t Index = 0; Index < Linked.Num(); ++Index)
						{
							Out += (Out.empty() ? "" : ",") + std::string(Base::DisplayName(Linked[Index]));
						}
						return {std::move(Out), EKind::Text};
					}
					default:
						return {std::string(Value.AsStr()), EKind::Text};
				}
			}

			// The columns that go on through a link, by the link, in the order they come.
			static std::vector<std::pair<std::string, std::vector<FColumn>>> ColumnsThroughLinks(const std::vector<FColumn>& Columns)
			{
				std::vector<std::pair<std::string, std::vector<FColumn>>> Out;
				for (const FColumn& Column : Columns)
				{
					if (Column.Path.size() > 1)
					{
						const auto Found = std::find_if(Out.begin(), Out.end(), [&](const auto& One)
						{ return One.first == Column.Path[0]; }); // untested: a link walked twice gives the same cells
						(Found == Out.end() ? Out.emplace_back(Column.Path[0], std::vector<FColumn>()) : *Found).second.push_back(Column.Rest());
					}
				}
				return Out;
			}

			// Notes the records at the end of every path at once, so that they are loaded together and
			// not one by one as the lines are made. Without it a file is the same and takes longer.
			void LoadTogether(const FRecordset& Records, const FModelClass* Model, const std::vector<FColumn>& Columns) const
			{
				for (const FColumn& Column : Columns)
				{
					// untested: only faster
					if (Column.Path.size() == 1 && !IsId(Column.Path[0]) && FieldOf(Env, Model, Column.Path[0]).Type == ST_F_MANY2ONE)
					{
						Records.Sudo().Related(Column.Path[0]); // untested: only faster
					}
				}
				for (const auto& [Name, Rest] : ColumnsThroughLinks(Columns))
				{
					const FRecordset Linked = Records.Related(Name);
					if (!Linked.IsEmpty()) // untested: only faster
					{
						try
						{
							LoadTogether(Linked, FieldOf(Env, Model, Name).LinkedModel, Rest); // untested: only faster
						}
						catch (const FAccessError&)
						{ // some of them are out of reach: Lines finds out which
						}
					}
				}
			}

			// The lines of one record: the first holds its own values, and every list gives a line for each
			// record in it, beside the others' (as Odoo lays them out).
			std::vector<Sheets::FRow> Lines(const FRecordset& Record, const FModelClass* Model, const std::vector<FColumn>& Columns, size_t Width) const
			{
				RequireReadable(Env, CacheOf(Record.Raw().cache), Record.Raw()); // whatever loaded it: a name shown under sudo may have
				std::vector<Sheets::FRow> Out(1, Sheets::FRow(Width));
				for (const FColumn& Column : Columns)
				{
					if (Column.Path[0] == ".id")
					{
						Out[0][Column.At] = {std::to_string(Record.Id()), EKind::Number};
					}
					else if (Column.Path[0] == "id")
					{
						Out[0][Column.At] = {ExternalId(Record), EKind::Text};
					}
					else if (Column.Path.size() == 1)
					{
						Out[0][Column.At] = Cell(Record, Model, FieldOf(Env, Model, Column.Path[0]));
					}
				}
				for (const auto& [Name, Rest] : ColumnsThroughLinks(Columns))
				{
					const FRecordset Linked = Record.Related(Name);
					size_t Row = 0;
					for (uint32_t Index = 0; Index < Linked.Num(); ++Index)
					{
						std::vector<Sheets::FRow> Theirs;
						try
						{
							Theirs = Lines(Linked[Index], FieldOf(Env, Model, Name).LinkedModel, Rest, Width);
						}
						catch (const FAccessError&)
						{ // a record the person may not open: its cells stay empty
						}
						Out.resize(std::max(Out.size(), Row + Theirs.size()), Sheets::FRow(Width));
						for (Sheets::FRow& Line : Theirs)
						{
							for (const FColumn& Column : Rest)
							{
								Out[Row][Column.At] = std::move(Line[Column.At]);
							}
							++Row;
						}
					}
				}
				return Out;
			}
		};

		// Walks a path before anything is read: every field on it is there for the person and leads on.
		// Gives what heads its column: the fields' labels.
		std::string HeadOf(Core::FEnv* Env, const FModelClass* Model, const std::vector<std::string>& Path)
		{
			std::string Out;
			for (size_t At = 0; At < Path.size(); ++At)
			{
				Out += Out.empty() ? "" : "/";
				if (IsId(Path[At]))
				{
					return Out + (Path[At] == "id" ? LOCTEXT("ExternalId", "External ID") : LOCTEXT("RecordId", "ID")).ToString();
				}
				const FField& Field = FieldOf(Env, Model, Path[At]);
				Out += DeclaredText(Model, "field." + Path[At], Field.Label);
				if (At + 1 == Path.size() && Field.Type == ST_F_BINARY)
				{
					throw NoFiles(Field);
				}
				if (At + 1 < Path.size())
				{
					if (!Field.LinkedModel)
					{
						RefuseImport("'" + Path[At] + "' does not lead to other records, so nothing can follow it in a path");
					}
					RequireRight(Env, Field.LinkedModel, ST_PERM_READ);
					Model = Field.LinkedModel;
				}
			}
			return Out;
		}
	} // namespace

	FExportedFile ExportFile(Core::FEnv* Env, FModelClass* Model, const FRecordset& Records, const FJson& In, const FProgress& Progress)
	{
		if (!HasGroup(Env, "base.group_allow_export"))
		{
			throw FAccessError(LOCTEXT("MayNotExport", "You may not export records. Ask your administrator for the role 'Access to export feature'."));
		}
		const FJson& Fields = ListOf(In, "fields", "a list of fields, like [\"name\", \"partner_id/city\"]");
		const std::string Format = OneOf(In, "format", {"xlsx", "csv"});
		const bool bCompatible = FlagOf(In, "compatible");
		std::vector<FColumn> Columns;
		std::vector<Sheets::FRow> Rows(1);
		for (const FJson& Field : Fields)
		{
			if (!Field.is_string())
			{
				RefuseImport("\"fields\" is a list of fields, like [\"name\", \"partner_id/city\"]");
			}
			const std::string Path = Field.get<std::string>();
			Columns.push_back(FColumn{StepsOfPath(Path), Columns.size()});
			const std::string Head = HeadOf(Env, Model, Columns.back().Path);
			Rows[0].push_back({bCompatible ? Path : Head, EKind::Text});
		}
		if (Columns.empty())
		{
			throw FError(LOCTEXT("ChooseFields", "Choose at least one field to export"));
		}
		FExport(Env).AddLines(Records, Model, Columns, Rows, Progress);
		const std::string Name = DeclaredText(Model, "model", Model->Description);
		return FExportedFile{Name + "." + Format, FileBytes(Name, Rows, Format), static_cast<int64_t>(Rows.size()) - 1};
	}

	FJson Export(Core::FEnv* Env, FModelClass* Model, const FRecordset& Records, const FJson& In)
	{
		const FExportedFile Made = ExportFile(Env, Model, Records, In);
		return FJson{{"name", Made.Name}, {"data", Crypto::ToBase64(Made.Bytes, Crypto::EBase64::Standard)}, {"rows", Made.Rows}};
	}

} // namespace Strata::Server::Exchange

#undef LOCTEXT_NAMESPACE
