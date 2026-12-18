// Prints records with a layout (Print.h), each as its company wants it and in the language of whoever gets it.
#include "documents/Print.h"

#include "Strata/BaseModels.h"
#include <base/models/ir_wording.h>
#include "documents/CompanyPaper.h"

#include <pugixml.hpp>

#include <map>

#define LOCTEXT_NAMESPACE "Base"

namespace Strata::Documents
{

	namespace
	{

		constexpr uint32_t MostAtOnce = 200; // records in one file
		constexpr double PointsPerMillimetre = 72 / 25.4;

		// A name a file can have on every system.
		std::string FileNameOf(std::string Name)
		{
			for (char& One : Name)
			{
				One = static_cast<unsigned char>(One) < ' ' || std::string_view("\\/:*?\"<>|").find(One) != std::string_view::npos ? '-' : One;
			}
			return Name + ".pdf";
		}

		// The language of whoever gets the document, where the layout says whose it is and that is known.
		FValue LanguageOf(const FRecordset& Record, const pugi::xml_node& Root)
		{
			const std::string Path = Root.attribute("lang").value();
			const std::string_view Said = Path.empty() ? std::string_view() : Base::Worded(Record.Sudo(), Path);
			return Said.empty() ? Record.Env().Context("lang") : FValue(Said);
		}

		std::string LayoutFor(const FRecordset& Records, int64_t Layout)
		{
			const FVals View = Base::GetView(Records, Layout, "document");
			if (View.Get("type").AsStr() != "document")
			{
				throw FError("view " + std::to_string(Layout) + " is a screen, not a document");
			}
			return std::string(View.Get("arch").AsStr());
		}

	} // namespace

	std::vector<FLayout> LayoutsOf(const FRecordset& Model)
	{
		std::vector<FLayout> Out;
		const FRecordset Views = Base::Search(Model.Env().Sudo()["ir.ui.view"], FDomain{{"model", ST_EQ, Model.Model()}, {"type", ST_EQ, "document"}, {"inherit_id", ST_EQ, FValue()}, {"active", ST_EQ, true}}.OrderBy("priority, id")); // not with active_test=false either (S24)
		for (const FRecordset View : Views)
		{
			pugi::xml_document Document;
			const std::string Layout = LayoutFor(Model, View.Id());
			// fuzzed: Layout
			Document.load_buffer(Layout.data(), Layout.size());
			Out.push_back({View.Id(), Document.document_element().attribute("string").value()});
		}
		return Out;
	}

	// review: a document holds only what its user may see, however the layout is written
	FPrinted Print(const FRecordset& Records, int64_t Layout)
	{
		if (Records.IsEmpty() || Records.Num() > MostAtOnce)
		{
			throw FError(FLocText::Format(LOCTEXT("TooManyPrinted", "Choose between 1 and {0} records to print at once."), std::to_string(MostAtOnce)));
		}
		Records.CheckAccess(EPerm::Read);               // untested: the layout is read next, through GetView on these records, which asks the same and says the same
		std::map<st_id, FSender> Senders;               // kept until the end: a logo is put in the file once
		const FRecordset First = CompanyOf(Records[0]); // the paper the file starts with; each record sets its own below
		const auto [Width, Height] = PaperOf(First);
		FPdfPaper Paper(Width * PointsPerMillimetre, Height * PointsPerMillimetre, LookOf(First).Letters);
		pugi::xml_document Asked; // in the language of whoever prints: it says whose language the paper is in
		const std::string Written = LayoutFor(Records, Layout);
		// fuzzed: Layout
		Asked.load_buffer(Written.data(), Written.size());
		std::string Name(Asked.document_element().attribute("string").value());
		Name += " (" + std::to_string(Records.Num()) + ")";
		for (const FRecordset Record : Records)
		{
			const FRecordset Company = CompanyOf(Record);
			const FLook Look = LookOf(Company);
			const auto [RecordWidth, RecordHeight] = PaperOf(Company);
			Paper.Width = RecordWidth * PointsPerMillimetre;
			Paper.Height = RecordHeight * PointsPerMillimetre;
			Paper.SetLetters(Look.Letters);
			const FContextScope Scope = Record.Env().WithContext({{"lang", LanguageOf(Record, Asked.document_element())}});
			const FDocument Document = Fill(Record, LayoutFor(Records, Layout));
			if (!Senders.contains(Company.Id())) // untested (always so): the same company read again is the same, only slower
			{
				Senders.emplace(Company.Id(), SenderOf(Company));
			}
			Draw(Paper, Document, Senders.at(Company.Id()), Look, LOCTEXT("PageOf", "Page {0} / {1}").ToString());
			Name = Records.Num() == 1 ? Document.Title : Name;
		}
		return {FileNameOf(Name), Paper.Finish(Name)};
	}

} // namespace Strata::Documents

#undef LOCTEXT_NAMESPACE
