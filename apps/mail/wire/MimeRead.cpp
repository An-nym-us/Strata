// Reading letters strangers sent. See Mime.h. Nothing here trusts a word of them: not their sizes, not their nesting.
#include "Mime.h"

#include <openssl/evp.h>

#include <algorithm>
#include <cctype>
#include <map>
#include <memory>
#include <optional>
#include <set>

namespace Mail::Wire
{
	namespace
	{

		constexpr int MostParts = 200, MostDepth = 12;
		constexpr size_t MostHeader = 100000; // bytes of one header's value: what is longer is cut
		constexpr size_t MostBorder = 70;     // what stands between a letter's parts is no longer than this (RFC 2046)
		constexpr size_t MostFileName = 200, MostLetterName = 250;

		std::string Lower(std::string_view Text)
		{
			std::string Out(Text);
			std::transform(Out.begin(), Out.end(), Out.begin(), [](unsigned char One)
			{ return static_cast<char>(std::tolower(One)); });
			return Out;
		}

		std::string_view Trimmed(std::string_view Text)
		{
			constexpr std::string_view Blank = " \t\r\n";
			const size_t From = Text.find_first_not_of(Blank);
			return From == std::string_view::npos ? std::string_view() : Text.substr(From, Text.find_last_not_of(Blank) - From + 1);
		}

		bool IsHexPair(std::string_view Text)
		{
			const std::string_view Pair = Text.substr(0, 2);
			return Pair.size() == 2 && std::all_of(Pair.begin(), Pair.end(), [](unsigned char One)
			{ return std::isxdigit(One) != 0; });
		}

		// Bytes written as `Sign` and two hex digits ("=C3", "%C3") put back; what is none of these stays as it is.
		std::string Unhexed(std::string_view Text, char Sign)
		{
			std::string Out;
			for (size_t At = 0; At < Text.size(); ++At)
			{
				const bool bThere = Text[At] == Sign && IsHexPair(Text.substr(At + 1));
				Out += bThere ? static_cast<char>(std::stoi(std::string(Text.substr(At + 1, 2)), nullptr, 16)) : Text[At];
				At += bThere ? 2 : 0;
			}
			return Out;
		}

		std::string FromQuotedPrintable(std::string_view Text)
		{
			std::string Joined; // a "=" at the end of a line says that the line goes on in the next
			for (size_t At = 0; At < Text.size(); ++At)
			{
				const std::string_view Rest = Text.substr(At);
				const size_t Skipped = Rest.starts_with("=\r\n") ? 3u : Rest.starts_with("=\n") ? 2u
				                                                                                : 0u;
				Joined += Skipped ? std::string_view() : Rest.substr(0, 1);
				At += Skipped ? Skipped - 1 : 0;
			}
			return Unhexed(Joined, '=');
		}

		// OpenSSL reads it, and stops at what is none; what it read until then is kept.
		std::string FromBase64(std::string_view Text)
		{
			const std::unique_ptr<EVP_ENCODE_CTX, decltype(&EVP_ENCODE_CTX_free)> Context(EVP_ENCODE_CTX_new(), &EVP_ENCODE_CTX_free);
			EVP_DecodeInit(Context.get()); // untested: a new context stands at its beginning already, which OpenSSL does not promise
			std::string Out(Text.size() / 4 * 3 + 128, '\0');
			size_t Done = 0;
			const auto Add = [&](std::string_view Part) // false: that was the end, or is none of it
			{
				int Length = 0;
				const int More = EVP_DecodeUpdate(Context.get(), reinterpret_cast<unsigned char*>(Out.data()) + Done, &Length, reinterpret_cast<const unsigned char*>(Part.data()), static_cast<int>(Part.size()));
				Done += static_cast<size_t>(Length);
				return More == 1;
			};
			bool bMore = true;
			for (size_t At = 0; bMore && At < Text.size(); At += 65536)
			{
				bMore = Add(Text.substr(At, 65536));
			}
			for (int Missing = 0; bMore && Missing < 2; ++Missing)
			{
				bMore = Add("="); // some programs leave these out at the end, and OpenSSL would leave out the last line for it
			}
			Out.resize(Done);
			return Out;
		}

		std::string Decoded(std::string_view Body, std::string_view Way)
		{
			const std::string Said = Lower(Trimmed(Way));
			return Said == "base64" ? FromBase64(Body) : Said == "quoted-printable" ? FromQuotedPrintable(Body)
			                                                                        : std::string(Body);
		}

