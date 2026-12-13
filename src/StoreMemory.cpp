// An in-memory implementation of the storage interface, for tests and
// experiments. Every connection shares one set of tables. A transaction here
// can be rolled back, but it is not isolated: other connections see changes
// before they are committed.
#include "Core.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <functional>
#include <mutex>

namespace Strata::Core
{

	namespace
	{

		// Does the text match a pattern where % is any text and _ any one character?
		bool LikePattern(std::string_view Text, std::string_view Pattern)
		{
			size_t At = 0, In = 0, Star = std::string_view::npos, Mark = 0;
			while (At < Text.size())
			{
				if (In < Pattern.size() && Pattern[In] == '%')
				{
					Star = In++;
					Mark = At;
				}
				else if (In < Pattern.size() && (Pattern[In] == '_' || Pattern[In] == Text[At]))
				{
					++In;
					++At;
				}
				else if (Star != std::string_view::npos)
				{
					In = Star + 1;
					At = ++Mark;
				}
				else
				{
					return false;
				}
			}
			while (In < Pattern.size() && Pattern[In] == '%')
			{
				++In;
			}
			return In == Pattern.size();
		}

		bool Matches(const FVal& Have, uint32_t Op, const FVal& Want)
		{
			switch (Op)
			{
				case ST_EQ:
					return Compare(Have, Want) == 0;
				case ST_NE:
					return Compare(Have, Want) != 0;
				case ST_LT:
					return !Have.IsNull() && Compare(Have, Want) < 0;
				case ST_LE:
					return !Have.IsNull() && Compare(Have, Want) <= 0;
				case ST_GT:
					return !Have.IsNull() && Compare(Have, Want) > 0;
				case ST_GE:
					return !Have.IsNull() && Compare(Have, Want) >= 0;
				case ST_LIKE:
					return Have.IsText() && Have.StringValue.find(Want.StringValue) != std::string::npos;
				case ST_ILIKE:
					return Have.IsText() && Lower(Have.StringValue).find(Lower(Want.StringValue)) != std::string::npos;
				case ST_NOT_LIKE:
					return !(Have.IsText() && Have.StringValue.find(Want.StringValue) != std::string::npos);
				case ST_NOT_ILIKE:
					return !(Have.IsText() && Lower(Have.StringValue).find(Lower(Want.StringValue)) != std::string::npos);
				case ST_EQ_LIKE:
					return Have.IsText() && LikePattern(Have.StringValue, Want.StringValue);
				case ST_EQ_ILIKE:
					return Have.IsText() && LikePattern(Lower(Have.StringValue), Lower(Want.StringValue));
				default:
					return false;
			}
		}

		using FFields = std::unordered_map<std::string, FVal>;

		struct FTable
		{
			st_id Next = 1;
			std::map<st_id, FFields> Rows;
		};
		// A relation table keeps its pairs in the column order it was first created with.
		struct FRelation
		{
			std::string Col1, Col2;
			std::set<std::pair<st_id, st_id>> Pairs;
		};

		// What every connection shares.
		struct FData
		{
			std::mutex Mu;
			std::unordered_map<std::string, FTable> Tables;
			std::unordered_map<std::string, FRelation> Relations;
			std::unordered_map<std::string, std::vector<FStoreConstraint>> Constraints;
			std::vector<std::string> Apps; // the installed apps, as SaveApps last gave them

			// The relation table `Rel` names, made when missing. A table kept under other
			// column names (from an app that left) is refused, never read as the other side.
			FRelation& Relation(const FRelSpec& Rel, bool& bSwapped)
			{
				auto It = Relations.find(Rel.Table);
				if (It == Relations.end())
				{
					It = Relations.emplace(Rel.Table, FRelation{Rel.Col1, Rel.Col2, {}}).first;
				}
				const FRelation& Have = It->second;
				bSwapped = Have.Col1 != Rel.Col1;
				if (bSwapped ? Have.Col1 != Rel.Col2 || Have.Col2 != Rel.Col1 : Have.Col2 != Rel.Col2)
				{
					throw FError(RelationMismatch(Rel, Have.Col1 + ", " + Have.Col2));
				}
				return It->second;
			}

