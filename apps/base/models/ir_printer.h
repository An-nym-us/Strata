// Printing straight on another machine: a printer is a browser left open there, logged in with the machine's own account,
// on the Print Station screen. Whoever may use the printer prints a document on it from the Print menu: the server makes the
// PDF with the sender's rights, as for a download, and keeps it as a job; the station asks for its jobs every few seconds,
// prints each in the browser's silent printing mode (Chrome started with --kiosk-printing), and says so (ir_printer.cpp).
#pragma once

#include <Strata/Model.h>

namespace Strata
{

	// A machine that prints what is sent to it, for the people of one company or those named.
	struct FIrPrinter : TModel<FIrPrinter>
	{
		static constexpr auto _name = "ir.printer";
		static constexpr auto _description = "Printer";
		static constexpr auto _order = "name, id";

		// The most documents a printer keeps waiting: whoever sends more is told to wait, so nobody fills the store through it.
		static constexpr int64_t MostWaiting = 50;

		FChar Name = Char("name").Required();
		FMany2one CompanyId = Many2one("company_id", "res.company").String("Company").Required().Index().OnDelete(Cascade).DefaultFrom("_default_company");
		FMany2one StationUserId = Many2one("station_user_id", "res.users")
		                              .String("Printing account")
		                              .Required()
		                              .OnDelete(Cascade)
		                              .Index()
		                              .Help("The account logged in on the Print Station screen of the machine that prints. Only it receives the documents.");
		FMany2many UserIds = Many2many("user_ids", "res.users")
		                         .Relation("ir_printer_res_users_rel", "printer_id", "user_id")
		                         .String("Who may print on it")
		                         .Help("Nobody named: everyone of its company.");
		FDatetime LastSeen = Datetime("last_seen").String("Last asked for work").Readonly();
		FBoolean Active = Boolean("active").Default(true);

		FRecordRule CompanyRule = Rule("ir_printer_company_rule", FLocText("Base", "RulePrinterCompany", "Printers of the companies the user works in"),
		                               FDomain{{"company_id", ST_IN, UserCompanies}})
		                              .Global();
		FRecordRule UsedRule =
			Rule("ir_printer_used_rule", FLocText("Base", "RulePrinterUsed", "Printers the user may print on, and the one their machine is"),
		         FDomain{{"user_ids", ST_EQ, FValue()}} || FDomain{{"user_ids", ST_EQ, ::Strata::UserId}} || FDomain{{"station_user_id", ST_EQ, ::Strata::UserId}})
				.OnFor({"base.group_user"});
		FRecordRule AllRule = Rule("ir_printer_all_rule", FLocText("Base", "RulePrinterAll", "Every printer"), FDomain()).OnFor({"base.group_system"});

		STRATA_METHOD("_default_company", DefaultCompany)
		FValue DefaultCompany_Implementation()
		{
			const FRecordset Company = Env().Company();
			return Company.IsEmpty() ? FValue() : FValue::Ref(Company.Id());
		}

		// The documents waiting for these printers, oldest first; asked by the station, which is the printers' own account
		// alone. Notes when it asked, which the senders see as the printer being on.
		STRATA_METHOD("take_jobs", TakeJobs)
		FRecordset TakeJobs_Implementation();

		// A document made for the sender, kept as a job of this printer; refused when too many wait.
		STRATA_METHOD("_queue", Queue)
		FRecordset Queue_Implementation(std::string_view Called, std::string_view Bytes);
	};

	// A document waiting for a printer: who sent it (create_uid) and its PDF. Deleted once it is printed.
	struct FIrPrinterJob : TModel<FIrPrinterJob>
	{
		static constexpr auto _name = "ir.printer.job";
		static constexpr auto _description = "Document sent to a printer";
		static constexpr auto _order = "id desc";

		FMany2one PrinterId = Many2one("printer_id", "ir.printer").String("Printer").Required().Index().OnDelete(Cascade).Readonly();
		FChar Name = Char("name").String("Document").Required().Readonly();
		FMany2one Document = File("document_id").String("PDF").Readonly();

		FRecordRule OwnRule = Rule("ir_printer_job_own_rule", FLocText("Base", "RulePrinterJobOwn", "Documents the user sent, and those sent to their machine"),
		                           FDomain{{"create_uid", ST_EQ, ::Strata::UserId}} || FDomain{{"printer_id.station_user_id", ST_EQ, ::Strata::UserId}})
		                          .OnFor({"base.group_user"});
		FRecordRule AllRule = Rule("ir_printer_job_all_rule", FLocText("Base", "RulePrinterJobAll", "Every document sent to a printer"), FDomain()).OnFor({"base.group_system"});

		// Said by the station once the browser printed them: the jobs and their PDFs are deleted.
		STRATA_METHOD("mark_printed", MarkPrinted)
		bool MarkPrinted_Implementation();
	};

	namespace Base
	{
		inline TMethod<FRecordset(std::string_view, std::string_view)> PrinterQueue{"_queue"};
		// Sends a document, made with the rights of whoever `Printer` was found for, to that printer; the job made.
		inline FRecordset SendToPrinter(const FRecordset& Printer, std::string_view Name, std::string_view Bytes)
		{
			return PrinterQueue(Printer, Name, Bytes);
		}
	} // namespace Base

} // namespace Strata
