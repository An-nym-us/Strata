// Passwords, tokens and base64 held to values worked out elsewhere.
#include "Harness.h"

// Passwords and tokens: OpenSSL's algorithms held to values worked out elsewhere
// (RFC 9106's own test vector; Python's hashlib for Odoo's format).
static void CryptoTests()
{
	using namespace Strata::Core;
	Run("passwords: Argon2id gives RFC 9106's published value", []
	{
		std::string Err;
		CHECK(Crypto::SelfTest(Err) && Err.empty());
		CHECK_EQ(Crypto::Sha256Hex("strata"), std::string("82ba7e1f6f4171d3648bb4f785ca31992efe32df6e024acb5bccd297feb2f263"));
	});
	Run("startup: the server refuses to start when Argon2id fails its self-test (X5)", []
	{
		const std::pair<Crypto::EFault, const char*> Faults[] = {{Crypto::EFault::NoArgon2id, "this OpenSSL has no Argon2id"},
		                                                         {Crypto::EFault::WrongArgon2id, "does not give RFC 9106's published value"}};
		for (const auto& [Fault, Why] : Faults)
		{
			Crypto::InjectFault(Fault);
			std::string Err;
			Server::FServer Server;
			const bool bStarted = Server.Start("127.0.0.1", 0, Err);
			Crypto::InjectFault(Crypto::EFault::None); // before any CHECK, so a failure here cannot reach later tests
			CHECK(!bStarted && Server.Port() == 0);
			CHECK(Has(Err, "the server does not start: ") && Has(Err, Why));
		}
		std::string Err;
		Server::FServer Server;
		CHECK(Server.Start("127.0.0.1", 0, Err) && Server.Port() > 0);
		Server.Stop();
	});
	Run("passwords: at most four Argon2id runs go at once, the others wait (ROADMAP problem 1)", []
	{
		Crypto::Argon2idMostAtOnce(); // the count starts again
		std::atomic<int> Failed{0};
		std::vector<std::thread> Logins;
		for (int Index = 0; Index < 12; ++Index)
		{
			Logins.emplace_back([&Failed]
			{
				try
				{
					Crypto::HashPassword("correct horse");
				}
				catch (const std::exception&)
				{
					++Failed;
				}
			});
		}
		for (std::thread& Login : Logins)
		{
			Login.join();
		}
		CHECK_EQ(Failed.load(), 0);
		CHECK_EQ(Crypto::Argon2idMostAtOnce(), Crypto::Argon2idAtOnce); // never more, and the four turns are used
	});
	Run("passwords: a kept text asking for more than 64 MiB is refused, so four turns hold 256 MiB at most", []
	{
		// Right texts for the password, at the limit and 8 KiB past it: only the size refuses one.
		const std::string Salt = Crypto::RandomBytes(16);
		const auto Kept = [&Salt](uint32_t MemoryKiB)
		{
			const std::string Hash = Crypto::Argon2id("correct horse", Salt, 1, MemoryKiB, 1, {}, {}, 32);
			return "$argon2id$v=19$m=" + std::to_string(MemoryKiB) + ",t=1,p=1$" + Crypto::ToBase64(Salt, Crypto::EBase64::Plain) + "$" + Crypto::ToBase64(Hash, Crypto::EBase64::Plain);
		};
		bool bReplace = false;
		CHECK(Crypto::CheckPassword("correct horse", Kept(64 * 1024), bReplace) && bReplace);
		CHECK(!Crypto::CheckPassword("correct horse", Kept(64 * 1024 + 8), bReplace));
	});
	Run("passwords: a kept password checks, a wrong one does not, and no two are kept alike", []
	{
		const std::string Kept = Crypto::HashPassword("correct horse");
		CHECK(Kept.rfind("$argon2id$v=19$m=65536,t=2,p=1$", 0) == 0);
		bool bReplace = true;
		CHECK(Crypto::CheckPassword("correct horse", Kept, bReplace));
		CHECK(!bReplace);
		CHECK(!Crypto::CheckPassword("correct horsE", Kept, bReplace));
		CHECK(!Crypto::CheckPassword("", Kept, bReplace));
		CHECK(Kept != Crypto::HashPassword("correct horse")); // a new salt each time
		CHECK(Crypto::NewToken() != Crypto::NewToken());
		CHECK_EQ(Crypto::NewToken().size(), size_t(43));
	});
	Run("passwords: Odoo's kept passwords are accepted, and marked to be made again", []
	{
		const std::string Odoo = "$pbkdf2-sha512$25000$MDEyMzQ1Njc4OWFiY2RlZg$NAtVcXr7DbXedVbBm.JvbbmENXwAmeETSMIk.8rC9F5GBbGumPcNIpwLppBM7vaXnbPUqZhH3UgUjzNRgCPZMg";
		bool bReplace = false;
		CHECK(Crypto::CheckPassword("correct horse", Odoo, bReplace));
		CHECK(bReplace);
		CHECK(!Crypto::CheckPassword("correct horse!", Odoo, bReplace));
	});
	Run("base64: each kind reads back what it wrote, and refuses the other kinds' letters", []
	{
		const std::string Bytes("\xfb\xff\x00\x01\xfe", 5);
		std::string Back;
		for (Crypto::EBase64 Kind : {Crypto::EBase64::Standard, Crypto::EBase64::Plain, Crypto::EBase64::Url, Crypto::EBase64::Passlib})
		{
			CHECK(Crypto::FromBase64(Crypto::ToBase64(Bytes, Kind), Kind, Back) && Back == Bytes);
		}
		CHECK_EQ(Crypto::ToBase64(Bytes, Crypto::EBase64::Standard), std::string("+/8AAf4="));
		CHECK_EQ(Crypto::ToBase64(Bytes, Crypto::EBase64::Url), std::string("-_8AAf4"));
		CHECK_EQ(Crypto::ToBase64(Bytes, Crypto::EBase64::Passlib), std::string("./8AAf4"));
		CHECK(!Crypto::FromBase64("./8AAf4", Crypto::EBase64::Standard, Back));
		CHECK(!Crypto::FromBase64("+/8AAf4", Crypto::EBase64::Passlib, Back));
		CHECK(!Crypto::FromBase64("+/8AAf4=", Crypto::EBase64::Passlib, Back));
		CHECK(!Crypto::FromBase64("AA=A", Crypto::EBase64::Standard, Back));
		// Read through OpenSSL, which would let some other characters pass as line ends: none does here.
		for (const char* Not : {"AAAA-", "AAAA=-", "AAA A", " AAAA", "AAAA\t", "AAAAA", "A", "AAAA===", "AA\x1a"
		                                                                                                "AA",
		                        "AAAA\n", "AA_A"})
		{
			CHECK(!Crypto::FromBase64(Not, Crypto::EBase64::Passlib, Back));
		}
		for (const char* Not : {"AAA A", " AAAA", "AAAA\t", "AAAAA", "A", "AAAA===", "AA.A", "AA\x1a"
		                                                                                     "AA",
		                        "A=AA"})
		{
			CHECK(!Crypto::FromBase64(Not, Crypto::EBase64::Standard, Back));
		}
		CHECK(Crypto::FromBase64("aGVs\r\nbG8=\n", Crypto::EBase64::Standard, Back) && Back == "hello"); // lines, as files have them
		CHECK(Crypto::FromBase64("aGVsbG8", Crypto::EBase64::Plain, Back) && Back == "hello");
		CHECK(Crypto::FromBase64("-_8=", Crypto::EBase64::Url, Back) && Back == "\xfb\xff");
		CHECK(Crypto::FromBase64("", Crypto::EBase64::Standard, Back) && Back.empty());
	});
	Run("passwords: a kept text that is broken or asks for huge costs is refused, never run", []
	{
		bool bReplace = false;
		for (const char* Bad : {"", "plain", "$argon2id$v=19$m=4294967295,t=2,p=1$MDEyMzQ1Njc4OWFiY2RlZg$MDEyMzQ1Njc4OWFiY2RlZjAxMjM0NTY3ODlhYmNkZWY",
		                        "$argon2id$v=19$m=65536,t=99999,p=1$MDEyMzQ1Njc4OWFiY2RlZg$MDEyMzQ1Njc4OWFiY2RlZjAxMjM0NTY3ODlhYmNkZWY",
		                        "$argon2id$v=19$m=65536,t=2,p=1$***$MDEyMzQ1Njc4OWFiY2RlZjAxMjM0NTY3ODlhYmNkZWY", "$argon2id$v=16$m=65536,t=2,p=1$MDEy$MDEy",
		                        "$pbkdf2-sha512$999999999999$MDEy$MDEy", "$pbkdf2-sha512$0$MDEyMzQ1Njc4OWFiY2RlZg$NAtV", "$argon2i$v=19$m=65536,t=2,p=1$MDEyMzQ1Njc4OWFiY2RlZg$MDEy",
		                        "$argon2id$v=19$m=65536,t=2,p=1,x=4$MDEyMzQ1Njc4OWFiY2RlZg$MDEyMzQ1Njc4OWFiY2RlZjAxMjM0NTY3ODlhYmNkZWY"})
		{
			CHECK(!Crypto::CheckPassword("anything", Bad, bReplace));
		}
	});
}

static const FArea GArea("passwords", {}, []
{
	CryptoTests();
});
