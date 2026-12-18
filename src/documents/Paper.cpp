// Drawing on pages (Paper.h): breaking text into lines, and the PDF file, which libHaru writes.
#include "documents/Paper.h"

#include "Strata/Sdk.h"

#include <hpdf.h>

#include <charconv>
#include <map>
#include <memory>
#include <type_traits>
#include <utility>

namespace Strata::Documents
{

	// The fonts inside the program, written by the build from third_party/noto.
	extern const uint64_t NotoSans_Regular[], NotoSans_Bold[], NotoSerif_Regular[], NotoSerif_Bold[];
	extern const size_t NotoSans_RegularSize, NotoSans_BoldSize, NotoSerif_RegularSize, NotoSerif_BoldSize;

	std::optional<FColor> FColor::Read(std::string_view Text)
	{
		unsigned Value = 0;
		const bool bRead = Text.size() == 7 && Text[0] == '#' && std::from_chars(Text.data() + 1, Text.data() + 7, Value, 16).ptr == Text.data() + 7;
		return bRead ? std::optional(FColor{static_cast<float>(Value >> 16) / 255, static_cast<float>(Value >> 8 & 255) / 255, static_cast<float>(Value & 255) / 255}) : std::nullopt;
	}

	FColor FColor::Lighter(float White) const
	{
		return {Red + (1 - Red) * White, Green + (1 - Green) * White, Blue + (1 - Blue) * White};
	}

	bool FColor::IsDark() const
	{
		return Red * 0.299f + Green * 0.587f + Blue * 0.114f < 0.6f;
	}

	namespace
	{

		// How many bytes the letter starting here takes in UTF-8.
		size_t LetterSize(std::string_view Text, size_t At)
		{
			size_t End = At + 1;
			while (End < Text.size() && (static_cast<unsigned char>(Text[End]) & 0xC0) == 0x80)
			{
				++End;
			}
			return End - At;
		}

		// The lines of one paragraph, its words put on a line for as long as they fit.
		void BreakParagraph(IPaper& Paper, std::string_view Words, const FTextStyle& Style, double Most, std::vector<std::string>& Out)
		{
			std::string Line;
			const double Gap = Paper.WidthOf(" ", Style);
			double Used = 0;
			while (!Words.empty())
			{
				const size_t End = std::min(Words.find(' '), Words.size());
				const std::string_view Word = Words.substr(0, End);
				Words.remove_prefix(std::min(End + 1, Words.size()));
				const double Wide = Paper.WidthOf(Word, Style);
				if (!Line.empty() && Used + Gap + Wide > Most)
				{
					Out.push_back(std::exchange(Line, {}));
					Used = 0;
				}
				Used += (Line.empty() ? 0 : Gap) + Wide;
				Line += (Line.empty() ? "" : " ") + std::string(Word);
				while (Used > Most && Line.size() > LetterSize(Line, 0))
				{ // a word wider than the line: as many of its letters as fit
					size_t Fits = LetterSize(Line, 0);
					while (Paper.WidthOf(std::string_view(Line).substr(0, Fits + LetterSize(Line, Fits)), Style) <= Most)
					{
						Fits += LetterSize(Line, Fits);
					}
					Out.push_back(Line.substr(0, Fits));
					Line.erase(0, Fits);
					Used = Paper.WidthOf(Line, Style);
				}
			}
			Out.push_back(std::move(Line));
		}

	} // namespace

	std::vector<std::string> IPaper::LinesOf(std::string_view Text, const FTextStyle& Style, double Most)
	{
		std::vector<std::string> Out;
		while (!Text.empty())
		{
			const size_t End = std::min(Text.find('\n'), Text.size());
			std::string_view Paragraph = Text.substr(0, End);
			Text.remove_prefix(std::min(End + 1, Text.size()));
			if (Paragraph.ends_with('\r'))
			{
				Paragraph.remove_suffix(1);
			}
			BreakParagraph(*this, Paragraph, Style, Most, Out);
		}
		return Out;
	}

