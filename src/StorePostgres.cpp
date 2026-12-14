// PostgreSQL storage through libpq, PostgreSQL's own client library. Nothing
// here speaks the database protocol itself; every statement goes through libpq,
// and every value travels as a statement parameter, never as SQL text.
#include "Core.h"
#include "Crypto.h"

#if !defined(STRATA_HAVE_POSTGRES)

namespace Strata::Core
{
	std::unique_ptr<IStore> MakePostgresStore(const std::string&, const std::string&)
	{
		throw FError("this build of Strata has no PostgreSQL support (libpq was not found when it was built)");
	}
} // namespace Strata::Core

#else

#	include "PostgresSearch.h"

#	include <charconv>
#	include <cstdio>
#	include <cstdlib>

namespace Strata::Core
{

	namespace
	{

		struct FPgStore final : IStore
		{
			PGconn* ServerConnection = nullptr;
			const std::string Conninfo, Schema; // kept to open further connections; never shown to anyone
			FPreparedStatements Prepared;

			// `First` is the connection that opens the database; it creates what Strata itself needs.
			FPgStore(const std::string& Settings, const std::string& InSchema, bool bFirst)
				: Conninfo(Settings), Schema(InSchema)
			{
				ServerConnection = PQconnectdb(Conninfo.c_str());
				if (PQstatus(ServerConnection) != CONNECTION_OK)
				{
					std::string Why = Message();
					PQfinish(ServerConnection);
					throw FError("could not connect to PostgreSQL: " + Why);
				}
				try
				{
					RunStatement("SET client_min_messages TO warning", "preparing the connection");
					if (!Schema.empty())
					{
						if (bFirst)
						{
							RunStatement("CREATE SCHEMA IF NOT EXISTS " + QuotedName(Schema), "creating the schema");
						}
						// The schema also names the connection in pg_stat_activity: whoever looks after the server sees whose it is.
						RunStatement("SET search_path TO " + QuotedName(Schema) + "; SET application_name TO " + QuotedName("strata:" + Schema), "selecting the schema");
					}
					if (bFirst)
					{
						RunStatement("CREATE TABLE IF NOT EXISTS strata_app (name text PRIMARY KEY)", "preparing the database");
						PrepareNotes();
					}
					PrepareNoted();
				}
				catch (...)
				{
					PQfinish(ServerConnection);
					throw;
				}
			}

			// Where EnsureWatched's triggers write.
			void PrepareNotes()
			{
				RunStatement("CREATE TABLE IF NOT EXISTS strata_change (transaction bigint PRIMARY KEY)", "preparing the database");
				RunStatement("CREATE OR REPLACE FUNCTION strata_note_change() RETURNS trigger LANGUAGE plpgsql SET search_path FROM CURRENT AS $$ BEGIN "
				             "INSERT INTO strata_change VALUES (pg_current_xact_id()::text::bigint) ON CONFLICT DO NOTHING; "
				             "DELETE FROM strata_change WHERE transaction IN (SELECT transaction FROM strata_change WHERE transaction <> pg_current_xact_id()::text::bigint FOR UPDATE SKIP LOCKED); "
				             "RETURN NULL; END $$",
				             "preparing the database");
			}

			std::string Noted; // what Begin() was told
			void PrepareNoted()
			{
				RunStatement("PREPARE strata_noted AS SELECT transaction FROM strata_change ORDER BY transaction", "preparing the connection");
			}

			~FPgStore() override
			{
				PQfinish(ServerConnection);
			}

			std::unique_ptr<IStore> Connect() override
			{
				return std::make_unique<FPgStore>(Conninfo, Schema, false);
			}
			// What was noted is asked in the same message, so it takes no journey of its own.
			void Begin() override
			{
				const FQueryResult Result(PQexec(ServerConnection, "BEGIN; EXECUTE strata_noted"));
				Check(Result, "starting a transaction");
				Noted.clear();
				for (int Row = 0; Row < PQntuples(Result.get()); ++Row)
				{
					Noted += std::string(PQgetvalue(Result.get(), Row, 0)) + " ";
				}
			}
			void Commit() override
			{
				SendHeld();
				// After a failed statement PostgreSQL answers COMMIT by quietly rolling back; say so instead.
				if (PQtransactionStatus(ServerConnection) == PQTRANS_INERROR)
				{
					Rollback();
					throw FError("the changes were not saved: an earlier database error had already ended this transaction");
				}
				ForgetSpareIds();
				RunStatement("COMMIT", "saving the changes");
			}
			void Rollback() override
			{
				ForgetHeld();
				ForgetSpareIds();
				BatchDepth = 0;
				PQclear(PQexec(ServerConnection, "ROLLBACK"));
			}
			void Savepoint(const std::string& Name) override
			{
				RunStatement("SAVEPOINT " + QuotedName(Name), "setting a savepoint");
			}
			void RollbackTo(const std::string& Name) override
			{
				ForgetHeld(); // setting the savepoint sent what was held before it: the rest goes with it
				RunStatement("ROLLBACK TO SAVEPOINT " + QuotedName(Name), "going back to a savepoint");
			}
			void Release(const std::string& Name) override
			{
				const FQueryResult Result(PQexec(ServerConnection, ("RELEASE SAVEPOINT " + QuotedName(Name)).c_str())); // what is held stays held: it belongs to the transaction now
				Check(Result, "ending a savepoint");
			}
			bool Alive() override
			{
				const FQueryResult Result(PQexec(ServerConnection, "SELECT 1"));
				return PQresultStatus(Result.get()) == PGRES_TUPLES_OK; // untested (never so): a new connection every time would only take longer
			}
			bool Reusable() override
			{
				return PQstatus(ServerConnection) == CONNECTION_OK && PQtransactionStatus(ServerConnection) == PQTRANS_IDLE;
			}

			std::string Message() const
			{
				std::string Message = ServerConnection ? PQerrorMessage(ServerConnection) : "out of memory";
				while (!Message.empty() && (Message.back() == '\n' || Message.back() == '\r'))
				{
					Message.pop_back();
				}
				return Message;
			}

			void Check(const FQueryResult& Result, const char* Doing) const
			{
				ExecStatusType Status = Result ? PQresultStatus(Result.get()) : PGRES_FATAL_ERROR;
				if (Status != PGRES_COMMAND_OK && Status != PGRES_TUPLES_OK)
				{
					throw FError(std::string("database error while ") + Doing + ": " + Message());
				}
			}

			std::string QuotedName(const std::string& Name) const
			{
				return Core::QuotedName(ServerConnection, Name);
			}

			void RunStatement(const std::string& Sql, const char* Doing)
			{
				SendHeld();
				FQueryResult Result(PQexec(ServerConnection, Sql.c_str()));
				Check(Result, Doing);
			}

			// Each distinct statement is prepared once on the server and then reused. With `bBinary` the
			// answer comes in binary form, which Value() and IdAt() read as well as text, and faster.
			FQueryResult RunPrepared(const std::string& Sql, const FParams& Params, const char* Doing, bool bBinary = false)
			{
				SendHeld();
				if (Params.bPlanEachTime) // untested (always so): the same answer, only slower or faster
				{
					FQueryResult Result(PQexecParams(ServerConnection, Sql.c_str(), Params.Count(), nullptr, Params.Pointer.data(), Params.Length.data(), Params.Format.data(), bBinary));
					Check(Result, Doing);
					return Result;
				}
				const std::string* Name = Prepared.Find(Sql);
				if (!Name)
				{
					if (Prepared.IsFull()) // untested (never so): the server would only keep more and more of them in its memory
					{
						RunStatement("DEALLOCATE ALL", Doing);
						Prepared.Clear();
						PrepareNoted();
					}
					FQueryResult Made(PQprepare(ServerConnection, Prepared.NextName().c_str(), Sql.c_str(), 0, nullptr));
					Check(Made, Doing);
					Name = &Prepared.Add(Sql);
				}
				FQueryResult Result(PQexecPrepared(ServerConnection, Name->c_str(), Params.Count(), Params.Pointer.data(), Params.Length.data(), Params.Format.data(), bBinary));
				Check(Result, Doing);
				return Result;
			}

