// What a field can hold: a value brought to the type its field keeps, or refused with a reason.
#include "models/Field.h"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstring>
#include <optional>
#include <random>

namespace Strata::Core
{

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
			const bool bBeyondWhole = In.Type == ST_FLOAT && !(In.FloatValue >= -0x1p63 && In.FloatValue < 0x1p63); // and not a number
			if (In.Type == ST_STR || (Type == ST_F_MANY2ONE && In.Type == ST_FLOAT) || (Type == ST_F_INT && bBeyondWhole))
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
			if (In.StringValue.find('\0') != std::string::npos)
			{ // PostgreSQL would keep it only up to there, with no word of it: said here for a default that is declared too
				return Refused(ErrorText, "takes UTF-8 text without zero bytes");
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
