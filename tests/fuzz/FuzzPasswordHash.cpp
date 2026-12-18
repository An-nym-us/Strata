// Fuzz target: a password's hash as it is kept (CheckPassword, CryptoPasswords.cpp; 314), as it could be found in a
// database that was changed by hand or brought in. Whatever is kept, the check says yes or no, and only the very hash
// of that password says yes.
#include "Fuzz.h"

#include "basics/Crypto.h"

STRATA_FUZZ_TARGET(PasswordHash)
{
	bool bReplace = false;
	try
	{
		const bool bMatches = Strata::Core::Crypto::CheckPassword("correct horse", Input, bReplace);
		Strata::Fuzz::Expect(!bMatches || Input.find('$') != std::string_view::npos, "a password matched a kept text that is no hash");
	}
	catch (const Strata::FError&)
	{ // refused: a kept text that is no hash, or one too costly to check
	}
}
