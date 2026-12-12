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

#	include "PostgresWire.h"

#	include <libpq-fe.h>

#	include <charconv>
#	include <cstdio>
#	include <cstdlib>

namespace Strata::Core
{

	namespace
	{

		struct FClearResult
		{
			void operator()(PGresult* Result) const
			{
				PQclear(Result);
			}
		};
		using FRes = std::unique_ptr<PGresult, FClearResult>;

		// PostgreSQL's ids for the column types this store reads back.
		constexpr Oid OidBool = 16, OidBytea = 17, OidInt8 = 20, OidInt2 = 21, OidInt4 = 23, OidFloat4 = 700, OidFloat8 = 701, OidDate = 1082,
					  OidTimestamp = 1114, OidTimestampTz = 1184, OidNumeric = 1700, OidJsonb = 3802;

		// The column types Odoo itself uses, so a table reads the same from either side.
		const char* SqlType(uint32_t Ftype, int Digits = -1)
		{
			switch (Ftype)
			{
				case ST_F_BOOL:
					return "boolean";
				case ST_F_INT:
				case ST_F_MANY2ONE:
					return "bigint";
				case ST_F_FLOAT:
					return Digits >= 0 ? "numeric" : "double precision";
				case ST_F_MONETARY:
					return "numeric";
				case ST_F_DATE:
					return "date";
				case ST_F_DATETIME:
					return "timestamp";
				case ST_F_BINARY:
					return "bytea";
				case ST_F_JSON:
					return "jsonb";
				default:
					return "text";
			}
		}

		// Statement parameters in text form. The server works out each one's type
		// from the column it is compared with or stored in.
		// A value in the text form PostgreSQL reads; not for null.
		std::string AsText(const FVal& Value)
		{
			switch (Value.Type)
			{
				case ST_BOOL:
					return Value.IntValue ? "t" : "f";
				case ST_INT:
				case ST_REF:
					return std::to_string(Value.IntValue);
				case ST_FLOAT:
				{ // the shortest text that names this very number: 0.1 is kept as 0.1 in a numeric column
					char Buf[40];
					return std::string(Buf, std::to_chars(Buf, Buf + sizeof Buf, Value.FloatValue).ptr);
				}
				case ST_DATE:
					return FDateValue{Value.IntValue}.ToString();
				case ST_DATETIME:
					return FDatetimeValue{Value.IntValue}.ToString();
				case ST_BYTES:
				{ // bytea reads its bytes as hexadecimal after "\x"
					return "\\x" + Crypto::Hex(Value.StringValue);
				}
				default:
					return Value.StringValue;
			}
		}

		struct FParams
		{
			std::deque<std::string> Texts;
			std::vector<const char*> Ptr;
			std::vector<int> Length, Format; // beside Ptr; 1: in binary form, and only then does the length count

			void Push(std::string Str, bool bBinary = false)
			{
				Texts.push_back(std::move(Str));
				Ptr.push_back(Texts.back().c_str());
				Length.push_back(static_cast<int>(Texts.back().size()));
				Format.push_back(bBinary);
			}
			void Add(const FVal& Value)
			{
				if (Value.IsNull())
				{
					Ptr.push_back(nullptr);
					Length.push_back(0);
					Format.push_back(0);
				}
				else
				{
					Push(AsText(Value));
				}
			}
			// Values as a text[] literal: `ValueAt` gives each.
			template <class FValueAt>
			void AddList(size_t Number, const FValueAt& ValueAt)
			{
				std::string Text = "{";
				for (size_t Index = 0; Index < Number; ++Index)
				{
					if (Index)
					{
						Text += ',';
					}
					const FVal& Value = ValueAt(Index);
					if (Value.IsNull())
					{
						Text += "NULL";
						continue;
					}
					Text += '"';
					for (char Ch : AsText(Value))
					{
						if (Ch == '"' || Ch == '\\')
						{
							Text += '\\';
						}
						Text += Ch;
					}
					Text += '"';
				}
				Text += "}";
				Push(std::move(Text));
			}
			// One column of a table of values.
			void AddColumn(const std::vector<std::vector<FVal>>& Rows, size_t From, size_t Number, size_t Column)
			{
				AddList(Number, [&](size_t Index) -> const FVal&
				{ return Rows[From + Index][Column]; });
			}
			void AddIds(const std::vector<st_id>& Ids)
			{ // a bigint[]
				Push(Wire::Ids(Ids), true);
			}
			int Count() const
			{
				return static_cast<int>(Ptr.size());
			}
		};

		struct FPgStore final : IStore
		{
			PGconn* Conn = nullptr;
			const std::string Conninfo, Schema;                    // kept to open further connections; never shown to anyone
			std::unordered_map<std::string, std::string> Prepared; // statement text -> server-side name

