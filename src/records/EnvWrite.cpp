// The base model's write: the values sorted by where they go, what the records keep themselves, and what follows from it.
#include "access/Access.h"
#include "basics/Text.h"
#include "records/EnvParts.h"
#include "records/Files.h"

#include <algorithm>

namespace Strata::Core
{

	namespace
	{

		// One write to some records of a model. The steps run in the order Run() has them.
		struct FWriting
		{
			FEnv* Env;
			FCache* Cache;
			st_rs Records;
			const FValsObj* Vals;
			FModelClass* Model = Cache->ModelClass;
			std::vector<st_id> Ids = {}; // of the records

			FRow Stored = {};                                        // what goes to the store, by column
			std::vector<std::pair<uint32_t, FVal>> Own = {};         // the values the records keep themselves
			std::vector<std::pair<uint32_t, st_value>> Many = {};    // lists
			std::vector<std::pair<uint32_t, FVal>> Inversed = {};    // computed fields that take a value through their inverse method
			std::vector<std::pair<uint32_t, st_value>> Through = {}; // related fields whose value goes to the record it is read from
			std::vector<uint32_t> Written = {};                      // every field named
			FPassed Passed = {};                                     // values that belong to a parent model
			FGivenValues::FGiving Giving{Env->Given, Env->Outdated};

			void Run()
			{
				for (uint32_t Index = 0; Index < Records.n; ++Index)
				{
					Ids.push_back(Cache->Ids[Records.rows[Index]]);
				}
				CheckAccess();
				// A change may move a record to a company where the user's roles let them change none.
				const bool bByCompany = !Env->bDraft && HasCompanyRights(Env, Model, ST_PERM_WRITE);
				FUndo Undo(Env, bByCompany);
				SortValues();
				RoundAmounts();
				NoteWho();
				WriteParents();
				if (!Own.empty())
				{
					WriteOwn();
				}
				for (uint32_t Index = 0; Index < Records.n; ++Index)
				{
					for (const auto& [Slot, Value] : Many)
					{
						WriteMany(Env, Cache, Records.rows[Index], Model->Fields[Slot], Value);
					}
				}
				for (const auto& [Slot, Value] : Through)
				{
					WriteThrough(Model->Fields[Slot], Value);
				}
				for (const auto& [Slot, Value] : Inversed)
				{
					WriteInversed(Model->Fields[Slot], Value);
				}
				Finish();
				if (bByCompany)
				{
					RequireCompanyRights(Env, Model, ST_PERM_WRITE, Ids);
				}
				Undo.KeepChanges();
			}

			void CheckAccess()
			{
				RequireRight(Env, Model, ST_PERM_WRITE);
				if (const FField* Link = Env->bAsSystem ? nullptr : Model->ThroughLink())
				{ // what belongs to a record is moved to another one only by who may change that one too
					for (const auto& [Name, Value] : Vals->Items)
					{
						if (Name == Link->Name && Value.type == ST_REF + 0u) // untested (without "Value.type == ST_REF + 0u"): a link to nothing is refused either way: the field is required
						{
							RequireRows(Env, Link->LinkedModel, ST_PERM_WRITE, {Value.u.i}); // the right to the model is the one asked for above
						}
					}
				}
				// Under record rules the records are checked before the change, as in Odoo, and not
				// after it (the owner's decision, 2026-12-11): a user may change a record into one
				// they could not have changed, and it is out of their reach from then on.
				if (!Env->bDraft)
				{
					RequireRows(Env, Model, ST_PERM_WRITE, Ids);
				}
			}

