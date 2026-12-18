// Printing straight on another machine (apps/base/models/ir_printer.h): who may send to a printer, what the document is made
// of, and that only the printer's own account receives it.
#include "worlds/LoginWorld.h"

#include <set>

using namespace Strata;

namespace
{
	struct FPrinters
	{
		st_id Desk = 0, Closed = 0, Elsewhere = 0, Admins = 0; // anyone's, the administrator's only, another company's, another machine's
		st_id Document = 0;                                    // the order's printed document

		explicit FPrinters(const Server::FHeaders& Sal)
		{
			AsSystem([&](FEnv& Env)
			{
				const st_id Eva = Base::Search(Env["res.users"], FDomain{{"login", ST_EQ, "eva"}}).Id();
				const st_id Admin = Env.Ref("base.user_admin").Id();
				const st_id Company = Env.Ref("base.main_company").Id();
				const st_id Other = Base::Create(Env["res.company"], Env.Vals({{"name", "Elsewhere"}, {"currency_id", FValue::Ref(Env.Ref("base.USD").Id())}})).Id();
				const auto Printer = [&](const char* Name, st_id Station, st_id Of, const std::vector<st_id>& Users)
				{
					return Base::Create(Env["ir.printer"], Env.Vals({{"name", Name}, {"station_user_id", FValue::Ref(Station)}, {"company_id", FValue::Ref(Of)}, {"user_ids", FValue::Ids(Users)}})).Id();
				};
				Desk = Printer("Front desk", Eva, Company, {});
				Closed = Printer("Boss only", Eva, Company, {Admin});
				Elsewhere = Printer("Far away", Eva, Other, {});
				Admins = Printer("Admin's", Admin, Company, {});
				Env.Commit();
			});
			const FRemote Views = On(Sal, "sale.order", "get_views", {{"views", {{false, "form"}}}});
			Document = Views.Body["documents"][0].value("id", st_id(0));
		}
	};

	FRemote Send(const Server::FHeaders& Who, st_id Order, st_id Document, st_id Printer)
	{
		return On(Who, "sale.order", "print", {{"ids", {Order}}, {"document", Document}, {"printer", Printer}});
	}

	FRemote Call(const Server::FHeaders& Who, const char* Model, const char* Method, const FJsonDoc& Ids)
	{
		return On(Who, Model, std::string("call/") + Method, {{"ids", Ids}, {"args", FJsonDoc::array()}});
	}

	std::set<std::string> PrinterNames(const Server::FHeaders& Who)
	{
		std::set<std::string> Names;
		const FRemote Views = On(Who, "sale.order", "get_views", {{"views", {{false, "form"}}}});
		for (const FJsonDoc& One : Views.Body["printers"])
		{
			Names.insert(One.value("name", "") + (One.value("on", false) ? " (on)" : ""));
		}
		return Names;
	}
} // namespace