			// `First` is the connection that opens the database; it creates what Strata itself needs.
			FPgStore(const std::string& Settings, const std::string& InSchema, bool bFirst)
				: Conninfo(Settings), Schema(InSchema)
			{
				Conn = PQconnectdb(Conninfo.c_str());
				if (PQstatus(Conn) != CONNECTION_OK)
				{
					std::string Why = Message();
					PQfinish(Conn);
					throw FError("could not connect to PostgreSQL: " + Why);
				}
				try
				{
					Run("SET client_min_messages TO warning", "preparing the connection");
					if (!Schema.empty())
					{
						if (bFirst)
						{
							Run("CREATE SCHEMA IF NOT EXISTS " + Ident(Schema), "creating the schema");
						}
						// The schema also names the connection in pg_stat_activity: whoever looks after the server sees whose it is.
						Run("SET search_path TO " + Ident(Schema) + "; SET application_name TO " + Ident("strata:" + Schema), "selecting the schema");
					}
					if (bFirst)
					{
						Run("CREATE TABLE IF NOT EXISTS strata_app (name text PRIMARY KEY)", "preparing the database");
					}
				}
				catch (...)
				{
					PQfinish(Conn);
					throw;
				}
			}

			~FPgStore() override
			{
				PQfinish(Conn);
			}

			std::unique_ptr<IStore> Connect() override
			{
				return std::make_unique<FPgStore>(Conninfo, Schema, false);
			}
			void Begin() override
			{
				Run("BEGIN", "starting a transaction");
			}
			void Commit() override
			{
				SendHeld();
				// After a failed statement PostgreSQL answers COMMIT by quietly rolling back; say so instead.
				if (PQtransactionStatus(Conn) == PQTRANS_INERROR)
				{
					Rollback();
					throw FError("the changes were not saved: an earlier database error had already ended this transaction");
				}
				ForgetSpareIds();
				Run("COMMIT", "saving the changes");
			}
			void Rollback() override
			{
				ForgetHeld();
				ForgetSpareIds();
				BatchDepth = 0;
				PQclear(PQexec(Conn, "ROLLBACK"));
			}
			void Savepoint(const std::string& Name) override
			{
				Run("SAVEPOINT " + Ident(Name), "setting a savepoint");
			}
			void RollbackTo(const std::string& Name) override
			{
				ForgetHeld(); // setting the savepoint sent what was held before it: the rest goes with it
				Run("ROLLBACK TO SAVEPOINT " + Ident(Name), "going back to a savepoint");
			}
			void Release(const std::string& Name) override
			{
				const FRes Result(PQexec(Conn, ("RELEASE SAVEPOINT " + Ident(Name)).c_str())); // what is held stays held: it belongs to the transaction now
				Check(Result, "ending a savepoint");
			}
			bool Alive() override
			{
				const FRes Result(PQexec(Conn, "SELECT 1"));
				return PQresultStatus(Result.get()) == PGRES_TUPLES_OK; // untested (never so): a new connection every time would only take longer
			}
			bool Reusable() override
			{
				return PQstatus(Conn) == CONNECTION_OK && PQtransactionStatus(Conn) == PQTRANS_IDLE;
			}

			std::string Message() const
			{
				std::string Message = Conn ? PQerrorMessage(Conn) : "out of memory";
				while (!Message.empty() && (Message.back() == '\n' || Message.back() == '\r'))
				{
					Message.pop_back();
				}
				return Message;
			}

			void Check(const FRes& Result, const char* Doing) const
			{
				ExecStatusType Status = Result ? PQresultStatus(Result.get()) : PGRES_FATAL_ERROR;
				if (Status != PGRES_COMMAND_OK && Status != PGRES_TUPLES_OK)
				{
					throw FError(std::string("database error while ") + Doing + ": " + Message());
				}
			}

			// Table and column names come from app definitions; libpq quotes them.
			std::string Ident(const std::string& Name) const
			{
				char* Ptr = PQescapeIdentifier(Conn, Name.data(), Name.size());
				if (!Ptr)
				{
					throw FError("database error while quoting a name: " + Message());
				}
				std::string Out(Ptr);
				PQfreemem(Ptr);
				return Out;
			}

			void Run(const std::string& Sql, const char* Doing)
			{
				SendHeld();
				FRes Result(PQexec(Conn, Sql.c_str()));
				Check(Result, Doing);
			}

			// Each distinct statement is prepared once on the server and then reused. With `bBinary` the
			// answer comes in binary form, which Value() and IdAt() read as well as text, and faster.
			FRes Query(const std::string& Sql, const FParams& Params, const char* Doing, bool bBinary = false)
			{
				SendHeld();
				auto It = Prepared.find(Sql);
				if (It == Prepared.end())
				{
					std::string Name = "strata_" + std::to_string(Prepared.size());
					FRes Made(PQprepare(Conn, Name.c_str(), Sql.c_str(), 0, nullptr));
					Check(Made, Doing);
					It = Prepared.emplace(Sql, Name).first;
				}
				FRes Result(PQexecPrepared(Conn, It->second.c_str(), Params.Count(), Params.Ptr.data(), Params.Length.data(), Params.Format.data(), bBinary));
				Check(Result, Doing);
				return Result;
			}

			// For changes to tables and to the list of installed apps. A table that an
			// open environment is working on cannot be changed; rather than wait for it
			// for ever, the change gives up after a while.
			template <class F>
			void InTransaction(F&& Body)
			{
				Run("BEGIN", "starting a transaction");
				try
				{
					Run("SET LOCAL lock_timeout = '10s'", "starting a transaction");
					Body();
				}
				catch (const std::exception& Exception)
				{
					const std::string Why = Exception.what();
					PQclear(PQexec(Conn, "ROLLBACK"));
					if (Why.find("lock timeout") != std::string::npos)
					{
						throw FError(Why + " (an open environment is using that table: commit or close it, then try again)");
					}
					throw;
				}
				Run("COMMIT", "committing");
			}