			void SortValues()
			{
				for (const auto& NameAndValue : Vals->Items)
				{
					const int FieldPosition = Model->Find(NameAndValue.first);
					if (FieldPosition < 0)
					{
						throw FError("model '" + Model->NameText + "' has no field '" + NameToText(NameAndValue.first) + "'");
					}
					if (Model->IsKeptByHost(FieldPosition))
					{
						continue;
					}
					Written.push_back(static_cast<uint32_t>(FieldPosition));
					SortValue(Model->Fields[static_cast<size_t>(FieldPosition)], NameAndValue.second);
				}
			}
			void SortValue(const FField& Field, const st_value& Given)
			{
				if (Field.bInherited)
				{
					Passed[Field.ParentModel].emplace_back(Field.Name, Given);
					return;
				}
				const bool bGoesElsewhere = Field.Computed() && !Field.bOverwritable;
				if (bGoesElsewhere && !Field.bWriteThrough && !Field.InverseId)
				{
					throw FError(NotSettable(Model, Field));
				}
				if (IsMany(Field.Type))
				{
					Many.emplace_back(Field.Slot, Given);
					return;
				}
				FVal Value = Checked(Model, Field, Given);
				RequireValue(Env, Model, Field, Value);
				if (bGoesElsewhere && Field.bWriteThrough)
				{
					Through.emplace_back(Field.Slot, Given);
				}
				else if (bGoesElsewhere)
				{
					Inversed.emplace_back(Field.Slot, std::move(Value));
				}
				else
				{
					if (Field.Stored())
					{
						Stored.emplace_back(Field.Column, Value);
					}
					Own.emplace_back(Field.Slot, std::move(Value));
				}
			}

			// The currencies an amount is in: the one being written, or those the records have, each once.
			std::vector<st_id> CurrenciesOf(const FField& Amount)
			{
				const uint32_t Currency = static_cast<uint32_t>(Model->Find(Amount.CurrencyName));
				for (const auto& [Slot, Value] : Own)
				{
					if (Slot == Currency)
					{
						return {Value.Type == ST_REF ? Value.IntValue : 0};
					}
				}
				const FAsSystem Framework(Env); // the write's own reading: the user may write and not read (75)
				std::vector<st_id> Out;
				for (uint32_t Index = 0; Index < Records.n; ++Index)
				{
					const st_value Has = ReadCell(Env, Cache, Records.rows[Index], Currency);
					const st_id Each = Has.type == ST_REF ? Has.u.i : 0;
					if (std::find(Out.begin(), Out.end(), Each) == Out.end())
					{
						Out.push_back(Each);
					}
				}
				return Out;
			}
			// Money is kept to the decimals of its currency. One amount written to records in several currencies must
			// round alike in each, or the write is refused: kept as it is, it would be wrong in some of them (review F11).
			// review: Odoo rounds in the first record's currency; refusing is stricter, and splitting the write by currency is the other way
			void RoundAmounts()
			{
				for (auto& [Slot, Value] : Own)
				{
					const FField& Field = Model->Fields[Slot];
					if (Field.Type != ST_F_MONETARY || Value.IsNull() || Model->Find(Field.CurrencyName) < 0)
					{
						continue;
					}
					const std::vector<st_id> Currencies = CurrenciesOf(Field);
					const FVal Given = Value;
					RoundMoney(Env, Currencies.front(), Value);
					for (size_t Index = 1; Index < Currencies.size(); ++Index)
					{
						FVal Other = Given;
						RoundMoney(Env, Currencies[Index], Other);
						if (Other.Num() != Value.Num())
						{
							throw FError("'" + NameToText(Field.Name) + "' is written to records in different currencies that round it differently: write it to each currency's records apart");
						}
					}
					for (auto& [Column, Kept] : Stored)
					{
						if (Column == Field.Column)
						{
							Kept = Value;
						}
					}
				}
			}

			// Who changes the records, and when, unless only fields kept aside are written.
			void NoteWho()
			{
				static const st_name AsideMark = MakePermanentName("aside");
				const bool bChanges = std::any_of(Written.begin(), Written.end(), [&](uint32_t Slot)
				{
					const std::vector<st_name>& Marks = Model->Fields[Slot].Marks;
					return std::find(Marks.begin(), Marks.end(), AsideMark) == Marks.end();
				});
				if (Model->WriteDateSlot >= 0 && bChanges) // untested (>= as >): a model's first field is never this one
				{
					Env->Store();
					FVal Now;
					Now.Type = ST_DATETIME;
					Now.IntValue = Env->Transaction.BeganAt();
					Stored.emplace_back(Model->Fields[static_cast<size_t>(Model->WriteDateSlot)].Column, Now);
					Own.emplace_back(static_cast<uint32_t>(Model->WriteDateSlot), std::move(Now));
				}
				if (Model->WriteUidSlot >= 0 && bChanges) // untested (>= as >): a model's first field is never this one
				{
					Stored.emplace_back(Model->Fields[static_cast<size_t>(Model->WriteUidSlot)].Column, ActingUser(Env));
					Own.emplace_back(static_cast<uint32_t>(Model->WriteUidSlot), ActingUser(Env));
				}
			}

