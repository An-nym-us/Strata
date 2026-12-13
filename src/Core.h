// Internal declarations of the Strata host runtime.
#pragma once

#include "Strata/Base.h"
#include "Strata/Host.h"
#include "Strata/Sdk.h"

#include <array>
#include <atomic>
#include <charconv>
#include <cstdint>
#include <cstdlib>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <shared_mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace pugi
{
	class xml_document;
}

namespace Strata::Core
{

	// ---- owned dynamic value ----------------------------------------------------

	struct FVal
	{
		uint32_t Type = ST_NULL;
		int64_t IntValue = 0;
		double FloatValue = 0;
		std::string StringValue;

		static FVal From(const st_value& Value);
		static FVal OfInt(int64_t Value)
		{
			FVal Result;
			Result.Type = ST_INT;
			Result.IntValue = Value;
			return Result;
		}
		static FVal OfStr(std::string Text)
		{
			FVal Result;
			Result.Type = ST_STR;
			Result.StringValue = std::move(Text);
			return Result;
		}
		st_value View() const;
		bool IsNull() const
		{
			return Type == ST_NULL;
		}
		// Text or bytes: the value is in StringValue.
		bool IsText() const
		{
			return Type == ST_STR || Type == ST_BYTES;
		}
		double Num() const
		{
			return Type == ST_FLOAT ? FloatValue : static_cast<double>(IntValue);
		}
		std::string Text() const;
	};
	int Compare(const FVal& Left, const FVal& Right);
	// Checks that `In` is JSON and gives it back in one fixed spelling; false if it is not JSON,
	// or nested deeper than JSON from a request may be (DeepestJson).
	bool NormalizeJson(const std::string& In, std::string& Out);
	// Whether JSON text opens more than `Most` brackets inside each other, found in one pass
	// without reading it. What reads JSON calls itself once per level, so a text of a million
	// brackets would run the program out of stack: this is checked before anything reads it.
	bool NestedDeeperThan(std::string_view Json, int Most);
	inline constexpr int DeepestJson = 64;

	// ---- names and methods (process-wide) ----------------------------------------

	st_name MakePermanentName(std::string_view Text);
	st_name FindPermanentName(std::string_view Text); // 0 if nothing has used this name yet; never adds it

	// A name once interned is kept for as long as the process runs, so only code may make one: the texts
	// in it are counted, those a request can think up are not. A text from outside gets its name from
	// MakeRequestName: the kept one if there is one, else one that is lent, which means nothing once the
	// FRequestNamesScope it was made in is over. Lent names belong to the thread that answers the request.
	st_name MakeRequestName(std::string_view Text);
	inline constexpr st_name RequestNameBit = 0x80000000u;
	class FRequestNamesScope
	{
	public:
		FRequestNamesScope();
		~FRequestNamesScope();
		FRequestNamesScope(const FRequestNamesScope&) = delete;
		FRequestNamesScope& operator=(const FRequestNamesScope&) = delete;

	private:
		size_t Before; // how many were lent when it began: one request may answer inside another
	};
	// Whether two names are one text: code may have made a name kept after it was lent to a request.
	bool IsSameName(st_name Left, st_name Right);
	std::string NameToText(st_name Name);
	st_str NameToTextView(st_name Name);

	// A text with its letters A to Z made small, whatever the computer's language; other letters stay.
	std::string Lower(std::string_view Text);
	uint32_t MethodId(st_name Name, uint64_t Sig);
	uint32_t MethodFind(st_name Name);
	uint32_t MethodCount();
	uint64_t MethodSig(uint32_t Id);
	st_name MethodName(uint32_t Id);

	// ---- definitions (what apps declare; shared by every database) ----------------

	struct FAppDef;

	struct FFieldDef
	{
		st_name Name = 0;
		uint32_t Type = ST_F_KEEP;
		std::vector<std::pair<st_name, FVal>> Attrs;
	};

	struct FMethodImpl
	{
		uint32_t Method;
		void* Fn;
		st_thunk Thunk;
	};

	// Search operators as Odoo writes them, each name once; the spellings after the first of an operator are also read.
	inline constexpr std::pair<const char*, st_op> OpNames[] = {{"=", ST_EQ}, {"!=", ST_NE}, {"<", ST_LT}, {"<=", ST_LE}, {">", ST_GT}, {">=", ST_GE}, {"like", ST_LIKE}, {"ilike", ST_ILIKE}, {"in", ST_IN}, {"not in", ST_NOT_IN}, {"not like", ST_NOT_LIKE}, {"not ilike", ST_NOT_ILIKE}, {"=like", ST_EQ_LIKE}, {"=ilike", ST_EQ_ILIKE}, {"child_of", ST_CHILD_OF}, {"parent_of", ST_PARENT_OF}, {"<>", ST_NE}, {"==", ST_EQ}};

	// A rule as an app declares it.
	struct FConstraintDef
	{
		uint32_t Kind = 0;
		st_name Name = 0; // the rule's name, or the method's
		std::vector<st_name> Fields;
		struct FCondition
		{
			st_name Field;
			uint32_t Op;
			FVal Value;
			std::vector<st_id> Ids;
		};
		std::vector<FCondition> Check;
		std::string Message;
	};
	// Search conditions as an app gave them, kept by the host (their texts and id lists are copied).
	std::vector<FConstraintDef::FCondition> KeepConditions(const st_domain* Domain);
	// The same conditions as search terms again; they point into `Conditions`, which must outlive them.
	std::vector<st_term> TermsOf(const std::vector<FConstraintDef::FCondition>& Conditions);

	// A record rule as an app declares it (def_rule): the ir.rule "<app>.<Key>".
	struct FRecordRuleDef
	{
		st_name Key = 0;
		std::string TextKey;  // "Namespace,Key": what its sentence is translated under
		std::string Sentence; // what administrators read; the ir.rule's name
		std::vector<FConstraintDef::FCondition> Domain;
		uint32_t Perms = ST_PERM_ALL;
		uint32_t Flags = 0; // st_rule_flags
	};
	// Conditions written as Odoo writes a domain, for ir.rule's domain_force: shown and compared, never
	// read back. A stand-in for the user is written as Odoo's rule context has it (user.id, company_ids).
	std::string DomainText(const std::vector<FConstraintDef::FCondition>& Conditions);
	// A record rule an app's code switches on for a role (def_rule_on).
	struct FRuleSwitchDef
	{
		std::string Rule;  // as given: a key of the declaring app's, or "<app>.<key>"
		std::string Role;  // the role's external id
		uint32_t Mode = 0; // st_rule_mode
	};

	struct FModelDef
	{
		FAppDef* App = nullptr;
		st_name Name = 0;
		bool bExtends = false;
		std::vector<st_name> Inherit;
		std::vector<std::pair<st_name, st_name>> Delegates; // parent model -> link field
		std::vector<std::pair<st_name, FVal>> Attrs;
		std::deque<FFieldDef> Fields;
		std::vector<FMethodImpl> Methods;
		std::vector<FConstraintDef> Constraints;
		std::vector<FRecordRuleDef> RecordRules;
		std::vector<FRuleSwitchDef> RuleSwitches;

		const FVal* Attr(st_name Key) const;
		FFieldDef& Field(st_name Name);
	};

	struct FServiceDef
	{
		st_name Name;
		uint32_t Scope;
		st_service_new Make;
		st_service_free Free;
	};
	struct FHookDef
	{
		uint32_t Kind;
		st_hook_fn Fn;
	};
	struct FSubDef
	{
		st_name Event;
		st_event_fn Fn;
		void* User;
	};

	struct FAppDef
	{
		std::string Name, Version, Summary, Path, Error;
		std::vector<std::string> Depends; // the names of the apps in Needs
		// One app this one depends on: the oldest version it accepts ("": any; "1.2" takes 1.2 or
		// newer, below 2.0), and the version and interface of it that the build saw ("": not known).
		struct FNeed
		{
			std::string App, Min, Built, Interface;
		};
		std::vector<FNeed> Needs;
		std::vector<std::string> After; // apps it is set up after when they are installed too; no need for them
		std::string Interface;          // a fingerprint of this app's headers, given by its build; "" if not known
		std::deque<FModelDef> Models;
		std::vector<FServiceDef> Services;
		std::vector<FHookDef> Hooks;
		std::vector<FSubDef> Subs;
		// What it ships besides code; the bytes live in the app's library.
		struct FFile
		{
			std::string Name; // "data/sequences.xml"; for texts, the language
			std::string_view Bytes;
		};
		std::vector<FFile> Data, Texts;
		struct FMigration
		{
			std::string Version;
			st_hook_fn Fn;
		};
		std::vector<FMigration> Migrations;
		void* Lib = nullptr;
	};

	// ---- storage interface --------------------------------------------------------

