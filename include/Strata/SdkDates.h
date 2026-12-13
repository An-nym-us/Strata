// Strata/SdkDates.h
//
// Dates and times, as apps see them (part of Strata/Sdk.h).
#pragma once

#include "SdkText.h"

namespace Strata
{

	// ---- dates and times -------------------------------------------------------

	namespace Detail
	{
		// Days since 1970-01-01 for a calendar date, and back.
		constexpr int64_t DaysFromCivil(int64_t Year, unsigned Month, unsigned Day)
		{
			Year -= Month <= 2;
			const int64_t Era = (Year >= 0 ? Year : Year - 399) / 400;
			const unsigned YearOfEra = static_cast<unsigned>(Year - Era * 400);
			const unsigned DayOfYear = (153 * (Month > 2 ? Month - 3 : Month + 9) + 2) / 5 + Day - 1;
			const unsigned DayOfEra = YearOfEra * 365 + YearOfEra / 4 - YearOfEra / 100 + DayOfYear;
			return Era * 146097 + static_cast<int64_t>(DayOfEra) - 719468;
		}
		constexpr void CivilFromDays(int64_t Days, int& Year, int& Month, int& Day)
		{
			Days += 719468;
			const int64_t Era = (Days >= 0 ? Days : Days - 146096) / 146097;
			const unsigned DayOfEra = static_cast<unsigned>(Days - Era * 146097);
			const unsigned YearOfEra = (DayOfEra - DayOfEra / 1460 + DayOfEra / 36524 - DayOfEra / 146096) / 365;
			const unsigned DayOfYear = DayOfEra - (365 * YearOfEra + YearOfEra / 4 - YearOfEra / 100);
			const unsigned Shifted = (5 * DayOfYear + 2) / 153;
			Day = static_cast<int>(DayOfYear - (153 * Shifted + 2) / 5 + 1);
			Month = static_cast<int>(Shifted < 10 ? Shifted + 3 : Shifted - 9);
			Year = static_cast<int>(static_cast<int64_t>(YearOfEra) + Era * 400 + (Month <= 2 ? 1 : 0));
		}
		// Reads the one character `Sign` at `At`; false if another, or none, is there.
		inline bool ReadSign(std::string_view Text, size_t& At, char Sign)
		{
			if (At >= Text.size() || Text[At] != Sign)
			{
				return false;
			}
			++At;
			return true;
		}
		// Reads exactly `Digits` digits at `At`; false if they are not there.
		inline bool ReadDigits(std::string_view Text, size_t& At, size_t Digits, int& Out)
		{
			if (At + Digits > Text.size())
			{
				return false;
			}
			Out = 0;
			for (size_t Index = 0; Index < Digits; ++Index)
			{
				const char Ch = Text[At + Index];
				if (Ch < '0' || Ch > '9')
				{
					return false;
				}
				Out = Out * 10 + (Ch - '0');
			}
			At += Digits;
			return true;
		}
		inline void PutDigits(std::string& Out, int64_t Number, int Digits)
		{
			char Buf[12];
			for (int Index = Digits; Index-- > 0;)
			{
				Buf[Index] = static_cast<char>('0' + Number % 10);
				Number /= 10;
			}
			Out.append(Buf, static_cast<size_t>(Digits));
		}
		constexpr int64_t MicrosPerDay = 86400000000LL;
	} // namespace Detail

