// What a printer's machine and its senders may do (ir_printer.h): only the machine's own account takes the documents sent to
// it and says they are printed, which deletes them; a sender's document waits as a job, and no more than a printer keeps.
#include <base/models/ir_printer.h>
#include <base/models/ir_attachment.h>

namespace Strata
{

	namespace
	{
		// review: the station's account is the only one any printer's documents reach. Asked of the stored printer, under sudo,
		// so that no rule or right of the person changes the answer.
		void RefuseUnlessStation(const FRecordset& Printer, st_id Uid)
		{
			if (Printer.Sudo().Related("station_user_id").Id() != Uid)
			{
				throw FAccessError(FLocText("Base", "PrinterStation", "Only the account of the machine that prints receives its documents."));
			}
		}
	} // namespace

	FRecordset FIrPrinter::TakeJobs_Implementation()
	{
		for (FIrPrinter& Printer : *this)
		{
			RefuseUnlessStation(Printer, Env().Uid());
		}
		const FRecordset System = Sudo();
		Base::Write(System, Env().Vals({{"last_seen", Now()}}));
		return Base::Search(Env().Sudo()["ir.printer.job"], FDomain{{"printer_id", ST_IN, FValue::Ids(*this)}}.OrderBy("id"));
	}

	FRecordset FIrPrinter::Queue_Implementation(std::string_view Called, std::string_view Bytes)
	{
		const FRecordset Waiting = Env().Sudo()["ir.printer.job"];
		if (Base::SearchCount(Waiting, FDomain{{"printer_id", ST_EQ, FValue::Ref(Id())}}) >= MostWaiting)
		{
			throw FError(FLocText("Base", "PrinterFull", "The printer has 50 documents waiting: send this again once it has printed some."));
		}
		const FRecordset File = Base::AddFile(Env(), Called, Bytes);
		return Base::Create(Waiting, Env().Vals({{"printer_id", FValue::Ref(Id())}, {"name", FValue(Called)}, {"document_id", FValue::Ref(File.Id())}}));
	}

	bool FIrPrinterJob::MarkPrinted_Implementation()
	{
		for (FIrPrinterJob& Job : *this)
		{
			RefuseUnlessStation(Job.Sudo().Related("printer_id"), Env().Uid());
		}
		Base::Unlink(Sudo()); // the owner, 2026-12-17: nothing of a printed document is kept, its PDF goes with it
		return true;
	}

} // namespace Strata