	struct FColumnSpec
	{
		std::string Name;
		uint32_t Type;
		bool bRequired;
		int Digits = -1; // a Float with a set number of decimals is stored exactly
	};
	struct FStoreLink;
	// One search condition: either a comparison on a column of the searched table
	// ("id" included), or a condition on the records it is linked to.
	struct FStoreTerm
	{
		std::string Column;
		uint32_t Op = 0;
		FVal Value;
		std::vector<st_id> Ids;           // the list for ST_IN / ST_NOT_IN
		std::shared_ptr<FStoreLink> Link; // set: this is a condition on linked records
		// Not `Leaf`: this combines the conditions in `Parts` and compares nothing itself.
		enum EGroup
		{
			Leaf,
			All, // every part holds (no parts: always true)
			Any, // at least one part holds
			Not  // the parts do not all hold
		} Group = Leaf;
		std::vector<FStoreTerm> Parts;
	};
	// "A linked record exists that meets `Terms`" (or, with `bNegate`, none does).
	struct FStoreLink
	{
		enum EKind
		{
			Parent,   // the record this table's `Column` points at, in `Table`
			Children, // the records of `Table` whose `Column` points at this record
			Related   // the records of `Table` linked through the relation table `Rel`
		} Kind = Parent;
		std::string Table, Column;
		std::string Rel, RelMine, RelOther; // Related: relation table and its two columns
		std::vector<FStoreTerm> Terms;
		bool bNegate = false;
	};
	// The order of a search result and the slice of it wanted. Records without a
	// value come after those with one, as PostgreSQL has it.
	struct FStoreOrder
	{
		std::string Column;
		bool bDescending = false;
	};
	// A many2many relation table, seen from one side: col1 holds this side's ids.
	struct FRelSpec
	{
		std::string Table, Col1, Col2;
	};
	// Grouping done by the store.
	struct FStoreGroup
	{
		std::string Column;
		std::string Granularity; // for dates: "", hour, day, week, month, quarter or year
		uint32_t Ftype = 0;
		std::string Zone; // for moments: the time zone whose clock says what a day is; none: UTC
		// A list of links to group by, in place of a column: a record is in the group of each record
		// it is linked to, and in the one for none when it has no link (of those in `Only`, if set).
		FRelSpec Rel;
		std::optional<std::vector<st_id>> Only;
	};
	enum class EAggregate : uint32_t
	{
		Records, // how many records are in the group
		Sum,
		Average,
		Least,
		Most,
		Filled,   // how many have a value
		Different // how many different values
	};
	struct FStoreAggregate
	{
		std::string Column; // none for Records
		EAggregate Fn = EAggregate::Records;
		uint32_t Ftype = 0;
	};
	struct FStorePage
	{
		std::vector<FStoreOrder> Order; // none: by id
		uint32_t Limit = 0;             // 0: no limit
		uint32_t Offset = 0;
		// Grouping: the columns of the result to order by before the groups themselves, and whether largest first.
		std::vector<std::pair<uint32_t, bool>> ByResult;
	};
	// A rule the store keeps for a table: either no two rows share the values of
	// `Unique`, or every row meets `Check` (a condition on a row with no value passes, as in SQL).
	struct FStoreConstraint
	{
		std::string Name;
		std::vector<std::string> Unique;
		std::vector<FStoreTerm> Check;
	};
	using FRow = std::vector<std::pair<std::string, FVal>>;
	// Why a store refuses `Rel`: its table is already there with other columns (`Have`, listed
	// with ", "), kept from an app that left or from an earlier version. Its rows would be read
	// as links of other models, so the install stops instead.
	inline std::string RelationMismatch(const FRelSpec& Rel, const std::string& Have)
	{
		return "the relation table '" + Rel.Table + "' is already there with the columns (" + Have + "), not (" + Rel.Col1 + ", " + Rel.Col2 +
		       "): give the many2many a table of its own with Relation()";
	}
	using FIdPairs = std::vector<std::pair<st_id, st_id>>;

	// Tables of a database, and columns of tables that stay (table, column): what goes when an app is uninstalled.
	struct FStoredParts
	{
		std::vector<std::string> Tables;
		std::vector<std::pair<std::string, std::string>> Columns;
	};

	struct IStore
	{
		virtual ~IStore() = default;
		// Another connection to the same data. Every environment works on one of
		// its own, inside a transaction: begin, then commit or rollback.
		virtual std::unique_ptr<IStore> Connect() = 0;
		virtual void Begin() = 0;
		virtual void Commit() = 0;
		virtual void Rollback() = 0; // never throws
		virtual void Savepoint(const std::string& Name) = 0;
		virtual void RollbackTo(const std::string& Name) = 0; // the savepoint stays until released
		virtual void Release(const std::string& Name) = 0;
		// Asks the server for nothing, to learn whether the connection still answers: one that
		// waited long may have been dropped (a restart, a firewall, a timeout) with no word of it.
		virtual bool Alive()
		{
			return true; // untested: a store without a connection (memory) would only be fetched again, the same one
		}
		// False once a connection is broken or stuck mid-transaction; it is then not used again.
		virtual bool Reusable()
		{
			return true;
		}
		virtual void EnsureTable(const std::string& Table, const std::vector<FColumnSpec>& Cols) = 0;
		// Deletes tables and columns with all they hold, as a part of the transaction that is open.
		virtual void DeleteStored(const FStoredParts& Parts) = 0;
		// Tells the database itself that `Column` refers to records of `Target`, so
		// it guards the link even against changes made outside Strata.
		virtual void EnsureReference(const std::string&, const std::string&, const std::string&, uint32_t)
		{
		}
		// The end of one made before: a link that Strata keeps right by itself.
		virtual void DropReference(const std::string&, const std::string&)
		{
		}
		// What is known of a row that is added, for a store that sends many together.
		struct FInsertHint
		{
			bool bCertain = false;          // nothing the database checks can refuse it: it may go out later, with others
			std::vector<std::string> Links; // the tables it links to: rows of theirs that wait go out before it
		};
		virtual st_id Insert(const std::string& Table, const FRow& Row, const FInsertHint& Hint) = 0;
		st_id Insert(const std::string& Table, const FRow& Row)
		{
			return Insert(Table, Row, FInsertHint{});
		}
		// The same with an id the caller chose, which leaves the table's own numbering alone: for a
		// record that only exists while a form is being worked out and is taken back right after.
		virtual void InsertAt(const std::string& Table, st_id Id, const FRow& Row) = 0;
		virtual void Update(const std::string& Table, const std::vector<st_id>& Ids, const FRow& Vals) = 0;
		// Several fields of many records, each record its own values: Rows[i] goes to Ids[i], in the order of Columns.
		// An id appears once.
		virtual void UpdateRows(const std::string& Table, const std::vector<std::string>& Columns, const std::vector<st_id>& Ids, const std::vector<std::vector<FVal>>& Rows)
		{
			for (size_t Index = 0; Index < Ids.size(); ++Index)
			{
				FRow Values;
				for (size_t Column = 0; Column < Columns.size(); ++Column)
				{
					Values.emplace_back(Columns[Column], Rows[Index][Column]);
				}
				Update(Table, {Ids[Index]}, Values);
			}
		}
		// A search that brings these fields of what it finds along, in one go.
		virtual void SearchRead(const std::string& Table, const std::vector<FStoreTerm>& Terms, const FStorePage& Page, const std::vector<std::string>& Cols,
		                        std::vector<st_id>& Ids, std::vector<std::vector<FVal>>& Rows);
		virtual void Remove(const std::string& Table, const std::vector<st_id>& Ids) = 0;
		// One entry per id, in order; an empty entry means the record does not exist.
		virtual std::vector<std::vector<FVal>> Read(const std::string& Table, const std::vector<st_id>& Ids,
		                                            const std::vector<std::string>& Cols) = 0;
		virtual std::vector<st_id> Search(const std::string& Table, const std::vector<FStoreTerm>& Terms, const FStorePage& Page) = 0;
		// How many rows meet the terms; with `Most`, counting stops there.
		virtual int64_t Count(const std::string& Table, const std::vector<FStoreTerm>& Terms, uint32_t Most = 0) = 0;
		// One row per group: the group's values, then the totals. Groups come in the order of their values, none last.
		virtual std::vector<std::vector<FVal>> Group(const std::string& Table, const std::vector<FStoreTerm>& Terms, const std::vector<FStoreGroup>& By,
		                                             const std::vector<FStoreAggregate>& Aggregates, const FStorePage& Page) = 0;
		// Between the two, rows given to Insert may be held back and sent together.
		// Ending with `bKeep` off drops the ones still held.
		virtual void BeginBatch()
		{
		}
		virtual void EndBatch(bool)
		{
		}
		// Makes looking records up by `Column` fast. Stores that scan anyway ignore it.
		virtual void EnsureIndex(const std::string&, const std::string&)
		{
		}
		// The rules of a table, all of them: a rule that is missing is added. Breaking
		// one makes the change fail with a message that has the rule's name in double quotes.
		// One that is no longer among them, or says something else now, goes.
		virtual void EnsureConstraints(const std::string&, const std::vector<FStoreConstraint>&)
		{
		}
		// Relation tables. Results are (col1 id, col2 id), sorted.
		virtual void EnsureRelation(const FRelSpec& Rel) = 0;
		virtual FIdPairs RelRead(const FRelSpec& Rel, const std::vector<st_id>& Ids1) = 0;
		// `bCertain`: all of the records are known to be there (as FInsertHint says it of a row).
		virtual void RelAdd(const FRelSpec& Rel, st_id Id1, const std::vector<st_id>& Ids2, bool bCertain = false) = 0;
		// ids2 == nullptr removes every link of ids1.
		virtual void RelRemove(const FRelSpec& Rel, const std::vector<st_id>& Ids1, const std::vector<st_id>* Ids2) = 0;
		// For one2many: (parent id, child id) of the rows of `Table` whose `Column` is one of `Parents`, sorted.
		virtual FIdPairs Children(const std::string& Table, const std::string& Column, const std::vector<st_id>& Parents) = 0;
		// Adds to a whole-number column of one row in one step; gives the value it had.
		virtual int64_t Increment(const std::string& Table, const std::string& Column, st_id Id, int64_t By)
		{
			const std::vector<std::vector<FVal>> Rows = Read(Table, {Id}, {Column});
			if (Rows.empty() || Rows[0].empty())
			{
				throw FError("the record does not exist");
			}
			const int64_t Was = Rows[0][0].IsNull() ? 0 : Rows[0][0].IntValue;
			Update(Table, {Id}, FRow{{Column, FVal::OfInt(Was + By)}});
			return Was;
		}
		// The installed apps, for stores that outlive the process.
		virtual std::vector<std::string> LoadApps()
		{
			return {};
		}
		virtual void SaveApps(const std::set<std::string>&)
		{
		}
	};
	// Name "": a store of its own. A name: the store kept under it for the life of the process.
	std::unique_ptr<IStore> MakeMemoryStore(const std::string& Name = "");
	// Connects with libpq. `Schema` may be empty; both throw Strata::FError on failure.
	std::unique_ptr<IStore> MakePostgresStore(const std::string& Conninfo, const std::string& Schema);