			// Does a record linked to this one, in the way `Link` describes, meet l.terms?
			bool Linked(st_id Id, const FFields& Row, const FStoreLink& Link)
			{
				FTable& Other = Tables[Link.Table];
				if (Link.Kind == FStoreLink::Parent)
				{
					auto Found = Row.find(Link.Column);
					if (Found == Row.end() || Found->second.IsNull())
					{
						return false;
					}
					auto It = Other.Rows.find(Found->second.IntValue);
					return It != Other.Rows.end() && Meets(It->first, It->second, Link.Terms);
				}
				if (Link.Kind == FStoreLink::Children)
				{
					for (const auto& [Cid, Crow] : Other.Rows)
					{
						auto Found = Crow.find(Link.Column);
						if (Found != Crow.end() && !Found->second.IsNull() && Found->second.IntValue == Id && Meets(Cid, Crow, Link.Terms))
						{
							return true;
						}
					}
					return false;
				}
				auto Rit = Relations.find(Link.Rel);
				if (Rit == Relations.end())
				{
					return false;
				}
				const bool bSwapped = Rit->second.Col1 != Link.RelMine;
				for (const auto& [First, Second] : Rit->second.Pairs)
				{
					if ((bSwapped ? Second : First) != Id)
					{
						continue;
					}
					auto It = Other.Rows.find(bSwapped ? First : Second);
					if (It != Other.Rows.end() && Meets(It->first, It->second, Link.Terms))
					{
						return true;
					}
				}
				return false;
			}

			bool Meets(st_id Id, const FFields& Row, const std::vector<FStoreTerm>& Terms)
			{
				for (const FStoreTerm& Term : Terms)
				{
					if (!MeetsOne(Id, Row, Term))
					{
						return false;
					}
				}
				return true;
			}

			bool MeetsOne(st_id Id, const FFields& Row, const FStoreTerm& Term)
			{
				if (Term.Group == FStoreTerm::All)
				{
					return Meets(Id, Row, Term.Parts);
				}
				if (Term.Group == FStoreTerm::Not)
				{
					return !Meets(Id, Row, Term.Parts);
				}
				if (Term.Group == FStoreTerm::Any)
				{
					for (const FStoreTerm& Part : Term.Parts)
					{
						if (MeetsOne(Id, Row, Part))
						{
							return true;
						}
					}
					return false;
				}
				if (Term.Link)
				{
					return Linked(Id, Row, *Term.Link) != Term.Link->bNegate;
				}
				FVal Have;
				if (Term.Column == "id")
				{
					Have = FVal::OfInt(Id);
				}
				else
				{
					auto Found = Row.find(Term.Column);
					if (Found != Row.end())
					{
						Have = Found->second;
					}
				}
				if (Term.Op == ST_IN || Term.Op == ST_NOT_IN)
				{
					const bool bIn = !Have.IsNull() && std::find(Term.Ids.begin(), Term.Ids.end(), Have.IntValue) != Term.Ids.end();
					return bIn == (Term.Op == ST_IN);
				}
				return Matches(Have, Term.Op, Term.Value);
			}

			// The same for a rule, where a condition on a missing value neither holds
			// nor fails, as in SQL: 1 holds, 0 fails, -1 cannot be told.
			int Holds(st_id Id, const FFields& Row, const FStoreTerm& Term)
			{
				if (Term.Group == FStoreTerm::All || Term.Group == FStoreTerm::Not)
				{
					int All = 1;
					for (const FStoreTerm& Part : Term.Parts)
					{
						const int One = Holds(Id, Row, Part);
						All = One == 0 ? 0 : (All == 0 ? 0 : (One < 0 ? -1 : All));
					}
					return Term.Group == FStoreTerm::Not && All >= 0 ? 1 - All : All;
				}
				if (Term.Group == FStoreTerm::Any)
				{
					int Any = 0;
					for (const FStoreTerm& Part : Term.Parts)
					{
						const int One = Holds(Id, Row, Part);
						Any = One == 1 ? 1 : (Any == 1 ? 1 : (One < 0 ? -1 : Any));
					}
					return Any;
				}
				auto Found = Row.find(Term.Column);
				const bool bMissing = Term.Column != "id" && (Found == Row.end() || Found->second.IsNull());
				const bool bAsksForNone = Term.Value.IsNull() && (Term.Op == ST_EQ || Term.Op == ST_NE);
				if (bMissing && !bAsksForNone)
				{
					return -1;
				}
				return MeetsOne(Id, Row, Term) ? 1 : 0;
			}

