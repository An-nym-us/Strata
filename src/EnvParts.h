// What the files of the environment and the base model share with each other and nobody else:
// Env.cpp, EnvRead.cpp, EnvCompute.cpp, EnvWrite.cpp, EnvSearch.cpp, EnvApi.cpp. The host at large uses Core.h.
#pragma once

#include "Core.h"

#include <map>
#include <string>
#include <utility>
#include <vector>

namespace Strata::Core
{

	char Kind(uint32_t Type);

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
			: Env(InEnv), bWas(InEnv->bSu)
		{
			Env->bSu = true;
		}
		~FAsSystem()
		{
			Env->bSu = bWas;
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
		void Keep()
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
	size_t KnownTo(FEnv* Env, FModelClass* Co, const std::vector<st_id>& Ids);

	// The records of a list that following the link shows: those the user may read and, as in Odoo,
	// that are not archived, unless the context has `active_test` off.
	std::vector<st_id> ShownOf(FEnv* Env, FModelClass* Co, std::vector<st_id> Ids);

	// Computed values wait here on their way to storage, so a batch goes out as one statement.
	void WriteComputed(FEnv* Env);

	enum class EWhen
	{
		Before, // the links of these records are about to change: only what depends on where they point now
		After,  // these fields have changed
		Gone    // these records are about to be deleted
	};

	// Fields of some records of `Model` change: marks every computed value that depends on them as out of date.
	void Touched(FEnv* Env, FModelClass* Model, const std::vector<uint32_t>& Slots, const std::vector<st_id>& Ids, EWhen When);

	void Stale(FEnv* Env, FModelClass* Cls, uint32_t Slot, const std::vector<st_id>& Ids);

	// A compute method sets a value.
	void Assign(FEnv* Env, FEnv::FComputing& Frame, FCache* Cache, uint32_t Row, const FField& Field, const st_value& Raw);

	// Works one computed field out for these records, by calling its method once for all of them.
	void Recompute(FEnv* Env, FModelClass* Cls, uint32_t Slot, const std::vector<st_id>& Ids);

	FVals MakeVals(FEnv* Env, const std::vector<std::pair<st_name, st_value>>& Items);

	FVal Checked(const FModelClass* Model, const FField& Field, const st_value& Raw);

	// Applies a value written to a to-many field of one record: replace, add or remove links.
	// A record just made has none yet, so there is nothing to take away from it first.
	void WriteMany(FEnv* Env, FCache* Cache, uint32_t Row, const FField& Field, const st_value& Value, bool bNew = false);

	// The company the work is being done for: the one in the context, else the first there is. 0: there is none.
	st_id CompanyOf(FEnv* Env);

	st_value STRATA_CALL BaseDefaultToday(st_call*) noexcept;

	st_value STRATA_CALL BaseDefaultNow(st_call*) noexcept;

	st_value STRATA_CALL BaseDefaultCompany(st_call* Call) noexcept;

	// A change the store refused: if it broke one of the model's rules, the rule's own message is given.
	[[noreturn]] void Explain(const FModelClass* Model, const std::exception& Problem);

	st_rs STRATA_CALL BaseCreate(st_call* Call, st_vals* Rv) noexcept;

	uint8_t STRATA_CALL BaseWrite(st_call* Call, st_vals* Rv) noexcept;

	uint8_t STRATA_CALL BaseUnlink(st_call* Call) noexcept;

	// Turns one search condition on `Model` into what the store understands. `Path` is a
	// field name, "id", or a walk through relational fields ("line_ids.price").
	FStoreTerm SearchTerm(FModelClass* Model, std::string_view Path, uint32_t Op, const st_value& Value);

	// The conditions of a search, as the store understands them: all must hold.
	// An "and", "or" or "not" stands before the conditions it applies to, so the
	// list is read from its end: what each one applies to is then already known.
	std::vector<FStoreTerm> SearchTerms(FEnv* Env, FModelClass* Model, const st_domain& Domain);

	st_rs STRATA_CALL BaseSearch(st_call* Call, st_domain Domain) noexcept;

	int64_t STRATA_CALL BaseSearchCount(st_call* Call, st_domain Domain) noexcept;

	st_str STRATA_CALL BaseDisplayName(st_call* Call) noexcept;

} // namespace Strata::Core
