// Draws a document (Document.h) in one of the looks a company chooses from. The looks differ in what is coloured, framed
// and filled; where things stand is the same in all of them, so that a folded letter fits its envelope in each.
#include "documents/Document.h"
#include "documents/Pages.h"
#include "documents/TableDrawing.h"

#include <algorithm>

namespace Strata::Documents
{

	namespace
	{

		class FDrawing
		{
		public:
			FDrawing(IPaper& InPaper, const FDocument& InDocument, const FSender& Sender, const FLook& InLook)
				: Paper(InPaper), Document(InDocument), Pages(InPaper, Sender, InLook), Look(Pages.LookOf())
			{
			}

			void DrawAll(const std::string& PageWords)
			{
				const size_t First = Paper.Pages();
				Pages.StartPage();
				DrawOpening();
				for (const FPart& Part : Document.Parts)
				{
					if (Part.Kind == FPart::EKind::Facts)
					{
						DrawFacts(Part);
					}
					else if (Part.Kind == FPart::EKind::Table)
					{
						DrawTable(Paper, Pages, Part);
					}
					else if (Part.Kind == FPart::EKind::Totals)
					{
						DrawTotals(Part);
					}
					else
					{
						DrawWords(Part);
					}
				}
				for (size_t Page = First; Page < Paper.Pages(); ++Page)
				{
					Paper.GoToPage(Page);
					Pages.DrawFoot(PageWords, Page - First + 1, Paper.Pages() - First);
				}
			}

		private:
			IPaper& Paper;
			const FDocument& Document;
			FPages Pages;
			const FLookOnPaper& Look;

			// Whom it is for, at the right, as a window envelope shows it; then what it is.
			void DrawOpening()
			{
				const double Wide = Look.Inside * 0.42, FromLeft = Look.Right - Wide;
				double End = Pages.Down();
				if (!Document.Addressee.empty())
				{
					End = Pages.WriteLines({Document.Addressee.front()}, FromLeft, Pages.Down(), Wide, Look.Bold);
					End = Pages.WriteLines({Document.Addressee.begin() + 1, Document.Addressee.end()}, FromLeft, End, Wide, Look.Plain);
					if (Look.Shape.bFrames)
					{
						Pages.Frame(FromLeft - 8, Pages.Down() - 6, Wide + 8, End - Pages.Down() + 12);
					}
				}
				Pages.GoTo(End + 20);
				Pages.MakeRoom(static_cast<double>(Paper.LinesOf(Document.Title, Look.InPrimary(Look.Shape.TitleSize), Look.Inside).size()) * Step(Look.InPrimary(Look.Shape.TitleSize)));
				Pages.GoTo(Pages.WriteLines({Document.Title}, Look.Side, Pages.Down(), Look.Inside, Look.InPrimary(Look.Shape.TitleSize)) + 10);
			}

			// Short ones side by side; one with a lot to say stands below them as a text, which can go on over the pages.
			void DrawFacts(const FPart& Part)
			{
				const size_t MostBeside = std::clamp<size_t>(static_cast<size_t>(Look.Inside / 80), 1, 4);
				std::vector<FFact> Facts;
				std::vector<FPart> Texts;
				for (const FFact& Fact : Part.Facts)
				{
					// untested (> as >=): a fact exactly a third of the page high stands well either way
					if (static_cast<double>(Paper.LinesOf(Fact.Value, Look.Plain, Look.Inside / static_cast<double>(MostBeside) - 12).size()) * Step(Look.Plain) > (Pages.Bottom() - Pages.Top()) / 3)
					{
						Texts.push_back({FPart::EKind::Words, Fact.Label, Fact.Value, {}, {}, {}});
					}
					else
					{
						Facts.push_back(Fact);
					}
				}
				DrawFactRows(Facts, MostBeside);
				for (const FPart& Text : Texts)
				{
					DrawWords(Text);
				}
			}

