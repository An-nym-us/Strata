// What printed documents are drawn on and with (src/documents): where words break, each look of a document as the list of
// what is drawn, the PDF file itself, and the pictures that go into it.
#include "Harness.h"

#include <documents/Document.h>

#include <miniz.h>

#include <cmath>
#include <cstdio>

using namespace Strata::Documents;

namespace
{

	// Paper that writes down what is asked of it, a line each. Every letter is half as wide as it is high.
	struct FNotedPaper final : IPaper
	{
		std::string Notes;
		size_t Count = 0, Here = 0;

		FNotedPaper(double InWidth, double InHeight)
		{
			Width = InWidth;
			Height = InHeight;
		}
		void SetLetters(ELetters) override
		{
		}
		void AddPage() override
		{
			Here = Count++;
		}
		size_t Pages() const override
		{
			return Count;
		}
		void GoToPage(size_t Page) override
		{
			Here = Page;
		}
		double WidthOf(std::string_view Text, const FTextStyle& Style) override
		{
			return Style.Size / 2 * static_cast<double>(std::count_if(Text.begin(), Text.end(), [](char One)
			{ return (static_cast<unsigned char>(One) & 0xC0) != 0x80; }));
		}
		void Write(std::string_view Text, double X, double Y, const FTextStyle& Style) override
		{
			Note("write", {X, Y, Style.Size}, Style.Color, (Style.bBold ? "bold \"" : "\"") + std::string(Text) + "\"");
		}
		void FillBox(double X, double Y, double BoxWidth, double BoxHeight, const FColor& Color) override
		{
			Note("fill", {X, Y, BoxWidth, BoxHeight}, Color, "");
		}
		void DrawLine(double X, double Y, double ToX, double ToY, double Thick, const FColor& Color) override
		{
			Note("line", {X, Y, ToX, ToY, Thick}, Color, "");
		}
		void DrawPicture(const FPicture&, double X, double Y, double BoxWidth, double BoxHeight) override
		{
			Note("picture", {X, Y, BoxWidth, BoxHeight}, {}, "");
		}

	private:
		void Note(const char* What, std::initializer_list<double> Numbers, const FColor& Color, const std::string& Words)
		{
			Notes += "page " + std::to_string(Here + 1) + " " + What;
			char Room[40];
			for (const double Number : Numbers)
			{
				std::snprintf(Room, sizeof Room, " %.1f", Number);
				Notes += Room;
			}
			std::snprintf(Room, sizeof Room, " #%02x%02x%02x ", static_cast<unsigned>(std::lround(Color.Red * 255)), static_cast<unsigned>(std::lround(Color.Green * 255)), static_cast<unsigned>(std::lround(Color.Blue * 255)));
			Notes += Room + Words + "\n";
		}
	};

	FDocument Quotation(size_t Rows)
	{
		FDocument Out;
		Out.Title = "Quotation S1";
		Out.Addressee = {"Bob Builder", "8 Long Street", "Paris"};
		FPart Facts{FPart::EKind::Facts, {}, {}, {{"Date", "1 May"}, {"Until", "2 May"}, {"By", "Ada"}, {"Way", "a ship that goes around the cape and comes back"}, {"Fifth", "below"}}, {}, {}};
		FPart Table{FPart::EKind::Table, {}, {}, {}, {{"What", false}, {"Price", true}}, {}};
		for (size_t Row = 0; Row < Rows; ++Row)
		{
			Table.Rows.push_back({"Row " + std::to_string(Row), std::to_string(Row * 1000) + ".00"});
		}
		Out.Parts = {Facts, Table, {FPart::EKind::Totals, {}, {}, {{"Extra", "5.00"}, {"Total", "105.00"}}, {}, {}}, {FPart::EKind::Words, "Terms", "Half now,\nhalf later.", {}, {}, {}}, {FPart::EKind::Words, "", "Thank you.", {}, {}, {}}};
		return Out;
	}

	FSender Sender()
	{
		return {"Northwind", "Boats since 1904", {"12 Harbour Road", "Portland, OR 97201"}, "Bank of Portland\nAccount 12\nnever seen", std::nullopt};
	}

	std::string Drawn(const FDocument& Document, const FSender& From, const FLook& Look, double Width = 400, double Height = 420)
	{
		FNotedPaper Paper(Width, Height);
		Draw(Paper, Document, From, Look, "Page {0} / {1}");
		return Paper.Notes;
	}

	size_t CountOf(const std::string& Text, const std::string& Part)
	{
		size_t Out = 0;
		for (size_t At = Text.find(Part); At != std::string::npos; At = Text.find(Part, At + Part.size()))
		{
			++Out;
		}
		return Out;
	}

