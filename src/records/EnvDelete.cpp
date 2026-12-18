// The base model's unlink: what points at the records, what goes with them, and what is remembered of them. Too many to
// delete in one go are marked instead, and a job removes them in steps (src/jobs/DeletionSteps.cpp).
#include "access/Access.h"
#include "records/EnvParts.h"
#include "records/Files.h"

#include <algorithm>
#include <iterator>

namespace Strata::Core
{

	// Deleted records: nothing is left to work out for them, and nobody is told of what changed on them.
	static void ForgetWork(FEnv* Env, const FModelClass* Model, const std::vector<st_id>& Ids)
	{
		for (const uint32_t Slot : Model->ComputedSlots)
		{
			Env->Outdated.Remove(Model->Abi.index, Slot, Ids);
		}
		Env->Changes.ForgetRecords(Model->Abi.index, Ids);
	}

	// The fields the model has itself, not those of a record it delegates to.
	static std::vector<uint32_t> OwnSlots(const FModelClass* Model)
	{
		std::vector<uint32_t> Slots;
		for (const FField& Field : Model->Fields)
		{
			if (!Field.bInherited)
			{
				Slots.push_back(Field.Slot);
			}
		}
		return Slots;
	}

	void NoteBackAgain(FEnv* Env, FModelClass* Model, const std::vector<st_id>& Ids)
	{
		MarkDependentsOutOfDate(Env, Model, OwnSlots(Model), Ids, EWhen::After);
		Env->NoteTouched(Model, Ids);
	}

	namespace
	{

		// Records elsewhere that point at ones being deleted, through one field of theirs.
		struct FPointing
		{
			FModelClass* Owner;
			const FField* Field;
			std::vector<st_id> Ids = {}, Targets = {}; // beside each other: the record that points, and what at
		};

		// A link that is worked out and stored is about to be asked of the database: where it is out of date it is worked out
		// first, but for records that are on their way out themselves.
		void WorkOutLinks(FEnv* Env, FModelClass* Owner, uint32_t Slot)
		{
			if (const std::set<st_id>* Late = Env->Outdated.Find(Owner->Abi.index, Slot))
			{
				std::vector<st_id> Staying;
				std::copy_if(Late->begin(), Late->end(), std::back_inserter(Staying), [&](st_id Id)
				{ return !Env->Deleting.count({Owner->Abi.index, Id}); });
				Recompute(Env, Owner, Slot, Staying);
			}
		}

		// Finds them, and refuses the delete where the field says so. `bUser`: a user deletes, and is told only of records they may know of.
		// The database is asked, so every link that waits in memory is sent first: one written just now may have moved a
		// record away from those being deleted, or to them. `bOnlyRefuse`: only the fields that forbid the delete are asked about.
		std::vector<FPointing> PointingAt(FEnv* Env, const FModelClass* Model, const std::vector<st_id>& Ids, bool bUser, bool bOnlyRefuse = false)
		{
			std::vector<FPointing> Hits;
			for (const auto& [Owner, Slot] : Model->Referrers)
			{
				FPointing Hit{Owner, &Owner->Fields[Slot]};
				if (bOnlyRefuse && Hit.Field->Ondelete != ST_OD_RESTRICT) // untested (never so): what it finds besides is then found for nothing
				{
					continue; // untested: as above
				}
				WorkOutLinks(Env, Owner, Slot);
				WriteComputed(Env);
				// access: none, the framework finds everything that points at the records being deleted
				for (const auto& [Target, Pointing] : Env->StoreToChange().Children(Owner->Table, Hit.Field->Column, Ids))
				{
					if (!Env->Deleting.count({Owner->Abi.index, Pointing}))
					{
						Hit.Ids.push_back(Pointing);
						Hit.Targets.push_back(Target);
					}
				}
				if (Hit.Ids.empty())
				{
					continue;
				}
				if (Hit.Field->Ondelete == ST_OD_RESTRICT)
				{
					const size_t Known = bUser ? KnownTo(Env, Owner, Hit.Ids) : Hit.Ids.size();
					throw FError("cannot delete this " + Model->Description + ": " +
					             (Known == 0 ? std::string("it is still in use") : std::to_string(Known) + " " + Owner->Description + (Known == 1 ? " record still refers" : " records still refer") + " to it through '" + Hit.Field->Label + "'"));
				}
				Hits.push_back(std::move(Hit));
			}
			return Hits;
		}

