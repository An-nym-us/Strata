// Tables as files (Sheets.h): which kind a file is, and CSV in whatever letters it was saved. Excel workbooks: see Workbook.h.
#include "exchange/Sheets.h"
#include "basics/Text.h"
#include "exchange/Workbook.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <mutex>
#include <numeric>
#include <vector>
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
		// Whether a spreadsheet would run a text as a formula, were it not for the ' before it.
		bool IsFormula(std::string_view Text)
		{
			const size_t First = Text.find_first_not_of('\'');
			return First != std::string_view::npos && std::string_view("=+-@\t\r").find(Text[First]) != std::string_view::npos;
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

		// The characters that may stand between values, in the order a tie is settled: a comma last.
		constexpr std::array<char, 4> SeparatorChoices{';', '\t', '|', ','};

		// How often each of `SeparatorChoices` stands on each of the first ten lines, outside quotes.
		std::vector<std::array<size_t, 4>> SeparatorCountsIn(std::string_view Text)
		{
			std::vector<std::array<size_t, 4>> Rows;
			std::array<size_t, 4> Current{};
			bool bQuoted = false, bStarts = true, bHasText = false; // a quote counts where a value starts: see ParseCsv
			size_t Lines = 0;
			for (size_t At = 0; At < Text.size() && Lines < 10; ++At)
			{
				const char Character = Text[At];
				if (Character != '\r' && Character != '\n')
				{
					bHasText = true;
				}
				if (Text.substr(At).starts_with("\"\""))
				{
					++At; // two of them are one that belongs to the text, or a text with nothing in it
					continue;
				}
				bQuoted = Character == '"' ? !bQuoted && bStarts : bQuoted;
				bStarts = std::string_view(",;\t|\n").find(Character) != std::string_view::npos;
				if (bQuoted)
				{
					continue;
				}
				if (Character == '\n')
				{
					++Lines;
					if (bHasText)
					{
						Rows.push_back(Current);
					}
					Current = {};
					bHasText = false;
					continue;
				}
				const auto AtChoice = std::find(SeparatorChoices.begin(), SeparatorChoices.end(), Character);
				if (AtChoice != SeparatorChoices.end())
				{
					Current[static_cast<size_t>(AtChoice - SeparatorChoices.begin())] += 1;
				}
			}
			if (bHasText)
			{
				Rows.push_back(Current);
			}
			return Rows;
		}

		// Whether this choice stands the same positive number of times on every one of the lines.
		bool SameOnEveryLine(const std::vector<std::array<size_t, 4>>& Rows, size_t Choice)
		{
			const size_t First = Rows.empty() ? 0 : Rows.front()[Choice];
			return First > 0 && std::all_of(Rows.begin(), Rows.end(), [&](const std::array<size_t, 4>& Row)
			{ return Row[Choice] == First; });
		}

		// The choice there are most of over all lines; as many as a comma: the other wins.
		size_t MostFrequentChoice(const std::vector<std::array<size_t, 4>>& Rows)
		{
			const auto TotalOf = [&](size_t Choice)
			{
				return std::accumulate(Rows.begin(), Rows.end(), size_t(0), [&](size_t Sum, const std::array<size_t, 4>& Row)
				{ return Sum + Row[Choice]; });
			};
			size_t BestChoice = 3, BestCount = TotalOf(3);
			for (size_t Choice = 0; Choice < 3; ++Choice)
			{
				const size_t Count = TotalOf(Choice);
				if (Count > BestCount || (BestChoice == 3 && Count > 0 && Count == BestCount))
				{
					BestCount = Count;
					BestChoice = Choice;
				}
			}
			return BestChoice;
		}

		// The character that stands between the values: the one that stands as often on each of the first
		// lines, outside quotes. A comma that stands as often as a semicolon belongs to numbers like 2,5;
		// only when no separator keeps one count on every line, the one there are most of.
		char SeparatorIn(std::string_view Text)
		{
			const std::vector<std::array<size_t, 4>> Rows = SeparatorCountsIn(Text);
			int BestChoice = -1;
			for (size_t Choice = 0; Choice < 3; ++Choice)
			{
				if (SameOnEveryLine(Rows, Choice) && (BestChoice < 0 || Rows.front()[Choice] > Rows.front()[static_cast<size_t>(BestChoice)]))
				{
					BestChoice = static_cast<int>(Choice);
				}
			}
			if (BestChoice >= 0)
			{
				return SeparatorChoices[static_cast<size_t>(BestChoice)];
			}
			return SameOnEveryLine(Rows, 3) ? ',' : SeparatorChoices[MostFrequentChoice(Rows)];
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

	void RefuseUnknownFile()
	{
		throw FError(NSLOCTEXT("Sheets", "NotExcel", "This is not an Excel workbook (.xlsx) and not a CSV file."));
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
			return ReadWorkbook(Bytes, Sheet);
		}
		std::string Text = AsUtf8(Bytes);
		Text.erase(0, Text.starts_with("\xEF\xBB\xBF"sv) ? 3 : 0);
		if (Text.find('\0') != std::string::npos)
		{
			RefuseUnknownFile();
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