		// One encoded word's bytes: "B" or "Q", and what stands between the last question marks.
		std::string WordBytes(char Way, std::string Word)
		{
			if (Way == 'B' || Way == 'b')
			{
				return FromBase64(Word);
			}
			std::replace(Word.begin(), Word.end(), '_', ' ');
			return Unhexed(Word, '=');
		}

		// A header's text with its encoded words ("=?UTF-8?B?...?=") put back. Some programs cut a character in two between
		// words, so those that follow each other are read as one.
		std::string HeaderWords(std::string_view Text)
		{
			std::string Out, Bytes, BytesSet;
			const auto Finish = [&]
			{
				Out += ToUtf8(Bytes, BytesSet);
				Bytes.clear();
			};
			while (!Text.empty())
			{
				const size_t Begin = Text.find("=?");
				const size_t Set = Begin == std::string_view::npos ? Begin : Text.find('?', Begin + 2);
				const size_t Way = Set == std::string_view::npos ? Set : Text.find('?', Set + 1);
				const bool bBegins = Way == Set + 2; // never where one of the two is not there
				const size_t Close = bBegins ? Text.find("?=", Way + 1) : std::string_view::npos;
				if (Close == std::string_view::npos)
				{
					// What looks like the beginning of a word and is none is passed over. Where one begins and nothing ends it,
					// or nothing begins, no word comes any more: the rest is taken as it is, and not read once for each "=?" in it.
					// untested (always so; without): the same text comes of it, only as slowly as before
					const size_t Step = Way != std::string_view::npos && !bBegins ? Begin + 2 : Text.size();
					Finish();
					Out += Text.substr(0, Step);
					Text.remove_prefix(Step);
					continue;
				}
				const std::string_view Before = Text.substr(0, Begin);
				std::string_view SetName = Text.substr(Begin + 2, Set - Begin - 2);
				SetName = SetName.substr(0, SetName.find('*')); // a language may stand behind it
				const bool bBlank = Trimmed(Before).empty(), bGoesOn = !Bytes.empty() && bBlank;
				if (!bGoesOn || Lower(SetName) != BytesSet)
				{
					Finish();
					Out += bGoesOn ? std::string_view() : Before; // blanks between two such words are not meant
					BytesSet = Lower(SetName);
				}
				Bytes += WordBytes(Text[Set + 1], std::string(Text.substr(Way + 1, Close - Way - 1)));
				Text.remove_prefix(Close + 2);
			}
			Finish();
			return Out;
		}

		struct FPart
		{
			std::map<std::string, std::string> Headers; // by name in small letters, lines joined, not decoded yet
			std::string_view Body;

			std::string Header(const std::string& Name) const
			{
				const auto Found = Headers.find(Name);
				return Found == Headers.end() ? std::string() : Found->second;
			}
		};

		// A letter, or one part of it, cut into its headers and the rest.
		FPart Cut(std::string_view Raw)
		{
			FPart Out;
			std::string* Last = nullptr;
			while (!Raw.empty())
			{
				const size_t Found = Raw.find('\n');
				std::string_view Line = Raw.substr(0, Found);
				Raw.remove_prefix(Found == std::string_view::npos ? Raw.size() : Found + 1);
				Line = Line.ends_with('\r') ? Line.substr(0, Line.size() - 1) : Line;
				if (Line.empty())
				{
					break;
				}
				const size_t Colon = Line.find(':');
				if (Line[0] == ' ' || Line[0] == '\t')
				{
					if (Last)
					{
						Last->append(Line.substr(0, MostHeader - Last->size()));
					}
				}
				else if (Colon != std::string_view::npos && Out.Headers.size() < 500)
				{
					const auto [At, bNew] = Out.Headers.emplace(Lower(Trimmed(Line.substr(0, Colon))), std::string(Trimmed(Line.substr(Colon + 1)).substr(0, MostHeader)));
					Last = bNew ? &At->second : nullptr; // of two with one name the first counts
				}
			}
			for (auto& [Name, Value] : Out.Headers)
			{
				Value = ToUtf8(Value, ""); // some programs write other letters than these as they come
			}
			Out.Body = Raw;
			return Out;
		}

		// "text/plain; charset=utf-8; name*0*=UTF-8''a%20b": the value itself, and its parameters by name.
		struct FValueLine
		{
			std::string Value;
			std::map<std::string, std::string> Parameters;