	// ---- files of pictures, written by hand ----

	std::string Number(uint32_t Value, int Bytes)
	{
		std::string Out;
		for (int Byte = Bytes - 1; Byte >= 0; --Byte)
		{
			Out += static_cast<char>(Value >> (8 * Byte));
		}
		return Out;
	}

	std::string Chunk(const std::string& Name, const std::string& Held)
	{
		return Number(static_cast<uint32_t>(Held.size()), 4) + Name + Held + "sum.";
	}

	struct FPngParts
	{
		uint32_t Width = 1, Height = 1, Bits = 8, Kind = 0;
		std::string Rows, Palette, Cover; // the rows with the byte in front of each that says how it was foretold
		char Interlaced = 0;
	};

	std::string Png(const FPngParts& Of)
	{
		size_t Size = 0;
		void* const Packed = tdefl_compress_mem_to_heap(Of.Rows.data(), Of.Rows.size(), &Size, TDEFL_WRITE_ZLIB_HEADER | 128);
		const std::string Held(static_cast<const char*>(Packed), Size);
		mz_free(Packed);
		return "\x89PNG\r\n\x1a\n" + Chunk("IHDR", Number(Of.Width, 4) + Number(Of.Height, 4) + Number(Of.Bits, 1) + Number(Of.Kind, 1) + std::string(2, '\0') + Of.Interlaced) +
		       (Of.Palette.empty() ? "" : Chunk("PLTE", Of.Palette)) + (Of.Cover.empty() ? "" : Chunk("tRNS", Of.Cover)) + Chunk("IDAT", Held.substr(0, 5)) + Chunk("IDAT", Held.substr(5)) + Chunk("IEND", "");
	}

	// Bytes as numbers between spaces; "broken" for what could not be read.
	std::string Numbers(const std::string& Bytes)
	{
		std::string Out;
		for (const char One : Bytes)
		{
			Out += (Out.empty() ? "" : " ") + std::to_string(static_cast<unsigned char>(One));
		}
		return Out;
	}
	std::string ColorsOf(const FPngParts& Of)
	{
		const std::optional<FPicture> Read = ReadPicture(Png(Of));
		return Read ? Numbers(Read->Colors) + (Read->Cover.empty() ? "" : " | " + Numbers(Read->Cover)) : "broken";
	}
	std::string Bytes(std::initializer_list<int> Values)
	{
		std::string Out;
		for (const int Value : Values)
		{
			Out += static_cast<char>(Value);
		}
		return Out;
	}

	std::string Jpeg(uint32_t Mark, uint32_t Height, uint32_t Width, uint32_t Values, uint32_t Bits = 8)
	{
		std::string Parts;
		for (uint32_t Value = 0; Value < Values; ++Value)
		{
			Parts += Number(Value + 1, 1) + "\x11" + std::string(1, '\0');
		}
		return "\xFF\xD8" + Number(0xFFE0, 2) + Number(16, 2) + std::string("JFIF\0\1\1\0\0\1\0\1\0\0", 14) + Number(Mark, 2) + Number(8 + 3 * Values, 2) + Number(Bits, 1) + Number(Height, 2) + Number(Width, 2) + Number(Values, 1) + Parts + "\xFF\xD9";
	}