			// For changes to tables and to the list of installed apps. A table that an
			// open environment is working on cannot be changed; rather than wait for it
			// for ever, the change gives up after a while.
			template <class F>
			void InTransaction(F&& Body)
			{
				RunStatement("BEGIN", "starting a transaction");
				try
				{
					RunStatement("SET LOCAL lock_timeout = '10s'", "starting a transaction");
					Body();
				}
				catch (const std::exception& Exception)
				{
					const std::string Why = Exception.what();
					PQclear(PQexec(ServerConnection, "ROLLBACK"));
					if (Why.find("lock timeout") != std::string::npos)
					{
						throw FError(Why + " (an open environment is using that table: commit or close it, then try again)");
					}
					throw;
				}
				RunStatement("COMMIT", "committing");
			}

			static FVal Value(const PGresult* Result, int Row, int ColumnText)
			{
				FVal Value;
				if (PQgetisnull(Result, Row, ColumnText))
				{
					return Value;
				}
				if (PQfformat(Result, ColumnText) == 1)
				{
					return FromBinary(Result, Row, ColumnText);
				}
				const char* Text = PQgetvalue(Result, Row, ColumnText);
				switch (PQftype(Result, ColumnText))
				{
					case OidBool:
						Value.Type = ST_BOOL;
						Value.IntValue = Text[0] == 't';
						break;
					case OidInt8:
					case OidInt2:
					case OidInt4:
						Value.Type = ST_INT;
						Value.IntValue = std::strtoll(Text, nullptr, 10);
						break;
					case OidFloat4:
					case OidFloat8:
					case OidNumeric:
						Value.Type = ST_FLOAT;
						Value.FloatValue = std::strtod(Text, nullptr);
						break;
					case OidDate:
					{
						FDateValue Date;
						FDateValue::Parse(Text, Date);
						Value.Type = ST_DATE;
						Value.IntValue = Date.Days;
						break;
					}
					case OidTimestamp:
					case OidTimestampTz:
					{
						FDatetimeValue Moment;
						std::string_view Seen(Text);
						if (const size_t Zone = Seen.find('+', 10); Zone != std::string_view::npos)
						{
							Seen = Seen.substr(0, Zone); // the session runs in UTC: the offset is +00
						}
						FDatetimeValue::Parse(Seen, Moment);
						Value.Type = ST_DATETIME;
						Value.IntValue = Moment.Micros;
						break;
					}
					case OidBytea:
					{
						const auto Nibble = [](char Character)
						{
							return Character <= '9' ? Character - '0' : (Character | 32) - 'a' + 10;
						};
						const size_t Length = static_cast<size_t>(PQgetlength(Result, Row, ColumnText));
						Value.Type = ST_BYTES;
						for (size_t At = 2; At + 1 < Length; At += 2)
						{
							Value.StringValue += static_cast<char>(Nibble(Text[At]) << 4 | Nibble(Text[At + 1]));
						}
						break;
					}
					default:
						Value.Type = ST_STR;
						Value.StringValue.assign(Text, static_cast<size_t>(PQgetlength(Result, Row, ColumnText)));
						break;
				}
				return Value;
			}

			// The same for an answer in binary form; not for null.
			static FVal FromBinary(const PGresult* Result, int Row, int ColumnText)
			{
				FVal Value;
				const char* Bytes = PQgetvalue(Result, Row, ColumnText);
				const size_t Length = static_cast<size_t>(PQgetlength(Result, Row, ColumnText));
				switch (PQftype(Result, ColumnText))
				{
					case OidBool:
						Value.Type = ST_BOOL;
						Value.IntValue = Bytes[0] != 0;
						break;
					case OidInt8:
					case OidInt4:
					case OidInt2:
						Value.Type = ST_INT;
						Value.IntValue = Length == 8 ? Wire::Take<int64_t>(Bytes) : Length == 4 ? Wire::Take<int32_t>(Bytes)
						                                                                        : Wire::Take<int16_t>(Bytes);
						break;
					case OidFloat8:
						Value.Type = ST_FLOAT;
						Value.FloatValue = std::bit_cast<double>(Wire::Take<uint64_t>(Bytes));
						break;
					case OidFloat4:
						Value.Type = ST_FLOAT;
						Value.FloatValue = static_cast<double>(std::bit_cast<float>(Wire::Take<uint32_t>(Bytes))); // untested: no column of Strata's is of this kind; a table from elsewhere may have one
						break;
					case OidNumeric:
						Value.Type = ST_FLOAT;
						Value.FloatValue = Wire::TakeNumeric(Bytes);
						break;
					case OidDate:
						Value.Type = ST_DATE;
						Value.IntValue = Wire::Take<int32_t>(Bytes) + Wire::EpochDays;
						break;
					case OidTimestamp:
					case OidTimestampTz:
						Value.Type = ST_DATETIME;
						Value.IntValue = Wire::Take<int64_t>(Bytes) + Wire::EpochMicros;
						break;
					case OidBytea:
						Value.Type = ST_BYTES;
						Value.StringValue.assign(Bytes, Length);
						break;
					case OidJsonb: // a version before the text
						Value.Type = ST_STR;
						Value.StringValue.assign(Bytes + 1, Length - 1);
						break;
					default:
						Value.Type = ST_STR;
						Value.StringValue.assign(Bytes, Length);
						break;
				}
				return Value;
			}
			// An id of a binary answer.
			static st_id IdAt(const FQueryResult& Result, int Row, int ColumnText = 0)
			{
				const FVal Id = Value(Result.get(), Row, ColumnText);
				return Id.IntValue; // 0 where there is none
			}

			// The names of a table's columns; none when there is no such table.
			std::set<std::string> ColumnNames(const std::string& Table)
			{
				FParams Params;
				Params.Add(FVal::OfStr(QuotedName(Table)));
				FQueryResult Result = RunPrepared("SELECT attname FROM pg_attribute WHERE attrelid = to_regclass($1) AND attnum > 0 AND NOT attisdropped", Params, "checking a table");
				std::set<std::string> Have;
				for (int Row = 0, RowCount = PQntuples(Result.get()); Row < RowCount; ++Row)
				{
					Have.insert(PQgetvalue(Result.get(), Row, 0));
				}
				return Have;
			}

