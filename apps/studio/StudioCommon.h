// Generic text, URL, JSON and node-id tools Studio and its block families share.
#pragma once

#include <Strata/Sdk.h>

#include <json.hpp>

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <random>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Studio
{

	using FJson = nlohmann::ordered_json;

	inline constexpr size_t MostRequestBytes = size_t(2) * 1024 * 1024;
	inline constexpr size_t MostTreeBytes = size_t(1024) * 1024;
	inline constexpr size_t MostContentBytes = size_t(2) * 1024 * 1024;
	inline constexpr size_t MostBlockNodes = 2000;
	inline constexpr size_t MostBlockDepth = 24;
	inline constexpr size_t MostSlotChildren = 200;
	inline constexpr size_t MostRichTextNodes = 2000;
	inline constexpr size_t MostRichTextDepth = 20;
	inline constexpr size_t MostInlineChildren = 1000;
	inline constexpr size_t MostTextBytes = size_t(16) * 1024;
	inline constexpr size_t MostLinkChars = 2048;
	inline constexpr size_t MostTitleChars = 200;
	inline constexpr size_t MostNameChars = 120;
	inline constexpr size_t MostUrlPathChars = 120;
	inline constexpr size_t MostAltChars = 300;
	inline constexpr size_t MostSiteKeyChars = 40;
	inline constexpr size_t MostPageKeyChars = 64;
	inline constexpr size_t MostAssetNameChars = 200;
	inline constexpr int MostJsonDepth = 64;
	inline constexpr int64_t PreviewLifetimeMicros = int64_t(7) * 24 * 60 * 60 * 1000000;

	struct FValidation
	{
		bool bOk = true;
		std::string Code, Path, Message;

		static FValidation Pass()
		{
			return FValidation{};
		}
		static FValidation Fail(std::string InCode, std::string InPath, std::string InMessage)
		{
			FValidation Out;
			Out.bOk = false;
			Out.Code = std::move(InCode);
			Out.Path = std::move(InPath);
			Out.Message = std::move(InMessage);
			return Out;
		}
		std::string Text() const
		{
			return bOk ? std::string() : Code + " at " + Path + ": " + Message;
		}
	};

	struct FJsonRead
	{
		bool bOk = true;
		std::string Message;
		FJson Value;
	};

	// A whole number that fits int64_t: one of 2^63 or more reads as unsigned, and get<int64_t>() would turn it negative.
	inline bool IsWholeNumber(const FJson& Value)
	{
		return Value.is_number_integer() && !(Value.is_number_unsigned() && Value.get<uint64_t>() > uint64_t(INT64_MAX));
	}

	inline bool IsAsciiLowerDigit(char Letter)
	{
		return (Letter >= 'a' && Letter <= 'z') || (Letter >= '0' && Letter <= '9');
	}

	inline bool IsHexLetter(char Letter)
	{
		return (Letter >= '0' && Letter <= '9') || (Letter >= 'a' && Letter <= 'f') || (Letter >= 'A' && Letter <= 'F');
	}

	inline std::string AsciiLower(std::string_view Text)
	{
		std::string Out(Text);
		for (char& Letter : Out)
		{
			if (Letter >= 'A' && Letter <= 'Z')
			{
				Letter = static_cast<char>(Letter - 'A' + 'a');
			}
		}
		return Out;
	}

	// review: fable: text hygiene used by every stored text and rendered output: valid UTF-8, no controls.
	// Valid UTF-8 with no C0 controls except tab and newline when allowed; DEL is refused too.
	inline bool IsCleanText(std::string_view Text, bool bMultiLine = false)
	{
		for (size_t At = 0; At < Text.size();)
		{
			const unsigned char Byte = static_cast<unsigned char>(Text[At]);
			if (Byte < 0x20)
			{
				if (Byte == '\t' || (bMultiLine && Byte == '\n'))
				{
					++At;
					continue;
				}
				return false;
			}
			if (Byte == 0x7f)
			{
				return false;
			}
			const size_t Length = Byte >= 0xC2 && Byte <= 0xDF ? size_t(2) : Byte >= 0xE0 && Byte <= 0xEF ? size_t(3)
			                                                             : Byte >= 0xF0 && Byte <= 0xF4   ? size_t(4)
			                                                                                              : size_t(1);
			if ((Length == 1 && Byte >= 0x80) || At + Length > Text.size())
			{
				return false;
			}
			for (size_t More = 1; More < Length; ++More)
			{
				const unsigned char Next = static_cast<unsigned char>(Text[At + More]);
				// RFC 3629: the second byte is narrower after E0 (no overlong), ED (no surrogates), F0 (no overlong) and F4 (no more than U+10FFFF).
				const unsigned Least = More == 1 && Byte == 0xE0 ? 0xA0u : More == 1 && Byte == 0xF0 ? 0x90u
				                                                                                     : 0x80u;
				const unsigned Most = More == 1 && Byte == 0xED ? 0x9Fu : More == 1 && Byte == 0xF4 ? 0x8Fu
				                                                                                    : 0xBFu;
				if (Next < Least || Next > Most)
				{
					return false;
				}
			}
			// The direction overrides and C1 controls turn what a page shows around, or say nothing: refused as C0 controls are.
			const uint32_t Point = Length == 2   ? ((Byte & 0x1Fu) << 6) | (static_cast<unsigned char>(Text[At + 1]) & 0x3Fu)
			                       : Length == 3 ? ((Byte & 0x0Fu) << 12) | ((static_cast<unsigned char>(Text[At + 1]) & 0x3Fu) << 6) | (static_cast<unsigned char>(Text[At + 2]) & 0x3Fu)
			                                     : 0u;
			if ((Point >= 0x80 && Point <= 0x9F) || (Point >= 0x202A && Point <= 0x202E) || (Point >= 0x2066 && Point <= 0x2069))
			{
				return false;
			}
			At += Length;
		}
		return true;
	}

	inline std::string TrimText(std::string_view Text)
	{
		size_t Begin = 0, End = Text.size();
		while (Begin < End && (Text[Begin] == ' ' || Text[Begin] == '\t'))
		{
			++Begin;
		}
		while (End > Begin && (Text[End - 1] == ' ' || Text[End - 1] == '\t'))
		{
			--End;
		}
		return std::string(Text.substr(Begin, End - Begin));
	}

	inline bool IsBlank(std::string_view Text)
	{
		return TrimText(Text).empty();
	}

	// Keeps only a token the validator knows, else a fixed fallback: renderers never put unchecked text in a class.
	inline std::string EnumToken(std::string_view Value, std::initializer_list<std::string_view> Allowed, std::string_view Fallback)
	{
		if (std::find(Allowed.begin(), Allowed.end(), Value) != Allowed.end())
		{
			return std::string(Value);
		}
		return std::string(Fallback);
	}

	inline std::optional<std::string> NormalizeKey(std::string_view Text, size_t Most)
	{
		const std::string Value = AsciiLower(TrimText(Text));
		if (Value.empty() || Value.size() > Most || !IsAsciiLowerDigit(Value.front()) || !IsAsciiLowerDigit(Value.back()))
		{
			return std::nullopt;
		}
		for (const char Letter : Value)
		{
			if (!IsAsciiLowerDigit(Letter) && Letter != '-')
			{
				return std::nullopt;
			}
		}
		return Value;
	}

	inline std::optional<std::string> NormalizeUrlPath(std::string_view Text)
	{
		std::string Value = AsciiLower(TrimText(Text));
		if (Value.empty() || Value.size() > MostUrlPathChars)
		{
			return std::nullopt;
		}
		if (Value.front() != '/')
		{
			Value.insert(Value.begin(), '/');
		}
		while (Value.size() > 1 && Value.back() == '/')
		{
			Value.pop_back();
		}
		if (Value == "/")
		{
			return Value.size() <= MostUrlPathChars ? std::optional<std::string>(Value) : std::nullopt;
		}
		if (Value.size() > MostUrlPathChars)
		{
			return std::nullopt;
		}
		size_t At = 1;
		while (At <= Value.size())
		{
			const size_t End = std::min(Value.find('/', At), Value.size());
			const std::string_view Segment = std::string_view(Value).substr(At, End - At);
			if (Segment.empty() || Segment.front() == '-' || Segment.back() == '-')
			{
				return std::nullopt;
			}
			for (const char Letter : Segment)
			{
				if (!IsAsciiLowerDigit(Letter) && Letter != '-')
				{
					return std::nullopt;
				}
			}
			At = End + 1;
		}
		return Value;
	}

	inline bool IsSafeAuthority(std::string_view Authority)
	{
		if (Authority.empty())
		{
			return false;
		}
		if (Authority.front() == '[')
		{
			if (Authority.size() < 4 || Authority.back() != ']')
			{
				return false;
			}
			for (size_t At = 1; At + 1 < Authority.size(); ++At)
			{
				if (!IsHexLetter(Authority[At]) && Authority[At] != ':' && Authority[At] != '.')
				{
					return false;
				}
			}
			return true;
		}
		if (Authority.size() > 253 || Authority.front() == '.' || Authority.back() == '.')
		{
			return false;
		}
		size_t At = 0;
		while (At < Authority.size())
		{
			const size_t End = std::min(Authority.find('.', At), Authority.size());
			const std::string_view Label = Authority.substr(At, End - At);
			if (Label.empty() || Label.size() > 63 || Label.front() == '-' || Label.back() == '-')
			{
				return false;
			}
			for (const char Letter : Label)
			{
				if (!std::isalnum(static_cast<unsigned char>(Letter)) && Letter != '-')
				{
					return false;
				}
			}
			At = End + 1;
		}
		return true;
	}

	// Splits host and optional port; rejects userinfo, bad ports and malformed authorities.
	inline bool IsSafeHostPort(std::string_view Authority)
	{
		if (Authority.empty() || Authority.find('@') != std::string_view::npos)
		{
			return false;
		}
		if (Authority.front() == '[')
		{
			const size_t Close = Authority.find(']');
			if (Close == std::string_view::npos || !IsSafeAuthority(Authority.substr(0, Close + 1)))
			{
				return false;
			}
			if (Close + 1 == Authority.size())
			{
				return true;
			}
			if (Authority[Close + 1] != ':')
			{
				return false;
			}
			Authority = Authority.substr(Close + 2);
			if (Authority.empty() || Authority.size() > 5)
			{
				return false;
			}
			int Port = 0;
			for (const char Letter : Authority)
			{
				if (Letter < '0' || Letter > '9')
				{
					return false;
				}
				Port = Port * 10 + (Letter - '0');
			}
			return Port >= 1 && Port <= 65535;
		}
		size_t HostEnd = Authority.size();
		const size_t Colon = Authority.find(':');
		if (Colon != std::string_view::npos)
		{
			const std::string_view Port = Authority.substr(Colon + 1);
			if (Port.empty() || Port.size() > 5 || !std::all_of(Port.begin(), Port.end(), [](char Letter)
			{ return Letter >= '0' && Letter <= '9'; }))
			{
				return false;
			}
			int Number = 0;
			for (const char Letter : Port)
			{
				Number = Number * 10 + (Letter - '0');
			}
			if (Number < 1 || Number > 65535)
			{
				return false;
			}
			HostEnd = Colon;
		}
		return IsSafeAuthority(Authority.substr(0, HostEnd));
	}

	inline bool IsSafeUrlTail(std::string_view Tail)
	{
		for (size_t At = 0; At < Tail.size(); ++At)
		{
			const char Letter = Tail[At];
			if (Letter == '%')
			{
				if (At + 2 >= Tail.size() || !IsHexLetter(Tail[At + 1]) || !IsHexLetter(Tail[At + 2]))
				{
					return false;
				}
				At += 2;
			}
			else if (!(std::isalnum(static_cast<unsigned char>(Letter)) || std::string_view("-._~:/?#[]@!$&'()*+,;=").find(Letter) != std::string_view::npos))
			{
				return false;
			}
		}
		return true;
	}

	// review: fable: URL allowlist is security policy: absolute http/https only, clean authority/port/tail.
	// Only an absolute http or https URL with a clean authority and no whitespace/control bytes is allowed.
	inline bool IsSafeUrl(std::string_view Url)
	{
		if (Url.empty() || Url.size() > MostLinkChars)
		{
			return false;
		}
		for (const char Letter : Url)
		{
			const unsigned char Byte = static_cast<unsigned char>(Letter);
			if (Byte < 0x21 || Byte > 0x7e || Letter == '\\' || Letter == '"' || Letter == '<' || Letter == '>' || Letter == '`')
			{
				return false;
			}
		}
		const size_t Scheme = Url.find("://");
		if (Scheme == std::string_view::npos || (AsciiLower(Url.substr(0, Scheme)) != "http" && AsciiLower(Url.substr(0, Scheme)) != "https"))
		{
			return false;
		}
		const size_t Start = Scheme + 3;
		const size_t End = std::min(Url.find_first_of("/?#", Start), Url.size());
		return Start < End && IsSafeHostPort(Url.substr(Start, End - Start)) && IsSafeUrlTail(Url.substr(End));
	}

	inline std::string EscapeHtml(std::string_view Text)
	{
		std::string Out;
		Out.reserve(Text.size());
		for (const char Letter : Text)
		{
			switch (Letter)
			{
				case '&':
					Out += "&amp;";
					break;
				case '<':
					Out += "&lt;";
					break;
				case '>':
					Out += "&gt;";
					break;
				case '"':
					Out += "&quot;";
					break;
				case '\'':
					Out += "&#39;";
					break;
				default:
					Out += Letter;
					break;
			}
		}
		return Out;
	}

	inline std::string NewNodeId()
	{
		static thread_local std::mt19937_64 Random(std::random_device{}());
		static constexpr char Digits[] = "0123456789abcdef";
		const uint64_t High = Random(), Low = Random();
		std::string Out(32, '0');
		for (size_t At = 0; At < 16; ++At)
		{
			const uint64_t Pair = At < 8 ? (High >> (At * 8)) : (Low >> ((At - 8) * 8));
			Out[At * 2] = Digits[(Pair >> 4) & 15];
			Out[At * 2 + 1] = Digits[Pair & 15];
		}
		return Out;
	}

	inline int HexDigit(char Letter)
	{
		return Letter >= '0' && Letter <= '9' ? Letter - '0' : Letter >= 'a' && Letter <= 'f' ? Letter - 'a' + 10
		                                                                                      : Letter - 'A' + 10;
	}

	inline void AppendUtf8(std::string& Out, uint32_t Code)
	{
		if (Code <= 0x7f)
		{
			Out += static_cast<char>(Code);
		}
		else if (Code <= 0x7ff)
		{
			Out += static_cast<char>(0xc0 | (Code >> 6));
			Out += static_cast<char>(0x80 | (Code & 0x3f));
		}
		else if (Code <= 0xffff)
		{
			Out += static_cast<char>(0xe0 | (Code >> 12));
			Out += static_cast<char>(0x80 | ((Code >> 6) & 0x3f));
			Out += static_cast<char>(0x80 | (Code & 0x3f));
		}
		else
		{
			Out += static_cast<char>(0xf0 | (Code >> 18));
			Out += static_cast<char>(0x80 | ((Code >> 12) & 0x3f));
			Out += static_cast<char>(0x80 | ((Code >> 6) & 0x3f));
			Out += static_cast<char>(0x80 | (Code & 0x3f));
		}
	}

	inline bool ReadHex4(std::string_view Text, size_t At, uint32_t& Out)
	{
		if (At + 4 > Text.size())
		{
			return false;
		}
		uint32_t Value = 0;
		for (size_t More = 0; More < 4; ++More)
		{
			const char Letter = Text[At + More];
			if (!IsHexLetter(Letter))
			{
				return false;
			}
			Value = Value * 16 + static_cast<uint32_t>(HexDigit(Letter));
		}
		Out = Value;
		return true;
	}

	inline bool ReadJsonEscape(std::string_view Text, size_t& At, char Escape, std::string& Out)
	{
		switch (Escape)
		{
			case '"':
				Out += '"';
				return true;
			case '\\':
				Out += '\\';
				return true;
			case '/':
				Out += '/';
				return true;
			case 'b':
				Out += '\b';
				return true;
			case 'f':
				Out += '\f';
				return true;
			case 'n':
				Out += '\n';
				return true;
			case 'r':
				Out += '\r';
				return true;
			case 't':
				Out += '\t';
				return true;
			case 'u':
				break;
			default:
				return false;
		}
		uint32_t Code = 0;
		if (!ReadHex4(Text, At, Code))
		{
			return false;
		}
		At += 4;
		if (Code >= 0xD800 && Code <= 0xDBFF)
		{
			uint32_t Low = 0;
			if (At + 6 > Text.size() || Text[At] != '\\' || Text[At + 1] != 'u' || !ReadHex4(Text, At + 2, Low) || Low < 0xDC00 || Low > 0xDFFF)
			{
				return false;
			}
			At += 6;
			Code = 0x10000 + ((Code - 0xD800) << 10) + (Low - 0xDC00);
		}
		else if (Code >= 0xDC00 && Code <= 0xDFFF)
		{
			return false;
		}
		AppendUtf8(Out, Code);
		return true;
	}

	inline bool ReadJsonString(std::string_view Text, size_t& At, std::string& Out)
	{
		Out.clear();
		if (At >= Text.size() || Text[At] != '"')
		{
			return false;
		}
		++At;
		while (At < Text.size())
		{
			const unsigned char Byte = static_cast<unsigned char>(Text[At++]);
			if (Byte == '"')
			{
				return true;
			}
			if (Byte < 0x20)
			{
				return false;
			}
			if (Byte != '\\')
			{
				Out += static_cast<char>(Byte);
				continue;
			}
			if (At >= Text.size() || !ReadJsonEscape(Text, At, Text[At++], Out))
			{
				return false;
			}
		}
		return false;
	}

	struct FJsonFrame
	{
		bool bObject = false;
		std::set<std::string> Keys;
	};

	inline size_t SkipJsonSpace(std::string_view Text, size_t At)
	{
		while (At < Text.size() && (Text[At] == ' ' || Text[At] == '\t' || Text[At] == '\n' || Text[At] == '\r'))
		{
			++At;
		}
		return At;
	}

	inline bool ScanJsonString(std::string_view Text, size_t& At, std::vector<FJsonFrame>& Stack, std::string& Why)
	{
		std::string Decoded;
		if (!ReadJsonString(Text, At, Decoded))
		{
			Why = "a JSON text is not valid";
			return false;
		}
		const size_t Next = SkipJsonSpace(Text, At);
		if (Next < Text.size() && Text[Next] == ':' && !Stack.empty() && Stack.back().bObject && !Stack.back().Keys.insert(Decoded).second)
		{
			Why = "a JSON object gives the same key twice";
			return false;
		}
		return true;
	}

	// Rejects duplicate object keys and excessive nesting before the JSON library parses the text.
	inline bool ScanJsonShape(std::string_view Text, std::string& Why)
	{
		std::vector<FJsonFrame> Stack;
		size_t At = 0;
		while (At < Text.size())
		{
			const char Letter = Text[At];
			if (Letter == ' ' || Letter == '\t' || Letter == '\n' || Letter == '\r' || Letter == ':' || Letter == ',')
			{
				++At;
			}
			else if (Letter == '{' || Letter == '[')
			{
				if (Stack.size() >= static_cast<size_t>(MostJsonDepth))
				{
					Why = "the JSON is nested too deeply";
					return false;
				}
				Stack.push_back({Letter == '{', {}});
				++At;
			}
			else if (Letter == '}' || Letter == ']')
			{
				if (Stack.empty() || Stack.back().bObject != (Letter == '}'))
				{
					Why = "the JSON is not balanced";
					return false;
				}
				Stack.pop_back();
				++At;
			}
			else if (Letter == '"')
			{
				if (!ScanJsonString(Text, At, Stack, Why))
				{
					return false;
				}
			}
			else
			{
				while (At < Text.size() && std::string_view(" \t\r\n,]}:").find(Text[At]) == std::string_view::npos)
				{
					++At;
				}
			}
		}
		return Stack.empty();
	}

	// review: fable: bounded reader for every request body and stored Studio content: size, depth, duplicate keys.
	// Parses untrusted JSON with bounded size, depth and duplicate keys. An empty text is not valid here.
	inline FJsonRead ParseJson(std::string_view Text, size_t MostBytes = MostRequestBytes)
	{
		FJsonRead Out;
		if (Text.empty() || Text.size() > MostBytes)
		{
			Out.bOk = false;
			Out.Message = Text.empty() ? "there is no JSON" : "the JSON is too large (" + std::to_string(MostBytes) + " bytes at most)";
			return Out;
		}
		std::string Why;
		if (!ScanJsonShape(Text, Why))
		{
			Out.bOk = false;
			Out.Message = Why;
			return Out;
		}
		// fuzzed: StudioJson (feeds request and stored content through this bounded reader)
		Out.Value = FJson::parse(Text.begin(), Text.end(), nullptr, false);
		if (Out.Value.is_discarded())
		{
			Out.Value = FJson();
			Out.bOk = false;
			Out.Message = "the text is not valid JSON";
		}
		return Out;
	}

	inline std::string DumpJson(const FJson& Value)
	{
		return Value.dump(-1, ' ', false, FJson::error_handler_t::strict);
	}

} // namespace Studio