static void PrinterTests()
{
	Run("printers: a document is made with the sender's rights, and only the printer's machine receives it", []
	{
		FLoginWorld World;
		const FKeptFiles Files;
		const Server::FHeaders Sal = LogIn("sal", SalPw), Eva = LogIn("eva", EvaPw), Nia = LogIn("nia", NiaPw), Admin = LogIn("admin", AdminPw);
		const FPrinters Printers(Sal);
		CHECK(Printers.Document != 0);
		// Offered: the printers of one's company one may use; not the administrator's only, not another company's.
		CHECK(PrinterNames(Sal) == (std::set<std::string>{"Admin's", "Front desk"}));
		CHECK(PrinterNames(Admin) == (std::set<std::string>{"Admin's", "Boss only", "Front desk"}));

		const FRemote Sent = Send(Sal, World.Own, Printers.Document, Printers.Desk);
		CHECK_EQ(Sent.Status, 200);
		CHECK_EQ(Sent.Error(), "");
		CHECK_EQ(Sent.Body.value("printer", ""), "Front desk");
		const st_id Job = Sent.Body.value("job", st_id(0));
		CHECK(Job != 0);
		// Printers one may not use, or does not find, all answer as one that is not there; nothing is made.
		const FRemote Missing = Send(Sal, World.Own, Printers.Document, 99999);
		CHECK_EQ(Missing.Status, 404);
		for (const st_id Printer : {Printers.Closed, Printers.Elsewhere})
		{
			const FRemote Got = Send(Sal, World.Own, Printers.Document, Printer);
			CHECK_EQ(Got.Status, 404);
			CHECK_EQ(Got.Error(), Missing.Error().substr(0, Missing.Error().find("99999")) + std::to_string(Printer));
		}
		CHECK(Send(Sal, World.Other, Printers.Document, Printers.Desk).Status >= 400); // an order Sal may not see
		CHECK(Send(Nia, World.Own, Printers.Document, Printers.Desk).Status >= 400);
		CHECK_EQ(Send(Sal, World.Own, Printers.Document, 0).Status, 400);
		CHECK(On(Sal, "sale.order", "print", {{"ids", {World.Own}}, {"document", Printers.Document}, {"printer", "Front desk"}}).Error().find("is the id of one of the") != std::string::npos);
		CHECK_EQ(On(Admin, "ir.printer.job", "search", {{"domain", FJsonDoc::array()}}).Body["ids"], FJsonDoc::array({Job}));

		// Only the printer's own account takes the documents and says they are printed; not the sender, not the administrator.
		CHECK(Call(Sal, "ir.printer", "take_jobs", {Printers.Desk}).Status >= 400);
		CHECK(Call(Admin, "ir.printer", "take_jobs", {Printers.Desk}).Status >= 400);
		CHECK(Call(Eva, "ir.printer", "take_jobs", {Printers.Desk, Printers.Admins}).Status >= 400);
		const FRemote Taken = Call(Eva, "ir.printer", "take_jobs", {Printers.Desk});
		CHECK_EQ(Taken.Status, 200);
		CHECK_EQ(Taken.Body["result"], FJsonDoc::array({Job}));
		CHECK(PrinterNames(Sal).count("Front desk (on)"));
		// Its PDF reaches the machine, and the sender; nobody else.
		const FRemote Read = On(Eva, "ir.printer.job", "read", {{"ids", {Job}}, {"fields", {"name", "document_id"}}});
		CHECK_EQ(Read.Status, 200);
		const st_id File = Read.Body["records"][0]["document_id"].value("id", st_id(0));
		CHECK(File != 0);
		CHECK_EQ(AskAs(Eva, "GET", "/api/files/" + std::to_string(File) + "/content").Status, 200);
		CHECK_EQ(AskAs(Sal, "GET", "/api/files/" + std::to_string(File) + "/content").Status, 200);
		CHECK(AskAs(Nia, "GET", "/api/files/" + std::to_string(File) + "/content").Status >= 400);
		// Nobody makes or changes a job but the server.
		CHECK(On(Sal, "ir.printer.job", "create", {{"values", {{"printer_id", Printers.Desk}, {"name", "x"}}}}).Status >= 400);
		CHECK(On(Eva, "ir.printer.job", "write", {{"ids", {Job}}, {"values", {{"name", "y"}}}}).Status >= 400);
		CHECK(On(Eva, "ir.printer.job", "unlink", {{"ids", {Job}}}).Status >= 400);
		CHECK(On(Sal, "ir.printer", "write", {{"ids", {Printers.Desk}}, {"values", {{"station_user_id", World.Sal}}}}).Status >= 400);

		CHECK(Call(Sal, "ir.printer.job", "mark_printed", {Job}).Status >= 400);
		CHECK_EQ(Call(Eva, "ir.printer.job", "mark_printed", {Job}).Body["result"], FJsonDoc(true));
		AsSystem([&](FEnv& Env)
		{
			CHECK(Base::Search(Env["ir.printer.job"], FDomain{{"id", ST_EQ, FValue::Ref(Job)}}).IsEmpty()); // nothing of it is kept
			CHECK(Base::Search(Env["ir.attachment"], FDomain{{"id", ST_EQ, FValue::Ref(File)}}).IsEmpty()); // the PDF is gone
		});
		CHECK_EQ(Call(Eva, "ir.printer", "take_jobs", {Printers.Desk}).Body["result"], FJsonDoc::array());
	});

	Run("printers: no more than fifty documents wait for one printer", []
	{
		FLoginWorld World;
		const FKeptFiles Files;
		const Server::FHeaders Sal = LogIn("sal", SalPw), Eva = LogIn("eva", EvaPw);
		const FPrinters Printers(Sal);
		AsSystem([&](FEnv& Env)
		{
			for (int Index = 0; Index < 49; ++Index)
			{
				Base::Create(Env["ir.printer.job"], Env.Vals({{"printer_id", FValue::Ref(Printers.Desk)}, {"name", "waiting"}}));
			}
			Env.Commit();
		});
		const FRemote Last = Send(Sal, World.Own, Printers.Document, Printers.Desk);
		CHECK_EQ(Last.Status, 200);
		const FRemote Full = Send(Sal, World.Own, Printers.Document, Printers.Desk);
		CHECK(Full.Status >= 400);
		CHECK(Full.Error().find("50 documents waiting") != std::string::npos);
		CHECK_EQ(Call(Eva, "ir.printer.job", "mark_printed", {Last.Body.value("job", st_id(0))}).Status, 200);
		CHECK_EQ(Send(Sal, World.Own, Printers.Document, Printers.Desk).Status, 200);
	});
}

static const FArea GArea("printers", {}, []
{
	PrinterTests();
});
