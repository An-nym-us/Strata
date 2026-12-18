// The pages a document is drawn on: the company at the head and the foot of each, and how far down the one being written is.
#pragma once

#include "documents/Document.h"

namespace Strata::Documents
{

	// What sets a look apart.
	struct FShape
	{
		bool bBand = false;    // the company stands on a band of its colour across the page
		bool bFrames = false;  // boxes around the addressee, the facts and each line of a table
		bool bFilled = false;  // the headings of a table on its colour
		bool bStripes = false; // every second line of a table tinted
		double TitleSize = 18;
	};

	constexpr FColor Ink{0.13f, 0.15f, 0.18f}, Quiet{0.42f, 0.45f, 0.50f}, White{1, 1, 1};

	// From one line of writing to the next.
	constexpr double Step(const FTextStyle& Style)
	{
		return Style.Size * 1.4;
	}

	// The colours, letters and margins of one look on paper of one width.
	struct FLookOnPaper
	{
		FLookOnPaper(const FLook& Look, double PaperWidth);

		const FColor Primary, Secondary;
		const FShape Shape;
		const double Side, Right, Inside; // the margin, the right end, and what is between
		const FTextStyle Plain{9.5, false, Ink}, Bold{9.5, true, Ink}, Small{8, false, Quiet};

		FTextStyle InPrimary(double Size) const
		{
			return {Size, true, Primary};
		}
		// What can be read on the company's colour.
		FColor OnPrimary() const
		{
			return Primary.IsDark() ? White : Ink;
		}
		// The headings of a table: on the colour, or in it.
		FTextStyle Heading() const
		{
			return {8.5, true, Shape.bFilled ? OnPrimary() : Primary};
		}
	};

	class FPages
	{
	public:
		FPages(IPaper& InPaper, const FSender& InSender, const FLook& InLook)
			: Paper(InPaper), Sender(InSender), Look(InLook, InPaper.Width)
		{
		}

		const FLookOnPaper& LookOf() const
		{
			return Look;
		}

		// How far down the page is written, where that began (under the company's head), and where it has to end.
		double Down() const
		{
			return Written;
		}
		double Top() const
		{
			return Began;
		}
		double Bottom() const
		{
			return Paper.Height - Look.Side - Step(Look.Small) * 2.2;
		}
		void GoTo(double Place)
		{
			Written = Place;
		}
		void MoveDown(double By)
		{
			Written += By;
		}

		void StartPage();
		// A new page when so much does not fit on this one any more.
		void MakeRoom(double Needed);

		// One line of writing whose top is at `Top`; `bToRight`: it ends at FromLeft instead of beginning there.
		void WriteAt(std::string_view Text, double FromLeft, double Top, const FTextStyle& Style, bool bToRight = false);
		// Lines under each other, broken to `Most`; answers where they end.
		double WriteLines(const std::vector<std::string>& Texts, double FromLeft, double Top, double Most, const FTextStyle& Style, bool bToRight = false);
		void Frame(double FromLeft, double Top, double BoxWidth, double BoxHeight);
		// The company's last lines and "Page 1 / 3", which `Words` says as "Page {0} / {1}".
		void DrawFoot(std::string Words, size_t Page, size_t Pages);

	private:
		IPaper& Paper;
		const FSender& Sender;
		const FLookOnPaper Look;
		double Written = 0, Began = 0;
	};

} // namespace Strata::Documents
