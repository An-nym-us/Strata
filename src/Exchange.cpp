// Export and import. See Exchange.h. The files themselves are read and written by Sheets.cpp.
#include "Exchange.h"

#include "Crypto.h"
#include "Sheets.h"

#include <Strata/BaseModels.h>

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>

#define LOCTEXT_NAMESPACE "Exchange"

namespace Strata::Server::Exchange
{
	using namespace Strata::Core;

	namespace
	{
		using Sheets::SameWord;
		using EKind = Sheets::FCell::EKind;

		// ---- what a request says ---------------------------------------------------------------

		[[noreturn]] void RefuseImport(const std::string& What)
		{
			throw FMalformed(What);
		}
		std::string TextOf(const FJson& In, const char* Key, const char* Otherwise)
		{
			if (!In.contains(Key) || In[Key].is_null())
			{
				return Otherwise;
			}
			if (!In[Key].is_string())
			{
				RefuseImport("\"" + std::string(Key) + "\" is text");
			}
			return In[Key].get<std::string>();
		}
		bool FlagOf(const FJson& In, const char* Key)
		{
			if (In.contains(Key) && !In[Key].is_boolean())
			{
				RefuseImport("\"" + std::string(Key) + "\" is true or false");
			}
			return In.contains(Key) && In[Key].get<bool>();
		}
		// One of a few words; the first is what nothing said means.
		std::string OneOf(const FJson& In, const char* Key, std::initializer_list<const char*> Words)
		{
			const std::string Said = TextOf(In, Key, *Words.begin());
			std::string List;
			for (const char* Word : Words)
			{
				if (Said == Word)
				{
					return Said;
				}
				List += (List.empty() ? "\"" : ", \"") + std::string(Word) + "\"";
			}
			RefuseImport("\"" + std::string(Key) + "\" is one of " + List);
		}
		const FJson& ListOf(const FJson& In, const char* Key, const char* What)
		{
			if (!In.contains(Key) || !In[Key].is_array()) // untested (without "!In.contains(Key)"): a name that is not there would be read
			{
				RefuseImport("\"" + std::string(Key) + "\" is " + What);
			}
			return In[Key];
		}

		// ---- fields ----------------------------------------------------------------------------

		// A field by its name, as the person asking knows the model: one kept from them is answered as one that does not exist.
		const FField& FieldOf(Core::FEnv* Env, const FModelClass* Model, const std::string& Name)
		{
			const st_name Id = FindPermanentName(Name);
			const int Slot = Id ? Model->Find(Id) : -1;
			if (Slot < 0 || !FieldShown(Env, Model, Model->Fields[static_cast<size_t>(Slot)]))
			{
				RefuseImport(NoSuchField(Model, Name.size() > 80 ? Name.substr(0, 80) + "..." : Name));
			}
			return Model->Fields[static_cast<size_t>(Slot)];
		}

		// Whether a step of a path is the record itself: its external id, or its number.
		bool IsId(const std::string& Step)
		{
			return Step == "id" || Step == ".id";
		}
		FError NoFiles(const FField& Field)
		{
			return FError(FLocText::Format(LOCTEXT("NoFiles", "'{0}' holds a file or a picture, which a sheet cannot."), Field.Label));
		}

		std::vector<std::string> StepsOfPath(const std::string& Path)
		{
			std::vector<std::string> Out;
			for (size_t At = 0; At <= Path.size();)
			{
				const size_t Next = std::min(Path.find('/', At), Path.size());
				Out.push_back(Path.substr(At, Next - At));
				At = Next + 1;
			}
			if (Out.size() > 8)
			{
				RefuseImport("a path goes through at most 8 fields");
			}
			for (size_t At = 0; At + 1 < Out.size(); ++At)
			{
				if (IsId(Out[At]))
				{
					RefuseImport("nothing follows '" + Out[At] + "' in a path");
				}
			}
			return Out;
		}

		// A column of a table: the fields on the way to its value, and where it stands.
		struct FColumn
		{
			std::vector<std::string> Path;
			size_t At;

			FColumn Rest() const
			{
				return FColumn{{Path.begin() + 1, Path.end()}, At};
			}
		};

		// The external id of a record ("base.main_partner"); empty when it has none.
		std::string ExternalId(const FRecordset& Record)
		{
			const FRecordset Rows = Base::Search(Record.Env().Sudo()["ir.model.data"], FDomain{{"model", ST_EQ, Record.Model()}, {"res_id", ST_EQ, static_cast<int64_t>(Record.Id())}}.OrderBy("id").Limit(1));
			return Rows.IsEmpty() ? std::string() : std::string(Rows.Get("module").AsStr()) + "." + std::string(Rows.Get("name").AsStr());
		}

