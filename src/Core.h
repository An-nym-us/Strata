// Internal declarations of the Strata host runtime.
#pragma once

#include "Store.h"

#include <array>
#include <atomic>
#include <charconv>
#include <cstdint>
#include <cstdlib>
#include <deque>
#include <filesystem>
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

	// ---- registry: the model classes of one database ------------------------------

	struct FField;
	struct FModelClass;
	struct FRegistry;
	struct FDatabase;

	// The field as the model it is kept on has it: the record a model delegates to, for an inherited one. The links that
	// lead there go to `Through`.
	const FField& KeptField(const FModelClass* Model, const FField& Field, FStorePath& Through);
	// Adds what a search on `Model` is ordered by when it names `Field`; throws if records cannot be ordered by it. A link
	// is put in the order of the records it leads to, as in Odoo.
	void AddOrder(const FModelClass* Model, st_name Field, bool bDescending, std::vector<FStoreOrder>& Order, int Depth = 0);
	// Search conditions on `Model`, as a store takes them; archived records are not left out.
	std::vector<FStoreTerm> StoreTerms(FModelClass* Model, const st_domain& Domain);
	// Reads an order written as "name desc, id".
	std::vector<FStoreOrder> ParseOrder(const FModelClass* Model, std::string_view Spec, int Depth = 0);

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
		FVal DefaultValue;
		st_name Comodel = 0;
		std::vector<std::pair<std::string, std::string>> Selection;
		std::vector<std::string> Formerly; // what it was called in older versions of its app (RenamedFrom)
		std::vector<std::string> Apps;     // apps that contributed a definition
		int Digits = -1;                   // Float: decimals kept; -1: as many as the number has
		uint32_t Size = 0;                 // Char: the most characters kept; 0: no limit
		bool bIndex = false;               // the database keeps an index on it
		bool bTextIndex = false;           // and one that finds any part of its text
		bool bCopy = true;                 // carried over when a record is duplicated
		std::vector<std::string> Groups;   // the roles (external ids) that see the field; none: everyone does
		bool bCheckCompany = false;        // a link held to records that all the record's companies share (CheckCompanies)
		std::vector<st_name> Marks;        // every attribute switched on for it, an app's own included (fields_with)
		// A setting's own options (FRegistry::SetupSettings): one value for the whole database, the
		// ir.config_parameter key it takes the place of, the role name it answers for.
		bool bForDatabase = false;
		std::string Replaces, ImpliedGroup;
		std::string CurrencyField; // Monetary: the many2one naming the currency
		std::string Domain;        // links: which records a client offers, as declared
		std::string DefaultMethod; // the method that gives the default, if one does
		uint32_t DefaultMethodId = 0;
		std::string SearchMethod; // the method that turns a condition on this computed field into conditions on others, if one does
		uint32_t SearchMethodId = 0;
		std::string GroupExpand; // the method that gives the columns of a board grouped by this link, if one does
		uint32_t GroupExpandId = 0;
		// Relational fields, resolved once every model's fields are known.
		FModelClass* LinkedModel = nullptr;                              // the model the field refers to
		st_name Inverse = 0;                                             // one2many: the many2one on the other model
		uint32_t Ondelete = 0;                                           // many2one: an st_ondelete
		std::string RelationTableName, RelationColumn1, RelationColumn2; // many2many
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
		bool bOverwritable = false;       // a stored computed field a person may set: the value stays until what it is worked out from changes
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
		bool bFollowed = false;  // some method is told when it changes (AfterChanges)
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
	// What a reference field holds: a record of any model, written "res.partner,5".
	struct FReferred
	{
		std::string Model;
		st_id Id = 0;

		std::string Text() const;
		static bool Parse(std::string_view Text, FReferred& Out); // false when it is not such a text
	};

	// Whether a selection has this choice, or a reference may name this model.
	bool HasChoice(const FField& Field, std::string_view Choice);

	bool ConvertToFieldType(const FField& Field, const FVal& In, FVal& Out, std::string& ErrorText);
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
		FModelClass* ModelClass = nullptr;
		const FModelDef* Definition = nullptr;
		bool operator==(const FNode& Other) const
		{
			return ModelClass == Other.ModelClass && Definition == Other.Definition;
		}
	};

	struct FModelClass
	{
		st_model Abi{}; // must stay first: apps read this header directly
		FRegistry* ModelRegistry = nullptr;
		st_name Name = 0;
		std::string NameText, Table, Description, OriginApp;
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
		std::vector<FNode> InheritanceOrder;
		std::vector<const FModelDef*> Defs; // own and inherited definitions, in resolution order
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
			std::string TextKey; // "rule.<name>": what its message is translated under
			std::string Message;
		};
		std::vector<FRule> Rules;
		// Record rules (ir.rule) apps declare on the model, checked; Id is the external id "<app>.<key>".
		struct FDeclaredRule
		{
			std::string Id;
			const FRecordRuleDef* Definition;
		};
		std::vector<FDeclaredRule> RecordRules;
		struct FCheck
		{ // a method run when one of these fields is written
			uint32_t Method;
			std::vector<uint32_t> Slots;
		};
		std::vector<FCheck> Checks;
		std::vector<FCheck> Onchanges;    // methods run when a form changes one of these fields
		std::vector<FCheck> AfterChanges; // methods told of the records on which one of these fields has changed
		// By compute method: the models it reads from, each with a 1 for every field that the fields it works
		// out do not say they depend on (st_cache.undeclared).
		std::unordered_map<uint32_t, std::vector<std::pair<FModelClass*, std::vector<uint8_t>>>> Undeclared;
		bool bReacts = false; // some computed field depends on this model's fields
		// Records a switched-off app's data files made: kept, but no search finds them, so its
		// screens, menus and jobs do not show or run (filled by FDatabase::Rebuild).
		std::vector<st_id> OffRecords;
		// One of the tables access is worked out from (users, roles, their rights, record rules):
		// a change to it makes every user's access be worked out again (FDatabase::AccessGeneration).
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
			auto FoundEntry = FieldIndex.find(Field);
			return FoundEntry == FieldIndex.end() ? -1 : static_cast<int>(FoundEntry->second);
		}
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
			enum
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
			auto FoundEntry = ByName.find(Name);
			return FoundEntry == ByName.end() ? nullptr : FoundEntry->second;
		}
		// The setting of that name; nullptr for none.
		const FSetting* SettingOf(st_name Key) const
		{
			const auto Found = Settings.find(Key);
			return Found == Settings.end() ? nullptr : &Found->second;
		}
		void Add(const FModelDef& Definition); // one definition; throws Strata::FError
		void Setup();                          // resolve order, method chains and fields

	private:
		std::deque<FModelDef> Made; // the definitions of MakeOwnTables
		void MakeOwnTables();
		std::map<FModelClass*, std::vector<FNode>> Memo;
		std::set<FModelClass*> Busy;
		const std::vector<FNode>& OrderOfInheritance(FModelClass* Model);
		void SetupFields(FModelClass* Model);
		void AddParentFields(FModelClass* Model);
		void ResolveRelated();
		void FinishFields(FModelClass* Model);
		void SetupRelations();
		void CheckThroughLinks() const;
		void SetupComputed();
		void SetupConstraints();
		void SetupRecordRules();
		void SetupSettings();
	};

	// ---- environment: one request's working state ---------------------------------

	struct FArena
	{
		std::vector<std::unique_ptr<char[]>> Blocks;
		char* NextByte = nullptr;
		size_t Left = 0;
		size_t Total = 0; // bytes held
		void* Alloc(size_t Count);
	};

	struct FEnv;

	struct FCache
	{
		st_cache Abi{}; // must stay first
		FEnv* Env;
		FModelClass* ModelClass;
		std::vector<st_column> ColumnList;
		std::vector<std::vector<st_cell>> Cells;
		std::vector<std::vector<uint8_t>> States;
		std::vector<st_id> Ids;
		std::vector<uint8_t> Gone;
		// Whether the environment's user may read the row, where record rules choose: 0 not asked
		// yet, 1 yes, 2 no. Only remembers what storage answered; it holds while SeenEpoch is the environment's.
		std::vector<uint8_t> Seen;
		uint64_t SeenEpoch = 0;
		uint64_t SeenChanges = 0; // the environment's ChangeCount when it was asked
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

	struct FAgentLimits;

	// Who an environment does its work for. The host reads this, never the st_env fields an app
	// can reach. The system (the command line, installs, scheduled jobs, base's own records) skips
	// every check; anyone else is checked unless working through the sudo twin.
	struct FPrincipal
	{
		st_id Uid = 1;       // res.users id; 0 while base makes the records that come before any user
		bool bSystem = true; // the system's environment: everything is allowed (Odoo's uid 1, always su)
		// The AI agent of that user the work is for, and what it may touch (Agents.h); none: the user's own work.
		std::shared_ptr<const FAgentLimits> Agent = nullptr;
	};

	// What some roles give together. Indexed by a model's place in the registry.
	struct FRights
	{
		std::vector<uint8_t> Allow;          // operations (st_perm bits) the user's roles allow on the model
		std::vector<uint8_t> Forbid;         // and those a role forbids, which no allow overrides
		std::vector<uint8_t> HasRecordRules; // operations a record rule narrows for this user
		struct FRule
		{
			enum EHow
			{
				Global, // holds for everyone
				Allow,  // switched on for a role the user holds: one of these is enough
				Forbid  // forbidden to a role the user holds: its records are out
			} How = Global;
			uint32_t Perms = 0;
			const FRecordRuleDef* Definition = nullptr; // none: a rule no installed app declares, which chooses no record
			st_id Id = 0;                               // its ir.rule row
		};
		std::vector<std::vector<FRule>> Rules; // the rules that hold for this user
		std::set<st_id> Roles;                 // the roles, with the ones those are built on
		// By model, then by field: 1 where the field is kept for roles the user holds none of.
		// A model with no such field has an empty list.
		std::vector<std::vector<uint8_t>> Hidden;
	};

	// What one user may do, worked out once from the access tables (AccessPlan.cpp) and shared by the
	// user's environments until one of those tables changes.
	struct FAccessPlan
	{
		uint64_t Generation = 0; // FDatabase::AccessGeneration when it was worked out
		std::string Noted;       // IStore::ChangesNoted just before
		const FRegistry* ModelRegistry = nullptr;
		st_id Partner = 0;            // the user's contact
		st_id Company = 0;            // the company they work for unless the context names another
		std::vector<st_id> Companies; // the companies they may work in
		int64_t LoginDays = 0;        // how long their login lasts unused: the fewest days a role of theirs says (0: none does)
		bool bDecidesAccess = false;  // whether a role of theirs may change who may do what
		// What the roles give that count in every company.
		std::shared_ptr<const FRights> Everywhere;
		// Where a role of theirs counts in chosen companies only (res.groups.limit): what they hold in each company
		// there is. Empty when no role is limited, and then Everywhere is all there is to ask.
		std::map<st_id, std::shared_ptr<const FRights>> InCompany;
	};

	// The values kept for settings, read once and shared until one of them changes (KeptOf):
	// those every company starts with and each company's own. A user's own are not here.
	struct FSettings
	{
		uint64_t Generation = 0; // FDatabase::AccessGeneration when they were read
		std::string Noted;       // IStore::ChangesNoted just before
		const FRegistry* ModelRegistry = nullptr;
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
		bool bAsSystem = true; // checks are skipped for the call being answered: set by Enter, else bSystem
		// The user's access, once needed (PlanOf). While this transaction has changed an access
		// table itself (bWroteAccess) the plan is its own, read through its own transaction.
		std::shared_ptr<const FAccessPlan> Plan;
		std::shared_ptr<const FSettings> Kept;       // the settings, once needed (KeptOf); held the same way
		std::optional<std::map<st_name, FVal>> Mine; // the user's own settings, once needed
		bool bWroteAccess = false;
		std::string Noted;        // what the database had noted of changed rights and settings when the transaction began (NotedNow)
		bool bPlanning = false;   // the plan is being worked out right now
		uint64_t SeenEpoch = 1;   // goes up whenever what the user may read can have changed (FCache::Seen)
		uint64_t ChangeCount = 0; // goes up with every change of records or links
		// Records made by a batch create, by model, whose create rules are checked once at its end.
		std::map<FModelClass*, std::vector<st_id>>* CreatedInBatch = nullptr;
		FDatabase* OwningDatabase;
		std::shared_ptr<FRegistry> ModelRegistry;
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
		std::unique_ptr<IStore> OwnConnection;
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
		// Works in these from now on: what may be read is asked again, since some roles may count in other companies only.
		void SetWorking(std::vector<st_id> Companies)
		{
			Working = std::move(Companies);
			++SeenEpoch;
		}
		bool bDraft = false; // a form is being filled in: required fields may be empty, checking methods wait
		bool bLent = false;  // its connection is with a batch being worked on: it cannot reach storage meanwhile
		size_t MemoryUsed() const;
		void CheckMemory(size_t More = 0) const; // throws when over the limit
		const FVal* ContextValue(st_name Key) const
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
			FModelClass* ModelClass;
			uint32_t Method, Slot;
			std::map<uint32_t, std::vector<st_id>> Assigned; // slot -> records it has set
		};
		std::vector<FComputing> Computing;
		std::vector<std::pair<FCache*, const uint8_t*>> Watched; // the caches whose `undeclared` is set, and to what
		// Values of followed fields before they changed, by (model index, field slot) and record, until the
		// methods that are to know of it have been told (TellOfChanges).
		using FChanges = std::map<std::pair<uint32_t, uint32_t>, std::map<st_id, FVal>>;
		FChanges Changes;
		std::map<std::pair<uint32_t, uint32_t>, std::set<st_id>> Given; // computed values a write in progress was given (FGiven)
		const FChanges* Telling = nullptr;                              // the changes a method is being told of
		std::set<std::pair<uint32_t, st_id>> MadeNow;                   // the records this transaction made, of models whose changes are followed
		int TellingDepth = 0;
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
			return bAsSystem && !Who.bSystem ? &SudoAbi : &Abi;
		}
		IStore& Store();
		// The same, for a change of records or links: what the user may read is asked again where a rule looks at other records.
		IStore& StoreToChange()
		{
			++ChangeCount;
			return Store();
		}
		void Commit();
		void Rollback();
		uint32_t Savepoint();
		void SavepointEnd(uint32_t Savepoint, bool bKeep);
		void Forget(); // drops every cached value, so the next read asks storage again
		// The database is the truth, and rights and settings kept in memory are copies: what it has noted by now says
		// whether they still hold (IStore::ChangesNoted).
		const std::string& NotedNow()
		{
			// untested (always so): the connection it has is the one it gets
			if (!bInTx)
			{
				Store();
			}
			return Noted;
		}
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
		FCache* Cache(FModelClass* ModelClass);
		const st_blob* Blob(std::string_view Text);
		// An error is left pending for the caller: its text, and its kind (st_error_kind).
		void SetError(std::string_view MessageText, uint32_t Kind = ST_ERROR_REFUSAL);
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
			: Env(Owner(Raw)), bWas(Env->bAsSystem)
		{
			Env->bAsSystem = IsSuperuser(Raw);
		}
		~FEntry()
		{
			Env->bAsSystem = bWas;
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
	inline FCache* CacheOf(st_cache* Cache)
	{
		return reinterpret_cast<FCache*>(Cache);
	}

	bool CellGet(FEnv* Env, FCache* Cache, uint32_t Row, uint32_t Slot, st_value* Out);
	bool EnsureLoaded(FEnv* Env, FCache* Cache, uint32_t Slot);
	extern std::atomic<size_t> GMemoryLimit; // bytes one environment may hold for records; 0: no limit
	st_rs Browse(FEnv* Env, FCache* Cache, const st_id* Ids, uint32_t Count);
	st_rs ReadLinked(FEnv* Env, FCache* Cache, uint32_t Row, uint32_t Slot);
	// Refuses a record a request names in a reference field unless it is there, the user may read it and
	// the field links to its model. What the user may not read is refused as what is not there.
	void RequireReferable(FEnv* Env, const FField& Field, const FReferred& To);
	void Flush(FEnv* Env); // works out every stored computed value that is out of date; throws Strata::FError
	struct FRuntime;
	// The language of the work being done on this thread: the context value "lang" last set.
	extern thread_local std::string GLang;
	// Takes one language's .po file into the runtime's tables.
	void AddTexts(FRuntime& Runtime, const std::string& Lang, std::string_view PoText);
	// The text kept for (namespace, key) in a language ("fr_BE" falls back to "fr"), if its source is still `Source`.
	const std::string* TextFor(std::string_view Lang, std::string_view Namespace, std::string_view Key, std::string_view Source);
	// What a model shows people, in the language of the request. The texts are keyed by model: "field.<name>" is
	// a field's label, "help.<name>" its help, "selection.<name>.<value>" a choice, "model" the model's description.
	std::string DeclaredText(const FModelClass* Model, const std::string& Key, const std::string& Source);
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
	void RunOwn(FEnv& Env, st_hook_fn FunctionPointer, const std::string& Where);
	void RunHooks(FEnv& Env, const FAppDef& App, uint32_t Kind);
	// One data file of `App`, loaded as installing the app loads it: XML (record, menuitem,
	// function, delete), or CSV when `File` ends in .csv (named after its model). Throws
	// Strata::FError naming the app and the file; what it wrote is in Env's transaction.
	void LoadDataFile(FEnv& Env, const std::string& App, const std::string& File, std::string_view Bytes);
	// The external ids ("app.id") an app's data files give records for, or delete, read from the files
	// without loading them. A file that is not well-formed gives none here; loading it says why.
	std::vector<std::string> DataIds(const FAppDef& App);
	// The texts an app's menus, window actions and views show, as (namespace, key, source): for translators.
	void ScreenTexts(FDatabase& Database, const std::string& App, std::vector<std::array<std::string, 3>>& Out);
	// The ids of records that only live until a form's question is answered start here.
	constexpr st_id FirstDraftId = static_cast<st_id>(1) << 62;
	// What a form being filled in does instead of create and write: the framework's own part
	// only, without the apps' overrides, on a record that is taken back afterwards. An app's
	// create may number a document or tell another system; none of that is for a form that
	// is still being typed in. On failure the environment holds the error and nothing is returned.
	st_rs DraftCreate(FEnv* Env, st_rs Model, st_vals* Values);
	bool DraftWrite(FEnv* Env, st_rs Records, st_vals* Values);
	// A form changed this field: what is worked out from it on that record is out of date, also what was typed in.
	void MarkWorkedOutFrom(FEnv* Env, FModelClass* Model, uint32_t Slot, st_id Id);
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
	FXmlShape XmlShape(const pugi::xml_document& Document);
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
	void WorkInTransactionOf(FEnv& Owner, FEnv& Borrower, const std::function<void()>& Work);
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
	// `SystemEnv` reads as the system.
	bool RoleOnlyAdds(const Strata::FEnv& SystemEnv, st_id Role);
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
	bool HasRecordRules(FEnv* Env, const FModelClass* Model, uint32_t Perm);
	bool RulesMayHideRecords(FEnv* Env, const FModelClass* LinkedModel);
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
	// Whether the roles let the user do `Perm` to the model's records of some companies and not of others.
	bool HasCompanyRights(FEnv* Env, const FModelClass* Model, uint32_t Perm);
	// Throws an FAccessError unless they let the user do it in the companies these records belong to now.
	void RequireCompanyRights(FEnv* Env, FModelClass* Model, uint32_t Perm, const std::vector<st_id>& Ids);
	// The check at the server's edge, before records are sent: the user must be allowed to read
	// every one of them, whatever loaded them into the cache (code under sudo may have, and
	// what sudo loaded can be read again by the same request). Throws an FAccessError.
	void RequireReadable(FEnv* Env, FCache* Cache, const st_rs& Records);
	// Whether the environment's user holds one of these roles (ids of res.groups), directly or
	// through roles built on them. True under sudo.
	bool HoldsAny(FEnv* Env, const std::vector<st_id>& Roles);
	// Whether the environment's user may do `Perm` (one st_perm, or several: any of them) to records
	// of the model, by their roles alone; the record rules are not asked. True under sudo.
	bool IsOperationAllowed(FEnv* Env, const FModelClass* Model, uint32_t Perm);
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
	// Whether the field is declared with the attribute `Mark` ("tracking"). Written "@tracking": only where the field is
	// worked out and kept, one value with each record, so that it changes by itself when something else does.
	bool IsMarked(const FField& Field, st_name Mark);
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
		std::shared_ptr<FRegistry> ModelRegistry;
		// Goes up when a committed transaction of this process changed an access table or the apps changed (others'
		// changes: FEnv::NotedNow): plans
		// worked out before are not used again. Plans: the latest one per user, guarded by PlanMu.
		std::atomic<uint64_t> AccessGeneration{1};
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

		std::unique_ptr<IStore> TakeConnection();
		// Starts a transaction on `Connection`, or on another one if the server dropped that one while it waited.
		void Begin(std::unique_ptr<IStore>& Connection);
		// The connection that changes tables (Store), opened again if the server dropped it since
		// its last use; the connections that waited beside it are then let go as well.
		IStore& LiveSchemaStore();
		void GiveBack(std::unique_ptr<IStore> Connection);
		void LetIdleConnectionsGo();
		void Rebuild(const std::set<std::string>& Want); // throws Strata::FError, leaves state untouched on failure
		// The renamed columns whose values were copied, until the apps' own steps have run: then the old columns
		// go, or the new ones, should the older version go on (`bDone` false).
		std::vector<FMovedColumn> Moved;
		void FinishMoves(bool bDone);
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
		// Mounting, installing, opening and closing take `Mutex` alone; opening an
		// environment shares it. Environments then run without it: each keeps the
		// model classes it was opened with, and those never change.
		std::shared_mutex Mutex;
		std::mutex SharedMu; // services shared between environments
		// Texts per language, from the mounted apps' .po files: "Namespace,Key" to (source, text).
		std::shared_mutex TextMu;
		std::unordered_map<std::string, std::unordered_map<std::string, std::pair<std::string, std::string>>> Texts;

		FRuntime();
		~FRuntime();
		// Takes an app in under its name. A newer version of one that is mounted takes its place, or
		// waits in Newer while the open database has the app installed.
		bool RegisterEntry(st_entry_fn Entry, const std::string& Path, void* Library, std::string& ErrorText);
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
		FDatabase& OwningDatabase(); // opened in memory on first use, unless Host::Open() chose other storage
	};
	FRuntime& TheRuntime();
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
	// Makes the tables of these models, or adds what they miss; `Moved` gets the columns whose values moved to a new name.
	void EnsureTables(IStore& Store, const FRegistry& Next, std::vector<FMovedColumn>& Moved);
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
	bool MountLibrary(const std::string& Path, std::string& ErrorText, bool bAnyway = false);
	// Mounts the libraries in a folder, the newest version of each app. Gives the names of the apps found.
	// `bAgain`: only the files that were not read yet. The caller holds the runtime lock.
	std::vector<std::string> MountFolder(const std::string& FolderPath, bool bAgain, std::vector<std::string>& Errors);
	// Whether a library's file is there no more.
	bool IsGone(const std::string& Path);
	// Mounts the libraries built without protections that the administrator of this database accepted.
	void MountAccepted(const FStoredApps& Stored);
	// "memory", "memory:<name>" (kept for the life of the process, for tests of a restart) or "postgres...".
	std::unique_ptr<IStore> MakeStore(const std::string& Storage);

	// The pieces of a text between separators, without spaces and without empty pieces:
	// "a, b,,c" at ',' is a, b, c.
	inline std::vector<std::string> Split(const std::string& Text, char SeparatorCharacter)
	{
		std::vector<std::string> Out;
		std::string NextByte;
		for (char Character : Text)
		{
			if (Character == SeparatorCharacter)
			{
				if (!NextByte.empty())
				{
					Out.push_back(NextByte);
				}
				NextByte.clear();
			}
			else if (Character != ' ')
			{
				NextByte += Character;
			}
		}
		if (!NextByte.empty())
		{
			Out.push_back(NextByte);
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

	// A path is kept as UTF-8, whatever letters the folder or the file has: what Windows calls "the" narrow
	// text of a path is in an alphabet of the computer's country and cannot say every name.
	std::filesystem::path PathFrom(const std::string& Utf8);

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