	void PictureTests()
	{
		Run("pictures: each way a PNG foretells a row", []
		{
			const std::string Said = ColorsOf({2, 4, 8, 2, Bytes({0, 10, 20, 30, 40, 50, 60, 1, 1, 2, 3, 4, 5, 6, 2, 10, 10, 10, 10, 10, 10, 3, 1, 1, 1, 1, 1, 1}), {}, {}});
			CHECK_EQ(Said, std::string("10 20 30 40 50 60 1 2 3 5 7 9 11 12 13 15 17 19 6 7 7 11 13 14"));
			// The fourth way takes whichever of the left, the one above and the one above the left is nearest.
			CHECK_EQ(ColorsOf({2, 2, 8, 0, Bytes({0, 6, 11, 4, 100, 0}), {}, {}}), std::string("6 6 6 11 11 11 106 106 106 106 106 106"));
			CHECK_EQ(ColorsOf({2, 2, 8, 0, Bytes({0, 6, 11, 4, 0, 0}), {}, {}}), std::string("6 6 6 11 11 11 6 6 6 11 11 11"));
			CHECK_EQ(ColorsOf({2, 2, 8, 0, Bytes({0, 7, 13, 4, 250, 0}), {}, {}}), std::string("7 7 7 13 13 13 1 1 1 7 7 7"));
			CHECK_EQ(ColorsOf({2, 2, 8, 0, Bytes({0, 7, 13, 4, 253, 0}), {}, {}}), std::string("7 7 7 13 13 13 4 4 4 13 13 13"));  // as near above as at the corner
			CHECK_EQ(ColorsOf({2, 2, 8, 0, Bytes({0, 10, 13, 4, 250, 0}), {}, {}}), std::string("10 10 10 13 13 13 4 4 4 4 4 4")); // as near left as at the corner
			CHECK_EQ(ColorsOf({1, 1, 8, 0, Bytes({5, 1}), {}, {}}), std::string("broken"));
		});
		Run("pictures: each kind of PNG there is", []
		{
			CHECK_EQ(ColorsOf({9, 1, 1, 0, Bytes({0, 0b10100000, 0b10000000}), {}, {}}), std::string("255 255 255 0 0 0 255 255 255 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 255 255 255"));
			CHECK_EQ(ColorsOf({3, 1, 2, 0, Bytes({0, 0b00011100}), {}, {}}), std::string("0 0 0 85 85 85 255 255 255"));
			CHECK_EQ(ColorsOf({2, 1, 4, 0, Bytes({0, 0x1F}), {}, {}}), std::string("17 17 17 255 255 255"));
			CHECK_EQ(ColorsOf({2, 1, 16, 0, Bytes({0, 1, 2, 3, 4}), {}, {}}), std::string("1 1 1 3 3 3"));
			CHECK_EQ(ColorsOf({2, 1, 16, 2, Bytes({0, 1, 0, 2, 0, 3, 0, 4, 0, 5, 0, 6, 0}), {}, {}}), std::string("1 2 3 4 5 6"));
			CHECK_EQ(ColorsOf({2, 1, 8, 4, Bytes({0, 7, 100, 8, 200}), {}, {}}), std::string("7 7 7 8 8 8 | 100 200"));
			CHECK_EQ(ColorsOf({2, 1, 8, 6, Bytes({1, 7, 8, 9, 100, 1, 1, 1, 1}), {}, {}}), std::string("7 8 9 8 9 10 | 100 101"));
			CHECK_EQ(ColorsOf({2, 1, 16, 6, Bytes({1, 7, 0, 8, 0, 9, 0, 100, 0, 1, 0, 1, 0, 1, 0, 1, 0}), {}, {}}), std::string("7 8 9 8 9 10 | 100 101"));
			const std::string Palette = Bytes({1, 2, 3, 4, 5, 6});
			CHECK_EQ(ColorsOf({4, 1, 2, 3, Bytes({0, 0b00011011}), Palette, {}}), std::string("1 2 3 4 5 6 0 0 0 0 0 0")); // a number the palette has not is black
			CHECK_EQ(ColorsOf({2, 1, 8, 3, Bytes({0, 1, 0}), Palette, Bytes({50})}), std::string("4 5 6 1 2 3 | 255 50")); // and one its cover has not is there in full
			CHECK_EQ(ColorsOf({1, 1, 8, 2, Bytes({0, 1, 2, 3}), {}, Bytes({0, 1})}), std::string("1 2 3"));                // one colour to see through, in a kind that is not read so
		});
		Run("pictures: what is broken, too large or something else is none", []
		{
			const FPngParts Sound{2, 1, 8, 0, Bytes({0, 1, 2}), {}, {}};
			const auto With = [&](auto&& Change)
			{
				FPngParts Out = Sound;
				Change(Out);
				return ColorsOf(Out);
			};
			CHECK_EQ(ColorsOf(Sound), std::string("1 1 1 2 2 2"));
			CHECK_EQ(With([](FPngParts& Of)
			{ Of.Interlaced = 1; }),
			         std::string("broken"));
			CHECK_EQ(With([](FPngParts& Of)
			{ Of.Rows += '\1'; }),
			         std::string("broken"));
			CHECK_EQ(With([](FPngParts& Of)
			{ Of.Rows.pop_back(); }),
			         std::string("broken"));
			CHECK_EQ(With([](FPngParts& Of)
			{ Of.Width = 0; Of.Rows = std::string(1, '\0'); }),
			         std::string("broken"));
			CHECK_EQ(With([](FPngParts& Of)
			{ Of.Height = 0; Of.Rows.clear(); }),
			         std::string("broken"));
			CHECK_EQ(With([](FPngParts& Of)
			{ Of.Bits = 3; }),
			         std::string("broken"));
			CHECK_EQ(With([](FPngParts& Of)
			{ Of.Bits = 0; Of.Rows = std::string(1, '\0'); }),
			         std::string("broken"));
			CHECK_EQ(With([](FPngParts& Of)
			{ Of.Bits = 4; Of.Kind = 2; Of.Rows += '\0'; }),
			         std::string("broken"));
			CHECK_EQ(With([](FPngParts& Of)
			{ Of.Bits = 16; Of.Kind = 3; Of.Palette = "abc"; Of.Rows += "\1\1"; }),
			         std::string("broken"));
			CHECK_EQ(With([](FPngParts& Of)
			{ Of.Kind = 3; Of.Palette = "ab"; }),
			         std::string("broken"));
			CHECK_EQ(With([](FPngParts& Of)
			{ Of.Kind = 3; Of.Palette = "abc"; Of.Rows = Bytes({0, 0, 0}); }),
			         std::string("97 98 99 97 98 99")); // a palette of one colour
			for (const uint32_t Kind : {1u, 5u, 7u})
			{ // no such kind: rows that would be whole if it had no values
				CHECK_EQ(With([Kind](FPngParts& Of)
				{ Of.Kind = Kind; Of.Rows = std::string(1, '\0'); }),
				         std::string("broken"));
			}
			std::string Longer = Png(Sound); // a head of 14 bytes, which the standard has at 13
			Longer.insert(8 + 8 + 13, 1, '\0');
			Longer[8 + 3] = '\x0E';
			CHECK(!ReadPicture(Longer));
			const auto Long = [](uint32_t Width, uint32_t Height)
			{ return ReadPicture(Png({Width, Height, 1, 0, std::string(size_t(1 + (Width + 7) / 8) * Height, '\0'), {}, {}})); };
			CHECK(Long(4096, 1) && Long(1, 4096) && !Long(4097, 1) && !Long(1, 4097));
			// However few bytes the file has, what it unpacks to is limited: 32 MB, a row of 4096 points of 8 bytes (and the
			// byte before it) 1,023 times.
			const auto Deep = [](uint32_t Height)
			{ return ReadPicture(Png({4096, Height, 16, 6, std::string(size_t(1 + 4096 * 8) * Height, '\0'), {}, {}})); };
			CHECK(Deep(1023) && !Deep(1024));
			const std::string Whole = Png(Sound);
			for (size_t Size = 0; Size < Whole.size() - 12; ++Size)
			{
				CHECK(!ReadPicture(std::string_view(Whole).substr(0, Size)));
			}
			std::string Lying = Whole;
			Lying[8 + 25] = '\x7F'; // a part that says it is longer than the file
			CHECK(!ReadPicture(Lying));
			CHECK(!ReadPicture("GIF89a") && !ReadPicture(""));
		});
		Run("pictures: the size of a JPEG is read from its head", []
		{
			const auto Size = [](const std::string& File)
			{
				const std::optional<FPicture> Read = ReadPicture(File);
				CHECK(!Read || (Read->Jpeg == File && Read->Colors.empty()));
				return Read ? std::to_string(Read->Width) + "x" + std::to_string(Read->Height) : "none";
			};
			CHECK_EQ(Size(Jpeg(0xFFC0, 300, 20, 3)), std::string("20x300"));
			CHECK_EQ(Size(Jpeg(0xFFC1, 300, 20, 1)), std::string("20x300"));
			CHECK_EQ(Size(Jpeg(0xFFC2, 300, 20, 4)), std::string("20x300"));
			for (const std::string& Bad : {Jpeg(0xFFC3, 300, 20, 3), Jpeg(0xFFC0, 0, 20, 3), Jpeg(0xFFC0, 300, 0, 3), Jpeg(0xFFC0, 300, 20, 2), Jpeg(0xFFC0, 300, 20, 3, 12), Jpeg(0x00C0, 300, 20, 3), std::string("\xFF\xD8\xFF\xE0\0\1", 6) + std::string(20, '\xFF')})
			{
				CHECK_EQ(Size(Bad), std::string("none"));
			}
			const std::string Whole = Jpeg(0xFFC0, 300, 20, 3);
			CHECK_EQ(Size("\xFF\xD8" + Number(0xFF01, 2) + Number(2, 2) + Whole.substr(2)), std::string("20x300")); // a part with nothing in it
			CHECK_EQ(Size("\xFF\xD8" + Number(0x7F01, 2) + Number(2, 2) + Whole.substr(2)), std::string("none"));   // and one that is no part
			CHECK_EQ(Size(Whole.substr(0, 30)), std::string("20x300"));
			CHECK_EQ(Size(Whole.substr(0, 29)), std::string("none"));
		});
	}