			// Throws if the row breaks a rule of its table.
			void Verify(const std::string& Table, const FTable& TableData, st_id Id, const FFields& Row, const char* Doing)
			{
				auto Rules = Constraints.find(Table);
				if (Rules == Constraints.end())
				{
					return;
				}
				for (const FStoreConstraint& Rule : Rules->second)
				{
					for (const FStoreTerm& Term : Rule.Check)
					{
						if (Holds(Id, Row, Term) == 0)
						{
							throw FError(std::string("database error while ") + Doing + ": new row for relation \"" + Table + "\" violates check constraint \"" + Rule.Name + "\"");
						}
					}
					if (Rule.Unique.empty())
					{
						continue;
					}
					std::vector<const FVal*> Mine;
					for (const std::string& Column : Rule.Unique)
					{
						auto Found = Row.find(Column);
						if (Found == Row.end() || Found->second.IsNull())
						{
							break; // a row with a missing value clashes with none, as in SQL
						}
						Mine.push_back(&Found->second);
					}
					if (Mine.size() != Rule.Unique.size())
					{
						continue;
					}
					for (const auto& [OtherId, Other] : TableData.Rows)
					{
						if (OtherId == Id)
						{
							continue;
						}
						bool bSame = true;
						for (size_t Index = 0; bSame && Index < Rule.Unique.size(); ++Index)
						{
							auto Found = Other.find(Rule.Unique[Index]);
							bSame = Found != Other.end() && !Found->second.IsNull() && Compare(Found->second, *Mine[Index]) == 0;
						}
						if (bSame)
						{
							throw FError(std::string("database error while ") + Doing + ": duplicate key value violates unique constraint \"" + Rule.Name + "\"");
						}
					}
				}
			}
		};

		struct FMemoryStore final : IStore
		{
			std::shared_ptr<FData> Shared;
			// While a transaction is open, how to take back each change, oldest first.
			bool bInTx = false;
			std::vector<std::function<void(FData&)>> Undo;
			std::vector<std::pair<std::string, size_t>> Marks; // savepoint name -> length of `Undo` when it was set

			explicit FMemoryStore(std::shared_ptr<FData> Data) : Shared(std::move(Data))
			{
			}
			~FMemoryStore() override
			{
				Rollback();
			}

			using FLock = std::lock_guard<std::mutex>;
			template <class F>
			void Remember(F&& Body)
			{
				if (bInTx)
				{
					Undo.emplace_back(std::forward<F>(Body));
				}
			}
			void Unwind(size_t To)
			{
				while (Undo.size() > To)
				{
					Undo.back()(*Shared);
					Undo.pop_back();
				}
			}

			std::unique_ptr<IStore> Connect() override
			{
				return std::make_unique<FMemoryStore>(Shared);
			}
			std::vector<std::string> LoadApps() override
			{
				FLock Lock(Shared->Mu);
				return Shared->Apps;
			}
			void SaveApps(const std::set<std::string>& Apps) override
			{
				FLock Lock(Shared->Mu);
				Shared->Apps.assign(Apps.begin(), Apps.end());
			}

			void Begin() override
			{
				bInTx = true;
			}
			void Commit() override
			{
				Undo.clear();
				Marks.clear();
				bInTx = false;
			}
			void Rollback() override
			{
				FLock Lock(Shared->Mu);
				Unwind(0);
				Marks.clear();
				bInTx = false;
			}
			void Savepoint(const std::string& Name) override
			{
				Marks.emplace_back(Name, Undo.size());
			}
			void RollbackTo(const std::string& Name) override
			{
				FLock Lock(Shared->Mu);
				for (size_t Index = Marks.size(); Index-- > 0;)
				{
					if (Marks[Index].first != Name)
					{
						continue;
					}
					Unwind(Marks[Index].second);
					Marks.resize(Index + 1); // the savepoint itself stays, like in SQL
					return;
				}
			}
			void Release(const std::string& Name) override
			{
				for (size_t Index = Marks.size(); Index-- > 0;)
				{
					if (Marks[Index].first != Name)
					{
						continue;
					}
					Marks.resize(Index);
					return;
				}
			}

			void EnsureTable(const std::string& Table, const std::vector<FColumnSpec>&) override
			{
				FLock Lock(Shared->Mu);
				Shared->Tables[Table];
			}

