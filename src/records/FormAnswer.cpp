// The answer to a form that is being filled in (onchange): what the methods that watch the changed field, and the values
// worked out from it, make of what was typed, without saving anything.
#include "records/CommonMethods.h"
#include "access/Access.h"

#include <Strata/BaseModels.h>

#include <algorithm>
#include <optional>

namespace Strata::Core
{
	namespace
	{
		// The text of one field a warning returned: one that is there but is not a text is refused.
		std::string WarningText(const std::string& Where, st_name Key, const st_value& Value)
		{
			if (Value.type != ST_STR)
			{
				throw FError(Where + " returned a warning whose " + NameToText(Key) + " is not text");
			}
			return std::string(Value.u.s, Value.len); // vals_set keeps every text in the environment's memory
		}

		// Whether a warning asks for a dialog: `type` is "dialog" (the default), or "notification".
		bool WarningIsDialog(const std::string& Where, const st_value& Value)
		{
			const std::string_view Kind = Value.type == ST_STR ? std::string_view(Value.u.s, Value.len) : std::string_view();
			if (Kind != "dialog" && Kind != "notification")
			{
				throw FError(Where + " returned a warning whose type is not 'dialog' or 'notification'");
			}
			return Kind == "dialog";
		}

		// What one onchange method warned: none when it returned nothing or empty field values, else the
		// warning its FVals held. An unknown key, a wrong type or an empty text is refused, naming the method.
		std::optional<FOnchangeWarning> WarningOf(const FModelClass* Model, uint32_t Method, const st_value& Returned)
		{
			if (!Returned.u.p) // nothing returned, or empty FVals: the pointer of neither is there
			{
				return std::nullopt;
			}
			const FValsObj& Given = *static_cast<const FValsObj*>(Returned.u.p);
			if (Given.Items.empty())
			{
				return std::nullopt;
			}
			static const st_name Title = MakePermanentName("title"), Message = MakePermanentName("message"), Type = MakePermanentName("type");
			const std::string Where = "onchange method '" + NameToText(MethodName(Method)) + "' of model '" + Model->NameText + "'";
			FOnchangeWarning Warning;
			for (const auto& [Key, Value] : Given.Items)
			{
				if (Key == Title)
				{
					Warning.Title = WarningText(Where, Key, Value);
				}
				else if (Key == Message)
				{
					Warning.Message = WarningText(Where, Key, Value);
				}
				else if (Key == Type)
				{
					Warning.bDialog = WarningIsDialog(Where, Value);
				}
				else
				{
					throw FError(Where + " returned a warning with an unknown key '" + NameToText(Key) + "': a warning has title, message and type");
				}
			}
			if (Warning.Title.empty())
			{
				throw FError(Where + " returned a warning with no title");
			}
			if (Warning.Message.empty())
			{
				throw FError(Where + " returned a warning with no message");
			}
			return Warning;
		}

		// One answer to a form that is being filled in: the record is made or changed as a draft, the
		// methods that watch the changed field run, and what is then different from what was sent is told.
		class FFormAnswer
		{
		public:
			FFormAnswer(TCall<FVals(FVals, std::string_view)>& InSelf, const FVals& InValues, std::string_view Changed)
				: Self(InSelf), Values(InValues), Model(ClassOf(InSelf)), Env(HostEnv(InSelf)), Sent(InValues.Raw() ? reinterpret_cast<const FValsObj*>(InValues.Raw()) : nullptr), Record(InSelf)
			{
				if (Changed.empty())
				{
					return;
				}
				ChangedSlot = Model->Find(FindPermanentName(Changed)); // a name no app has is none: nothing is kept for it
				if (ChangedSlot < 0)
				{
					throw FError("model '" + Model->NameText + "' has no field '" + std::string(Changed) + "'");
				}
			}

			// What the draft is different in is kept here: it is taken back before the answer is given.
			void WorkOut()
			{
				FillIn();
				RunWatchers();
				NoteDifferences();
			}

			FVals Answer() const
			{
				FVals Out = Self.Env().Vals();
				for (const auto& [Name, Value] : After)
				{
					GApi->vals_set(Out.Raw(), Name, Value.View());
				}
				for (const auto& [Name, List] : AfterLists)
				{
					GApi->vals_set(Out.Raw(), Name, FValue::Ids(List).Raw);
				}
				return Out;
			}

			// The warning the methods gave, for the environment to keep until the server takes it.
			std::optional<FOnchangeWarning> TakeWarning()
			{
				return std::move(Warning);
			}

		private:
			// The framework's own create and write, not the apps' overrides of them: nothing is being
			// saved, so nothing an app does when a record is saved (numbering it, telling others) may happen.
			void FillIn()
			{
				if (Self.IsEmpty())
				{
					const FVals Start = Sent ? Values : Self.Env().Vals();
					const st_rs Made = DraftCreate(Env, Self.Raw(), Start.Raw());
					if (Env->Abi.error)
					{
						Detail::Raise(Env->Raw());
					}
					Record = FRecordset(Env->Raw(), Made);
				}
				else if (Sent && !Sent->Items.empty() && !DraftWrite(Env, Self.Raw(), Values.Raw()))
				{
					Detail::Raise(Env->Raw());
				}
				if (ChangedSlot >= 0)
				{ // a computed field that can be typed into was sent with what it held before this change
					MarkWorkedOutFrom(Env, CacheOf(Record.Raw().cache)->ModelClass, static_cast<uint32_t>(ChangedSlot), Record.Id());
				}
			}