		// What points at deleted records goes with them, or lets go of them.
		void FollowDelete(FEnv* Env, const FPointing& Hit)
		{
			if (Hit.Field->Ondelete == ST_OD_CASCADE)
			{ // through their own unlink, so overrides and their own rules apply; what belongs to
				// the record (its messages) goes with it, whoever may delete the record
				const FRecordset Theirs = ModelOf(Env, Hit.Owner->Name).Browse(Hit.Ids.data(), static_cast<uint32_t>(Hit.Ids.size()));
				Base::Unlink(Hit.Owner->Through == Hit.Field->Name ? Theirs.Sudo() : Theirs);
				return;
			}
			MarkDependentsOutOfDate(Env, Hit.Owner, {Hit.Field->Slot}, Hit.Ids, EWhen::After); // while the links are still there to follow
			for (size_t Index = 0; Hit.Field->bFollowed && Index < Hit.Ids.size(); ++Index)
			{
				NoteChange(Env, Hit.Owner, *Hit.Field, Hit.Ids[Index], FVal::From(FValue::Ref(Hit.Targets[Index]).Raw));
			}
			if (static_cast<int>(Hit.Field->Slot) == Hit.Owner->TreeParentSlot)
			{ // records whose parent goes stand at the top of their tree, with those below them
				MoveInTree(Env, Hit.Owner, Hit.Ids, 0);
			}
			Env->StoreToChange(Hit.Owner, Hit.Ids).Update(Hit.Owner->Table, Hit.Ids, FRow{{Hit.Field->Column, FVal{}}});
			if (FCache* OwnerCache = Env->Caches.Find(Hit.Owner))
			{
				for (st_id Id : Hit.Ids)
				{
					auto FoundEntry = OwnerCache->RowOf.find(Id);
					if (FoundEntry != OwnerCache->RowOf.end())
					{
						OwnerCache->Set(FoundEntry->second, Hit.Field->Slot, FVal{});
					}
				}
			}
			Invalidate(Env, Hit.Field->Watchers);
		}

		// Nothing is remembered of records that are gone, or marked to go: what waited to be worked out for them, the lists
		// that may name them, their rows in the cache.
		void ForgetRecords(FEnv* Env, FCache* Cache, const std::vector<st_id>& Ids, const std::vector<uint32_t>& Rows)
		{
			const FModelClass* Model = Cache->ModelClass;
			Env->Transaction.ForgetThere(Model);
			ForgetWork(Env, Model, Ids);
			if (Env->CreatedInBatch)
			{
				Env->CreatedInBatch->Remove(Model, Ids);
			}
			Invalidate(Env, Model->RelDependents);
			for (const FField& Field : Model->Fields)
			{
				Invalidate(Env, Field.Watchers);
			}
			for (uint32_t Row : Rows)
			{
				Cache->Gone[Row] = 1;
				Cache->RowOf.erase(Cache->Ids[Row]);
			}
		}

		// Takes records out of their table, its relations, and everything remembered of them. `Rows`: where they are in the cache.
		void RemoveRecords(FEnv* Env, FCache* Cache, const std::vector<st_id>& Ids, const std::vector<uint32_t>& Rows)
		{
			FModelClass* Model = Cache->ModelClass;
			if (Model->bReacts)
			{
				MarkDependentsOutOfDate(Env, Model, OwnSlots(Model), Ids, EWhen::Gone);
			}
			IStore& Store = Env->StoreToChange(Model, Ids);
			Store.Remove(Model->Table, Ids);
			for (const FRelSpec& RelationTable : Model->RelCleanup)
			{
				Store.RelRemove(RelationTable, Ids, nullptr);
			}
			ForgetRecords(Env, Cache, Ids, Rows);
		}

		// Deletes records the user may delete, with what goes with them. A delete that reaches other records is all or
		// nothing: `Guard` is then the savepoint to go back to if it is refused further down.
		void DeleteRecords(FEnv* Env, FCache* Cache, const std::vector<st_id>& Ids, const std::vector<uint32_t>& Rows, bool bOutermost, uint32_t& Guard)
		{
			FModelClass* Model = Cache->ModelClass;
			RequireRight(Env, Model, ST_PERM_UNLINK);
			RequireRows(Env, Model, ST_PERM_UNLINK, Ids);
			const bool bUser = !Env->bAsSystem;
			// From here it is the framework's work: what goes with these records, or lets go of
			// them, is not the user's to be refused (in Odoo the database does it).
			const FAsSystem Framework(Env);
			if (Model->bAccessTable)
			{
				Env->Access.NoteWritten();
			}
			if (Model->bFiles)
			{
				NoteFilesGoing(Env, Ids);
			}
			const std::vector<FPointing> Hits = PointingAt(Env, Model, Ids, bUser);
			if (bOutermost && !Hits.empty())
			{
				Guard = Env->Savepoint();
			}
			for (const FPointing& Hit : Hits)
			{
				FollowDelete(Env, Hit);
			}
			RemoveRecords(Env, Cache, Ids, Rows);
			if (!Model->FileSlots.empty())
			{
				DeleteFilesOf(Env, Model, Ids);
			}
		}

