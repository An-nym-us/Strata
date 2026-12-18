// What people and apps do with jobs (ir.job): planning one, stopping it, having it tried again, putting it aside.
#include <base/models/ir_job.h>
#include <base/models/ir_notice.h>
#include "jobs/Jobs.h"
#include "models/Registry.h"
#include "records/Environment.h"

#include <json.hpp>

#include <string_view>

namespace Strata
{

	void FIrJob::TellFailed_Implementation()
	{
		for (const FRecordset Job : *this)
		{
			const st_id Scheduled = Job.Related("cron_id").Id();
			const std::string JobName(Job.Get("name").AsStr()), WentWrong(Job.Get("problem").AsStr());
			// A scheduled action that fails each time is one notice, counted again; a job started once is one of its own.
			const std::string Key = Scheduled ? "ir.cron," + std::to_string(Scheduled) : "ir.job," + std::to_string(Job.Id());
			Base::NoteForOperator(Env(), "job", Key, FLocText::Format(NSLOCTEXT("Base", "NoticeJobFailed", "The background job \"{0}\" failed: {1}"), JobName, WentWrong));
		}
	}

	FRecordset FIrJob::Plan_Implementation(FRecordset Records, std::string_view What, std::string_view Title)
	{
		Core::FEnv* Owning = Core::Owner(Env().Raw());
		const FEnv System = Env().Sudo();
		FVals Values = System.Vals({{"name", Title}, {"model_name", Core::CacheOf(Records.Raw().cache)->ModelClass->NameText}, {"method_name", What}, {"as_system", Env().IsSudo()}, {"lang", System.Hold(Env().Lang())}});
		Values.Set("record_ids", System.Hold(nlohmann::json(Records.Ids()).dump()));
		Values.Set("companies", System.Hold(nlohmann::json(Owning->Access.Companies()).dump()));
		if (!Owning->Who.bSystem)
		{
			Values.Set("user_id", FValue::Ref(Owning->Who.Uid));
		}
		Owning->AfterCommit.NoteJobPlanned(); // untested: only sooner, whoever runs jobs looks every few seconds anyway
		return Base::Create(System["ir.job"], Values);
	}

	FRecordset FIrJob::RequireOwn() const
	{
		CheckAccess(EPerm::Read); // the rules of this model: one's own, or Settings
		return Sudo();
	}

	bool FIrJob::Stop_Implementation()
	{
		for (const FRecordset Job : RequireOwn())
		{
			const bool bRuns = Job.Get("state").AsStr() == "running";
			if (bRuns || Job.Get("state").AsStr() == "waiting")
			{
				Base::Write(Job, bRuns ? Job.Env().Vals({{"stopping", true}}) : Job.Env().Vals({{"state", "stopped"}, {"date_done", Now()}}));
			}
		}
		return true;
	}

	bool FIrJob::TryAgain_Implementation()
	{
		for (const FRecordset Job : RequireOwn())
		{
			const std::string_view Was = Job.Get("state").AsStr();
			if (Was == "failed" || Was == "stopped" || Was == "waiting")
			{
				Base::Write(Job, Job.Env().Vals({{"state", "waiting"}, {"failures", 0}, {"settled", false}, {"nextcall", Now()}, {"problem", FValue()}}));
				Cast<FIrJob>(Job).TellSettled();
				Core::Owner(Env().Raw())->AfterCommit.NoteJobPlanned(); // untested: only sooner, as in Plan()
			}
		}
		return true;
	}

	bool FIrJob::PutAside_Implementation()
	{
		const FRecordset Own = RequireOwn();
		Base::Write(Own, Own.Env().Vals({{"settled", true}}));
		Cast<FIrJob>(Own).TellSettled();
		return true;
	}

	void FIrJob::NoteProgress_Implementation(int64_t Done, int64_t Total)
	{
		Core::Jobs::NoteProgress(Done, Total);
	}

	void FIrJob::ClearOld_Implementation()
	{
		const FDatetimeValue Week = Now().AddSeconds(-7 * 86400), Quarter = Now().AddSeconds(-90 * 86400);
		const FDomain Over = FDomain{{"state", ST_EQ, "done"}} || FDomain{{"state", ST_EQ, "stopped"}};
		Base::Unlink(Base::Search(*this, Over && FDomain{{"date_done", ST_LT, Week}}));
		Base::Unlink(Base::Search(*this, FDomain{{"state", ST_EQ, "failed"}, {"date_done", ST_LT, Quarter}}));
	}

} // namespace Strata