			std::string Parameter(const std::string& Name) const
			{
				const auto Found = Parameters.find(Name);
				return Found == Parameters.end() ? std::string() : Found->second;
			}
			// A name that may be in one piece or in several, encoded or not (RFC 2231), or written as encoded words.
			std::string Name(const std::string& Called) const
			{
				std::string Whole = Parameter(Called + "*");
				std::string Next = Whole.empty() ? "more" : "";
				for (int Piece = 0; Piece < 50 && !Next.empty(); ++Piece)
				{
					const std::string At = Called + "*" + std::to_string(Piece);
					Next = Parameter(At + "*") + Parameter(At);
					Whole += Next;
				}
				const size_t Set = Whole.find('\''), Language = Set == std::string::npos ? Set : Whole.find('\'', Set + 1);
				if (Language != std::string::npos)
				{
					return ToUtf8(Unhexed(std::string_view(Whole).substr(Language + 1), '%'), Whole.substr(0, Set));
				}
				return Whole.empty() ? HeaderWords(Parameter(Called)) : Whole;
			}
		};

		// A parameter's value from `At` on, which is left at the ";" after it.
		std::string ParameterValue(std::string_view Line, size_t& At)
		{
			std::string Out;
			for (bool bQuoted = false; At < Line.size() && (bQuoted || Line[At] != ';'); ++At)
			{
				if (Line[At] == '"')
				{
					bQuoted = !bQuoted;
					continue;
				}
				At += Line[At] == '\\' && bQuoted && At + 1 < Line.size();
				Out += Line[At];
			}
			return std::string(Trimmed(Out));
		}

		FValueLine CutValue(std::string_view Line)
		{
			FValueLine Out;
			size_t At = std::min(Line.find(';'), Line.size());
			Out.Value = Lower(Trimmed(Line.substr(0, At)));
			while (At < Line.size() && Out.Parameters.size() < 100)
			{
				const size_t Equals = Line.find('=', At + 1);
				if (Equals == std::string_view::npos)
				{
					break;
				}
				const std::string Name = Lower(Trimmed(Line.substr(At + 1, Equals - At - 1)));
				At = Equals + 1;
				Out.Parameters.emplace(Name, ParameterValue(Line, At));
			}
			return Out;
		}

		// Only the last part of a name a stranger gave a file, without what ends a line; of a long one its end, from a whole
		// character on.
		std::string FileName(std::string Name)
		{
			const size_t Slash = Name.find_last_of("/\\");
			Name = Slash == std::string::npos ? Name : Name.substr(Slash + 1);
			std::erase_if(Name, IsControl);
			size_t From = Name.size() - std::min(Name.size(), MostFileName);
			while (IsInsideCharacter(Name[From])) // behind the last letter stands none
			{
				++From;
			}
			return Name.substr(From);
		}

		// Goes through a letter's parts, the parts within them too, and puts what each holds where it belongs.
		class FReader
		{
			FLetter& Letter;
			int Seen = 0;

		public:
			explicit FReader(FLetter& InLetter)
				: Letter(InLetter)
			{
			}

			void Read(const FPart& Part, int Depth)
			{
				if (++Seen > MostParts || Depth > MostDepth)
				{
					return;
				}
				const std::string Said = Part.Header("content-type");
				const FValueLine Kind = CutValue(Said.empty() ? "text/plain" : std::string_view(Said));
				const std::string Border = Kind.Parameter("boundary");
				if (Kind.Value.starts_with("multipart/") && !Border.empty() && Border.size() <= MostBorder)
				{
					Letter.bBounce = Letter.bBounce || (Kind.Value == "multipart/report" && Lower(Kind.Parameter("report-type")) == "delivery-status");
					ReadSeveral(Part.Body, "--" + Border, Depth);
					return;
				}
				const FValueLine Place = CutValue(Part.Header("content-disposition"));
				const std::string Given = Place.Name("filename").empty() ? Kind.Name("name") : Place.Name("filename");
				const bool bText = Kind.Value == "text/plain" || Kind.Value == "text/html";
				std::string Bytes = Decoded(Part.Body, Part.Header("content-transfer-encoding"));
				if (bText && Place.Value != "attachment" && Given.empty())
				{
					std::string& Into = Kind.Value == "text/html" ? Letter.Html : Letter.Text;
					Into += (Into.empty() ? "" : "\n") + ToUtf8(Bytes, Kind.Parameter("charset"));
					return;
				}
				const std::string Called = FileName(Given), Id = Part.Header("content-id");
				Letter.Files.push_back({!Called.empty() ? Called : Kind.Value == "message/rfc822" ? "letter.eml"
				                                                                                  : "file",
				                        Kind.Value, std::move(Bytes), Id.size() > 2 && Id.front() == '<' && Id.back() == '>' ? Id.substr(1, Id.size() - 2) : std::string()});
			}

