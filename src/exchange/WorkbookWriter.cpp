// Writing an Excel workbook of one sheet (Sheets.h: ToXlsx): the XML of its parts, and the zip they are in.
#include "exchange/Workbook.h"

#include <miniz.h>

#ifdef _WIN32
#	include <icu.h>
#else
#	include <unicode/ustring.h>
#endif

#include <algorithm>
#include <optional>

namespace Strata::Core::Sheets
{
	namespace
	{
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

		// How many characters Excel counts a text as: UTF-16 code units, where a letter past U+FFFF takes two.
		// Bytes that are no UTF-8 letter count as replacement letters. Never more than the bytes: a text too long for ICU
		// to count is too long for Excel as well.
		size_t ExcelCharacterCount(std::string_view Text)
		{
			if (Text.size() > static_cast<size_t>(INT32_MAX)) // untested (always so): a cell of 2 GB
			{
				return Text.size();
			}
			UErrorCode Trouble = U_ZERO_ERROR;
			int32_t Units = 0;
			u_strFromUTF8WithSub(nullptr, 0, &Units, Text.data(), static_cast<int32_t>(Text.size()), 0xFFFD, nullptr, &Trouble);
			return static_cast<size_t>(Units);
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
			FDatetimeValue At; // of a date alone its midnight, which is a whole number of days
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
						PutXml(Out, Cell.Text.size() > 32767 && ExcelCharacterCount(Cell.Text) > 32767 ? std::string_view("This text is too long for Excel (32,767 characters); export it as CSV") : std::string_view(Cell.Text));
						Out += "</t></is></c>";
					}
				}
				Out += "</row>";
			}
			return Out + "</sheetData></worksheet>";
		}

	} // namespace

	std::string ToXlsx(const std::string& Title, const std::vector<FRow>& Rows, bool bHeader)
	{
		if (Rows.size() > MostRows)
		{
			throw FError(FLocText::Format(NSLOCTEXT("Sheets", "TooMany", "An Excel sheet holds {0} rows and this would be {1}. Choose fewer records, or CSV."), static_cast<int64_t>(MostRows), static_cast<int64_t>(Rows.size())));
		}
		size_t Columns = 0;
		for (const FRow& Row : Rows)
		{
			Columns = std::max(Columns, Row.size());
		}
		if (Columns > MostColumns)
		{
			throw FError(FLocText::Format(NSLOCTEXT("Sheets", "TooManyColumns", "An Excel sheet holds {0} columns and this would be {1}. Choose fewer fields, or CSV."), static_cast<int64_t>(MostColumns), static_cast<int64_t>(Columns)));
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

} // namespace Strata::Core::Sheets
