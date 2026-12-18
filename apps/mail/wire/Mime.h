// Letters as they travel (RFC 5322 and MIME): writing one from its parts, and reading one somebody sent.
#pragma once

#include <ServerConnection.h> // src/wire: ToUtf8

#include <chrono>
#include <string>
#include <string_view>
#include <vector>

namespace Mail::Wire
{

	struct FAddress
	{
		std::string Name;    // what a person is called; may be empty
		std::string Address; // "ada@example.com"
	};

	struct FEnclosed
	{
		std::string Name;
		std::string Kind; // "application/pdf"
		std::string Bytes;
		std::string ContentId = {}; // of a picture the text shows ("cid:...")
	};

	struct FLetter
	{
		FAddress From;
		std::vector<FAddress> To, CopiesTo, ReplyTo;
		std::string Subject;
		std::string MessageId;               // with its angle brackets, as the next
		std::vector<std::string> References; // the letters before it in the conversation, the oldest first; the last is the one answered
		std::chrono::sys_seconds Date{};
		std::string Text, Html;
		std::vector<FEnclosed> Files;
		bool bAutomatic = false;   // written by a machine, sent to a list, or asking for it: nothing answers it by itself
		bool bBounce = false;      // a mail server tells that a letter did not arrive
		std::string Returned = {}; // which: the name of the letter that came back
	};

	// A sign that is none to read, and can end a line: below the blank, or the one called delete.
	bool IsControl(char One);

	// Whether a text holds only the signs every mail server takes as they are: ASCII's, and none that IsControl names.
	bool IsPlain(std::string_view Text);

	// Whether a byte stands in the middle of a UTF-8 character: a text is not cut before it.
	bool IsInsideCharacter(char One);

	// How many bytes of a UTF-8 text fit, without cutting a character in two.
	size_t WholeCharacters(std::string_view Text, size_t Most);

	std::string ToBase64(std::string_view Bytes);

	// The letter as it is handed to a mail server, every line ending in "\r\n" and nothing in it beyond ASCII.
	std::string Compose(const FLetter& Letter);

	// A name for a letter that nobody guesses and no other letter has: "<...@my.example>".
	std::string MakeMessageId(std::string_view Address);

	// Reads a letter from outside (MimeRead.cpp). What is broken in it is left out or read as well as it can be: it never
	// throws for what a stranger sent.
	FLetter Parse(std::string_view Raw);

	// The addresses in a header line, as "Ada <ada@example.com>, bob@example.com" names them; what is no address is left out.
	std::vector<FAddress> ParseAddresses(std::string_view Line);

	using Strata::Network::ToUtf8; // src/wire/ServerConnection.h

	// The words of a page of HTML, its paragraphs as lines: what a letter says, without how it looks.
	std::string TextOfHtml(std::string_view Html);

	// An answer, and the letters before it that mail programs put below what is new. Where that cannot be told, all is new.
	struct FAnswerParts
	{
		std::string New, Earlier;
	};
	FAnswerParts SplitAnswer(std::string_view Text);

	// A text whose signs mean nothing in HTML.
	std::string EscapeHtml(std::string_view Text);

	// A person's text as HTML that shows just that: its signs are no tags, its lines stay lines, its web addresses are links.
	std::string HtmlOfText(std::string_view Text);

} // namespace Mail::Wire