		// The clock times are read and written on: the one of the work ("tz" in the context). None: UTC.
		const std::chrono::time_zone* ClockOf(Core::FEnv* Env)
		{
			const std::string Zone = ZoneOf(Env);
			return Zone.empty() ? nullptr : std::chrono::locate_zone(Zone);
		}

		// ---- export ----------------------------------------------------------------------------

		struct FExport
		{
			Core::FEnv* Env;
			const std::chrono::time_zone* Clock;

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
						RequireFewLines(Row + Theirs.size(), Width); // untested: only stopped sooner: the whole is measured again at its end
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

		FJson FileJson(const std::string& Name, const std::vector<Sheets::FRow>& Rows, const std::string& Format)
		{
			const std::string Bytes = Format == "csv" ? Sheets::ToCsv(Rows) : Sheets::ToXlsx(Name, Rows);
			return FJson{{"name", Name + "." + Format}, {"data", Crypto::ToBase64(Bytes, Crypto::EBase64::Standard)}};
		}

		// ---- import ----------------------------------------------------------------------------

		// One record read from the table, before anything is saved.
		struct FParsed
		{
			size_t Row = 0;            // its first line
			FJson Values;              // as a client would send them
			st_id Update = 0;          // the record to change; 0: a new one
			std::string NewExternalId; // the external id a new one gets
			bool bGood = true;
		};

		struct FImport
		{
			Core::FEnv* Env;
			const FJson& Rows;
			std::string Dates, Decimal;
			const std::chrono::time_zone* Clock;
			FJson Problems = FJson::array();
			size_t ProblemCount = 0;
			std::set<size_t> Failed = {};                                           // first lines of the records that cannot be saved
			std::set<std::string> Given = {};                                       // the external ids the new records of this file get
			std::map<std::pair<const FModelClass*, std::string>, st_id> Known = {}; // linked records found by what the cells call them
			static constexpr size_t MostProblems = 500;
			static constexpr int64_t HourMicros = int64_t(3600) * 1000000;

			void AddRemark(size_t Row, int64_t Column, const std::string& Message, bool bWarning = false)
			{
				if (++ProblemCount <= MostProblems)
				{
					Problems.push_back({{"row", Row}, {"column", Column < 0 ? FJson(nullptr) : FJson(Column)}, {"message", Message}, {"warning", bWarning}});
				}
			}

			static std::string Trimmed(std::string_view Said)
			{
				const size_t First = Said.find_first_not_of(" \t\r\n");
				return First == std::string_view::npos ? std::string() : std::string(Said.substr(First, Said.find_last_not_of(" \t\r\n") - First + 1));
			}
			// Whether a cell is a number in the file itself, and not a text that reads as one.
			bool IsNumber(size_t Row, size_t Column) const
			{
				return Column < Rows[Row].size() && Rows[Row][Column].is_number(); // untested (without "Column < Rows[Row].size()"; < as <=): what is behind the end would be read
			}
			// What a cell says, without the spaces around it.
			std::string Text(size_t Row, size_t Column) const
			{
				if (IsNumber(Row, Column))
				{
					return Sheets::NumberText(Rows[Row][Column].get<double>());
				}
				const FJson& Line = Rows[Row];
				return Column >= Line.size() || Line[Column].is_null() ? std::string() : Trimmed(Line[Column].get_ref<const std::string&>());
			}

			// A number as people write it. What parts the thousands is left out: the other of "." and ",",
			// spaces, the Swiss '. It has to stand where thousands are parted, three digits before the next
			// or the end (two in between, as in India), so that 2,5 is never taken for 25.
			double Number(const std::string& Said, bool bPlain) const
			{
				std::string Digits = Said;
				const char Point = bPlain ? '.' : Decimal[0];
				for (const std::string_view Gap : {"\xC2\xA0", "\xE2\x80\xAF", "'", Point == '.' ? "," : "."}) // the first two: the no-break spaces Excel and Windows write
				{
					for (size_t At = Digits.find(Gap); At != std::string::npos; At = Digits.find(Gap, At))
					{
						Digits.replace(At, Gap.size(), 1, ' ');
					}
				}
				Digits.erase(0, Digits.starts_with('+') ? 1 : 0);
				const size_t Ends = std::min(Digits.find_first_of(std::string(1, Point) + "eE"), Digits.size()); // where the whole number ends
				bool bRight = Digits.find(' ', Ends) == std::string::npos;
				for (size_t At = Digits.find(' '); bRight && At < Ends; At = Digits.find(' ', At + 1))
				{
					const size_t First = Digits.starts_with('-') ? 1 : 0;
					const size_t Next = std::min(Digits.find(' ', At + 1), Ends) - At - 1; // digits up to the next gap
					bRight = (Next == 3 || (Next == 2 && At + Next + 1 < Ends)) && (Digits.find(' ') != At || (At > First && At - First <= 3 && Digits[First] != '0'));
				}
				std::erase(Digits, ' ');
				std::replace(Digits.begin(), Digits.end(), Point, '.');
				double Value = 0;
				const char* const Last = Digits.data() + Digits.size();
				const auto [End, ErrorText] = std::from_chars(Digits.data(), Last, Value);
				if (!bRight || ErrorText != std::errc() || End != Last || !std::isfinite(Value))
				{
					throw FError(FLocText::Format(LOCTEXT("NotNumber", "'{0}' is not a number"), Said));
				}
				return Value;
			}

