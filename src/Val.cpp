// Values: one value of a field, as the host keeps it and as an app sees it.
#include "Core.h"

#include "EnvParts.h"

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
			case ST_F_REFERENCE:
				return "reference";
			default:
				return "?";
		}
	}

	bool HasChoice(const FField& Field, std::string_view Choice)
	{
		return std::any_of(Field.Selection.begin(), Field.Selection.end(), [&](const auto& ValueAndLabel)
		{ return ValueAndLabel.first == Choice; });
	}

	char KindLetter(uint32_t Type)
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
			case ST_F_REFERENCE:
				return 's';
			default:
				return 'i';
		}
	}

	std::string FReferred::Text() const
	{
		return Model + "," + std::to_string(Id);
	}

	bool FReferred::Parse(std::string_view Text, FReferred& Out)
	{
		const size_t Comma = Text.find(',');
		if (Comma == std::string_view::npos || Comma == 0)
		{
			return false;
		}
		const std::string_view Number = Text.substr(Comma + 1);
		Out.Model = Text.substr(0, Comma);
		Out.Id = 0; // and stays so when the number is none, or too big
		return std::from_chars(Number.data(), Number.data() + Number.size(), Out.Id).ptr == Number.data() + Number.size() && Out.Id > 0;
	}

	// The kinds of value ConvertToFieldType() tells apart. Each gives false, and why, for what does not fit.
	namespace
	{
		bool Refused(std::string& ErrorText, std::string Why)
		{
			ErrorText = std::move(Why);
			return false;
		}

		bool ConvertWhole(uint32_t Type, const FVal& In, FVal& Out, std::string& ErrorText)
		{
			if (In.Type == ST_STR || (Type == ST_F_MANY2ONE && In.Type == ST_FLOAT))
			{
				return Refused(ErrorText, Type == ST_F_BOOL ? "expects true or false" : Type == ST_F_INT ? "expects a whole number"
				                                                                                         : "expects a record id");
			}
			if (Type == ST_F_BOOL)
			{
				Out.Type = ST_BOOL;
				Out.IntValue = In.Type == ST_FLOAT ? In.FloatValue != 0 : In.IntValue != 0;
			}
			else if (Type == ST_F_INT)
			{
				Out.Type = ST_INT;
				Out.IntValue = In.Type == ST_FLOAT ? static_cast<int64_t>(In.FloatValue) : In.IntValue;
			}
			else if (In.IntValue > 0)
			{
				Out.Type = ST_REF;
				Out.IntValue = In.IntValue;
			}
			return true;
		}

		bool ConvertNumber(const FField& Field, const FVal& In, FVal& Out, std::string& ErrorText)
		{
			if (In.Type != ST_FLOAT && In.Type != ST_INT && In.Type != ST_BOOL)
			{
				return Refused(ErrorText, "expects a number");
			}
			Out.Type = ST_FLOAT;
			Out.FloatValue = RoundDigits(In.Num(), Field.Digits);
			return true;
		}

		bool ConvertDate(const FVal& In, FVal& Out, std::string& ErrorText)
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
				return Refused(ErrorText, "expects a date, like 2026-12-31");
			}
			Out.Type = ST_DATE;
			Out.IntValue = Date.Days;
			return true;
		}

		bool ConvertMoment(const FVal& In, FVal& Out, std::string& ErrorText)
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
				return Refused(ErrorText, "expects a date and time, like 2026-12-31 23:59:59");
			}
			Out.Type = ST_DATETIME;
			Out.IntValue = Moment.Micros;
			return true;
		}

		bool ConvertReference(const FField& Field, const FVal& In, FVal& Out, std::string& ErrorText)
		{
			FReferred To;
			if (!FReferred::Parse(In.StringValue, To))
			{
				return Refused(ErrorText, "expects a model and a record id, like \"res.partner,5\"");
			}
			if (!HasChoice(Field, To.Model))
			{
				return Refused(ErrorText, "does not link to '" + To.Model + "'");
			}
			Out.Type = ST_STR;
			Out.StringValue = To.Text();
			return true;
		}

		bool ConvertText(const FField& Field, const FVal& In, FVal& Out, std::string& ErrorText)
		{
			if (In.Type != ST_STR)
			{
				return Refused(ErrorText, "expects text");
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
	} // namespace

	bool ConvertToFieldType(const FField& Field, const FVal& In, FVal& Out, std::string& ErrorText)
	{
		Out = FVal{};
		if (IsMany(Field.Type))
		{
			return Refused(ErrorText, "expects a list of record ids");
		}
		if (In.IsNull())
		{
			return true;
		}
		if (In.Type == ST_ENVREF)
		{ // read as a plain number it would be a record id: user 1, company 3
			return Refused(ErrorText, "was given a stand-in for the user (UserId, UserPartner, UserCompany, UserCompanies), which only a record rule can hold");
		}
		switch (Field.Type)
		{
			case ST_F_BOOL:
			case ST_F_INT:
			case ST_F_MANY2ONE:
				return ConvertWhole(Field.Type, In, Out, ErrorText);
			case ST_F_FLOAT:
			case ST_F_MONETARY:
				return ConvertNumber(Field, In, Out, ErrorText);
			case ST_F_DATE:
				return ConvertDate(In, Out, ErrorText);
			case ST_F_DATETIME:
				return ConvertMoment(In, Out, ErrorText);
			case ST_F_REFERENCE:
				return ConvertReference(Field, In, Out, ErrorText);
			case ST_F_BINARY:
				if (!In.IsText())
				{
					return Refused(ErrorText, "expects bytes");
				}
				Out = In;
				Out.Type = ST_BYTES;
				return true;
			case ST_F_JSON:
				if (!NormalizeJson(In.StringValue, Out.StringValue))
				{
					return Refused(ErrorText, "expects JSON");
				}
				Out.Type = ST_STR;
				return true;
			case ST_F_SELECTION:
				if (In.Type != ST_STR)
				{
					return Refused(ErrorText, "expects one of its choices");
				}
				Out = In;
				return HasChoice(Field, In.StringValue) || Refused(ErrorText, "does not have the choice '" + In.StringValue + "'");
			default:
				return ConvertText(Field, In, Out, ErrorText);
		}
	}

} // namespace Strata::Core
