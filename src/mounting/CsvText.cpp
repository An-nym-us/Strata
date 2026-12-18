// Reading text that came from outside: the rows of a CSV file, and whether a text is UTF-8 at all (basics/Text.h).
#include "basics/Text.h"

#include <utility>

namespace Strata::Core
{

	namespace
	{

		// Takes a CSV text apart, character by character.
		class FCsvReader
		{
		public:
			using FRows = std::vector<std::vector<std::string>>;

			FCsvReader(std::string_view Text, char Between, bool bKeepEmptyLines)
				: Bytes(Text), Separator(Between), bEmptyLines(bKeepEmptyLines)
			{
			}

			FRows Read(size_t Most)
			{
				size_t Count = 0; // values and lines so far
				for (size_t At = 0; At < Bytes.size() && Count <= Most; ++At)
				{
					const char Character = Bytes[At];
					Count += !bQuoted && (Character == Separator || Character == '\n') ? 1 : 0; // untested: room made ahead, and where to stop in a file far too long
					if (bQuoted)
					{
						TakeQuoted(At);
					}
					else
					{
						Take(Character);
					}
				}
				if (bAny)
				{
					EndRow();
				}
				return std::move(Rows);
			}

		private:
			// The character at `At` in a quoted value, or both of two quotes, which stand for one.
			void TakeQuoted(size_t& At)
			{
				if (Bytes.substr(At).starts_with("\"\""))
				{
					Cell += '"';
					++At;
				}
				else if (Bytes[At] == '"')
				{
					bQuoted = false;
				}
				else
				{
					Cell += Bytes[At];
				}
			}

			void Take(char Character)
			{
				if (Character == '"' && Cell.empty())
				{ // elsewhere it is a character like any other: 5" pipe
					bQuoted = bAny = true;
				}
				else if (Character == Separator)
				{
					Row.push_back(std::exchange(Cell, {}));
					bAny = true;
				}
				else if (Character == '\n')
				{
					EndRow();
				}
				else if (Character != '\r')
				{
					Cell += Character;
					bAny = true;
				}
			}

			void EndRow()
			{
				Row.push_back(std::exchange(Cell, {}));
				if (bAny)
				{
					Rows.push_back(std::move(Row));
				}
				else if (bEmptyLines)
				{
					Rows.emplace_back();
				}
				Row.clear();
				bAny = false;
			}

			const std::string_view Bytes;
			const char Separator;
			const bool bEmptyLines;
			FRows Rows;
			std::vector<std::string> Row;
			std::string Cell;
			bool bQuoted = false; // inside a quoted value
			bool bAny = false;    // the line has something on it
		};

	} // namespace

	std::vector<std::vector<std::string>> ParseCsv(std::string_view Bytes, char Separator, bool bEmptyLines, size_t Most)
	{
		if (Bytes.starts_with("\xEF\xBB\xBF"))
		{
			Bytes.remove_prefix(3);
		}
		return FCsvReader(Bytes, Separator, bEmptyLines).Read(Most);
	}

	bool IsUtf8(std::string_view Text)
	{
		static constexpr uint32_t Least[] = {0, 0, 0x80, 0x800, 0x10000}; // the smallest code each length may hold
		for (size_t At = 0; At < Text.size();)
		{
			const unsigned char Lead = static_cast<unsigned char>(Text[At]);
			const size_t Size = Lead < 0x80 ? 1u : (Lead >> 5) == 0x6 ? 2u
			                                   : (Lead >> 4) == 0xE   ? 3u
			                                   : (Lead >> 3) == 0x1E  ? 4u
			                                                          : 0u;
			if (Size == 0 || At + Size > Text.size())
			{
				return false;
			}
			uint32_t Code = Size == 1 ? Lead : Lead & (0x7Fu >> Size);
			for (size_t Index = 1; Index < Size; ++Index)
			{
				const unsigned char Next = static_cast<unsigned char>(Text[At + Index]);
				if ((Next & 0xC0) != 0x80)
				{
					return false;
				}
				Code = (Code << 6) | (Next & 0x3Fu);
			}
			if (Code < Least[Size] || Code > 0x10FFFF || (Code >= 0xD800 && Code <= 0xDFFF))
			{
				return false;
			}
			At += Size;
		}
		return true;
	}

} // namespace Strata::Core