	// ---- registry: the model classes of one database ------------------------------

	struct FModelClass;
	struct FRegistry;
	struct FDatabase;

	// The column a search on `Model` is ordered by when it names `Field`; throws if records cannot be ordered by it.
	std::string OrderColumn(const FModelClass* Model, st_name Field);
	// Search conditions on `Model`, as a store takes them; archived records are not left out.
	std::vector<FStoreTerm> StoreTerms(FModelClass* Model, const st_domain& Domain);
	// Reads an order written as "name desc, id".
	std::vector<FStoreOrder> ParseOrder(const FModelClass* Model, std::string_view Spec);

	inline bool IsMany(uint32_t Ftype)
	{
		return Ftype == ST_F_ONE2MANY || Ftype == ST_F_MANY2MANY;
	}

	struct FField
	{
		st_name Name = 0;
		uint32_t Type = 0;
		uint32_t Slot = 0;
		uint32_t Flags = 0;
		std::string Label, Column, Help;
		bool bHasDefault = false;
		FVal Def;
		st_name Comodel = 0;
		std::vector<std::pair<std::string, std::string>> Selection;
		std::vector<std::string> Apps;   // apps that contributed a definition
		int Digits = -1;                 // Float: decimals kept; -1: as many as the number has
		uint32_t Size = 0;               // Char: the most characters kept; 0: no limit
		bool bIndex = false;             // the database keeps an index on it
		bool bCopy = true;               // carried over when a record is duplicated
		std::vector<std::string> Groups; // the roles (external ids) that see the field; none: everyone does
		bool bCheckCompany = false;      // a link held to records that all the record's companies share (CheckCompanies)
		std::vector<st_name> Marks;      // every attribute switched on for it, an app's own included (fields_with)
		// A setting's own options (FRegistry::SetupSettings): one value for the whole database, the
		// ir.config_parameter key it takes the place of, the role name it answers for.
		bool bForDatabase = false;
		std::string Replaces, ImpliedGroup;
		std::string CurrencyField; // Monetary: the many2one naming the currency
		std::string Domain;        // links: which records a client offers, as declared
		std::string DefaultMethod; // the method that gives the default, if one does
		uint32_t DefaultMethodId = 0;
		std::string GroupExpand; // the method that gives the columns of a board grouped by this link, if one does
		uint32_t GroupExpandId = 0;
		// Relational fields, resolved once every model's fields are known.
		FModelClass* Co = nullptr;              // the model the field refers to
		st_name Inverse = 0;                    // one2many: the many2one on the other model
		uint32_t Ondelete = 0;                  // many2one: an st_ondelete
		std::string RelTable, RelCol1, RelCol2; // many2many
		using FTargets = std::vector<std::pair<FModelClass*, uint32_t>>;
		FTargets Watchers; // many2one: one2many fields elsewhere that list records by this field
		FTargets Mirrors;  // many2many: other fields showing the same relation table
		// Computed and related fields.
		std::string ComputeName;          // the method that works the value out
		uint32_t Compute = 0;             // its method id; 0 for a related field
		std::vector<st_name> Related;     // a related field: the path it reads
		std::vector<std::string> Depends; // the paths the value is worked out from, as declared
		std::string InverseName;          // the method that takes a value given for a computed field
		uint32_t InverseId = 0;
		bool bWriteThrough = false;       // a related field that may be set: the value goes to the record it is read from
		std::vector<st_name> ContextKeys; // a computed field that is not stored: context values it is worked out from
		st_name CurrencyName = 0;         // Monetary: CurrencyField as a name
		st_name ContextDefault = 0;       // "default_<name>": the context key that gives this field its default
		// "When this field changes on some records, work `Slot` of `Target` out again
		// for the records of `Target` that reach them through `Path`" (an empty path:
		// for those same records). `bBoth`: the change moves links, so the records
		// reached before the change count as well as those reached after it.
		struct FTrigger
		{
			FModelClass* Target;
			uint32_t Slot;
			std::string Path;
			bool bBoth;
		};
		std::vector<FTrigger> Triggers;
		bool bInherited = false; // reached through a delegation link
		st_name ViaLink = 0;
		st_name ParentModel = 0;

		bool Required() const
		{
			return (Flags & ST_FF_REQUIRED) != 0;
		}
		bool Computed() const
		{
			return (Flags & ST_FF_COMPUTED) != 0;
		}
		bool Stored() const
		{
			return (Flags & ST_FF_STORED) != 0;
		}
	};

	// Converts a value to the field's storage type; false with a message if it cannot.
	bool Coerce(const FField& Field, const FVal& In, FVal& Out, std::string& Err);
	// The rows of a CSV text: values between `Separator`, quoted with "" where they need it. Lines with
	// nothing on them are left out, or with `bEmptyLines` kept as rows without values. It stops after
	// `Most` values and lines, so that a file made of nothing but commas does not take the memory.
	std::vector<std::vector<std::string>> ParseCsv(std::string_view Bytes, char Separator = ',', bool bEmptyLines = false, size_t Most = SIZE_MAX);
	// Whether a text is UTF-8 as JSON readers and PostgreSQL take it: no stray or overlong bytes, no
	// surrogates, nothing past U+10FFFF.
	bool IsUtf8(std::string_view Text);

	// A base of a model class: either one of its own definitions, or another model class.
	struct FNode
	{
		FModelClass* Cls = nullptr;
		const FModelDef* Def = nullptr;
		bool operator==(const FNode& Other) const
		{
			return Cls == Other.Cls && Def == Other.Def;
		}
	};

