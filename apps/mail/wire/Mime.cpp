// Writing letters. See Mime.h; reading them is in MimeRead.cpp.
#include "Mime.h"

#include "Web.h"

#include <openssl/evp.h>

#include <algorithm>
#include <format>

namespace Mail::Wire
{
	namespace
	{

		constexpr size_t LineLength = 76;
		constexpr size_t MostLineBytes = 998; // RFC 5322's hard limit for a line, without the CRLF that ends it
		constexpr std::string_view LineEnd = "\r\n";

		// Text of a header without the signs that would end its line: nothing in it then becomes a header of its own.
		std::string HeaderSafe(std::string Text)
		{
			std::replace_if(Text.begin(), Text.end(), IsControl, ' ');
			return Text;
		}

		// Text as encoded words (RFC 2047), folded over as many lines as it takes.
		std::string EncodedWords(std::string_view Text)
		{
			std::string Out;
			for (std::string_view Rest = Text; !Rest.empty();)
			{
				const size_t Part = WholeCharacters(Rest, 42);
				Out += (Out.empty() ? "" : "\r\n ") + ("=?UTF-8?B?" + ToBase64(Rest.substr(0, Part)) + "?=");
				Rest.remove_prefix(Part);
			}
			return Out;
		}

		// Text for a header line: as it is, or as encoded words (RFC 2047) over as many lines as it takes.
		std::string HeaderText(std::string Text)
		{
			Text = HeaderSafe(Text);
			if (IsPlain(Text) && Text.size() < 900 && Text.find("=?") == std::string::npos)
			{
				return Text;
			}
			return EncodedWords(Text);
		}

		// A display name and the address after it within `Room` bytes: quoted as it stands where that fits, else as
		// encoded words. A name is never cut short, which would change whose it is; RFC 2047 folds long names whole.
		std::string AddressText(const FAddress& One, size_t Room)
		{
			if (One.Name.empty())
			{
				return "<" + One.Address + ">";
			}
			const std::string Name = HeaderSafe(One.Name);
			if (IsPlain(Name) && Name.find("=?") == std::string::npos)
			{
				std::string Quoted = "\"";
				for (const char Character : Name)
				{
					Quoted += Character == '"' || Character == '\\' ? "\\" : "";
					Quoted += Character;
				}
				Quoted += "\"";
				if (Quoted.size() + 3 + One.Address.size() <= Room)
				{
					return Quoted + " <" + One.Address + ">";
				}
			}
			return EncodedWords(Name) + " <" + One.Address + ">";
		}

		void AddAddresses(std::string& Out, std::string_view Header, const std::vector<FAddress>& List)
		{
			for (size_t At = 0; At < List.size(); ++At)
			{
				const size_t Prefix = At == 0 ? Header.size() + 2 : 1; // the first line carries the header's name
				Out += (At == 0 ? std::string(Header) + ": " : ",\r\n ") + AddressText(List[At], MostLineBytes - Prefix);
			}
			Out += List.empty() ? "" : LineEnd;
		}

		std::string Base64Lines(std::string_view Bytes)
		{
			const std::string Whole = ToBase64(Bytes);
			std::string Out;
			Out.reserve(Whole.size() + Whole.size() / LineLength * 2 + 2);
			for (size_t At = 0; At < Whole.size(); At += LineLength)
			{
				Out.append(Whole, At, LineLength).append(LineEnd);
			}
			return Out;
		}

		// Text as "quoted-printable": readable as it is, and whole whatever a server on the way does to long lines.
		std::string QuotedPrintable(std::string_view Text)
		{
			std::string Out, Line;
			const auto Finish = [&](std::string_view Ending)
			{
				Out.append(Line).append(Ending).append(LineEnd);
				Line.clear();
			};
			for (size_t At = 0; At < Text.size(); ++At)
			{
				const char One = Text[At];
				if (One == '\r' || One == '\n')
				{
					At += One == '\r' && At + 1 < Text.size() && Text[At + 1] == '\n';
					Finish("");
					continue;
				}
				const bool bLast = At + 1 == Text.size() || Text[At + 1] == '\r' || Text[At + 1] == '\n';
				const bool bPlain = (One > ' ' && One < 127 && One != '=') || (One == ' ' && !bLast);
				const std::string Written = bPlain ? std::string(1, One) : std::format("={:02X}", static_cast<unsigned char>(One));
				if (Line.size() + Written.size() > LineLength - 1)
				{
					Finish("=");
				}
				Line += Written;
			}
			return Out + Line;
		}

		std::string TextPart(std::string_view Kind, std::string_view Text)
		{
			return "Content-Type: text/" + std::string(Kind) + "; charset=utf-8\r\nContent-Transfer-Encoding: quoted-printable\r\n\r\n" + QuotedPrintable(Text);
		}