		// Whether an unlink of so many records goes on in the background: a person's, of more than the administrator lets go
		// in one go (the setting delete_at_once). Not the system's own work (an uninstall, a clean-up nobody asked for) nor
		// an agent's, which leave nothing to run on after them; not the tables everyone's access is worked out from, which
		// are never half gone; and not what the job that removes in steps deletes itself.
		bool GoesOnInSteps(FEnv* Env, const FModelClass* Model, size_t Count)
		{
			// untested (without "Env->bRemovesInSteps"): a lot is no larger than goes at once, unless the setting is lowered at that moment
			if (Env->Who.bSystem || Env->Who.Agent || Env->bRemovesInSteps || Model->bAccessTable)
			{
				return false;
			}
			return static_cast<int64_t>(Count) > Strata::FEnv(Env->Raw()).Setting("delete_at_once").AsInt();
		}

		// ir.deletion marks records and plans the job that removes them (src/jobs/DeletionSteps.cpp).
		const TMethod<FRecordset(FRecordset)> BeginDeletion{"_begin"};

		// Too many records to delete in one go: they are marked as on their way out, which hides them from everybody, and a
		// job removes them in steps. First it is certain that the user may delete every one of them and that no record
		// which points straight at them forbids it: then nothing is marked and the refusal is the one a small delete gets.
		// review: the apps' own versions of unlink have run by now, once, for all the records: a refusal of theirs comes before
		// anything is marked. What only a step can find (a record further down that forbids it, a refusal by the unlink of what
		// goes with them) fails the job, which shows again what it had not removed; what was removed stays removed.
		void MarkForDeleting(FEnv* Env, FCache* Cache, const std::vector<st_id>& Ids, const std::vector<uint32_t>& Rows)
		{
			FModelClass* Model = Cache->ModelClass;
			static const st_name DeletionName = MakePermanentName("ir.deletion");
			const FRecordset Deletions = ModelOf(Env, DeletionName); // as the unlink was asked for: by the user, or under sudo
			RequireRight(Env, Model, ST_PERM_UNLINK);
			RequireRows(Env, Model, ST_PERM_UNLINK, Ids);
			Flush(Env); // what waits to be saved or worked out for them is kept: they may be there again
			{
				const bool bUser = !Env->bAsSystem;
				const FAsSystem Framework(Env);
				PointingAt(Env, Model, Ids, bUser, true);
			}
			const st_id Job = BeginDeletion(Deletions, FRecordset(Deletions.RawEnv(), Env->Rows(Cache, Rows))).Id();
			Env->DeletionJob = Env->DeletionJob ? Env->DeletionJob : Job;
			Env->NoteTouched(Model, Ids);
			Invalidate(Env, Model->Referrers); // links to them read as empty from here on
			ForgetRecords(Env, Cache, Ids, Rows);
		}

		// The records of `Records` that are there and not being deleted further up (a cascade that loops back is left to that
		// call), noted now as being deleted: their ids and rows.
		void TakeForDeleting(FEnv* Env, const st_rs& Records, std::vector<st_id>& Ids, std::vector<uint32_t>& Rows)
		{
			RequireRowsThere(Records);
			const FCache* Cache = CacheOf(Records.cache);
			for (uint32_t Index = 0; Index < Records.n; ++Index)
			{
				const uint32_t Row = Records.rows[Index];
				if (!Cache->Gone[Row] && Env->Deleting.insert({Cache->ModelClass->Abi.index, Cache->Ids[Row]}).second)
				{
					Ids.push_back(Cache->Ids[Row]);
					Rows.push_back(Row);
				}
			}
		}

	} // namespace

	uint8_t STRATA_CALL BaseUnlink(st_call* Call) noexcept
	{
		const FEntry Env = Enter(Call->env);
		const bool bOutermost = Env->Deleting.empty();
		std::vector<st_id> Ids;
		std::vector<uint32_t> Rows;
		try
		{
			TakeForDeleting(Env, Call->self, Ids, Rows);
		}
		catch (const std::exception& Exception)
		{
			Env->Fail(Exception);
			return 0;
		}
		FCache* Cache = CacheOf(Call->self.cache);
		const uint32_t ModelNumber = Cache->ModelClass->Abi.index;
		uint32_t Guard = 0;
		uint8_t Ok = 1;
		try
		{
			if (bOutermost && GoesOnInSteps(Env, Cache->ModelClass, Ids.size()))
			{
				MarkForDeleting(Env, Cache, Ids, Rows);
			}
			else if (!Ids.empty())
			{
				DeleteRecords(Env, Cache, Ids, Rows, bOutermost, Guard);
			}
			if (Guard)
			{
				const uint32_t Other = Guard;
				Guard = 0;
				Env->SavepointEnd(Other, true);
			}
		}
		catch (const std::exception& Exception)
		{
			if (Guard)
			{
				try
				{
					Env->SavepointEnd(Guard, false);
				}
				catch (const std::exception&)
				{ // the transaction itself is lost; the caller learns the first reason
				}
			}
			Env->Fail(Exception);
			Ok = 0;
		}
		for (st_id Id : Ids)
		{
			Env->Deleting.erase({ModelNumber, Id});
		}
		return Ok;
	}

} // namespace Strata::Core
