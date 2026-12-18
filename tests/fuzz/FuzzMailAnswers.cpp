// Fuzz target: what a mail server answers when letters are fetched (314). The input's first line is how a command begins
// ("UID FETCH", "SELECT", "LOGIN", "CAPABILITY", ...); the rest is what the pretend mailbox says to it in place of its own
// answer, "%" standing for the command's name. A letter waits in the mailbox, and the mail app fetches it. Whatever the
// server says, the mail app ends in an answer of its own (the letter, or a problem written on the mail server), never in a
// fault, and never waits longer than the mail_patience setting, which is a few seconds here.
#include "FuzzMail.h"

using namespace Strata;

STRATA_FUZZ_TARGET(MailAnswers)
{
	static Fuzz::FPretendMailbox Here("Answers");
	const size_t End = Input.find('\n');
	if (End == std::string_view::npos || End == 0)
	{
		return;
	}
	const Fuzz::FScope Scope;
	const FEnv Env = Scope.Env();
	Env.SetSetting("mail_patience", int64_t{3}); // what never ends is not waited for longer
	Here.Box.Says = {{std::string(Input.substr(0, End)), std::string(Input.substr(End + 1))}};
	const uint32_t Letter = Here.Box.Put("From: ada@outside.example\r\nTo: answers@house.example\r\nSubject: Hello\r\n\r\nHello.\r\n");
	Here.Fetch(Env);
	Here.Box.Says.clear();
	Here.Box.Remove(Letter);
	Env.SetSetting("mail_patience", int64_t{30});
	Env.Commit();
}