	struct FModelClass
	{
		st_model Abi{}; // must stay first: apps read this header directly
		FRegistry* Reg = nullptr;
		st_name Name = 0;
		std::string NameS, Table, Description, OriginApp;
		bool bAbstract = false;
		bool bTransient = false; // a wizard: its records are thrown away after a while
		bool bLogAccess = true;  // keeps create_date, write_date, create_uid and write_uid
		bool bByCode = false;    // its records are made, changed and deleted by code under sudo; a request only reads them
		// A model whose records belong to one of another model, and who may read or change them is who may
		// read or change that one (a message, an activity): the required link to it. 0: access of its own.
		st_name Through = 0;
		// Such a model whose records are each about one field of the record they belong to (a change
		// in its history): the field that holds that field's name. Who may not see the field is not
		// shown the record. 0: none.
		st_name AboutField = 0;
		const FField* ThroughLink() const
		{
			return Through ? &Fields[static_cast<size_t>(Find(Through))] : nullptr;
		}
		// Fields the base model looks after itself; -1: the model has none.
		int CreateDateSlot = -1, WriteDateSlot = -1, CreateUidSlot = -1, WriteUidSlot = -1, ActiveSlot = -1;
		// Whether a field is one of the four that say who made a record and changed it last, and
		// when: the base model writes them, and what a caller gives for them is ignored.
		bool IsLogField(int Slot) const
		{
			return Slot >= 0 && (Slot == CreateDateSlot || Slot == WriteDateSlot || Slot == CreateUidSlot || Slot == WriteUidSlot);
		}
		st_name RecName = 0;
		std::string OrderSpec;          // as declared: "name, id desc"
		std::vector<FStoreOrder> Order; // the same, checked; empty: by id

		// Plain stored fields that were read once, by slot: the next read of one of them brings the
		// others along in the same query (Prefetch). Shared by every request, so it is only ever set.
		std::unique_ptr<std::atomic<bool>[]> ReadBefore;

		std::vector<FNode> Bases;
		std::vector<FNode> Mro;
		std::vector<const FModelDef*> Defs;  // own and inherited definitions, in resolution order
		std::vector<FModelClass*> Ancestors; // sorted, for IsA()
		std::vector<std::pair<st_name, st_name>> Delegates;
		std::vector<FRelSpec> RelCleanup;           // relation rows to drop when a record of this model is deleted
		FField::FTargets RelDependents;             // many2many fields anywhere that may list records of this model
		FField::FTargets Referrers;                 // stored many2one fields anywhere that point at this model
		std::vector<FField::FTrigger> GoneTriggers; // computed fields to work out again when a record of this model is deleted
		std::vector<uint32_t> ComputedSlots;        // this model's own computed fields
		std::vector<uint32_t> MonetarySlots;        // its own Monetary fields
		struct FRule
		{ // kept by the store
			FStoreConstraint Store;
			std::string Message;
		};
		std::vector<FRule> Rules;
		// Record rules (ir.rule) apps declare on the model, checked; Id is the external id "<app>.<key>".
		struct FDeclaredRule
		{
			std::string Id;
			const FRecordRuleDef* Def;
		};
		std::vector<FDeclaredRule> RecordRules;
		struct FCheck
		{ // a method run when one of these fields is written
			uint32_t Method;
			std::vector<uint32_t> Slots;
		};
		std::vector<FCheck> Checks;
		std::vector<FCheck> Onchanges; // methods run when a form changes one of these fields
		bool bReacts = false;          // some computed field depends on this model's fields
		// Records a switched-off app's data files made: kept, but no search finds them, so its
		// screens, menus and jobs do not show or run (filled by FDatabase::Rebuild).
		std::vector<st_id> OffRecords;
		// One of the tables access is worked out from (users, roles, their rights, record rules):
		// a change to it makes every user's access be worked out again (FDatabase::AccessGen).
		// With AccessSlots, only a write naming one of those fields does.
		bool bAccessTable = false;
		std::vector<uint32_t> AccessSlots;

		std::vector<FField> Fields;
		std::unordered_map<st_name, uint32_t> FieldIndex;
		std::vector<st_field_slot> Ftab;
		std::vector<FVal> Defaults; // the default row, by slot
		bool bFieldsDone = false, bFieldsBusy = false;

		std::vector<st_chain> Chains;
		std::vector<std::vector<void*>> ChainFns;
		std::vector<std::vector<st_thunk>> ChainThunks;
		std::vector<std::vector<std::string>> ChainOwner;

		int Find(st_name Field) const
		{
			auto It = FieldIndex.find(Field);
			return It == FieldIndex.end() ? -1 : static_cast<int>(It->second);
		}
		bool IsA(const FModelClass* Other) const;
	};

	struct FRegistry
	{
		std::vector<std::unique_ptr<FModelClass>> Models;
		std::unordered_map<st_name, FModelClass*> ByName;
		std::vector<const FAppDef*> Apps;
		std::unordered_map<st_name, std::vector<FSubDef>> Subs;          // event subscribers of the installed apps
		std::unordered_map<st_name, const FServiceDef*> Services;        // which app provides a service: the first that declares it
		std::unordered_map<st_name, FField::FTargets> ContextDependents; // context key -> computed fields worked out from it
		// The settings apps declare, by name: the fields of res.config.settings and res.users.settings.
		struct FSetting
		{
			enum ELevel
			{
				Database, // one value
				Company,  // one for each company that set it
				User      // one for each user who set it
			} Level = Company;
			FModelClass* Model = nullptr;
			uint32_t Slot = 0;
			bool bSecret = false; // its value is never sent to a client, only whether there is one
			const FField& Field() const
			{
				return Model->Fields[Slot];
			}
		};
		std::map<st_name, FSetting> Settings;
		std::map<std::string, st_name> Switches; // a role name a yes-or-no setting answers for -> the setting

		FModelClass* Get(st_name Name) const
		{
			auto It = ByName.find(Name);
			return It == ByName.end() ? nullptr : It->second;
		}
		// The setting of that name; nullptr for none.
		const FSetting* SettingOf(st_name Key) const
		{
			const auto Found = Settings.find(Key);
			return Found == Settings.end() ? nullptr : &Found->second;
		}
		void Add(const FModelDef& Def); // one definition; throws Strata::FError
		void Setup();                   // resolve order, method chains and fields

	private:
		std::deque<FModelDef> Made; // the definitions of MakeOwnTables
		void MakeOwnTables();
		std::map<FModelClass*, std::vector<FNode>> Memo;
		std::set<FModelClass*> Busy;
		const std::vector<FNode>& Linearize(FModelClass* Model);
		void SetupFields(FModelClass* Model);
		void ResolveRelated();
		void FinishFields(FModelClass* Model);
		void SetupRelations();
		void SetupComputed();
		void SetupConstraints();
		void SetupRecordRules();
		void SetupSettings();
	};

	// ---- environment: one request's working state ---------------------------------

	struct FArena
	{
		std::vector<std::unique_ptr<char[]>> Blocks;
		char* Cur = nullptr;
		size_t Left = 0;
		size_t Total = 0; // bytes held
		void* Alloc(size_t Count);
	};

	struct FEnv;

	struct FCache
	{
		st_cache Abi{}; // must stay first
		FEnv* Env;
		FModelClass* Cls;
		std::vector<st_column> Cols;
		std::vector<std::vector<st_cell>> Cells;
		std::vector<std::vector<uint8_t>> States;
		std::vector<st_id> Ids;
		std::vector<uint8_t> Gone;
		// Whether the environment's user may read the row, where record rules choose: 0 not asked
		// yet, 1 yes, 2 no. Only remembers what storage answered; it holds while SeenEpoch is the environment's.
		std::vector<uint8_t> Seen;
		uint64_t SeenEpoch = 0;
		std::unordered_map<st_id, uint32_t> RowOf;

		FCache(FEnv* Env, FModelClass* Other);
		uint32_t AddRow(st_id Id);
		uint32_t Row(st_id Id);
		void Set(uint32_t Row, uint32_t Slot, const FVal& Value);
		FVal Get(uint32_t Row, uint32_t Slot) const;
		void Sync();
	};

	struct FValsObj
	{
		FEnv* Env;
		std::vector<std::pair<st_name, st_value>> Items;
	};

	// Who an environment does its work for. The host reads this, never the st_env fields an app
	// can reach. The system (the command line, installs, scheduled jobs, base's own records) skips
	// every check; anyone else is checked unless working through the sudo twin.
	struct FPrincipal
	{
		st_id Uid = 1;       // res.users id; 0 while base makes the records that come before any user
		bool bSystem = true; // the system's environment: everything is allowed (Odoo's uid 1, always su)
	};

	// What one user may do, worked out once from the access tables (Access.cpp) and shared by the
	// user's environments until one of those tables changes. Indexed by a model's place in the registry.
	struct FAccessPlan
	{
		uint64_t Gen = 0; // FDatabase::AccessGen when it was worked out
		const FRegistry* Reg = nullptr;
		st_id Partner = 0;            // the user's contact
		st_id Company = 0;            // the company they work for unless the context names another
		std::vector<st_id> Companies; // the companies they may work in
		std::vector<uint8_t> Allow;   // operations (st_perm bits) the user's roles allow on the model
		std::vector<uint8_t> Forbid;  // and those a role forbids, which no allow overrides
		std::vector<uint8_t> Ruled;   // operations a record rule narrows for this user
		struct FRule
		{
			enum EHow
			{
				Global, // holds for everyone
				Allow,  // switched on for a role the user holds: one of these is enough
				Forbid  // forbidden to a role the user holds: its records are out
			} How = Global;
			uint32_t Perms = 0;
			const FRecordRuleDef* Def = nullptr; // none: a rule no installed app declares, which chooses no record
			st_id Id = 0;                        // its ir.rule row
		};
		std::vector<std::vector<FRule>> Rules; // the rules that hold for this user
		std::set<st_id> Roles;                 // the roles the user holds, with the ones those are built on
		// By model, then by field: 1 where the field is kept for roles the user holds none of.
		// A model with no such field has an empty list.
		std::vector<std::vector<uint8_t>> Hidden;
	};

