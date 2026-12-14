// Tables as files: Excel workbooks and CSV. See Sheets.h.
//
// A workbook is a zip of XML files (ECMA-376). miniz opens the zip and pugixml the XML; both are
// given files from outside, so every size is bounded before it is used.
#include "Core.h"
#include "Sheets.h"

#include <miniz.h>
#include <pugixml.hpp>

#include <charconv>
#include <cmath>
#include <mutex>
#ifdef _WIN32
#	ifndef NOMINMAX
#		define NOMINMAX
#	endif
#	include <windows.h>
#else
#	include <clocale>
#	include <cwchar>
#	include <cwctype>
#	include <iconv.h>
#	include <locale.h>
#endif

namespace Strata::Core::Sheets
{
	using namespace std::string_view_literals;

	namespace
	{
		constexpr size_t MostBytes = size_t(128) * 1024 * 1024; // what the files read from one workbook may unpack to, together; and the texts of its cells
		constexpr size_t MostMarks = 12000000;                  // elements and attributes of one of them: each takes some 60 bytes once read
		constexpr int64_t DayMicros = int64_t(86400) * 1000000;
		const int64_t Epoch = FDateValue::Of(1899, 12, 30).Days; // the day Excel counts from; 1904 is four years and a day later

		// ---- writing ------------------------------------------------------------------------

		// A column's letters: 0 is A, 26 is AA.
		std::string ColumnName(size_t Column)
		{
			std::string Out;
			for (++Column; Column > 0; Column = (Column - 1) / 26)
			{
				Out.insert(Out.begin(), static_cast<char>('A' + (Column - 1) % 26));
			}
			return Out;
		}

		// Text as XML holds it; characters XML has no way to say are left out.
		void PutXml(std::string& Out, std::string_view Text)
		{
			for (const char Character : Text)
			{
				switch (Character)
				{
					case '&':
						Out += "&amp;";
						break;
					case '<':
						Out += "&lt;";
						break;
					case '>':
						Out += "&gt;";
						break;
					case '"':
						Out += "&quot;";
						break;
					case '\r': // a parser would make it a line end of its own
						Out += "&#13;";
						break;
					default:
						if (static_cast<unsigned char>(Character) >= 0x20 || Character == '\t' || Character == '\n')
						{
							Out += Character;
						}
				}
			}
		}

		// A date or a moment as the number Excel keeps: days, and the time as a part of one.
		std::optional<double> SerialOf(const FCell& Cell)
		{
			if (Cell.Kind == FCell::EKind::Date)
			{
				FDateValue Day;
				return FDateValue::Parse(Cell.Text, Day) && Day.Days > Epoch ? std::optional<double>(static_cast<double>(Day.Days - Epoch)) : std::nullopt;
			}
			FDatetimeValue At;
			return FDatetimeValue::Parse(Cell.Text, At) && At.Micros > Epoch * DayMicros ? std::optional<double>(static_cast<double>(At.Micros - Epoch * DayMicros) / static_cast<double>(DayMicros)) : std::nullopt;
		}

		// A sheet's name as Excel allows it: 31 characters, and none of []:*?/\ in it.
		std::string SheetName(const std::string& Title)
		{
			std::string Out;
			size_t Characters = 0;
			for (const char Character : Title)
			{
				const bool bStarts = (static_cast<unsigned char>(Character) & 0xC0) != 0x80;
				if (bStarts && ++Characters > 31)
				{
					break;
				}
				Out += std::string_view("[]:*?/\\'").find(Character) == std::string_view::npos ? Character : ' ';
			}
			return Out.empty() ? "Sheet1" : Out;
		}

