// Strata/Sdk.h
//
// The app author's C++ layer. Header-only and compiled into each app, so none
// of these types ever cross a binary boundary: everything is translated to the
// plain C contract in Abi.h at the edge.
#pragma once

#include <algorithm>
#include <chrono>
#include <cmath>
#include <unordered_set>

#include "Abi.h"

#include <cstdio>
#include <cstring>
#include <deque>
#include <initializer_list>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace Strata
{

	inline const st_host_api* GApi = nullptr;

	// ---- texts people read, the way Unreal does them ---------------------------
	//
	//   #define LOCTEXT_NAMESPACE "Sale"
	//   ...
	//   throw FError(LOCTEXT("OverLimit", "The order is over the customer's credit limit"));
	//   FLocText::Format(LOCTEXT("LineCount", "Order {0} has {1} lines"), Name, Count)
	//
	// The text written in the code is the source, and what shows when there is
	// nothing better. A language is one table: the file i18n/fr.po in the app's
	// folder gives its text for each namespace and key. When the source has changed
	// since it was translated, the source shows until the table catches up.
	// The language is the context value "lang" of the work being done.
	class FLocText
	{
		const char* Namespace = "";
		const char* Key = "";
		const char* Source = "";

		template <class T>
		static std::string Piece(const T& Value)
		{
			if constexpr (std::is_same_v<T, FLocText>)
			{
				return Value.ToString();
			}
			else if constexpr (std::is_convertible_v<const T&, std::string_view>)
			{
				return std::string(std::string_view(Value));
			}
			else if constexpr (std::is_floating_point_v<T>)
			{
				char Buffer[40];
				std::snprintf(Buffer, sizeof(Buffer), "%.15g", static_cast<double>(Value));
				return Buffer;
			}
			else
			{
				return std::to_string(Value);
			}
		}

	public:
		constexpr FLocText() = default;
		constexpr FLocText(const char* InNamespace, const char* InKey, const char* InSource)
			: Namespace(InNamespace), Key(InKey), Source(InSource)
		{
		}
		// The text in the language of the work being done.
		std::string ToString() const
		{
			const st_str Text = GApi->translate(nullptr, Namespace, std::strlen(Namespace), Key, std::strlen(Key), Source, std::strlen(Source));
			return std::string(Text.ptr, static_cast<size_t>(Text.len));
		}
		constexpr const char* GetNamespace() const
		{
			return Namespace;
		}
		constexpr const char* GetKey() const
		{
			return Key;
		}
		constexpr const char* GetSource() const
		{
			return Source;
		}
		// Puts values where the text has {0}, {1}, ...: texts, numbers or other FTexts.
		template <class... A>
		static std::string Format(const FLocText& Pattern, const A&... Args)
		{
			const std::string Pieces[] = {std::string(), Piece(Args)...};
			const std::string Text = Pattern.ToString();
			std::string Out;
			for (size_t At = 0; At < Text.size(); ++At)
			{
				const size_t Close = Text[At] == '{' ? Text.find('}', At) : std::string::npos;
				if (Close != std::string::npos && Close > At + 1 && Close - At <= 3)
				{
					size_t Index = 0;
					bool bNumber = true;
					for (size_t Digit = At + 1; Digit < Close; ++Digit)
					{
						bNumber = bNumber && Text[Digit] >= '0' && Text[Digit] <= '9';
						Index = Index * 10 + static_cast<size_t>(Text[Digit] - '0');
					}
					if (bNumber && Index < sizeof...(Args))
					{
						Out += Pieces[Index + 1];
						At = Close;
						continue;
					}
				}
				Out += Text[At];
			}
			return Out;
		}
	};

	struct FError : std::runtime_error
	{
		using std::runtime_error::runtime_error;
		// An error people read: thrown in the language of the work being done.
		explicit FError(const FLocText& Text)
			: std::runtime_error(Text.ToString())
		{
		}
	};
	// Odoo's AccessError: the user may not do this (CheckAccess, the rights of their roles). It keeps
	// its kind across the host and back, through any number of methods.
	struct FAccessError : FError
	{
		using FError::FError;
	};

	// An exception that was not a refusal (std::out_of_range, a JSON library's own error, anything
	// not an FError: a bug) on its way through the host's plain-C interface, which carries errors as
	// text. It is an FError, so code that handles errors goes on as before; a test or a fuzz target
	// catches it first to tell a bug from a refusal.
	struct FFault : FError
	{
		using FError::FError;
	};

	class FRecordset;
	class FVals;
	class FDomain;
	class FEnv;
	template <class Sig>
	struct TMethod;
	template <class Sig>
	struct TCall;

	namespace Detail
	{

		// Every Field/Method/Name key in a binary links itself here and is bound to
		// host ids once, when the binary's app is defined.
		struct FKey
		{
			FKey* Next;
			virtual void Bind() = 0;
			FKey();

		protected:
			virtual ~FKey();
		};
		inline FKey*& KeyHead()
		{
			static FKey* Head = nullptr;
			return Head;
		}
		inline FKey::FKey()
			: Next(KeyHead())
		{
			KeyHead() = this;
		}
		// A key that goes away (one declared inside a function, say) leaves the list.
		inline FKey::~FKey()
		{
			for (FKey** Link = &KeyHead(); *Link; Link = &(*Link)->Next)
			{
				if (*Link == this)
				{
					*Link = Next;
					break;
				}
			}
		}
		inline void BindKeys()
		{
			for (FKey* Key = KeyHead(); Key; Key = Key->Next)
			{
				Key->Bind();
			}
		}

		inline st_name Intern(std::string_view Text)
		{
			return GApi->intern(Text.data(), Text.size());
		}
		inline std::string NameStr(st_name Name)
		{
			st_str Text = GApi->name_str(Name);
			return std::string(Text.ptr, static_cast<size_t>(Text.len));
		}
		inline void SetError(st_env* Env, std::string_view Message, uint32_t Kind = ST_ERROR_REFUSAL)
		{
			GApi->set_error(Env, Kind, Message.data(), Message.size());
		}
		// Whether the work in this environment has an error waiting. It is kept on the plain
		// environment, which a sudo twin points to, so either one can be asked.
		inline bool Failed(const st_env* Env)
		{
			return Env->main->error != 0;
		}
		// A bug rather than a refusal: anything but an FError, or an FFault passed on (null: not even an std::exception).
		inline bool IsFault(const std::exception* Problem)
		{
			return !Problem || !dynamic_cast<const FError*>(Problem) || dynamic_cast<const FFault*>(Problem);
		}
		// The st_error_kind of a caught exception (null: not even an std::exception).
		inline uint32_t KindOf(const std::exception* Problem)
		{
			return IsFault(Problem) ? ST_ERROR_FAULT : dynamic_cast<const FAccessError*>(Problem) ? ST_ERROR_ACCESS
			                                                                                      : ST_ERROR_REFUSAL;
		}
		// Throws an error of this kind: what a pending error is thrown again as.
		[[noreturn]] inline void Throw(uint32_t Kind, const std::string& Message)
		{
			if (Kind == ST_ERROR_FAULT)
			{
				throw FFault(Message);
			}
			if (Kind == ST_ERROR_ACCESS)
			{
				throw FAccessError(Message);
			}
			throw FError(Message);
		}
		// Turns a caught exception into the environment's pending error, with its kind.
		inline void Fail(st_env* Env, const std::exception* Problem)
		{
			SetError(Env, Problem ? Problem->what() : "unknown error", KindOf(Problem));
		}
		// Throws the pending error again, as the kind it was left as, and clears it.
		[[noreturn]] inline void Raise(st_env* Env)
		{
			st_str Message = GApi->get_error(Env);
			std::string Msg(Message.ptr, static_cast<size_t>(Message.len));
			const uint32_t Kind = Env->main->error;
			GApi->clear_error(Env);
			Throw(Kind, Msg);
		}

	} // namespace Detail

	// A name bound once, for model and event names used on hot paths.
	struct FName : Detail::FKey
	{
		const char* Text;
		st_name Id = 0;
		explicit FName(const char* Str)
			: Text(Str)
		{
		}
		void Bind() override
		{
			Id = Detail::Intern(Text);
		}
	};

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

	// ---- dynamic value ---------------------------------------------------------

	struct FValue
	{
		st_value Raw{};
		FValue() = default;
		FValue(st_value Value)
			: Raw(Value)
		{
		}
		FValue(bool bValue)
		{
			Raw.type = ST_BOOL;
			Raw.u.i = bValue ? 1 : 0;
		}
		FValue(int Index)
		{
			Raw.type = ST_INT;
			Raw.u.i = Index;
		}
		FValue(int64_t Index)
		{
			Raw.type = ST_INT;
			Raw.u.i = Index;
		}
		FValue(double Value)
		{
			Raw.type = ST_FLOAT;
			Raw.u.f = Value;
		}
		FValue(std::string_view Text)
		{
			Raw.type = ST_STR;
			Raw.len = static_cast<uint32_t>(Text.size());
			Raw.u.s = Text.data();
		}
		FValue(const char* Text)
			: FValue(std::string_view(Text))
		{
		}
		FValue(const std::string& Text)
			: FValue(std::string_view(Text))
		{
		}
		FValue(FDateValue Date)
		{
			Raw.type = ST_DATE;
			Raw.u.i = Date.Days;
		}
		FValue(FDatetimeValue Moment)
		{
			Raw.type = ST_DATETIME;
			Raw.u.i = Moment.Micros;
		}
		// Any bytes, for a Binary field. They are not copied here.
		static FValue Bytes(std::string_view Data)
		{
			FValue Result(Data);
			Result.Raw.type = ST_BYTES;
			return Result;
		}
		static FValue Ref(st_id Id)
		{
			FValue Result;
			Result.Raw.type = ST_REF;
			Result.Raw.u.i = Id;
			return Result;
		}
		// Values for to-many fields. Ids() replaces the links, Link() adds, Unlink() removes.
		// The list is not copied here: pass the value on (into vals) before the list goes away.
		static FValue Ids(const st_id* Ids, uint32_t Count, uint32_t Type = ST_IDS)
		{
			FValue Result;
			Result.Raw.type = Type;
			Result.Raw.len = Count;
			Result.Raw.u.ids = Ids;
			return Result;
		}
		static FValue Ids(std::initializer_list<st_id> List)
		{
			return Ids(List.begin(), static_cast<uint32_t>(List.size()));
		}
		static FValue Ids(const std::vector<st_id>& List)
		{
			return Ids(List.data(), static_cast<uint32_t>(List.size()));
		}
		static FValue Ids(const FRecordset& Records);
		static FValue Link(const FRecordset& Records);
		static FValue Unlink(const FRecordset& Records);
		bool IsIds() const
		{
			return Raw.type == ST_IDS || Raw.type == ST_IDS_ADD || Raw.type == ST_IDS_REMOVE;
		}
		uint32_t Count() const
		{
			return IsIds() ? Raw.len : 0;
		}
		st_id IdAt(uint32_t Index) const
		{
			return Raw.u.ids[Index];
		}
		bool IsNull() const
		{
			return Raw.type == ST_NULL;
		}
		bool IsText() const
		{
			return Raw.type == ST_STR || Raw.type == ST_BYTES;
		}
		bool AsBool() const
		{
			return Raw.type == ST_FLOAT ? Raw.u.f != 0 : AsInt() != 0;
		}
		int64_t AsInt() const
		{
			switch (Raw.type)
			{
				case ST_FLOAT:
					return static_cast<int64_t>(Raw.u.f);
				case ST_BOOL:
				case ST_INT:
				case ST_REF:
				case ST_DATE:
				case ST_DATETIME:
					return Raw.u.i;
				default: // the others hold a pointer or nothing
					return 0;
			}
		}
		FDateValue AsDate() const
		{
			return Raw.type == ST_DATE ? FDateValue{Raw.u.i} : (Raw.type == ST_DATETIME ? FDatetimeValue{Raw.u.i}.Date() : FDateValue{});
		}
		FDatetimeValue AsDatetime() const
		{
			return Raw.type == ST_DATETIME ? FDatetimeValue{Raw.u.i} : (Raw.type == ST_DATE ? FDatetimeValue{Raw.u.i * Detail::MicrosPerDay} : FDatetimeValue{});
		}
		double AsFloat() const
		{
			return Raw.type == ST_FLOAT ? Raw.u.f : static_cast<double>(AsInt());
		}
		std::string_view AsStr() const
		{
			return IsText() ? std::string_view(Raw.u.s, Raw.len) : std::string_view();
		}
	};
	static_assert(sizeof(FValue) == sizeof(st_value), "Value must be layout-compatible with st_value");

	// Stand-ins for the user in a record rule's conditions, worked out for each environment the
	// rule is applied in (Odoo's user.id, user.partner_id.id, company_id and company_ids):
	//   FDomain{{"user_id", ST_EQ, Strata::UserId}}   FDomain{{"company_id", ST_IN, Strata::UserCompanies}}
	// Anywhere else (a search, a value to write) they are refused.
	inline FValue EnvRef(st_envref Which)
	{
		st_value Raw{};
		Raw.type = ST_ENVREF;
		Raw.u.i = Which;
		return FValue(Raw);
	}
	inline const FValue UserId = EnvRef(ST_ENVREF_USER);
	inline const FValue UserPartner = EnvRef(ST_ENVREF_PARTNER);
	inline const FValue UserCompany = EnvRef(ST_ENVREF_COMPANY);
	// A list: with ST_IN or ST_NOT_IN, or with ST_PARENT_OF for those companies and every one above them.
	inline const FValue UserCompanies = EnvRef(ST_ENVREF_COMPANIES);

	// What may be done to records, for CheckAccess and record rules (Odoo's perm_read, ...).
	enum class EPerm : uint32_t
	{
		Read = ST_PERM_READ,
		Write = ST_PERM_WRITE,
		Create = ST_PERM_CREATE,
		Unlink = ST_PERM_UNLINK,
		All = ST_PERM_ALL
	};
	constexpr EPerm operator|(EPerm Left, EPerm Right)
	{
		return static_cast<EPerm>(static_cast<uint32_t>(Left) | static_cast<uint32_t>(Right));
	}

	// ---- typed field handles ---------------------------------------------------

	namespace Detail
	{
		template <class T>
		struct TCellCodec;
		template <>
		struct TCellCodec<bool>
		{
			static bool Ok(uint32_t Type)
			{
				return Type == ST_F_BOOL;
			}
			static bool Get(st_cell Cell)
			{
				return Cell.i != 0;
			}
			static bool Val(const st_value& Value)
			{
				return FValue(Value).AsBool();
			}
		};
		template <>
		struct TCellCodec<int64_t>
		{
			static bool Ok(uint32_t Type)
			{
				return Type == ST_F_INT || Type == ST_F_MANY2ONE || Type == ST_F_BOOL;
			}
			static int64_t Get(st_cell Cell)
			{
				return Cell.i;
			}
			static int64_t Val(const st_value& Value)
			{
				return FValue(Value).AsInt();
			}
		};
		template <>
		struct TCellCodec<double>
		{
			static bool Ok(uint32_t Type)
			{
				return Type == ST_F_FLOAT || Type == ST_F_MONETARY;
			}
			static double Get(st_cell Cell)
			{
				return Cell.f;
			}
			static double Val(const st_value& Value)
			{
				return FValue(Value).AsFloat();
			}
		};
		template <>
		struct TCellCodec<std::string_view>
		{
			static bool Ok(uint32_t Type)
			{
				return Type == ST_F_CHAR || Type == ST_F_TEXT || Type == ST_F_SELECTION || Type == ST_F_HTML || Type == ST_F_BINARY || Type == ST_F_JSON;
			}
			static std::string_view Get(st_cell Cell)
			{
				return Cell.p ? std::string_view(Cell.p->data, Cell.p->len) : std::string_view();
			}
			static std::string_view Val(const st_value& Value)
			{
				return FValue(Value).AsStr();
			}
		};
		template <>
		struct TCellCodec<FDateValue>
		{
			static bool Ok(uint32_t Type)
			{
				return Type == ST_F_DATE;
			}
			static FDateValue Get(st_cell Cell)
			{
				return FDateValue{Cell.i};
			}
			static FDateValue Val(const st_value& Value)
			{
				return FValue(Value).AsDate();
			}
		};
		template <>
		struct TCellCodec<FDatetimeValue>
		{
			static bool Ok(uint32_t Type)
			{
				return Type == ST_F_DATETIME;
			}
			static FDatetimeValue Get(st_cell Cell)
			{
				return FDatetimeValue{Cell.i};
			}
			static FDatetimeValue Val(const st_value& Value)
			{
				return FValue(Value).AsDatetime();
			}
		};
	} // namespace Detail

	// TField<double> CreditLimit{"credit_limit"};  T is bool, int64_t, double, std::string_view,
	// FDateValue or FDatetimeValue, or FRecordset for a many2one, one2many or many2many field read as records.
	template <class T>
	struct TField : Detail::FKey
	{
		const char* Text;
		st_name Name = 0;
		explicit TField(const char* Str)
			: Text(Str)
		{
		}
		void Bind() override
		{
			Name = Detail::Intern(Text);
		}
	};

	// ---- recordsets ------------------------------------------------------------

	namespace Detail
	{
		// How two values sort: nothing first, text by its letters, the rest as numbers.
		inline int ValueOrder(const st_value& Left, const st_value& Right)
		{
			if (Left.type == ST_NULL || Right.type == ST_NULL)
			{
				return (Left.type != ST_NULL) - (Right.type != ST_NULL);
			}
			if (Left.type == ST_STR && Right.type == ST_STR)
			{
				const int Order = std::string_view(Left.u.s, Left.len).compare(std::string_view(Right.u.s, Right.len));
				return (Order > 0) - (Order < 0);
			}
			const double First = Left.type == ST_FLOAT ? Left.u.f : static_cast<double>(Left.u.i);
			const double Second = Right.type == ST_FLOAT ? Right.u.f : static_cast<double>(Right.u.i);
			return (First > Second) - (First < Second);
		}
	} // namespace Detail

	class FRecordset
	{
		st_env* EnvPtr = nullptr;
		st_rs Rs{};

		void NeedOne() const
		{
			if (!Rs.cache || Rs.n == 0)
			{
				throw FError("expected a record, got an empty recordset");
			}
		}
		const st_field_slot* Slot(st_name Name, const char* Text) const
		{
			const st_field_slot* Fs = st_find_slot(Rs.cache->model, Name);
			if (!Fs)
			{
				throw FError("model '" + Detail::NameStr(Rs.cache->model->name) + "' has no field '" + Text + "'");
			}
			return Fs;
		}
		FRecordset Related(const st_field_slot* Fs) const
		{
			st_rs Result = GApi->rel_get(EnvPtr, Rs.cache, Rs.rows[0], Fs->slot);
			if (Detail::Failed(EnvPtr))
			{
				Detail::Raise(EnvPtr);
			}
			return FRecordset(EnvPtr, Result);
		}

	public:
		FRecordset() = default;
		FRecordset(st_env* InEnv, st_rs InRs)
			: EnvPtr(InEnv), Rs(InRs)
		{
		}

		uint32_t Num() const
		{
			return Rs.n;
		}
		bool IsEmpty() const
		{
			return Rs.n == 0;
		}
		st_id Id(uint32_t Index = 0) const
		{
			return Index < Rs.n ? Rs.cache->ids[Rs.rows[Index]] : 0;
		}
		std::vector<st_id> Ids() const
		{
			std::vector<st_id> Out(Rs.n);
			for (uint32_t Index = 0; Index < Rs.n; ++Index)
			{
				Out[Index] = Id(Index);
			}
			return Out;
		}
		FRecordset operator[](uint32_t Index) const
		{
			return FRecordset(EnvPtr, st_rs{Rs.cache, Rs.rows + Index, 1, 0});
		}
		std::string Model() const
		{
			return Detail::NameStr(Rs.cache->model->name);
		}

		struct FIterator
		{
			const FRecordset* Records;
			uint32_t Index;
			FRecordset operator*() const
			{
				return (*Records)[Index];
			}
			FIterator& operator++()
			{
				++Index;
				return *this;
			}
			bool operator!=(const FIterator& Other) const
			{
				return Index != Other.Index;
			}
		};
		FIterator begin() const
		{
			return FIterator{this, 0};
		}
		FIterator end() const
		{
			return FIterator{this, Rs.n};
		}

		// Typed read of the first record: a direct memory read when the value is loaded.
		template <class T>
		T Get(const TField<T>& Field) const
		{
			NeedOne();
			const st_field_slot* Fs = Slot(Field.Name, Field.Text);
			if (!Detail::TCellCodec<T>::Ok(Fs->type))
			{
				throw FError(std::string("field '") + Field.Text + "' is read with the wrong type");
			}
			uint32_t Row = Rs.rows[0];
			if (!(Fs->flags & ST_FF_INDIRECT))
			{
				const st_column& Col = Rs.cache->cols[Fs->slot];
				uint8_t State = Col.state[Row];
				if (State == 1)
				{
					return Detail::TCellCodec<T>::Get(Col.cells[Row]);
				}
				if (State == 2)
				{
					return T{};
				}
			}
			st_value Value{};
			if (!GApi->cell_get(EnvPtr, Rs.cache, Row, Fs->slot, &Value))
			{
				Detail::Raise(EnvPtr);
			}
			return Detail::TCellCodec<T>::Val(Value);
		}

		// The records a relational field of the first record refers to.
		FRecordset Get(const TField<FRecordset>& Field) const
		{
			NeedOne();
			return Related(Slot(Field.Name, Field.Text));
		}
		FRecordset Related(std::string_view Field) const
		{
			NeedOne();
			std::string Text(Field);
			return Related(Slot(Detail::Intern(Field), Text.c_str()));
		}

		FValue Get(std::string_view Field) const
		{
			NeedOne();
			std::string Text(Field);
			const st_field_slot* Fs = Slot(Detail::Intern(Field), Text.c_str());
			st_value Value{};
			if (!GApi->cell_get(EnvPtr, Rs.cache, Rs.rows[0], Fs->slot, &Value))
			{
				Detail::Raise(EnvPtr);
			}
			return FValue(Value);
		}

		// Sets one field of the first record. Inside the field's compute method
		// this assigns the computed value; anywhere else it writes the field.
		void Set(std::string_view Field, const FValue& Value) const
		{
			NeedOne();
			std::string Text(Field);
			const st_field_slot* Fs = Slot(Detail::Intern(Field), Text.c_str());
			if (!GApi->cell_set(EnvPtr, Rs.cache, Rs.rows[0], Fs->slot, Value.Raw))
			{
				Detail::Raise(EnvPtr);
			}
		}
		template <class T>
		void Set(const TField<T>& Field, std::type_identity_t<T> Value) const
		{
			NeedOne();
			if (!GApi->cell_set(EnvPtr, Rs.cache, Rs.rows[0], Slot(Field.Name, Field.Text)->slot, FValue(Value).Raw))
			{
				Detail::Raise(EnvPtr);
			}
		}

		// Sum of a float field over every record: a tight loop over one column.
		double Sum(const TField<double>& Field) const
		{
			if (!Rs.cache || Rs.n == 0)
			{
				return 0;
			}
			const st_field_slot* Fs = Slot(Field.Name, Field.Text);
			if (Fs->flags & ST_FF_INDIRECT)
			{
				double Acc = 0;
				for (FRecordset Record : *this)
				{
					Acc += Record.Get(Field);
				}
				return Acc;
			}
			if (!GApi->ensure_loaded(EnvPtr, Rs.cache, Fs->slot))
			{
				Detail::Raise(EnvPtr);
			}
			const st_column& Col = Rs.cache->cols[Fs->slot];
			double Acc = 0;
			for (uint32_t Index = 0; Index < Rs.n; ++Index)
			{
				const uint32_t Row = Rs.rows[Index];
				if (Col.state[Row] == 0)
				{ // not loaded: a record the user may not read, which reading one value says (or it is gone)
					st_value Value{};
					if (!GApi->cell_get(EnvPtr, Rs.cache, Row, Fs->slot, &Value))
					{
						Detail::Raise(EnvPtr);
					}
				}
				Acc += Col.cells[Row].f;
			}
			return Acc;
		}

		// ---- big tables ----

		// Many records in one go: the rows are sent to the database together, which
		// is several times faster than one create after another.
		FRecordset CreateMany(const std::vector<FVals>& Values) const;
		// Adds to a whole-number field of this one record in a single step and gives
		// the value it had. Safe when several do it at once: each gets its own number.
		int64_t Increment(std::string_view Field, int64_t By = 1) const
		{
			int64_t Before = 0;
			if (!GApi->increment(EnvPtr, Rs, Detail::Intern(Field), By, &Before))
			{
				Detail::Raise(EnvPtr);
			}
			return Before;
		}
		// Totals worked out by the database, without loading the records:
		//   Orders.ReadGroup(FDomain(), {"partner_id", "date_order:month"}, {"amount_total:sum", "__count"})
		// gives one row per group: the group's values, then the totals, in the order asked for.
		std::vector<std::vector<FValue>> ReadGroup(const FDomain& Conditions, std::initializer_list<std::string_view> GroupBy,
		                                           std::initializer_list<std::string_view> Aggregates) const;
		// Works through everything a search finds, `BatchSize` records at a time, in id
		// order. Each batch is let go when the function returns, so memory stays flat
		// however many records there are. Use the batch it is given, not records from outside.
		template <class F>
		void ForEachBatch(const FDomain& Conditions, uint32_t BatchSize, F&& Body) const;

		// ---- working with the set, as in Odoo ----

		// Exactly one record, or an error: ensure_one().
		const FRecordset& EnsureOne() const
		{
			if (Rs.n != 1)
			{
				throw FError("expected one record" + (Rs.cache ? " of '" + Model() + "'" : std::string()) + ", got " + std::to_string(Rs.n));
			}
			return *this;
		}
		bool Contains(st_id Wanted) const
		{
			for (uint32_t Index = 0; Index < Rs.n; ++Index)
			{
				if (Id(Index) == Wanted)
				{
					return true;
				}
			}
			return false;
		}
		// Those that are still stored: exists(). One may have been deleted since the set was made.
		FRecordset Exists() const;
		// Those the function says yes to: filtered(). The function is given one record at a time.
		template <class F>
		FRecordset Filtered(F&& Keep) const
		{
			std::vector<st_id> Kept;
			for (uint32_t Index = 0; Index < Rs.n; ++Index)
			{
				if (Keep((*this)[Index]))
				{
					Kept.push_back(Id(Index));
				}
			}
			return Rs.cache ? Browse(Kept.data(), static_cast<uint32_t>(Kept.size())) : *this;
		}
		// In the order of what the function gives for each record: sorted(key=...).
		template <class F>
			requires std::is_invocable_v<F&, FRecordset>
		FRecordset Sorted(F&& Key, bool bDescending = false) const
		{
			using FKeyType = std::decay_t<std::invoke_result_t<F&, FRecordset>>;
			std::vector<std::pair<FKeyType, st_id>> Keyed;
			Keyed.reserve(Rs.n);
			for (uint32_t Index = 0; Index < Rs.n; ++Index)
			{
				Keyed.emplace_back(Key((*this)[Index]), Id(Index));
			}
			std::stable_sort(Keyed.begin(), Keyed.end(), [bDescending](const auto& Left, const auto& Right)
			{ return bDescending ? Right.first < Left.first : Left.first < Right.first; });
			std::vector<st_id> Ordered;
			Ordered.reserve(Keyed.size());
			for (const auto& Entry : Keyed)
			{
				Ordered.push_back(Entry.second);
			}
			return Rs.cache ? Browse(Ordered.data(), static_cast<uint32_t>(Ordered.size())) : *this;
		}
		// In the order of one field: sorted("name").
		FRecordset Sorted(std::string_view Field, bool bDescending = false) const
		{
			std::vector<std::pair<st_value, st_id>> Keyed;
			Keyed.reserve(Rs.n);
			for (uint32_t Index = 0; Index < Rs.n; ++Index)
			{
				Keyed.emplace_back((*this)[Index].Get(Field).Raw, Id(Index));
			}
			std::stable_sort(Keyed.begin(), Keyed.end(), [bDescending](const auto& Left, const auto& Right)
			{ return (bDescending ? Detail::ValueOrder(Right.first, Left.first) : Detail::ValueOrder(Left.first, Right.first)) < 0; });
			std::vector<st_id> Ordered;
			Ordered.reserve(Keyed.size());
			for (const auto& Entry : Keyed)
			{
				Ordered.push_back(Entry.second);
			}
			return Rs.cache ? Browse(Ordered.data(), static_cast<uint32_t>(Ordered.size())) : *this;
		}
		// The records a link leads to, from all of these, each once: mapped("order_id.partner_id").
		FRecordset Mapped(std::string_view Path) const
		{
			FRecordset Current = *this;
			while (!Path.empty() && !Current.IsEmpty())
			{
				const size_t Dot = Path.find('.');
				const std::string_view Step = Path.substr(0, Dot);
				Path = Dot == std::string_view::npos ? std::string_view() : Path.substr(Dot + 1);
				FRecordset Other;
				std::vector<st_id> Found;
				std::unordered_set<st_id> Seen;
				for (uint32_t Index = 0; Index < Current.Num(); ++Index)
				{
					Other = Current[Index].Related(Step);
					for (uint32_t Linked = 0; Linked < Other.Num(); ++Linked)
					{
						if (Seen.insert(Other.Id(Linked)).second)
						{
							Found.push_back(Other.Id(Linked));
						}
					}
				}
				Current = Other.Browse(Found.data(), static_cast<uint32_t>(Found.size()));
			}
			return Path.empty() ? Current : FRecordset();
		}
		// One field of every record, in order: mapped("amount").
		std::vector<FValue> Values(std::string_view Field) const
		{
			std::vector<FValue> Out;
			Out.reserve(Rs.n);
			for (uint32_t Index = 0; Index < Rs.n; ++Index)
			{
				Out.push_back((*this)[Index].Get(Field));
			}
			return Out;
		}
		// Both sets together, each record once: a | b.
		FRecordset operator|(const FRecordset& Other) const
		{
			if (!Rs.cache || !Other.Rs.cache)
			{
				return Rs.cache ? *this : Other;
			}
			SameModel(Other);
			std::vector<st_id> All = Ids();
			std::unordered_set<st_id> Seen(All.begin(), All.end());
			for (uint32_t Index = 0; Index < Other.Rs.n; ++Index)
			{
				if (Seen.insert(Other.Id(Index)).second)
				{
					All.push_back(Other.Id(Index));
				}
			}
			return Browse(All.data(), static_cast<uint32_t>(All.size()));
		}
		// The records in both: a & b.
		FRecordset operator&(const FRecordset& Other) const
		{
			return Common(Other, true);
		}
		// The records of this set that are not in the other: a - b.
		FRecordset operator-(const FRecordset& Other) const
		{
			return Common(Other, false);
		}
		// The same records, in any order.
		bool SameAs(const FRecordset& Other) const
		{
			if (Rs.n != Other.Rs.n || (Rs.n && Rs.cache != Other.Rs.cache))
			{
				return false;
			}
			std::vector<st_id> Mine = Ids(), Theirs = Other.Ids();
			std::sort(Mine.begin(), Mine.end());
			std::sort(Theirs.begin(), Theirs.end());
			return Mine == Theirs;
		}

	private:
		void SameModel(const FRecordset& Other) const
		{
			if (Rs.cache != Other.Rs.cache)
			{
				throw FError("records of '" + Model() + "' and of '" + Other.Model() + "' cannot be put together");
			}
		}
		FRecordset Common(const FRecordset& Other, bool bWanted) const
		{
			if (!Rs.cache)
			{
				return *this;
			}
			std::unordered_set<st_id> Theirs;
			if (Other.Rs.cache)
			{
				SameModel(Other);
				for (uint32_t Index = 0; Index < Other.Rs.n; ++Index)
				{
					Theirs.insert(Other.Id(Index));
				}
			}
			std::vector<st_id> Kept;
			for (uint32_t Index = 0; Index < Rs.n; ++Index)
			{
				if ((Theirs.count(Id(Index)) > 0) == bWanted)
				{
					Kept.push_back(Id(Index));
				}
			}
			return Browse(Kept.data(), static_cast<uint32_t>(Kept.size()));
		}

	public:
		// The fields declared with this attribute switched on ("tracking"), of those the user may see.
		std::vector<std::string> FieldsWith(std::string_view Attr) const
		{
			const st_name* Names = nullptr;
			uint32_t Count = 0;
			if (!GApi->fields_with(EnvPtr, Rs, Detail::Intern(Attr), &Names, &Count)) // untested (never so): only a failure of the host itself
			{
				Detail::Raise(EnvPtr); // untested: only after a failure of the host itself
			}
			std::vector<std::string> Out;
			for (uint32_t Index = 0; Index < Count; ++Index)
			{
				Out.push_back(Detail::NameStr(Names[Index]));
			}
			return Out;
		}
		// Those of these records that another user may read (or do `Perm` to), by that user's own
		// rights and rules: whom a record may be given to, or shown to.
		FRecordset AllowedFor(st_id Uid, EPerm Perm = EPerm::Read) const
		{
			const st_id* Found = nullptr;
			uint32_t Count = 0;
			if (!GApi->user_may(EnvPtr, Uid, Rs, static_cast<uint32_t>(Perm), &Found, &Count)) // untested (never so): only a failure of the database
			{
				Detail::Raise(EnvPtr); // untested: only after a failure of the database
			}
			return Browse(Found, Count);
		}
		FRecordset Browse(const std::vector<st_id>& Ids) const
		{
			return Browse(Ids.data(), static_cast<uint32_t>(Ids.size()));
		}
		FRecordset Browse(std::initializer_list<st_id> Ids) const
		{
			return Browse(Ids.begin(), static_cast<uint32_t>(Ids.size()));
		}
		FRecordset Browse(const st_id* Ids, uint32_t Count) const
		{
			st_rs Result = GApi->browse(EnvPtr, Rs.cache, Ids, Count);
			if (Detail::Failed(EnvPtr))
			{
				Detail::Raise(EnvPtr);
			}
			return FRecordset(EnvPtr, Result);
		}

		// Name-based call with dynamic arguments (the slow path, for RPC-style use).
		FValue CallDynamic(std::string_view Method, std::initializer_list<FValue> Args = {}) const
		{
			st_value Ret{};
			const st_value* Left = Args.size() ? &Args.begin()->Raw : nullptr;
			if (!GApi->call_dynamic(EnvPtr, Rs, Detail::Intern(Method), Left, static_cast<uint32_t>(Args.size()), &Ret))
			{
				Detail::Raise(EnvPtr);
			}
			return FValue(Ret);
		}

		template <class R, class... A>
		R Call(const TMethod<R(A...)>& Method, std::type_identity_t<A>... Args) const
		{
			return Method(*this, Args...);
		}

		// The same records with rights and record rules not checked (On), or checked again (Off),
		// as Odoo's sudo(). The user stays the same. Records reached from these (links, method
		// calls) carry the same choice; nothing carries into the next request.
		FRecordset Sudo(bool bOn = true) const
		{
			return FRecordset(GApi->env_sudo(EnvPtr, bOn ? 1 : 0), Rs);
		}
		// Whether these records skip the checks: reached through Sudo(), or the system's own.
		bool IsSudo() const
		{
			return (EnvPtr->flags & ST_ENV_SU) != 0;
		}
		// Throws unless the environment's user may do `Perm` (one operation) to these records:
		// Odoo's check_access. Under sudo it always passes.
		void CheckAccess(EPerm Perm) const
		{
			if (!GApi->check_access(EnvPtr, Rs, static_cast<uint32_t>(Perm)))
			{
				Detail::Raise(EnvPtr);
			}
		}

		FEnv Env() const;
		st_env* RawEnv() const
		{
			return EnvPtr;
		}
		st_rs Raw() const
		{
			return Rs;
		}
	};

	inline FValue FValue::Ids(const FRecordset& Records)
	{
		uint32_t Count = Records.RawEnv() ? Records.Num() : 0;
		if (!Count)
		{
			return Ids(nullptr, 0);
		}
		st_id* List = static_cast<st_id*>(GApi->alloc(Records.RawEnv(), sizeof(st_id) * Count)); // lives as long as the environment
		for (uint32_t Index = 0; Index < Count; ++Index)
		{
			List[Index] = Records.Id(Index);
		}
		return Ids(List, Count);
	}
	inline FValue FValue::Link(const FRecordset& Records)
	{
		FValue Result = Ids(Records);
		Result.Raw.type = ST_IDS_ADD;
		return Result;
	}
	inline FValue FValue::Unlink(const FRecordset& Records)
	{
		FValue Result = Ids(Records);
		Result.Raw.type = ST_IDS_REMOVE;
		return Result;
	}

	// ---- vals, domains, environment --------------------------------------------

	class FVals
	{
		st_vals* Ptr = nullptr;

	public:
		FVals() = default;
		explicit FVals(st_vals* Vals)
			: Ptr(Vals)
		{
		}
		FVals& Set(std::string_view Field, const FValue& Value)
		{
			GApi->vals_set(Ptr, Detail::Intern(Field), Value.Raw);
			return *this;
		}
		template <class T>
		FVals& Set(const TField<T>& Field, std::type_identity_t<T> Value)
		{
			GApi->vals_set(Ptr, Field.Name, FValue(Value).Raw);
			return *this;
		}
		bool Has(std::string_view Field) const
		{
			st_value Value{};
			return GApi->vals_get(Ptr, Detail::Intern(Field), &Value) != 0;
		}
		FValue Get(std::string_view Field) const
		{
			st_value Value{};
			GApi->vals_get(Ptr, Detail::Intern(Field), &Value);
			return FValue(Value);
		}
		uint32_t Num() const
		{
			return GApi->vals_count(Ptr);
		}
		st_vals* Raw() const
		{
			return Ptr;
		}
	};

	struct FTerm
	{
		std::string_view Field;
		st_op Op;
		FValue Value;
	};

	// What to search for, in what order, and which slice of the result to return.
	//
	//   FDomain{{"state", ST_EQ, "sale"}, {"amount", ST_GT, 100.0}}   both must hold
	//   FDomain::Any({A, B})   or   A || B                             either holds
	//   FDomain::Not(A)        or   !A                                 does not hold
	//   Domain.OrderBy("name desc, id").Offset(40).Limit(20)           the third page of twenty
	class FDomain
	{
		std::vector<st_term> Terms; // "and", "or" and "not" stand before what they apply to, as in Odoo
		std::vector<st_order> Orders;
		uint32_t MaxRows = 0;
		uint32_t Skip = 0;

		// How many complete conditions stand side by side.
		uint32_t Roots() const
		{
			uint32_t Count = 0;
			int64_t Open = 0;
			for (const st_term& Term : Terms)
			{
				if (Open == 0)
				{
					++Count;
					Open = 1;
				}
				Open += (Term.op == ST_AND || Term.op == ST_OR) ? 1 : (Term.op == ST_NOT ? 0 : -1);
			}
			return Count;
		}
		// Adds everything `Part` asks for as one condition.
		void AppendWhole(const FDomain& Part)
		{
			const uint32_t Count = Part.Roots();
			if (Count == 0)
			{
				Operator(ST_TRUE);
				return;
			}
			for (uint32_t Index = 1; Index < Count; ++Index)
			{
				Operator(ST_AND);
			}
			Terms.insert(Terms.end(), Part.Terms.begin(), Part.Terms.end());
		}
		static FDomain Join(st_op Op, std::initializer_list<FDomain> Parts)
		{
			FDomain Joined;
			for (size_t Index = 1; Index < Parts.size(); ++Index)
			{
				Joined.Operator(Op);
			}
			for (const FDomain& Part : Parts)
			{
				Joined.AppendWhole(Part);
			}
			return Joined;
		}

	public:
		FDomain() = default;
		FDomain(std::initializer_list<FTerm> InTerms)
		{
			for (const FTerm& Term : InTerms)
			{
				Where(Term.Field, Term.Op, Term.Value);
			}
		}
		FDomain& Where(std::string_view Field, st_op Op, const FValue& Value)
		{
			Terms.push_back(st_term{Detail::Intern(Field), static_cast<uint32_t>(Op), Value.Raw});
			return *this;
		}
		// The value every record has to have in `Field`: that of a condition "field = value" these
		// conditions hold as a whole ("project_id", in the conditions of one project's board). Null without one.
		FValue Fixed(std::string_view Field) const
		{
			const st_name Name = Detail::Intern(Field);
			int Open = 0; // how many conditions still belong to an operator
			for (const st_term& Term : Terms)
			{
				if (Term.op == ST_AND && Open == 0)
				{
					continue; // both its sides must hold
				}
				const bool bJoins = Term.op == ST_AND || Term.op == ST_OR;
				if (Open == 0 && Term.op == ST_EQ && Term.field == Name)
				{
					return FValue(Term.value);
				}
				Open += bJoins ? (Open == 0 ? 2 : 1) : Term.op == ST_NOT ? (Open == 0 ? 1 : 0)
				                                                         : (Open == 0 ? 0 : -1);
			}
			return FValue();
		}
		// For writing conditions the way Odoo does: ST_OR and ST_AND apply to the next
		// two conditions, ST_NOT to the next one. Any() and Not() are easier to read.
		FDomain& Operator(st_op Op)
		{
			Terms.push_back(st_term{0, static_cast<uint32_t>(Op), FValue().Raw});
			return *this;
		}
		// Records that meet every one of `Parts`.
		static FDomain All(std::initializer_list<FDomain> Parts)
		{
			return Join(ST_AND, Parts);
		}
		// Records that meet at least one of `Parts`.
		static FDomain Any(std::initializer_list<FDomain> Parts)
		{
			return Parts.size() == 0 ? Not(FDomain()) : Join(ST_OR, Parts);
		}
		// Records that do not meet `Part`.
		static FDomain Not(const FDomain& Part)
		{
			FDomain Negated;
			Negated.Operator(ST_NOT);
			Negated.AppendWhole(Part);
			return Negated;
		}
		// Records whose field has one of these values: FDomain::In("state", {"draft", "sent"}).
		// (For ids, {"partner_id", ST_IN, FValue::Ids(...)} does the same in one comparison.)
		static FDomain In(std::string_view Field, std::initializer_list<FValue> Values)
		{
			if (Values.size() == 0)
			{
				return Not(FDomain()); // nothing is in an empty list
			}
			FDomain Out;
			for (size_t Index = 1; Index < Values.size(); ++Index)
			{
				Out.Operator(ST_OR);
			}
			for (const FValue& Value : Values)
			{
				Out.Where(Field, ST_EQ, Value);
			}
			return Out;
		}
		static FDomain NotIn(std::string_view Field, std::initializer_list<FValue> Values)
		{
			return Not(In(Field, Values));
		}
		friend FDomain operator&&(const FDomain& Left, const FDomain& Right)
		{
			return All({Left, Right});
		}
		friend FDomain operator||(const FDomain& Left, const FDomain& Right)
		{
			return Any({Left, Right});
		}
		FDomain operator!() const
		{
			return Not(*this);
		}

		// The order of the result: stored fields of the model, or "id". Without one,
		// the model's own order applies. Records that tie come in id order.
		FDomain& OrderBy(std::string_view Field, bool bDescending)
		{
			Orders.push_back(st_order{Detail::Intern(Field), bDescending ? 1u : 0u});
			return *this;
		}
		// The same, written as Odoo does: "name desc, id".
		FDomain& OrderBy(std::string_view Spec)
		{
			while (!Spec.empty())
			{
				const size_t Comma = Spec.find(',');
				std::string_view Part = Spec.substr(0, Comma);
				Spec = Comma == std::string_view::npos ? std::string_view() : Spec.substr(Comma + 1);
				while (!Part.empty() && Part.front() == ' ')
				{
					Part.remove_prefix(1);
				}
				while (!Part.empty() && Part.back() == ' ')
				{
					Part.remove_suffix(1);
				}
				const size_t Space = Part.find(' ');
				std::string Direction(Space == std::string_view::npos ? std::string_view() : Part.substr(Space + 1));
				for (char& Ch : Direction)
				{
					Ch = (Ch >= 'A' && Ch <= 'Z') ? static_cast<char>(Ch - 'A' + 'a') : Ch;
				}
				while (!Direction.empty() && Direction.front() == ' ')
				{
					Direction.erase(0, 1);
				}
				if (!Direction.empty() && Direction != "asc" && Direction != "desc")
				{
					throw FError("an order is written like \"name desc, id\"; '" + std::string(Part) + "' is not understood");
				}
				if (Part.empty())
				{
					throw FError("an order is written like \"name desc, id\"; a field name is missing");
				}
				OrderBy(Part.substr(0, Space), Direction == "desc");
			}
			return *this;
		}
		FDomain& Limit(uint32_t Count)
		{
			MaxRows = Count;
			return *this;
		}
		// A model with an "active" field hides the records where it is off, unless
		// the conditions name "active" themselves or this is asked for.
		FDomain& WithArchived()
		{
			Terms.push_back(st_term{0, ST_WITH_ARCHIVED, st_value{}});
			return *this;
		}
		// Skips this many records from the start of the result.
		FDomain& Offset(uint32_t Count)
		{
			Skip = Count;
			return *this;
		}
		static FDomain FromRaw(st_domain Domain)
		{
			FDomain Conditions;
			Conditions.Terms.assign(Domain.terms, Domain.terms + Domain.n);
			Conditions.Orders.assign(Domain.order, Domain.order + Domain.norder);
			Conditions.MaxRows = Domain.limit;
			Conditions.Skip = Domain.offset;
			return Conditions;
		}
		st_domain Raw() const
		{
			return st_domain{Terms.data(), static_cast<uint32_t>(Terms.size()), MaxRows, Skip, static_cast<uint32_t>(Orders.size()), Orders.data()};
		}
	};

	// One change to the records of a to-many field, as Odoo's Command. Written
	// as a list, they are applied in order:
	//
	//   Order.Write({{"line_ids", FCommand::List({
	//       FCommand::Create(Env.Vals({{"name", "Screws"}, {"qty", 10}})),   // a new line
	//       FCommand::Update(Line.Id(), Env.Vals({{"qty", 2}})),              // change one
	//       FCommand::Delete(Old.Id())})}});                                  // delete one
	struct FCommand
	{
		st_command Raw{};

		static FCommand Create(const FVals& Values)
		{
			return Make(ST_CMD_CREATE, 0, Values.Raw());
		}
		static FCommand Update(st_id Id, const FVals& Values)
		{
			return Make(ST_CMD_UPDATE, Id, Values.Raw());
		}
		// Deletes the record itself.
		static FCommand Delete(st_id Id)
		{
			return Make(ST_CMD_DELETE, Id, nullptr);
		}
		// Takes the record out of the list; the record stays.
		static FCommand Unlink(st_id Id)
		{
			return Make(ST_CMD_UNLINK, Id, nullptr);
		}
		static FCommand Link(st_id Id)
		{
			return Make(ST_CMD_LINK, Id, nullptr);
		}
		static FCommand Clear()
		{
			return Make(ST_CMD_CLEAR, 0, nullptr);
		}
		static FCommand Set(std::initializer_list<st_id> Ids)
		{
			FCommand Command = Make(ST_CMD_SET, 0, nullptr);
			Command.Raw.ids = Ids.begin();
			Command.Raw.n = static_cast<uint32_t>(Ids.size());
			return Command;
		}
		// The value to write to the field. The list is not copied here: pass it on (into vals) in the same statement.
		static FValue List(std::initializer_list<FCommand> Commands)
		{
			static_assert(sizeof(FCommand) == sizeof(st_command));
			FValue Result;
			Result.Raw.type = ST_COMMANDS;
			Result.Raw.len = static_cast<uint32_t>(Commands.size());
			Result.Raw.u.p = Commands.begin();
			return Result;
		}

	private:
		static FCommand Make(uint32_t Op, st_id Id, st_vals* Values)
		{
			FCommand Command;
			Command.Raw.op = Op;
			Command.Raw.id = Id;
			Command.Raw.vals = Values;
			return Command;
		}
	};

	// Keeps context values in force until it goes out of scope; see FEnv::WithContext.
	class FContextScope
	{
		st_env* Env;
		uint32_t Pushed;

	public:
		FContextScope(st_env* RawEnv, uint32_t Token)
			: Env(RawEnv), Pushed(Token)
		{
		}
		FContextScope(FContextScope&& Other) noexcept
			: Env(Other.Env), Pushed(Other.Pushed)
		{
			Other.Env = nullptr;
		}
		FContextScope(const FContextScope&) = delete;
		FContextScope& operator=(const FContextScope&) = delete;
		~FContextScope()
		{
			if (Env)
			{
				GApi->context_pop(Env, Pushed);
			}
		}
	};

	class FEnv
	{
		st_env* Ptr;

	public:
		explicit FEnv(st_env* Env)
			: Ptr(Env)
		{
		}

		FRecordset operator[](std::string_view Model) const
		{
			return At(Detail::Intern(Model));
		}
		FRecordset operator[](const FName& Model) const
		{
			return At(Model.Id);
		}
		FRecordset At(st_name Model) const
		{
			st_cache* Cache = GApi->env_cache(Ptr, Model);
			if (!Cache)
			{
				Detail::Raise(Ptr);
			}
			return FRecordset(Ptr, st_rs{Cache, nullptr, 0, 0});
		}
		FVals Vals(std::initializer_list<std::pair<std::string_view, FValue>> Items = {}) const
		{
			FVals Vals(GApi->vals_new(Ptr));
			for (const auto& Kv : Items)
			{
				Vals.Set(Kv.first, Kv.second);
			}
			return Vals;
		}
		// Copies text into request memory, so a string_view of it can be returned from a method.
		std::string_view Hold(std::string_view Text) const
		{
			char* Pointer = static_cast<char*>(GApi->alloc(Ptr, Text.size() + 1));
			std::memcpy(Pointer, Text.data(), Text.size());
			Pointer[Text.size()] = 0;
			return std::string_view(Pointer, Text.size());
		}
		template <class S>
		S& Service(std::string_view Name) const
		{
			void* Pointer = GApi->service(Ptr, Detail::Intern(Name));
			if (!Pointer)
			{
				Detail::Raise(Ptr);
			}
			return *static_cast<S*>(Pointer);
		}
		void Emit(std::string_view Event, std::initializer_list<FValue> Args = {}) const
		{
			GApi->emit(Ptr, Detail::Intern(Event), Args.size() ? &Args.begin()->Raw : nullptr, static_cast<uint32_t>(Args.size()));
			if (Detail::Failed(Ptr))
			{
				Detail::Raise(Ptr);
			}
		}
		// The value of a setting an app declared (a field of res.config.settings or res.users.settings,
		// by its name): the one kept for the company the work is done for, else its parent company's,
		// else the one every company starts with. A user's setting is the one of the user at work.
		//   Env().Setting("default_credit").AsFloat()      Env().Setting(Sale::DefaultCredit)
		FValue Setting(std::string_view Key) const
		{
			st_value Value{};
			if (!GApi->setting_get(Ptr, Detail::Intern(Key), &Value))
			{
				Detail::Raise(Ptr);
			}
			return FValue(Value);
		}
		template <class T>
		T Setting(const TField<T>& Key) const;
		// Sets one, for the same company or user. Outside sudo, only for someone who may change it on the screen.
		void SetSetting(std::string_view Key, const FValue& Value) const
		{
			if (!GApi->setting_set(Ptr, Detail::Intern(Key), Value.Raw))
			{
				Detail::Raise(Ptr);
			}
		}

		// What travels with the work being done, as Odoo's context does: the company,
		// a date, whether archived records show ("active_test"). Null when not set.
		FValue Context(std::string_view Key) const
		{
			st_value Value{};
			if (!GApi->context_get(Ptr, Detail::Intern(Key), &Value) && Ptr->main->error)
			{ // refused, not unset: a company the context names that is not one of the user's
				Detail::Raise(Ptr);
			}
			return FValue(Value);
		}
		// Sets context values for as long as the result is kept:
		//   auto Scope = Env().WithContext({{"active_test", false}});
		// Everything called until Scope goes away sees them, then the earlier values are back.
		[[nodiscard]] FContextScope WithContext(std::initializer_list<std::pair<std::string_view, FValue>> Items) const
		{
			return FContextScope(Ptr, GApi->context_push(Ptr, Vals(Items).Raw()));
		}
		// The same, for the company the work is done for.
		[[nodiscard]] FContextScope WithCompany(const FRecordset& Company) const
		{
			return WithContext({{"company_id", FValue(static_cast<int64_t>(Company.IsEmpty() ? 0 : Company.Id()))}});
		}
		// The record a data file made, by the id the file gave it, as Odoo's env.ref():
		//   Env().Ref("base.USD")        "<app>.<id>"
		// Throws when there is none, or gives an empty recordset if asked not to throw.
		FRecordset Ref(std::string_view ExternalId, bool bRaiseIfNotFound = true) const;
		// The language of the work being done ("fr", "fr_BE"); empty when none is set.
		std::string Lang() const
		{
			const FValue Value = Context("lang");
			return Value.IsNull() ? std::string() : std::string(Value.AsStr());
		}
		// The company the work is being done for: the one set with WithCompany, or
		// else the first company there is. Empty when there are no companies.
		FRecordset Company() const
		{
			const FRecordset Companies = (*this)["res.company"];
			const int64_t Id = Context("company_id").AsInt();
			return Id > 0 ? Companies.Browse({Id}) : Companies;
		}

		// Everything changed through an environment is one transaction: nobody else
		// sees it until Commit(), and Rollback() - or closing the environment
		// without committing - throws it away.
		void Commit() const
		{
			if (!GApi->commit(Ptr))
			{
				Detail::Raise(Ptr);
			}
		}
		void Rollback() const
		{
			if (!GApi->rollback(Ptr))
			{
				Detail::Raise(Ptr);
			}
		}
		// Runs `Body` as one step: if it throws, what it changed is undone, the rest
		// of the transaction stays, and the error goes on to the caller.
		template <class F>
		void Atomic(F&& Body) const
		{
			const uint32_t Mark = GApi->savepoint(Ptr);
			if (!Mark)
			{
				Detail::Raise(Ptr);
			}
			try
			{
				Body();
			}
			catch (...)
			{
				GApi->savepoint_end(Ptr, Mark, 0);
				GApi->clear_error(Ptr);
				throw;
			}
			if (!GApi->savepoint_end(Ptr, Mark, 1))
			{
				Detail::Raise(Ptr);
			}
		}
		st_env* Raw() const
		{
			return Ptr;
		}

		// The user the work is done for (a res.users id), the same under sudo.
		st_id Uid() const
		{
			return Ptr->uid;
		}
		// That user's record, read under sudo as Odoo's env.user is, so code can always read who it works for.
		FRecordset User() const
		{
			return Sudo()["res.users"].Browse({Uid()});
		}
		// Whether the user holds the role with this external id, directly or through a role built on
		// it, as Odoo's has_group("sale.group_sale_manager"). False for a role that does not exist.
		bool HasGroup(std::string_view Xmlid) const
		{
			const int Holds = GApi->has_group(Ptr, Detail::Intern(Xmlid));
			if (Detail::Failed(Ptr))
			{
				Detail::Raise(Ptr);
			}
			return Holds != 0;
		}
		// This environment with checks skipped (On) or applied (Off): see FRecordset::Sudo.
		FEnv Sudo(bool bOn = true) const
		{
			return FEnv(GApi->env_sudo(Ptr, bOn ? 1 : 0));
		}
		bool IsSudo() const
		{
			return (Ptr->flags & ST_ENV_SU) != 0;
		}
	};

	inline FEnv FRecordset::Env() const
	{
		return FEnv(EnvPtr);
	}

	// ---- how each C++ type crosses the boundary --------------------------------
	// Using a type with no TAbi<> specialisation in a method signature is a compile
	// error, which is what keeps unsafe types (std::string, std::vector, ...) out.

	template <class T>
	struct TAbi;

	template <>
	struct TAbi<void>
	{
		using Raw = void;
		static constexpr uint64_t Code = ST_SIG_NOTHING;
	};
	template <>
	struct TAbi<bool>
	{
		using Raw = uint8_t;
		static constexpr uint64_t Code = ST_SIG_BOOL;
		static Raw ToRaw(const bool& bValue)
		{
			return bValue ? 1 : 0;
		}
		static bool FromRaw(st_env*, Raw RawValue)
		{
			return RawValue != 0;
		}
		static st_value ToValue(st_env*, Raw RawValue)
		{
			return FValue(RawValue != 0).Raw;
		}
		static Raw FromValue(st_env*, const st_value& Value)
		{
			return FValue(Value).AsBool() ? 1 : 0;
		}
	};
	template <>
	struct TAbi<int64_t>
	{
		using Raw = int64_t;
		static constexpr uint64_t Code = ST_SIG_INT;
		static Raw ToRaw(const int64_t& Value)
		{
			return Value;
		}
		static int64_t FromRaw(st_env*, Raw RawValue)
		{
			return RawValue;
		}
		static st_value ToValue(st_env*, Raw RawValue)
		{
			return FValue(RawValue).Raw;
		}
		static Raw FromValue(st_env*, const st_value& Value)
		{
			return FValue(Value).AsInt();
		}
	};
	template <>
	struct TAbi<double>
	{
		using Raw = double;
		static constexpr uint64_t Code = ST_SIG_FLOAT;
		static Raw ToRaw(const double& Value)
		{
			return Value;
		}
		static double FromRaw(st_env*, Raw RawValue)
		{
			return RawValue;
		}
		static st_value ToValue(st_env*, Raw RawValue)
		{
			return FValue(RawValue).Raw;
		}
		static Raw FromValue(st_env*, const st_value& Value)
		{
			return FValue(Value).AsFloat();
		}
	};
	template <>
	struct TAbi<std::string_view>
	{
		using Raw = st_str;
		static constexpr uint64_t Code = ST_SIG_TEXT;
		static Raw ToRaw(const std::string_view& Text)
		{
			return st_str{Text.data(), Text.size()};
		}
		static std::string_view FromRaw(st_env*, Raw RawValue)
		{
			return std::string_view(RawValue.ptr, static_cast<size_t>(RawValue.len));
		}
		static st_value ToValue(st_env*, Raw RawValue)
		{
			return FValue(std::string_view(RawValue.ptr, static_cast<size_t>(RawValue.len))).Raw;
		}
		static Raw FromValue(st_env*, const st_value& Value)
		{
			std::string_view Text = FValue(Value).AsStr();
			return st_str{Text.data(), Text.size()};
		}
	};
	template <>
	struct TAbi<FValue>
	{
		using Raw = st_value;
		static constexpr uint64_t Code = ST_SIG_VALUE;
		static Raw ToRaw(const FValue& Value)
		{
			return Value.Raw;
		}
		static FValue FromRaw(st_env*, Raw RawValue)
		{
			return FValue(RawValue);
		}
		static st_value ToValue(st_env*, Raw RawValue)
		{
			return RawValue;
		}
		static Raw FromValue(st_env*, const st_value& Value)
		{
			return Value;
		}
	};
	template <>
	struct TAbi<FVals>
	{
		using Raw = st_vals*;
		static constexpr uint64_t Code = ST_SIG_VALS;
		static Raw ToRaw(const FVals& Vals)
		{
			return Vals.Raw();
		}
		static FVals FromRaw(st_env*, Raw RawValue)
		{
			return FVals(RawValue);
		}
		static st_value ToValue(st_env*, Raw RawValue)
		{
			st_value Value{};
			Value.type = ST_PTR;
			Value.u.p = RawValue;
			return Value;
		}
		static Raw FromValue(st_env*, const st_value& Value)
		{
			return Value.type == ST_PTR ? static_cast<st_vals*>(const_cast<void*>(Value.u.p)) : nullptr;
		}
	};
	template <>
	struct TAbi<FRecordset>
	{
		using Raw = st_rs;
		static constexpr uint64_t Code = ST_SIG_RECORDS;
		static Raw ToRaw(const FRecordset& Record)
		{
			return Record.Raw();
		}
		static FRecordset FromRaw(st_env* Env, Raw RawValue)
		{
			return FRecordset(Env, RawValue);
		}
		static st_value ToValue(st_env* Env, Raw RawValue)
		{
			st_id* Ids = static_cast<st_id*>(GApi->alloc(Env, sizeof(st_id) * (RawValue.n ? RawValue.n : 1)));
			for (uint32_t Index = 0; Index < RawValue.n; ++Index)
			{
				Ids[Index] = RawValue.cache->ids[RawValue.rows[Index]];
			}
			st_value Value{};
			Value.type = ST_IDS;
			Value.len = RawValue.n;
			Value.u.ids = Ids;
			return Value;
		}
		static Raw FromValue(st_env* Env, const st_value&)
		{
			Detail::SetError(Env, "recordset arguments are not supported in name-based calls");
			return st_rs{};
		}
	};
	template <>
	struct TAbi<FDomain>
	{
		using Raw = st_domain;
		static constexpr uint64_t Code = ST_SIG_DOMAIN;
		static Raw ToRaw(const FDomain& Domain)
		{
			return Domain.Raw();
		}
		static FDomain FromRaw(st_env*, Raw RawValue)
		{
			return FDomain::FromRaw(RawValue);
		}
		static st_value ToValue(st_env*, Raw)
		{
			return st_value{};
		}
		static Raw FromValue(st_env*, const st_value& Value)
		{
			return Value.type == ST_PTR && Value.u.p ? *static_cast<const st_domain*>(Value.u.p) : st_domain{};
		}
	};

	namespace Detail
	{
		// The signature the host is told: 4 bits per type, the return type first (see st_sig).
		template <class R, class... A>
		constexpr uint64_t Signature()
		{
			static_assert(sizeof...(A) <= 15, "a method takes at most 15 arguments");
			const uint64_t Codes[] = {TAbi<R>::Code, TAbi<A>::Code...};
			uint64_t Sig = 0;
			int Shift = 0;
			for (uint64_t Code : Codes)
			{
				Sig |= Code << Shift;
				Shift += 4;
			}
			return Sig;
		}
		template <class R, class... A>
		using TRawFn = typename TAbi<R>::Raw(STRATA_CALL*)(st_call*, typename TAbi<A>::Raw...);
	} // namespace Detail

	template <class T>
	T FEnv::Setting(const TField<T>& Key) const
	{
		return TAbi<T>::FromRaw(Ptr, TAbi<T>::FromValue(Ptr, Setting(Key.Text).Raw));
	}

	// ---- typed method keys -----------------------------------------------------
	// TMethod<bool(FVals)> Write{"write"};   then   Write(Records, Vals)

	template <class R, class... A>
	struct TMethod<R(A...)> : Detail::FKey
	{
		const char* Text;
		st_name Name = 0;
		uint32_t Id = 0;
		explicit TMethod(const char* Str)
			: Text(Str)
		{
		}

		void Bind() override
		{
			Name = Detail::Intern(Text);
			Id = GApi->method_id(Name, Detail::Signature<R, A...>());
			if (!Id)
			{
				throw FError(std::string("method '") + Text + "' is already declared with a different signature");
			}
		}

		R operator()(const FRecordset& Rs, std::type_identity_t<A>... Args) const
		{
			st_rs Self = Rs.Raw();
			st_env* Env = Rs.RawEnv();
			if (!Self.cache)
			{
				throw FError(std::string("method '") + Text + "' called on a null recordset");
			}
			const st_model* Model = Self.cache->model;
			if (Id >= Model->nchains || Model->chains[Id].len == 0)
			{
				throw FError("model '" + Detail::NameStr(Model->name) + "' has no method '" + Text + "'");
			}
			const st_chain* Ch = &Model->chains[Id];
			st_call Call{Env, Self, Ch, 0, Id};
			auto Fn = reinterpret_cast<Detail::TRawFn<R, A...>>(Ch->fns[0]);
			if constexpr (std::is_void_v<R>)
			{
				Fn(&Call, TAbi<A>::ToRaw(Args)...);
				if (Detail::Failed(Env))
				{
					Detail::Raise(Env);
				}
			}
			else
			{
				auto Result = Fn(&Call, TAbi<A>::ToRaw(Args)...);
				if (Detail::Failed(Env))
				{
					Detail::Raise(Env);
				}
				return TAbi<R>::FromRaw(Env, Result);
			}
		}
	};

	// What an implementation receives: the records it runs on, plus Super().
	template <class R, class... A>
	struct TCall<R(A...)> : FRecordset
	{
		st_call* Frame;
		explicit TCall(st_call* Call)
			: FRecordset(Call->env, Call->self), Frame(Call)
		{
		}

		// Runs the next implementation in the chain: the app installed before this one.
		R Super(std::type_identity_t<A>... Args) const
		{
			if (Frame->pos + 1 >= Frame->chain->len)
			{
				if constexpr (std::is_void_v<R>)
				{
					return;
				}
				else
				{
					return R{};
				}
			}
			// The frame is reused: step to the next implementation, call it, step
			// back. Implementations never throw across the boundary, so the step
			// back always runs.
			auto Fn = reinterpret_cast<Detail::TRawFn<R, A...>>(Frame->chain->fns[Frame->pos + 1]);
			if constexpr (std::is_void_v<R>)
			{
				Frame->pos++;
				Fn(Frame, TAbi<A>::ToRaw(Args)...);
				Frame->pos--;
				if (Detail::Failed(Frame->env))
				{
					Detail::Raise(Frame->env);
				}
			}
			else
			{
				Frame->pos++;
				auto Result = Fn(Frame, TAbi<A>::ToRaw(Args)...);
				Frame->pos--;
				if (Detail::Failed(Frame->env))
				{
					Detail::Raise(Frame->env);
				}
				return TAbi<R>::FromRaw(Frame->env, Result);
			}
		}
	};

	namespace Detail
	{

		// Wraps a stateless callable as a plain C function. Exceptions stop here.
		template <class F, class R, class... A>
		struct TTramp
		{
			static typename TAbi<R>::Raw STRATA_CALL Fn(st_call* Call, typename TAbi<A>::Raw... Args) noexcept
			{
				try
				{
					TCall<R(A...)> Self(Call);
					if constexpr (std::is_void_v<R>)
					{
						F{}(Self, TAbi<A>::FromRaw(Call->env, Args)...);
						return;
					}
					else
					{
						return TAbi<R>::ToRaw(F{}(Self, TAbi<A>::FromRaw(Call->env, Args)...));
					}
				}
				catch (const std::exception& Exception)
				{
					Fail(Call->env, &Exception);
				}
				catch (...)
				{
					Fail(Call->env, nullptr);
				}
				if constexpr (!std::is_void_v<R>)
				{
					return typename TAbi<R>::Raw{};
				}
			}
		};

		// Unpacks dynamic arguments and calls any implementation with this signature.
		template <class R, class... A>
		struct TThunk
		{
			template <size_t... I>
			static int Run(void* Function, st_call* Call, const st_value* Args, st_value* Ret, std::index_sequence<I...>)
			{
				(void)Args;
				auto Fn = reinterpret_cast<TRawFn<R, A...>>(Function);
				if constexpr (std::is_void_v<R>)
				{
					Fn(Call, TAbi<A>::FromValue(Call->env, Args[I])...);
					*Ret = st_value{};
				}
				else
				{
					auto Result = Fn(Call, TAbi<A>::FromValue(Call->env, Args[I])...);
					*Ret = TAbi<R>::ToValue(Call->env, Result);
				}
				return Failed(Call->env) ? 0 : 1;
			}
			static int STRATA_CALL Fn(void* Function, st_call* Call, const st_value* Args, uint32_t Count, st_value* Ret) noexcept
			{
				if (Count != sizeof...(A))
				{
					SetError(Call->env, "wrong number of arguments");
					return 0;
				}
				return Run(Function, Call, Args, Ret, std::index_sequence_for<A...>{});
			}
		};

		template <class S>
		struct TServiceTramp
		{
			static void* STRATA_CALL Make() noexcept
			{
				try
				{
					return new S();
				}
				catch (...)
				{
					return nullptr;
				}
			}
			static void STRATA_CALL Free(void* Ptr) noexcept
			{
				delete static_cast<S*>(Ptr);
			}
		};

		template <class F>
		struct THookTramp
		{
			static void STRATA_CALL Fn(st_env* Env) noexcept
			{
				try
				{
					F{}(FEnv(Env));
				}
				catch (const std::exception& Ex)
				{
					Fail(Env, &Ex);
				}
				catch (...)
				{
					Fail(Env, nullptr);
				}
			}
		};

		template <class F>
		struct TEventTramp
		{
			static void STRATA_CALL Fn(st_env* Env, void*, const st_value* Args, uint32_t Count) noexcept
			{
				try
				{
					F{}(FEnv(Env), reinterpret_cast<const FValue*>(Args), Count);
				}
				catch (const std::exception& Ex)
				{
					Fail(Env, &Ex);
				}
				catch (...)
				{
					Fail(Env, nullptr);
				}
			}
		};

	} // namespace Detail

	// ---- declaring fields ------------------------------------------------------

	class FFieldSpec
	{
	public:
		uint32_t Type;
		std::vector<std::pair<std::string, FValue>> Attrs;
		std::deque<std::string> Owned;

		explicit FFieldSpec(uint32_t Kind)
			: Type(Kind)
		{
		}
		FFieldSpec(FFieldSpec&&) = default;
		FFieldSpec(const FFieldSpec&) = delete;

		FFieldSpec& Attr(std::string_view Key, FValue Value)
		{
			if (Value.Raw.type == ST_STR)
			{
				Owned.emplace_back(Value.Raw.u.s, Value.Raw.len);
				Value = FValue(std::string_view(Owned.back()));
			}
			Attrs.emplace_back(std::string(Key), Value);
			return *this;
		}
		FFieldSpec& Required(bool bOn = true)
		{
			return Attr("required", FValue(bOn));
		}
		FFieldSpec& Readonly(bool bOn = true)
		{
			return Attr("readonly", FValue(bOn));
		}
		FFieldSpec& Label(std::string_view Text)
		{
			return Attr("label", FValue(Text));
		}
		FFieldSpec& Help(std::string_view Text)
		{
			return Attr("help", FValue(Text));
		}
		FFieldSpec& Default(FValue Value)
		{
			return Attr("default", Value);
		}
		// A method that gives the default when a record is created: one that takes
		// nothing and returns a value, so other apps can override it.
		FFieldSpec& DefaultFrom(std::string_view Method)
		{
			return Attr("default_method", FValue(Method));
		}
		// The columns of a board (a kanban view) grouped by this link, empty ones too, as Odoo's
		// group_expand: a method that takes the board's conditions and gives the records that have a
		// column whether or not anything is in it. They come in those records' own order.
		FFieldSpec& GroupExpand(std::string_view Method)
		{
			return Attr("group_expand", FValue(Method));
		}
		// How many decimals a Float keeps: values are rounded to it, and the database stores them exactly.
		FFieldSpec& Digits(int Decimals)
		{
			return Attr("digits", FValue(Decimals));
		}
		// The most characters a Char holds; longer text is cut to it, as in Odoo.
		FFieldSpec& Size(int Characters)
		{
			return Attr("size", FValue(Characters));
		}
		// Asks the database for an index on the field, for tables that are searched by it.
		FFieldSpec& Index(bool bOn = true)
		{
			return Attr("index", FValue(bOn));
		}
		// Whether duplicating a record carries the field over (it does unless told otherwise).
		FFieldSpec& Copy(bool bOn = true)
		{
			return Attr("copy", FValue(bOn));
		}
		// Monetary only: the many2one field naming the currency of the amount ("currency_id" if not said).
		FFieldSpec& CurrencyField(std::string_view Field)
		{
			return Attr("currency_field", FValue(Field));
		}
		// For links: which records a client offers to choose from, written as Odoo writes a domain.
		FFieldSpec& Domain(std::string_view Text)
		{
			return Attr("domain", FValue(Text));
		}
		// Many2one only: what happens to records pointing at a record that is deleted.
		// Without it the link is cleared, or the delete is refused if the link is required.
		FFieldSpec& OnDelete(st_ondelete What)
		{
			return Attr("ondelete", FValue(static_cast<int>(What)));
		}
		// A computed field: `Method` sets it, with Records.Set(Field, Value), for every
		// record it is called on. It is worked out again whenever a field named in
		// Depends() changes; a path such as "line_ids.price" follows links.
		FFieldSpec& Compute(const TMethod<void()>& Method)
		{
			return Attr("compute", FValue(std::string_view(Method.Text)));
		}
		// For a computed field that may also be set: the method that carries a value
		// given for it over to the fields it is worked out from. It takes nothing
		// and reads the new value from its records.
		FFieldSpec& Inverse(std::string_view Method)
		{
			return Attr("inverse_method", FValue(Method));
		}
		// For a computed field that is not stored: context values it is worked out
		// from, so it is worked out again when one of them changes.
		FFieldSpec& DependsContext(std::initializer_list<std::string_view> Keys)
		{
			std::string All;
			for (std::string_view Key : Keys)
			{
				All.append(All.empty() ? "" : ",").append(Key);
			}
			return Attr("depends_context", FValue(All));
		}
		FFieldSpec& Depends(std::initializer_list<std::string_view> Paths)
		{
			std::string All;
			for (std::string_view Path : Paths)
			{
				All.append(All.empty() ? "" : ",").append(Path);
			}
			return Attr("depends", FValue(All));
		}
		// A password, a key or a token's hash: never sent to a client, searched, ordered, grouped
		// or written from outside, an administrator's request included. Code still reads and writes it.
		FFieldSpec& Secret(bool bOn = true)
		{
			return Attr("secret", FValue(bOn));
		}
		// Odoo's groups=: the roles that see the field, by external id, separated by commas
		// ("sale.group_sale_manager,base.group_system"); a name with "!" before it keeps the field
		// from that role's holders ("base.group_user,!sale.group_sale_manager": the staff, but no
		// sales administrator). For everyone else the field is not there:
		// not described, not in a view, not sent, and a request that names it is answered as for a
		// field that does not exist. Code still reads and writes it.
		FFieldSpec& Groups(std::string_view Roles)
		{
			return Attr("groups", FValue(Roles));
		}
		// Odoo's check_company=True, on a link: the record may link only to records that every one
		// of its companies shares. A model's companies are its company_ids (several; none: every
		// company) or its one company_id; a save that links to a record of other companies is
		// refused, naming the field.
		FFieldSpec& CheckCompany(bool bOn = true)
		{
			return Attr("check_company", FValue(bOn));
		}
		// A mixin's One2many whose comodel is abstract: every model that takes the mixin gets a model of
		// that shape for itself ("project.task" and "mail.message" make "project.task.message"), with a
		// table of its own and a real link to the record, res_id. Who may read or change the record may
		// read or change those, and they go with it.
		FFieldSpec& OwnTable(bool bOn = true)
		{
			return Attr("own_table", FValue(bOn));
		}
		// Odoo's tracking=True: the chatter of the record tells every change of the field (app "mail").
		FFieldSpec& Tracking(bool bOn = true)
		{
			return Attr("tracking", FValue(bOn));
		}
		// On a link to res.users: the people it names are the record's, so they follow it, and whoever
		// is newly named is told (app "mail").
		FFieldSpec& Assigns(bool bOn = true)
		{
			return Attr("assigns", FValue(bOn));
		}
		// Kept beside the record, not part of it (who follows it): writing nothing else leaves the
		// record's write_date and write_uid as they are.
		FFieldSpec& Aside(bool bOn = true)
		{
			return Attr("aside", FValue(bOn));
		}
		// The next three are for a setting: a field of res.config.settings or res.users.settings.
		// One value for the whole database, not one per company.
		FFieldSpec& ForDatabase(bool bOn = true)
		{
			return Attr("for_database", FValue(bOn));
		}
		// The ir.config_parameter key Odoo keeps it under: when the app is installed, a value found
		// there becomes the setting's.
		FFieldSpec& Replaces(std::string_view Key)
		{
			return Attr("replaces", FValue(Key));
		}
		// Odoo's implied_group, on a yes-or-no setting of the whole database: a role name
		// ("base.group_multi_company") that views and fields list in groups=, and that everyone
		// passes while the setting is on. No role is made and nobody is given one.
		FFieldSpec& ImpliedGroup(std::string_view Role)
		{
			return Attr("implied_group", FValue(Role));
		}
		// Keeps a computed or related field in the database as well, so it can be
		// searched. Without it the value is worked out when it is read.
		FFieldSpec& Stored(bool bOn = true)
		{
			return Attr("store", FValue(bOn));
		}
		// The table holding a many2many's links, when the default name will not do (in a mixin a "%"
		// in it stands for the table of the model that takes the mixin), and
		// optionally its two columns, as Odoo's relation, column1 and column2: Column1
		// holds this model's record, Column2 the linked one.
		//   Many2many("res.groups").Relation("res_groups_users_rel", "uid", "gid")
		FFieldSpec& Relation(std::string_view Table, std::string_view Column1 = {}, std::string_view Column2 = {})
		{
			Attr("relation", FValue(Table));
			if (!Column1.empty() || !Column2.empty())
			{
				Attr("column1", FValue(Column1));
				Attr("column2", FValue(Column2));
			}
			return *this;
		}
		FFieldSpec& Selection(std::initializer_list<std::pair<std::string_view, std::string_view>> Items)
		{
			return Attr("selection", FValue(Encode(Items)));
		}
		// Adds choices to a selection defined by another app.
		FFieldSpec& SelectionAdd(std::initializer_list<std::pair<std::string_view, std::string_view>> Items)
		{
			return Attr("selection_add", FValue(Encode(Items)));
		}

	private:
		static std::string Encode(std::initializer_list<std::pair<std::string_view, std::string_view>> Items)
		{
			std::string Text;
			for (const auto& Kv : Items)
			{
				if (!Text.empty())
				{
					Text += '\n';
				}
				Text.append(Kv.first).append("=").append(Kv.second);
			}
			return Text;
		}
	};

	inline FFieldSpec Boolean()
	{
		return FFieldSpec(ST_F_BOOL);
	}
	inline FFieldSpec Integer()
	{
		return FFieldSpec(ST_F_INT);
	}
	inline FFieldSpec Float()
	{
		return FFieldSpec(ST_F_FLOAT);
	}
	inline FFieldSpec Char()
	{
		return FFieldSpec(ST_F_CHAR);
	}
	inline FFieldSpec Text()
	{
		return FFieldSpec(ST_F_TEXT);
	}
	inline FFieldSpec Date()
	{
		return FFieldSpec(ST_F_DATE);
	}
	inline FFieldSpec Datetime()
	{
		return FFieldSpec(ST_F_DATETIME);
	}
	// An amount of money. Its currency is the record's "currency_id" unless CurrencyField() names another field.
	inline FFieldSpec Monetary()
	{
		return FFieldSpec(ST_F_MONETARY);
	}
	inline FFieldSpec Html()
	{
		return FFieldSpec(ST_F_HTML);
	}
	// Any bytes: a file, a picture.
	inline FFieldSpec Binary()
	{
		return FFieldSpec(ST_F_BINARY);
	}
	// A JSON document, read and written as its text.
	inline FFieldSpec Json()
	{
		return FFieldSpec(ST_F_JSON);
	}
	inline FFieldSpec Many2one(std::string_view Comodel)
	{
		FFieldSpec Spec(ST_F_MANY2ONE);
		Spec.Attr("comodel", FValue(Comodel));
		return Spec;
	}
	inline FFieldSpec Selection(std::initializer_list<std::pair<std::string_view, std::string_view>> Items)
	{
		FFieldSpec Spec(ST_F_SELECTION);
		Spec.Selection(Items);
		return Spec;
	}
	// The records of `Comodel` whose many2one field `Inverse` points at this record.
	inline FFieldSpec One2many(std::string_view Comodel, std::string_view Inverse = {})
	{
		FFieldSpec Spec(ST_F_ONE2MANY);
		Spec.Attr("comodel", FValue(Comodel));
		if (!Inverse.empty())
		{ // without it the list is one a compute method gives
			Spec.Attr("inverse", FValue(Inverse));
		}
		return Spec;
	}
	// Links to any number of `Comodel` records, kept in a relation table. Declaring
	// a Many2many back from `Comodel` gives the same links seen from the other side.
	inline FFieldSpec Many2many(std::string_view Comodel)
	{
		FFieldSpec Spec(ST_F_MANY2MANY);
		Spec.Attr("comodel", FValue(Comodel));
		return Spec;
	}
	// The value of a field on a linked record: Related("partner_id.email"). Every
	// step but the last is a many2one field.
	inline FFieldSpec Related(std::string_view Path)
	{
		FFieldSpec Spec(ST_F_RELATED);
		Spec.Attr("related", FValue(Path));
		return Spec;
	}
	// Changes attributes of a field another app defined, leaving the rest alone.
	inline FFieldSpec Override()
	{
		return FFieldSpec(ST_F_KEEP);
	}

	inline constexpr st_ondelete SetNull = ST_OD_SET_NULL, Restrict = ST_OD_RESTRICT, Cascade = ST_OD_CASCADE;

	// ---- declaring models and apps ---------------------------------------------

	class FModelBuilder
	{
		st_modeldef* Def;

	public:
		explicit FModelBuilder(st_modeldef* ModelDef)
			: Def(ModelDef)
		{
		}

		// Take another model's fields and methods (a mixin, or a copy under a new name).
		FModelBuilder& Inherit(std::string_view Parent)
		{
			GApi->def_inherit(Def, Detail::Intern(Parent));
			return *this;
		}
		// Store part of each record in a parent model, reached through a link field.
		FModelBuilder& Delegate(std::string_view Parent, std::string_view LinkField)
		{
			GApi->def_delegate(Def, Detail::Intern(Parent), Detail::Intern(LinkField));
			return *this;
		}
		FModelBuilder& Attr(std::string_view Key, const FValue& Value)
		{
			GApi->def_attr(Def, Detail::Intern(Key), Value.Raw);
			return *this;
		}
		FModelBuilder& Description(std::string_view Text)
		{
			return Attr("description", FValue(Text));
		}
		FModelBuilder& Table(std::string_view Text)
		{
			return Attr("table", FValue(Text));
		}
		FModelBuilder& RecName(std::string_view Text)
		{
			return Attr("rec_name", FValue(Text));
		}
		// The order searches return records in when they do not ask for one: "name, id desc".
		FModelBuilder& Order(std::string_view Spec)
		{
			return Attr("order", FValue(Spec));
		}
		// A model for wizards: its records are thrown away some time after they are made.
		FModelBuilder& Transient(bool bOn = true)
		{
			return Attr("transient", FValue(bOn));
		}
		FModelBuilder& Abstract(bool bOn = true)
		{
			return Attr("abstract", FValue(bOn));
		}
		// No two records may have the same values in these fields. The database keeps
		// the rule; breaking it gives `Message`. `Name` is the rule's own, as in Odoo: "name_uniq".
		FModelBuilder& Unique(std::string_view Name, std::initializer_list<std::string_view> Fields, std::string_view Message)
		{
			std::vector<st_name> Names;
			for (std::string_view Field : Fields)
			{
				Names.push_back(Detail::Intern(Field));
			}
			GApi->def_constraint(Def, ST_C_UNIQUE, Detail::Intern(Name), Names.data(), static_cast<uint32_t>(Names.size()), nullptr, Message.data(), Message.size());
			return *this;
		}
		// Every record must meet these conditions (on its own fields). The database keeps the rule.
		FModelBuilder& Check(std::string_view Name, const FDomain& MustHold, std::string_view Message);
		// Runs `Method` (it takes and returns nothing) on records when one of
		// `Fields` is written; it throws to refuse the change.
		FModelBuilder& Constrains(std::string_view Method, std::initializer_list<std::string_view> Fields)
		{
			std::vector<st_name> Names;
			for (std::string_view Field : Fields)
			{
				Names.push_back(Detail::Intern(Field));
			}
			GApi->def_constraint(Def, ST_C_METHOD, Detail::Intern(Method), Names.data(), static_cast<uint32_t>(Names.size()), nullptr, "", 0);
			return *this;
		}
		// Runs `Method` (it takes and returns nothing) on the record a form is
		// showing when the user changes one of `Fields`, before anything is saved.
		FModelBuilder& Onchange(std::string_view Method, std::initializer_list<std::string_view> Fields)
		{
			std::vector<st_name> Names;
			for (std::string_view Field : Fields)
			{
				Names.push_back(Detail::Intern(Field));
			}
			GApi->def_constraint(Def, ST_C_ONCHANGE, Detail::Intern(Method), Names.data(), static_cast<uint32_t>(Names.size()), nullptr, "", 0);
			return *this;
		}
		// A record rule of this model (Odoo's ir.rule), kept as "<app>.<Key>": the records of the
		// model that meet `Domain` are the ones it lets through, for the operations in `Perms`.
		// A global rule holds for everyone; any other holds where a role switches it on (RuleOn,
		// or an administrator). `Sentence` is what administrators read and switch rules on by.
		FModelBuilder& Rule(std::string_view Key, const FLocText& Sentence, const FDomain& Domain, EPerm Perms = EPerm::All, bool bGlobal = false);
		// Switches the rule `Key` (this app's, or "<app>.<key>") on for the role with the external id `Role`:
		// ST_RULE_ALLOW lets its users see what the rule lets through; ST_RULE_FORBID hides that from
		// them and from every role built on it.
		FModelBuilder& RuleOn(std::string_view Key, std::string_view Role, st_rule_mode Mode = ST_RULE_ALLOW)
		{
			GApi->def_rule_on(Def, Detail::Intern(Key), Detail::Intern(Role), Mode);
			return *this;
		}
		// Each of its records is about one field of the record it belongs to, named in `Field` (a
		// change in a record's history): who may not see that field is not shown the record either.
		FModelBuilder& AboutField(std::string_view Field)
		{
			return Attr("about_field", FValue(Field));
		}
		// Its records are made, changed and deleted by code alone, under Sudo(); a request only reads them.
		FModelBuilder& ByCode(bool bOn = true)
		{
			return Attr("by_code", FValue(bOn));
		}
		// Off: the model does not keep create_date and write_date for its records.
		FModelBuilder& LogAccess(bool bOn)
		{
			return Attr("log_access", FValue(bOn));
		}

		FModelBuilder& Field(std::string_view Name, const FFieldSpec& Spec)
		{
			st_name NameId = Detail::Intern(Name);
			GApi->def_field(Def, NameId, Spec.Type);
			for (const auto& Kv : Spec.Attrs)
			{
				GApi->def_field_attr(Def, NameId, Detail::Intern(Kv.first), Kv.second.Raw);
			}
			return *this;
		}

		// Implement or override a method. `Field` must be a stateless callable taking
		// (TCall<R(A...)>& Self, A...); Self.Super(...) runs the next implementation.
		template <class R, class... A, class F>
		FModelBuilder& Method(const TMethod<R(A...)>& Key, F)
		{
			static_assert(std::is_default_constructible_v<F>, "method implementations must be stateless (no captures)");
			if (!Key.Id)
			{
				throw FError(std::string("method key '") + Key.Text + "' is not bound");
			}
			GApi->def_method(Def, Key.Id, reinterpret_cast<void*>(&Detail::TTramp<F, R, A...>::Fn), &Detail::TThunk<R, A...>::Fn);
			return *this;
		}
	};

	class FApp
	{
		st_appdef* Def;

	public:
		explicit FApp(st_appdef* AppDef)
			: Def(AppDef)
		{
		}

		FModelBuilder Model(std::string_view Name)
		{
			return FModelBuilder(GApi->def_model(Def, Detail::Intern(Name), 0));
		}
		FModelBuilder Extend(std::string_view Name)
		{
			return FModelBuilder(GApi->def_model(Def, Detail::Intern(Name), 1));
		}

		// A service object the host creates on demand, one per scope.
		template <class S>
		FApp& Service(std::string_view Name, st_scope Scope = ST_SCOPE_DATABASE)
		{
			GApi->def_service(Def, Detail::Intern(Name), Scope, &Detail::TServiceTramp<S>::Make, &Detail::TServiceTramp<S>::Free);
			return *this;
		}
		template <class F>
		FApp& OnInstall(F)
		{
			GApi->def_hook(Def, ST_HOOK_INSTALL, &Detail::THookTramp<F>::Fn);
			return *this;
		}
		template <class F>
		FApp& OnUninstall(F)
		{
			GApi->def_hook(Def, ST_HOOK_UNINSTALL, &Detail::THookTramp<F>::Fn);
			return *this;
		}
		// Handler(FEnv Env, const FValue* Args, uint32_t ArgCount), called while this app is installed.
		template <class F>
		FApp& Subscribe(std::string_view Event, F)
		{
			GApi->def_subscribe(Def, Detail::Intern(Event), &Detail::TEventTramp<F>::Fn, nullptr);
			return *this;
		}
		// A step that runs once when a database that has this app at an older version
		// meets this one: App.Migrate("1.2", [](FEnv Env) { ... }). Steps run oldest first,
		// after the tables have their new columns and before the data files are loaded again.
		template <class F>
		FApp& Migrate(std::string_view Version, F)
		{
			GApi->def_migration(Def, Version.data(), Version.size(), &Detail::THookTramp<F>::Fn);
			return *this;
		}
		// A file of records to load when the app is installed or upgraded. The build
		// does this for the files app.json lists under "data"; an app compiled into
		// the host gives the text itself. `Bytes` must outlive the app.
		FApp& Data(std::string_view Name, std::string_view Bytes)
		{
			GApi->def_data(Def, Name.data(), Name.size(), Bytes.data(), Bytes.size());
			return *this;
		}
		// One language's texts, as a .po file. The build does this for i18n/*.po.
		FApp& Texts(std::string_view Lang, std::string_view Bytes)
		{
			GApi->def_texts(Def, Lang.data(), Lang.size(), Bytes.data(), Bytes.size());
			return *this;
		}
		// Model classes (see Model.h): App.Register<FSaleOrder, FSaleOrderLine>();
		template <class... M>
		FApp& Register();
	};

	namespace Detail
	{

		template <auto DefineFn>
		struct TDefineTramp
		{
			static int STRATA_CALL Fn(const st_host_api* Api, st_appdef* AppDef) noexcept
			{
				GApi = Api;
				try
				{
					BindKeys();
					FApp App(AppDef);
					DefineFn(App);
					return 1;
				}
				catch (const std::exception& Exception)
				{
					Api->def_fail(AppDef, Exception.what(), std::strlen(Exception.what()));
				}
				catch (...)
				{
					Api->def_fail(AppDef, "unknown error", 13);
				}
				return 0;
			}
		};

		inline st_app_info MakeInfo(const char* Name, const char* Version, const char* Depends, const char* Summary,
		                            int(STRATA_CALL* Define)(const st_host_api*, st_appdef*))
		{
			st_app_info Info{};
			Info.abi_version = STRATA_ABI_VERSION;
			Info.struct_size = sizeof(st_app_info);
			Info.layout_hash = STRATA_LAYOUT_HASH;
			Info.name = Name;
			Info.version = Version;
			Info.depends = Depends;
			Info.summary = Summary;
			Info.define = Define;
			return Info;
		}

	} // namespace Detail
	inline FModelBuilder& FModelBuilder::Check(std::string_view Name, const FDomain& MustHold, std::string_view Message)
	{
		const st_domain Raw = MustHold.Raw();
		GApi->def_constraint(Def, ST_C_CHECK, Detail::Intern(Name), nullptr, 0, &Raw, Message.data(), Message.size());
		return *this;
	}
	inline FModelBuilder& FModelBuilder::Rule(std::string_view Key, const FLocText& Sentence, const FDomain& Domain, EPerm Perms, bool bGlobal)
	{
		const st_domain Raw = Domain.Raw();
		const std::string TextKey = std::string(Sentence.GetNamespace()) + "," + Sentence.GetKey();
		GApi->def_rule(Def, Detail::Intern(Key), Detail::Intern(TextKey), Sentence.GetSource(), std::strlen(Sentence.GetSource()), &Raw, static_cast<uint32_t>(Perms),
		               bGlobal ? ST_RULE_GLOBAL : 0);
		return *this;
	}

} // namespace Strata

