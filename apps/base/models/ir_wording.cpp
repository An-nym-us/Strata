// What a field holds, written out as a person reads it (base/models/ir_wording.h). How a language writes a number, an amount
// and a day is ICU's to know: Windows has it, and Linux as a package.
#include "Strata/BaseModels.h"
#include <base/models/ir_wording.h>
#include "access/Access.h"

#ifdef _WIN32
#	include <icu.h>
#else
#	include <unicode/udat.h>
#	include <unicode/unum.h>
#	include <unicode/ustring.h>
#endif

#include <charconv>
#include <functional>
#include <memory>

#define LOCTEXT_NAMESPACE "Base"

namespace Strata
{

	using namespace Core;

	namespace
	{

		std::u16string Wide(std::string_view Text)
		{
			std::u16string Out(Text.size() + 1, u'\0');
			int32_t Length = 0;
			UErrorCode Trouble = U_ZERO_ERROR;
			u_strFromUTF8(Out.data(), static_cast<int32_t>(Out.size()), &Length, Text.data(), static_cast<int32_t>(Text.size()), &Trouble);
			Out.resize(static_cast<size_t>(Length));
			return Out;
		}

		// What a call of ICU's writes into the room it is given, as UTF-8. None of what is written here is longer than this.
		std::string Written(const std::function<int32_t(UChar*, int32_t, UErrorCode*)>& Write)
		{
			UChar Room[512];
			UErrorCode Trouble = U_ZERO_ERROR;
			const int32_t Length = Write(Room, 512, &Trouble);
			if (U_FAILURE(Trouble)) // untested (never so): ICU without its own data
			{
				throw FError(std::string("a value could not be written out: ") + u_errorName(Trouble)); // untested: ICU without its own data
			}
			char Out[2048];
			int32_t Bytes = 0;
			u_strToUTF8(Out, sizeof Out, &Bytes, Room, Length, &Trouble);
			return std::string(Out, static_cast<size_t>(Bytes));
		}

		std::string LanguageOf(const Strata::FEnv& Env)
		{
			const std::string Lang = Env.Lang();
			return Lang.empty() ? "en_US" : Lang;
		}

		using FNumberStyle = std::unique_ptr<UNumberFormat, decltype(&unum_close)>;
		FNumberStyle NumberStyle(const std::string& Lang, UNumberFormatStyle Kind, int Least, int Most)
		{
			UErrorCode Trouble = U_ZERO_ERROR;
			FNumberStyle Out(unum_open(Kind, nullptr, 0, Lang.c_str(), nullptr, &Trouble), &unum_close);
			unum_setAttribute(Out.get(), UNUM_MIN_FRACTION_DIGITS, Least);
			unum_setAttribute(Out.get(), UNUM_MAX_FRACTION_DIGITS, Most);
			unum_setAttribute(Out.get(), UNUM_ROUNDING_MODE, UNUM_ROUND_HALFUP);
			return Out;
		}

		// A whole number as the language groups its digits; never through a double, which loses them above 2^53.
		std::string WholeInWords(const std::string& Lang, int64_t Value)
		{
			const FNumberStyle Style = NumberStyle(Lang, UNUM_DECIMAL, 0, 0);
			return Written([&](UChar* Room, int32_t Size, UErrorCode* Trouble)
			{ return unum_formatInt64(Style.get(), Value, Room, Size, nullptr, Trouble); });
		}

		// A number with as many digits as it has: the shortest decimal that reads back as the same double (at most 17
		// significant digits, without trailing zeros), laid out in the language. 340 fraction digits hold the smallest
		// double in full.
		std::string ExactInWords(const std::string& Lang, double Value)
		{
			char Digits[32];
			const char* const End = std::to_chars(Digits, Digits + sizeof Digits, Value).ptr;
			const FNumberStyle Style = NumberStyle(Lang, UNUM_DECIMAL, 0, 340);
			return Written([&](UChar* Room, int32_t Size, UErrorCode* Trouble)
			{ return unum_formatDecimal(Style.get(), Digits, static_cast<int32_t>(End - Digits), Room, Size, nullptr, Trouble); });
		}

		std::string NumberInWords(const std::string& Lang, double Value, int Digits)
		{
			if (Digits < 0)
			{
				return ExactInWords(Lang, Value);
			}
			const FNumberStyle Style = NumberStyle(Lang, UNUM_DECIMAL, Digits, Digits);
			return Written([&](UChar* Room, int32_t Size, UErrorCode* Trouble)
			{ return unum_formatDouble(Style.get(), Value, Room, Size, nullptr, Trouble); });
		}

		std::string MoneyInWords(const std::string& Lang, double Amount, const FRecordset& Currency)
		{
			const int Decimals = static_cast<int>(Currency.Get("decimal_places").AsInt());
			const FNumberStyle Style = NumberStyle(Lang, UNUM_CURRENCY, Decimals, Decimals);
			std::u16string Code = Wide(Currency.Get("name").AsStr());
			return Written([&](UChar* Room, int32_t Size, UErrorCode* Trouble)
			{ return unum_formatDoubleCurrency(Style.get(), Amount, Code.data(), Room, Size, nullptr, Trouble); });
		}

		// A moment on the clock of this zone, or on none (UTC) when it is empty; a day alone has none.
		std::string MomentInWords(const std::string& Lang, double Milliseconds, const std::string& Zone, bool bTime)
		{
			const std::u16string Clock = Wide(Zone.empty() ? "UTC" : Zone);
			UErrorCode Opened = U_ZERO_ERROR;
			const std::unique_ptr<UDateFormat, decltype(&udat_close)> Style(udat_open(bTime ? UDAT_SHORT : UDAT_NONE, UDAT_MEDIUM, Lang.c_str(), Clock.data(), static_cast<int32_t>(Clock.size()), nullptr, 0, &Opened), &udat_close);
			const std::string Out = Written([&](UChar* Room, int32_t Size, UErrorCode* Trouble)
			{ return udat_format(Style.get(), Milliseconds, Room, Size, nullptr, Trouble); });
			return bTime && Zone.empty() ? Out + " UTC" : Out;
		}