	void LookTests()
	{
		Run("snapshot: printed documents are drawn as they were last looked at", []
		{
			std::string All;
			const auto Add = [&](const std::string& Name, const std::string& Notes)
			{
				std::istringstream Lines(Notes);
				for (std::string Line; std::getline(Lines, Line);)
				{
					All += Name + ": " + Line + "\n";
				}
			};
			FLook Pale;
			Pale.Primary = {0.9f, 0.9f, 0.6f};
			for (const char* Name : {"light", "boxed", "bold", "striped"})
			{
				FLook Look;
				Look.Name = Pale.Name = Name;
				Add(Name, Drawn(Quotation(9), Sender(), Look));
				Add(std::string("pale ") + Name, Drawn(Quotation(1), Sender(), Pale));
			}
			FSender WithLogo = Sender();
			WithLogo.Logo = FPicture{200, 100, "", "", ""};
			Add("logo", Drawn({"", {}, {}}, WithLogo, {}));
			WithLogo.Logo = FPicture{1000, 100, "", "", ""};
			Add("wide logo", Drawn({"", {}, {}}, WithLogo, {}));
			// Facts of one line to twelve: those over a third of the room on a page stand below as texts.
			FPart Facts{FPart::EKind::Facts, {}, {}, {}, {}, {}};
			std::string Value = "line 1";
			for (int Lines = 1; Lines <= 12; ++Lines, Value += "\nline " + std::to_string(Lines))
			{
				Facts.Facts.push_back({"Fact " + std::to_string(Lines), Value});
			}
			Add("facts", Drawn({"Facts", {}, {Facts}}, Sender(), {}));
			// On a label a line of a table that does not fit under the headings goes on over the next labels.
			std::string Words;
			for (int Word = 0; Word < 40; ++Word)
			{
				Words += "word" + std::to_string(Word) + " ";
			}
			FPart Table{FPart::EKind::Table, {}, {}, {}, {{"What", false}, {"Price", true}}, {{"short", "1.00"}, {Words, "2.00"}, {Words, "3.00"}}};
			Add("label", Drawn({"Label", {}, {Table}}, Sender(), {}, 200, 160));
			// One that starts a label of its own stays under the headings there, though it does not fit.
			const FPart Lone{FPart::EKind::Table, {}, {}, {}, {{"What", false}, {"Price", true}}, {{Words, "2.00"}}};
			const std::string LoneNotes = Drawn({"Label", {}, {Lone}}, Sender(), {}, 200, 120);
			const auto PageOf = [&](const std::string& Part)
			{
				const size_t At = LoneNotes.rfind("page ", LoneNotes.find(Part));
				return LoneNotes.substr(At, LoneNotes.find(' ', At + 5) - At);
			};
			CHECK_EQ(PageOf("word0"), PageOf("\"What\""));
			CHECK(PageOf("\"What\"") != "page 1"); // it starts a label of its own
			CompareSnapshot("looks", All);
		});
		Run("print: a long document goes on over the pages, under the same headings", []
		{
			const std::string Long = Drawn(Quotation(60), Sender(), {});
			const size_t Pages = CountOf(Long, "\"Northwind\"");
			CHECK(Pages > 3);
			size_t WithRows = 0;
			for (size_t Page = 1; Page <= Pages; ++Page)
			{
				const std::string Start = "page " + std::to_string(Page) + " write";
				size_t Heads = 0, Rows = 0;
				std::istringstream Lines(Long);
				for (std::string Line; std::getline(Lines, Line);)
				{
					Heads += Line.starts_with(Start) && Line.ends_with("\"What\"");
					Rows += Line.starts_with(Start) && Line.find("\"Row ") != std::string::npos;
				}
				CHECK_EQ(Heads, size_t(Rows > 0));
				WithRows += Rows > 0;
			}
			CHECK(WithRows > 2);
			CHECK(Long.find("\"Page " + std::to_string(Pages) + " / " + std::to_string(Pages) + "\"") != std::string::npos);
			for (int Row = 0; Row < 60; ++Row)
			{
				CHECK_EQ(CountOf(Long, "\"Row " + std::to_string(Row) + "\""), size_t(1));
			}
			// One line of a table that is longer than a page, and a text that is.
			std::string Words;
			for (int Word = 0; Word < 900; ++Word)
			{
				Words += "w" + std::to_string(Word) + (Word % 3 != 0 ? " " : "\n");
			}
			FDocument Wordy;
			Wordy.Parts = {{FPart::EKind::Table, {}, {}, {}, {{"What", false}, {"Price", true}}, {{Words, "1.00"}}}, {FPart::EKind::Words, "", Words, {}, {}, {}}};
			const std::string Notes = Drawn(Wordy, Sender(), {});
			CHECK_EQ(CountOf(Notes, "\"1.00\""), size_t(1));
			for (const char* Word : {"w0", "w299", "w300", "w449", "w600", "w898"})
			{
				CHECK(CountOf(Notes, Word) >= 2);
			}
			// What a fact says at length stands as a text of its own, and goes on over the pages too.
			FDocument Telling;
			Telling.Parts = {{FPart::EKind::Facts, {}, {}, {{"Short", "x"}, {"Long", Words}, {"Last", "y"}}, {}, {}}};
			const std::string Told = Drawn(Telling, Sender(), {});
			CHECK(Told.find("\"Last\"") < Told.find("\"Long\"") && CountOf(Told, "\"Long\"") == 1 && Told.find("w898") != std::string::npos);
			// Totals higher than a page.
			FDocument Summed;
			Summed.Parts = {{FPart::EKind::Totals, {}, {}, {}, {}, {}}};
			for (int Line = 0; Line < 60; ++Line)
			{
				Summed.Parts[0].Facts.push_back({"Tax " + std::to_string(Line), "1.00"});
			}
			const std::string Sums = Drawn(Summed, Sender(), {});
			CHECK_EQ(CountOf(Sums, "\"Tax "), size_t(60));
			// The lowest thing above the foot stays above it.
			for (const std::string& Text : {Long, Notes, Told, Sums})
			{
				std::istringstream Lines(Text);
				for (std::string Page, Nth, What, Line; Lines >> Page >> Nth >> What && std::getline(Lines, Line);)
				{
					double X = 0, Y = 0;
					std::istringstream(Line) >> X >> Y;
					CHECK(Y < 420 - 32 - 8 || Line.find("Page ") != std::string::npos || Line.find("Bank") != std::string::npos || Line.find("Account") != std::string::npos || What == "line");
				}
			}
		});
		Run("print: a heading stands on the page of the first line under it", []
		{
			const auto PageOf = [](const std::string& Notes, const std::string& Text)
			{
				const size_t Line = Notes.rfind('\n', Notes.find("\"" + Text + "\"")) + 1;
				return std::stoi(Notes.substr(Line + 5));
			};
			for (size_t Rows = 0; Rows < 40; ++Rows)
			{
				const std::string Notes = Drawn(Quotation(Rows), Sender(), {});
				CHECK_EQ(PageOf(Notes, "Terms"), PageOf(Notes, "Half now,"));
			}
		});
		Run("print: odd documents come to an end", []
		{
			FDocument Odd = Quotation(5);
			Odd.Parts.push_back({FPart::EKind::Table, {}, {}, {}, {{"Only", true}, {"Numbers", true}}, {{"1", "2"}}});
			Odd.Parts.push_back({FPart::EKind::Table, {}, {}, {}, {{"Without rows", false}}, {}});
			Odd.Parts.push_back({FPart::EKind::Table, {}, {}, {}, {}, {{}}});
			Odd.Parts.push_back({FPart::EKind::Facts, {}, {}, {}, {}, {}});
			Odd.Parts.push_back({FPart::EKind::Totals, {}, {}, {}, {}, {}});
			FSender Chatty = Sender();
			for (int Line = 0; Line < 30; ++Line)
			{ // an address higher than the paper
				Chatty.Lines.push_back("line " + std::to_string(Line));
			}
			for (const char* Name : {"light", "boxed", "bold", "striped"})
			{
				FLook Look;
				Look.Name = Name;
				const std::string Small = Drawn(Odd, Chatty, Look, 142, 142);
				std::istringstream Lines(Small);
				for (std::string Page, Nth, What, Line; Lines >> Page >> Nth >> What && std::getline(Lines, Line);)
				{
					double X = 0, Y = 0;
					std::istringstream(Line) >> X >> Y;
					CHECK_EQ(X >= 0 && X < 142 && Y >= 0 && Y < 142 ? "" : What + Line, std::string());
				}
				CHECK_EQ(CountOf(Small, "Numbers"), size_t(1));
				CHECK_EQ(CountOf(Small, "Without rows"), size_t(0));
				CHECK_EQ(CountOf(Small, "\"Row 4\""), size_t(1));
			}
			FDocument Empty = Quotation(5);
			const std::string Before = Drawn(Empty, Sender(), {});
			Empty.Parts.push_back({FPart::EKind::Table, {}, {}, {}, {}, {{}}});
			Empty.Parts.push_back({FPart::EKind::Table, {}, {}, {}, {{"Without rows", false}}, {}});
			CHECK_EQ(Drawn(Empty, Sender(), {}), Before); // a table with no columns or no rows draws nothing
		});
		Run("print: numbers stand as wide as they need, the words take the rest", []
		{
			const auto PlaceOf = [](const std::string& Notes, const std::string& Text)
			{
				const size_t Line = Notes.rfind('\n', Notes.find("\"" + Text + "\"")) + 1;
				std::istringstream In(Notes.substr(Line));
				std::string Page, Nth, What;
				double X = 0;
				In >> Page >> Nth >> What >> X;
				return X;
			};
			FDocument Wide;
			Wide.Parts = {{FPart::EKind::Table, {}, {}, {}, {{"A", false}, {"B", false}, {"C", true}}, {{"a", "b", "9"}}}};
			const std::string Even = Drawn(Wide, Sender(), {});
			CHECK_EQ(std::lround(PlaceOf(Even, "a")), 39L);
			CHECK_EQ(std::lround(PlaceOf(Even, "b")), 198L); // the two share what the number leaves
			CHECK_EQ(std::lround(PlaceOf(Even, "9")), 356L);
			Wide.Parts[0].Columns[0].bRight = Wide.Parts[0].Columns[1].bRight = true;
			CHECK_EQ(std::lround(PlaceOf(Drawn(Wide, Sender(), {}), "9")), 356L); // numbers alone are spread out
			CHECK_EQ(std::lround(PlaceOf(Drawn(Wide, Sender(), {}), "a")), 132L);
			Wide.Parts[0].Columns[0].bRight = false;
			Wide.Parts[0].Rows[0] = {"a", std::string(200, '1'), "9"}; // a number wider than the page leaves the words a third
			CHECK_EQ(std::lround(PlaceOf(Drawn(Wide, Sender(), {}), "a")), 39L);
			CHECK(CountOf(Drawn(Wide, Sender(), {}), "\"111") > 3);
		});
	}