	// The values kept for settings, read once and shared until one of them changes (KeptOf):
	// those every company starts with and each company's own. A user's own are not here.
	struct FSettings
	{
		uint64_t Gen = 0; // FDatabase::AccessGen when they were read
		const FRegistry* Reg = nullptr;
		std::map<st_name, std::map<st_id, FVal>> Values; // setting -> company (0: the one all start with) -> value
		std::map<st_id, st_id> ParentOf;                 // branch -> its parent company
	};

	struct FEnv
	{
		st_env Abi{}; // must stay first
		// The same environment as sudo() gives it to apps: the same caches and user, flagged
		// ST_ENV_SU, with `main` pointing at Abi. Which of the two an app's call came through
		// decides whether checks apply while the host answers it (see Enter).
		st_env SudoAbi{};
		FPrincipal Who;
		bool bSu = true; // checks are skipped for the call being answered: set by Enter, else bSystem
		// The user's access, once needed (PlanOf). While this transaction has changed an access
		// table itself (bWroteAccess) the plan is its own, read through its own transaction.
		std::shared_ptr<const FAccessPlan> Plan;
		std::shared_ptr<const FSettings> Kept;       // the settings, once needed (KeptOf); held the same way
		std::optional<std::map<st_name, FVal>> Mine; // the user's own settings, once needed
		bool bWroteAccess = false;
		bool bPlanning = false; // the plan is being worked out right now
		uint64_t SeenEpoch = 1; // goes up whenever what the user may read can have changed (FCache::Seen)
		// Records made by a batch create, by model, whose create rules are checked once at its end.
		std::map<FModelClass*, std::vector<st_id>>* CreatedInBatch = nullptr;
		FDatabase* Db;
		std::shared_ptr<FRegistry> Reg;
		FArena Arena;
		std::vector<std::unique_ptr<FCache>> Caches;
		std::vector<st_cache*> CachePtrs;
		std::deque<FValsObj> Vals;
		std::string Error;
		std::unordered_map<st_name, std::pair<void*, st_service_free>> Services;
		// Records that are there until this transaction ends, by model index: it made them, or the
		// database let a row link to them and keeps them since. A link to one cannot be refused.
		std::vector<std::unordered_set<st_id>> There;
		bool IsThere(const FModelClass* Model, st_id Id) const;
		void NoteThere(const FModelClass* Model, st_id Id);
		std::set<std::pair<uint32_t, st_id>> Deleting; // (model index, id) of records being deleted right now
		// The environment's own connection and transaction. Both start at the first
		// use of storage and end at commit or rollback.
		std::unique_ptr<IStore> Conn;
		bool bInTx = false;
		int64_t TxNow = 0; // when the transaction began: every record it touches gets this time
		// Context values in force, newest last; each entry is one WithContext().
		std::deque<std::vector<std::pair<st_name, FVal>>> Context;
		// Which of them a request gave (counted from 1; 0: none): what it holds was chosen by
		// whoever sent the request, so its default_<field> values are checked before use (ContextDefault).
		size_t Asked = 0;
		st_id DefaultCompany = 0; // the first company there is, once looked up
		// The companies the user is working in (Odoo's allowed_company_ids), the current one
		// first; none: all of theirs. Set by WorkIn, which checks them.
		std::vector<st_id> Working;
		bool bDraft = false; // a form is being filled in: required fields may be empty, checking methods wait
		bool bLent = false;  // its connection is with a batch being worked on: it cannot reach storage meanwhile
		size_t MemoryUsed() const;
		void CheckMemory(size_t More = 0) const; // throws when over the limit
		const FVal* Ctx(st_name Key) const
		{
			for (auto Frame = Context.rbegin(); Frame != Context.rend(); ++Frame)
			{
				for (const auto& [Name, Value] : *Frame)
				{
					if (IsSameName(Name, Key))
					{
						return &Value;
					}
				}
			}
			return nullptr;
		}
		std::vector<uint32_t> Savepoints; // open ones, oldest first
		uint32_t NextSavepoint = 0;
		// Computed fields. `Todo`: stored values that are out of date, by (model index,
		// slot); they are worked out when read, before a search, and before commit.
		std::map<std::pair<uint32_t, uint32_t>, std::set<st_id>> Todo;
		struct FComputing
		{ // a compute method that is running
			FModelClass* Cls;
			uint32_t Method, Slot;
			std::map<uint32_t, std::vector<st_id>> Assigned; // slot -> records it has set
		};
		std::vector<FComputing> Computing;
		struct FComputed
		{ // a computed value on its way to storage
			uint32_t Model, Slot;
			st_id Id;
			FVal Value;
		};
		std::vector<FComputed> Computed;

		explicit FEnv(FDatabase* Database); // the system's, until SetWho says otherwise
		// One that works with these classes, not the database's newest: what an environment opens
		// beside itself (a batch, another user's access) sees the models it sees, also after an app change.
		FEnv(FDatabase* Database, std::shared_ptr<FRegistry> Classes);
		FEnv(const FEnv&) = delete; // Abi.main and SudoAbi.main point into the object itself
		FEnv& operator=(const FEnv&) = delete;
		~FEnv(); // changes that were not committed are thrown away
		// Works for `Principal` from now on; what apps read of it (uid, flags) follows.
		void SetWho(const FPrincipal& Principal);
		// The environment to hand to app code: the sudo twin while checks are skipped for a user,
		// else the plain one (a system environment's plain one is flagged ST_ENV_SU already).
		st_env* Raw()
		{
			return bSu && !Who.bSystem ? &SudoAbi : &Abi;
		}
		IStore& Store();
		void Commit();
		void Rollback();
		uint32_t Savepoint();
		void SavepointEnd(uint32_t Savepoint, bool bKeep);
		void Forget(); // drops every cached value, so the next read asks storage again
		// What was worked out from the access tables and the settings is worked out again when next needed.
		void ForgetPlan()
		{
			Plan.reset();
			Kept.reset();
		}
		// This transaction changed an access table or a setting: its own plan is worked out again,
		// and everyone's once it commits.
		void AccessWritten()
		{
			bWroteAccess = true;
			ForgetPlan();
			++SeenEpoch;
		}
		FCache* Cache(FModelClass* Cls);
		const st_blob* Blob(std::string_view Text);
		// An error is left pending for the caller: its text, and its kind (st_error_kind).
		void SetError(std::string_view Msg, uint32_t Kind = ST_ERROR_REFUSAL);
		// The same from an exception caught in host code, with its kind: an FAccessError stays one,
		// and one that is not an FError is kept as a fault (Detail::KindOf).
		void Fail(const std::exception& Problem);
		// The pending error is taken off and thrown, as the kind it was left as.
		[[noreturn]] void Rethrow();
		st_rs Rows(FCache* Cache, const std::vector<uint32_t>& Rows);
	};

	// The host's environment behind an st_env, the plain one or its sudo twin. It is not an entry
	// (see Enter): the sudo flag is not set by it. For the few places that only need the object.
	inline FEnv* Owner(const st_env* Raw)
	{
		return reinterpret_cast<FEnv*>(Raw->main);
	}
	// Whether checks are skipped for work that comes through `Raw`: the sudo twin, or the system's environment.
	inline bool IsSuperuser(const st_env* Raw)
	{
		const FEnv* Env = Owner(Raw);
		return Raw == &Env->SudoAbi || Env->Who.bSystem;
	}

	// A call from an app into the host, for as long as it runs: the environment it came through
	// decides whether checks apply (bSu), and the earlier answer is put back at the end, so a call
	// made by code the host itself called keeps its own. Every host function that takes an st_env
	// starts with one; there is no other way from an st_env to its FEnv that sets the flag.
	class FEntry
	{
		FEnv* Env;
		bool bWas;