		std::string NamesOf(const FRecordset& Records)
		{
			std::string Out;
			for (const FRecordset One : Records)
			{
				Out += (Out.empty() ? "" : ", ") + std::string(Base::DisplayName(One));
			}
			return Out;
		}

		std::string ChoiceInWords(const FModelClass* Model, const FField& Field, const std::string& Value)
		{
			for (const auto& [Choice, Label] : Field.Selection)
			{
				if (Choice == Value)
				{
					return DeclaredText(Model, "selection." + NameToText(Field.Name) + "." + Value, Label);
				}
			}
			return Value;
		}

		// One field of one record, in words; nothing for nothing.
		std::string FieldInWords(const FRecordset& Record, const FModelClass* Model, const FField& Field)
		{
			const std::string Name = NameToText(Field.Name), Lang = LanguageOf(Record.Env());
			if (Field.Type == ST_F_MANY2ONE || Field.Type == ST_F_ONE2MANY || Field.Type == ST_F_MANY2MANY)
			{
				return NamesOf(Record.Related(Name).Seen());
			}
			const FValue Value = Record.Get(Name);
			if (Value.IsNull())
			{
				return {};
			}
			switch (Field.Type)
			{
				case ST_F_BOOL:
					return (Value.AsBool() ? LOCTEXT("Yes", "Yes") : LOCTEXT("No", "No")).ToString();
				case ST_F_INT:
					return WholeInWords(Lang, Value.AsInt());
				case ST_F_FLOAT:
					return NumberInWords(Lang, Value.AsFloat(), Field.Digits);
				case ST_F_MONETARY:
				{
					const FRecordset Currency = Record.Sudo().Related(Field.CurrencyField.empty() ? "currency_id" : Field.CurrencyField);
					return Currency.IsEmpty() ? NumberInWords(Lang, Value.AsFloat(), 2) : MoneyInWords(Lang, Value.AsFloat(), Currency);
				}
				case ST_F_DATE:
					return MomentInWords(Lang, static_cast<double>(Value.AsDate().Days) * 86400000.0, "UTC", false);
				case ST_F_DATETIME:
					return MomentInWords(Lang, static_cast<double>(Value.AsDatetime().Micros) / 1000.0, ZoneOf(Owner(Record.Env().Raw())), true);
				case ST_F_SELECTION:
					return ChoiceInWords(Model, Field, std::string(Value.AsStr()));
				case ST_F_CHAR:
				case ST_F_TEXT:
					return std::string(Value.AsStr());
				default:
					return {}; // a file's bytes, a document for programs
			}
		}

	} // namespace

	// review: a letter or a document shows nothing its writer may not see
	std::string_view FIrWording::Worded_Implementation(std::string_view Of, int64_t RecordId, std::string_view Path)
	{
		FRecordset Record = Env()[Of].Browse({RecordId});
		for (std::string_view Rest = Path;;)
		{
			const size_t DotAt = std::min(Rest.find('.'), Rest.size());
			const FModelClass* const Model = CacheOf(Record.Raw().cache)->ModelClass;
			const FField* const Field = Model->FieldNamed(FindPermanentName(Rest.substr(0, DotAt)));
			if (!Field || (DotAt < Rest.size() && Field->Type != ST_F_MANY2ONE))
			{
				throw FError(NoSuchField(Model, Rest.substr(0, DotAt)));
			}
			// A secret field (a password's hash, a key) is put in words for nobody, also not for the system, which fills
			// letters that go out by themselves
			if (Record.Seen().IsEmpty() || (Field->Flags & ST_FF_SECRET) || (!Env().IsSudo() && !FieldShown(Owner(Env().Raw()), Model, *Field)))
			{
				return {};
			}
			if (DotAt == Rest.size())
			{
				return Env().Hold(FieldInWords(Record, Model, *Field));
			}
			Record = Record.Related(NameToText(Field->Name));
			Rest.remove_prefix(DotAt + 1);
		}
	}

	bool FIrWording::LeadsToField_Implementation(std::string_view Of, std::string_view Path)
	{
		const FModelClass* Model = CacheOf(Env()[Of].Raw().cache)->ModelClass;
		for (std::string_view Rest = Path;;)
		{
			const size_t DotAt = std::min(Rest.find('.'), Rest.size());
			const FField* const Field = Model->FieldNamed(FindPermanentName(Rest.substr(0, DotAt)));
			if (!Field || (Field->Flags & ST_FF_SECRET) || DotAt == Rest.size() || Field->Type != ST_F_MANY2ONE)
			{
				return Field && !(Field->Flags & ST_FF_SECRET) && DotAt == Rest.size() && Field->Type != ST_F_JSON && Field->Type != ST_F_BINARY;
			}
			Model = Field->LinkedModel;
			Rest.remove_prefix(DotAt + 1);
		}
	}

	std::string_view FIrWording::Day_Implementation(int64_t Moment)
	{
		return Env().Hold(MomentInWords(LanguageOf(Env()), static_cast<double>(Moment) / 1000.0, ZoneOf(Owner(Env().Raw())), false));
	}

	std::string_view FIrWording::Amount_Implementation(double Value, int64_t Currency)
	{
		return Env().Hold(MoneyInWords(LanguageOf(Env()), Value, Env().Sudo()["res.currency"].Browse({Currency})));
	}

} // namespace Strata

#undef LOCTEXT_NAMESPACE
