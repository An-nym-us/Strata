// Reading a picture for a document (Paper.h). A JPEG goes into the PDF as it is, once its head is sound; a PNG is unpacked
// here: every kind but the interlaced one, which hardly anything writes.
#include "documents/Paper.h"

#include <miniz.h>

#include <algorithm>
#include <array>
#include <cstdlib>

namespace Strata::Documents
{

	namespace
	{

		constexpr uint32_t MostAcross = 4096; // points on a side: a logo on paper shows a tenth of that
		// Bytes a picture unpacks to, whatever its sides: a file of a few kilobytes can say 4096 by 4096 points of 8 bytes
		// each, some 130 MB unpacked on every print (O10). 2048 by 2048 points of four colours fit.
		constexpr size_t MostUnpacked = size_t(32) << 20;

		uint32_t NumberAt(std::string_view Bytes, size_t At, size_t Size)
		{
			uint32_t Out = 0;
			for (size_t Index = 0; Index < Size; ++Index)
			{
				Out = Out << 8 | static_cast<uint8_t>(Bytes[At + Index]);
			}
			return Out;
		}

		struct FPng
		{
			uint32_t Width = 0, Height = 0, Bits = 0, Kind = 0;
			std::string_view Palette, PaletteCover;
			std::string Packed;

			bool HasCover() const
			{
				return Kind == 4 || Kind == 6 || !PaletteCover.empty();
			}
			// Values to a point, by the kind: grey, colours, a number in the palette, and grey or colours with a cover.
			uint32_t Values() const
			{
				static constexpr std::array<uint32_t, 7> ByKind{1, 0, 3, 1, 2, 0, 4};
				return Kind < ByKind.size() ? ByKind[Kind] : 0;
			}
			size_t RowBytes() const
			{
				return (static_cast<size_t>(Width) * Bits * Values() + 7) / 8;
			}
			bool IsSound() const
			{
				const bool bBits = Bits == 8 || (Bits == 16 && Kind != 3) || ((Bits == 1 || Bits == 2 || Bits == 4) && (Kind == 0 || Kind == 3));
				return Width > 0 && Height > 0 && Width <= MostAcross && Height <= MostAcross && Values() > 0 && bBits && (Kind != 3 || Palette.size() >= 3) &&
				       (RowBytes() + 1) * Height <= MostUnpacked;
			}
		};

		// The parts of the file: what it is, its colours, and what is packed.
		std::optional<FPng> ReadParts(std::string_view Bytes)
		{
			FPng Out;
			for (size_t At = 8; At + 12 <= Bytes.size();)
			{
				const size_t Size = NumberAt(Bytes, At, 4);
				if (Size > Bytes.size() - At - 12)
				{
					return std::nullopt;
				}
				const std::string_view Name = Bytes.substr(At + 4, 4), Held = Bytes.substr(At + 8, Size);
				if (Name == "IHDR" && Size == 13)
				{
					Out.Width = NumberAt(Held, 0, 4);
					Out.Height = NumberAt(Held, 4, 4);
					Out.Bits = NumberAt(Held, 8, 1);
					Out.Kind = NumberAt(Held, 9, 1);
					if (Held[12] != 0)
					{
						return std::nullopt; // interlaced
					}
				}
				else if (Name == "PLTE")
				{
					Out.Palette = Held;
				}
				else if (Name == "tRNS" && Out.Kind == 3)
				{
					Out.PaletteCover = Held;
				}
				else if (Name == "IDAT")
				{
					Out.Packed += Held;
				}
				At += Size + 12;
			}
			return Out.IsSound() ? std::optional(std::move(Out)) : std::nullopt;
		}

		// Of three neighbours the one nearest to left + above - corner, as the PNG standard has it.
		int Nearest(int Left, int Above, int Corner)
		{
			const int ByLeft = std::abs(Above - Corner), ByAbove = std::abs(Left - Corner), ByCorner = std::abs(Left + Above - 2 * Corner);
			return ByLeft <= ByAbove && ByLeft <= ByCorner ? Left : ByAbove <= ByCorner ? Above
			                                                                            : Corner;
		}

		// Each row says how it was foretold from its neighbours, and holds the difference: puts the values back in place.
		bool Restore(std::string& Rows, size_t RowBytes, size_t PointBytes)
		{
			const auto At = [&](size_t Index)
			{ return static_cast<int>(static_cast<uint8_t>(Rows[Index])); };
			for (size_t Start = 0; Start < Rows.size(); Start += RowBytes + 1)
			{
				const int Way = At(Start);
				if (Way > 4)
				{
					return false;
				}
				for (size_t Byte = 1; Byte <= RowBytes; ++Byte)
				{
					const size_t Here = Start + Byte;
					const bool bLeft = Byte > PointBytes, bAbove = Start > 0;
					const int Left = bLeft ? At(Here - PointBytes) : 0, Above = bAbove ? At(Here - RowBytes - 1) : 0, Corner = bLeft && bAbove ? At(Here - RowBytes - 1 - PointBytes) : 0;
					const std::array<int, 5> Foretold{0, Left, Above, (Left + Above) / 2, Nearest(Left, Above, Corner)};
					Rows[Here] = static_cast<char>(At(Here) + Foretold[static_cast<size_t>(Way)]);
				}
			}
			return true;
		}