		private:
			void ReadSeveral(std::string_view Body, const std::string& Border, int Depth)
			{
				std::optional<size_t> Begin;
				const std::string LastBorder = Border + "--";
				for (size_t At = 0; At < Body.size();)
				{
					const size_t Found = Body.find('\n', At);
					const size_t Next = Found == std::string_view::npos ? Body.size() : Found + 1;
					const std::string_view Line = Trimmed(Body.substr(At, Next - At));
					const bool bLast = Line == LastBorder;
					if (Line == Border || bLast)
					{
						if (Begin)
						{
							ReadBetween(Body.substr(*Begin, At - *Begin), Depth);
						}
						Begin = bLast ? std::nullopt : std::optional(Next);
					}
					At = Next;
				}
				if (Begin)
				{
					ReadBetween(Body.substr(*Begin), Depth); // the letter was cut off
				}
			}
			// The line end before a border belongs to the border.
			void ReadBetween(std::string_view Raw, int Depth)
			{
				Raw = Raw.ends_with('\n') ? Raw.substr(0, Raw.size() - 1) : Raw;
				Raw = Raw.ends_with('\r') ? Raw.substr(0, Raw.size() - 1) : Raw;
				Read(Cut(Raw), Depth + 1);
			}
		};

		// Whether what stands between two angle brackets, and with them, can be a letter's name: signs of ASCII one can see,
		// none of them a blank, and not too many.
		bool IsLetterName(std::string_view Name)
		{
			return Name.size() > 2 && Name.size() <= MostLetterName && std::all_of(Name.begin() + 1, Name.end() - 1, [](char One)
			{ return One > ' ' && One < 127; });
		}

		// The names of letters in a header line, each with its angle brackets.
		// A stranger's name for a letter is written into the letters we send: nothing in it ends a line there.
		std::vector<std::string> IdsIn(std::string_view Line)
		{
			std::vector<std::string> Out;
			size_t Open = std::string_view::npos; // where the last "<" stands that nothing has closed
			for (size_t At = Line.find_first_of("<>"); At != std::string_view::npos && Out.size() < 100; At = Line.find_first_of("<>", At + 1))
			{
				if (Line[At] == '>' && Open != std::string_view::npos && IsLetterName(Line.substr(Open, At - Open + 1)))
				{
					Out.emplace_back(Line.substr(Open, At - Open + 1));
				}
				Open = Line[At] == '<' ? At : std::string_view::npos;
			}
			return Out;
		}

	} // namespace

	namespace
	{

		// Goes through a line of addresses, one character after the other.
		struct FAddressReader
		{
			std::vector<FAddress> Found;
			std::string Name, Address;
			bool bQuoted = false, bAngle = false, bHadAngle = false;
			int Comment = 0;

			void Finish()
			{
				const std::string Whole(Trimmed(bHadAngle ? Address : Name));
				const bool bWhole = std::none_of(Whole.begin(), Whole.end(), [](char One)
				{ return IsControl(One) || One == ' ' || One == '<' || One == '>'; }); // written into a letter later, where such a character would end the line
				if (bWhole && Whole.find('@') != std::string::npos && Found.size() < 500)
				{
					Found.push_back({bHadAngle ? HeaderWords(Trimmed(Name)) : std::string(), Whole});
				}
				Name.clear();
				Address.clear();
				bAngle = bHadAngle = false;
			}

			void ReadSign(char One)
			{
				if (One == '"' && !bAngle)
				{
					bQuoted = !bQuoted;
				}
				else if (bQuoted)
				{
					Name += One;
				}
				else if (One == '<' || One == '>')
				{
					bAngle = One == '<';
					bHadAngle = true;
				}
				else if (!bAngle && (One == ',' || One == ';'))
				{
					Finish();
				}
				else if (!bAngle && One == ':')
				{
					Name.clear(); // it was the name of a group of addresses
				}
				else
				{
					(bAngle ? Address : Name) += One;
				}
			}

			void Read(std::string_view Line)
			{
				for (size_t At = 0; At < Line.size(); ++At)
				{
					const char One = Line[At];
					if (One == '\\' && (bQuoted || Comment))
					{
						Name += Comment ? std::string_view() : Line.substr(At + 1, 1);
						++At;
					}
					else if (!bQuoted && (One == '(' || (One == ')' && Comment)))
					{
						Comment += One == '(' ? 1 : -1;
					}
					else if (!Comment)
					{
						ReadSign(One);
					}
				}
				Finish();
			}
		};

