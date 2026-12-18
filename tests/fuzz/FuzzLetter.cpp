// Fuzz target: a letter as a stranger's mail server hands it over (Mail::Wire::Parse), and what is shown of it. Reading
// never refuses a letter: whatever it is, the mailbox goes on to the next. Its words must be UTF-8, which the database asks for.
#include "Fuzz.h"

#include <json.hpp>

#include <mail/wire/Mime.h>

STRATA_FUZZ_TARGET(Letter)
{
	using namespace Strata;
	const Mail::Wire::FLetter Letter = Mail::Wire::Parse(Input);
	const Mail::Wire::FAnswerParts Parts = Mail::Wire::SplitAnswer(Letter.Text);
	Fuzz::Expect(Parts.New.size() + Parts.Earlier.size() <= Letter.Text.size() + 2, "an answer says more than its letter");
	for (const std::string& Text : {Letter.Subject, Letter.Text, Letter.Html, Letter.From.Name, Letter.MessageId, Parts.New, Parts.Earlier})
	{
		try
		{
			nlohmann::json(Text).dump();
		}
		catch (const nlohmann::json::exception&)
		{
			Fuzz::Found("a letter's words are not UTF-8");
		}
	}
	for (const Mail::Wire::FEnclosed& File : Letter.Files)
	{
		Fuzz::Expect(File.Bytes.size() <= Input.size(), "a file is bigger than the letter it came in");
	}
}
