// SQL as Strata sends it to PostgreSQL, made so that it can hold nothing from outside: only text written in the code
// (the compiler refuses any other), names and texts quoted by libpq, whole numbers, the places of parameters ($1) and
// type names of a plain shape. Each way to make one is safe by itself; there is none from any other text.
// Every statement goes to the database as one, so a value spliced into SQL does not build (the owner's biggest worry,
// 2026-12-15; ROADMAP 314). Values travel beside the statement, in FParams.
#pragma once

#include <charconv>
#include <cmath>
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>

#include <libpq-fe.h>

#include "Strata/sdk/SdkText.h"

namespace Strata::Core
{

	class FSql
	{
	public:
		FSql() = default;
		FSql(const FSql& Other)
			: Literal(Other.Literal), Built(Other.Built ? std::make_unique<std::string>(*Other.Built) : nullptr)
		{
		}
		FSql(FSql&&) noexcept = default;
		FSql& operator=(const FSql& Other)
		{
			if (this != &Other)
			{
				Literal = Other.Literal;
				Built = Other.Built ? std::make_unique<std::string>(*Other.Built) : nullptr;
			}
			return *this;
		}
		FSql& operator=(FSql&&) noexcept = default;
		~FSql() = default;
		// Text written in the code. `consteval`: a pointer known only while the program runs, to text from a request,
		// a file or the database, is refused by the compiler.
		consteval FSql(const char* Written)
			: Literal(Written)
		{
		}

		// A whole number, as SQL writes it.
		static FSql Number(int64_t Value)
		{
			return Made(std::to_string(Value));
		}
		// A number with a fraction, in the fewest digits that give it back; there is no SQL for one that is not finite.
		static FSql Fraction(double Value)
		{
			if (!std::isfinite(Value))
			{
				throw FError("a number that is not finite has no place in SQL");
			}
			char Digits[32];
			const std::to_chars_result Written = std::to_chars(Digits, Digits + sizeof(Digits), Value);
			return Made(std::string(Digits, Written.ptr));
		}
		// A table's or column's name, quoted by libpq: whatever the name, it stays one name.
		static FSql Name(PGconn* Connection, std::string_view Text)
		{
			return FromLibpq(Connection, PQescapeIdentifier(Connection, Text.data(), Text.size()));
		}
		// A text as a value, for the one place a parameter cannot go (the definition of a rule), quoted by libpq.
		static FSql Quoted(PGconn* Connection, std::string_view Text)
		{
			return FromLibpq(Connection, PQescapeLiteral(Connection, Text.data(), Text.size()));
		}
		// The shape PostgreSQL gives the types Strata makes: words, digits and the sizes in brackets, as "numeric(16,2)" or
		// "timestamp without time zone".
		static bool IsPlainTypeName(std::string_view Text)
		{
			return !Text.empty() && Text.size() < 64 && std::ranges::all_of(Text, [](char Letter)
			{ return std::isalnum(static_cast<unsigned char>(Letter)) || std::string_view(" _(),[]").find(Letter) != std::string_view::npos; });
		}
		// A column's type as PostgreSQL names it, of that shape; anything else is refused.
		static FSql TypeName(std::string_view Text)
		{
			if (!IsPlainTypeName(Text))
			{
				throw FError("a column has a type Strata does not make: " + std::string(Text));
			}
			return Made(std::string(Text));
		}
		// The place of the parameter so many: $1 is the first.
		static FSql Parameter(size_t Place)
		{
			return Made("$" + std::to_string(Place));
		}

		std::string_view Text() const
		{
			return Literal ? std::string_view(Literal) : Built ? std::string_view(*Built)
			                                                   : std::string_view();
		}
		bool IsEmpty() const
		{
			return Text().empty();
		}

		FSql& operator+=(const FSql& More)
		{
			if (!Built)
			{
				Built = std::make_unique<std::string>(Text());
				Literal = nullptr;
			}
			*Built += More.Text();
			return *this;
		}
		friend FSql operator+(FSql Left, const FSql& Right)
		{
			Left += Right;
			return Left;
		}
		friend bool operator==(const FSql& Left, const FSql& Right)
		{
			return Left.Text() == Right.Text();
		}

	private:
		static FSql FromLibpq(PGconn* Connection, char* Quoted)
		{
			if (!Quoted)
			{
				throw FFault(std::string("database error while quoting: ") + PQerrorMessage(Connection)); // untested: only for text that is no UTF-8, or no memory
			}
			FSql Out = Made(Quoted);
			PQfreemem(Quoted);
			return Out;
		}
		static FSql Made(std::string Safe)
		{
			FSql Out;
			Out.Built = std::make_unique<std::string>(std::move(Safe));
			return Out;
		}

		const char* Literal = nullptr;
		// None while the text is only written text: a string there, even empty, points into itself with libstdc++, and
		// a constant made by the consteval constructor may not. Not a std::optional: Microsoft's marks an empty one's
		// bytes as not to be read, and its address sanitizer then refused a read of the string just put there (2026-12-18,
		// in FPostgresSchema::EnsureWatched; a small program of the same shape did not show it).
		// review: why Microsoft's address sanitizer saw a read of an optional<string> right after emplace as poisoned
		std::unique_ptr<std::string> Built;
	};

} // namespace Strata::Core