	void LineTests()
	{
		Run("print: a text is broken between words, at its own line ends, and inside a word that is too wide", []
		{
			FNotedPaper Paper(100, 100);
			const FTextStyle Ten{10, false, {}}; // five points a letter
			const auto Lines = [&](const char* Text, double Most)
			{ return Paper.LinesOf(Text, Ten, Most); };
			using FLines = std::vector<std::string>;
			CHECK_EQ(Lines("", 50), FLines{});
			CHECK_EQ(Lines("one two three", 35), (FLines{"one two", "three"}));
			CHECK_EQ(Lines("one two three", 34.9), (FLines{"one", "two", "three"}));
			CHECK_EQ(Lines("one\r\n\ntwo\n", 50), (FLines{"one", "", "two"}));
			CHECK_EQ(Lines("abcdefgh ij", 15), (FLines{"abc", "def", "gh", "ij"}));
			CHECK_EQ(Lines("x abcdef", 15), (FLines{"x", "abc", "def"}));
			CHECK_EQ(Lines("abcd ef", 20), (FLines{"abcd", "ef"}));
			CHECK_EQ(Lines("éèê", 10), (FLines{"éè", "ê"}));
			CHECK_EQ(Lines("ab", 1), (FLines{"a", "b"})); // narrower than a letter: one on each line
			CHECK_EQ(Lines("a  b", 50), (FLines{"a  b"}));
		});
		Run("print: a colour is read, made lighter, and known to be dark", []
		{
			const std::optional<FColor> Read = FColor::Read("#ff8000");
			CHECK(Read && Read->Red == 1 && std::lround(Read->Green * 255) == 128 && Read->Blue == 0);
			for (const char* Bad : {"", "ff8000", "#ff800", "#ff80000", "#ff80zz", "xff8000", "#-f8000"})
			{
				CHECK(!FColor::Read(Bad));
			}
			const FColor Half = FColor{1, 0.5f, 0}.Lighter(0.5f);
			CHECK(Half.Red == 1 && Half.Green == 0.75f && Half.Blue == 0.5f);
			CHECK(!(FColor{1, 0.5127769f, 0}.IsDark())); // exactly as light as the line between
			CHECK(FColor{}.IsDark() && (FColor{1, 0, 0}.IsDark()) && (FColor{0, 0, 1}.IsDark()) && !(FColor{1, 1, 1}.IsDark()) && !(FColor{0, 1, 0.2f}.IsDark()) && !(FColor{0.9f, 0.7f, 0}.IsDark()));
		});
	}