			// A day as the file writes it, made "2026-12-31". What is already so is taken in every setting.
			std::string Day(const std::string& Said) const
			{
				FDateValue Out;
				if (FDateValue::Parse(Said, Out))
				{
					return Out.ToString();
				}
				std::vector<int> Parts;
				const char* At = Said.data();
				const char* const Last = Said.data() + Said.size();
				while (At < Last && Parts.size() < 3)
				{
					int Part = 0;
					const auto [End, ErrorText] = std::from_chars(At, Last, Part);
					if (ErrorText != std::errc() || Part < 0 || (Parts.size() < 2 && (End == Last || std::string_view("/.-").find(*End) == std::string_view::npos))) // untested (without "End == Last"): what is behind the end would be read
					{
						break;
					}
					Parts.push_back(Part);
					At = Parts.size() < 3 ? End + 1 : End;
				}
				if (Parts.size() == 3 && At == Last)
				{
					const int Short = Dates == "iso" ? Parts[0] : Parts[2];
					const int Year = Dates == "iso" || Short >= 100 ? Short : Short + (Short < 69 ? 2000 : 1900); // two digits: from 1969 to 2068, as Python and so Odoo read them
					const int Month = Dates == "mdy" ? Parts[0] : Parts[1], Number = Dates == "iso" ? Parts[2] : Parts[Dates == "dmy" ? 0 : 1];
					if (Year >= 1000 && Year <= 9999 && Month <= 12 && Number <= 31 && std::chrono::year_month_day(std::chrono::year(Year), std::chrono::month(static_cast<unsigned>(Month)), std::chrono::day(static_cast<unsigned>(Number))).ok())
					{
						return FDateValue::Of(Year, Month, Number).ToString();
					}
				}
				throw FError(FLocText::Format(LOCTEXT("NotDate", "'{0}' is not a date"), Said));
			}

			// The same with a time after it, made UTC: "9:30", "9:30 PM", "09:30:00", on the person's clock, or
			// with how far it is from UTC behind it, "09:30:00Z", "09:30+02:00".
			std::string Moment(const std::string& Said) const
			{
				const size_t Space = Said.find_first_of(" T");
				std::string Time = Space == std::string::npos ? "00:00" : Trimmed(Said.substr(Space + 1));
				const auto Takes = [&](std::string_view End)
				{
					const bool bThere = Time.size() > End.size() && SameWord(std::string_view(Time).substr(Time.size() - End.size()), End); // untested (> as >=): nothing but PM is no time either way
					Time = bThere ? Trimmed(std::string_view(Time).substr(0, Time.size() - End.size())) : Time;
					return bThere;
				};
				const bool bLate = Takes("PM"), bHalf = Takes("AM") || bLate, bUtc = Takes("Z");
				const size_t Sign = Time.find_first_of("+-");
				std::string Off = Sign == std::string::npos ? "+0000" : Time.substr(Sign); // "+02:00", "+0200" or "+02"
				std::erase(Off, ':');
				Off += Off.size() == 3 ? "00" : "";
				Time = (Time.find(':') == 1 ? "0" : "") + Trimmed(Time.substr(0, Sign));
				FDatetimeValue At, Shift;
				bool bRight = FDatetimeValue::Parse(Day(Said.substr(0, Space)) + " " + Time, At);
				bRight = bRight && Off.size() == 5 && FDatetimeValue::Parse("1970-01-01 " + Off.substr(1, 2) + ":" + Off.substr(3), Shift);
				const int64_t Hour = ((At.Micros / HourMicros) % 24 + 24) % 24;
				if (!bRight || (bHalf && (Hour < 1 || Hour > 12)))
				{
					throw FError(FLocText::Format(LOCTEXT("NotMoment", "'{0}' is not a date and time"), Said));
				}
				At.Micros += bHalf ? ((bLate ? 12 : 0) - (Hour == 12 ? 12 : 0)) * HourMicros : 0;
				At.Micros -= Off[0] == '-' ? -Shift.Micros : Shift.Micros;
				if (Clock && !bUtc && Sign == std::string::npos)
				{
					At.Micros = Clock->to_sys(std::chrono::local_time<std::chrono::microseconds>(std::chrono::microseconds(At.Micros)), std::chrono::choose::earliest).time_since_epoch().count();
				}
				return At.ToString();
			}