	struct FPdfPaper::FHaru
	{
		const std::unique_ptr<std::remove_pointer_t<HPDF_Doc>, decltype(&HPDF_Free)> Owned{HPDF_New(nullptr, nullptr), &HPDF_Free};
		const HPDF_Doc File = Owned.get();
		HPDF_Font SansPlain = nullptr, SansBold = nullptr, SerifPlain = nullptr, SerifBold = nullptr;
		ELetters Letters = ELetters::Sans;
		std::vector<HPDF_Page> Pages;
		HPDF_Page Page = nullptr; // the one being drawn on
		std::map<const FPicture*, HPDF_Image> Pictures;

		HPDF_Font Font(const FTextStyle& Style) const
		{
			const bool bSans = Letters == ELetters::Sans;
			return bSans ? (Style.bBold ? SansBold : SansPlain) : (Style.bBold ? SerifBold : SerifPlain);
		}

		// libHaru counts from the bottom of the page.
		static float Real(double Value)
		{
			return static_cast<float>(Value);
		}
		float Up(double FromTop) const
		{
			return HPDF_Page_GetHeight(Page) - Real(FromTop);
		}

		HPDF_Font AddFont(const uint64_t* Numbers, size_t Size) const
		{
			const char* const Name = HPDF_LoadTTFontFromMemory(File, reinterpret_cast<const HPDF_BYTE*>(Numbers), static_cast<HPDF_UINT>(Size), HPDF_TRUE);
			return HPDF_GetFont(File, Name, "UTF-8");
		}

		// Loads the letters a document may use, each pair once: a page keeps what it drew with.
		void UseLetters(ELetters Wanted)
		{
			Letters = Wanted;
			const bool bSans = Wanted == ELetters::Sans;
			// untested: loading the same letters again gives the same fonts, only slower
			if ((bSans ? SansPlain : SerifPlain) != nullptr)
			{
				return;
			}
			HPDF_Font& Regular = bSans ? SansPlain : SerifPlain;
			HPDF_Font& Heavy = bSans ? SansBold : SerifBold;
			Regular = bSans ? AddFont(NotoSans_Regular, NotoSans_RegularSize) : AddFont(NotoSerif_Regular, NotoSerif_RegularSize);
			Heavy = bSans ? AddFont(NotoSans_Bold, NotoSans_BoldSize) : AddFont(NotoSerif_Bold, NotoSerif_BoldSize);
		}
	};

	FPdfPaper::FPdfPaper(double InWidth, double InHeight, ELetters Letters)
		: Haru(std::make_unique<FHaru>())
	{
		Width = InWidth;
		Height = InHeight;
		HPDF_SetCompressionMode(Haru->File, HPDF_COMP_ALL);
		HPDF_UseUTFEncodings(Haru->File);
		Haru->UseLetters(Letters);
	}

	FPdfPaper::~FPdfPaper() = default;

	void FPdfPaper::AddPage()
	{
		// The whole file is held in memory until it is finished: past this many pages a print is refused, not made (O9).
		constexpr size_t MostPages = 2000;
		if (Haru->Pages.size() >= MostPages)
		{
			throw FError("a file of more than " + std::to_string(MostPages) + " pages is not made: print fewer records, or fewer lines, at once");
		}
		// A page is not asked for after trouble: libHaru then gives none, and what is drawn on none crashes.
		Haru->Page = HPDF_GetError(Haru->File) == HPDF_OK ? HPDF_AddPage(Haru->File) : nullptr;
		if (!Haru->Page)
		{
			throw FError("the PDF could not be made (libHaru " + std::to_string(HPDF_GetError(Haru->File)) + ")");
		}
		Haru->Pages.push_back(Haru->Page);
		HPDF_Page_SetWidth(Haru->Page, FHaru::Real(Width));
		HPDF_Page_SetHeight(Haru->Page, FHaru::Real(Height));
	}

	size_t FPdfPaper::Pages() const
	{
		return Haru->Pages.size();
	}

	void FPdfPaper::GoToPage(size_t Page)
	{
		Haru->Page = Haru->Pages.at(Page);
	}

	void FPdfPaper::SetLetters(ELetters Letters)
	{
		Haru->UseLetters(Letters);
	}

	double FPdfPaper::WidthOf(std::string_view Text, const FTextStyle& Style)
	{
		const HPDF_TextWidth Wide = HPDF_Font_TextWidth(Haru->Font(Style), reinterpret_cast<const HPDF_BYTE*>(Text.data()), static_cast<HPDF_UINT>(Text.size()));
		return Wide.width * Style.Size / 1000;
	}

