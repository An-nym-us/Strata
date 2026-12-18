// Bytes written as text and read back: base64, base32 and hexadecimal. See Crypto.h.
#include "basics/Crypto.h"

#include <Strata/Sdk.h>

#include <openssl/crypto.h>
#include <openssl/evp.h>

#include <algorithm>
#include <cctype>
#include <climits>

namespace Strata::Core::Crypto
{
	std::string ToBase64(std::string_view Bytes, EBase64 Kind)
	{
		if (Bytes.empty())
		{
			return {};
		}
		if (Bytes.size() > static_cast<size_t>(INT_MAX) / 2)
		{
			throw FError("too many bytes to write as base64 in one piece");
		}
		// OpenSSL writes the standard form, padded with '='. The other forms are the same text
		// without the padding and with the two characters that differ between them swapped:
		// "-_" fits a URL or a cookie, "./" is passlib's (Odoo's kept passwords).
		std::string Out((Bytes.size() + 2) / 3 * 4 + 1, '\0'); // and the zero OpenSSL ends it with
		const int Wrote = EVP_EncodeBlock(reinterpret_cast<unsigned char*>(Out.data()), reinterpret_cast<const unsigned char*>(Bytes.data()), static_cast<int>(Bytes.size()));
		Out.resize(static_cast<size_t>(std::max(Wrote, 0)));
		if (Kind == EBase64::Standard)
		{
			return Out;
		}
		while (!Out.empty() && Out.back() == '=')
		{
			Out.pop_back();
		}
		if (Kind != EBase64::Plain)
		{
			std::replace(Out.begin(), Out.end(), '+', Kind == EBase64::Url ? '-' : '.');
		}
		if (Kind == EBase64::Url)
		{
			std::replace(Out.begin(), Out.end(), '/', '_');
		}
		return Out;
	}

	bool FromBase64(std::string_view Text, EBase64 Kind, std::string& Out)
	{
		Out.clear();
		// OpenSSL reads the standard form, padded, on one line. The text is brought to that first:
		// line ends go, and the two characters a form writes differently are swapped back.
		std::string Standard(Text);
		if (Kind == EBase64::Passlib)
		{
			if (Standard.find_first_of("+=") != std::string::npos)
			{
				return false; // passlib writes '.' for '+' and never pads
			}
			std::replace(Standard.begin(), Standard.end(), '.', '+');
		}
		else
		{
			std::erase_if(Standard, [](char Character)
			{
				return Character == '\n' || Character == '\r';
			});
			if (Kind == EBase64::Url)
			{
				if (Standard.find_first_of("+/") != std::string::npos)
				{
					return false; // each form has its own two signs
				}
				std::replace(Standard.begin(), Standard.end(), '-', '+');
				std::replace(Standard.begin(), Standard.end(), '_', '/');
			}
		}
		size_t Given = 0;
		for (; !Standard.empty() && Standard.back() == '='; ++Given)
		{
			Standard.pop_back();
		}
		// OpenSSL lets some other characters pass as line ends; nothing but the 64 does here.
		const bool bOnlyThe64 = std::all_of(Standard.begin(), Standard.end(), [](unsigned char Character)
		{
			return std::isalnum(Character) || Character == '+' || Character == '/';
		});
		if (Given > 2 || !bOnlyThe64 || Standard.size() % 4 == 1 || Standard.size() > static_cast<size_t>(INT_MAX) - 4)
		{
			return false;
		}
		if (Standard.empty())
		{
			return true;
		}
		const size_t Pad = (4 - Standard.size() % 4) % 4;
		Standard.append(Pad, '=');
		Out.resize(Standard.size() / 4 * 3);
		const int Read = EVP_DecodeBlock(reinterpret_cast<unsigned char*>(Out.data()), reinterpret_cast<const unsigned char*>(Standard.data()), static_cast<int>(Standard.size()));
		if (Read < 0 || static_cast<size_t>(Read) < Pad)
		{
			Out.clear();
			return false;
		}
		Out.resize(static_cast<size_t>(Read) - Pad); // OpenSSL counts the padding as bytes
		return true;
	}

	std::string ToBase32(std::string_view Bytes)
	{
		std::string Out;
		uint32_t Held = 0;
		int Bits = 0;
		const auto Put = [&](uint32_t Value)
		{ Out += static_cast<char>(Value < 26 ? 'A' + Value : '2' + (Value - 26)); };
		for (const char Byte : Bytes)
		{
			Held = (Held << 8) | static_cast<unsigned char>(Byte);
			for (Bits += 8; Bits >= 5; Bits -= 5)
			{
				Put((Held >> (Bits - 5)) & 31);
			}
		}
		if (Bits)
		{
			Put((Held << (5 - Bits)) & 31);
		}
		return Out;
	}

	std::string FromBase32(std::string_view Text)
	{
		std::string Out;
		uint32_t Held = 0;
		int Bits = 0;
		for (const char Letter : Text)
		{
			const bool bLetter = Letter >= 'A' && Letter <= 'Z', bDigit = Letter >= '2' && Letter <= '7';
			if (!bLetter && !bDigit)
			{
				return {};
			}
			Held = (Held << 5) | static_cast<uint32_t>(bLetter ? Letter - 'A' : Letter - '2' + 26);
			Bits += 5;
			if (Bits >= 8)
			{
				Bits -= 8;
				Out += static_cast<char>(Held >> Bits);
			}
		}
		return Out;
	}

	std::string Hex(std::string_view Bytes)
	{
		if (Bytes.empty())
		{
			return {};
		}
		// OpenSSL's own writer; it gives capital letters, and hashes are kept and compared in small ones.
		std::string Out(Bytes.size() * 2 + 1, '\0');
		size_t Wrote = 0;
		if (!OPENSSL_buf2hexstr_ex(Out.data(), Out.size(), &Wrote, reinterpret_cast<const unsigned char*>(Bytes.data()), Bytes.size(), '\0'))
		{
			throw FError("bytes could not be written as hexadecimal");
		}
		Out.resize(Bytes.size() * 2);
		std::transform(Out.begin(), Out.end(), Out.begin(), [](unsigned char Character)
		{
			return static_cast<char>(std::tolower(Character));
		});
		return Out;
	}
} // namespace Strata::Core::Crypto
