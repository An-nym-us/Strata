// PostgreSQL's binary form of the column types Strata's tables have: what COPY ... (FORMAT binary)
// takes in, what a query answers in when asked for it, and a list of ids as a statement's parameter.
// Every number is big-endian; the forms are those of PostgreSQL's own *_send and *_recv functions.
// libpq carries all of it; nothing here speaks to the server.
#pragma once

#include "storage/PostgresSql.h"
#include "basics/Crypto.h"
#include "storage/Store.h"

#include <bit>
#include <charconv>
#include <cmath>
#include <type_traits>

namespace Strata::Core::Wire
{
	// The column types Odoo itself uses, so a table reads the same from either side.
	inline FSql SqlType(uint32_t Ftype, int Digits = -1)
	{
		switch (Ftype)
		{
			case ST_F_BOOL:
				return "boolean";
			case ST_F_INT:
			case ST_F_MANY2ONE:
				return "bigint";
			case ST_F_FLOAT:
				return Digits >= 0 ? FSql("numeric") : FSql("double precision");
			case ST_F_MONETARY:
				return "numeric";
			case ST_F_DATE:
				return "date";
			case ST_F_DATETIME:
				return "timestamp";
			case ST_F_BINARY:
				return "bytea";
			case ST_F_JSON:
				return "jsonb";
			default:
				return "text";
		}
	}

	// A value in the text form PostgreSQL reads; not for null.
	inline std::string AsText(const FVal& Value)
	{
		switch (Value.Type)
		{
			case ST_BOOL:
				return Value.IntValue ? "t" : "f";
			case ST_INT:
			case ST_REF:
				return std::to_string(Value.IntValue);
			case ST_FLOAT:
			{ // the shortest text that names this very number: 0.1 is kept as 0.1 in a numeric column
				char Buffer[40];
				return std::string(Buffer, std::to_chars(Buffer, Buffer + sizeof Buffer, Value.FloatValue).ptr);
			}
			case ST_DATE:
				return FDateValue{Value.IntValue}.ToString();
			case ST_DATETIME:
				return FDatetimeValue{Value.IntValue}.ToString();
			case ST_BYTES:
			{ // bytea reads its bytes as hexadecimal after "\x"
				return "\\x" + Crypto::Hex(Value.StringValue);
			}
			default:
				return Value.StringValue;
		}
	}

	// PostgreSQL counts from 2000-01-01, Strata from 1970-01-01.
	constexpr int64_t EpochDays = 10957, EpochMicros = EpochDays * 86400000000LL;

	enum class EForm : uint8_t
	{
		Other, // a type this file does not know: the value travels as text
		Bool,
		Int8,
		Float8,
		Numeric,
		Text,
		Date,
		Timestamp,
		Bytes,
		Json
	};

	// The form of a column, by its type as PostgreSQL's format_type writes it.
	inline EForm FormOf(std::string_view Type)
	{
		return Type == "bigint"                        ? EForm::Int8
		       : Type == "text"                        ? EForm::Text
		       : Type == "boolean"                     ? EForm::Bool
		       : Type == "numeric"                     ? EForm::Numeric
		       : Type == "double precision"            ? EForm::Float8
		       : Type == "timestamp without time zone" ? EForm::Timestamp
		       : Type == "date"                        ? EForm::Date
		       : Type == "bytea"                       ? EForm::Bytes
		       : Type == "jsonb"                       ? EForm::Json
		                                               : EForm::Other;
	}

	template <class FNumber>
	void Put(std::string& Out, FNumber Number)
	{
		auto Bits = static_cast<std::make_unsigned_t<FNumber>>(Number);
		char Bytes[sizeof(FNumber)];
		for (size_t At = sizeof(FNumber); At-- > 0;)
		{
			Bytes[At] = static_cast<char>(Bits & 0xFF);
			Bits = static_cast<decltype(Bits)>(Bits >> 8 * (sizeof(FNumber) > 1));
		}
		Out.append(Bytes, sizeof Bytes);
	}

	template <class FNumber>
	FNumber Take(const char* From)
	{
		std::make_unsigned_t<FNumber> Bits = 0;
		for (size_t At = 0; At < sizeof(FNumber); ++At)
		{
			Bits = static_cast<decltype(Bits)>((Bits << 8 * (sizeof(FNumber) > 1)) | static_cast<unsigned char>(From[At]));
		}
		return static_cast<FNumber>(Bits);
	}

	// A numeric is written in groups of four decimal digits: how many groups, the place of the first
	// one, the sign, the digits after the point, then the groups.
	constexpr uint16_t NumericNegative = 0x4000;