	void FPdfPaper::Write(std::string_view Text, double FromLeft, double FromTop, const FTextStyle& Style)
	{
		const std::string Ended(Text);
		HPDF_Page_BeginText(Haru->Page);
		HPDF_Page_SetFontAndSize(Haru->Page, Haru->Font(Style), FHaru::Real(Style.Size));
		HPDF_Page_SetRGBFill(Haru->Page, Style.Color.Red, Style.Color.Green, Style.Color.Blue);
		HPDF_Page_TextOut(Haru->Page, FHaru::Real(FromLeft), Haru->Up(FromTop), Ended.c_str());
		HPDF_Page_EndText(Haru->Page);
	}

	void FPdfPaper::FillBox(double FromLeft, double FromTop, double BoxWidth, double BoxHeight, const FColor& Color)
	{
		HPDF_Page_SetRGBFill(Haru->Page, Color.Red, Color.Green, Color.Blue);
		HPDF_Page_Rectangle(Haru->Page, FHaru::Real(FromLeft), Haru->Up(FromTop + BoxHeight), FHaru::Real(BoxWidth), FHaru::Real(BoxHeight));
		HPDF_Page_Fill(Haru->Page);
	}

	void FPdfPaper::DrawLine(double FromLeft, double FromTop, double EndFromLeft, double EndFromTop, double Thick, const FColor& Color)
	{
		HPDF_Page_SetLineWidth(Haru->Page, FHaru::Real(Thick));
		HPDF_Page_SetRGBStroke(Haru->Page, Color.Red, Color.Green, Color.Blue);
		HPDF_Page_MoveTo(Haru->Page, FHaru::Real(FromLeft), Haru->Up(FromTop));
		HPDF_Page_LineTo(Haru->Page, FHaru::Real(EndFromLeft), Haru->Up(EndFromTop));
		HPDF_Page_Stroke(Haru->Page);
	}

	void FPdfPaper::DrawPicture(const FPicture& Picture, double FromLeft, double FromTop, double BoxWidth, double BoxHeight)
	{
		HPDF_Image& Image = Haru->Pictures[&Picture];
		if (!Image)
		{ // once in the file, however many pages show it
			const auto Raw = [&](const std::string& Points, HPDF_ColorSpace Space)
			{ return HPDF_LoadRawImageFromMem(Haru->File, reinterpret_cast<const HPDF_BYTE*>(Points.data()), Picture.Width, Picture.Height, Space, 8); };
			Image = Picture.Jpeg.empty() ? Raw(Picture.Colors, HPDF_CS_DEVICE_RGB)
			                             : HPDF_LoadJpegImageFromMem(Haru->File, reinterpret_cast<const HPDF_BYTE*>(Picture.Jpeg.data()), static_cast<HPDF_UINT>(Picture.Jpeg.size()));
			if (!Picture.Cover.empty())
			{
				HPDF_Image_AddSMask(Image, Raw(Picture.Cover, HPDF_CS_DEVICE_GRAY));
			}
		}
		HPDF_Page_DrawImage(Haru->Page, Image, FHaru::Real(FromLeft), Haru->Up(FromTop + BoxHeight), FHaru::Real(BoxWidth), FHaru::Real(BoxHeight));
	}

	std::string FPdfPaper::Finish(const std::string& Title)
	{
		HPDF_SetCurrentEncoder(Haru->File, "UTF-8"); // the title's letters, whatever the language
		HPDF_SetInfoAttr(Haru->File, HPDF_INFO_CREATOR, "Strata");
		HPDF_SetInfoAttr(Haru->File, HPDF_INFO_TITLE, Title.c_str());
		HPDF_SaveToStream(Haru->File);
		std::string Out(HPDF_GetStreamSize(Haru->File), '\0');
		HPDF_UINT32 Size = static_cast<HPDF_UINT32>(Out.size());
		HPDF_ReadFromStream(Haru->File, reinterpret_cast<HPDF_BYTE*>(Out.data()), &Size);
		// After its first trouble libHaru does nothing more and keeps what it was: asked once, at the end.
		if (const HPDF_STATUS Trouble = HPDF_GetError(Haru->File))
		{
			throw FError("the PDF could not be made (libHaru " + std::to_string(Trouble) + ")");
		}
		return Out;
	}

} // namespace Strata::Documents
