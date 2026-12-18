// Passwords: made into the text that is kept, and checked against it. See Crypto.h.
#include "basics/CryptoParts.h"

#include <Strata/Sdk.h>

#include <openssl/core_names.h>
#include <openssl/evp.h>
#include <openssl/kdf.h>
#include <openssl/params.h>

#include <atomic>
#include <memory>
#include <semaphore>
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
		std::atomic<uint64_t> GArgon2idRuns{0};
		std::atomic<EFault> GFault{EFault::None};

		// One of the Argon2idAtOnce turns, held while it lives: an Argon2id run waits here
		// for a free turn before it takes its memory.
		struct FArgon2idTurn
		{
			FArgon2idTurn()
			{
				GArgon2idTurns.acquire();
				++GArgon2idRuns;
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

	uint64_t Argon2idRuns()
	{
		return GArgon2idRuns.exchange(0);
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

	namespace
	{
		// The pieces of $argon2id$v=19$m=..,t=..,p=..$salt$hash.
		bool CheckArgon2id(std::string_view Password, const std::vector<std::string_view>& Parts, bool& bReplace)
		{
			std::string Salt, Want;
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

		// The pieces of Odoo's (passlib) $pbkdf2-sha512$rounds$salt$hash.
		bool CheckPbkdf2(std::string_view Password, const std::vector<std::string_view>& Parts, bool& bReplace)
		{
			std::string Salt, Want;
			uint32_t Rounds = 0;
			if (!Number(Parts[2], MostRounds, Rounds) || !FromBase64(Parts[3], EBase64::Passlib, Salt) || !FromBase64(Parts[4], EBase64::Passlib, Want) || Want.size() != 64)
			{
				return false;
			}
			const bool bMatch = SameSecret(Pbkdf2Sha512(Password, Salt, Rounds, Want.size()), Want);
			bReplace = bMatch;
			return bMatch;
		}
	} // namespace

	bool CheckPassword(std::string_view Password, std::string_view Kept, bool& bReplace)
	{
		bReplace = false;
		const std::vector<std::string_view> Parts = Pieces(Kept);
		if (Parts.size() == 6 && Parts[0].empty() && Parts[1] == "argon2id" && Parts[2] == "v=19")
		{
			return CheckArgon2id(Password, Parts, bReplace);
		}
		if (Parts.size() == 5 && Parts[0].empty() && Parts[1] == "pbkdf2-sha512")
		{
			return CheckPbkdf2(Password, Parts, bReplace);
		}
		return false;
	}
} // namespace Strata::Core::Crypto
