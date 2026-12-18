// A value of any type that the host owns, and names: each text of the code that is used again and again, as a number.
#pragma once

#include "Strata/Base.h"
#include "Strata/Host.h"
#include "Strata/Sdk.h"

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace Strata::Core
{

	// ---- owned dynamic value ----------------------------------------------------

	struct FVal
	{
		uint32_t Type = ST_NULL;
		int64_t IntValue = 0;
		double FloatValue = 0;
		std::string StringValue;

		static FVal From(const st_value& Value);
		static FVal OfInt(int64_t Value)
		{
			FVal Result;
			Result.Type = ST_INT;
			Result.IntValue = Value;
			return Result;
		}
		static FVal OfStr(std::string Text)
		{
			FVal Result;
			Result.Type = ST_STR;
			Result.StringValue = std::move(Text);
			return Result;
		}
		st_value View() const;
		bool IsNull() const
		{
			return Type == ST_NULL;
		}
		// Text or bytes: the value is in StringValue.
		bool IsText() const
		{
			return Type == ST_STR || Type == ST_BYTES;
		}
		double Num() const
		{
			return Type == ST_FLOAT ? FloatValue : static_cast<double>(IntValue);
		}
		std::string Text() const;
	};
	int Compare(const FVal& Left, const FVal& Right);
	// Checks that `In` is JSON and gives it back in one fixed spelling; false if it is not JSON,
	// or nested deeper than JSON from a request may be (DeepestJson).
	bool NormalizeJson(const std::string& In, std::string& Out);
	// Whether JSON text opens more than `Most` brackets inside each other, found in one pass
	// without reading it. What reads JSON calls itself once per level, so a text of a million
	// brackets would run the program out of stack: this is checked before anything reads it.
	bool NestedDeeperThan(std::string_view Json, int Most);
	inline constexpr int DeepestJson = 64;

	// ---- names and methods (process-wide) ----------------------------------------

	st_name MakePermanentName(std::string_view Text);
	st_name FindPermanentName(std::string_view Text); // 0 if nothing has used this name yet; never adds it

	// A name once interned is kept for as long as the process runs, so only code may make one: the texts
	// in it are counted, those a request can think up are not. A text from outside gets its name from
	// MakeRequestName: the kept one if there is one, else one that is lent, which means nothing once the
	// FRequestNamesScope it was made in is over. Lent names belong to the thread that answers the request.
	st_name MakeRequestName(std::string_view Text);
	inline constexpr st_name RequestNameBit = 0x80000000u;
	class FRequestNamesScope
	{
	public:
		FRequestNamesScope();
		~FRequestNamesScope();
		FRequestNamesScope(const FRequestNamesScope&) = delete;
		FRequestNamesScope& operator=(const FRequestNamesScope&) = delete;

	private:
		size_t Before; // how many were lent when it began: one request may answer inside another
	};
	// Whether two names are one text: code may have made a name kept after it was lent to a request.
	bool IsSameName(st_name Left, st_name Right);
	std::string NameToText(st_name Name);
	st_str NameToTextView(st_name Name);

	// A text with its letters A to Z made small, whatever the computer's language; other letters stay.
	std::string Lower(std::string_view Text);
	uint32_t MethodId(st_name Name, uint64_t MethodSignature);
	uint32_t MethodFind(st_name Name);
	// Notes the methods this thread declares while it lives, so that a library that is refused takes back its own new ones
	// and none another thread declared meanwhile. A number taken back is never given again: whoever still holds it finds nothing.
	// One at a time on a thread.
	class FMethodsDeclaredHere
	{
	public:
		FMethodsDeclaredHere();
		~FMethodsDeclaredHere();
		FMethodsDeclaredHere(const FMethodsDeclaredHere&) = delete;
		FMethodsDeclaredHere& operator=(const FMethodsDeclaredHere&) = delete;
		void TakeBack();

	private:
		std::vector<uint32_t> Made;
	};
	uint32_t MethodCount();
	uint64_t MethodSig(uint32_t Id);
	st_name MethodName(uint32_t Id);
} // namespace Strata::Core
