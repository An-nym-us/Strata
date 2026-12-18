// Drawing what is the same on every page (Pages.h), and the plain pieces that all parts of a document are made of.
#include "documents/Pages.h"

#include <algorithm>

namespace Strata::Documents
{

	namespace
	{

		FShape ShapeOf(const std::string& Name)
		{
			return Name == "bold" ? FShape{true, false, true, false, 24} : Name == "boxed" ? FShape{false, true, true, false, 18}
			                                                           : Name == "striped" ? FShape{false, false, false, true, 20}
			                                                                               : FShape{};
		}

	} // namespace

	FLookOnPaper::FLookOnPaper(const FLook& Look, double PaperWidth)
		: Primary(Look.Primary), Secondary(Look.Secondary), Shape(ShapeOf(Look.Name)), Side(std::clamp(PaperWidth * 0.08, 14.0, 50.0)), Right(PaperWidth - Side), Inside(Right - Side)
	{
	}

	void FPages::WriteAt(std::string_view Text, double FromLeft, double Top, const FTextStyle& Style, bool bToRight)
	{
		Paper.Write(Text, bToRight ? FromLeft - Paper.WidthOf(Text, Style) : FromLeft, Top + Style.Size * 1.05, Style);
	}

	double FPages::WriteLines(const std::vector<std::string>& Texts, double FromLeft, double Top, double Most, const FTextStyle& Style, bool bToRight)
	{
		for (const std::string& Text : Texts)
		{
			for (const std::string& Line : Paper.LinesOf(Text, Style, Most))
			{
				WriteAt(Line, FromLeft, Top, Style, bToRight);
				Top += Step(Style);
			}
		}
		return Top;
	}

	void FPages::Frame(double FromLeft, double Top, double BoxWidth, double BoxHeight)
	{
		const FColor Line = Look.Secondary.Lighter(0.5f);
		for (const double Level : {Top, Top + BoxHeight})
		{
			Paper.DrawLine(FromLeft, Level, FromLeft + BoxWidth, Level, 0.6, Line);
		}
		for (const double Place : {FromLeft, FromLeft + BoxWidth})
		{
			Paper.DrawLine(Place, Top, Place, Top + BoxHeight, 0.6, Line);
		}
	}

	void FPages::MakeRoom(double Needed)
	{
		if (Written + Needed > Bottom()) // untested (> as >=): what fits to the last point stays well either way
		{
			StartPage();
		}
	}

	// The company at the head of each page: its logo or its name, and how to reach it.
	void FPages::StartPage()
	{
		Paper.AddPage();
		const double Top = Look.Side * 0.8, LogoHeight = std::min(46.0, Paper.Height * 0.15), Gap = std::min(12.0, Paper.Height * 0.04), Half = Look.Inside * 0.5;
		const FTextStyle Address = Look.Shape.bBand ? FTextStyle{8, false, Look.OnPrimary()} : Look.Small;
		std::vector<std::string> Lines;
		for (const std::string& Text : Sender.Lines)
		{
			const std::vector<std::string> Broken = Paper.LinesOf(Text, Address, Half - 10);
			Lines.insert(Lines.end(), Broken.begin(), Broken.end());
		}
		// On a label the head leaves room for what the page is about.
		Lines.resize(std::min(Lines.size(), static_cast<size_t>(Paper.Height * 0.2 / Step(Address))));
		const double Deep = std::max(LogoHeight, static_cast<double>(Lines.size() + 1) * Step(Address));
		if (Look.Shape.bBand)
		{
			Paper.FillBox(0, 0, Paper.Width, Top + Deep + Gap, Look.Primary);
		}
		if (Sender.Logo)
		{
			const double Scale = std::min(LogoHeight / Sender.Logo->Height, Half / Sender.Logo->Width);
			Paper.DrawPicture(*Sender.Logo, Look.Side, Top, Sender.Logo->Width * Scale, Sender.Logo->Height * Scale);
		}
		else
		{
			const FTextStyle Name{16, true, Look.Shape.bBand ? Address.Color : Look.Primary};
			const double Under = WriteLines({Sender.Name}, Look.Side, Top, Half - 10, Name);
			WriteLines({Sender.Tagline}, Look.Side, Under, Half - 10, Address);
		}
		double Reach = Top;
		if (Sender.Logo)
		{ // a logo may not say whose it is
			WriteAt(Sender.Name, Look.Right, Top, {Address.Size, true, Address.Color}, true);
			Reach += Step(Address);
		}
		WriteLines(Lines, Look.Right, Reach, Half, Address, true);
		Written = Top + Deep + Gap;
		if (!Look.Shape.bBand)
		{
			Paper.DrawLine(Look.Side, Written, Look.Right, Written, Look.Shape.bStripes ? 2 : 0.8, Look.Shape.bStripes ? Look.Primary : Look.Secondary.Lighter(0.4f));
		}
		Written += std::min(18.0, Paper.Height * 0.06);
		Began = Written;
	}

	void FPages::DrawFoot(std::string Words, size_t Page, size_t Pages)
	{
		for (const auto& [Place, Number] : {std::pair("{0}", Page), std::pair("{1}", Pages)})
		{
			const size_t At = Words.find(Place);
			Words = At == std::string::npos ? Words : Words.replace(At, 3, std::to_string(Number));
		}
		const double Top = Paper.Height - Look.Side * 0.7 - Step(Look.Small);
		Paper.DrawLine(Look.Side, Top - 5, Look.Right, Top - 5, 0.5, Look.Secondary.Lighter(0.6f));
		WriteAt(Words, Look.Right, Top, Look.Small, true);
		const std::vector<std::string> Lines = Paper.LinesOf(Sender.Footer, Look.Small, Look.Inside - Paper.WidthOf(Words, Look.Small) - 20);
		for (size_t Line = 0; Line < std::min<size_t>(Lines.size(), 2); ++Line)
		{
			WriteAt(Lines[Line], Look.Side, Top + static_cast<double>(Line) * Step(Look.Small), Look.Small);
		}
	}

} // namespace Strata::Documents