			void RunWatchers()
			{
				for (const FModelClass::FCheck& Watch : Model->Onchanges)
				{
					if (ChangedSlot >= 0 && std::find(Watch.Slots.begin(), Watch.Slots.end(), static_cast<uint32_t>(ChangedSlot)) == Watch.Slots.end())
					{
						continue;
					}
					st_value Returned{};
					if (!GApi->call_dynamic(Env->Raw(), Record.Raw(), MethodName(Watch.Method), nullptr, 0, &Returned))
					{
						Detail::Raise(Env->Raw());
					}
					AddWarning(Watch, Returned);
				}
			}

			// Keeps the warning one more method gave: one warning keeps its title, several keep the first's,
			// and their messages come one after another. A dialog asked for anywhere makes the joined one a dialog.
			void AddWarning(const FModelClass::FCheck& Watch, const st_value& Returned)
			{
				const std::optional<FOnchangeWarning> One = WarningOf(Model, Watch.Method, Returned);
				if (!One)
				{
					return;
				}
				if (!Warning)
				{
					Warning = One;
					return;
				}
				Warning->Message += "\n" + One->Message;
				Warning->bDialog = Warning->bDialog || One->bDialog;
			}

			// Whether the form already shows this value: it was sent so.
			bool IsAsSent(const FField& Field, const FVal& Now) const
			{
				bool bAsSent = false;
				for (size_t Index = 0; Sent && Index < Sent->Items.size(); ++Index)
				{
					if (Sent->Items[Index].first != Field.Name)
					{
						continue;
					}
					const FVal Was = FVal::From(Sent->Items[Index].second);
					bAsSent = Was.Type == Now.Type && (Was.IsNull() || Compare(Was, Now) == 0);
					// A related field that is typed into, on a record that has nothing to read it from yet
					// (a new company's name, before the company has its contact): what was typed stays.
					FRecordset From = Record;
					for (size_t At = 0; Field.bWriteThrough && At + 1 < Field.Related.size() && !From.IsEmpty(); ++At)
					{
						From = From.Related(NameToText(Field.Related[At]));
					}
					bAsSent = bAsSent || (Field.bWriteThrough && From.IsEmpty());
				}
				return bAsSent;
			}

			static bool IsDraft(st_id Id)
			{
				return Id >= FirstDraftId; // untested (>= as >): that very number is never drawn
			}

			void NoteDifferences()
			{
				for (const FField& Field : Model->Fields)
				{
					if (Field.Type == ST_F_ONE2MANY || Model->IsKeptByHost(static_cast<int>(Field.Slot)))
					{
						continue;
					}
					const std::string Name = NameToText(Field.Name);
					if (Field.Type == ST_F_MANY2MANY)
					{
						std::vector<st_id> Ids = Record.Related(Name).Ids();
						std::erase_if(Ids, IsDraft);
						AfterLists.emplace_back(Field.Name, std::move(Ids));
						continue;
					}
					FVal Now = FVal::From(Record.Get(Name).Raw);
					if (Field.Type == ST_F_MANY2ONE && IsDraft(Now.IntValue)) // untested (without "Field.Type == ST_F_MANY2ONE"): no number, day or moment is as large
					{                                                         // made for this answer only (a new user's contact): the form is not told of a record that will not be there
						Now = FVal();
					}
					if (!IsAsSent(Field, Now))
					{
						After.emplace_back(Field.Name, std::move(Now));
					}
				}
			}

			TCall<FVals(FVals, std::string_view)>& Self;
			const FVals& Values;
			const FModelClass* Model;
			FEnv* Env;
			const FValsObj* Sent;
			int ChangedSlot = -1; // -1: the form was opened, nothing was changed
			FRecordset Record;
			std::vector<std::pair<st_name, FVal>> After;
			std::vector<std::pair<st_name, std::vector<st_id>>> AfterLists;
			std::optional<FOnchangeWarning> Warning;
		};
	} // namespace

	FVals FormChanged(TCall<FVals(FVals, std::string_view)>& Self, FVals Values, std::string_view Changed)
	{
		if (Self.Num() > 1)
		{
			throw FError("onchange works on one record at a time");
		}
		FEnv* Env = HostEnv(Self);
		Env->OnchangeWarning.reset(); // what an earlier answer warned is not this one's; a throw leaves none
		// It runs the model's methods on what the form holds: only for someone who could save the form, whichever way it is
		// asked for. For a record that exists, they must be able to read and change it.
		FModelClass* Model = ClassOf(Self);
		RequireRight(Env, Model, Self.IsEmpty() ? ST_PERM_CREATE : ST_PERM_WRITE);
		for (const uint32_t Perm : {uint32_t(ST_PERM_READ), uint32_t(ST_PERM_WRITE)})
		{
			if (!Self.IsEmpty())
			{
				RequireRows(Env, Model, Perm, {Self.Id()});
			}
		}
		FFormAnswer Form(Self, Values, Changed);
		const uint32_t Mark = Env->Savepoint();
		const bool bWasDraft = Env->bDraft;
		Env->bDraft = true;
		try
		{
			Form.WorkOut();
		}
		catch (...)
		{
			Env->bDraft = bWasDraft;
			Env->SavepointEnd(Mark, false);
			throw;
		}
		Env->bDraft = bWasDraft;
		Env->SavepointEnd(Mark, false);
		FVals Answered = Form.Answer();
		Env->OnchangeWarning = Form.TakeWarning();
		return Answered;
	}
} // namespace Strata::Core
