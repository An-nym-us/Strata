// Asking a provider's web address for a permission (OAuth 2, RFC 6749 and 7636): the little of HTTPS that takes, and the
// words made up for one sign-in. The connection is cpp-httplib's, the numbers and the sums OpenSSL's.
#pragma once

#include "Connection.h"

#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Mail::Wire
{

	using FFormValues = std::vector<std::pair<std::string, std::string>>;

	struct FWebAnswer
	{
		int Status = 0;
		std::string Body;
	};

	// Sends a form to an address that begins with https://, and gives what it answers, whatever that is. `Certificate`: of
	// a server that signs its own, as PEM. Throws an FWireError when nobody answers, or not who it should be.
	FWebAnswer PostForm(const std::string& Address, const FFormValues& Values, const std::string& Certificate = {});

	// An address with these values behind it: "https://one.example/in?client_id=7&scope=a%20b".
	std::string WithValues(const std::string& Address, const FFormValues& Values);

	// A word of 43 letters that nobody guesses, and the sum of one by which it is known without being told (SHA-256).
	std::string MakeSecretWord();
	std::string SumOfWord(std::string_view Word);

	// What a provider says about who signed in (an ID token, RFC 7519). It is read and not proved: it has to come from the
	// provider itself over an encrypted connection. Empty when it is none.
	std::string ReadIdentity(std::string_view Token);

} // namespace Mail::Wire