			void DeleteStored(const FStoredParts& Parts) override
			{
				FLock Lock(Shared->Mu);
				for (const std::string& Table : Parts.Tables)
				{ // a model's table or a relation's: the name is in one of the two
					if (auto Model = Shared->Tables.extract(Table); !Model.empty())
					{
						Remember([Table, Rows = std::move(Model.mapped())](FData& Data)
						{ Data.Tables[Table] = Rows; });
					}
					if (auto Relation = Shared->Relations.extract(Table); !Relation.empty())
					{
						Remember([Table, Links = std::move(Relation.mapped())](FData& Data)
						{ Data.Relations[Table] = Links; });
					}
				}
				for (const auto& [Table, Column] : Parts.Columns)
				{
					for (auto& [Id, Row] : Shared->Tables[Table].Rows)
					{
						if (auto Value = Row.extract(Column); !Value.empty())
						{
							Remember([Table, Column, Id, Was = std::move(Value.mapped())](FData& Data)
							{ Data.Tables[Table].Rows[Id][Column] = Was; });
						}
					}
				}
			}

			void EnsureConstraints(const std::string& Table, const std::vector<FStoreConstraint>& Rules) override
			{
				FLock Lock(Shared->Mu);
				if (Rules.empty())
				{
					Shared->Constraints.erase(Table);
				}
				else
				{
					Shared->Constraints[Table] = Rules;
				}
			}

			void EnsureRelation(const FRelSpec& Rel) override
			{
				FLock Lock(Shared->Mu);
				bool bSwapped;
				Shared->Relation(Rel, bSwapped);
			}

			FIdPairs RelRead(const FRelSpec& Rel, const std::vector<st_id>& Ids1) override
			{
				FLock Lock(Shared->Mu);
				bool bSwapped;
				FRelation& Relation = Shared->Relation(Rel, bSwapped);
				FIdPairs Out;
				for (const auto& [First, Second] : Relation.Pairs)
				{
					st_id Mine = bSwapped ? Second : First, Other = bSwapped ? First : Second;
					if (std::find(Ids1.begin(), Ids1.end(), Mine) != Ids1.end())
					{
						Out.emplace_back(Mine, Other);
					}
				}
				std::sort(Out.begin(), Out.end());
				return Out;
			}

			void RelAdd(const FRelSpec& Rel, st_id Id1, const std::vector<st_id>& Ids2, bool) override
			{
				FLock Lock(Shared->Mu);
				bool bSwapped;
				FRelation& Relation = Shared->Relation(Rel, bSwapped);
				std::vector<std::pair<st_id, st_id>> Added;
				for (st_id Id2 : Ids2)
				{
					auto Pair = bSwapped ? std::make_pair(Id2, Id1) : std::make_pair(Id1, Id2);
					if (Relation.Pairs.insert(Pair).second)
					{
						Added.push_back(Pair);
					}
				}
				if (!Added.empty())
				{
					Remember([Table = Rel.Table, Added](FData& Data)
					{
						for (const auto& Pair : Added)
						{
							Data.Relations[Table].Pairs.erase(Pair);
						}
					});
				}
			}

			void RelRemove(const FRelSpec& Rel, const std::vector<st_id>& Ids1, const std::vector<st_id>* Ids2) override
			{
				FLock Lock(Shared->Mu);
				bool bSwapped;
				FRelation& Relation = Shared->Relation(Rel, bSwapped);
				std::vector<std::pair<st_id, st_id>> Removed;
				for (auto It = Relation.Pairs.begin(); It != Relation.Pairs.end();)
				{
					st_id Mine = bSwapped ? It->second : It->first, Other = bSwapped ? It->first : It->second;
					bool bHit = std::find(Ids1.begin(), Ids1.end(), Mine) != Ids1.end() &&
					            (!Ids2 || std::find(Ids2->begin(), Ids2->end(), Other) != Ids2->end());
					if (bHit)
					{
						Removed.push_back(*It);
					}
					It = bHit ? Relation.Pairs.erase(It) : std::next(It);
				}
				if (!Removed.empty())
				{
					Remember([Table = Rel.Table, Removed](FData& Data)
					{
						for (const auto& Pair : Removed)
						{
							Data.Relations[Table].Pairs.insert(Pair);
						}
					});
				}
			}