			// The record of `Target` a cell names: by its name, by its external id ("id") or by its number (".id").
			st_id Linked(FModelClass* Target, const std::string& By, const std::string& Said, size_t Row, size_t Column)
			{
				const std::pair<const FModelClass*, std::string> Key{Target, By + "|" + Said};
				if (const auto Found = Known.find(Key); Found != Known.end()) // untested: only faster
				{
					return Found->second;
				}
				const Strata::FEnv Work(Env->Raw());
				const FRecordset All = Work[std::string_view(Target->NameText)];
				std::vector<st_id> Match;
				if (By.empty())
				{ // a search by name finds parts of names too: only the whole one is meant
					const FRecordset Near = Base::NameSearch(All, Said, FDomain(), 100);
					for (uint32_t Index = 0; Index < Near.Num(); ++Index)
					{
						if (SameWord(Base::DisplayName(Near[Index]), Said))
						{
							Match.push_back(Near.Id(Index));
						}
					}
					if (Match.size() > 1)
					{
						AddRemark(Row, static_cast<int64_t>(Column), FLocText::Format(LOCTEXT("SeveralMatch", "There are {0} records named '{1}'; the first one is taken"), static_cast<int64_t>(Match.size()), Said), true);
					}
				}
				else if (By == "id")
				{
					const FRecordset Named = Work.Ref(FullId(Said), false);
					Match = Named.IsEmpty() || Named.Model() != Target->NameText ? Match : Named.Exists().Ids();
				}
				else
				{
					st_id Id = 0;
					const auto [End, ErrorText] = std::from_chars(Said.data(), Said.data() + Said.size(), Id);
					Match = ErrorText == std::errc() && End == Said.data() + Said.size() && Id > 0 ? All.Browse({Id}).Exists().Ids() : Match;
				}
				if (Match.empty())
				{ // also what the person may not open: it is not said that it exists
					throw FError(FLocText::Format(LOCTEXT("NoMatch", "There is no '{0}' in {1}"), Said, DeclaredText(Target, "model", Target->Description)));
				}
				return Known[Key] = Match.front();
			}

			// An external id written without an app is one given by an import, as in Odoo.
			static std::string FullId(const std::string& Said)
			{
				return Said.find('.') == std::string::npos ? "__import__." + Said : Said;
			}

			// Whether a cell says one of these words, in English or in the language of the work.
			static bool IsOneOfTheseWords(const std::string& Said, std::initializer_list<const char*> Words, std::initializer_list<FLocText> Ours)
			{
				return std::any_of(Words.begin(), Words.end(), [&](const char* Word)
				{ return SameWord(Said, Word); }) ||
				       std::any_of(Ours.begin(), Ours.end(), [&](const FLocText& Word)
				{ return SameWord(Said, Word.ToString()); });
			}

			// A cell as the value of a field, the way a client would send it.
			FJson Value(const FModelClass* Model, const FField& Field, const std::string& By, const std::string& Said, size_t Row, size_t Column)
			{
				switch (Field.Type)
				{
					case ST_F_BOOL:
						if (IsOneOfTheseWords(Said, {"1", "true", "yes", "x"}, {LOCTEXT("Yes", "yes"), LOCTEXT("True", "true")}))
						{
							return true;
						}
						if (IsOneOfTheseWords(Said, {"0", "false", "no"}, {LOCTEXT("No", "no"), LOCTEXT("False", "false")}))
						{
							return false;
						}
						throw FError(FLocText::Format(LOCTEXT("NotYesNo", "'{0}' is neither yes nor no"), Said));
					case ST_F_INT:
					{
						const double Whole = Number(Said, IsNumber(Row, Column));
						if (Whole != std::floor(Whole) || std::fabs(Whole) > 9007199254740992.0) // past 2 to the 53rd a number in a sheet is no longer exact
						{
							throw FError(FLocText::Format(LOCTEXT("NotWhole", "'{0}' is not a whole number"), Said));
						}
						return static_cast<int64_t>(Whole);
					}
					case ST_F_FLOAT:
					case ST_F_MONETARY:
						return Number(Said, IsNumber(Row, Column));
					case ST_F_DATE:
						return Day(Said.substr(0, Said.find_first_of(" T")));
					case ST_F_DATETIME:
						return Moment(Said);
					case ST_F_SELECTION:
						for (const auto& [Choice, Shown] : Field.Selection)
						{
							if (Said == Choice || SameWord(Said, Shown) || SameWord(Said, DeclaredText(Model, "selection." + NameToText(Field.Name) + "." + Choice, Shown)))
							{
								return Choice;
							}
						}
						throw FError(FLocText::Format(LOCTEXT("NoChoice", "'{0}' is not one of the choices"), Said));
					case ST_F_MANY2ONE:
						return Linked(Field.LinkedModel, By, Said, Row, Column);
					case ST_F_MANY2MANY:
					{
						FJson Out = FJson::array();
						for (size_t At = 0; At <= Said.size();)
						{
							const size_t Next = std::min(Said.find(',', At), Said.size());
							const std::string One = Trimmed(std::string_view(Said).substr(At, Next - At));
							if (!One.empty())
							{
								Out.push_back(Linked(Field.LinkedModel, By, One, Row, Column));
							}
							At = Next + 1;
						}
						return Out;
					}
					case ST_F_JSON:
					{
						FJson Document = NestedDeeperThan(Said, DeepestJson) ? FJson(FJson::value_t::discarded) : FJson::parse(Said, nullptr, false);
						if (Document.is_discarded())
						{
							throw FError(FLocText::Format(LOCTEXT("NotJson", "'{0}' is not JSON"), Said.substr(0, 80)));
						}
						return Document;
					}
					case ST_F_ONE2MANY: // by name only what is there already could be meant, and that belongs to another record
						throw FError(LOCTEXT("LinesByField", "Give the lines field by field: a column for each, like 'line_ids/name'"));
					default:
						return Said;
				}
			}