		// Which letter came back: a mail server sends it, or what stood above its text, along with the news.
		std::string ReturnedIn(const FLetter& News)
		{
			for (const FEnclosed& File : News.Files)
			{
				if (File.Kind == "message/rfc822" || File.Kind == "text/rfc822-headers")
				{
					const std::vector<std::string> Found = IdsIn(Cut(File.Bytes).Header("message-id"));
					return Found.empty() ? std::string() : Found.front();
				}
			}
			const size_t At = Lower(News.Text).find("message-id:");
			const std::vector<std::string> Found = IdsIn(std::string_view(News.Text).substr(std::min(At, News.Text.size()), 1000));
			return Found.empty() ? std::string() : Found.front();
		}

		// Whether nothing may answer a letter by itself: a machine wrote it, it went to a list, or it says so. Whoever answers
		// such a one writes to somebody who never asked, or to a machine that answers again.
		bool IsNotToAnswer(const FPart& Whole, std::string_view From)
		{
			static const std::set<std::string_view> Marks = {"list-id", "list-unsubscribe", "x-auto-response-suppress", "x-autoreply", "x-autorespond"};
			static const std::set<std::string_view> ToMany = {"bulk", "list", "junk", "auto_reply"}, Machines = {"postmaster", "mailer-daemon", "noreply", "no-reply"};
			const std::string Submitted = Lower(Whole.Header("auto-submitted")), Precedence = Lower(Whole.Header("precedence")), Sender = Lower(From.substr(0, From.find('@')));
			const bool bMarked = std::any_of(Marks.begin(), Marks.end(), [&Whole](std::string_view Mark)
			{ return Whole.Headers.contains(std::string(Mark)); });
			return bMarked || (!Submitted.empty() && Submitted != "no") || ToMany.contains(Precedence) || Whole.Header("return-path") == "<>" || Machines.contains(Sender);
		}

	} // namespace

	std::vector<FAddress> ParseAddresses(std::string_view Line)
	{
		FAddressReader Reader;
		Reader.Read(Line);
		return Reader.Found;
	}

	// review: reading letters from outside: sizes, nesting, and that nothing in one is taken for more than text
	FLetter Parse(std::string_view Raw)
	{
		FLetter Out;
		const FPart Whole = Cut(Raw);
		const std::vector<FAddress> From = ParseAddresses(Whole.Header("from"));
		Out.From = From.empty() ? FAddress() : From.front();
		Out.To = ParseAddresses(Whole.Header("to"));
		Out.CopiesTo = ParseAddresses(Whole.Header("cc"));
		for (const char* More : {"delivered-to", "x-original-to"})
		{ // where it really came in, when it was sent to nobody by name
			const std::vector<FAddress> Found = ParseAddresses(Whole.Header(More));
			Out.To.insert(Out.To.end(), Found.begin(), Found.end());
		}
		Out.ReplyTo = ParseAddresses(Whole.Header("reply-to"));
		Out.Subject = HeaderWords(Whole.Header("subject"));
		const std::vector<std::string> Own = IdsIn(Whole.Header("message-id")), Answered = IdsIn(Whole.Header("in-reply-to"));
		Out.MessageId = Own.empty() ? std::string() : Own.front();
		Out.References = IdsIn(Whole.Header("references"));
		for (const std::string& One : Answered)
		{
			std::erase(Out.References, One);
			Out.References.push_back(One); // the one it answers comes last
		}
		const bool bNoReturn = Whole.Header("return-path") == "<>", bPostmaster = Lower(Out.From.Address).starts_with("mailer-daemon@") || Lower(Out.From.Address).starts_with("postmaster@");
		Out.bAutomatic = IsNotToAnswer(Whole, Out.From.Address);
		Out.bBounce = bNoReturn && bPostmaster;
		FReader(Out).Read(Whole, 0);
		Out.bAutomatic = Out.bAutomatic || Out.bBounce;
		Out.Returned = Out.bBounce ? ReturnedIn(Out) : std::string();
		Out.Text = Out.Text.empty() ? TextOfHtml(Out.Html) : Out.Text;
		std::erase(Out.Text, '\r'); // lines end as they do everywhere else here
		return Out;
	}

} // namespace Mail::Wire
