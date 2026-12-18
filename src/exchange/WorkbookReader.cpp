// Reading a sheet of an Excel workbook (Workbook.h). The file is given from outside, so every size is bounded before it is used.
#include "exchange/Workbook.h"

#include <miniz.h>
#include <pugixml.hpp>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <map>
#include <optional>

namespace Strata::Core::Sheets
{
	using namespace std::string_view_literals;

	namespace
	{
		constexpr size_t MostBytes = size_t(128) * 1024 * 1024; // what the files read from one workbook may unpack to, together; and the texts of its cells
		constexpr size_t MostMarks = 12000000;                  // elements and attributes of one of them: each takes some 60 bytes once read

		[[noreturn]] void TooBig()
		{
			throw FError(NSLOCTEXT("Sheets", "TooBig", "This workbook is too large to read in one go; split it into several files."));
		}
		[[noreturn]] void RefuseDamagedFile()
		{
			throw FError(NSLOCTEXT("Sheets", "Damaged", "This workbook is damaged: a part of it cannot be unpacked."));
		}

		// A zip file that is read, closed when it goes. One that is none has nothing in it.
		class FZip
		{
		public:
			explicit FZip(std::string_view Bytes)
			{
				mz_zip_reader_init_mem(&Zip, Bytes.data(), Bytes.size(), 0);
			}
			~FZip()
			{
				mz_zip_reader_end(&Zip); // untested: memory given back
			}
			FZip(const FZip&) = delete;
			FZip& operator=(const FZip&) = delete;

			bool Has(const char* Name)
			{
				return mz_zip_reader_locate_file(&Zip, Name, nullptr, 0) >= 0;
			}
			// One file in it, read as XML. Empty: there is none of that name.
			pugi::xml_document Xml(const std::string& Name)
			{
				std::string Text;
				pugi::xml_document Document;
				const bool bThere = Part(Name, Text);
				if (std::count_if(Text.begin(), Text.end(), [](char Character)
				{ return Character == '<' || Character == '='; }) > static_cast<ptrdiff_t>(MostMarks)) // untested (> as >=): one mark more or less of a million
				{
					TooBig();
				}
				// fuzzed: Sheet
				if (bThere && !Document.load_buffer(Text.data(), Text.size(), pugi::parse_default | pugi::parse_ws_pcdata_single))
				{
					RefuseDamagedFile();
				}
				return Document;
			}

		private:
			mz_zip_archive Zip{};
			size_t Left = MostBytes; // what may still be unpacked

			// One file in it. False: there is none of that name.
			bool Part(const std::string& Name, std::string& Out)
			{
				const int Index = mz_zip_reader_locate_file(&Zip, Name.c_str(), nullptr, 0);
				mz_zip_archive_file_stat Stat{};
				if (Index < 0 || !mz_zip_reader_file_stat(&Zip, static_cast<mz_uint>(Index), &Stat)) // untested (without "Index < 0"): there is nothing to tell of a part without a place
				{
					return false;
				}
				if (Stat.m_uncomp_size > Left) // untested (> as >=): one byte more or less
				{                              // what a small file says it unpacks to is not believed past this
					TooBig();
				}
				Left -= static_cast<size_t>(Stat.m_uncomp_size);
				Out.resize(static_cast<size_t>(Stat.m_uncomp_size));
				if (!mz_zip_reader_extract_to_mem(&Zip, static_cast<mz_uint>(Index), Out.data(), Out.size(), 0))
				{
					RefuseDamagedFile();
				}
				return true;
			}
		};

		// An element's name without the prefix some programs write before it ("x:row").
		std::string_view Plainly(const pugi::xml_node& Node)
		{
			const std::string_view Name = Node.name();
			const size_t Colon = Name.find(':');
			return Colon == std::string_view::npos ? Name : Name.substr(Colon + 1);
		}
		pugi::xml_node Child(const pugi::xml_node& Node, std::string_view Name)
		{
			for (const pugi::xml_node& One : Node.children())
			{
				if (Plainly(One) == Name)
				{
					return One;
				}
			}
			return pugi::xml_node();
		}
		// The text of a cell, whole or in parts that look different (r), in order; what is only said about
		// its pronunciation (rPh) is not part of it. One step deep, as the format has it: what nests deeper
		// in a file somebody made is not followed.
		void TextIn(const pugi::xml_node& Node, std::string& Out)
		{
			for (const pugi::xml_node& One : Node.children())
			{
				Out += Plainly(One) == "t" ? One.child_value() : Plainly(One) == "r" ? Child(One, "t").child_value()
				                                                                     : "";
			}
		}

		// Whether a number format shows a date or a time: it names a part of one outside quotes,
		// brackets and escapes.
		bool IsMomentFormat(std::string_view Code)
		{
			char Closes = 0;
			for (size_t At = 0; At < Code.size(); ++At)
			{
				const char Character = Code[At];
				if (Closes)
				{
					Closes = Character == Closes ? char(0) : Closes;
				}
				else if (Character == '"' || Character == '[')
				{
					Closes = Character == '[' ? ']' : '"';
				}
				else if (Character == '\\' || Character == '_' || Character == '*')
				{
					++At; // the next one is shown as it is
				}
				else if (std::string_view("dmyhsDMYHS").find(Character) != std::string_view::npos)
				{
					return true;
				}
			}
			return false;
		}