	public:
		explicit FEntry(st_env* Raw)
			: Env(Owner(Raw)), bWas(Env->bSu)
		{
			Env->bSu = IsSuperuser(Raw);
		}
		~FEntry()
		{
			Env->bSu = bWas;
		}
		FEntry(const FEntry&) = delete;
		FEntry& operator=(const FEntry&) = delete;
		FEnv* operator->() const
		{
			return Env;
		}
		operator FEnv*() const
		{
			return Env;
		}
	};
	[[nodiscard]] inline FEntry Enter(st_env* Raw)
	{
		return FEntry(Raw);
	}
	// The host's environment behind an app-side recordset.
	inline FEnv* HostEnv(const Strata::FRecordset& Records)
	{
		return Owner(Records.RawEnv());
	}
	inline FCache* C(st_cache* Cache)
	{
		return reinterpret_cast<FCache*>(Cache);
	}

	bool CellGet(FEnv* Env, FCache* Cache, uint32_t Row, uint32_t Slot, st_value* Out);
	bool EnsureLoaded(FEnv* Env, FCache* Cache, uint32_t Slot);
	extern std::atomic<size_t> GMemoryLimit; // bytes one environment may hold for records; 0: no limit
	st_rs Browse(FEnv* Env, FCache* Cache, const st_id* Ids, uint32_t Count);
	st_rs RelGet(FEnv* Env, FCache* Cache, uint32_t Row, uint32_t Slot);
	void Flush(FEnv* Env); // works out every stored computed value that is out of date; throws Strata::FError
	struct FRuntime;
	// The language of the work being done on this thread: the context value "lang" last set.
	extern thread_local std::string GLang;
	// Takes one language's .po file into the runtime's tables.
	void AddTexts(FRuntime& Runtime, const std::string& Lang, std::string_view Po);
	// The text kept for (namespace, key) in a language ("fr_BE" falls back to "fr"), if its source is still `Source`.
	const std::string* TextFor(std::string_view Lang, std::string_view Namespace, std::string_view Key, std::string_view Source);
	// Brings what is stored in line with the apps in `Order`: an app that is new to
	// the database gets its data files loaded; one stored at an older version (or
	// named in `Upgrade`) runs its migration steps, gets the stored computed fields that have no values
	// yet (or are worked out in another way than in `Before`) filled, and loads its data files again. The
	// apps in `Fresh` then run their install hooks, and with `bReady` every app its ready hooks.
	// One transaction: throws Strata::FError and changes nothing when any of it fails.
	struct FSync
	{
		std::set<std::string> Upgrade, Fresh;
		const FRegistry* Before = nullptr;
		bool bReady = false;
	};
	void SyncApps(FDatabase& Database, const std::vector<FAppDef*>& Order, const FSync& What);
	// Runs a function of an app's own set-up (a hook, a migration step). What it says went wrong is thrown, after `Where`.
	void RunOwn(FEnv& Env, st_hook_fn Fn, const std::string& Where);
	void RunHooks(FEnv& Env, const FAppDef& App, uint32_t Kind);
	// One data file of `App`, loaded as installing the app loads it: XML (record, menuitem,
	// function, delete), or CSV when `File` ends in .csv (named after its model). Throws
	// Strata::FError naming the app and the file; what it wrote is in Env's transaction.
	void LoadDataFile(FEnv& Env, const std::string& App, const std::string& File, std::string_view Bytes);
	// The external ids ("app.id") an app's data files give records for, or delete, read from the files
	// without loading them. A file that is not well-formed gives none here; loading it says why.
	std::vector<std::string> DataIds(const FAppDef& App);
	// A value written as Python in a view or an action ("[('state', '=', 'draft')]",
	// "{'default_type': 'out'}") as JSON text; false when it is more than plain values.
	bool PythonToJson(std::string_view Source, std::string& Json);
	// The texts an app's menus, window actions and views show, as (namespace, key, source): for translators.
	void ScreenTexts(FDatabase& Database, const std::string& App, std::vector<std::array<std::string, 3>>& Out);
	// What a form being filled in does instead of create and write: the framework's own part
	// only, without the apps' overrides, on a record that is taken back afterwards. An app's
	// create may number a document or tell another system; none of that is for a form that
	// is still being typed in. On failure the environment holds the error and nothing is returned.
	st_rs DraftCreate(FEnv* Env, st_rs Model, st_vals* Values);
	bool DraftWrite(FEnv* Env, st_rs Records, st_vals* Values);
	// get_view on every model, and the check a view goes through when it is saved.
	void DefineViewMethods(FAppDef& App);
	// How an XML document is built, found without one call per level: how deep it goes, how many
	// nodes it has, the most children or attributes one node has, and the characters of its text
	// and attributes. What goes through a view or a data file
	// calls itself once per level, so one nested without end would run the program out of stack:
	// no screen or data file needs more than DeepestXml. What an XPath expression costs grows
	// with the nodes and their children, so a view, with every change made to it, is kept to
	// LargestView nodes, WidestView children or attributes of one node and LongestView characters
	// (no screen needs more either).
	struct FXmlShape
	{
		int Depth = 0;
		int Nodes = 0;
		int Widest = 0;
		size_t Characters = 0;
		// Each text's characters times the elements it is inside: what reading the text of every
		// element (an XPath condition like [field='x'] does) copies.
		size_t DeepText = 0;
		// "<filter> has the attribute 'domain' twice" for the first element that does, or empty.
		// XML does not allow it; the reader used here does, and a reader of the element would then
		// see one of the two and a writer change the other.
		std::string Repeated;
	};
	FXmlShape XmlShape(const pugi::xml_document& Doc);
	inline constexpr int DeepestXml = 100;
	inline constexpr int LargestView = 10000;
	inline constexpr int WidestView = 1000;
	inline constexpr size_t LongestView = 1000000;
	// After an app left: its data records in the models that stay go with it, and its record
	// rules, with the switches its code gave. In `Env`'s transaction, which the caller commits.
	void DropAppRecords(FEnv& Env, const FAppDef& App);
	// The classes of these apps, set up and not in use yet.
	std::shared_ptr<FRegistry> MakeRegistry(const std::set<std::string>& Apps);
	// The tables and columns the database has for the one set of classes and not for the other.
	FStoredParts PartsOnlyIn(const FRegistry& With, const FRegistry& Without);
	// Deletes what an app that left keeps in the database: `Env` works with the classes that stay, `With` has the app's too.
	void DeleteAppData(FEnv& Env, const FRegistry& With);
	// When a database is opened: an app the list of installed apps no longer has, whose own row
	// still says "installed", was being removed when the server stopped, after its models went
	// and before its records did. They go now (its record rules would otherwise hide records).
	void DropLeftovers(FDatabase& Database);
	// Runs `Work` with `Borrower` on `Owner`'s connection, inside its transaction: what both did is
	// committed, or undone, as one. The two may see different classes (an app being removed: its
	// own hook works with its models, what follows without them).
	void Lend(FEnv& Owner, FEnv& Borrower, const std::function<void()>& Work);
	void DefineBaseApp(FAppDef& App);
	void DefineBaseModels(FAppDef& App); // currencies, companies, users, roles, external ids, sequences and the rest
	// The definition of one of an app's own models, for the host to add methods to; throws when the app has none.
	st_modeldef* ModelDefOf(FAppDef& App, std::string_view Model);
	// The checks roles, access rows and record rules go through when they are saved (src/Access.cpp).
	void DefineAccessMethods(FAppDef& App);
	// Whether the environment's user holds the role `Xmlid`, directly or through roles it is built on
	// (Odoo's has_group). Read under sudo. False for no such role, and for no user (uid 0).
	bool HasGroup(FEnv* Env, std::string_view Xmlid);
	// Whether holding the role `Role` can only give its holder more: neither it nor a role it is
	// built on forbids or removes anything, in an access row or a rule, or is a role for sharing.
	// `Su` reads as the system.
	bool RoleOnlyAdds(const Strata::FEnv& Su, st_id Role);
	// The sentence of the record rule with this ir.rule id, in the language of the request (GLang):
	// the text kept under the key the app declared it with ("Namespace,Key"), else the sentence as
	// written. A rule no installed app declares is given by its stored name.
	std::string RuleSentence(FEnv* Env, st_id Rule);
	// Throws unless the environment may do `Perm` (one st_perm) to records of `Model`, as the roles its
	// user holds say (Odoo's check_access_rights, with Strata's remove and forbid; see src/Access.cpp).
	// Passes at once while checks are skipped (sudo, the system).
	void RequireRight(FEnv* Env, const FModelClass* Model, uint32_t Perm);
	// What the environment's user may do (never asked for the system). Worked out under sudo on
	// first use, then kept until an access table changes.
	const FAccessPlan& PlanOf(FEnv* Env);
	// Whether a record rule narrows `Perm` on the model for the environment's user. False under sudo.
	bool Ruled(FEnv* Env, const FModelClass* Model, uint32_t Perm);
	bool Narrowed(FEnv* Env, const FModelClass* Co);
	// The record rules as conditions for the store, all to hold: every global rule, one of the
	// rules switched on for the user's roles (if any is), and none of those forbidden to them.
	// Empty under sudo and where no rule covers the operation. Rules inside are compiled with rules off.
	std::vector<FStoreTerm> RuleTerms(FEnv* Env, FModelClass* Model, uint32_t Perm);
	// The company the user works for now: the context's, which must be one of theirs (else an
	// FAccessError), or the first of those they are working in, or their own.
	st_id UserCompany(FEnv* Env, const FAccessPlan& Plan);
	// Says which of their companies the environment's user is working in (Odoo's
	// allowed_company_ids), the current one first: what UserCompanies stands for in the record
	// rules, and where new records start. None: all of theirs. A company that is not theirs is
	// an FAccessError, unless the list is a choice `bKept` from before (a session's): then what is
	// no longer theirs is dropped, and with nothing left the user works in their own company alone.
	void WorkIn(FEnv* Env, const std::vector<st_id>& Companies, bool bKept = false);
	// The companies the user is working in: what WorkIn said, or else all of theirs.
	std::vector<st_id> WorkingIn(FEnv* Env);
	// Odoo's check_company, for records that can have several companies: each of `Records` may
	// link, through its fields marked CheckCompany, only to records that every one of its companies
	// shares. A model's companies are its company_ids or its one company_id (none: every
	// company's, and then what it links to must be every company's too). `Slots` are the fields
	// written, or null for a new record. Throws an FError naming the field and the record.
	void CheckCompanies(FEnv* Env, FCache* Cache, st_rs Records, const std::vector<uint32_t>* Slots);
	// Throws an FAccessError unless the user may do `Perm` to every one of these records by the
	// record rules: one query. A record that is missing and one that is out of reach read the same.
	void RequireRows(FEnv* Env, FModelClass* Model, uint32_t Perm, const std::vector<st_id>& Ids);
	// The check at the server's edge, before records are sent: the user must be allowed to read
	// every one of them, whatever loaded them into the cache (code under sudo may have, and
	// what sudo loaded can be read again by the same request). Throws an FAccessError.
	void RequireReadable(FEnv* Env, FCache* Cache, const st_rs& Records);
	// Whether the environment's user holds one of these roles (ids of res.groups), directly or
	// through roles built on them. True under sudo.
	bool HoldsAny(FEnv* Env, const std::vector<st_id>& Roles);
	// Whether the environment's user may do `Perm` (one st_perm, or several: any of them) to records
	// of the model, by their roles alone; the record rules are not asked. True under sudo.
	bool Allowed(FEnv* Env, const FModelClass* Model, uint32_t Perm);
	// Whether the user's roles pass a list of roles named by external id, as Odoo's groups= reads
	// it: they hold one of those named plainly ("sale.group_sale_manager") and none of those named
	// with "!" before them; a list of "!" names only passes everyone who holds none of them. A
	// name no installed app has is held by nobody. True under sudo.
	bool HoldsNamed(FEnv* Env, const std::vector<std::string>& Roles);
	// Whether the model is there at all for the environment's user: they are allowed at least one
	// of read, write, create and unlink on it. Whoever is allowed none is answered as for a model
	// that does not exist. True under sudo.
	bool KnowsModel(FEnv* Env, const FModelClass* Model);
	// The time zone of the work ("tz" in the context, as in Odoo), by its name: whose clock says what
	// a day is. Empty: UTC. Throws for a name there is no time zone of.
	std::string ZoneOf(FEnv* Env);
	// Whether the field is there for the environment's user. Not when it is secret (a password, a
	// key, a token's hash: there for nobody outside), and not when it is kept for roles the user
	// holds none of (FField::Groups). True under sudo: code reads and writes every field.
	bool FieldShown(FEnv* Env, const FModelClass* Model, const FField& Field);
	// What anyone is told about a field that is not there, and about one that is not there for
	// them: the same words, so the answer does not say which.
	std::string NoSuchField(const FModelClass* Model, std::string_view Field);
	// Throws when a checked user searches, sorts, groups or totals by a field that is not there
	// for them (FieldShown): the answer would tell what it holds, a guess at a time. The error is
	// the one an unknown field gets.
	// `Tail` is what the message for an unknown field ends with at that place, if anything.
	void RequireShown(FEnv* Env, const FModelClass* Model, const FField& Field, const char* Tail = "");
	// What the context gives a field as its default ({"default_<field>": value}, as in Odoo), or
	// null. One that came with a request (FEnv::Asked) counts only for what its user does
	// themself: not for records made for them under sudo or by code alone (a note in the chatter,
	// an inbox entry), not for a field they are not shown, and a link only to a record they may
	// read, which is refused as the same link given as a value would be.
	const FVal* ContextDefault(FEnv* Env, const FModelClass* Model, const FField& Field);
	// What a user is told about records the rules keep from them, and about ones that do not exist.
	std::string OutOfReach(const FModelClass* Model, uint32_t Perm, const std::vector<st_id>& Ids);
	// Throws unless the environment is the system's: the system user (id 1) and everything that is
	// part of it (its contact, the roles it holds) are changed by the system only.
	void RequireSystemForRoot(const st_env* Env);
	// Refuses, outside the system's own work, to leave the database with nobody who could put
	// things right again: no active user who holds the Settings role, itself or through a role
	// built on it (the owner, 2026-12-12: nobody should lock everyone out by accident). Called
	// after a change of users or roles that could have done so.
	void RequireAdministrator(const Strata::FEnv& Env);
	// A value written as text ("true", "100", "2026-12-31"; FVal::Text writes it), for a field of
	// this type that holds one value. Null when it was read into `Out`, else what it should have been.
	const char* FromText(uint32_t Type, const std::string& Text, FVal& Out);