			// Only what is missing is created, so a table that is already right is not locked.
			void DeleteStored(const FStoredParts& Parts) override
			{
				RunStatement("SET LOCAL lock_timeout = '10s'", "deleting an app's data"); // untested: rather than wait for ever for a table somebody works on
				std::string Tables;
				for (const std::string& Table : Parts.Tables)
				{
					Tables += (Tables.empty() ? "" : ", ") + QuotedName(Table);
				}
				if (!Tables.empty())
				{
					RunStatement("DROP TABLE IF EXISTS " + Tables, "deleting an app's tables"); // all at once, since they may refer to each other; refused while a table that stays refers to one
				}
				for (const auto& [Table, Column] : Parts.Columns)
				{
					RunStatement("ALTER TABLE " + QuotedName(Table) + " DROP COLUMN IF EXISTS " + QuotedName(Column), "deleting a column an app added");
				}
			}
			// Copies the values of renamed columns to the ones that take their place.
			void CopyRenamed(const std::vector<FMovedColumn>& Moved)
			{
				for (const FMovedColumn& One : Moved)
				{
					const std::unordered_map<std::string, std::string> Types = ColumnTypes(One.Table);
					if (Types.at(One.From) != Types.at(One.To))
					{
						throw FError("column '" + One.From + "' of '" + One.Table + "' was " + Types.at(One.From) + " and '" + One.To + "', which takes its place, is " + Types.at(One.To) +
						             ": a renamed field keeps its type. Give it a new name without RenamedFrom, and move the values in a step of the upgrade (Migrate)");
					}
					RunStatement("UPDATE " + QuotedName(One.Table) + " SET " + QuotedName(One.To) + " = " + QuotedName(One.From), "moving a renamed column");
				}
			}
			std::vector<FMovedColumn> EnsureTable(const std::string& Table, const std::vector<FColumnSpec>& ColumnList) override
			{
				KnownTypes.erase(Table); // its columns may change here
				const std::set<std::string> Have = ColumnNames(Table);
				std::vector<const FColumnSpec*> Missing;
				std::vector<FMovedColumn> Moved;
				for (const FColumnSpec& Column : ColumnList)
				{
					if (!Have.count(Column.Name))
					{
						Missing.push_back(&Column);
					}
					const auto Former = std::find_if(Column.Formerly.begin(), Column.Formerly.end(), [&](const std::string& Name)
					{ return Have.count(Name) != 0; });
					if (Former != Column.Formerly.end())
					{
						Moved.push_back({Table, *Former, Column.Name});
					}
				}
				if (!Have.empty() && Missing.empty() && Moved.empty()) // untested (never so; without "!Have.empty()"): what is there already is only left alone sooner, and no table is without columns
				{
					return Moved;
				}
				InTransaction([&]
				{
					if (Have.empty())
					{
						RunStatement("CREATE TABLE IF NOT EXISTS " + QuotedName(Table) + " (id bigserial PRIMARY KEY)", "creating a table");
					}
					for (const FColumnSpec* Column : Missing)
					{
						RunStatement("ALTER TABLE " + QuotedName(Table) + " ADD COLUMN IF NOT EXISTS " + QuotedName(Column->Name) + " " + Wire::SqlType(Column->Type, Column->Digits), "adding a column");
					}
					CopyRenamed(Moved);
				});
				return Moved;
			}

			// A value written into the text of a statement, for the one place parameters
			// cannot go: the definition of a rule.
			std::string QuotedValue(const FVal& Value)
			{
				switch (Value.Type)
				{
					case ST_BOOL:
						return Value.IntValue ? "TRUE" : "FALSE";
					case ST_INT:
					case ST_REF:
					case ST_FLOAT:
						return Wire::AsText(Value);
					case ST_DATE:
						return "'" + Wire::AsText(Value) + "'::date";
					case ST_DATETIME:
						return "'" + Wire::AsText(Value) + "'::timestamp";
					default:
					{
						char* Quoted = PQescapeLiteral(ServerConnection, Value.StringValue.data(), Value.StringValue.size());
						if (!Quoted)
						{
							throw FError("database error while writing a rule: " + Message());
						}
						std::string Text = Quoted;
						PQfreemem(Quoted);
						return Text;
					}
				}
			}
			std::string CheckSql(const std::vector<FStoreTerm>& Terms, const char* Joiner)
			{
				std::string Sql;
				for (const FStoreTerm& Term : Terms)
				{
					Sql += Sql.empty() ? "" : Joiner;
					if (Term.Group != FStoreTerm::Leaf)
					{
						const std::string Inner = CheckSql(Term.Parts, Term.Group == FStoreTerm::Any ? " OR " : " AND ");
						Sql += std::string(Term.Group == FStoreTerm::Not ? "NOT " : "") + "(" + (Inner.empty() ? (Term.Group == FStoreTerm::Any ? "FALSE" : "TRUE") : Inner) + ")";
						continue;
					}
					const std::string ColumnText = QuotedName(Term.Column);
					if (Term.OperatorCode == ST_IN || Term.OperatorCode == ST_NOT_IN)
					{
						std::string List;
						for (st_id Id : Term.Ids)
						{
							List += (List.empty() ? "" : ",") + std::to_string(Id);
						}
						Sql += List.empty() ? (Term.OperatorCode == ST_IN ? "FALSE" : "TRUE") : ColumnText + (Term.OperatorCode == ST_IN ? " IN (" : " NOT IN (") + List + ")";
						continue;
					}
					if (Term.Value.IsNull())
					{
						if (Term.OperatorCode != ST_EQ && Term.OperatorCode != ST_NE)
						{
							throw FError("a rule can compare with no value only with = or !=");
						}
						Sql += ColumnText + (Term.OperatorCode == ST_EQ ? " IS NULL" : " IS NOT NULL");
						continue;
					}
					const std::string ParameterText = QuotedValue(Term.Value);
					switch (Term.OperatorCode)
					{
						case ST_EQ:
							Sql += ColumnText + " = " + ParameterText;
							break;
						case ST_NE:
							Sql += ColumnText + " <> " + ParameterText;
							break;
						case ST_LT:
						case ST_LE:
						case ST_GT:
						case ST_GE:
							Sql += ColumnText + ComparisonSign(Term.OperatorCode) + ParameterText;
							break;
						case ST_LIKE:
							Sql += "strpos(" + ColumnText + ", " + ParameterText + ") > 0";
							break;
						case ST_ILIKE:
							Sql += "strpos(lower(" + ColumnText + "), lower(" + ParameterText + ")) > 0";
							break;
						default:
							throw FError("a rule cannot use this comparison");
					}
				}
				return Sql;
			}

			// What a rule says is kept beside it, as a comment: PostgreSQL writes rules in its own words, so what it
			// shows could not be compared. A rule of these that is missing is added, one that says something else
			// is made again, and one that is not among them goes: an app that left, or an earlier version, put it
			// there. A rule without such a comment was made by somebody else and is left alone, unless it has the
			// name of one of these.
			void EnsureConstraints(const std::string& Table, const std::vector<FStoreConstraint>& Rules) override
			{
				FParams Params;
				Params.Add(FVal::OfStr(QuotedName(Table)));
				const FQueryResult Result = RunPrepared("SELECT conname, obj_description(oid, 'pg_constraint') FROM pg_constraint WHERE conrelid = to_regclass($1) AND contype IN ('u', 'c')", Params,
				                                        "checking the rules of a table");
				const std::string Ours = "strata: ";
				std::map<std::string, std::string> Have;
				for (int Row = 0, RowCount = PQntuples(Result.get()); Row < RowCount; ++Row)
				{
					Have[PQgetvalue(Result.get(), Row, 0)] = PQgetvalue(Result.get(), Row, 1);
				}
				std::set<std::string> Wanted;
				for (const FStoreConstraint& Rule : Rules)
				{
					Wanted.insert(Rule.Name);
				}
				const std::string Alter = "ALTER TABLE " + QuotedName(Table);
				for (const auto& [Name, Says] : Have)
				{
					if (!Wanted.count(Name) && Says.rfind(Ours, 0) == 0)
					{
						InTransaction([&]
						{ RunStatement(Alter + " DROP CONSTRAINT " + QuotedName(Name), "taking a rule away"); });
					}
				}
				for (const FStoreConstraint& Rule : Rules)
				{
					std::string What;
					if (!Rule.Unique.empty())
					{
						for (const std::string& Column : Rule.Unique)
						{
							What += (What.empty() ? "UNIQUE (" : ", ") + QuotedName(Column);
						}
						What += ")";
					}
					else
					{
						const std::string Sql = CheckSql(Rule.Check, " AND ");
						What = "CHECK (" + (Sql.empty() ? std::string("TRUE") : Sql) + ")";
					}
					const auto Was = Have.find(Rule.Name);
					const std::string Said = Was == Have.end() ? std::string() : Was->second;
					if (Said == Ours + What)
					{
						continue;
					}
					const std::string Doing = "adding the rule \"" + Rule.Name + "\"";
					InTransaction([&]
					{
						if (Was != Have.end())
						{
							RunStatement(Alter + " DROP CONSTRAINT " + QuotedName(Rule.Name), Doing.c_str());
						}
						RunStatement(Alter + " ADD CONSTRAINT " + QuotedName(Rule.Name) + " " + What, Doing.c_str());
						RunStatement("COMMENT ON CONSTRAINT " + QuotedName(Rule.Name) + " ON " + QuotedName(Table) + " IS " + QuotedValue(FVal::OfStr(Ours + What)), Doing.c_str());
					});
				}
			}