	// A number kept to so many decimals, halves away from zero: RoundDigits(2.675, 2)
	// is 2.68. 2.675 is held as a hair under it, so the value is nudged by its last
	// bit first, as Odoo does.
	inline double RoundDigits(double Value, int Digits)
	{
		if (Value == 0 || Digits < 0 || Digits > 15)
		{
			return Value;
		}
		static constexpr double Powers[] = {1e0, 1e1, 1e2, 1e3, 1e4, 1e5, 1e6, 1e7, 1e8, 1e9, 1e10, 1e11, 1e12, 1e13, 1e14, 1e15};
		double Scaled = Value * Powers[Digits];
		Scaled += std::copysign(std::ldexp(1.0, std::ilogb(Scaled) - 52), Scaled);
		return std::round(Scaled) / Powers[Digits];
	}
	// The same, to the nearest multiple of `Rounding`: 0.01 for cents, 0.05 for five-cent steps, 1 for whole units.
	inline double RoundTo(double Value, double Rounding)
	{
		if (Value == 0 || !(Rounding > 0))
		{
			return Value;
		}
		const double Inverse = 1 / Rounding;
		if (Inverse >= 1 && Inverse <= 1e15 && std::fabs(Inverse - std::round(Inverse)) < 1e-9 * Inverse)
		{ // so many steps to the unit: dividing by a whole number keeps 12.35 exactly 12.35
			double Scaled = Value * std::round(Inverse);
			Scaled += std::copysign(std::ldexp(1.0, std::ilogb(Scaled) - 52), Scaled);
			return std::round(Scaled) / std::round(Inverse);
		}
		double Steps = Value / Rounding;
		Steps += std::copysign(std::ldexp(1.0, std::ilogb(Steps) - 52), Steps);
		return std::round(Steps) * Rounding;
	}

	// A calendar date: what a Date field holds.
	struct FDateValue
	{
		int64_t Days = 0; // since 1970-01-01

		static FDateValue Of(int Year, int Month, int Day)
		{
			return FDateValue{Detail::DaysFromCivil(Year, static_cast<unsigned>(Month), static_cast<unsigned>(Day))};
		}
		// Today's date, in UTC.
		static FDateValue Today()
		{
			const int64_t Seconds = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
			return FDateValue{Seconds >= 0 ? Seconds / 86400 : -((-Seconds + 86399) / 86400)};
		}
		int Year() const
		{
			int Y, M, D;
			Detail::CivilFromDays(Days, Y, M, D);
			return Y;
		}
		int Month() const
		{
			int Y, M, D;
			Detail::CivilFromDays(Days, Y, M, D);
			return M;
		}
		int Day() const
		{
			int Y, M, D;
			Detail::CivilFromDays(Days, Y, M, D);
			return D;
		}
		// As Odoo writes it: "2026-12-31".
		std::string ToString() const
		{
			int Y, M, D;
			Detail::CivilFromDays(Days, Y, M, D);
			std::string Out;
			if (Y < 0)
			{
				Out += '-';
				Y = -Y;
			}
			Detail::PutDigits(Out, Y, 4);
			Out += '-';
			Detail::PutDigits(Out, M, 2);
			Out += '-';
			Detail::PutDigits(Out, D, 2);
			return Out;
		}
		// Reads "2026-12-31"; false if the text is not a date that exists.
		static bool Parse(std::string_view Text, FDateValue& Out)
		{
			size_t At = 0;
			int Y = 0, M = 0, D = 0;
			if (!Detail::ReadDigits(Text, At, 4, Y) || !Detail::ReadSign(Text, At, '-') || !Detail::ReadDigits(Text, At, 2, M) || !Detail::ReadSign(Text, At, '-') || !Detail::ReadDigits(Text, At, 2, D) || At != Text.size() || M < 1 || M > 12 || D < 1) // untested (without "M < 1"; without "M > 12"; without "D < 1"): the day made of them is then another, and refused below
			{
				return false;
			}
			const FDateValue Made = Of(Y, M, D);
			if (Made.Month() != M || Made.Day() != D)
			{
				return false; // such as the 31st of a month with 30 days
			}
			Out = Made;
			return true;
		}
		FDateValue operator+(int64_t More) const
		{
			return FDateValue{Days + More};
		}
		FDateValue operator-(int64_t Fewer) const
		{
			return FDateValue{Days - Fewer};
		}
		// The number of days from `Other` to this date.
		int64_t operator-(FDateValue Other) const
		{
			return Days - Other.Days;
		}
		auto operator<=>(const FDateValue&) const = default;
	};