	// ---- settings (Settings.cpp) ---------------------------------------------------------------

	// The value of a setting for the company or the user the work is done for. Throws an FError when
	// no installed app declares it. Any code may read any setting; what a person sees of them is
	// decided where res.config.settings and res.users.settings give their values.
	FVal ReadSetting(FEnv* Env, st_name Key);
	// Keeps a value for that company or user. Outside sudo the user must be allowed to change it.
	void WriteSetting(FEnv* Env, st_name Key, const FVal& Value);
	// Whether the yes-or-no setting that answers for this role name is on; nothing when none does.
	std::optional<bool> SwitchFor(FEnv* Env, const std::string& Role);
	// Brings the rows of ir.setting in line with the settings an app declares now, as it is installed
	// or upgraded: values that were kept stay, also when the app's default changed.
	void SyncSettings(FEnv& Env, const FAppDef& App);
	// These companies and every company above them: a branch works with what its parent shares.
	std::vector<st_id> WithParents(FEnv* Env, const std::vector<st_id>& Companies);
	// The app is leaving: its settings go, every company's and user's values with them.
	void DropSettings(FEnv& Env, const std::string& App);
	void DefineSettingMethods(FAppDef& App);

	// Whether an external id's module, or an app's name, is one no app can have ("__export__",
	// "__import__"): the only external ids made outside the system, as an app's ids say which records it owns.
	inline bool IsOutsideApps(std::string_view Module)
	{
		return Module.substr(0, 2) == "__";
	}
	// What a new database gets that is not in a data file, because people change it: the first company, which currencies are in use.
	void BaseFirstInstall(const Strata::FEnv& Env);
	// Whether base still has to make its users: res_users is empty (a new database, or one made before
	// there were users). Read from the users themselves, not from an external id; users without user 1
	// (the system) throw, as everything the system does would name a user who is not there.
	bool NeedsBaseUsers(const Strata::FEnv& Env);
	// The system user (id 1, base.user_root, who never logs in) and the first administrator (id 2,
	// base.user_admin, password "admin" to be changed at the first login), when NeedsBaseUsers.
	// Records made before there is one name no one as their maker (uid 0).
	void BaseUsers(FEnv& Env);
	const char* TypeName(uint32_t Ftype);

	// ---- the database and the process-wide runtime --------------------------------

	// The services that were asked for. Kept by their declaration, not their name: a newer version of an
	// app has another object behind the same name, and it must not be given the old one.
	struct FServices
	{
		std::unordered_map<const FServiceDef*, void*> Made;
		FServices() = default;
		FServices(const FServices&) = delete;
		FServices& operator=(const FServices&) = delete;
		~FServices();
	};