			void DropReference(const std::string& Table, const std::string& Column) override
			{
				const std::string Name = (Table + "_" + Column + "_fkey").substr(0, 63); // as EnsureReference names it
				FParams Params;
				Params.Add(FVal::OfStr(Name));
				Params.Add(FVal::OfStr(QuotedName(Table)));
				if (PQntuples(RunPrepared("SELECT 1 FROM pg_constraint WHERE conname = $1 AND conrelid = to_regclass($2)", Params, "checking a link between tables").get()))
				{
					InTransaction([&]
					{ RunStatement("ALTER TABLE " + QuotedName(Table) + " DROP CONSTRAINT " + QuotedName(Name), "letting go of a link between tables"); });
				}
			}
			// A foreign key matching the field's delete rule. It is added without checking
			// rows that are already there, so old data never blocks an install.
			void EnsureReference(const std::string& Table, const std::string& Column, const std::string& Target, uint32_t Ondelete) override
			{
				std::string Name = Table + "_" + Column + "_fkey";
				if (Name.size() > 63)
				{
					Name.resize(63); // PostgreSQL's limit for a name
				}
				const char Want = Ondelete == ST_OD_CASCADE ? 'c' : (Ondelete == ST_OD_RESTRICT ? 'r' : 'n');
				FParams Params;
				Params.Add(FVal::OfStr(Name));
				Params.Add(FVal::OfStr(QuotedName(Table)));
				FQueryResult Have = RunPrepared("SELECT confdeltype FROM pg_constraint WHERE conname = $1 AND conrelid = to_regclass($2)", Params, "checking a link between tables");
				if (PQntuples(Have.get()) == 1 && PQgetvalue(Have.get(), 0, 0)[0] == Want)
				{
					return;
				}
				const char* Action = Want == 'c' ? "CASCADE" : (Want == 'r' ? "RESTRICT" : "SET NULL");
				InTransaction([&]
				{
					RunStatement("ALTER TABLE " + QuotedName(Table) + " DROP CONSTRAINT IF EXISTS " + QuotedName(Name), "linking two tables");
					RunStatement("ALTER TABLE " + QuotedName(Table) + " ADD CONSTRAINT " + QuotedName(Name) + " FOREIGN KEY (" + QuotedName(Column) + ") REFERENCES " +
					                 QuotedName(Target) + " (id) ON DELETE " + Action + " NOT VALID",
					             "linking two tables");
				});
			}

			// The type of each column of a table, as PostgreSQL writes it; asked once.
			std::unordered_map<std::string, std::unordered_map<std::string, std::string>> KnownTypes;
			const std::unordered_map<std::string, std::string>& ColumnTypes(const std::string& Table)
			{
				auto Found = KnownTypes.find(Table);
				if (Found != KnownTypes.end())
				{
					return Found->second;
				}
				FParams Params;
				Params.Add(FVal::OfStr(QuotedName(Table)));
				const bool bWas = bSending;
				bSending = true; // this question does not need the held rows sent first
				std::unordered_map<std::string, std::string> Types;
				try
				{
					FQueryResult Result = RunPrepared("SELECT attname, format_type(atttypid, atttypmod) FROM pg_attribute WHERE attrelid = to_regclass($1) AND attnum > 0 AND NOT attisdropped", Params,
					                                  "reading the columns of a table");
					for (int Row = 0, RowCount = PQntuples(Result.get()); Row < RowCount; ++Row)
					{
						Types[PQgetvalue(Result.get(), Row, 0)] = PQgetvalue(Result.get(), Row, 1);
					}
				}
				catch (...)
				{
					bSending = bWas;
					throw;
				}
				bSending = bWas;
				return KnownTypes.emplace(Table, std::move(Types)).first->second;
			}
			const std::string& TypeOf(const std::string& Table, const std::string& Column)
			{
				const auto& Types = ColumnTypes(Table);
				auto Found = Types.find(Column);
				if (Found == Types.end())
				{
					KnownTypes.erase(Table); // the table may have gained the column since
					const auto& Again = ColumnTypes(Table);
					Found = Again.find(Column);
					if (Found == Again.end())
					{
						throw FError("table '" + Table + "' has no column '" + Column + "'");
					}
				}
				return Found->second;
			}

			void UpdateRows(const std::string& Table, const std::vector<std::string>& Columns, const std::vector<st_id>& Ids, const std::vector<std::vector<FVal>>& Rows) override
			{
				if (Ids.empty() || Columns.empty())
				{
					return;
				}
				std::vector<st_id> Sent; // the others are still held: what they are given goes out with them
				std::vector<std::vector<FVal>> SentRows;
				for (size_t Index = 0; Index < Ids.size() && !Held.empty(); ++Index)
				{
					if (!PatchHeld(Table, Ids[Index], Columns, Rows[Index])) // untested (always so): it is then sent as well, with the same values
					{
						Sent.push_back(Ids[Index]);
						SentRows.push_back(Rows[Index]);
					}
				}
				if (!Held.empty() && Sent.size() < Ids.size()) // untested (never so): those that wait are then sent and changed there, which is only slower
				{
					return UpdateRows(Table, Columns, Sent, SentRows);
				}
				FParams Params;
				Params.AddIds(Ids);
				std::string Sets, Names = "id", Arrays = "$1::bigint[]";
				for (size_t Column = 0; Column < Columns.size(); ++Column)
				{
					const std::string Alias = "c" + std::to_string(Column);
					const std::string Type = TypeOf(Table, Columns[Column]);
					Params.AddColumn(Rows, 0, Rows.size(), Column);
					Sets += (Sets.empty() ? "" : ", ") + QuotedName(Columns[Column]) + " = v." + Alias + "::" + Type;
					Names += ", " + Alias;
					Arrays += ", $" + std::to_string(Column + 2) + "::text[]";
				}
				RunPrepared("UPDATE " + QuotedName(Table) + " t SET " + Sets + " FROM unnest(" + Arrays + ") AS v(" + Names + ") WHERE t.id = v.id", Params, "storing values");
			}

