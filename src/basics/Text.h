// Small work on text that several parts share: cutting it up, reading a number, a path or a CSV file in it.
#pragma once

#include <charconv>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Strata::Core
{

	// The rows of a CSV text: values between `Separator`, quoted with "" where they need it. Lines with
	// nothing on them are left out, or with `bEmptyLines` kept as rows without values. It stops after
	// `Most` values and lines, so that a file made of nothing but commas does not take the memory.
	std::vector<std::vector<std::string>> ParseCsv(std::string_view Bytes, char Separator = ',', bool bEmptyLines = false, size_t Most = SIZE_MAX);
	// Whether a text is UTF-8 as JSON readers and PostgreSQL take it: no stray or overlong bytes, no
	// surrogates, nothing past U+10FFFF.
	bool IsUtf8(std::string_view Text);
	// The start of a text, up to `Most` bytes, cut where a letter begins, never inside one: cut inside, the
	// bytes would no longer be UTF-8.
	inline std::string_view CutAtLetter(std::string_view Text, size_t Most)
	{
		size_t Length = (std::min)(Most, Text.size());
		while (Length > 0 && Length < Text.size() && (static_cast<unsigned char>(Text[Length]) & 0xC0) == 0x80)
		{
			--Length;
		}
		return Text.substr(0, Length);
	}
	// A text without the space before and after it.
	inline std::string_view Trimmed(std::string_view Text)
	{
		while (!Text.empty() && std::isspace(static_cast<unsigned char>(Text.front())))
		{
			Text.remove_prefix(1);
		}
		while (!Text.empty() && std::isspace(static_cast<unsigned char>(Text.back())))
		{
			Text.remove_suffix(1);
		}
		return Text;
	}
	// The pieces of a text between separators, without the spaces around them and without empty pieces: "a, b,,c" at
	// ',' is a, b, c; "C:\Program Files; x" at ';' keeps the space inside "Program Files".
	inline std::vector<std::string> Split(std::string_view Text, char SeparatorCharacter)
	{
		std::vector<std::string> Out;
		for (size_t At = 0; At <= Text.size();)
		{
			const size_t End = (std::min)(Text.find(SeparatorCharacter, At), Text.size());
			if (const std::string_view Piece = Trimmed(Text.substr(At, End - At)); !Piece.empty())
			{
				Out.emplace_back(Piece);
			}
			At = End + 1;
		}
		return Out;
	}
	// A whole number written in digits and nothing else ("42", "-7"); none for any other text.
	inline std::optional<int64_t> WholeNumber(std::string_view Text)
	{
		int64_t Number = 0;
		const char* const Begin = Text.data();
		const char* const End = Begin + Text.size();
		const auto [Stopped, Error] = std::from_chars(Begin, End, Number);
		return Error == std::errc() && Stopped == End ? std::optional(Number) : std::nullopt;
	}
	// A path is kept as UTF-8, whatever letters the folder or the file has: what Windows calls "the" narrow
	// text of a path is in an alphabet of the computer's country and cannot say every name.
	inline std::filesystem::path PathFrom(const std::string& Utf8)
	{
		return {std::u8string(Utf8.begin(), Utf8.end())};
	}
	inline std::string Utf8Of(const std::filesystem::path& Path)
	{
		const std::u8string Text = Path.u8string();
		return {Text.begin(), Text.end()};
	}
	// The value of an environment variable, empty when it is not set. The text is copied out at once:
	// the pointer std::getenv gives may be freed by another thread changing the environment, which is
	// why cl's /sdl refuses std::getenv. On Windows the narrow text of one is in an alphabet of the computer's country, as a path's is.
	inline std::string EnvironmentValue(const char* Name)
	{
#ifdef _WIN32
		wchar_t* Value = nullptr;
		size_t Size = 0;
		std::string Text;
		if (_wdupenv_s(&Value, &Size, PathFrom(Name).c_str()) == 0 && Value)
		{
			Text = Utf8Of(Value);
		}
		std::free(Value);
		return Text;
#else
		const char* Value = std::getenv(Name);
		return Value ? Value : "";
#endif
	}
} // namespace Strata::Core