		// One value of a row, as a byte; a palette's number as it is.
		uint8_t ValueAt(const FPng& Png, std::string_view Row, size_t Index)
		{
			if (Png.Bits == 16)
			{
				return static_cast<uint8_t>(Row[Index * 2]); // the high byte
			}
			const uint32_t Most = (1u << Png.Bits) - 1;
			const uint32_t Value = static_cast<uint8_t>(Row[Index * Png.Bits / 8]) >> (8 - Png.Bits - Index * Png.Bits % 8) & Most;
			return static_cast<uint8_t>(Png.Kind == 3 ? Value : Value * 255 / Most);
		}

		void AddPoint(const FPng& Png, std::string_view Row, size_t Column, FPicture& Out)
		{
			const size_t First = Column * Png.Values();
			if (Png.Kind == 3)
			{
				const size_t Number = ValueAt(Png, Row, First);
				const std::string_view Color = Number * 3 + 3 <= Png.Palette.size() ? Png.Palette.substr(Number * 3, 3) : std::string_view("\0\0\0", 3);
				Out.Colors += Color;
				if (Png.HasCover())
				{
					Out.Cover += Number < Png.PaletteCover.size() ? Png.PaletteCover[Number] : '\xFF';
				}
				return;
			}
			const bool bColors = Png.Values() >= 3;
			for (size_t Part = 0; Part < 3; ++Part)
			{
				Out.Colors += static_cast<char>(ValueAt(Png, Row, First + (bColors ? Part : 0)));
			}
			if (Png.HasCover())
			{
				Out.Cover += static_cast<char>(ValueAt(Png, Row, First + Png.Values() - 1));
			}
		}

		// review: a file a stranger may have made is taken apart here; every size is checked before it is used
		std::optional<FPicture> ReadPng(std::string_view Bytes)
		{
			const std::optional<FPng> Png = ReadParts(Bytes);
			if (!Png)
			{
				return std::nullopt;
			}
			const size_t RowBytes = Png->RowBytes();
			std::string Rows((RowBytes + 1) * Png->Height, '\0');
			const size_t Unpacked = tinfl_decompress_mem_to_mem(Rows.data(), Rows.size(), Png->Packed.data(), Png->Packed.size(), TINFL_FLAG_PARSE_ZLIB_HEADER);
			if (Unpacked != Rows.size() || !Restore(Rows, RowBytes, std::max<size_t>(1, Png->Values() * Png->Bits / 8)))
			{
				return std::nullopt;
			}
			FPicture Out;
			Out.Width = Png->Width;
			Out.Height = Png->Height;
			for (size_t Row = 0; Row < Png->Height; ++Row)
			{
				const std::string_view Values = std::string_view(Rows).substr(Row * (RowBytes + 1) + 1, RowBytes);
				for (size_t Column = 0; Column < Png->Width; ++Column)
				{
					AddPoint(*Png, Values, Column, Out);
				}
			}
			return Out;
		}

		// A JPEG's parts each begin with a mark and their size; one of them says how large the picture is.
		std::optional<FPicture> ReadJpeg(std::string_view Bytes)
		{
			for (size_t At = 2; At + 10 <= Bytes.size();)
			{
				const uint32_t Mark = NumberAt(Bytes, At, 2), Size = NumberAt(Bytes, At + 2, 2);
				if (Mark == 0xFFC0 || Mark == 0xFFC1 || Mark == 0xFFC2)
				{
					FPicture Out;
					Out.Height = NumberAt(Bytes, At + 5, 2);
					Out.Width = NumberAt(Bytes, At + 7, 2);
					const uint32_t Values = NumberAt(Bytes, At + 9, 1);
					Out.Jpeg = Bytes;
					const bool bSound = NumberAt(Bytes, At + 4, 1) == 8 && Out.Width > 0 && Out.Height > 0 && (Values == 1 || Values == 3 || Values == 4);
					return bSound ? std::optional(std::move(Out)) : std::nullopt;
				}
				if (Mark >> 8 != 0xFF)
				{ // a part that says it is shorter than its own size leads to a next mark inside that size, which begins with no 0xFF
					return std::nullopt;
				}
				At += 2 + Size;
			}
			return std::nullopt;
		}

	} // namespace

	std::optional<FPicture> ReadPicture(std::string_view Bytes)
	{
		return Bytes.starts_with("\x89PNG\r\n\x1a\n") ? ReadPng(Bytes) : Bytes.starts_with("\xFF\xD8") ? ReadJpeg(Bytes)
		                                                                                               : std::nullopt;
	}

} // namespace Strata::Documents