			void SearchRead(const std::string& Table, const std::vector<FStoreTerm>& Terms, const FStorePage& Page, const std::vector<std::string>& ColumnList, std::vector<st_id>& Ids,
			                std::vector<std::vector<FVal>>& Rows) override
			{
				FParams Params;
				const std::string Sql = FSearchText(ServerConnection, Table, Terms, Params).Records(Page, ColumnList);
				FQueryResult Result = RunPrepared(Sql, Params, "searching", true);
				const int RowCount = PQntuples(Result.get());
				Ids.clear();
				Rows.clear();
				Ids.reserve(static_cast<size_t>(RowCount));
				Rows.reserve(static_cast<size_t>(RowCount));
				for (int Row = 0; Row < RowCount; ++Row)
				{
					Ids.push_back(IdAt(Result, Row));
					std::vector<FVal> Line;
					Line.reserve(ColumnList.size());
					for (size_t Column = 0; Column < ColumnList.size(); ++Column)
					{
						Line.push_back(Value(Result.get(), Row, static_cast<int>(Column + 1)));
					}
					Rows.push_back(std::move(Line));
				}
			}

			// ---- rows held back, to go out many to a statement ----

			struct FHeld
			{
				std::string Table, Shape; // the columns, as one text
				std::vector<std::string> Columns;
				std::vector<std::vector<FVal>> Rows; // the id first
			};
			struct FHeldLinks
			{
				FRelSpec RelationTable;
				std::vector<st_id> FirstIds, SecondIds; // side by side
			};
			std::vector<FHeld> Held;
			std::unordered_map<std::string, std::unordered_map<st_id, std::pair<size_t, size_t>>> HeldAt; // table, id: its group and its row in that
			std::vector<FHeldLinks> HeldLinks;                                                            // sent after the rows: they are what is linked
			std::unordered_map<std::string, std::vector<st_id>> SpareIds;                                 // ids taken from a table's sequence ahead of use
			std::unordered_map<std::string, uint32_t> NextBlock;
			int BatchDepth = 0;
			bool bSending = false;
			static constexpr size_t MostHeld = 20000, CopyFrom = 50; // rows: sent at the latest with so many; from so many by COPY