		// Which of a workbook's cell formats show a date, by place.
		std::vector<bool> MomentFormats(FZip& Zip, const std::string& Path)
		{
			std::vector<bool> Out;
			const pugi::xml_document Document = Zip.Xml(Path);
			const pugi::xml_node Sheet = Document.document_element();
			std::map<int, bool> Own;
			for (const pugi::xml_node& Format : Child(Sheet, "numFmts").children())
			{
				Own[Format.attribute("numFmtId").as_int()] = IsMomentFormat(Format.attribute("formatCode").value());
			}
			for (const pugi::xml_node& Format : Child(Sheet, "cellXfs").children())
			{
				const int Id = Format.attribute("numFmtId").as_int();
				const auto Found = Own.find(Id);
				// The numbers below 164 are Excel's own; these are its dates and times (ECMA-376, 18.8.30).
				Out.push_back(Found != Own.end() ? Found->second : (Id >= 14 && Id <= 22) || (Id >= 27 && Id <= 36) || (Id >= 45 && Id <= 47) || (Id >= 50 && Id <= 58));
			}
			return Out;
		}

		// "BC12" as a place: column and row, both from 0. Nothing for what is no such name.
		std::optional<std::pair<size_t, size_t>> PlaceOf(std::string_view Name)
		{
			size_t Column = 0, Row = 0, At = 0;
			for (; At < Name.size() && Name[At] >= 'A' && Name[At] <= 'Z' && At < 4; ++At)
			{
				Column = Column * 26 + static_cast<size_t>(Name[At] - 'A') + 1;
			}
			const auto [End, ErrorText] = std::from_chars(Name.data() + At, Name.data() + Name.size(), Row);
			if (Column == 0 || Column > MostColumns || ErrorText != std::errc() || End != Name.data() + Name.size() || Row == 0 || Row > MostRows) // untested (without "ErrorText != std::errc()"): a number too large is left 0, which is refused beside it
			{
				return std::nullopt;
			}
			return std::pair(Column - 1, Row - 1);
		}

		// Makes a number from a cell the text it is read as: whole as it is, a date when its format says so.
		// True: it stayed a number.
		bool NumberIn(std::string& Text, bool bMoment, int64_t From)
		{
			double Value = 0;
			const auto [End, ErrorText] = std::from_chars(Text.data(), Text.data() + Text.size(), Value);
			if (ErrorText != std::errc() || End != Text.data() + Text.size() || !std::isfinite(Value))
			{
				return false;
			}
			if (!bMoment || Value < 0 || Value >= 2958466) // the last day Excel knows, 9999-12-31, is the one before
			{
				Text = NumberText(Value);
				return true;
			}
			const int64_t Seconds = std::llround(Value * 86400);
			// Excel counts 1900-01-01 as 1, but also counts a 1900-02-29 that never was as 60: serials 1 to 59 are
			// a day later than the epoch of 1899-12-30 gives. Serial 60, and the rest of its day, is read as
			// 1900-02-28, the day before the one it names. A serial below 1 is only a time of day. The 1904 system
			// has no such day.
			const bool bShiftedByLeapDay = From == Epoch && Seconds >= 86400 && Seconds < int64_t(60) * 86400;
			const FDatetimeValue At{(From + (bShiftedByLeapDay ? 1 : 0)) * DayMicros + Seconds * 1000000};
			Text = Seconds % 86400 == 0 ? At.Date().ToString() : At.ToString();
			return false;
		}

		// Reads one sheet of a workbook: which files it is made of, what its cells refer to, and then the cells.
		class FWorkbookReader
		{
		public:
			explicit FWorkbookReader(std::string_view Bytes)
				: Zip(Bytes)
			{
			}

			FBook Read(const std::string& Wanted)
			{
				if (!Zip.Has("xl/workbook.xml"))
				{
					RefuseUnknownFile();
				}
				ReadRelations();
				const std::string Path = FindSheet(Wanted);
				ReadSharedTexts();
				Moments = MomentFormats(Zip, Formats);
				const pugi::xml_document Sheet = Zip.Xml(Path);
				for (const pugi::xml_node& Line : Child(Sheet.document_element(), "sheetData").children())
				{
					ReadRow(Line);
				}
				return std::move(Out);
			}

		private:
			FZip Zip;
			FBook Out;
			std::map<std::string, std::string> Paths; // a relation's id, and the file it leads to
			std::string Strings, Formats;             // the files that hold the shared texts and the formats
			std::vector<std::string> Shared;          // the texts that cells name by their number
			std::vector<bool> Moments;                // which formats show a date
			int64_t From = Epoch;                     // the day this workbook counts from
			size_t Cells = 0, Characters = 0;         // in all rows so far