	struct FDatabase
	{
		std::unique_ptr<IStore> Store; // the connection that changes tables and the list of installed apps
		std::set<std::string> Installed{"base"};
		std::set<std::string> Off; // installed, but switched off by the admin: kept out of the classes
		std::atomic<int> OpenEnvs{0};
		std::shared_ptr<FRegistry> Reg;
		// Goes up when a committed transaction changed an access table or the apps changed: plans
		// worked out before are not used again. Plans: the latest one per user, guarded by PlanMu.
		std::atomic<uint64_t> AccessGen{1};
		std::mutex PlanMu;
		std::unordered_map<st_id, std::shared_ptr<const FAccessPlan>> Plans;
		std::shared_ptr<const FSettings> Kept; // the latest settings read (KeptOf), guarded by PlanMu
		FServices Services;                    // guarded by Runtime::SharedMu
		// Frees the database-wide services no installed app declares any more: an app that comes
		// back, or whose install failed, starts with a new one, not with what the last one remembered.
		void FreeServicesGone();
		// Connections that environments are not using at the moment.
		std::mutex PoolMu;
		std::vector<std::unique_ptr<IStore>> Idle;

		std::unique_ptr<IStore> Lease();
		// Starts a transaction on `Connection`, or on another one if the server dropped that one while it waited.
		void Begin(std::unique_ptr<IStore>& Connection);
		// The connection that changes tables (Store), opened again if the server dropped it since
		// its last use; the connections that waited beside it are then let go as well.
		IStore& Awake();
		void GiveBack(std::unique_ptr<IStore> Connection);
		void LetIdleConnectionsGo();
		void Rebuild(const std::set<std::string>& Want); // throws Strata::FError, leaves state untouched on failure
	};

	struct FRuntime
	{
		st_host_api Api{};
		std::deque<FAppDef> Apps;
		std::unordered_map<std::string, FAppDef*> ByName;
		std::unique_ptr<FDatabase> Database; // the one database of this process
		struct FRefusal
		{
			std::string Path, App, Why; // App: as the library says, or else as its file is named ("sale-1.3" is sale)
		};
		std::map<std::string, FRefusal> Unmounted; // the libraries that were refused, by file name without extension
		std::map<std::string, FAppDef*> Newer;     // by app: a newer version found while the app is in use; it takes over when the app is upgraded
		struct FWeak
		{
			std::string Path, Missing; // the library, and the protections it was built without
			bool bRuns = false;        // the administrator accepted that
		};
		std::map<std::string, FWeak> Weak; // library file name without extension
		std::vector<std::string> Folders;  // the folders MountDir() looked through
		std::set<std::string> Read;        // the libraries read so far, by path: Windows gives the same one again for a path
		FServices Services;                // guarded by SharedMu
		// Mounting, installing, opening and closing take `Mu` alone; opening an
		// environment shares it. Environments then run without it: each keeps the
		// model classes it was opened with, and those never change.
		std::shared_mutex Mu;
		std::mutex SharedMu; // services shared between environments
		// Texts per language, from the mounted apps' .po files: "Namespace,Key" to (source, text).
		std::shared_mutex TextMu;
		std::unordered_map<std::string, std::unordered_map<std::string, std::pair<std::string, std::string>>> Texts;

		FRuntime();
		~FRuntime();
		// Takes an app in under its name. A newer version of one that is mounted takes its place, or
		// waits in Newer while the open database has the app installed.
		bool RegisterEntry(st_entry_fn Entry, const std::string& Path, void* Lib, std::string& Err);
		// The newest version there is of an app, waiting or mounted; nullptr when there is none.
		const std::string* NewestOf(const std::string& Name) const;
		// The library that waits for an app takes the place of the one mounted; gives that one back.
		FAppDef* TakeNewer(const std::string& Name);
		// Undoes TakeNewer: `Older` runs again, its texts with it, and the newer one waits.
		void PutBack(const std::string& Name, FAppDef* Older);
		bool IsMounted(const FAppDef& App) const // rather than a version another took the place of
		{
			return ByName.at(App.Name) == &App;
		}
		// The order apps are set up in: each after what it depends on and after the installed apps
		// it names in "after"; where that leaves a choice, the first by name. Throws FError listing every problem.
		std::vector<FAppDef*> Order(const std::set<std::string>& Want);
		FDatabase& Db(); // opened in memory on first use, unless Host::Open() chose other storage
	};
	FRuntime& Rt();
	void FillEnvApi(st_host_api& Api);

	// ---- app dependencies (Apps.cpp) -----------------------------------------------

	// 1.10 is newer than 1.9: versions compare number by number.
	int CompareVersions(std::string_view Left, std::string_view Right);
	// Reads an app's "depends" text (see st_app_info in Abi.h) into Needs, Depends, After and Interface,
	// and checks the app's name. Throws FError.
	void ReadDepends(FAppDef& App, std::string_view Text);
	// What keeps these apps from being set up together: one that is not mounted, a dependency
	// missing or at a version it does not accept, apps that depend on each other in a circle.
	std::vector<Host::FAppProblem> NeedsProblems(const std::set<std::string>& Want);
	// What a database keeps about its apps, read straight from the store before any class is built.
	struct FStoredApps
	{
		std::set<std::string> Installed;             // switched-off apps included; base is not listed
		std::map<std::string, std::string> Versions; // the version each app was last set up at (ir.module.module)
		std::map<std::string, std::string> Choices;  // the admin's choice per app: "off", or "run anyway: <what was accepted>"
	};
	FStoredApps ReadStoredApps(IStore& Store);
	// How an app's library compares with the apps it was built against, as they are mounted now. A
	// different major version is a real break (an Error); another version or other headers of the same
	// major are a Warning, or a Note when the admin chose to run it anyway. Gives the mismatch as a
	// text that a "run anyway" choice keeps ("" when there is none).
	std::string BuildProblems(const FAppDef& App, const std::map<std::string, std::string>& Choices, std::vector<Host::FAppProblem>& Out);
	// Everything wrong with starting these apps, every problem at once. `Off` gets the apps that are
	// switched off, those that need one included. An Error means the database must not be opened.
	// An app that an installed one has come to need since is added to `Stored.Installed`, with a note:
	// it is installed along, as Odoo's upgrade does.
	std::vector<Host::FAppProblem> StartProblems(FStoredApps& Stored, std::set<std::string>& Off);
	// Reads one library file and mounts the app in it. One that was built without the protections this
	// program has is refused without any of its code being run, unless `bAnyway`. The caller holds the runtime lock.
	bool MountLibrary(const std::string& Path, std::string& Err, bool bAnyway = false);
	// Mounts the libraries in a folder, the newest version of each app. Gives the names of the apps found.
	// `bAgain`: only the files that were not read yet. The caller holds the runtime lock.
	std::vector<std::string> MountFolder(const std::string& Dir, bool bAgain, std::vector<std::string>& Errors);
	// Whether a library's file is there no more.
	bool IsGone(const std::string& Path);
	// Mounts the libraries built without protections that the administrator of this database accepted.
	void MountAccepted(const FStoredApps& Stored);
	// "memory", "memory:<name>" (kept for the life of the process, for tests of a restart) or "postgres...".
	std::unique_ptr<IStore> MakeStore(const std::string& Storage);

	// The pieces of a text between separators, without spaces and without empty pieces:
	// "a, b,,c" at ',' is a, b, c.
	inline std::vector<std::string> Split(const std::string& Text, char Sep)
	{
		std::vector<std::string> Out;
		std::string Cur;
		for (char Ch : Text)
		{
			if (Ch == Sep)
			{
				if (!Cur.empty())
				{
					Out.push_back(Cur);
				}
				Cur.clear();
			}
			else if (Ch != ' ')
			{
				Cur += Ch;
			}
		}
		if (!Cur.empty())
		{
			Out.push_back(Cur);
		}
		return Out;
	}

	// A text without the space before and after it.
	inline std::string_view Trimmed(std::string_view Text)
	{
		while (!Text.empty() && std::isspace(static_cast<unsigned char>(Text.front())))
		{
			Text.remove_prefix(1);
		}
		while (!Text.empty() && std::isspace(static_cast<unsigned char>(Text.back())))
		{
			Text.remove_suffix(1);
		}
		return Text;
	}

	// A whole number written in digits and nothing else ("42", "-7"); none for any other text.
	inline std::optional<int64_t> WholeNumber(std::string_view Text)
	{
		int64_t Number = 0;
		const char* const Begin = Text.data();
		const char* const End = Begin + Text.size();
		const auto [Stopped, Error] = std::from_chars(Begin, End, Number);
		return Error == std::errc() && Stopped == End ? std::optional(Number) : std::nullopt;
	}

	// The value of an environment variable, empty when it is not set. The text is copied out at once:
	// the pointer std::getenv gives may be freed by another thread changing the environment, which is
	// why cl's /sdl refuses std::getenv.
	inline std::string EnvironmentValue(const char* Name)
	{
#ifdef _WIN32
		char* Value = nullptr;
		size_t Size = 0;
		std::string Text;
		if (_dupenv_s(&Value, &Size, Name) == 0 && Value)
		{
			Text = Value;
		}
		std::free(Value);
		return Text;
#else
		const char* Value = std::getenv(Name);
		return Value ? Value : "";
#endif
	}
} // namespace Strata::Core