		enum EStyle : uint8_t // the places of the formats in styles.xml below
		{
			Plain = 0,
			Head = 1,
			Day = 2,
			Moment = 3
		};
		constexpr const char* Styles = R"(<?xml version="1.0" encoding="UTF-8" standalone="yes"?>
<styleSheet xmlns="http://schemas.openxmlformats.org/spreadsheetml/2006/main"><numFmts count="2"><numFmt numFmtId="164" formatCode="yyyy\-mm\-dd"/><numFmt numFmtId="165" formatCode="yyyy\-mm\-dd\ hh:mm:ss"/></numFmts><fonts count="2"><font><sz val="11"/><name val="Calibri"/></font><font><b/><sz val="11"/><name val="Calibri"/></font></fonts><fills count="2"><fill><patternFill patternType="none"/></fill><fill><patternFill patternType="gray125"/></fill></fills><borders count="1"><border/></borders><cellStyleXfs count="1"><xf/></cellStyleXfs><cellXfs count="4"><xf/><xf fontId="1" applyFont="1"/><xf numFmtId="164" applyNumberFormat="1"/><xf numFmtId="165" applyNumberFormat="1"/></cellXfs></styleSheet>)";
		constexpr const char* Types = R"(<?xml version="1.0" encoding="UTF-8" standalone="yes"?>
<Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types"><Default Extension="rels" ContentType="application/vnd.openxmlformats-package.relationships+xml"/><Default Extension="xml" ContentType="application/xml"/><Override PartName="/xl/workbook.xml" ContentType="application/vnd.openxmlformats-officedocument.spreadsheetml.sheet.main+xml"/><Override PartName="/xl/worksheets/sheet1.xml" ContentType="application/vnd.openxmlformats-officedocument.spreadsheetml.worksheet+xml"/><Override PartName="/xl/styles.xml" ContentType="application/vnd.openxmlformats-officedocument.spreadsheetml.styles+xml"/></Types>)";
		constexpr const char* Relations = R"(<?xml version="1.0" encoding="UTF-8" standalone="yes"?>
<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships"><Relationship Id="rId1" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument" Target="xl/workbook.xml"/></Relationships>)";
		constexpr const char* BookRelations = R"(<?xml version="1.0" encoding="UTF-8" standalone="yes"?>