			// What an "id" or ".id" cell says of its record: which one to change, or what a new one is called.
			void RecordOfIdCell(FModelClass* Model, const std::string& By, const std::string& Said, FParsed& One, size_t Column)
			{
				if (By == ".id")
				{
					One.Update = Linked(Model, By, Said, One.Row, Column);
					return;
				}
				const std::string Full = FullId(Said);
				const Strata::FEnv Work(Env->Raw());
				const FRecordset Had = Work.Ref(Full, false);
				if (!Had.IsEmpty() && Had.Model() == Model->NameText && !Had.Exists().IsEmpty()) // untested (without "!Had.IsEmpty()"): nothing is not there either
				{
					One.Update = Had.Id();
					return;
				}
				// One refusal in the same words for an id that is badly formed, that another record holds (of
				// another model, or one the person may not open) and that an upgrade of an installed app would
				// take for its own: it does not say that there is a record out of reach.
				const size_t DotAt = Full.find('.');
				const bool bHeld = !Had.IsEmpty() && !Had.Sudo().Exists().IsEmpty(); // untested (without "!Had.IsEmpty()"): nothing is not there either
				if (DotAt == 0 || DotAt + 1 == Full.size() || bHeld || !Base::Search(Work.Sudo()["ir.module.module"], FDomain{{"name", ST_EQ, Full.substr(0, DotAt)}}).IsEmpty())
				{
					throw FError(FLocText::Format(LOCTEXT("IdNotUsable", "The external id '{0}' cannot be used"), Said));
				}
				if (!Given.insert(Full).second)
				{
					throw FError(FLocText::Format(LOCTEXT("IdTwice", "The external id '{0}' stands twice in this file"), Said));
				}
				One.NewExternalId = Full;
			}

			// Whether a line of a list is one of the record it stands under. A new record has none yet.
			bool IsLineOf(const FField& List, st_id Line, st_id Owner) const
			{
				const Strata::FEnv Work(Env->Raw());
				const FRecordset There = Work[std::string_view(List.LinkedModel->NameText)].Browse({Line});
				return Owner && There.Sudo().Related(NameToText(List.Inverse)).Id() == Owner;
			}

