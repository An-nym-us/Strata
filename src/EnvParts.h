// What the files of the environment and the base model share with each other and nobody else:
// Env.cpp, EnvRead.cpp, EnvCompute.cpp, EnvCreate.cpp, EnvWrite.cpp, EnvSearch.cpp, EnvApi.cpp, and Access.cpp and AccessPlan.cpp, which settle what a user may do in
// the middle of their reads. The host at large uses Core.h.
#pragma once

#include "Core.h"

#include <map>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace Strata::Core
{

	char KindLetter(uint32_t Type);

	void SetList(FCache* Cache, uint32_t Row, uint32_t Slot, const std::vector<st_id>& Ids);

	// Marks cached to-many values as not loaded, so the next read asks the store again.
	void Invalidate(FEnv* Env, const FField::FTargets& Targets);

	st_value CellValue(const FField& Field, st_cell Cell, uint8_t State);

	// Checks are skipped while one of these lives: the framework's own work for a request (settling
	// stored values, deleting what goes with a record), which is not the user's to be refused.
	struct FAsSystem
	{
		FEnv* Env;
		bool bWas;
		explicit FAsSystem(FEnv* InEnv)
			: Env(InEnv), bWas(InEnv->bAsSystem)
		{
			Env->bAsSystem = true;
		}
		~FAsSystem()
		{
			Env->bAsSystem = bWas;
		}
		FAsSystem(const FAsSystem&) = delete;
		FAsSystem& operator=(const FAsSystem&) = delete;
	};

	// A savepoint a checked create is made inside: kept once the new record passes its check, and
	// otherwise everything since goes, so a refused create leaves nothing behind.
	struct FUndo
	{
		FEnv* Env;
		uint32_t Mark;
		FUndo(FEnv* InEnv, bool bNeeded)
			: Env(InEnv), Mark(bNeeded ? InEnv->Savepoint() : 0)
		{
		}
		void KeepChanges()
		{
			if (Mark)
			{
				const uint32_t Mine = Mark;
				Mark = 0;
				Env->SavepointEnd(Mine, true);
			}
		}
		~FUndo()
		{
			if (Mark)
			{
				try
				{
					Env->SavepointEnd(Mark, false);
				}
				catch (const std::exception&)
				{ // the transaction itself is lost; the caller learns the first reason
				}
			}
		}
		FUndo(const FUndo&) = delete;
		FUndo& operator=(const FUndo&) = delete;
	};

	// Records a search under the rules found are known to be readable: reading them asks nothing more.
	void MarkSeen(FEnv* Env, FCache* Cache, const st_rs& Records);

	// How many of these the user may read: what a message may say there are. For the framework's own work on their behalf.
	size_t KnownTo(FEnv* Env, FModelClass* LinkedModel, const std::vector<st_id>& Ids);

	// The records of a list a user under record rules may read, in the list's order.
	std::vector<st_id> ReadableOf(FEnv* Env, FModelClass* LinkedModel, const std::vector<st_id>& Ids);
	// The records of a list that following the link shows: those the user may read and, as in Odoo,
	// that are not archived, unless the context has `active_test` off.
	std::vector<st_id> ShownOf(FEnv* Env, FModelClass* LinkedModel, std::vector<st_id> Ids);

	// Computed values wait here on their way to storage, so a batch goes out as one statement.
	void WriteComputed(FEnv* Env);

	enum class EWhen
	{
		Before, // the links of these records are about to change: only what depends on where they point now
		After,  // these fields have changed
		Gone    // these records are about to be deleted
	};

	// Fields of some records of `Model` change: marks every computed value that depends on them as out of date.
	void MarkDependentsOutOfDate(FEnv* Env, FModelClass* Model, const std::vector<uint32_t>& Slots, const std::vector<st_id>& Ids, EWhen When);

	void MarkOutOfDate(FEnv* Env, FModelClass* ModelClass, uint32_t Slot, const std::vector<st_id>& Ids);

	// A compute method sets a value.
	void Assign(FEnv* Env, FEnv::FComputing& Frame, FCache* Cache, uint32_t Row, const FField& Field, const st_value& Raw);

	// Runs a method that takes and gives nothing (a check, a compute method, one that is told of changes) on these records.
	void RunMethod(FEnv* Env, const FModelClass* Model, uint32_t Method, st_rs Records);
	// The value of one field of one record, worked out or read when it is not in memory. A failure is thrown.
	st_value ReadCell(FEnv* Env, FCache* Cache, uint32_t Row, uint32_t Slot);
	// The value of a computed field was set for these records: it does not wait to be worked out any more.
	void SettleComputed(FEnv* Env, const FModelClass* Model, uint32_t Slot, const std::vector<st_id>& Ids);

	// The values that one write or create gives computed fields which a person may overwrite (FField::bOverwritable):
	// while it lasts, nothing else it changes has them worked out again. What changes afterwards does.
	class FGiven
	{
	public:
		explicit FGiven(FEnv* InEnv)
			: Env(InEnv)
		{
		}
		~FGiven();
		void Protect(const FModelClass* Model, uint32_t Slot, const std::vector<st_id>& Ids);
		FGiven(const FGiven&) = delete;
		FGiven& operator=(const FGiven&) = delete;

	private:
		FEnv* Env;
		std::vector<std::tuple<uint32_t, uint32_t, st_id>> Mine; // model, slot and record
	};

	// While one of these lives, only what `Method`, a compute method of `Model`, may read can be read by an app; without
	// a method, everything can: the host's own work, in the middle of a compute method, reads what it needs.
	class FWatch
	{
	public:
		explicit FWatch(FEnv* InEnv, const FModelClass* Model = nullptr, uint32_t Method = 0);
		~FWatch();
		FWatch(const FWatch&) = delete;
		FWatch& operator=(const FWatch&) = delete;

	private:
		void Put(const std::vector<std::pair<FCache*, const uint8_t*>>& Marks);
		FEnv* Env;
		std::vector<std::pair<FCache*, const uint8_t*>> Before;
	};

	// Throws when a compute method is running and reads a field that nothing it works out says it depends on.
	void RequireDeclared(const FEnv* Env, const FCache* Cache, uint32_t Slot);

	// Notes what a followed field held before it changed on a record. Only the first note until the methods are told counts.
	void NoteChange(FEnv* Env, const FModelClass* Model, const FField& Field, st_id Id, FVal Before);

	// Tells the methods that follow fields (AfterChange) of every record on which one of them has changed.
	void TellOfChanges(FEnv* Env);

	// Works one computed field out for these records, by calling its method once for all of them.
	void Recompute(FEnv* Env, FModelClass* ModelClass, uint32_t Slot, const std::vector<st_id>& Ids);

	// Values for records of other models, by model: what a record passes on to the parents it delegates to.
	using FPassed = std::map<st_name, std::vector<std::pair<st_name, st_value>>>;

	// The model itself, with no records.
	FRecordset ModelOf(FEnv* Env, st_name Name);

	std::string NotSettable(const FModelClass* Model, const FField& Field);

	// Whether nothing the database checks can refuse this value in this field: it may then wait
	// and go out with others, and no error is put off to a later line. What can be refused: a link
	// to a record that may be gone, and a text too long for the field's index (a third of a page).
	bool IsCertain(const FEnv* Env, const FField& Field, const FVal& Value);

	// An amount of money is kept to the decimals of its currency.
	void RoundMoney(FEnv* Env, st_id Currency, FVal& Amount);

	// Runs the methods that check records; `Slots` are the fields written, or null for a new record.
	void RunChecks(FEnv* Env, FCache* Cache, st_rs Records, const std::vector<uint32_t>* Slots);

	// What create_uid and write_uid get: the environment's user, the real one also under sudo
	// (Odoo). Empty while base makes its first records, before there is any user (uid 0).
	FVal ActingUser(const FEnv* Env);

	FVals MakeVals(FEnv* Env, const std::vector<std::pair<st_name, st_value>>& Items);

	FVal Checked(const FModelClass* Model, const FField& Field, const st_value& Raw);

	// Refuses an empty value for a required field, except in a form still being filled in.
	void RequireValue(const FEnv* Env, const FModelClass* Model, const FField& Field, const FVal& Value);

	// Applies a value written to a to-many field of one record: replace, add or remove links.
	// A record just made has none yet, so there is nothing to take away from it first.
	void WriteMany(FEnv* Env, FCache* Cache, uint32_t Row, const FField& Field, const st_value& Value, bool bNew = false);

	// The company the work is being done for: the one in the context, else the first there is. 0: there is none.
	st_id CompanyOf(FEnv* Env);

	st_value STRATA_CALL BaseDefaultToday(st_call*) noexcept;

	st_value STRATA_CALL BaseDefaultNow(st_call*) noexcept;

	st_value STRATA_CALL BaseDefaultCompany(st_call* Call) noexcept;

	// A change the store refused: if it broke one of the model's rules, the rule's own message is given.
	[[noreturn]] void ExplainRefusal(const FModelClass* Model, const std::exception& Problem);

	st_rs STRATA_CALL BaseCreate(st_call* Call, st_vals* RawValues) noexcept;

	uint8_t STRATA_CALL BaseWrite(st_call* Call, st_vals* RawValues) noexcept;

	uint8_t STRATA_CALL BaseUnlink(st_call* Call) noexcept;

	// Turns one search condition on `Model` into what the store understands. `Path` is a
	// field name, "id", or a walk through relational fields ("line_ids.price").
	FStoreTerm SearchTerm(FModelClass* Model, std::string_view Path, uint32_t OperatorCode, const st_value& Value);

	// The conditions of a search, as the store understands them: all must hold.
	// An "and", "or" or "not" stands before the conditions it applies to, so the
	// list is read from its end: what each one applies to is then already known.
	std::vector<FStoreTerm> SearchTerms(FEnv* Env, FModelClass* Model, const st_domain& Domain);

	st_rs STRATA_CALL BaseSearch(st_call* Call, st_domain Domain) noexcept;

	int64_t STRATA_CALL BaseSearchCount(st_call* Call, st_domain Domain) noexcept;

	st_str STRATA_CALL BaseDisplayName(st_call* Call) noexcept;

} // namespace Strata::Core