			FIdPairs Children(const std::string& Table, const std::string& Column, const std::vector<st_id>& Parents) override
			{
				FLock Lock(Shared->Mu);
				FIdPairs Out;
				for (const auto& [Id, Row] : Shared->Tables[Table].Rows)
				{
					auto Found = Row.find(Column);
					if (Found == Row.end() || Found->second.IsNull())
					{
						continue;
					}
					if (std::find(Parents.begin(), Parents.end(), Found->second.IntValue) != Parents.end())
					{
						Out.emplace_back(Found->second.IntValue, Id);
					}
				}
				std::sort(Out.begin(), Out.end());
				return Out;
			}

			// Puts a row under an id that is free, checks the table's rules, and remembers how to take it out again.
			void Place(const std::string& Table, FTable& TableData, st_id Id, const FRow& Row)
			{
				auto& Stored = TableData.Rows[Id];
				for (const auto& [Key, Value] : Row)
				{
					Stored[Key] = Value;
				}
				try
				{
					Shared->Verify(Table, TableData, Id, Stored, "inserting a record");
				}
				catch (...)
				{
					TableData.Rows.erase(Id);
					throw;
				}
				Remember([Table, Id](FData& Data)
				{ Data.Tables[Table].Rows.erase(Id); });
			}

			st_id Insert(const std::string& Table, const FRow& Row, const FInsertHint&) override
			{
				FLock Lock(Shared->Mu);
				FTable& TableData = Shared->Tables[Table];
				st_id Id = TableData.Next++; // like a database sequence, a number is not reused after a rollback
				Place(Table, TableData, Id, Row);
				return Id;
			}

			void InsertAt(const std::string& Table, st_id Id, const FRow& Row) override
			{
				FLock Lock(Shared->Mu);
				FTable& TableData = Shared->Tables[Table];
				if (TableData.Rows.count(Id))
				{
					throw FError("inserting a record: table " + Table + " already has a record with id " + std::to_string(Id));
				}
				Place(Table, TableData, Id, Row);
			}

			void Update(const std::string& Table, const std::vector<st_id>& Ids, const FRow& Vals) override
			{
				FLock Lock(Shared->Mu);
				FTable& TableData = Shared->Tables[Table];
				std::vector<std::pair<st_id, FFields>> Before;
				for (st_id Id : Ids)
				{
					auto It = TableData.Rows.find(Id);
					if (It == TableData.Rows.end())
					{
						continue;
					}
					Before.emplace_back(Id, It->second);
					for (const auto& [Key, Value] : Vals)
					{
						It->second[Key] = Value;
					}
				}
				try
				{
					for (const auto& [Id, Fields] : Before)
					{
						Shared->Verify(Table, TableData, Id, TableData.Rows[Id], "updating records");
					}
				}
				catch (...)
				{ // a statement that fails changes nothing
					for (const auto& [Id, Fields] : Before)
					{
						TableData.Rows[Id] = Fields;
					}
					throw;
				}
				if (!bInTx)
				{
					Before.clear();
				}
				if (!Before.empty())
				{
					Remember([Table, Before](FData& Data)
					{
						for (const auto& [Id, Fields] : Before)
						{
							Data.Tables[Table].Rows[Id] = Fields;
						}
					});
				}
			}

			void Remove(const std::string& Table, const std::vector<st_id>& Ids) override
			{
				FLock Lock(Shared->Mu);
				FTable& TableData = Shared->Tables[Table];
				std::vector<std::pair<st_id, FFields>> Before;
				for (st_id Id : Ids)
				{
					auto It = TableData.Rows.find(Id);
					if (It == TableData.Rows.end())
					{
						continue;
					}
					if (bInTx)
					{
						Before.emplace_back(Id, std::move(It->second));
					}
					TableData.Rows.erase(It);
				}
				if (!Before.empty())
				{
					Remember([Table, Before](FData& Data)
					{
						for (const auto& [Id, Fields] : Before)
						{
							Data.Tables[Table].Rows[Id] = Fields;
						}
					});
				}
			}

			std::vector<std::vector<FVal>> Read(const std::string& Table, const std::vector<st_id>& Ids,
			                                    const std::vector<std::string>& Cols) override
			{
				FLock Lock(Shared->Mu);
				FTable& TableData = Shared->Tables[Table];
				std::vector<std::vector<FVal>> Out(Ids.size());
				for (size_t Index = 0; Index < Ids.size(); ++Index)
				{
					auto It = TableData.Rows.find(Ids[Index]);
					if (It == TableData.Rows.end())
					{
						continue;
					}
					for (const std::string& Column : Cols)
					{
						auto Found = It->second.find(Column);
						Out[Index].push_back(Found == It->second.end() ? FVal{} : Found->second);
					}
					if (Cols.empty())
					{
						Out[Index].push_back(FVal{});
					}
				}
				return Out;
			}