			// The records in the lines From..To. A line that fills none of the model's own columns goes on
			// with the lists of the record above it. `Owner`: the first line of the record whose list this is.
			std::vector<FParsed> Records(FModelClass* Model, const std::vector<FColumn>& Columns, size_t From, size_t To, size_t Owner = SIZE_MAX)
			{
				std::vector<FColumn> Own;
				std::map<std::string, std::vector<FColumn>> Lists;
				for (const FColumn& Column : Columns)
				{
					const bool bList = Column.Path.size() > 1 && FieldOf(Env, Model, Column.Path[0]).Type == ST_F_ONE2MANY;
					(bList ? Lists[Column.Path[0]] : Own).push_back(bList ? Column.Rest() : Column);
				}
				const auto Fills = [&](size_t Row, const std::vector<FColumn>& Wanted)
				{
					return std::any_of(Wanted.begin(), Wanted.end(), [&](const FColumn& Column)
					{ return !Text(Row, Column.At).empty(); });
				};
				std::vector<FParsed> Out;
				for (size_t Row = From; Row < To;)
				{
					if (!Fills(Row, Columns))
					{
						++Row; // an empty line
						continue;
					}
					size_t Next = Row + 1;
					while (!Own.empty() && !Lists.empty() && Next < To && !Fills(Next, Own))
					{
						++Next;
					}
					FParsed One;
					One.Row = Row;
					One.Values = FJson::object();
					const size_t Mine = Owner == SIZE_MAX ? Row : Owner;
					const auto Each = [&](bool bIds, const auto& Body)
					{
						for (const FColumn& Column : Own)
						{
							if (IsId(Column.Path[0]) != bIds)
							{
								continue;
							}
							try
							{
								Body(Column, Text(Row, Column.At));
							}
							catch (const FError& Exception)
							{
								AddRemark(Row, static_cast<int64_t>(Column.At), Exception.what());
								One.bGood = false;
								Failed.insert(Mine);
							}
						}
					};
					Each(true, [&](const FColumn& Column, const std::string& Said)
					{
						if (!Said.empty())
						{
							RecordOfIdCell(Model, Column.Path[0], Said, One, Column.At);
						}
					});
					Each(false, [&](const FColumn& Column, const std::string& Said)
					{
						const FField& Field = FieldOf(Env, Model, Column.Path[0]);
						if (!Said.empty())
						{
							One.Values[Column.Path[0]] = Value(Model, Field, Column.Path.size() > 1 ? Column.Path[1] : std::string(), Said, Row, Column.At);
						}
						else if (One.Update)
						{ // nothing said empties a field of a record there is; a new one gets its default
							One.Values[Column.Path[0]] = IsMany(Field.Type) ? FJson::array() : Field.Type == ST_F_BOOL ? FJson(false)
							                                                                                           : FJson(nullptr);
						}
					});
					for (const auto& [Name, Theirs] : Lists)
					{
						FJson Commands = FJson::array();
						const FField& List = FieldOf(Env, Model, Name);
						for (FParsed& Line : Records(List.LinkedModel, Theirs, Row, Next, Mine))
						{
							// speed: one line at a time; a file that changes very many of them by their ids would gain from reading them together.
							const bool bOther = Line.Update && !IsLineOf(List, Line.Update, One.Update);
							if (bOther || !Line.NewExternalId.empty())
							{
								AddRemark(Line.Row, -1, bOther ? LOCTEXT("NotItsLine", "This line belongs to another record").ToString() : FLocText::Format(LOCTEXT("NewLineId", "There is no line '{0}'; a new line cannot be given an external id"), Line.NewExternalId));
								Line.bGood = false;
								Failed.insert(Mine);
							}
							One.bGood = One.bGood && Line.bGood;
							Commands.push_back(Line.Update ? FJson::array({1, Line.Update, std::move(Line.Values)}) : FJson::array({0, 0, std::move(Line.Values)}));
						}
						if (!Commands.empty())
						{
							One.Values[Name] = std::move(Commands);
						}
					}
					Out.push_back(std::move(One));
					Row = Next;
				}
				return Out;
			}
		};

		// Checks the columns of an import and gives those that are used.
		std::vector<FColumn> ColumnsOf(Core::FEnv* Env, const FModelClass* Model, const FJson& Fields)
		{
			std::vector<FColumn> Out;
			std::set<std::string> Seen;
			for (size_t At = 0; At < Fields.size(); ++At)
			{
				if (Fields[At].is_null())
				{
					continue; // a column that is left out
				}
				if (!Fields[At].is_string())
				{
					RefuseImport("\"fields\" is a list of fields, one for each column, with null for a column to leave out");
				}
				const std::string Path = Fields[At].get<std::string>();
				const std::vector<std::string> Parts = StepsOfPath(Path);
				// A link is said once, by its name, "/id" or "/.id"; so is the record itself.
				if (!Seen.insert(!IsId(Parts.back()) ? Path : Parts.size() == 1 ? "id"
				                                                                : Path.substr(0, Path.rfind('/')))
				         .second)
				{
					throw FError(FLocText::Format(LOCTEXT("Twice", "Two columns are for the same field, '{0}'"), Path));
				}
				const FModelClass* On = Model;
				for (size_t Step = 0; Step < Parts.size() && !IsId(Parts[Step]); ++Step)
				{
					const FField& Field = FieldOf(Env, On, Parts[Step]);
					if (Step + 1 == Parts.size())
					{
						if (Field.Type == ST_F_BINARY)
						{
							throw NoFiles(Field);
						}
						break;
					}
					if (!Field.LinkedModel || (Field.Type != ST_F_ONE2MANY && !IsId(Parts[Step + 1])))
					{
						RefuseImport("'" + Path + "': a linked record is found by its name ('" + Parts[Step] + "'), or by '" + Parts[Step] + "/id' or '" + Parts[Step] + "/.id'");
					}
					On = Field.LinkedModel;
				}
				Out.push_back(FColumn{Parts, At});
			}
			if (Out.empty())
			{
				throw FError(LOCTEXT("NoColumns", "No column is for a field: there is nothing to import"));
			}
			return Out;
		}