<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships"><Relationship Id="rId1" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/worksheet" Target="worksheets/sheet1.xml"/><Relationship Id="rId2" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/styles" Target="styles.xml"/></Relationships>)";

		// The sheet's own XML.
		std::string SheetXml(const std::vector<FRow>& Rows, bool bHeader)
		{
			std::string Out = R"(<?xml version="1.0" encoding="UTF-8" standalone="yes"?>
<worksheet xmlns="http://schemas.openxmlformats.org/spreadsheetml/2006/main">)";
			if (bHeader)
			{
				Out += R"(<sheetViews><sheetView workbookViewId="0"><pane ySplit="1" topLeftCell="A2" activePane="bottomLeft" state="frozen"/></sheetView></sheetViews>)";
			}
			if (!Rows.empty() && !Rows.front().empty())
			{ // wide enough for what the first rows hold
				Out += "<cols>";
				for (size_t Column = 0; Column < Rows.front().size(); ++Column)
				{
					size_t Widest = 8;
					for (size_t Row = 0; Row < std::min<size_t>(Rows.size(), 100); ++Row)
					{
						Widest = Column < Rows[Row].size() ? std::max(Widest, Rows[Row][Column].Text.size()) : Widest;
					}
					const std::string Place = std::to_string(Column + 1);
					Out += "<col min=\"" + Place + "\" max=\"" + Place + "\" width=\"" + std::to_string(std::min<size_t>(Widest, 48) + 2) + "\" customWidth=\"1\"/>";
				}
				Out += "</cols>";
			}
			Out += "<sheetData>";
			for (size_t Row = 0; Row < Rows.size(); ++Row)
			{
				Out += "<row r=\"" + std::to_string(Row + 1) + "\">";
				for (size_t Column = 0; Column < Rows[Row].size(); ++Column)
				{
					const FCell& Cell = Rows[Row][Column];
					if (Cell.Text.empty())
					{
						continue;
					}
					Out += "<c r=\"" + ColumnName(Column) + std::to_string(Row + 1) + "\"";
					const std::optional<double> Serial = Cell.Kind == FCell::EKind::Date || Cell.Kind == FCell::EKind::Moment ? SerialOf(Cell) : std::nullopt;
					if (Serial)
					{
						Out += " s=\"" + std::to_string(Cell.Kind == FCell::EKind::Date ? EStyle::Day : EStyle::Moment) + "\"><v>" + NumberText(*Serial) + "</v></c>";
					}
					else if (Cell.Kind == FCell::EKind::Number || Cell.Kind == FCell::EKind::Logical)
					{
						Out += Cell.Kind == FCell::EKind::Logical ? " t=\"b\"><v>" : "><v>";
						PutXml(Out, Cell.Text);
						Out += "</v></c>";
					}
					else
					{
						Out += bHeader && Row == 0 ? " s=\"" + std::to_string(EStyle::Head) + "\"" : std::string();
						Out += " t=\"inlineStr\"><is><t xml:space=\"preserve\">";
						PutXml(Out, Cell.Text.size() > 32767 ? std::string_view("This text is too long for Excel (32,767 characters); export it as CSV") : std::string_view(Cell.Text));
						Out += "</t></is></c>";
					}
				}
				Out += "</row>";
			}
			return Out + "</sheetData></worksheet>";
		}

		// Whether a spreadsheet would run a text as a formula, were it not for the ' before it.
		bool IsFormula(std::string_view Text)
		{
			const size_t First = Text.find_first_not_of('\'');
			return First != std::string_view::npos && std::string_view("=+-@\t\r").find(Text[First]) != std::string_view::npos;
		}

		// ---- reading ------------------------------------------------------------------------

		[[noreturn]] void TooBig()
		{
			throw FError(NSLOCTEXT("Sheets", "TooBig", "This workbook is too large to read in one go; split it into several files."));
		}
		[[noreturn]] void RefuseDamagedFile()
		{
			throw FError(NSLOCTEXT("Sheets", "Damaged", "This workbook is damaged: a part of it cannot be unpacked."));
		}

		// A zip file that is read, closed when it goes. One that is none has nothing in it.
		struct FZip
		{
			mz_zip_archive Zip{};
			size_t Left = MostBytes; // what may still be unpacked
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
			// The same, read as XML. Empty: there is none.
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
				if (bThere && !Document.load_buffer(Text.data(), Text.size(), pugi::parse_default | pugi::parse_ws_pcdata_single))
				{
					RefuseDamagedFile();
				}
				return Document;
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
			const FDatetimeValue At{From * DayMicros + Seconds * 1000000};
			Text = Seconds % 86400 == 0 ? At.Date().ToString() : At.ToString();
			return false;
		}

		FBook ReadWorkbook(FZip& Zip, const std::string& Wanted)
		{
			const pugi::xml_document Links = Zip.Xml("xl/_rels/workbook.xml.rels");
			std::map<std::string, std::string> Paths; // a relation's id, and the file it leads to
			std::string Strings, Formats;
			for (const pugi::xml_node& Link : Links.document_element().children())
			{
				const std::string_view Target = Link.attribute("Target").value(), Type = Link.attribute("Type").value();
				const std::string Path = Target.starts_with("/"sv) ? std::string(Target.substr(1)) : "xl/" + std::string(Target);
				Paths[Link.attribute("Id").value()] = Path;
				Strings = Type.ends_with("/sharedStrings") ? Path : Strings;
				Formats = Type.ends_with("/styles") ? Path : Formats;
			}
			FBook Out;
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
			const int64_t From = b1904 ? Epoch + 1462 : Epoch;
			std::vector<std::string> Shared;
			const pugi::xml_document Texts = Zip.Xml(Strings); // without a name there is no such part, and it is empty
			for (const pugi::xml_node& One : Texts.document_element().children())
			{
				TextIn(One, Shared.emplace_back());
			}
			const std::vector<bool> Moments = MomentFormats(Zip, Formats);
			const pugi::xml_document Sheet = Zip.Xml(Path);
			size_t Cells = 0, Characters = 0;
			for (const pugi::xml_node& Line : Child(Sheet.document_element(), "sheetData").children())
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
					const std::string_view Type = Cell.attribute("t").value();
					std::string Text = Child(Cell, "v").child_value();
					bool bNumber = false;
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
			return Out;
		}

