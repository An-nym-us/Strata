// Strata: tokens, hashes, seals and signatures, through OpenSSL. See Crypto.h.
#include "basics/Crypto.h"

#include "basics/CryptoParts.h"

#include <Strata/Sdk.h>

#include <openssl/crypto.h>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/rand.h>
#include <openssl/x509.h>

#include <ctime>
#include <iomanip>
#include <memory>
#include <sstream>

namespace Strata::Core::Crypto
{
	void Fail(const char* What)
	{
		throw FFault(std::string("the password functions failed: ") + What); // not a refusal: the login is answered 500 and the reason goes to the log
	}

	std::string RandomBytes(size_t Count)
	{
		std::string Out(Count, '\0');
		if (Count && RAND_bytes(reinterpret_cast<unsigned char*>(Out.data()), static_cast<int>(Count)) != 1)
		{
			Fail("no random bytes could be had");
		}
		return Out;
	}

	std::string NewToken()
	{
		return ToBase64(RandomBytes(32), EBase64::Url);
	}

	std::string Sha256(std::string_view Text)
	{
		unsigned char Digest[32];
		unsigned int Length = 0;
		if (EVP_Digest(Text.data(), Text.size(), Digest, &Length, EVP_sha256(), nullptr) != 1 || Length != 32)
		{
			Fail("SHA-256");
		}
		return std::string(reinterpret_cast<const char*>(Digest), Length);
	}

	std::string Sha256Hex(std::string_view Text)
	{
		return Hex(Sha256(Text));
	}

	std::string NameForDatabase(std::string_view Full)
	{
		constexpr size_t Longest = 63, Kept = 54, Tag = 8; // PostgreSQL's NAMEDATALEN less one; 54 + "_" + 8 is 63
		return Full.size() <= Longest ? std::string(Full) : std::string(Full.substr(0, Kept)) + "_" + Sha256Hex(Full).substr(0, Tag);
	}

	std::string SealBytes(std::string_view Key, std::string_view Text)
	{
		unsigned char Digest[32];
		if (!EVP_Q_mac(nullptr, "HMAC", nullptr, "SHA256", nullptr, Key.data(), Key.size(), reinterpret_cast<const unsigned char*>(Text.data()), Text.size(), Digest, sizeof(Digest), nullptr))
		{
			Fail("HMAC-SHA-256"); // untested: every OpenSSL the server starts with has it
		}
		return std::string(reinterpret_cast<const char*>(Digest), sizeof(Digest));
	}

	std::string Sealed(std::string_view Key, std::string_view Text)
	{
		return Hex(SealBytes(Key, Text));
	}

	namespace
	{
		struct FKeyFree
		{
			void operator()(EVP_PKEY* Key) const
			{
				// untested: what is left out gives memory back, which no test sees
				EVP_PKEY_free(Key);
			}
			void operator()(EVP_MD_CTX* Context) const
			{
				// untested: what is left out gives memory back, which no test sees
				EVP_MD_CTX_free(Context);
			}
		};
		using FPublicKey = std::unique_ptr<EVP_PKEY, FKeyFree>;

		// A public key read; nothing when it is not one, or of a kind that is not taken.
		FPublicKey SigningKey(const std::string& PublicKey)
		{
			const unsigned char* At = reinterpret_cast<const unsigned char*>(PublicKey.data());
			FPublicKey Key(d2i_PUBKEY(nullptr, &At, static_cast<long>(PublicKey.size())));
			char Curve[32] = {};
			// untested (without "Key"): no key is of no kind
			const bool bTaken = Key && (EVP_PKEY_is_a(Key.get(), "ED25519") ||
			                            // untested (without "EVP_PKEY_is_a(Key.get(), "EC")"): no other kind has a curve of that name
			                            (EVP_PKEY_is_a(Key.get(), "EC") && EVP_PKEY_get_group_name(Key.get(), Curve, sizeof(Curve), nullptr) == 1 && std::string_view(Curve) == "prime256v1") ||
			                            (EVP_PKEY_is_a(Key.get(), "RSA") && EVP_PKEY_get_bits(Key.get()) >= 2048));
			ERR_clear_error(); // a key that could not be read leaves its reason behind, which is nobody else's
			return bTaken ? std::move(Key) : nullptr;
		}
	} // namespace

	bool IsSigningKey(const std::string& PublicKey)
	{
		return SigningKey(PublicKey) != nullptr;
	}

	bool IsSignedBy(const std::string& PublicKey, std::string_view Text, std::string_view Signature)
	{
		const FPublicKey Key = SigningKey(PublicKey);
		const std::unique_ptr<EVP_MD_CTX, FKeyFree> Context(EVP_MD_CTX_new());
		// Ed25519 makes the digest itself.
		// untested (without "Key"): without one it does not begin
		const bool bBegun = Key && EVP_DigestVerifyInit(Context.get(), nullptr, EVP_PKEY_is_a(Key.get(), "ED25519") ? nullptr : EVP_sha256(), nullptr, Key.get()) == 1;
		// untested (without "bBegun"): what did not begin does not end well
		const bool bRight = bBegun && EVP_DigestVerify(Context.get(), reinterpret_cast<const unsigned char*>(Signature.data()), Signature.size(), reinterpret_cast<const unsigned char*>(Text.data()), Text.size()) == 1;
		ERR_clear_error();
		return bRight;
	}

	std::string TimeCode(std::string_view Secret, int64_t Step)
	{
		unsigned char Counter[8], Digest[20];
		for (size_t Index = 0; Index < sizeof(Counter); ++Index)
		{
			Counter[Index] = static_cast<unsigned char>(Step >> (56 - 8 * Index));
		}
		if (!EVP_Q_mac(nullptr, "HMAC", nullptr, "SHA1", nullptr, Secret.data(), Secret.size(), Counter, sizeof(Counter), Digest, sizeof(Digest), nullptr))
		{
			Fail("HMAC-SHA1"); // untested: every OpenSSL the server starts with has it
		}
		const size_t From = Digest[19] & 15u; // the last half byte says which four bytes make the number
		const uint32_t Number = (uint32_t(Digest[From] & 127) << 24) | (uint32_t(Digest[From + 1]) << 16) | (uint32_t(Digest[From + 2]) << 8) | Digest[From + 3];
		const std::string Text = std::to_string(1000000 + Number % 1000000); // a 1 in front keeps the noughts
		return Text.substr(1);
	}

	bool SameSecret(std::string_view Left, std::string_view Right)
	{
		return Left.size() == Right.size() && CRYPTO_memcmp(Left.data(), Right.data(), Left.size()) == 0;
	}

	std::string LibraryVersion()
	{
		return OpenSSL_version(OPENSSL_VERSION);
	}

	std::string OldLibraryWarning(const std::string& Version, FDateValue Today)
	{
		std::istringstream Words(Version);
		std::string Name, Number;
		std::tm Released{};
		Words >> Name >> Number >> std::get_time(&Released, "%d %b %Y");
		if (!Words || Today - FDateValue::Of(Released.tm_year + 1900, Released.tm_mon + 1, Released.tm_mday) <= 365)
		{
			return "";
		}
		return Version + " is more than a year old: what was found unsafe in it since is not fixed here. Install the newest OpenSSL 3 (on Windows it comes with PostgreSQL).";
	}
} // namespace Strata::Core::Crypto