		// Saves what an import has read.
		struct FSaver
		{
			Core::FEnv* Env;
			FModelClass* Model;
			const FValuesOf& Values;
			std::vector<st_id> Ids = {};
			size_t Created = 0, Updated = 0;

			// Some records in one step: an error goes on to the caller and leaves nothing behind.
			void Save(const std::vector<const FParsed*>& Some)
			{
				const Strata::FEnv Work(Env->Raw());
				const FRecordset All = Work[std::string_view(Model->NameText)];
				std::vector<st_id> Done;
				uint32_t New = 0;
				Work.Atomic([&]
				{
					std::vector<FVals> Fresh;
					std::vector<const FParsed*> Of;
					for (const FParsed* One : Some)
					{
						if (One->Update)
						{
							Base::Write(All.Browse({One->Update}), Values(Model, One->Values));
							Done.push_back(One->Update);
						}
						else
						{
							Fresh.push_back(Values(Model, One->Values));
							Of.push_back(One);
						}
					}
					const FRecordset Made = All.CreateMany(Fresh);
					New = Made.Num();
					for (uint32_t Index = 0; Index < New; ++Index)
					{
						Done.push_back(Made.Id(Index));
						if (!Of[Index]->NewExternalId.empty())
						{
							FIrModelData::Assign(Work.Sudo(), Of[Index]->NewExternalId, Made[Index]);
						}
					}
				});
				Ids.insert(Ids.end(), Done.begin(), Done.end());
				Created += New;
				Updated += Done.size() - New;
			}
		};

	} // namespace

	FJson Export(Core::FEnv* Env, FModelClass* Model, const FRecordset& Records, const FJson& In)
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
		const FExport Work{Env, ClockOf(Env)};
		if (!Records.IsEmpty()) // untested: only faster
		{
			Work.LoadTogether(Records, Model, Columns); // untested: only faster
		}
		// speed: every row and then the whole file are in memory at once (200,000 records: 5 s, 240 MB); a file written as it is read would need neither.
		for (uint32_t Index = 0; Index < Records.Num(); ++Index)
		{
			for (Sheets::FRow& Line : Work.Lines(Records[Index], Model, Columns, Columns.size()))
			{
				Rows.push_back(std::move(Line));
			}
			FExport::RequireFewLines(Rows.size(), Columns.size());
		}
		FJson Out = FileJson(DeclaredText(Model, "model", Model->Description), Rows, Format);
		Out["rows"] = Rows.size() - 1;
		return Out;
	}