			void BeginBatch() override
			{
				++BatchDepth;
			}
			void EndBatch(bool bKeep) override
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
						SendHeld();
					}
					else
					{
						ForgetHeld();
					}
				}
			}
			void ForgetHeld()
			{
				Held.clear();
				HeldAt.clear();
				HeldLinks.clear();
			}
			// Changes a row that has not been sent yet. False: there is none, or it does not carry all of the columns.
			bool PatchHeld(const std::string& Table, st_id Id, const std::vector<std::string>& Columns, const std::vector<FVal>& Values)
			{
				const std::unordered_map<st_id, std::pair<size_t, size_t>>& Rows = HeldAt[Table];
				const auto At = Rows.find(Id);
				if (At == Rows.end()) // untested (always so): the rows are then sent and changed in the database, which is only slower
				{
					return false;
				}
				FHeld& Group = Held[At->second.first];
				std::vector<size_t> Places; // beside Columns; the id is the row's first value
				for (const std::string& Column : Columns)
				{
					const auto Found = std::find(Group.Columns.begin(), Group.Columns.end(), Column);
					if (Found == Group.Columns.end()) // untested: a held row carries every stored column of its model
					{
						return false; // untested: a held row carries every stored column of its model
					}
					Places.push_back(static_cast<size_t>(Found - Group.Columns.begin()) + 1);
				}
				for (const FVal& Value : Values)
				{ // a link to a row that goes out after this one: both have to be there first
					for (const auto& [OtherTable, Others] : HeldAt)
					{
						const auto Linked = Value.Type == ST_REF ? Others.find(Value.IntValue) : Others.end();
						const size_t LinkedGroup = Linked == Others.end() ? 0 : Linked->second.first;
						if (LinkedGroup > At->second.first) // untested (always so; > as >=): the rows are then sent and changed in the database, which is only slower
						{
							return false;
						}
					}
				}
				for (size_t Index = 0; Index < Places.size(); ++Index)
				{
					Group.Rows[At->second.second][Places[Index]] = Values[Index];
				}
				return true;
			}
			// Ids are taken for one transaction: kept longer, a record made tomorrow could get a lower one
			// than those others made today, and "the newest first" is the order of the ids.
			void ForgetSpareIds()
			{
				SpareIds.clear();
				NextBlock.clear();
			}
			st_id NextId(const std::string& Table)
			{
				std::vector<st_id>& Spare = SpareIds[Table];
				if (Spare.empty())
				{
					uint32_t& Block = NextBlock[Table];
					Block = Block ? std::min<uint32_t>(Block * 2, 2048) : 8;
					FParams Params;
					Params.Add(FVal::OfStr(QuotedName(Table)));
					Params.Add(FVal::OfInt(Block));
					const bool bWas = bSending;
					bSending = true; // this question must not send the held rows first
					try
					{
						FQueryResult Result = RunPrepared("SELECT nextval(pg_get_serial_sequence($1, 'id')) FROM generate_series(1, $2::int)", Params, "taking record ids");
						for (int Row = PQntuples(Result.get()) - 1; Row >= 0; --Row)
						{
							Spare.push_back(std::strtoll(PQgetvalue(Result.get(), Row, 0), nullptr, 10));
						}
					}
					catch (...)
					{
						bSending = bWas;
						throw;
					}
					bSending = bWas;
				}
				const st_id Id = Spare.back();
				Spare.pop_back();
				return Id;
			}
			// Every statement first sends the rows still held, so it sees them.
			void SendHeld()
			{
				if ((Held.empty() && HeldLinks.empty()) || bSending) // untested: with nothing held nothing is sent; what is sent was taken out of what is held
				{
					return;
				}
				bSending = true;
				const std::vector<FHeld> Work = std::move(Held);
				const std::vector<FHeldLinks> Links = std::move(HeldLinks);
				ForgetHeld();
				try
				{
					for (const FHeld& Group : Work)
					{
						if (Group.Rows.size() < CopyFrom || !CopyRows(Group)) // untested: the two ways put in the same rows, at different speeds
						{
							InsertRows(Group);
						}
					}
					for (const FHeldLinks& Group : Links)
					{
						FParams Params;
						Params.AddIds(Group.FirstIds);
						Params.AddIds(Group.SecondIds);
						RunPrepared("INSERT INTO " + QuotedName(Group.RelationTable.Table) + " (" + QuotedName(Group.RelationTable.HolderColumn) + ", " + QuotedName(Group.RelationTable.LinkedColumn) + ") SELECT * FROM unnest($1::bigint[], $2::bigint[]) ON CONFLICT DO NOTHING",
						            Params, "adding links");
					}
				}
				catch (...)
				{
					bSending = false;
					throw;
				}
				bSending = false;
			}
			// The columns of a held group, the id first, as a statement names them.
			std::string NamesOf(const FHeld& Group) const
			{
				std::string Names = "id";
				for (const std::string& Column : Group.Columns)
				{
					Names += "," + QuotedName(Column);
				}
				return Names;
			}
			// A few rows: one statement that stays prepared. Each column travels as one array, so the
			// statement is the same whatever the number of rows.
			void InsertRows(const FHeld& Group)
			{
				const size_t Width = Group.Columns.size() + 1;
				std::string Select = "v.c0::bigint", Aliases = "c0", Arrays = "$1::text[]";
				for (size_t Column = 1; Column < Width; ++Column)
				{
					const std::string Alias = "c" + std::to_string(Column);
					Select += ", v." + Alias + "::" + TypeOf(Group.Table, Group.Columns[Column - 1]);
					Aliases += ", " + Alias;
					Arrays += ", $" + std::to_string(Column + 1) + "::text[]";
				}
				FParams Params;
				for (size_t Column = 0; Column < Width; ++Column)
				{
					Params.AddColumn(Group.Rows, 0, Group.Rows.size(), Column);
				}
				RunPrepared("INSERT INTO " + QuotedName(Group.Table) + " (" + NamesOf(Group) + ") SELECT " + Select + " FROM unnest(" + Arrays + ") AS v(" + Aliases + ")", Params, "inserting records");
			}
			// Many rows: PostgreSQL's fast road for loading a table, COPY in binary form. Measured with
			// 300,000 tasks, ten indexes on the table: 12 s, against 16.5 s for COPY in text form.
			// False: a column or a value has no binary form here, and nothing was sent.
			bool CopyRows(const FHeld& Group)
			{
				std::vector<Wire::EForm> Forms{Wire::EForm::Int8};
				for (const std::string& Column : Group.Columns)
				{
					Forms.push_back(Wire::FormOf(TypeOf(Group.Table, Column)));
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
				const FQueryResult Ready(PQexec(ServerConnection, ("COPY " + QuotedName(Group.Table) + " (" + NamesOf(Group) + ") FROM STDIN (FORMAT binary)").c_str()));
				if (PQresultStatus(Ready.get()) != PGRES_COPY_IN)
				{
					Check(Ready, "inserting records");
				}
				constexpr size_t Piece = size_t(1) << 20;
				bool bSent = true;
				for (size_t At = 0; bSent && At < Data.size(); At += Piece)
				{
					bSent = PQputCopyData(ServerConnection, Data.data() + At, static_cast<int>(std::min(Piece, Data.size() - At))) == 1;
				}
				bSent = PQputCopyEnd(ServerConnection, nullptr) == 1 && bSent; // untested: only when the connection breaks
				const FQueryResult Done(PQgetResult(ServerConnection));
				const FQueryResult Nothing(PQgetResult(ServerConnection)); // the end of the answer: the connection is free again
				if (!bSent)                                                // untested (never so): only when the connection breaks
				{
					throw FError("database error while inserting records: " + Message()); // untested: the connection broke
				}
				Check(Done, "inserting records");
				return true;
			}

			st_id Insert(const std::string& Table, const FRow& Row, const FInsertHint& Hint) override
			{
				if ((BatchDepth > 0 || Hint.bCertain) && !Row.empty()) // untested (never so; without "BatchDepth > 0"; without "Hint.bCertain"; without "!Row.empty()"): the row then goes by the other way, at another speed
				{
					const st_id Id = NextId(Table);
					std::string Shape;
					for (const auto& [Key, Value] : Row)
					{
						Shape += Key;
						Shape += ',';
					}
					// It joins the rows of its table, unless something it links to is held after those:
					// orders and their lines made in turn go out as two groups, not as thousands.
					size_t At = Held.size();
					for (size_t Back = Held.size(); Back-- > 0;) // untested: only more groups, so slower
					{
						if (Held[Back].Table == Table && Held[Back].Shape == Shape) // untested (never so): only more groups, so slower
						{
							At = Back; // untested: only more groups, so slower
							break;
						}
						if (std::find(Hint.Links.begin(), Hint.Links.end(), Held[Back].Table) != Hint.Links.end()) // untested (always so): only more groups, so slower
						{
							break;
						}
					}
					if (At == Held.size()) // untested (always so): only more groups, so slower
					{
						FHeld Group;
						Group.Table = Table;
						Group.Shape = Shape;
						for (const auto& [Key, Value] : Row)
						{
							Group.Columns.push_back(Key);
						}
						Held.push_back(std::move(Group));
					}
					std::vector<FVal> Line;
					Line.reserve(Row.size() + 1);
					Line.push_back(FVal::OfInt(Id));
					for (const auto& [Key, Value] : Row)
					{
						Line.push_back(Value);
					}
					HeldAt[Table][Id] = {At, Held[At].Rows.size()};
					Held[At].Rows.push_back(std::move(Line));
					if (Held[At].Rows.size() >= MostHeld) // untested: how much memory is used meanwhile, and nothing else
					{
						SendHeld();
					}
					return Id;
				}
				const auto Spare = SpareIds.find(Table);
				if (Spare != SpareIds.end() && !Spare->second.empty()) // untested (without "!Spare->second.empty()"): more ids are then taken ahead, the next ones
				{                                                      // ids were taken ahead: the next one of those, so that they rise in the order of creation
					const st_id Id = NextId(Table);
					InsertAt(Table, Id, Row);
					return Id;
				}
				std::string Sql = "INSERT INTO " + QuotedName(Table);
				FParams Params;
				if (Row.empty())
				{
					Sql += " DEFAULT VALUES";
				}
				else
				{
					std::string Names, Marks;
					for (const auto& [Key, Value] : Row)
					{
						Params.Add(Value);
						Names += (Names.empty() ? "" : ",") + QuotedName(Key);
						Marks += (Marks.empty() ? "$" : ",$") + std::to_string(Params.Count());
					}
					Sql += " (" + Names + ") VALUES (" + Marks + ")";
				}
				FQueryResult Result = RunPrepared(Sql + " RETURNING id", Params, "inserting a record");
				return std::strtoll(PQgetvalue(Result.get(), 0, 0), nullptr, 10);
			}

			void InsertAt(const std::string& Table, st_id Id, const FRow& Row) override
			{
				FParams Params;
				Params.Add(FVal::OfInt(Id));
				std::string Names = "id", Marks = "$1";
				for (const auto& [Key, Value] : Row)
				{
					Params.Add(Value);
					Names += "," + QuotedName(Key);
					Marks += ",$" + std::to_string(Params.Count());
				}
				RunPrepared("INSERT INTO " + QuotedName(Table) + " (" + Names + ") VALUES (" + Marks + ")", Params, "inserting a record");
			}

			void Update(const std::string& Table, const std::vector<st_id>& Ids, const FRow& Vals) override
			{
				if (Vals.empty() || Ids.empty())
				{
					return;
				}
				std::string Sql = "UPDATE " + QuotedName(Table) + " SET ";
				FParams Params;
				for (const auto& [Key, Value] : Vals)
				{
					Params.Add(Value);
					Sql += (Params.Count() > 1 ? "," : "") + QuotedName(Key) + "=$" + std::to_string(Params.Count());
				}
				Params.AddIds(Ids);
				RunPrepared(Sql + " WHERE id = ANY($" + std::to_string(Params.Count()) + "::bigint[])", Params, "updating records");
			}

			void Remove(const std::string& Table, const std::vector<st_id>& Ids) override
			{
				if (Ids.empty())
				{
					return;
				}
				FParams Params;
				Params.AddIds(Ids);
				RunPrepared("DELETE FROM " + QuotedName(Table) + " WHERE id = ANY($1::bigint[])", Params, "deleting records");
			}

			std::vector<std::vector<FVal>> Read(const std::string& Table, const std::vector<st_id>& Ids,
			                                    const std::vector<std::string>& ColumnList) override
			{
				std::vector<std::vector<FVal>> Out(Ids.size());
				if (Ids.empty())
				{
					return Out;
				}
				std::string Sql = "SELECT id";
				for (const std::string& Column : ColumnList)
				{
					Sql += "," + QuotedName(Column);
				}
				FParams Params;
				Params.AddIds(Ids);
				FQueryResult Result = RunPrepared(Sql + " FROM " + QuotedName(Table) + " WHERE id = ANY($1::bigint[])", Params, "reading records", true);

				// speed: each row is built as a vector of its own, to be copied into the cache's columns
				// after. Filling the columns straight from the answer would save an allocation or two per
				// row: this is the path of every read in a loop.
				std::vector<std::pair<st_id, size_t>> Where; // in the order of the ids; an id may be asked for more than once
				Where.reserve(Ids.size());
				for (size_t Index = 0; Index < Ids.size(); ++Index)
				{
					Where.emplace_back(Ids[Index], Index);
				}
				std::sort(Where.begin(), Where.end());
				for (int Row = 0, RowCount = PQntuples(Result.get()); Row < RowCount; ++Row)
				{
					const st_id Id = IdAt(Result, Row);
					for (auto At = std::lower_bound(Where.begin(), Where.end(), std::pair(Id, size_t(0))); At != Where.end() && At->first == Id; ++At)
					{
						const size_t Index = At->second;
						Out[Index].reserve(std::max<size_t>(ColumnList.size(), 1));
						for (size_t Count = 0; Count < ColumnList.size(); ++Count)
						{
							Out[Index].push_back(Value(Result.get(), Row, static_cast<int>(Count + 1)));
						}
						if (ColumnList.empty())
						{
							Out[Index].push_back(FVal{});
						}
					}
				}
				return Out;
			}

			std::vector<st_id> Search(const std::string& Table, const std::vector<FStoreTerm>& Terms, const FStorePage& Page) override
			{
				FParams Params;
				const std::string Sql = FSearchText(ServerConnection, Table, Terms, Params).Records(Page, {});
				FQueryResult Result = RunPrepared(Sql, Params, "searching", true);
				std::vector<st_id> Out;
				Out.reserve(static_cast<size_t>(PQntuples(Result.get())));
				for (int Row = 0, RowCount = PQntuples(Result.get()); Row < RowCount; ++Row)
				{
					Out.push_back(IdAt(Result, Row));
				}
				return Out;
			}

			std::vector<std::vector<FVal>> Group(const std::string& Table, const std::vector<FStoreTerm>& Terms, const std::vector<FStoreGroup>& By,
			                                     const std::vector<FStoreAggregate>& Aggregates, const FStorePage& Page) override
			{
				FParams Params;
				const std::string Sql = FSearchText(ServerConnection, Table, Terms, Params).Totals(By, Aggregates, Page);
				FQueryResult Result = RunPrepared(Sql, Params, "working out totals");
				const int Width = static_cast<int>(By.size() + Aggregates.size());
				std::vector<std::vector<FVal>> Out;
				for (int Row = 0, RowCount = PQntuples(Result.get()); Row < RowCount; ++Row)
				{
					std::vector<FVal> Line;
					for (int Column = 0; Column < Width; ++Column)
					{
						Line.push_back(Value(Result.get(), Row, Column));
					}
					Out.push_back(std::move(Line));
				}
				return Out;
			}

			int64_t Count(const std::string& Table, const std::vector<FStoreTerm>& Terms, uint32_t Most) override
			{
				FParams Params;
				const std::string Sql = FSearchText(ServerConnection, Table, Terms, Params).Count(Most);
				FQueryResult Result = RunPrepared(Sql, Params, "counting");
				return std::strtoll(PQgetvalue(Result.get(), 0, 0), nullptr, 10);
			}

			// Where the part of PostgreSQL that indexes any part of a text is (pg_trgm: it comes with the server and is
			// switched on per database), as "schema". Empty when the server has not got it: searches then go through the table.
			std::string AnyPartSchema()
			{
				constexpr const char* Where = "SELECT n.nspname FROM pg_extension e JOIN pg_namespace n ON n.oid = e.extnamespace WHERE e.extname = 'pg_trgm'";
				FQueryResult Found = RunPrepared(Where, FParams{}, "looking for the text index");
				if (!PQntuples(Found.get())) // untested (never so): it is switched on once per database, by whichever test comes first
				{
					PQclear(PQexec(ServerConnection, "CREATE EXTENSION IF NOT EXISTS pg_trgm SCHEMA public")); // untested: refused where it is not there, not allowed or just being made by another server
					Found = RunPrepared(Where, FParams{}, "looking for the text index");
				}
				return PQntuples(Found.get()) ? PQgetvalue(Found.get(), 0, 0) : "";
			}

			void EnsureIndex(const std::string& Table, const std::string& Column, bool bAnyPart) override
			{
				const std::string Ending = bAnyPart ? "_part_idx" : "_idx";
				std::string Name = Table + "_" + Column;
				// untested: PostgreSQL cuts a longer name itself, its ending as well, and only the speed differs
				Name.resize(std::min(Name.size(), 63 - Ending.size()));
				Name += Ending;
				FParams Params;
				Params.Add(FVal::OfStr(QuotedName(Name)));
				// untested (always so): making one that is there changes nothing, it only waits for whoever writes to the table
				if (PQgetisnull(RunPrepared("SELECT to_regclass($1::text)", Params, "looking for an index").get(), 0, 0))
				{ // asked first: making one waits for whoever writes to the table, also when it is there already
					const std::string Kept = bAnyPart ? AnyPartSchema() : "";
					if (bAnyPart && Kept.empty())
					{
						return; // untested: only the server it runs on decides it, and only the speed differs
					}
					InTransaction([&]
					{
						RunStatement("CREATE INDEX IF NOT EXISTS " + QuotedName(Name) + " ON " + QuotedName(Table) + (bAnyPart ? " USING gin (" : " (") + QuotedName(Column) + (bAnyPart ? " " + QuotedName(Kept) + ".gin_trgm_ops)" : ")"),
						             "indexing a column");
					});
				}
			}

			static FIdPairs ReadPairs(const FQueryResult& Result)
			{
				FIdPairs Out;
				for (int Row = 0, RowCount = PQntuples(Result.get()); Row < RowCount; ++Row)
				{
					Out.emplace_back(IdAt(Result, Row, 0), IdAt(Result, Row, 1));
				}
				return Out;
			}

			// A relation table that is there already must have exactly the two columns
			// named, in either order (the other side ensures it too); anything else is refused.
			void EnsureRelation(const FRelSpec& RelationTable) override
			{
				const std::set<std::string> Have = ColumnNames(RelationTable.Table);
				if (!Have.empty())
				{
					if (Have != std::set<std::string>{RelationTable.HolderColumn, RelationTable.LinkedColumn})
					{
						std::string Listed;
						for (const std::string& Column : Have)
						{
							Listed += (Listed.empty() ? "" : ", ") + Column;
						}
						throw FError(RelationMismatch(RelationTable, Listed));
					}
					return;
				}
				const std::string Text = QuotedName(RelationTable.Table), FirstColumn = QuotedName(RelationTable.HolderColumn), SecondColumn = QuotedName(RelationTable.LinkedColumn);
				InTransaction([&]
				{
					RunStatement("CREATE TABLE IF NOT EXISTS " + Text + " (" + FirstColumn + " bigint NOT NULL, " + SecondColumn + " bigint NOT NULL, PRIMARY KEY (" + FirstColumn + ", " + SecondColumn + "))",
					             "creating a relation table");
					RunStatement("CREATE INDEX IF NOT EXISTS " + QuotedName(RelationTable.Table + "_" + RelationTable.LinkedColumn + "_idx") + " ON " + Text + " (" + SecondColumn + ")", "indexing a relation table");
				});
			}

			FIdPairs RelRead(const FRelSpec& RelationTable, const std::vector<st_id>& FirstIds) override
			{
				if (FirstIds.empty())
				{
					return {};
				}
				const std::string FirstColumn = QuotedName(RelationTable.HolderColumn), SecondColumn = QuotedName(RelationTable.LinkedColumn);
				FParams Params;
				Params.AddIds(FirstIds);
				return ReadPairs(RunPrepared("SELECT " + FirstColumn + ", " + SecondColumn + " FROM " + QuotedName(RelationTable.Table) + " WHERE " + FirstColumn + " = ANY($1::bigint[]) ORDER BY 1, 2", Params,
				                             "reading links", true));
			}

			void RelAdd(const FRelSpec& RelationTable, st_id FirstId, const std::vector<st_id>& SecondIds, bool bCertain) override
			{
				if (SecondIds.empty())
				{
					return;
				}
				if (BatchDepth > 0 || bCertain) // untested: the links go at once or later, and are the same
				{
					auto Group = std::find_if(HeldLinks.begin(), HeldLinks.end(), [&](const FHeldLinks& One)
					{ return One.RelationTable.Table == RelationTable.Table && One.RelationTable.HolderColumn == RelationTable.HolderColumn; }); // untested (never so): only more groups, so slower
					if (Group == HeldLinks.end())                                                                                                // untested (always so): only more groups, so slower
					{
						Group = HeldLinks.insert(Group, FHeldLinks{RelationTable, {}, {}});
					}
					Group->FirstIds.insert(Group->FirstIds.end(), SecondIds.size(), FirstId);
					Group->SecondIds.insert(Group->SecondIds.end(), SecondIds.begin(), SecondIds.end());
					return;
				}
				FParams Params;
				Params.Add(FVal::OfInt(FirstId));
				Params.AddIds(SecondIds);
				RunPrepared("INSERT INTO " + QuotedName(RelationTable.Table) + " (" + QuotedName(RelationTable.HolderColumn) + ", " + QuotedName(RelationTable.LinkedColumn) +
				                ") SELECT $1::bigint, unnest($2::bigint[]) ON CONFLICT DO NOTHING",
				            Params, "adding links");
			}

			void RelRemove(const FRelSpec& RelationTable, const std::vector<st_id>& FirstIds, const std::vector<st_id>* SecondIds) override
			{
				if (FirstIds.empty() || (SecondIds && SecondIds->empty()))
				{
					return;
				}
				FParams Params;
				Params.AddIds(FirstIds);
				std::string Sql = "DELETE FROM " + QuotedName(RelationTable.Table) + " WHERE " + QuotedName(RelationTable.HolderColumn) + " = ANY($1::bigint[])";
				if (SecondIds)
				{
					Params.AddIds(*SecondIds);
					Sql += " AND " + QuotedName(RelationTable.LinkedColumn) + " = ANY($2::bigint[])";
				}
				RunPrepared(Sql, Params, "removing links");
			}

			FIdPairs Children(const std::string& Table, const std::string& Column, const std::vector<st_id>& Parents) override
			{
				if (Parents.empty())
				{
					return {};
				}
				const std::string ColumnText = QuotedName(Column);
				FParams Params;
				Params.AddIds(Parents);
				return ReadPairs(RunPrepared("SELECT " + ColumnText + ", id FROM " + QuotedName(Table) + " WHERE " + ColumnText + " = ANY($1::bigint[]) ORDER BY 1, 2", Params,
				                             "listing related records", true));
			}

			void LockRow(const std::string& Table, st_id Id) override
			{
				FParams Params;
				Params.Add(FVal::OfInt(Id));
				// Rows that only refer to this one can still be added by others ("no key").
				RunPrepared("SELECT id FROM " + QuotedName(Table) + " WHERE id = $1::bigint FOR NO KEY UPDATE", Params, "locking a record");
			}

			int64_t Increment(const std::string& Table, const std::string& Column, st_id Id, int64_t By) override
			{
				const std::string ColumnText = QuotedName(Column);
				FParams Params;
				Params.Add(FVal::OfInt(By));
				Params.Add(FVal::OfInt(Id));
				// The row stays locked until the transaction ends: numbers are given out in order, with no gaps.
				FQueryResult Result = RunPrepared("UPDATE " + QuotedName(Table) + " SET " + ColumnText + " = COALESCE(" + ColumnText + ", 0) + $1::bigint WHERE id = $2::bigint RETURNING " + ColumnText + " - $1::bigint", Params,
				                                  "taking the next number");
				if (PQntuples(Result.get()) == 0)
				{
					throw FError("the record does not exist");
				}
				return std::strtoll(PQgetvalue(Result.get(), 0, 0), nullptr, 10);
			}

			// A change is noted as the number of its transaction, as a part of it: nobody sees the one without the other.
			// Those before it go, so that there is nearly always one row to read; one that another is just letting go of
			// is left, and nobody waits. A number never comes back, so the rows are never again what they were.
			void EnsureWatched(const std::vector<FWatchedTable>& Tables) override
			{
				for (const FWatchedTable& One : Tables)
				{
					std::set<std::string> Want(One.Columns.begin(), One.Columns.end());
					FParams Params;
					Params.Add(FVal::OfStr(QuotedName(One.Table)));
					const FQueryResult Have = RunPrepared("SELECT a.attname FROM pg_trigger t LEFT JOIN pg_attribute a ON a.attrelid = t.tgrelid AND a.attnum = ANY(t.tgattr) WHERE t.tgrelid = to_regclass($1) AND t.tgname = 'strata_change'", Params,
					                                      "checking what is noted of a table");
					std::set<std::string> There;
					for (int Row = 0; Row < PQntuples(Have.get()); ++Row)
					{
						if (!PQgetisnull(Have.get(), Row, 0))
						{
							There.insert(PQgetvalue(Have.get(), Row, 0));
						}
					}
					if (PQntuples(Have.get()) > 0 && There == Want)
					{
						continue;
					}
					std::string Columns;
					for (const std::string& Column : Want)
					{
						Columns += (Columns.empty() ? " OF " : ", ") + QuotedName(Column);
					}
					InTransaction([&]
					{
						RunStatement("DROP TRIGGER IF EXISTS strata_change ON " + QuotedName(One.Table), "having changes noted");
						RunStatement("CREATE TRIGGER strata_change AFTER INSERT OR DELETE OR TRUNCATE OR UPDATE" + Columns + " ON " + QuotedName(One.Table) + " FOR EACH STATEMENT EXECUTE FUNCTION strata_note_change()", "having changes noted");
					});
				}
			}
			std::string ChangesNoted() override
			{
				return Noted;
			}

			std::vector<std::string> LoadApps() override
			{
				FQueryResult Result = RunPrepared("SELECT name FROM strata_app ORDER BY name", FParams{}, "reading the installed apps");
				std::vector<std::string> Out;
				for (int Row = 0, RowCount = PQntuples(Result.get()); Row < RowCount; ++Row)
				{
					Out.emplace_back(PQgetvalue(Result.get(), Row, 0));
				}
				return Out;
			}

			void SaveApps(const std::set<std::string>& Apps) override
			{
				InTransaction([&]
				{
					RunStatement("DELETE FROM strata_app", "recording the installed apps");
					for (const std::string& AppName : Apps)
					{
						FParams Params;
						Params.Add(FVal::OfStr(AppName));
						RunPrepared("INSERT INTO strata_app (name) VALUES ($1)", Params, "recording the installed apps");
					}
				});
			}
		};

	} // namespace

	std::unique_ptr<IStore> MakePostgresStore(const std::string& Conninfo, const std::string& Schema)
	{
		return std::make_unique<FPgStore>(Conninfo, Schema, true);
	}

} // namespace Strata::Core

#endif
