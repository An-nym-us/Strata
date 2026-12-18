// Values: one value of a field, as the host keeps it and as an app sees it.
#include "basics/Values.h"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstring>
#include <optional>
#include <random>

namespace Strata::Core
{

	FVal FVal::From(const st_value& Value)
	{
		FVal Result;
		Result.Type = Value.type;
		switch (Value.type)
		{
			case ST_BOOL:
			case ST_INT:
			case ST_REF:
			case ST_DATE:
			case ST_DATETIME:
			case ST_ENVREF:
				Result.IntValue = Value.u.i;
				break;
			case ST_FLOAT:
				Result.FloatValue = Value.u.f;
				break;
			case ST_STR:
			case ST_BYTES:
				Result.StringValue.assign(Value.u.s, Value.len);
				break;
			case ST_IDS:
			case ST_IDS_ADD:
			case ST_IDS_REMOVE: // the numbers as their bytes: a list is rare, and every value would carry room for one
				Result.StringValue.assign(reinterpret_cast<const char*>(Value.u.ids), Value.len * sizeof(st_id));
				break; // untested: what follows only ends it too
			case ST_NULL:
				break;
			default:
				throw FFault("a value of a kind this host cannot keep (" + std::to_string(Value.type) + ")");
		}
		return Result;
	}

	st_value FVal::View() const
	{
		st_value Value{};
		Value.type = Type;
		switch (Type)
		{
			case ST_BOOL:
			case ST_INT:
			case ST_REF:
			case ST_DATE:
			case ST_DATETIME:
			case ST_ENVREF:
				Value.u.i = IntValue;
				break;
			case ST_FLOAT:
				Value.u.f = FloatValue;
				break;
			case ST_STR:
			case ST_BYTES:
				Value.len = static_cast<uint32_t>(StringValue.size());
				Value.u.s = StringValue.data();
				break;
			case ST_IDS:
			case ST_IDS_ADD:
			case ST_IDS_REMOVE:
				Value.len = static_cast<uint32_t>(StringValue.size() / sizeof(st_id));
				Value.u.ids = reinterpret_cast<const st_id*>(StringValue.data());
				break; // untested: what follows only ends it too
			default:
				break;
		}
		return Value;
	}

	std::string FVal::Text() const
	{
		switch (Type)
		{
			case ST_BOOL:
				return IntValue ? "true" : "false";
			case ST_INT:
			case ST_REF:
				return std::to_string(IntValue);
			case ST_FLOAT:
			{ // the fewest digits that read back as the same number, never 1e+05; the widest double takes some 330
				char Digits[400];
				const std::to_chars_result End = std::to_chars(Digits, Digits + sizeof Digits, FloatValue, std::chars_format::fixed);
				return std::string(Digits, End.ptr);
			}
			case ST_STR:
				return StringValue;
			case ST_DATE:
				return FDateValue{IntValue}.ToString();
			case ST_DATETIME:
				return FDatetimeValue{IntValue}.ToString();
			case ST_BYTES:
				return std::to_string(StringValue.size()) + " bytes";
			default:
				return "";
		}
	}

	int Compare(const FVal& Left, const FVal& Right)
	{
		if (Left.IsNull() || Right.IsNull())
		{
			return static_cast<int>(!Left.IsNull()) - static_cast<int>(!Right.IsNull());
		}
		if (Left.IsText() && Right.IsText())
		{
			return Left.StringValue.compare(Right.StringValue) < 0 ? -1 : (Left.StringValue == Right.StringValue ? 0 : 1);
		}
		if (Left.IsText() || Right.IsText())
		{
			return Left.IsText() ? 1 : -1;
		}
		double LeftNumber = Left.Num(), RightNumber = Right.Num();
		return LeftNumber < RightNumber ? -1 : (LeftNumber > RightNumber ? 1 : 0);
	}

} // namespace Strata::Core