#ifdef _WIN32
		// A text of some code page as Windows' own calls take it, and back as UTF-8.
		std::wstring ToWindowsText(std::string_view Bytes, unsigned CodePage)
		{
			std::wstring Out(Bytes.size(), L'\0'); // never more characters than bytes
			Out.resize(Bytes.empty() ? 0 : static_cast<size_t>(std::max(0, MultiByteToWideChar(CodePage, 0, Bytes.data(), static_cast<int>(Bytes.size()), Out.data(), static_cast<int>(Out.size())))));
			return Out;
		}
		std::string FromWindowsText(const std::wstring& Text)
		{
			std::string Out(Text.size() * 3, '\0');
			Out.resize(Text.empty() ? 0 : static_cast<size_t>(std::max(0, WideCharToMultiByte(CP_UTF8, 0, Text.data(), static_cast<int>(Text.size()), Out.data(), static_cast<int>(Out.size()), nullptr, nullptr))));
			return Out;
		}
#endif

		// Text in UTF-16 or in Windows' western code page, as Excel saves CSV, made UTF-8.
		std::string AsUtf8(std::string_view Bytes)
		{
			const bool bLittle = Bytes.starts_with("\xFF\xFE"sv), bBig = Bytes.starts_with("\xFE\xFF"sv);
			if (IsUtf8(Bytes))
			{
				return std::string(Bytes);
			}
#ifdef _WIN32
			if (!bLittle && !bBig)
			{
				return FromWindowsText(ToWindowsText(Bytes, 1252));
			}
			std::wstring Text;
			for (size_t At = 2; At + 1 < Bytes.size(); At += 2)
			{
				const unsigned First = static_cast<unsigned char>(Bytes[At]), Second = static_cast<unsigned char>(Bytes[At + 1]);
				Text += static_cast<wchar_t>(bLittle ? First | Second << 8 : Second | First << 8);
			}
			return FromWindowsText(Text);
#else
			std::string Out;
			const iconv_t Converter = iconv_open("UTF-8", bLittle || bBig ? "UTF-16" : "WINDOWS-1252");
			if (Converter != reinterpret_cast<iconv_t>(-1))
			{
				std::string From(Bytes);
				Out.resize(From.size() * 3);
				char *In = From.data(), *To = Out.data();
				size_t InLeft = From.size(), ToLeft = Out.size();
				iconv(Converter, &In, &InLeft, &To, &ToLeft);
				iconv_close(Converter);
				Out.resize(Out.size() - ToLeft);
			}
			return Out;
#endif
		}

		// The character that stands between the values: the one there are most of in the first lines,
		// outside quotes. As many commas as another: they belong to numbers like 2,5.
		char SeparatorIn(std::string_view Text)
		{
			std::map<char, size_t> Seen;
			bool bQuoted = false, bStarts = true; // a quote counts where a value starts: see ParseCsv
			size_t Lines = 0;
			for (size_t At = 0; At < Text.size() && Lines < 10; ++At)
			{
				const char Character = Text[At];
				if (Text.substr(At).starts_with("\"\""))
				{
					++At; // two of them are one that belongs to the text, or a text with nothing in it
					continue;
				}
				bQuoted = Character == '"' ? !bQuoted && bStarts : bQuoted;
				bStarts = std::string_view(",;\t|\n").find(Character) != std::string_view::npos;
				if (!bQuoted)
				{
					Lines += Character == '\n' ? 1 : 0;
					Seen[Character] += 1;
				}
			}
			char Best = ',';
			for (const char Character : {';', '\t', '|'})
			{
				Best = Seen[Character] > Seen[Best] || (Best == ',' && Seen[Character] > 0 && Seen[Character] == Seen[Best]) ? Character : Best;
			}
			return Best;
		}

	} // namespace

	std::string NumberText(double Value)
	{
		char Digits[64];
		const double Size = std::fabs(Value);
		const bool bPlain = Size >= 1e-6 && Size < 1e21; // as people write numbers; the others as 1e+30
		const std::to_chars_result End = bPlain ? std::to_chars(Digits, Digits + sizeof Digits, Value, std::chars_format::fixed) : std::to_chars(Digits, Digits + sizeof Digits, Value);
		return std::string(Digits, End.ptr);
	}

	bool SameWord(std::string_view One, std::string_view Other)
	{
#ifdef _WIN32
		const std::wstring First = ToWindowsText(One, CP_UTF8), Second = ToWindowsText(Other, CP_UTF8);
		return CompareStringOrdinal(First.data(), static_cast<int>(First.size()), Second.data(), static_cast<int>(Second.size()), TRUE) == CSTR_EQUAL;
#else
		static const locale_t FromWindowsText = newlocale(LC_CTYPE_MASK, "C.UTF-8", nullptr);
		const auto Small = [](std::string_view Text)
		{
			std::wstring Out;
			std::mbstate_t State{};
			const locale_t Before = uselocale(FromWindowsText);
			for (size_t At = 0; At < Text.size();)
			{
				wchar_t Character = 0;
				const size_t Took = std::mbrtowc(&Character, Text.data() + At, Text.size() - At, &State);
				if (Took == 0 || Took > Text.size())
				{
					break;
				}
				Out += static_cast<wchar_t>(std::towlower(static_cast<std::wint_t>(Character)));
				At += Took;
			}
			uselocale(Before);
			return Out;
		};
		return Small(One) == Small(Other);
#endif
	}

	std::string ToXlsx(const std::string& Title, const std::vector<FRow>& Rows, bool bHeader)
	{
		if (Rows.size() > MostRows)
		{
			throw FError(FLocText::Format(NSLOCTEXT("Sheets", "TooMany", "An Excel sheet holds {0} rows and this would be {1}. Choose fewer records, or CSV."), static_cast<int64_t>(MostRows), static_cast<int64_t>(Rows.size())));
		}
		std::string Book = R"(<?xml version="1.0" encoding="UTF-8" standalone="yes"?>
<workbook xmlns="http://schemas.openxmlformats.org/spreadsheetml/2006/main" xmlns:r="http://schemas.openxmlformats.org/officeDocument/2006/relationships"><sheets><sheet name=")";
		PutXml(Book, SheetName(Title));
		Book += R"(" sheetId="1" r:id="rId1"/></sheets></workbook>)";
		const std::string Sheet = SheetXml(Rows, bHeader);
		mz_zip_archive Zip{};
		void* Data = nullptr;
		size_t Size = 0;
		bool bMade = mz_zip_writer_init_heap(&Zip, 0, 65536) != MZ_FALSE;
		for (const auto& [Name, Text] : std::initializer_list<std::pair<const char*, std::string_view>>{{"[Content_Types].xml", Types}, {"_rels/.rels", Relations}, {"xl/workbook.xml", Book}, {"xl/_rels/workbook.xml.rels", BookRelations}, {"xl/styles.xml", Styles}, {"xl/worksheets/sheet1.xml", Sheet}})
		{
			bMade = bMade && mz_zip_writer_add_mem(&Zip, Name, Text.data(), Text.size(), static_cast<mz_uint>(MZ_BEST_SPEED)) != MZ_FALSE; // untested (without "bMade"): only when memory runs out
		}
		bMade = bMade && mz_zip_writer_finalize_heap_archive(&Zip, &Data, &Size) != MZ_FALSE; // untested (without "bMade"): only when memory runs out
		std::string Out = bMade ? std::string(static_cast<const char*>(Data), Size) : std::string();
		mz_free(Data);           // untested: memory given back
		mz_zip_writer_end(&Zip); // untested: memory given back
		if (!bMade)              // untested: only memory running out leads here
		{
			throw FError("the workbook could not be put together"); // untested: only when memory runs out
		}
		return Out;
	}

	std::string ToCsv(const std::vector<FRow>& Rows)
	{
		std::string Out = "\xEF\xBB\xBF"; // Excel takes a file without it for its own code page
		for (const FRow& Row : Rows)
		{
			for (size_t Column = 0; Column < Row.size(); ++Column)
			{
				const FCell& Cell = Row[Column];
				Out += Column ? "," : "";
				// As Odoo does: a text starting with one of these would be run as a formula by whoever opens the file.
				// One that has a ' there already gets another, so that reading takes off the right one.
				const bool bFormula = Cell.Kind == FCell::EKind::Text && IsFormula(Cell.Text);
				const std::string Text = (bFormula ? "'" : "") + (Cell.Kind == FCell::EKind::Logical ? std::string(Cell.Text == "1" ? "TRUE" : "FALSE") : Cell.Text);
				if (Text.find_first_of(",\"\r\n;") == std::string::npos)
				{
					Out += Text;
					continue;
				}
				Out += '"';
				for (const char Character : Text)
				{
					Out += Character == '"' ? "\"\"" : std::string(1, Character);
				}
				Out += '"';
			}
			Out += "\r\n";
		}
		return Out;
	}

	FBook Read(std::string_view Bytes, const std::string& Sheet, char Separator)
	{
		if (Bytes.starts_with("\xD0\xCF\x11\xE0"sv))
		{
			throw FError(NSLOCTEXT("Sheets", "OldExcel", "This is a workbook of Excel 97-2003, or one with a password. Save it as .xlsx without a password and choose that."));
		}
		static std::mutex OneAtATime; // reading a file takes many times its size in memory
		const std::scoped_lock Lock(OneAtATime);
		if (Bytes.starts_with("PK"sv))
		{
			FZip Zip(Bytes);
			if (mz_zip_reader_locate_file(&Zip.Zip, "xl/workbook.xml", nullptr, 0) < 0)
			{
				throw FError(NSLOCTEXT("Sheets", "NotExcel", "This is not an Excel workbook (.xlsx) and not a CSV file."));
			}
			return ReadWorkbook(Zip, Sheet);
		}
		std::string Text = AsUtf8(Bytes);
		Text.erase(0, Text.starts_with("\xEF\xBB\xBF"sv) ? 3 : 0);
		if (Text.find('\0') != std::string::npos)
		{
			throw FError(NSLOCTEXT("Sheets", "NotExcel", "This is not an Excel workbook (.xlsx) and not a CSV file."));
		}
		FBook Out;
		Out.Separator = Separator ? Separator : SeparatorIn(Text);
		Out.Rows = ParseCsv(Text, Out.Separator, true, MostCells);
		size_t Cells = 0;
		for (std::vector<std::string>& Row : Out.Rows)
		{
			Cells += Row.size() + 1;
			for (std::string& Cell : Row)
			{
				Cell.erase(0, Cell.starts_with('\'') && IsFormula(Cell) ? 1 : 0); // as ToCsv put it there
			}
		}
		if (Out.Rows.size() > MostRows || Cells > MostCells) // untested (> as >=): one row or cell more or less
		{
			throw FError(NSLOCTEXT("Sheets", "TooBigCsv", "This file is too large to read in one go; split it into several files."));
		}
		return Out;
	}

} // namespace Strata::Core::Sheets