// An app compiled into the host executable. `Ident` becomes its entry function.
#define STRATA_STATIC_APP(Ident, Name, Version, Depends)                                      \
	static void Ident##Define(::Strata::FApp& App);                                           \
	static const st_app_info* STRATA_CALL Ident()                                             \
	{                                                                                         \
		static const st_app_info Info = ::Strata::Detail::MakeInfo(                           \
			Name, Version, Depends, "", &::Strata::Detail::TDefineTramp<&Ident##Define>::Fn); \
		return &Info;                                                                         \
	}                                                                                         \
	static void Ident##Define([[maybe_unused]] ::Strata::FApp& App)

// An app built as its own library. Name, version and dependencies come from
// app.json through the build (see cmake/StrataApp.cmake).
#define STRATA_APP()                                                                     \
	static void StrataDefineApp(::Strata::FApp& App);                                    \
	void StrataAppFiles(::Strata::FApp& App); /* written by the build: data and i18n */  \
	static void StrataDefineAll(::Strata::FApp& App)                                     \
	{                                                                                    \
		StrataDefineApp(App);                                                            \
		StrataAppFiles(App);                                                             \
	}                                                                                    \
	extern "C" STRATA_EXPORT const st_app_info* STRATA_CALL strata_app_entry(void);      \
	extern "C" STRATA_EXPORT const st_app_info* STRATA_CALL strata_app_entry(void)       \
	{                                                                                    \
		static const st_app_info Info = ::Strata::Detail::MakeInfo(                      \
			STRATA_APP_NAME, STRATA_APP_VERSION, STRATA_APP_DEPENDS, STRATA_APP_SUMMARY, \
			&::Strata::Detail::TDefineTramp<&StrataDefineAll>::Fn);                      \
		return &Info;                                                                    \
	}                                                                                    \
	static void StrataDefineApp([[maybe_unused]] ::Strata::FApp& App)

// Texts people read; see FLocText. LOCTEXT takes its namespace from LOCTEXT_NAMESPACE.
#define NSLOCTEXT(Namespace, Key, Source) ::Strata::FLocText(Namespace, Key, Source)
#define LOCTEXT(Key, Source) ::Strata::FLocText(LOCTEXT_NAMESPACE, Key, Source)