			// Passes on to the linked parent records what they keep.
			void WriteParents()
			{
				for (const auto& [Parent, Items] : Passed)
				{
					const auto Delegate = std::find_if(Model->Delegates.begin(), Model->Delegates.end(), [Wanted = Parent](const auto& Each)
					{ return Each.first == Wanted; });
					const uint32_t Link = static_cast<uint32_t>(Model->Find(Delegate->second));
					std::set<st_id> Found;
					{
						const FAsSystem Framework(Env); // the write's own reading (75); the parents' write below is the user's
						for (uint32_t Index = 0; Index < Records.n; ++Index)
						{
							Found.insert(ReadCell(Env, Cache, Records.rows[Index], Link).u.i); // every one has its parent: the link is required
						}
					}
					const std::vector<st_id> Parents(Found.begin(), Found.end());
					Base::Write(ModelOf(Env, Parent).Browse(Parents.data(), static_cast<uint32_t>(Parents.size())), MakeVals(Env, Items));
				}
			}

			// Whether a write to one record, of plain values that no rule of the database has to see at once, waits: a
			// loop that changes a million records one by one then sends them a batch to a statement, as computed values go.
			bool PutOff()
			{
				std::vector<std::pair<uint32_t, const FVal*>> Later;
				bool bLater = Ids.size() == 1 && Model->Rules.empty();
				for (const auto& [Slot, Value] : Own)
				{
					const FField& Field = Model->Fields[Slot];
					if (!Field.Stored())
					{
						continue;
					}
					// write_uid is a link, but always to the user doing the work, who exists: no rule can refuse it.
					bLater = bLater && (static_cast<int>(Slot) == Model->WriteUidSlot || IsCertain(Env, Field, Value)); // untested (never so; without "static_cast<int>(Slot) == Model->WriteUidSlot"; without "IsCertain(Env, Field, Value)"): the change then goes out by itself, only slower
					Later.emplace_back(Slot, &Value);
				}
				if (!bLater)
				{
					return false;
				}
				Env->Store(); // the transaction is open from here
				for (const auto& [Slot, Value] : Later)
				{
					Env->Computed.Add(Model->Abi.index, Slot, Ids[0], *Value);
				}
				if (Env->Computed.IsFull())
				{
					WriteComputed(Env);
				}
				return true;
			}
			// A new parent_id on a model with _parent_store moves the records, and all below them, in its tree. Before the
			// parent itself is stored: a record put below itself is refused with nothing changed.
			void MoveInOwnTree()
			{
				for (const auto& [Slot, Value] : Own)
				{
					if (static_cast<int>(Slot) == Model->TreeParentSlot)
					{
						MoveInTree(Env, Model, Ids, Value.Type == ST_REF ? Value.IntValue : 0);
					}
				}
			}
			void StoreOwn()
			{
				for (const auto& [Slot, Value] : Own)
				{
					RequireLinkStays(Env, Model->Fields[Slot], Value);
				}
				if (Stored.empty() || PutOff())
				{
					return;
				}
				try
				{
					WriteComputed(Env); // what waits goes first, so the order of changes holds
					Env->StoreToChange(Model, Ids).Update(Model->Table, Ids, Stored);
				}
				catch (const std::exception& Problem)
				{
					ExplainRefusal(Model, Problem);
				}
			}
			// What the records hold in a field some method follows, before it is written.
			void NoteFollowed(const FField& Field)
			{
				for (uint32_t Index = 0; Field.bFollowed && Index < Records.n; ++Index)
				{
					FVal Before;
					{
						const FAsSystem Framework(Env); // the write's own reading (75); the change is noted as the user's
						Before = FVal::From(ReadCell(Env, Cache, Records.rows[Index], Field.Slot));
					}
					NoteChange(Env, Model, Field, Ids[Index], std::move(Before));
				}
			}
			void WriteOwn()
			{
				std::vector<uint32_t> Slots;
				for (const auto& [Slot, Value] : Own)
				{
					if (Model->bReacts)
					{
						Slots.push_back(Slot);
					}
					if (Model->Fields[Slot].bOverwritable)
					{
						Giving.Protect(Model->Abi.index, Slot, Ids);
					}
				}
				MarkDependentsOutOfDate(Env, Model, Slots, Ids, EWhen::Before);
				for (const auto& [Slot, Value] : Own)
				{
					NoteFollowed(Model->Fields[Slot]);
				}
				MoveInOwnTree();
				StoreOwn();
				for (const auto& [Slot, Value] : Own)
				{
					for (uint32_t Index = 0; Index < Records.n; ++Index)
					{
						Cache->Set(Records.rows[Index], Slot, Value);
					}
				}
				for (const auto& [Slot, Value] : Own)
				{
					ParentListChanged(Env, Model->Fields[Slot], Value);
				}
				MarkDependentsOutOfDate(Env, Model, Slots, Ids, EWhen::After);
			}
			// Follows the path of a related field to the records its value is read from, and writes it there.
			void WriteThrough(const FField& Field, const st_value& Given)
			{
				std::vector<st_id> Targets;
				FModelClass* TargetModel = Model;
				for (uint32_t Index = 0; Index < Records.n; ++Index)
				{
					FCache* At = Cache;
					uint32_t AtRow = Records.rows[Index];
					bool bReached = true;
					for (size_t Step = 0; Step + 1 < Field.Related.size(); ++Step)
					{
						const FField& Link = At->ModelClass->Fields[static_cast<size_t>(At->ModelClass->Find(Field.Related[Step]))];
						const st_value Value = ReadCell(Env, At, AtRow, Link.Slot);
						if (Value.type == ST_NULL)
						{
							bReached = false; // nothing is linked: there is nowhere to write, as in Odoo
							break;
						}
						At = Env->Cache(Env->ModelRegistry->Get(Link.Comodel));
						AtRow = At->Row(Value.u.i);
					}
					if (bReached)
					{
						TargetModel = At->ModelClass;
						if (std::find(Targets.begin(), Targets.end(), At->Ids[AtRow]) == Targets.end())
						{
							Targets.push_back(At->Ids[AtRow]);
						}
					}
				}
				if (!Targets.empty())
				{
					Base::Write(ModelOf(Env, TargetModel->Name).Browse(Targets.data(), static_cast<uint32_t>(Targets.size())), MakeVals(Env, {{Field.Related.back(), Given}}));
				}
			}