		// A file's name as a parameter (RFC 2231), with a plain one beside it for programs that know no better.
		std::string NameParameters(const std::string& Name)
		{
			std::string Plain, Whole;
			for (const char One : Name)
			{
				const bool bSafe = (One >= '0' && One <= '9') || (One >= 'A' && One <= 'Z') || (One >= 'a' && One <= 'z') || One == '.' || One == '-' || One == '_';
				Plain += bSafe || One == ' ' ? One : '_';
				Whole += bSafe ? std::string(1, One) : std::format("%{:02X}", static_cast<unsigned char>(One));
			}
			return "; filename=\"" + Plain + "\";\r\n filename*=UTF-8''" + Whole;
		}

		std::string FilePart(const FEnclosed& File)
		{
			const bool bKnown = IsPlain(File.Kind) && File.Kind.find('/') != std::string::npos && File.Kind.find(';') == std::string::npos;
			std::string Out = "Content-Type: " + (bKnown ? File.Kind : "application/octet-stream") + "\r\nContent-Transfer-Encoding: base64\r\n";
			Out += File.ContentId.empty() ? "Content-Disposition: attachment" : "Content-ID: <" + File.ContentId + ">\r\nContent-Disposition: inline";
			return Out + NameParameters(File.Name) + "\r\n\r\n" + Base64Lines(File.Bytes);
		}

		// Several parts under one heading. What stands between them is made up for each letter, so no part can hold it.
		std::string Together(std::string_view Kind, const std::vector<std::string>& Parts)
		{
			const std::string Border = "strata-" + MakeSecretWord();
			std::string Out = "Content-Type: multipart/" + std::string(Kind) + ";\r\n boundary=\"" + Border + "\"\r\n\r\n";
			for (const std::string& Part : Parts)
			{
				Out += "--" + Border + "\r\n" + Part + "\r\n";
			}
			return Out + "--" + Border + "--\r\n";
		}

		std::string Headers(const FLetter& Letter)
		{
			std::string Out = std::format("Date: {:%a, %d %b %Y %H:%M:%S} +0000\r\n", Letter.Date);
			AddAddresses(Out, "From", {Letter.From});
			AddAddresses(Out, "To", Letter.To);
			AddAddresses(Out, "Cc", Letter.CopiesTo);
			AddAddresses(Out, "Reply-To", Letter.ReplyTo);
			Out += "Subject: " + HeaderText(Letter.Subject) + "\r\nMessage-ID: " + Letter.MessageId + "\r\n";
			if (!Letter.References.empty())
			{
				Out += "In-Reply-To: " + Letter.References.back() + "\r\nReferences:";
				for (const std::string& One : Letter.References)
				{
					Out += "\r\n " + One;
				}
				Out += LineEnd;
			}
			Out += Letter.bAutomatic ? "Auto-Submitted: auto-generated\r\nX-Auto-Response-Suppress: OOF\r\n" : "";
			return Out + "MIME-Version: 1.0\r\n";
		}

	} // namespace

	bool IsControl(char One)
	{
		return static_cast<unsigned char>(One) < ' ' || One == 127;
	}

	bool IsInsideCharacter(char One)
	{
		return (static_cast<unsigned char>(One) & 0xC0) == 0x80;
	}

	size_t WholeCharacters(std::string_view Text, size_t Most)
	{
		size_t Length = std::min(Most, Text.size());
		while (Length > 1 && Length < Text.size() && IsInsideCharacter(Text[Length]))
		{
			--Length;
		}
		return Length;
	}

	bool IsPlain(std::string_view Text)
	{
		return std::all_of(Text.begin(), Text.end(), [](char One)
		{ return !IsControl(One) && static_cast<unsigned char>(One) < 128; });
	}

	std::string ToBase64(std::string_view Bytes)
	{
		std::string Out((Bytes.size() + 2) / 3 * 4 + 1, '\0');
		const int Length = EVP_EncodeBlock(reinterpret_cast<unsigned char*>(Out.data()), reinterpret_cast<const unsigned char*>(Bytes.data()), static_cast<int>(Bytes.size()));
		Out.resize(static_cast<size_t>(Length));
		return Out;
	}

	std::string MakeMessageId(std::string_view Address)
	{
		return "<strata." + MakeSecretWord() + std::string(Address.substr(std::min(Address.rfind('@'), Address.size()))) + ">";
	}

	std::string Compose(const FLetter& Letter)
	{
		const std::string Plain = TextPart("plain", Letter.Text);
		const std::string Body = Letter.Html.empty() ? Plain : Together("alternative", {Plain, TextPart("html", Letter.Html)});
		if (Letter.Files.empty())
		{
			return Headers(Letter) + Body;
		}
		std::vector<std::string> Parts = {Body};
		for (const FEnclosed& File : Letter.Files)
		{
			Parts.push_back(FilePart(File));
		}
		return Headers(Letter) + Together("mixed", Parts);
	}

} // namespace Mail::Wire