			std::vector<st_id> Search(const std::string& Table, const std::vector<FStoreTerm>& Terms, const FStorePage& Page) override
			{
				FLock Lock(Shared->Mu);
				FTable& TableData = Shared->Tables[Table];
				std::vector<st_id> Out;
				if (Page.Order.empty() || (Page.Order[0].Column == "id" && !Page.Order[0].bDescending))
				{ // rows are kept in id order: stop as soon as the page is full
					uint32_t Skipped = 0;
					for (const auto& [Id, Row] : TableData.Rows)
					{
						if (!Shared->Meets(Id, Row, Terms))
						{
							continue;
						}
						if (Skipped < Page.Offset)
						{
							++Skipped;
							continue;
						}
						Out.push_back(Id);
						if (Page.Limit && Out.size() >= Page.Limit)
						{
							break;
						}
					}
					return Out;
				}
				std::vector<std::pair<st_id, const FFields*>> Found;
				for (const auto& [Id, Row] : TableData.Rows)
				{
					if (Shared->Meets(Id, Row, Terms))
					{
						Found.emplace_back(Id, &Row);
					}
				}
				const auto KeyOf = [](const std::pair<st_id, const FFields*>& Record, const std::string& Column)
				{
					if (Column == "id")
					{
						return FVal::OfInt(Record.first);
					}
					auto It = Record.second->find(Column);
					return It == Record.second->end() ? FVal() : It->second;
				};
				std::sort(Found.begin(), Found.end(), [&](const auto& Left, const auto& Right)
				{
					for (const FStoreOrder& Key : Page.Order)
					{
						const FVal LeftValue = KeyOf(Left, Key.Column), RightValue = KeyOf(Right, Key.Column);
						// A record without a value counts as larger than any value.
						const int Order = LeftValue.IsNull() || RightValue.IsNull()
						                      ? static_cast<int>(LeftValue.IsNull()) - static_cast<int>(RightValue.IsNull())
						                      : Compare(LeftValue, RightValue);
						if (Order != 0)
						{
							return Key.bDescending ? Order > 0 : Order < 0;
						}
					}
					return Left.first < Right.first;
				});
				for (size_t Index = Page.Offset; Index < Found.size() && (!Page.Limit || Out.size() < Page.Limit); ++Index)
				{
					Out.push_back(Found[Index].first);
				}
				return Out;
			}

			// The start of the hour, day, week, month, quarter or year a date falls in, on the clock of `Zone` (none: UTC).
			static FVal Truncated(FVal Value, const std::string& To, const std::string& Zone)
			{
				if (To.empty() || Value.IsNull())
				{
					return Value;
				}
				constexpr int64_t DayMicros = 86400000000LL, HourMicros = 3600000000LL;
				const bool bTime = Value.Type == ST_DATETIME;
				if (!Zone.empty())
				{
					const std::chrono::sys_time<std::chrono::microseconds> At{std::chrono::microseconds(Value.IntValue)};
					Value.IntValue = std::chrono::locate_zone(Zone)->to_local(At).time_since_epoch().count();
				}
				if (To == "hour")
				{
					Value.IntValue -= ((Value.IntValue % HourMicros) + HourMicros) % HourMicros;
					return Value;
				}
				int64_t Days = bTime ? (Value.IntValue >= 0 ? Value.IntValue / DayMicros : -((-Value.IntValue + DayMicros - 1) / DayMicros)) : Value.IntValue;
				const FDateValue Day{Days};
				if (To == "week")
				{
					Days -= ((Days % 7) + 7 + 3) % 7; // 1970-01-01 was a Thursday; weeks start on Monday
				}
				else if (To == "month")
				{
					Days = FDateValue::Of(Day.Year(), Day.Month(), 1).Days;
				}
				else if (To == "quarter")
				{
					Days = FDateValue::Of(Day.Year(), (Day.Month() - 1) / 3 * 3 + 1, 1).Days;
				}
				else if (To == "year")
				{
					Days = FDateValue::Of(Day.Year(), 1, 1).Days;
				}
				FVal Out = Value;
				Out.IntValue = bTime ? Days * DayMicros : Days;
				return Out;
			}

