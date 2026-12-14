// Strata: passwords, tokens and hashes, through OpenSSL. See Crypto.h.
#include "Crypto.h"

#include <Strata/Sdk.h>

#include <openssl/core_names.h>
#include <openssl/crypto.h>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/kdf.h>
#include <openssl/params.h>
#include <openssl/rand.h>
#include <openssl/x509.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <climits>
#include <ctime>
#include <iomanip>
#include <memory>
#include <semaphore>
#include <sstream>
#include <vector>

namespace Strata::Core::Crypto
{
	namespace
	{
		// The costs of a new password. RFC 9106's second recommendation keeps 64 MiB and
		// three passes with four lanes; one lane and two passes keep a login near a tenth of
		// a second on one core, which is what a server answering many people can pay.
		constexpr uint32_t PassesNow = 2;
		constexpr uint32_t MemoryNowKiB = 64 * 1024;
		constexpr uint32_t LanesNow = 1;
		constexpr size_t SaltBytes = 16;
		constexpr size_t HashBytes = 32;

		// Costs a kept text may ask for at most. A kept text is data: one that asks for
		// terabytes of memory or a billion passes must not be able to stop the server.
		// No more memory than a new password gets: the Argon2idAtOnce turns count runs, so
		// this is what bounds what they hold together (4 x 64 MiB). More passes than a new one has
		// are for less memory: all in all no check costs more than four times a new one's.
		constexpr uint32_t MostMemoryKiB = MemoryNowKiB;
		constexpr uint32_t MostPasses = 64;
		constexpr uint64_t MostPassesTimesMemory = uint64_t(4) * PassesNow * MemoryNowKiB;
		constexpr uint32_t MostLanes = 16;
		constexpr uint32_t MostRounds = 10'000'000;

		[[noreturn]] void Fail(const char* What)
		{
			throw FFault(std::string("the password functions failed: ") + What); // not a refusal: the login is answered 500 and the reason goes to the log
		}

		// The pieces of a kept text between '$' signs; the first is empty.
		std::vector<std::string_view> Pieces(std::string_view Text)
		{
			std::vector<std::string_view> Out;
			size_t Start = 0;
			while (true)
			{
				const size_t Next = Text.find('$', Start);
				Out.push_back(Text.substr(Start, Next == std::string_view::npos ? std::string_view::npos : Next - Start));
				if (Next == std::string_view::npos)
				{
					return Out;
				}
				Start = Next + 1;
			}
		}

		bool Number(std::string_view Text, uint32_t Most, uint32_t& Out)
		{
			if (Text.empty() || Text.size() > 10)
			{
				return false;
			}
			uint64_t Value = 0;
			for (char Character : Text)
			{
				if (Character < '0' || Character > '9')
				{
					return false;
				}
				Value = Value * 10 + static_cast<uint64_t>(Character - '0');
			}
			if (Value == 0 || Value > Most)
			{
				return false;
			}
			Out = static_cast<uint32_t>(Value);
			return true;
		}

		struct FKdfFree
		{
			void operator()(EVP_KDF* Kdf) const
			{
				EVP_KDF_free(Kdf);
			}
			void operator()(EVP_KDF_CTX* Ctx) const
			{
				EVP_KDF_CTX_free(Ctx);
			}
		};

		std::counting_semaphore<Argon2idAtOnce> GArgon2idTurns(Argon2idAtOnce);
		std::atomic<int> GArgon2idRunning{0};
		std::atomic<int> GArgon2idMost{0};
		std::atomic<EFault> GFault{EFault::None};

		// One of the Argon2idAtOnce turns, held while it lives: an Argon2id run waits here
		// for a free turn before it takes its memory.
		struct FArgon2idTurn
		{
			FArgon2idTurn()
			{
				GArgon2idTurns.acquire();
				const int Now = ++GArgon2idRunning;
				int Most = GArgon2idMost.load();
				while (Now > Most && !GArgon2idMost.compare_exchange_weak(Most, Now))
				{
				}
			}
			~FArgon2idTurn()
			{
				--GArgon2idRunning;
				GArgon2idTurns.release();
			}
			FArgon2idTurn(const FArgon2idTurn&) = delete;
			FArgon2idTurn& operator=(const FArgon2idTurn&) = delete;
		};
	} // namespace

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

