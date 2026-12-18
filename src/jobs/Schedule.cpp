// The scheduled actions (ir.cron): when each is due, and the job that is made of it then.
#include <base/models/ir_notice.h>
#include <base/models/ir_cron.h>
#include "jobs/Jobs.h"
#include "jobs/RunningJobs.h"

#include <algorithm>
#include <string>
#include <vector>

namespace Strata::Core::Jobs
{
	namespace
	{

		// A moment some calendar months later, on the same day of the month where there is one.
		FDatetimeValue AddMonths(FDatetimeValue Moment, int64_t Months)
		{
			const FDateValue Day{Moment.Micros / Detail::MicrosPerDay};
			const int64_t Rest = Moment.Micros - Day.Days * Detail::MicrosPerDay;
			const int64_t Month = static_cast<int64_t>(Day.Year()) * 12 + (Day.Month() - 1) + Months;
			const int Year = static_cast<int>(Month / 12), InYear = static_cast<int>(Month % 12) + 1;
			const int64_t First = FDateValue::Of(Year, InYear, 1).Days;
			const int64_t Length = FDateValue::Of(InYear == 12 ? Year + 1 : Year, InYear == 12 ? 1 : InYear + 1, 1).Days - First;
			return FDatetimeValue{(First + std::min<int64_t>(Day.Day(), Length) - 1) * Detail::MicrosPerDay + Rest};
		}

		// When a scheduled action runs next: the first time after now, in its own rhythm.
		FDatetimeValue NextTime(const FRecordset& Action)
		{
			const std::string Unit(Action.Get("interval_type").AsStr());
			const int64_t Every = Action.Get("interval_number").AsInt(); // more than 0, as ir.cron checks
			FDatetimeValue Next = Action.Get("nextcall").AsDatetime();
			const FDatetimeValue Moment = Now();
			if (Unit == "months")
			{
				do
				{
					Next = AddMonths(Next, Every);
				} while (Next.Micros <= Moment.Micros);
				return Next;
			}
			const int64_t Step = Every * (Unit == "minutes" ? 60 : Unit == "hours" ? 3600
			                                                   : Unit == "weeks"   ? 604800
			                                                                       : 86400) *
			                     1000000LL;
			// untested (always so): a step of 0 is refused when stored (check_strictly_positive_interval)
			return FDatetimeValue{Next.Micros + (SafeDivide<int64_t>(Moment.Micros - Next.Micros, Step) + 1) * Step};
		}

		FRecordset TriggersOf(const Strata::FEnv& Env, const FDomain& Which)
		{
			return Base::Search(Env["ir.cron.trigger"], Which && FDomain{{"call_at", ST_LE, Now()}});
		}

		// Makes the job of one action that is due. The row is kept to this server meanwhile: another that waited for it
		// finds that its time has moved on.
		void PlanAction(st_id Id)
		{
			const FSystemEnv System;
			Owner(System.Env.Raw())->Store().LockRow("ir_cron", Id);
			const FRecordset Action = System.Env["ir.cron"].Browse({Id});
			const bool bTurn = Action.Get("nextcall").AsDatetime().Micros <= Now().Micros; // untested (<= as <): the same microsecond
			const FRecordset Triggers = TriggersOf(System.Env, FDomain{{"cron_id", ST_EQ, FValue::Ref(Id)}});
			const FRecordset Jobs = System.Env["ir.job"], Before = Base::Search(Jobs, FDomain{{"cron_id", ST_EQ, FValue::Ref(Id)}} && (FDomain{{"state", ST_EQ, "waiting"}} || FDomain{{"state", ST_EQ, "running"}}));
			// One that listens runs on beyond its turn on purpose.
			if (bTurn && !Before.IsEmpty() && !Action.Get("listens").AsBool())
			{
				Base::NoteForOperator(System.Env, "schedule", "ir.cron," + std::to_string(Id), FLocText::Format(NSLOCTEXT("Base", "NoticeTurnMissed", "The scheduled action \"{0}\" was due, but its run before had not ended: this turn was left out."), Action.Get("name").AsStr()));
			}
			if (Before.IsEmpty() && (bTurn || !Triggers.IsEmpty())) // untested (without "(bTurn || !Triggers.IsEmpty())"): another server was faster
			{
				Base::Create(Jobs, System.Env.Vals({{"name", Action.Get("name")}, {"model_name", Action.Get("model")}, {"method_name", Action.Get("method")}, {"cron_id", FValue::Ref(Id)}, {"listens", Action.Get("listens")}}));
			}
			if (Before.IsEmpty() || Before.Get("state").AsStr() == "waiting") // one that runs may be past what was asked for: once more after it
			{
				Base::Unlink(Triggers);
			}
			if (bTurn)
			{
				Base::Write(Action, System.Env.Vals({{"nextcall", NextTime(Action)}}));
			}
			System.Env.Commit();
		}

	} // namespace

	bool HasDueTrigger()
	{
		const FSystemEnv System;
		return !TriggersOf(System.Env, FDomain().Limit(1)).IsEmpty();
	}

	void PlanDueActions(std::string& Problems)
	{
		std::vector<st_id> Due;
		{
			const FSystemEnv System;
			if (System.Env.Setting("database_silent").AsBool())
			{ // a copy: what it would do, the database it was made of does
				return;
			}
			std::vector<st_id> Asked; // kept until the search is done: a condition only points at its list
			for (const FRecordset Trigger : TriggersOf(System.Env, FDomain()))
			{
				Asked.push_back(Trigger.Related("cron_id").Id());
			}
			const FDomain Wanted = FDomain{{"nextcall", ST_LE, Now()}} || FDomain{{"id", ST_IN, FValue::Ids(Asked)}};
			Due = Base::Search(System.Env["ir.cron"], FDomain(Wanted).OrderBy("priority, id")).Ids();
		}
		for (const st_id Id : Due)
		{
			try
			{
				PlanAction(Id);
			}
			catch (const std::exception& Exception)
			{                                                                               // untested: the database went away in between
				Problems += (Problems.empty() ? "" : "\n") + std::string(Exception.what()); // untested: as above
			}
		}
	}

} // namespace Strata::Core::Jobs

namespace Strata
{

	void FIrCron::Trigger_Implementation(FValue At)
	{
		EnsureOne();
		const FEnv System = Env().Sudo();
		Base::Create(System["ir.cron.trigger"], System.Vals({{"cron_id", FValue::Ref(Id())}, {"call_at", At}}));
	}

} // namespace Strata