	inline void PutNumeric(std::string& Out, double Value)
	{
		char Text[400]; // the longest double without an exponent has 309 digits before the point
		const auto Written = std::to_chars(Text, Text + sizeof Text, std::fabs(Value), std::chars_format::fixed);
		const std::string_view All(Text, static_cast<size_t>(Written.ptr - Text));
		const size_t Point = std::min(All.find('.'), All.size());
		std::string Whole(All.substr(0, Point)), Part(Point < All.size() ? All.substr(Point + 1) : std::string_view());
		const size_t Scale = Part.size();
		Whole.insert(0, (4 - Whole.size() % 4) % 4, '0');
		Part.append((4 - Part.size() % 4) % 4, '0');
		const std::string Digits = Whole + Part;
		std::vector<int16_t> Groups;
		for (size_t At = 0; At < Digits.size(); At += 4)
		{
			int16_t Group = 0;
			std::from_chars(Digits.data() + At, Digits.data() + At + 4, Group);
			Groups.push_back(Group);
		}
		int Weight = static_cast<int>(Whole.size() / 4) - 1;
		size_t First = 0, Last = Groups.size();
		for (; First < Last && Groups[First] == 0; ++First, --Weight)
		{
		}
		for (; Last > First && Groups[Last - 1] == 0; --Last)
		{
		}
		const bool bZero = First == Last;
		Put(Out, static_cast<int32_t>(8 + 2 * (Last - First)));
		Put(Out, static_cast<int16_t>(Last - First));
		Put(Out, static_cast<int16_t>(bZero ? 0 : Weight));
		Put(Out, static_cast<uint16_t>(Value < 0 && !bZero ? NumericNegative : 0));
		Put(Out, static_cast<int16_t>(Scale));
		for (size_t At = First; At < Last; ++At)
		{
			Put(Out, Groups[At]);
		}
	}

	// `Length`: the bytes the value has. What PostgreSQL never sends, groups that are not there or are no four decimal
	// digits, is refused: the answer is not read beyond its end, whoever sent it.
	inline double TakeNumeric(const char* From, size_t Length)
	{
		const int Count = Length >= 8 ? Take<int16_t>(From) : -1, Weight = Length >= 8 ? Take<int16_t>(From + 2) : 0;
		if (Count < 0 || Length != 8 + 2 * static_cast<size_t>(Count))
		{
			throw FError("PostgreSQL answered a number Strata cannot read");
		}
		const uint16_t Sign = Take<uint16_t>(From + 4);
		if (Sign > NumericNegative)
		{
			return std::nan(""); // or endless: nothing Strata stores
		}
		// As text in between, so that the number read is the one its decimal digits name.
		std::string Text = Sign == NumericNegative ? "-0" : "0";
		for (int At = 0; At < Count; ++At)
		{
			const int16_t Digits = Take<int16_t>(From + 8 + 2 * static_cast<ptrdiff_t>(At));
			if (Digits < 0 || Digits > 9999)
			{
				throw FError("PostgreSQL answered a number Strata cannot read");
			}
			const std::string Group = std::to_string(Digits);
			Text.append(4 - Group.size(), '0').append(Group);
		}
		Text += "e" + std::to_string(4 * (Weight + 1 - Count));
		double Value = 0;
		std::from_chars(Text.data(), Text.data() + Text.size(), Value);
		return Value;
	}

	// Adds one value, its length first. False: this value has no such form here, and nothing can be sent this way.
	inline bool PutValue(std::string& Out, EForm Form, const FVal& Value)
	{
		if (Value.IsNull())
		{
			Put(Out, int32_t(-1));
			return true;
		}
		const bool bWhole = Value.Type == ST_INT || Value.Type == ST_REF;
		switch (Form)
		{
			case EForm::Bool:
				Put(Out, int32_t(1));
				Out += static_cast<char>(Value.IntValue != 0);
				return Value.Type == ST_BOOL;
			case EForm::Int8:
				Put(Out, int32_t(8));
				Put(Out, Value.IntValue);
				return bWhole;
			case EForm::Float8:
				Put(Out, int32_t(8));
				Put(Out, std::bit_cast<uint64_t>(Value.FloatValue));
				return Value.Type == ST_FLOAT;
			case EForm::Numeric:
				if (Value.Type != ST_FLOAT || !std::isfinite(Value.FloatValue))
				{
					return false;
				}
				PutNumeric(Out, Value.FloatValue);
				return true;
			case EForm::Date:
				Put(Out, int32_t(4));
				Put(Out, static_cast<int32_t>(Value.IntValue - EpochDays));
				return Value.Type == ST_DATE;
			case EForm::Timestamp:
				Put(Out, int32_t(8));
				Put(Out, Value.IntValue - EpochMicros);
				return Value.Type == ST_DATETIME;
			case EForm::Text:
			case EForm::Bytes:
			case EForm::Json:
				// A length that does not fit in four bytes would wrap, and what follows it would be read as other values
				// and rows: such a value goes the other way, where PostgreSQL refuses it (a value has 1 GB at the most).
				if (Value.Type != static_cast<uint32_t>(Form == EForm::Bytes ? ST_BYTES : ST_STR) || Value.StringValue.size() >= size_t(INT32_MAX))
				{
					return false; // untested (without the size): only for a value of 2 GB, beyond what a request may carry
				}
				Put(Out, static_cast<int32_t>(Value.StringValue.size() + (Form == EForm::Json)));
				if (Form == EForm::Json)
				{
					Out += '\1'; // the version of jsonb's form
				}
				Out += Value.StringValue;
				return true;
			case EForm::Other:
				break;
		}
		return false;
	}

	// A bigint[] as a parameter.
	inline std::string Ids(const std::vector<st_id>& List)
	{
		std::string Out;
		Out.reserve(20 + 12 * List.size());
		Put(Out, int32_t(List.empty() ? 0 : 1)); // dimensions
		Put(Out, int32_t(0));                    // no nulls in it
		Put(Out, int32_t(20));                   // of bigint
		if (!List.empty())
		{
			Put(Out, static_cast<int32_t>(List.size()));
			Put(Out, int32_t(1)); // counted from 1
		}
		for (const st_id Id : List)
		{
			Put(Out, int32_t(8));
			Put(Out, int64_t(Id));
		}
		return Out;
	}
} // namespace Strata::Core::Wire