	std::string Sealed(std::string_view Key, std::string_view Text)
	{
		unsigned char Digest[32];
		if (!EVP_Q_mac(nullptr, "HMAC", nullptr, "SHA256", nullptr, Key.data(), Key.size(), reinterpret_cast<const unsigned char*>(Text.data()), Text.size(), Digest, sizeof(Digest), nullptr))
		{
			Fail("HMAC-SHA-256"); // untested: every OpenSSL the server starts with has it
		}
		return Hex(std::string_view(reinterpret_cast<const char*>(Digest), sizeof(Digest)));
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

	bool SameSecret(std::string_view Left, std::string_view Right)
	{
		return Left.size() == Right.size() && CRYPTO_memcmp(Left.data(), Right.data(), Left.size()) == 0;
	}

	std::string Argon2id(std::string_view Password, std::string_view Salt, uint32_t Passes, uint32_t MemoryKiB, uint32_t Lanes,
	                     std::string_view Secret, std::string_view Extra, size_t Length)
	{
		std::unique_ptr<EVP_KDF, FKdfFree> Kdf(GFault == EFault::NoArgon2id ? nullptr : EVP_KDF_fetch(nullptr, "ARGON2ID", nullptr));
		if (!Kdf)
		{
			Fail("this OpenSSL has no Argon2id (3.2 or newer is needed)");
		}
		std::unique_ptr<EVP_KDF_CTX, FKdfFree> Ctx(EVP_KDF_CTX_new(Kdf.get()));
		if (!Ctx)
		{
			Fail("Argon2id could not be started");
		}
		uint32_t Threads = 1;
		uint32_t Version = 0x13;
		std::vector<OSSL_PARAM> Params;
		Params.push_back(OSSL_PARAM_construct_octet_string(OSSL_KDF_PARAM_PASSWORD, const_cast<char*>(Password.data()), Password.size()));
		Params.push_back(OSSL_PARAM_construct_octet_string(OSSL_KDF_PARAM_SALT, const_cast<char*>(Salt.data()), Salt.size()));
		Params.push_back(OSSL_PARAM_construct_uint32(OSSL_KDF_PARAM_ITER, &Passes));
		Params.push_back(OSSL_PARAM_construct_uint32(OSSL_KDF_PARAM_THREADS, &Threads));
		Params.push_back(OSSL_PARAM_construct_uint32(OSSL_KDF_PARAM_ARGON2_LANES, &Lanes));
		Params.push_back(OSSL_PARAM_construct_uint32(OSSL_KDF_PARAM_ARGON2_MEMCOST, &MemoryKiB));
		Params.push_back(OSSL_PARAM_construct_uint32(OSSL_KDF_PARAM_ARGON2_VERSION, &Version));
		if (!Secret.empty())
		{
			Params.push_back(OSSL_PARAM_construct_octet_string(OSSL_KDF_PARAM_SECRET, const_cast<char*>(Secret.data()), Secret.size()));
		}
		if (!Extra.empty())
		{
			Params.push_back(OSSL_PARAM_construct_octet_string(OSSL_KDF_PARAM_ARGON2_AD, const_cast<char*>(Extra.data()), Extra.size()));
		}
		Params.push_back(OSSL_PARAM_construct_end());
		std::string Out(Length, '\0');
		{
			FArgon2idTurn Turn;
			if (EVP_KDF_derive(Ctx.get(), reinterpret_cast<unsigned char*>(Out.data()), Length, Params.data()) != 1)
			{
				Fail("Argon2id");
			}
		}
		if (GFault == EFault::WrongArgon2id && !Out.empty())
		{
			Out[0] = static_cast<char>(Out[0] ^ 1);
		}
		return Out;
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

	bool SelfTest(std::string& ErrorText)
	{
		try
		{ // RFC 9106 section 5.3: Argon2id with every input set, and the tag it gives
			const std::string Tag = Argon2id(std::string(32, '\x01'), std::string(16, '\x02'), 3, 32, 4, std::string(8, '\x03'), std::string(12, '\x04'), 32);
			if (Hex(Tag) == "0d640df58d78766c08c037a34a8b53c9d01ef0452d75b65eb52520e96b01e659")
			{
				return true;
			}
			ErrorText = "Argon2id does not give RFC 9106's published value, so this OpenSSL cannot be trusted with passwords";
		}
		catch (const std::exception& Error)
		{
			ErrorText = Error.what();
		}
		return false;
	}

	int Argon2idMostAtOnce()
	{
		return GArgon2idMost.exchange(GArgon2idRunning.load());
	}

	void InjectFault(EFault Fault)
	{
		GFault = Fault;
	}

	std::string Pbkdf2Sha512(std::string_view Password, std::string_view Salt, uint32_t Rounds, size_t Length)
	{
		std::string Out(Length, '\0');
		if (PKCS5_PBKDF2_HMAC(Password.data(), static_cast<int>(Password.size()), reinterpret_cast<const unsigned char*>(Salt.data()), static_cast<int>(Salt.size()),
		                      static_cast<int>(Rounds), EVP_sha512(), static_cast<int>(Length), reinterpret_cast<unsigned char*>(Out.data())) != 1)
		{
			Fail("PBKDF2");
		}
		return Out;
	}

	std::string HashPassword(std::string_view Password)
	{
		const std::string Salt = RandomBytes(SaltBytes);
		const std::string Hash = Argon2id(Password, Salt, PassesNow, MemoryNowKiB, LanesNow, {}, {}, HashBytes);
		return "$argon2id$v=19$m=" + std::to_string(MemoryNowKiB) + ",t=" + std::to_string(PassesNow) + ",p=" + std::to_string(LanesNow) + "$" + ToBase64(Salt, EBase64::Plain) + "$" + ToBase64(Hash, EBase64::Plain);
	}

	bool CheckPassword(std::string_view Password, std::string_view Kept, bool& bReplace)
	{
		bReplace = false;
		const std::vector<std::string_view> Parts = Pieces(Kept);
		std::string Salt, Want;
		if (Parts.size() == 6 && Parts[0].empty() && Parts[1] == "argon2id" && Parts[2] == "v=19")
		{ // $argon2id$v=19$m=..,t=..,p=..$salt$hash
			uint32_t Memory = 0, Passes = 0, Lanes = 0;
			struct FCost
			{
				std::string_view Name;
				uint32_t Most;
				uint32_t& Into;
			};
			std::string_view Costs = Parts[3];
			for (const FCost& Cost : {FCost{"m=", MostMemoryKiB, Memory}, FCost{"t=", MostPasses, Passes}, FCost{"p=", MostLanes, Lanes}})
			{
				if (Costs.substr(0, 2) != Cost.Name)
				{
					return false;
				}
				const size_t End = Costs.find(',');
				const std::string_view Value = Costs.substr(2, End == std::string_view::npos ? std::string_view::npos : End - 2);
				if (!Number(Value, Cost.Most, Cost.Into))
				{
					return false;
				}
				Costs = End == std::string_view::npos ? std::string_view() : Costs.substr(End + 1);
			}
			if (!Costs.empty() || Memory < 8 * Lanes || uint64_t(Passes) * Memory > MostPassesTimesMemory || !FromBase64(Parts[4], EBase64::Plain, Salt) || !FromBase64(Parts[5], EBase64::Plain, Want) || Salt.size() < 8 || Want.size() < 16 || Want.size() > 64)
			{
				return false;
			}
			const bool bMatch = SameSecret(Argon2id(Password, Salt, Passes, Memory, Lanes, {}, {}, Want.size()), Want);
			bReplace = bMatch && (Memory != MemoryNowKiB || Passes != PassesNow || Lanes != LanesNow);
			return bMatch;
		}
		if (Parts.size() == 5 && Parts[0].empty() && Parts[1] == "pbkdf2-sha512")
		{ // Odoo (passlib): $pbkdf2-sha512$rounds$salt$hash
			uint32_t Rounds = 0;
			if (!Number(Parts[2], MostRounds, Rounds) || !FromBase64(Parts[3], EBase64::Passlib, Salt) || !FromBase64(Parts[4], EBase64::Passlib, Want) || Want.size() != 64)
			{
				return false;
			}
			const bool bMatch = SameSecret(Pbkdf2Sha512(Password, Salt, Rounds, Want.size()), Want);
			bReplace = bMatch;
			return bMatch;
		}
		return false;
	}
} // namespace Strata::Core::Crypto