			void DrawFactRows(const std::vector<FFact>& Facts, size_t MostBeside)
			{
				for (size_t First = 0; First < Facts.size(); First += MostBeside)
				{
					const size_t Beside = std::min(MostBeside, Facts.size() - First);
					const double Wide = Look.Inside / static_cast<double>(Beside);
					double Deep = 0;
					for (size_t Index = 0; Index < Beside; ++Index)
					{
						Deep = std::max(Deep, static_cast<double>(Paper.LinesOf(Facts[First + Index].Value, Look.Plain, Wide - 12).size()) * Step(Look.Plain));
					}
					Deep += Step(Look.Small);
					Pages.MakeRoom(Deep + 12);
					for (size_t Index = 0; Index < Beside; ++Index)
					{
						const FFact& Fact = Facts[First + Index];
						const double FromLeft = Look.Side + Wide * static_cast<double>(Index) + (Look.Shape.bFrames ? 6 : 0);
						Pages.WriteAt(Fact.Label, FromLeft, Pages.Down(), {8, true, Look.Shape.bStripes || Look.Shape.bBand ? Look.Primary : Quiet});
						Pages.WriteLines({Fact.Value}, FromLeft, Pages.Down() + Step(Look.Small), Wide - 12, Look.Plain);
					}
					if (Look.Shape.bFrames)
					{
						Pages.Frame(Look.Side, Pages.Down() - 5, Look.Inside, Deep + 10);
					}
					Pages.MoveDown(Deep + 14);
				}
			}

			void DrawTotals(const FPart& Part)
			{
				const double Wide = Look.Inside * 0.45, FromLeft = Look.Right - Wide;
				Pages.MakeRoom(static_cast<double>(Part.Facts.size()) * (Step(Look.Plain) + 6) + 10);
				for (size_t Index = 0; Index < Part.Facts.size(); ++Index)
				{
					const bool bLast = Index + 1 == Part.Facts.size();
					const FTextStyle Style = !bLast ? Look.Plain : Look.Shape.bBand ? FTextStyle{11, true, Look.OnPrimary()}
					                                                                : Look.InPrimary(11);
					const double Deep = Step(Style) + 6;
					Pages.MakeRoom(Deep);
					if (bLast && Look.Shape.bBand)
					{
						Paper.FillBox(FromLeft, Pages.Down(), Wide, Deep, Look.Primary);
					}
					else if (bLast)
					{
						Paper.DrawLine(FromLeft, Pages.Down(), Look.Right, Pages.Down(), 1, Look.Primary);
					}
					Pages.WriteAt(Part.Facts[Index].Label, FromLeft + 7, Pages.Down() + 3, Style);
					Pages.WriteAt(Part.Facts[Index].Value, Look.Right - 7, Pages.Down() + 3, Style, true);
					Pages.MoveDown(Deep);
				}
				Pages.MoveDown(16);
			}

			void DrawWords(const FPart& Part)
			{
				if (!Part.Heading.empty())
				{
					Pages.MakeRoom(Step(Look.Bold) * 2 + 4);
					Pages.WriteAt(Part.Heading, Look.Side, Pages.Down(), Look.InPrimary(Look.Bold.Size));
					Pages.MoveDown(Step(Look.Bold) + 2);
				}
				for (const std::string& Line : Paper.LinesOf(Part.Text, Look.Plain, Look.Inside))
				{
					Pages.MakeRoom(Step(Look.Plain));
					Pages.WriteAt(Line, Look.Side, Pages.Down(), Look.Plain);
					Pages.MoveDown(Step(Look.Plain));
				}
				Pages.MoveDown(10);
			}
		};

	} // namespace

	void Draw(IPaper& Paper, const FDocument& Document, const FSender& Sender, const FLook& Look, const std::string& PageWords)
	{
		FDrawing(Paper, Document, Sender, Look).DrawAll(PageWords);
	}

} // namespace Strata::Documents