			static FVal Value(const PGresult* Result, int Row, int Col)
			{
				FVal Value;
				if (PQgetisnull(Result, Row, Col))
				{
					return Value;
				}
				if (PQfformat(Result, Col) == 1)
				{
					return FromBinary(Result, Row, Col);
				}
				const char* Text = PQgetvalue(Result, Row, Col);
				switch (PQftype(Result, Col))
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
						const auto Nibble = [](char Ch)
						{
							return Ch <= '9' ? Ch - '0' : (Ch | 32) - 'a' + 10;
						};
						const size_t Length = static_cast<size_t>(PQgetlength(Result, Row, Col));
						Value.Type = ST_BYTES;
						for (size_t At = 2; At + 1 < Length; At += 2)
						{
							Value.StringValue += static_cast<char>(Nibble(Text[At]) << 4 | Nibble(Text[At + 1]));
						}
						break;
					}
					default:
						Value.Type = ST_STR;
						Value.StringValue.assign(Text, static_cast<size_t>(PQgetlength(Result, Row, Col)));
						break;
				}
				return Value;
			}

			// The same for an answer in binary form; not for null.
			static FVal FromBinary(const PGresult* Result, int Row, int Col)
			{
				FVal Value;
				const char* Bytes = PQgetvalue(Result, Row, Col);
				const size_t Length = static_cast<size_t>(PQgetlength(Result, Row, Col));
				switch (PQftype(Result, Col))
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
			static st_id IdAt(const FRes& Result, int Row, int Col = 0)
			{
				const FVal Id = Value(Result.get(), Row, Col);
				return Id.IntValue; // 0 where there is none
			}

			// The names of a table's columns; none when there is no such table.
			std::set<std::string> ColumnNames(const std::string& Table)
			{
				FParams Params;
				Params.Add(FVal::OfStr(Ident(Table)));
				FRes Result = Query("SELECT attname FROM pg_attribute WHERE attrelid = to_regclass($1) AND attnum > 0 AND NOT attisdropped", Params, "checking a table");
				std::set<std::string> Have;
				for (int Row = 0, RowCount = PQntuples(Result.get()); Row < RowCount; ++Row)
				{
					Have.insert(PQgetvalue(Result.get(), Row, 0));
				}
				return Have;
			}

			// Only what is missing is created, so a table that is already right is not locked.
			void EnsureTable(const std::string& Table, const std::vector<FColumnSpec>& Cols) override
			{
				KnownTypes.erase(Table); // its columns may change here
				const std::set<std::string> Have = ColumnNames(Table);
				std::vector<const FColumnSpec*> Missing;
				for (const FColumnSpec& Column : Cols)
				{
					if (!Have.count(Column.Name))
					{
						Missing.push_back(&Column);
					}
				}
				if (!Have.empty() && Missing.empty())
				{
					return;
				}
				InTransaction([&]
				{
					if (Have.empty())
					{
						Run("CREATE TABLE IF NOT EXISTS " + Ident(Table) + " (id bigserial PRIMARY KEY)", "creating a table");
					}
					for (const FColumnSpec* Column : Missing)
					{
						Run("ALTER TABLE " + Ident(Table) + " ADD COLUMN IF NOT EXISTS " + Ident(Column->Name) + " " + SqlType(Column->Type, Column->Digits), "adding a column");
					}
				});
			}

			// How SQL writes the four comparisons that put values in order.
			static const char* Ordering(uint32_t Op)
			{
				return Op == ST_LT ? " < " : Op == ST_LE ? " <= "
				                         : Op == ST_GT   ? " > "
				                                         : " >= ";
			}

			// A value written into the text of a statement, for the one place parameters
			// cannot go: the definition of a rule.
			std::string Literal(const FVal& Value)
			{
				switch (Value.Type)
				{
					case ST_BOOL:
						return Value.IntValue ? "TRUE" : "FALSE";
					case ST_INT:
					case ST_REF:
					case ST_FLOAT:
						return AsText(Value);
					case ST_DATE:
						return "'" + AsText(Value) + "'::date";
					case ST_DATETIME:
						return "'" + AsText(Value) + "'::timestamp";
					default:
					{
						char* Quoted = PQescapeLiteral(Conn, Value.StringValue.data(), Value.StringValue.size());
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
					const std::string Col = Ident(Term.Column);
					if (Term.Op == ST_IN || Term.Op == ST_NOT_IN)
					{
						std::string List;
						for (st_id Id : Term.Ids)
						{
							List += (List.empty() ? "" : ",") + std::to_string(Id);
						}
						Sql += List.empty() ? (Term.Op == ST_IN ? "FALSE" : "TRUE") : Col + (Term.Op == ST_IN ? " IN (" : " NOT IN (") + List + ")";
						continue;
					}
					if (Term.Value.IsNull())
					{
						if (Term.Op != ST_EQ && Term.Op != ST_NE)
						{
							throw FError("a rule can compare with no value only with = or !=");
						}
						Sql += Col + (Term.Op == ST_EQ ? " IS NULL" : " IS NOT NULL");
						continue;
					}
					const std::string Arg = Literal(Term.Value);
					switch (Term.Op)
					{
						case ST_EQ:
							Sql += Col + " = " + Arg;
							break;
						case ST_NE:
							Sql += Col + " <> " + Arg;
							break;
						case ST_LT:
						case ST_LE:
						case ST_GT:
						case ST_GE:
							Sql += Col + Ordering(Term.Op) + Arg;
							break;
						case ST_LIKE:
							Sql += "strpos(" + Col + ", " + Arg + ") > 0";
							break;
						case ST_ILIKE:
							Sql += "strpos(lower(" + Col + "), lower(" + Arg + ")) > 0";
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
				Params.Add(FVal::OfStr(Ident(Table)));
				const FRes Result = Query("SELECT conname, obj_description(oid, 'pg_constraint') FROM pg_constraint WHERE conrelid = to_regclass($1) AND contype IN ('u', 'c')", Params,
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
				const std::string Alter = "ALTER TABLE " + Ident(Table);
				for (const auto& [Name, Says] : Have)
				{
					if (!Wanted.count(Name) && Says.rfind(Ours, 0) == 0)
					{
						InTransaction([&]
						{ Run(Alter + " DROP CONSTRAINT " + Ident(Name), "taking a rule away"); });
					}
				}
				for (const FStoreConstraint& Rule : Rules)
				{
					std::string What;
					if (!Rule.Unique.empty())
					{
						for (const std::string& Column : Rule.Unique)
						{
							What += (What.empty() ? "UNIQUE (" : ", ") + Ident(Column);
						}
						What += ")";
					}
					else
					{
						const std::string Sql = CheckSql(Rule.Check, " AND ");
						What = "CHECK (" + (Sql.empty() ? std::string("TRUE") : Sql) + ")";
					}
					const auto Was = Have.find(Rule.Name);
					if (Was != Have.end() && Was->second == Ours + What) // untested (never so): the same rule is then made again
					{
						continue;
					}
					const std::string Doing = "adding the rule \"" + Rule.Name + "\"";
					InTransaction([&]
					{
						if (Was != Have.end())
						{
							Run(Alter + " DROP CONSTRAINT " + Ident(Rule.Name), Doing.c_str());
						}
						Run(Alter + " ADD CONSTRAINT " + Ident(Rule.Name) + " " + What, Doing.c_str());
						Run("COMMENT ON CONSTRAINT " + Ident(Rule.Name) + " ON " + Ident(Table) + " IS " + Literal(FVal::OfStr(Ours + What)), Doing.c_str());
					});
				}
			}

			void DropReference(const std::string& Table, const std::string& Column) override
			{
				const std::string Name = (Table + "_" + Column + "_fkey").substr(0, 63); // as EnsureReference names it
				FParams Params;
				Params.Add(FVal::OfStr(Name));
				Params.Add(FVal::OfStr(Ident(Table)));
				if (PQntuples(Query("SELECT 1 FROM pg_constraint WHERE conname = $1 AND conrelid = to_regclass($2)", Params, "checking a link between tables").get()))
				{
					InTransaction([&]
					{ Run("ALTER TABLE " + Ident(Table) + " DROP CONSTRAINT " + Ident(Name), "letting go of a link between tables"); });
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
				Params.Add(FVal::OfStr(Ident(Table)));
				FRes Have = Query("SELECT confdeltype FROM pg_constraint WHERE conname = $1 AND conrelid = to_regclass($2)", Params, "checking a link between tables");
				if (PQntuples(Have.get()) == 1 && PQgetvalue(Have.get(), 0, 0)[0] == Want)
				{
					return;
				}
				const char* Action = Want == 'c' ? "CASCADE" : (Want == 'r' ? "RESTRICT" : "SET NULL");
				InTransaction([&]
				{
					Run("ALTER TABLE " + Ident(Table) + " DROP CONSTRAINT IF EXISTS " + Ident(Name), "linking two tables");
					Run("ALTER TABLE " + Ident(Table) + " ADD CONSTRAINT " + Ident(Name) + " FOREIGN KEY (" + Ident(Column) + ") REFERENCES " +
					        Ident(Target) + " (id) ON DELETE " + Action + " NOT VALID",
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
				Params.Add(FVal::OfStr(Ident(Table)));
				const bool bWas = bSending;
				bSending = true; // this question does not need the held rows sent first
				std::unordered_map<std::string, std::string> Types;
				try
				{
					FRes Result = Query("SELECT attname, format_type(atttypid, atttypmod) FROM pg_attribute WHERE attrelid = to_regclass($1) AND attnum > 0 AND NOT attisdropped", Params,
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
					Sets += (Sets.empty() ? "" : ", ") + Ident(Columns[Column]) + " = v." + Alias + "::" + Type;
					Names += ", " + Alias;
					Arrays += ", $" + std::to_string(Column + 2) + "::text[]";
				}
				Query("UPDATE " + Ident(Table) + " t SET " + Sets + " FROM unnest(" + Arrays + ") AS v(" + Names + ") WHERE t.id = v.id", Params, "storing values");
			}

			void SearchRead(const std::string& Table, const std::vector<FStoreTerm>& Terms, const FStorePage& Page, const std::vector<std::string>& Cols, std::vector<st_id>& Ids,
			                std::vector<std::vector<FVal>>& Rows) override
			{
				FParams Params;
				int Aliases = 0;
				const std::string Where = Conditions(Terms, "t0", Aliases, Params);
				std::string Select = "t0.id", Order;
				for (const std::string& Column : Cols)
				{
					Select += ", t0." + Ident(Column);
				}
				for (const FStoreOrder& Key : Page.Order)
				{
					Order += std::string(Order.empty() ? "" : ", ") + "t0." + Ident(Key.Column) + (Key.bDescending ? " DESC" : "");
				}
				std::string Sql = "SELECT " + Select + " FROM " + Ident(Table) + " t0" + (Where.empty() ? "" : " WHERE " + Where) + " ORDER BY " + (Order.empty() ? "t0.id" : Order);
				if (Page.Limit)
				{
					Sql += " LIMIT " + std::to_string(Page.Limit);
				}
				if (Page.Offset)
				{
					Sql += " OFFSET " + std::to_string(Page.Offset);
				}
				FRes Result = Query(Sql, Params, "searching", true);
				const int RowCount = PQntuples(Result.get());
				Ids.clear();
				Rows.clear();
				Ids.reserve(static_cast<size_t>(RowCount));
				Rows.reserve(static_cast<size_t>(RowCount));
				for (int Row = 0; Row < RowCount; ++Row)
				{
					Ids.push_back(IdAt(Result, Row));
					std::vector<FVal> Line;
					Line.reserve(Cols.size());
					for (size_t Column = 0; Column < Cols.size(); ++Column)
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
				FRelSpec Rel;
				std::vector<st_id> Ids1, Ids2; // side by side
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
						if (Linked != Others.end() && Linked->second.first > At->second.first)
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
					Params.Add(FVal::OfStr(Ident(Table)));
					Params.Add(FVal::OfInt(Block));
					const bool bWas = bSending;
					bSending = true; // this question must not send the held rows first
					try
					{
						FRes Result = Query("SELECT nextval(pg_get_serial_sequence($1, 'id')) FROM generate_series(1, $2::int)", Params, "taking record ids");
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
						Params.AddIds(Group.Ids1);
						Params.AddIds(Group.Ids2);
						Query("INSERT INTO " + Ident(Group.Rel.Table) + " (" + Ident(Group.Rel.Col1) + ", " + Ident(Group.Rel.Col2) + ") SELECT * FROM unnest($1::bigint[], $2::bigint[]) ON CONFLICT DO NOTHING",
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
					Names += "," + Ident(Column);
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
				Query("INSERT INTO " + Ident(Group.Table) + " (" + NamesOf(Group) + ") SELECT " + Select + " FROM unnest(" + Arrays + ") AS v(" + Aliases + ")", Params, "inserting records");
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
				const FRes Ready(PQexec(Conn, ("COPY " + Ident(Group.Table) + " (" + NamesOf(Group) + ") FROM STDIN (FORMAT binary)").c_str()));
				if (PQresultStatus(Ready.get()) != PGRES_COPY_IN) // untested (never so): the next step fails then, with other words
				{
					Check(Ready, "inserting records");
				}
				constexpr size_t Piece = size_t(1) << 20;
				bool bSent = true;
				for (size_t At = 0; bSent && At < Data.size(); At += Piece)
				{
					bSent = PQputCopyData(Conn, Data.data() + At, static_cast<int>(std::min(Piece, Data.size() - At))) == 1;
				}
				bSent = PQputCopyEnd(Conn, nullptr) == 1 && bSent; // untested: only when the connection breaks
				const FRes Done(PQgetResult(Conn));
				const FRes Nothing(PQgetResult(Conn)); // the end of the answer: the connection is free again
				if (!bSent)                            // untested (never so): only when the connection breaks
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
				std::string Sql = "INSERT INTO " + Ident(Table);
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
						Names += (Names.empty() ? "" : ",") + Ident(Key);
						Marks += (Marks.empty() ? "$" : ",$") + std::to_string(Params.Count());
					}
					Sql += " (" + Names + ") VALUES (" + Marks + ")";
				}
				FRes Result = Query(Sql + " RETURNING id", Params, "inserting a record");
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
					Names += "," + Ident(Key);
					Marks += ",$" + std::to_string(Params.Count());
				}
				Query("INSERT INTO " + Ident(Table) + " (" + Names + ") VALUES (" + Marks + ")", Params, "inserting a record");
			}

			void Update(const std::string& Table, const std::vector<st_id>& Ids, const FRow& Vals) override
			{
				if (Vals.empty() || Ids.empty())
				{
					return;
				}
				std::string Sql = "UPDATE " + Ident(Table) + " SET ";
				FParams Params;
				for (const auto& [Key, Value] : Vals)
				{
					Params.Add(Value);
					Sql += (Params.Count() > 1 ? "," : "") + Ident(Key) + "=$" + std::to_string(Params.Count());
				}
				Params.AddIds(Ids);
				Query(Sql + " WHERE id = ANY($" + std::to_string(Params.Count()) + "::bigint[])", Params, "updating records");
			}

			void Remove(const std::string& Table, const std::vector<st_id>& Ids) override
			{
				if (Ids.empty())
				{
					return;
				}
				FParams Params;
				Params.AddIds(Ids);
				Query("DELETE FROM " + Ident(Table) + " WHERE id = ANY($1::bigint[])", Params, "deleting records");
			}

			std::vector<std::vector<FVal>> Read(const std::string& Table, const std::vector<st_id>& Ids,
			                                    const std::vector<std::string>& Cols) override
			{
				std::vector<std::vector<FVal>> Out(Ids.size());
				if (Ids.empty())
				{
					return Out;
				}
				std::string Sql = "SELECT id";
				for (const std::string& Column : Cols)
				{
					Sql += "," + Ident(Column);
				}
				FParams Params;
				Params.AddIds(Ids);
				FRes Result = Query(Sql + " FROM " + Ident(Table) + " WHERE id = ANY($1::bigint[])", Params, "reading records", true);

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
						Out[Index].reserve(std::max<size_t>(Cols.size(), 1));
						for (size_t Count = 0; Count < Cols.size(); ++Count)
						{
							Out[Index].push_back(Value(Result.get(), Row, static_cast<int>(Count + 1)));
						}
						if (Cols.empty())
						{
							Out[Index].push_back(FVal{});
						}
					}
				}
				return Out;
			}

			// The conditions on the table known as `Alias`, as SQL. Conditions on linked
			// records become EXISTS sub-selects, so the whole search stays one statement.
			std::string Conditions(const std::vector<FStoreTerm>& Terms, const std::string& Alias, int& Aliases, FParams& Params)
			{
				std::string Sql;
				for (const FStoreTerm& Term : Terms)
				{
					if (!Sql.empty())
					{
						Sql += " AND ";
					}
					if (Term.Group != FStoreTerm::Leaf)
					{
						std::string Inner;
						if (Term.Group == FStoreTerm::Any)
						{
							for (const FStoreTerm& Part : Term.Parts)
							{
								Inner += std::string(Inner.empty() ? "" : " OR ") + "(" + Conditions({Part}, Alias, Aliases, Params) + ")";
							}
							if (Inner.empty())
							{
								Inner = "FALSE";
							}
						}
						else
						{
							Inner = Conditions(Term.Parts, Alias, Aliases, Params);
							if (Inner.empty())
							{
								Inner = "TRUE";
							}
						}
						// A comparison with a missing value is neither true nor false to PostgreSQL:
						// "not" counts it as not holding, the same as the comparison itself does.
						Sql += Term.Group == FStoreTerm::Not ? "((" + Inner + ") IS NOT TRUE)" : "(" + Inner + ")";
						continue;
					}
					if (Term.Link)
					{
						const FStoreLink& Link = *Term.Link;
						const std::string Number = std::to_string(++Aliases), LinkAlias = "t" + Number;
						std::string From = Ident(Link.Table) + " " + LinkAlias, Join;
						if (Link.Kind == FStoreLink::Parent)
						{
							Join = LinkAlias + ".id = " + Alias + "." + Ident(Link.Column);
						}
						else if (Link.Kind == FStoreLink::Children)
						{
							Join = LinkAlias + "." + Ident(Link.Column) + " = " + Alias + ".id";
						}
						else
						{
							From = Ident(Link.Rel) + " r" + Number + " JOIN " + From + " ON " + LinkAlias + ".id = r" + Number + "." + Ident(Link.RelOther);
							Join = "r" + Number + "." + Ident(Link.RelMine) + " = " + Alias + ".id";
						}
						const std::string Inner = Conditions(Link.Terms, LinkAlias, Aliases, Params);
						Sql += std::string(Link.bNegate ? "NOT " : "") + "EXISTS (SELECT 1 FROM " + From + " WHERE " + Join + (Inner.empty() ? "" : " AND " + Inner) + ")";
						continue;
					}
					const std::string Col = Alias + "." + Ident(Term.Column);
					if (Term.Op == ST_IN || Term.Op == ST_NOT_IN)
					{
						Params.AddIds(Term.Ids);
						const std::string List = "$" + std::to_string(Params.Count()) + "::bigint[]";
						Sql += Term.Op == ST_IN ? Col + " = ANY(" + List + ")" : "(" + Col + " IS NULL OR " + Col + " <> ALL(" + List + "))";
						continue;
					}
					Params.Add(Term.Value);
					const std::string Arg = "$" + std::to_string(Params.Count());
					switch (Term.Op)
					{
						case ST_EQ:
							Sql += Col + " IS NOT DISTINCT FROM " + Arg;
							break;
						case ST_NE:
							Sql += Col + " IS DISTINCT FROM " + Arg;
							break;
						case ST_LT:
						case ST_LE:
						case ST_GT:
						case ST_GE:
							Sql += Col + Ordering(Term.Op) + Arg;
							break;
						case ST_LIKE:
							Sql += "strpos(" + Col + ", " + Arg + "::text) > 0";
							break;
						case ST_ILIKE:
							Sql += "strpos(lower(" + Col + "), lower(" + Arg + "::text)) > 0";
							break;
						case ST_NOT_LIKE:
							Sql += "(" + Col + " IS NULL OR strpos(" + Col + ", " + Arg + "::text) = 0)";
							break;
						case ST_NOT_ILIKE:
							Sql += "(" + Col + " IS NULL OR strpos(lower(" + Col + "), lower(" + Arg + "::text)) = 0)";
							break;
						case ST_EQ_LIKE:
							Sql += Col + " LIKE " + Arg + "::text";
							break;
						case ST_EQ_ILIKE:
							Sql += Col + " ILIKE " + Arg + "::text";
							break;
						default:
							throw FError("unknown search operator");
					}
				}
				return Sql;
			}

			std::vector<st_id> Search(const std::string& Table, const std::vector<FStoreTerm>& Terms, const FStorePage& Page) override
			{
				FParams Params;
				int Aliases = 0;
				const std::string Where = Conditions(Terms, "t0", Aliases, Params);
				std::string Order;
				for (const FStoreOrder& Key : Page.Order)
				{
					Order += std::string(Order.empty() ? "" : ", ") + "t0." + Ident(Key.Column) + (Key.bDescending ? " DESC" : "");
				}
				std::string Sql = "SELECT t0.id FROM " + Ident(Table) + " t0" + (Where.empty() ? "" : " WHERE " + Where) + " ORDER BY " + (Order.empty() ? "t0.id" : Order);
				if (Page.Limit)
				{
					Sql += " LIMIT " + std::to_string(Page.Limit);
				}
				if (Page.Offset)
				{
					Sql += " OFFSET " + std::to_string(Page.Offset);
				}
				FRes Result = Query(Sql, Params, "searching", true);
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
				int Aliases = 0;
				const std::string Where = Conditions(Terms, "t0", Aliases, Params);
				std::string Select, Keys, Joins;
				for (size_t Index = 0; Index < By.size(); ++Index)
				{
					std::string Column = "t0." + Ident(By[Index].Column);
					if (!By[Index].Rel.Table.empty())
					{
						const std::string Link = "links" + std::to_string(Index);
						Column = Link + "." + Ident(By[Index].Rel.Col2);
						Joins += " LEFT JOIN " + Ident(By[Index].Rel.Table) + " " + Link + " ON " + Link + "." + Ident(By[Index].Rel.Col1) + " = t0.id";
						if (By[Index].Only)
						{
							Params.AddIds(*By[Index].Only);
							Joins += " AND " + Column + " = ANY($" + std::to_string(Params.Count()) + "::bigint[])";
						}
					}
					if (!By[Index].Zone.empty())
					{ // kept in UTC, read on that clock
						Params.Push(By[Index].Zone);
						Column = "(" + Column + " AT TIME ZONE 'UTC' AT TIME ZONE $" + std::to_string(Params.Count()) + "::text)";
					}
					if (!By[Index].Granularity.empty())
					{ // one of a fixed set of words, checked by the caller
						Column = "date_trunc('" + By[Index].Granularity + "', " + Column + ")" + (By[Index].Ftype == ST_F_DATE ? "::date" : "");
					}
					Select += (Select.empty() ? "" : ", ") + Column;
					Keys += (Keys.empty() ? "" : ", ") + std::to_string(Index + 1);
				}
				for (const FStoreAggregate& Total : Aggregates)
				{
					const std::string Column = Total.Column.empty() ? std::string() : "t0." + Ident(Total.Column);
					std::string Sql;
					switch (Total.Fn)
					{
						case EAggregate::Records:
							Sql = "count(*)";
							break;
						case EAggregate::Sum:
							Sql = "sum(" + Column + ")" + (Total.Ftype == ST_F_INT ? "::bigint" : "::float8");
							break;
						case EAggregate::Average:
							Sql = "avg(" + Column + ")::float8";
							break;
						case EAggregate::Least:
							Sql = "min(" + Column + ")";
							break;
						case EAggregate::Most:
							Sql = "max(" + Column + ")";
							break;
						case EAggregate::Filled:
							Sql = "count(" + Column + ")";
							break;
						case EAggregate::Different:
							Sql = "count(DISTINCT " + Column + ")";
							break;
					}
					Select += (Select.empty() ? "" : ", ") + Sql;
				}
				std::string Sql = "SELECT " + (Select.empty() ? std::string("1") : Select) + " FROM " + Ident(Table) + " t0" + Joins + (Where.empty() ? "" : " WHERE " + Where);
				if (!Keys.empty())
				{
					Sql += " GROUP BY " + Keys + " ORDER BY ";
					for (const auto& [Column, bDescending] : Page.ByResult)
					{
						Sql += std::to_string(Column + 1) + (bDescending ? " DESC NULLS LAST, " : ", ");
					}
					Sql += Keys;
				}
				if (Page.Limit)
				{
					Sql += " LIMIT " + std::to_string(Page.Limit);
				}
				if (Page.Offset)
				{
					Sql += " OFFSET " + std::to_string(Page.Offset);
				}
				FRes Result = Query(Sql, Params, "working out totals");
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
				int Aliases = 0;
				const std::string Where = Conditions(Terms, "t0", Aliases, Params);
				const std::string Rows = " FROM " + Ident(Table) + " t0" + (Where.empty() ? "" : " WHERE " + Where);
				FRes Result = Query(Most ? "SELECT count(*) FROM (SELECT 1" + Rows + " LIMIT " + std::to_string(Most) + ") counted" : "SELECT count(*)" + Rows, Params, "counting");
				return std::strtoll(PQgetvalue(Result.get(), 0, 0), nullptr, 10);
			}

			void EnsureIndex(const std::string& Table, const std::string& Column) override
			{
				std::string Name = Table + "_" + Column + "_idx";
				if (Name.size() > 63)
				{
					Name.resize(63); // PostgreSQL's limit for a name
				}
				Run("CREATE INDEX IF NOT EXISTS " + Ident(Name) + " ON " + Ident(Table) + " (" + Ident(Column) + ")", "indexing a link between tables");
			}

			static FIdPairs Pairs(const FRes& Result)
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
			void EnsureRelation(const FRelSpec& Rel) override
			{
				const std::set<std::string> Have = ColumnNames(Rel.Table);
				if (!Have.empty())
				{
					if (Have != std::set<std::string>{Rel.Col1, Rel.Col2})
					{
						std::string Listed;
						for (const std::string& Column : Have)
						{
							Listed += (Listed.empty() ? "" : ", ") + Column;
						}
						throw FError(RelationMismatch(Rel, Listed));
					}
					return;
				}
				const std::string Text = Ident(Rel.Table), C1 = Ident(Rel.Col1), C2 = Ident(Rel.Col2);
				InTransaction([&]
				{
					Run("CREATE TABLE IF NOT EXISTS " + Text + " (" + C1 + " bigint NOT NULL, " + C2 + " bigint NOT NULL, PRIMARY KEY (" + C1 + ", " + C2 + "))",
					    "creating a relation table");
					Run("CREATE INDEX IF NOT EXISTS " + Ident(Rel.Table + "_" + Rel.Col2 + "_idx") + " ON " + Text + " (" + C2 + ")", "indexing a relation table");
				});
			}

			FIdPairs RelRead(const FRelSpec& Rel, const std::vector<st_id>& Ids1) override
			{
				if (Ids1.empty())
				{
					return {};
				}
				const std::string C1 = Ident(Rel.Col1), C2 = Ident(Rel.Col2);
				FParams Params;
				Params.AddIds(Ids1);
				return Pairs(Query("SELECT " + C1 + ", " + C2 + " FROM " + Ident(Rel.Table) + " WHERE " + C1 + " = ANY($1::bigint[]) ORDER BY 1, 2", Params,
				                   "reading links", true));
			}

			void RelAdd(const FRelSpec& Rel, st_id Id1, const std::vector<st_id>& Ids2, bool bCertain) override
			{
				if (Ids2.empty())
				{
					return;
				}
				if (BatchDepth > 0 || bCertain) // untested: the links go at once or later, and are the same
				{
					auto Group = std::find_if(HeldLinks.begin(), HeldLinks.end(), [&](const FHeldLinks& One)
					{ return One.Rel.Table == Rel.Table && One.Rel.Col1 == Rel.Col1; }); // untested (never so): only more groups, so slower
					if (Group == HeldLinks.end())                                        // untested (always so): only more groups, so slower
					{
						Group = HeldLinks.insert(Group, FHeldLinks{Rel, {}, {}});
					}
					Group->Ids1.insert(Group->Ids1.end(), Ids2.size(), Id1);
					Group->Ids2.insert(Group->Ids2.end(), Ids2.begin(), Ids2.end());
					return;
				}
				FParams Params;
				Params.Add(FVal::OfInt(Id1));
				Params.AddIds(Ids2);
				Query("INSERT INTO " + Ident(Rel.Table) + " (" + Ident(Rel.Col1) + ", " + Ident(Rel.Col2) +
				          ") SELECT $1::bigint, unnest($2::bigint[]) ON CONFLICT DO NOTHING",
				      Params, "adding links");
			}

			void RelRemove(const FRelSpec& Rel, const std::vector<st_id>& Ids1, const std::vector<st_id>* Ids2) override
			{
				if (Ids1.empty() || (Ids2 && Ids2->empty()))
				{
					return;
				}
				FParams Params;
				Params.AddIds(Ids1);
				std::string Sql = "DELETE FROM " + Ident(Rel.Table) + " WHERE " + Ident(Rel.Col1) + " = ANY($1::bigint[])";
				if (Ids2)
				{
					Params.AddIds(*Ids2);
					Sql += " AND " + Ident(Rel.Col2) + " = ANY($2::bigint[])";
				}
				Query(Sql, Params, "removing links");
			}

			FIdPairs Children(const std::string& Table, const std::string& Column, const std::vector<st_id>& Parents) override
			{
				if (Parents.empty())
				{
					return {};
				}
				const std::string Col = Ident(Column);
				FParams Params;
				Params.AddIds(Parents);
				return Pairs(Query("SELECT " + Col + ", id FROM " + Ident(Table) + " WHERE " + Col + " = ANY($1::bigint[]) ORDER BY 1, 2", Params,
				                   "listing related records", true));
			}

			int64_t Increment(const std::string& Table, const std::string& Column, st_id Id, int64_t By) override
			{
				const std::string Col = Ident(Column);
				FParams Params;
				Params.Add(FVal::OfInt(By));
				Params.Add(FVal::OfInt(Id));
				// The row stays locked until the transaction ends: numbers are given out in order, with no gaps.
				FRes Result = Query("UPDATE " + Ident(Table) + " SET " + Col + " = COALESCE(" + Col + ", 0) + $1::bigint WHERE id = $2::bigint RETURNING " + Col + " - $1::bigint", Params,
				                    "taking the next number");
				if (PQntuples(Result.get()) == 0)
				{
					throw FError("the record does not exist");
				}
				return std::strtoll(PQgetvalue(Result.get(), 0, 0), nullptr, 10);
			}

			std::vector<std::string> LoadApps() override
			{
				FRes Result = Query("SELECT name FROM strata_app ORDER BY name", FParams{}, "reading the installed apps");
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
					Run("DELETE FROM strata_app", "recording the installed apps");
					for (const std::string& AppName : Apps)
					{
						FParams Params;
						Params.Add(FVal::OfStr(AppName));
						Query("INSERT INTO strata_app (name) VALUES ($1)", Params, "recording the installed apps");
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