	FJson Import(Core::FEnv* Env, FModelClass* Model, const FJson& In, const FValuesOf& Values)
	{
		const std::string Mode = OneOf(In, "mode", {"test", "save", "good"});
		const std::vector<FColumn> Columns = ColumnsOf(Env, Model, ListOf(In, "fields", "a list of fields, one for each column, with null for a column to leave out"));
		const FJson& Rows = ListOf(In, "rows", "a list of rows, each a list of texts and numbers");
		for (const FJson& Row : Rows)
		{
			if (!Row.is_array() || !std::all_of(Row.begin(), Row.end(), [](const FJson& Cell)
			{ return Cell.is_null() || Cell.is_string() || Cell.is_number(); }))
			{
				RefuseImport("\"rows\" is a list of rows, each a list of texts and numbers");
			}
		}
		if (!IsOperationAllowed(Env, Model, ST_PERM_WRITE))
		{
			RequireRight(Env, Model, ST_PERM_CREATE);
		}
		const Strata::FEnv Work(Env->Raw());
		// As Odoo: nobody is told of records made by an import and nothing is noted in the history of
		// those it changes, unless the person asks for it (the owner, 2026-12-12: "Back to Odoo's way").
		const FContextScope Quietly = Work.WithContext({{"import_file", true}, {"tracking_disable", !FlagOf(In, "tracking")}});
		FImport Reader{Env, Rows, OneOf(In, "dates", {"iso", "dmy", "mdy"}), OneOf(In, "decimal", {".", ","}), ClockOf(Env)};
		const std::vector<FParsed> Parsed = Reader.Records(Model, Columns, 0, Rows.size());

		FSaver Saver{Env, Model, Values};
		constexpr size_t Batch = 500;
		std::vector<const FParsed*> Waiting;
		const auto SaveWaiting = [&]
		{
			try
			{
				Saver.Save(Waiting);
			}
			catch (const FError&)
			{ // one of them cannot be saved: each by itself then, to know which
				for (const FParsed* One : Waiting)
				{
					try
					{
						Saver.Save({One});
					}
					catch (const FError& Exception)
					{
						Reader.AddRemark(One->Row, -1, Exception.what());
						Reader.Failed.insert(One->Row);
					}
				}
			}
			Waiting.clear();
		};
		for (const FParsed& One : Parsed)
		{
			if (One.bGood)
			{
				Waiting.push_back(&One);
			}
			// untested: how many are saved in one step changes only how long it takes
			if (Waiting.size() == Batch || (&One == &Parsed.back() && !Waiting.empty()))
			{
				SaveWaiting();
			}
		}

		const bool bKeep = Mode != "test" && !Saver.Ids.empty() && (Mode == "good" || Reader.Failed.empty());
		if (!bKeep)
		{
			Work.Rollback();
		}
		// The lines of the records that were not saved: each from its first to the one before the next record.
		FJson Failed = FJson::array();
		for (size_t Index = 0; Index < Parsed.size(); ++Index)
		{
			const size_t Next = Index + 1 < Parsed.size() ? Parsed[Index + 1].Row : Rows.size();
			for (size_t Row = Parsed[Index].Row; Reader.Failed.contains(Parsed[Index].Row) && Row < Next; ++Row)
			{
				Failed.push_back(Row);
			}
		}
		Saver.Ids.resize(bKeep ? std::min<size_t>(Saver.Ids.size(), 1000) : 0); // for a client to show: not the whole list of a large file
		FJson Out = FJson::object();
		Out["saved"] = bKeep;
		Out["created"] = Saver.Created;
		Out["updated"] = Saver.Updated;
		Out["ids"] = Saver.Ids;
		Out["failed"] = std::move(Failed);
		Out["problems"] = std::move(Reader.Problems);
		Out["more_problems"] = Reader.ProblemCount - std::min(Reader.ProblemCount, FImport::MostProblems);
		return Out;
	}

	FJson ReadFile(const FJson& In)
	{
		std::string Bytes;
		if (!In.contains("data") || !In["data"].is_string() || !Crypto::FromBase64(In["data"].get_ref<const std::string&>(), Crypto::EBase64::Standard, Bytes))
		{
			RefuseImport("\"data\" is the file's bytes as base64 text");
		}
		const std::string Separator = TextOf(In, "separator", "");
		if (Separator.size() > 1 || Separator == "\"" || Separator == "\n" || Separator == "\r")
		{
			RefuseImport("\"separator\" is one character");
		}
		Sheets::FBook Book = Sheets::Read(Bytes, TextOf(In, "sheet", ""), Separator.empty() ? char(0) : Separator[0]);
		FJson Out = FJson::object();
		Out["sheets"] = std::move(Book.Names);
		Out["sheet"] = std::move(Book.Name);
		Out["separator"] = Book.Separator ? FJson(std::string(1, Book.Separator)) : FJson(nullptr);
		FJson Rows = FJson::array();
		for (size_t Row = 0; Row < Book.Rows.size(); ++Row)
		{
			FJson& Line = Rows.emplace_back(FJson::array());
			for (size_t Column = 0; Column < Book.Rows[Row].size(); ++Column)
			{
				std::string& Text = Book.Rows[Row][Column];
				double Value = 0;
				const bool bNumber = !Book.Numbers.empty() && Book.Numbers[Row][Column];
				std::from_chars(Text.data(), Text.data() + (bNumber ? Text.size() : 0), Value);
				Line.push_back(bNumber ? FJson(Value) : FJson(std::move(Text)));
			}
			Book.Rows[Row] = {};
		}
		Out["rows"] = std::move(Rows);
		return Out;
	}

	FJson MakeFile(const FJson& In)
	{
		std::vector<Sheets::FRow> Rows;
		for (const FJson& Row : ListOf(In, "rows", "a list of rows, each a list of texts and numbers"))
		{
			if (!Row.is_array())
			{
				RefuseImport("\"rows\" is a list of rows, each a list of texts and numbers");
			}
			Sheets::FRow& Line = Rows.emplace_back();
			for (const FJson& Cell : Row)
			{
				Line.push_back(Cell.is_string() ? Sheets::FCell{Cell.get<std::string>(), EKind::Text} : Cell.is_number() ? Sheets::FCell{Sheets::NumberText(Cell.get<double>()), EKind::Number}
				                                                                                                         : Sheets::FCell{});
			}
		}
		return FileJson(TextOf(In, "name", "Sheet"), Rows, OneOf(In, "format", {"xlsx", "csv"}));
	}

} // namespace Strata::Server::Exchange

#undef LOCTEXT_NAMESPACE
