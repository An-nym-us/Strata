// Values: one value of a field, as the host keeps it and as an app sees it.
#include "Core.h"

#include "EnvParts.h"

#include <algorithm>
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
			default:
				Result.Type = ST_NULL;
				break;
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

	const char* TypeName(uint32_t Type)
	{
		switch (Type)
		{
			case ST_F_BOOL:
				return "boolean";
			case ST_F_INT:
				return "integer";
			case ST_F_FLOAT:
				return "float";
			case ST_F_CHAR:
				return "char";
			case ST_F_TEXT:
				return "text";
			case ST_F_SELECTION:
				return "selection";
			case ST_F_MANY2ONE:
				return "many2one";
			case ST_F_ONE2MANY:
				return "one2many";
			case ST_F_MANY2MANY:
				return "many2many";
			case ST_F_DATE:
				return "date";
			case ST_F_DATETIME:
				return "datetime";
			case ST_F_MONETARY:
				return "monetary";
			case ST_F_HTML:
				return "html";
			case ST_F_BINARY:
				return "binary";
			case ST_F_JSON:
				return "json";
			default:
				return "?";
		}
	}

	char Kind(uint32_t Type)
	{
		switch (Type)
		{
			case ST_F_FLOAT:
			case ST_F_MONETARY:
				return 'f';
			case ST_F_CHAR:
			case ST_F_TEXT:
			case ST_F_SELECTION:
			case ST_F_HTML:
			case ST_F_BINARY:
			case ST_F_JSON:
				return 's';
			default:
				return 'i';
		}
	}

	bool Coerce(const FField& Field, const FVal& In, FVal& Out, std::string& Err)
	{
		Out = FVal{};
		if (IsMany(Field.Type))
		{
			Err = "expects a list of record ids";
			return false;
		}
		if (In.IsNull())
		{
			return true;
		}
		if (In.Type == ST_ENVREF)
		{ // read as a plain number it would be a record id: user 1, company 3
			Err = "was given a stand-in for the user (UserId, UserPartner, UserCompany, UserCompanies), which only a record rule can hold";
			return false;
		}
		switch (Field.Type)
		{
			case ST_F_BOOL:
				if (In.Type == ST_STR)
				{
					Err = "expects true or false";
					return false;
				}
				Out.Type = ST_BOOL;
				Out.IntValue = In.Type == ST_FLOAT ? In.FloatValue != 0 : In.IntValue != 0;
				return true;
			case ST_F_INT:
				if (In.Type == ST_STR)
				{
					Err = "expects a whole number";
					return false;
				}
				Out.Type = ST_INT;
				Out.IntValue = In.Type == ST_FLOAT ? static_cast<int64_t>(In.FloatValue) : In.IntValue;
				return true;
			case ST_F_MANY2ONE:
				if (In.Type == ST_STR || In.Type == ST_FLOAT)
				{
					Err = "expects a record id";
					return false;
				}
				if (In.IntValue > 0)
				{
					Out.Type = ST_REF;
					Out.IntValue = In.IntValue;
				}
				return true;
			case ST_F_FLOAT:
			case ST_F_MONETARY:
				if (In.Type != ST_FLOAT && In.Type != ST_INT && In.Type != ST_BOOL)
				{
					Err = "expects a number";
					return false;
				}
				Out.Type = ST_FLOAT;
				Out.FloatValue = In.Num();
				Out.FloatValue = RoundDigits(Out.FloatValue, Field.Digits);
				return true;
			case ST_F_DATE:
			{
				FDateValue Date;
				if (In.Type == ST_DATE)
				{
					Date.Days = In.IntValue;
				}
				else if (In.Type == ST_DATETIME)
				{
					Date = FDatetimeValue{In.IntValue}.Date();
				}
				else if (In.Type != ST_STR || !FDateValue::Parse(In.StringValue, Date))
				{
					Err = "expects a date, like 2026-12-31";
					return false;
				}
				Out.Type = ST_DATE;
				Out.IntValue = Date.Days;
				return true;
			}
			case ST_F_DATETIME:
			{
				FDatetimeValue Moment;
				if (In.Type == ST_DATETIME)
				{
					Moment.Micros = In.IntValue;
				}
				else if (In.Type == ST_DATE)
				{
					Moment.Micros = In.IntValue * Detail::MicrosPerDay;
				}
				else if (In.Type != ST_STR || !FDatetimeValue::Parse(In.StringValue, Moment))
				{
					Err = "expects a date and time, like 2026-12-31 23:59:59";
					return false;
				}
				Out.Type = ST_DATETIME;
				Out.IntValue = Moment.Micros;
				return true;
			}
			case ST_F_BINARY:
				if (!In.IsText())
				{
					Err = "expects bytes";
					return false;
				}
				Out = In;
				Out.Type = ST_BYTES;
				return true;
			case ST_F_JSON:
				if (In.Type != ST_STR || !NormalizeJson(In.StringValue, Out.StringValue))
				{
					Err = "expects JSON";
					return false;
				}
				Out.Type = ST_STR;
				return true;
			case ST_F_SELECTION:
				if (In.Type != ST_STR)
				{
					Err = "expects one of its choices";
					return false;
				}
				if (std::none_of(Field.Selection.begin(), Field.Selection.end(), [&](const auto& Kv)
				{ return Kv.first == In.StringValue; }))
				{
					Err = "does not have the choice '" + In.StringValue + "'";
					return false;
				}
				Out = In;
				return true;
			default:
				if (In.Type != ST_STR)
				{
					Err = "expects text";
					return false;
				}
				Out = In;
				if (Field.Size && Out.StringValue.size() > Field.Size)
				{ // cut to its size, counted in characters, never inside one
					size_t At = 0;
					for (uint32_t Count = 0; At < Out.StringValue.size() && Count < Field.Size; ++Count)
					{
						for (++At; At < Out.StringValue.size() && (static_cast<unsigned char>(Out.StringValue[At]) & 0xC0) == 0x80; ++At)
						{
						}
					}
					Out.StringValue.resize(At);
				}
				return true;
		}
	}

} // namespace Strata::Core