			void ReadRelations()
			{
				const pugi::xml_document Links = Zip.Xml("xl/_rels/workbook.xml.rels");
				for (const pugi::xml_node& Link : Links.document_element().children())
				{
					const std::string_view Target = Link.attribute("Target").value(), Type = Link.attribute("Type").value();
					const std::string Path = Target.starts_with("/"sv) ? std::string(Target.substr(1)) : "xl/" + std::string(Target);
					Paths[Link.attribute("Id").value()] = Path;
					Strings = Type.ends_with("/sharedStrings") ? Path : Strings;
					Formats = Type.ends_with("/styles") ? Path : Formats;
				}
			}

			// Notes the names of all sheets and gives the file of the one that is wanted.
			std::string FindSheet(const std::string& Wanted)
			{
				const pugi::xml_document Book = Zip.Xml("xl/workbook.xml");
				const pugi::xml_node Root = Book.document_element();
				std::string Path;
				for (const pugi::xml_node& Sheet : Child(Root, "sheets").children())
				{
					std::string Relation;
					for (const pugi::xml_attribute& Attribute : Sheet.attributes())
					{ // r:id, whatever the prefix is
						Relation = std::string_view(Attribute.name()).ends_with(":id") ? Attribute.value() : Relation;
					}
					Out.Names.push_back(Sheet.attribute("name").value());
					if (Path.empty() && (Wanted.empty() || Wanted == Out.Names.back()))
					{
						Path = Paths[Relation];
						Out.Name = Out.Names.back();
					}
				}
				if (Path.empty())
				{
					throw FError(FLocText::Format(NSLOCTEXT("Sheets", "NoSheet", "There is no sheet '{0}' in this workbook."), Wanted));
				}
				const bool b1904 = Child(Root, "workbookPr").attribute("date1904").as_bool();
				From = b1904 ? Epoch + 1462 : Epoch;
				return Path;
			}

			void ReadSharedTexts()
			{
				const pugi::xml_document Texts = Zip.Xml(Strings); // without a name there is no such part, and it is empty
				for (const pugi::xml_node& One : Texts.document_element().children())
				{
					TextIn(One, Shared.emplace_back());
				}
			}

			// What a cell says. `bNumber` is set when it is a number and stays one.
			std::string TextOfCell(const pugi::xml_node& Cell, bool& bNumber) const
			{
				const std::string_view Type = Cell.attribute("t").value();
				std::string Text = Child(Cell, "v").child_value();
				if (Type == "s")
				{
					size_t At = Shared.size();
					std::from_chars(Text.data(), Text.data() + Text.size(), At);
					Text = At < Shared.size() ? Shared[At] : std::string();
				}
				else if (Type == "inlineStr")
				{
					Text.clear();
					TextIn(Child(Cell, "is"), Text);
				}
				else if (Type == "b")
				{
					Text = Text == "1" ? "TRUE" : "FALSE";
				}
				else if (Type.empty() || Type == "n")
				{
					const size_t Style = Cell.attribute("s").as_uint();
					bNumber = NumberIn(Text, Style < Moments.size() && Moments[Style], From);
				}
				return Text;
			}

			void ReadRow(const pugi::xml_node& Line)
			{
				const size_t Said = Line.attribute("r").as_ullong();
				const size_t Row = Said > 0 ? Said - 1 : Out.Rows.size(); // a row without a number follows the one before
				if (Row >= MostRows || Row < Out.Rows.size())
				{
					RefuseDamagedFile();
				}
				std::vector<std::string> Values;
				std::vector<bool> Numbers;
				for (const pugi::xml_node& Cell : Line.children())
				{
					const std::optional<std::pair<size_t, size_t>> Place = PlaceOf(Cell.attribute("r").value());
					const size_t Column = Place ? Place->first : Values.size();
					bool bNumber = false;
					std::string Text = TextOfCell(Cell, bNumber);
					if (Text.empty())
					{
						continue; // a cell with a colour and nothing in it
					}
					Cells += Column + 1 > Values.size() ? Column + 1 - Values.size() : 0;
					Characters += Text.size();                                                // many cells may name one long text
					if (Column >= MostColumns || Cells > MostCells || Characters > MostBytes) // untested (> as >=): one cell or byte more or less
					{
						TooBig();
					}
					Values.resize(std::max(Values.size(), Column + 1));
					Numbers.resize(Values.size());
					Values[Column] = std::move(Text);
					Numbers[Column] = bNumber;
				}
				if (!Values.empty())
				{
					Out.Rows.resize(Row); // rows with nothing in them are not in the file; they count, so that a line has the number Excel shows
					Out.Rows.push_back(std::move(Values));
					Out.Numbers.resize(Row);
					Out.Numbers.push_back(std::move(Numbers));
				}
			}
		};

	} // namespace

	FBook ReadWorkbook(std::string_view Bytes, const std::string& Wanted)
	{
		return FWorkbookReader(Bytes).Read(Wanted);
	}

} // namespace Strata::Core::Sheets
