// See Web.h.
#ifdef _WIN32
#	ifndef NOMINMAX
#		define NOMINMAX
#	endif
#endif
#include <httplib.h>

#include "Web.h"

#include <openssl/evp.h>
#include <openssl/rand.h>

#include <algorithm>

namespace Mail::Wire
{

	namespace
	{

		constexpr size_t MostAnswer = size_t{1} << 20;

		// Base64 as it stands in addresses: "-" and "_", and nothing at the end.
		std::string ForAddress(const unsigned char* Bytes, size_t Count)
		{
			std::string Out(4 * ((Count + 2) / 3) + 1, '\0');
			Out.resize(static_cast<size_t>(EVP_EncodeBlock(reinterpret_cast<unsigned char*>(Out.data()), Bytes, static_cast<int>(Count))));
			Out.erase(std::find(Out.begin(), Out.end(), '='), Out.end());
			std::replace(Out.begin(), Out.end(), '+', '-');
			std::replace(Out.begin(), Out.end(), '/', '_');
			return Out;
		}

	} // namespace

	FWebAnswer PostForm(const std::string& Address, const FFormValues& Values, const std::string& Certificate)
	{
		const std::string Start = "https://";
		const size_t Slash = std::min(Address.find('/', Start.size()), Address.size());
		if (!Address.starts_with(Start) || Slash == Start.size())
		{
			throw FWireError(ETrouble::ForGood, "A permission is only asked for at an address that begins with https://.");
		}
		httplib::Client Client(Address.substr(0, Slash));
		Client.set_connection_timeout(std::chrono::seconds(20)); // untested: one that is not there is waited for longer
		Client.set_read_timeout(std::chrono::seconds(30));       // untested: one that does not answer is waited for longer
		Client.set_payload_max_length(MostAnswer);
		if (!Certificate.empty())
		{
			Client.load_ca_cert_store(Certificate.data(), Certificate.size());
		}
		httplib::Params Form;
		for (const auto& [Name, Value] : Values)
		{
			Form.emplace(Name, Value);
		}
		const httplib::Result Answer = Client.Post(Slash < Address.size() ? Address.substr(Slash) : "/", Form);
		if (!Answer)
		{
			throw FWireError(ETrouble::Later, Address.substr(0, Slash) + " does not answer (" + httplib::to_string(Answer.error()) + ").");
		}
		return {Answer->status, Answer->body};
	}

	std::string WithValues(const std::string& Address, const FFormValues& Values)
	{
		std::string Out = Address;
		for (const auto& [Name, Value] : Values)
		{
			Out += (Out.find('?') == std::string::npos ? "?" : "&") + Name + "=" + httplib::encode_uri_component(Value);
		}
		return Out;
	}

	std::string MakeSecretWord()
	{
		unsigned char Random[32];
		if (RAND_bytes(Random, sizeof Random) != 1)
		{
			throw FWireError(ETrouble::Later, "This computer gives no random numbers now."); // untested: it always does
		}
		return ForAddress(Random, sizeof Random);
	}

	std::string SumOfWord(std::string_view Word)
	{
		unsigned char Sum[EVP_MAX_MD_SIZE];
		unsigned int Count = 0;
		EVP_Digest(Word.data(), Word.size(), Sum, &Count, EVP_sha256(), nullptr);
		return ForAddress(Sum, Count);
	}

	std::string ReadIdentity(std::string_view Token)
	{
		const size_t Begin = std::min(Token.find('.'), Token.size()), End = Token.find('.', Begin + 1);
		if (End == std::string_view::npos)
		{
			return {};
		}
		std::string Middle(Token.substr(Begin + 1, End - Begin - 1));
		std::replace(Middle.begin(), Middle.end(), '-', '+');
		std::replace(Middle.begin(), Middle.end(), '_', '/');
		const size_t Padding = (4 - Middle.size() % 4) % 4;
		Middle.append(Padding, '=');
		std::string Out(Middle.size() / 4 * 3 + 1, '\0');
		const int Count = Padding == 3 || Middle.empty() ? -1 : EVP_DecodeBlock(reinterpret_cast<unsigned char*>(Out.data()), reinterpret_cast<const unsigned char*>(Middle.data()), static_cast<int>(Middle.size()));
		Out.resize(Count < 0 ? 0 : static_cast<size_t>(Count) - Padding);
		return Out;
	}

} // namespace Mail::Wire