			// The records take the value, then the field's inverse method carries it over to what it is worked out from.
			void WriteInversed(const FField& Field, const FVal& Value)
			{
				NoteFollowed(Field);
				for (uint32_t Index = 0; Index < Records.n; ++Index)
				{
					Cache->Set(Records.rows[Index], Field.Slot, Value);
				}
				if (Field.Stored())
				{
					Env->StoreToChange(Model, Ids).Update(Model->Table, Ids, FRow{{Field.Column, Value}});
					Env->Outdated.Remove(Model->Abi.index, Field.Slot, Ids);
				}
				RunMethod(Env, Model, Field.InverseId, Records);
				MarkDependentsOutOfDate(Env, Model, {Field.Slot}, Ids, EWhen::After);
			}

			void Finish()
			{
				if (!Model->Checks.empty())
				{
					RunChecks(Env, Cache, Records, &Written);
				}
				CheckCompanies(Env, Cache, Records, &Written);
				SettleFiles(Env, Model, &Written, Ids);
				AskBeforeReadingAgain(Env, Cache, Records);
				if (Cache->SeenEpoch == Env->Access.Epoch())
				{ // whether the user may read these is asked again: the change may have moved them out of reach
					for (uint32_t Index = 0; Index < Records.n; ++Index)
					{
						Cache->Seen[Records.rows[Index]] = 0;
					}
				}
				if (Model->bAccessTable && (Model->AccessSlots.empty() || std::find_first_of(Written.begin(), Written.end(), Model->AccessSlots.begin(), Model->AccessSlots.end()) != Written.end()))
				{
					Env->Access.NoteWritten();
				}
			}
		};

	} // namespace

	uint8_t STRATA_CALL BaseWrite(st_call* Call, st_vals* RawValues) noexcept
	{
		const FEntry Env = Enter(Call->env);
		try
		{
			if (!RawValues)
			{
				throw FError("write needs a set of values");
			}
			RequireRowsThere(Call->self);
			if (Call->self.n != 0)
			{
				FWriting{Env, CacheOf(Call->self.cache), Call->self, reinterpret_cast<const FValsObj*>(RawValues)}.Run();
			}
			return 1;
		}
		catch (const std::exception& Exception)
		{
			Env->Fail(Exception);
		}
		return 0;
	}

} // namespace Strata::Core