	// A point in time, to the microsecond: what a Datetime field holds. It is kept in UTC, as Odoo keeps it.
	struct FDatetimeValue
	{
		int64_t Micros = 0; // since 1970-01-01 00:00:00 UTC

		static FDatetimeValue Now()
		{
			return FDatetimeValue{std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::system_clock::now().time_since_epoch()).count()};
		}
		static FDatetimeValue Of(int Year, int Month, int Day, int Hour = 0, int Minute = 0, int Second = 0)
		{
			return FDatetimeValue{FDateValue::Of(Year, Month, Day).Days * Detail::MicrosPerDay + (Hour * 3600LL + Minute * 60LL + Second) * 1000000LL};
		}
		FDateValue Date() const
		{
			return FDateValue{Micros >= 0 ? Micros / Detail::MicrosPerDay : -((-Micros + Detail::MicrosPerDay - 1) / Detail::MicrosPerDay)};
		}
		// As Odoo writes it: "2026-12-31 23:59:59", with the fraction of a second after it when there is one.
		std::string ToString() const
		{
			const FDateValue Day = Date();
			int64_t Rest = Micros - Day.Days * Detail::MicrosPerDay;
			std::string Out = Day.ToString();
			Out += ' ';
			Detail::PutDigits(Out, Rest / 3600000000LL, 2);
			Out += ':';
			Detail::PutDigits(Out, Rest / 60000000LL % 60, 2);
			Out += ':';
			Detail::PutDigits(Out, Rest / 1000000LL % 60, 2);
			if (Rest % 1000000LL)
			{
				Out += '.';
				Detail::PutDigits(Out, Rest % 1000000LL, 6);
			}
			return Out;
		}
		// Reads "2026-12-31 23:59:59", "2026-12-31T23:59:59.25", or a date alone (midnight).
		static bool Parse(std::string_view Text, FDatetimeValue& Out)
		{
			FDateValue Day;
			if (Text.size() < 10 || !FDateValue::Parse(Text.substr(0, 10), Day))
			{
				return false;
			}
			int64_t Micros = Day.Days * Detail::MicrosPerDay;
			if (Text.size() > 10)
			{
				size_t At = 11;
				int H = 0, M = 0, S = 0;
				if ((Text[10] != ' ' && Text[10] != 'T') || !Detail::ReadDigits(Text, At, 2, H) || !Detail::ReadSign(Text, At, ':') ||
				    !Detail::ReadDigits(Text, At, 2, M) || H > 23 || M > 59)
				{
					return false;
				}
				if (At < Text.size())
				{
					if (!Detail::ReadSign(Text, At, ':') || !Detail::ReadDigits(Text, At, 2, S) || S > 59)
					{
						return false;
					}
				}
				Micros += (H * 3600LL + M * 60LL + S) * 1000000LL;
				if (At < Text.size() && Text[At] == '.')
				{
					int64_t Scale = 100000;
					for (++At; At < Text.size() && Text[At] >= '0' && Text[At] <= '9'; ++At, Scale /= 10)
					{
						Micros += (Text[At] - '0') * Scale;
					}
				}
				if (At < Text.size() && Text[At] == 'Z')
				{
					++At;
				}
				if (At != Text.size())
				{
					return false;
				}
			}
			Out = FDatetimeValue{Micros};
			return true;
		}
		FDatetimeValue AddSeconds(double Seconds) const
		{
			return FDatetimeValue{Micros + static_cast<int64_t>(Seconds * 1e6)};
		}
		FDatetimeValue AddDays(double Count) const
		{
			return FDatetimeValue{Micros + static_cast<int64_t>(Count * static_cast<double>(Detail::MicrosPerDay))};
		}
		// The seconds from `Other` to this moment.
		double operator-(FDatetimeValue Other) const
		{
			return static_cast<double>(Micros - Other.Micros) / 1e6;
		}
		auto operator<=>(const FDatetimeValue&) const = default;
	};
	inline FDateValue Today()
	{
		return FDateValue::Today();
	}
	inline FDatetimeValue Now()
	{
		return FDatetimeValue::Now();
	}

} // namespace Strata