	// What is packed in a PDF, page after page.
	std::string Unpacked(const std::string& File)
	{
		std::string Out;
		for (size_t At = File.find("\nstream\r\n"); At != std::string::npos; At = File.find("\nstream\r\n", At + 1))
		{
			const size_t End = File.find("endstream", At);
			size_t Size = 0;
			void* const Bytes = tinfl_decompress_mem_to_heap(File.data() + At + 9, End - At - 9, &Size, TINFL_FLAG_PARSE_ZLIB_HEADER);
			Out += Bytes ? std::string(static_cast<const char*>(Bytes), Size) + "\n" : std::string();
			mz_free(Bytes);
		}
		return Out;
	}

	void FileTests()
	{
		Run("print: the PDF holds its pages, what is drawn, and each picture once", []
		{
			FPdfPaper Paper(300, 200.5, ELetters::Sans);
			const FTextStyle Plain{10, false, {1, 0, 0}}, Bold{10, true, {}};
			CHECK(Paper.Pages() == 0);
			const FPicture Seen{1, 1, "abc", "d", {}};
			for (int Page = 0; Page < 3; ++Page)
			{
				Paper.AddPage();
				Paper.DrawPicture(Seen, 10, 20, 30, 40);
			}
			CHECK(Paper.Pages() == 3);
			FPdfPaper Long(300, 200, ELetters::Sans); // a file of very many pages is refused before it is made
			for (int Page = 0; Page < 2000; ++Page)
			{
				Long.AddPage();
			}
			CHECK_ERROR("a file of more than 2000 pages is not made", Long.AddPage());
			FPdfPaper Tiny(1, 1, ELetters::Sans); // smaller than libHaru makes a page: refused, not crashed on
			Tiny.AddPage();
			CHECK_ERROR("the PDF could not be made (libHaru", Tiny.AddPage());
			Paper.DrawPicture(*ReadPicture(Jpeg(0xFFC0, 3, 2, 3)), 0, 0, 1, 1);
			Paper.GoToPage(0);
			Paper.Write("é", 50, 60, Plain);
			Paper.FillBox(1, 2, 3, 4, {0, 1, 0});
			Paper.DrawLine(5, 6, 7, 8, 9, {0, 0, 1});
			CHECK(Paper.WidthOf("", Plain) == 0 && Paper.WidthOf("é", Plain) > 4);
			CHECK_EQ(std::lround(Paper.WidthOf("ii", {20, false, {}}) / Paper.WidthOf("i", Plain)), 4L);
			CHECK(Paper.WidthOf("word", Bold) > Paper.WidthOf("word", Plain));
			CHECK(FPdfPaper(1, 1, ELetters::Serif).WidthOf("word", Plain) != Paper.WidthOf("word", Plain));
			CHECK(FPdfPaper(1, 1, ELetters::Serif).WidthOf("word", Bold) != Paper.WidthOf("word", Bold));
			Paper.SetLetters(ELetters::Serif);
			CHECK_EQ(Paper.WidthOf("word", Plain), FPdfPaper(1, 1, ELetters::Serif).WidthOf("word", Plain));
			CHECK_EQ(Paper.WidthOf("word", Bold), FPdfPaper(1, 1, ELetters::Serif).WidthOf("word", Bold));
			const std::string File = Paper.Finish("Été");
			CHECK(File.starts_with("%PDF-") && File.find("%%EOF") != std::string::npos);
			CHECK(File.find("/Count 3") != std::string::npos && CountOf(File, "/MediaBox [ 0 0 300 200.5 ]") == 3);
			CHECK_EQ(CountOf(File, "/Subtype /Image"), size_t(3)); // the picture, its cover, the JPEG
			CHECK(CountOf(File, "/DCTDecode") == 1 && CountOf(File, "/SMask") == 1);
			CHECK(File.find("/Creator <FEFF005300740072006100740061>") != std::string::npos && File.find("/Title <FEFF00C9007400E9>") != std::string::npos);
			const std::string Inside = Unpacked(File);
			CHECK_EQ(CountOf(Inside, "30 0 0 40 10 140.5 cm"), size_t(3));
			const size_t SecondPage = Inside.find("30 0 0 40 10 140.5 cm", Inside.find("30 0 0 40 10 140.5 cm") + 1);
			CHECK(Inside.find("50 140.5 Td") < SecondPage); // on the first page, which was gone back to
			for (const char* Said : {"1 0 0 rg", "50 140.5 Td", "0 1 0 rg", "1 194.5 3 4 re", "\nf\n", "9 w", "0 0 1 RG", "5 194.5 m", "7 192.5 l", "\nS\n", "10 Tf"})
			{
				CHECK_EQ(std::string(Inside.find(Said) == std::string::npos ? Said : ""), std::string());
			}
		});
		Run("print: a picture libHaru cannot read makes no PDF", []
		{
			FPdfPaper Paper(300, 200, ELetters::Sans);
			Paper.AddPage();
			const FPicture Broken{1, 1, "", "", std::string("\xFF\xD8 not a JPEG at all")};
			Paper.DrawPicture(Broken, 10, 20, 30, 40);
			CHECK_ERROR("the PDF could not be made", (void)Paper.Finish("broken"));
		});
	}

} // namespace

static const FArea GArea("paper", {}, []
{
	LineTests();
	LookTests();
	PictureTests();
	FileTests();
});