			// The records each record is linked to, for grouping by them.
			std::map<st_id, std::vector<FVal>> LinksOf(const FStoreGroup& By)
			{
				std::map<st_id, std::vector<FVal>> Out;
				if (By.Rel.Table.empty()) // untested (never so): no table has no name, so no link is found in it
				{
					return Out;
				}
				const std::set<st_id> Only(By.Only ? By.Only->begin() : std::vector<st_id>::const_iterator(), By.Only ? By.Only->end() : std::vector<st_id>::const_iterator());
				bool bSwapped;
				for (const auto& [First, Second] : Shared->Relation(By.Rel, bSwapped).Pairs)
				{
					const st_id Mine = bSwapped ? Second : First, Other = bSwapped ? First : Second;
					if (!By.Only || Only.contains(Other))
					{
						Out[Mine].push_back(FVal::OfInt(Other));
					}
				}
				return Out;
			}

			std::vector<std::vector<FVal>> Group(const std::string& Table, const std::vector<FStoreTerm>& Terms, const std::vector<FStoreGroup>& By,
			                                     const std::vector<FStoreAggregate>& Aggregates, const FStorePage& Page) override
			{
				FLock Lock(Shared->Mu);
				struct FLess
				{ // groups in the order of their values, those without one last
					bool operator()(const std::vector<FVal>& Left, const std::vector<FVal>& Right) const
					{
						for (size_t Index = 0; Index < Left.size(); ++Index)
						{
							if (Left[Index].IsNull() != Right[Index].IsNull())
							{
								return Right[Index].IsNull();
							}
							const int Order = Left[Index].IsNull() ? 0 : Compare(Left[Index], Right[Index]);
							if (Order != 0)
							{
								return Order < 0;
							}
						}
						return false;
					}
				};
				struct FOne
				{
					int64_t Filled = 0, Whole = 0;
					double Sum = 0;
					FVal Least, Most;
					std::set<std::vector<FVal>, FLess> Seen;
				};
				struct FTotals
				{
					int64_t Records = 0;
					std::vector<FOne> Each;
				};
				std::map<std::vector<FVal>, FTotals, FLess> Groups;
				const auto Cell = [](st_id Id, const FFields& Row, const std::string& Column)
				{
					if (Column == "id")
					{
						return FVal::OfInt(Id);
					}
					auto Found = Row.find(Column);
					return Found == Row.end() ? FVal{} : Found->second;
				};
				std::vector<std::map<st_id, std::vector<FVal>>> Links;
				for (const FStoreGroup& One : By)
				{
					Links.push_back(LinksOf(One));
				}
				for (const auto& [Id, Row] : Shared->Tables[Table].Rows)
				{
					if (!Shared->Meets(Id, Row, Terms))
					{
						continue;
					}
					std::vector<std::vector<FVal>> Of(1); // the groups the record is in: several where it is grouped by a list of links
					for (size_t Index = 0; Index < By.size(); ++Index)
					{
						const FStoreGroup& One = By[Index];
						std::vector<FVal> Values;
						if (One.Rel.Table.empty())
						{
							Values.push_back(Truncated(Cell(Id, Row, One.Column), One.Granularity, One.Zone));
						}
						else if (const auto Found = Links[Index].find(Id); Found != Links[Index].end())
						{
							Values = Found->second;
						}
						else
						{
							Values.emplace_back(); // no link: the group for none
						}
						std::vector<std::vector<FVal>> Longer;
						for (const std::vector<FVal>& Start : Of)
						{
							for (const FVal& Value : Values)
							{
								Longer.push_back(Start);
								Longer.back().push_back(Value);
							}
						}
						Of = std::move(Longer);
					}
					for (const std::vector<FVal>& Key : Of)
					{
						FTotals& Totals = Groups[Key];
						Totals.Each.resize(Aggregates.size());
						++Totals.Records;
						for (size_t Index = 0; Index < Aggregates.size(); ++Index)
						{
							if (Aggregates[Index].Fn == EAggregate::Records)
							{
								continue;
							}
							const FVal Value = Cell(Id, Row, Aggregates[Index].Column);
							if (Value.IsNull())
							{
								continue;
							}
							FOne& One = Totals.Each[Index];
							++One.Filled;
							One.Whole += Value.Type == ST_FLOAT ? 0 : Value.IntValue;
							One.Sum += Value.Type == ST_FLOAT ? Value.FloatValue : static_cast<double>(Value.IntValue);
							if (One.Least.IsNull() || Compare(Value, One.Least) < 0)
							{
								One.Least = Value;
							}
							if (One.Most.IsNull() || Compare(Value, One.Most) > 0)
							{
								One.Most = Value;
							}
							if (Aggregates[Index].Fn == EAggregate::Different)
							{
								One.Seen.insert({Value});
							}
						}
					}
				}
				if (By.empty() && Groups.empty())
				{ // totals over nothing are still one row, as in SQL
					Groups[{}].Each.resize(Aggregates.size());
				}
				std::vector<std::vector<FVal>> Out;
				for (const auto& [Key, Totals] : Groups)
				{
					std::vector<FVal> Line = Key;
					for (size_t Index = 0; Index < Aggregates.size(); ++Index)
					{
						const FOne& One = Totals.Each[Index];
						const bool bWhole = Aggregates[Index].Ftype == ST_F_INT;
						FVal Value;
						switch (Aggregates[Index].Fn)
						{
							case EAggregate::Records:
								Value = FVal::OfInt(Totals.Records);
								break;
							case EAggregate::Sum:
								if (One.Filled)
								{
									Value = bWhole ? FVal::OfInt(One.Whole) : FVal{};
									if (!bWhole)
									{
										Value.Type = ST_FLOAT;
										Value.FloatValue = One.Sum;
									}
								}
								break;
							case EAggregate::Average:
								if (One.Filled)
								{
									Value.Type = ST_FLOAT;
									Value.FloatValue = One.Sum / static_cast<double>(One.Filled);
								}
								break;
							case EAggregate::Least:
								Value = One.Least;
								break;
							case EAggregate::Most:
								Value = One.Most;
								break;
							case EAggregate::Filled:
								Value = FVal::OfInt(One.Filled);
								break;
							case EAggregate::Different:
								Value = FVal::OfInt(static_cast<int64_t>(One.Seen.size()));
								break;
						}
						Line.push_back(std::move(Value));
					}
					Out.push_back(std::move(Line));
				}
				std::stable_sort(Out.begin(), Out.end(), [&](const std::vector<FVal>& Left, const std::vector<FVal>& Right)
				{
					for (const auto& [Column, bDescending] : Page.ByResult)
					{
						const FVal &One = Left[Column], &Other = Right[Column];
						if (One.IsNull() != Other.IsNull())
						{
							return Other.IsNull(); // without a value: last, whichever way
						}
						const int Order = One.IsNull() ? 0 : Compare(One, Other);
						if (Order != 0)
						{
							return bDescending ? Order > 0 : Order < 0;
						}
					}
					return false;
				});
				Out.erase(Out.begin(), Out.begin() + static_cast<std::ptrdiff_t>(std::min<size_t>(Page.Offset, Out.size())));
				if (Page.Limit && Out.size() > Page.Limit) // untested (> as >=): a list already as long as asked keeps its length
				{
					Out.resize(Page.Limit);
				}
				return Out;
			}

			int64_t Count(const std::string& Table, const std::vector<FStoreTerm>& Terms, uint32_t Most) override
			{
				FLock Lock(Shared->Mu);
				int64_t Total = 0;
				for (const auto& [Id, Row] : Shared->Tables[Table].Rows)
				{
					if (Most && Total == Most)
					{
						break;
					}
					Total += Shared->Meets(Id, Row, Terms) ? 1 : 0;
				}
				return Total;
			}
		};

	} // namespace

	std::unique_ptr<IStore> MakeMemoryStore(const std::string& Name)
	{
		if (Name.empty())
		{
			return std::make_unique<FMemoryStore>(std::make_shared<FData>());
		}
		// A named store outlives the database that used it, so a test can close and open it again.
		static std::mutex KeptMu;
		static std::map<std::string, std::shared_ptr<FData>> Kept;
		std::lock_guard Lock(KeptMu);
		std::shared_ptr<FData>& Data = Kept[Name];
		if (!Data)
		{
			Data = std::make_shared<FData>();
		}
		return std::make_unique<FMemoryStore>(Data);
	}

} // namespace Strata::Core
