// Certificates for encrypted connections. See Certificate.h.
#ifdef _WIN32
#	ifndef NOMINMAX
#		define NOMINMAX
#	endif
#	include <winsock2.h>
#	include <ws2tcpip.h>
#else
#	include <ifaddrs.h>
#	include <netdb.h>
#	include <sys/socket.h>
#	include <unistd.h>
#endif

#include "Certificate.h"

#include "Core.h"

#include <openssl/bio.h>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/ssl.h>
#include <openssl/x509v3.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <memory>

namespace Strata::Core
{
	namespace
	{
		template <auto Free>
		struct TFree
		{
			template <typename Type>
			void operator()(Type* Held) const
			{
				// untested: what is left out gives memory back, which no test sees
				Free(Held);
			}
		};
		using FX509 = std::unique_ptr<X509, TFree<X509_free>>;
		using FPrivateKey = std::unique_ptr<EVP_PKEY, TFree<EVP_PKEY_free>>;
		using FMemory = std::unique_ptr<BIO, TFree<BIO_free_all>>;
		void FreeChain(STACK_OF(X509) * Chain) noexcept
		{
			while (X509* const One = sk_X509_pop(Chain))
			{
				// untested: what is left out gives memory back, which no test sees
				X509_free(One);
			}
			// untested: what is left out gives memory back, which no test sees
			sk_X509_free(Chain);
		}
		using FChain = std::unique_ptr<STACK_OF(X509), TFree<FreeChain>>;

		// Stops with OpenSSL's own reason when one of its steps did not work.
		void Require(bool bWorked, const char* What)
		{
			if (bWorked)
			{
				return;
			}
			const char* Reason = ERR_reason_error_string(ERR_get_error());
			ERR_clear_error();
			throw FError(std::string(What) + (Reason ? std::string(": ") + Reason : std::string()));
		}

		std::string TextOf(BIO* Memory)
		{
			char* Text = nullptr;
			const long Size = BIO_get_mem_data(Memory, &Text);
			return std::string(Text, static_cast<size_t>(Size));
		}

		FX509 ParseCertificate(const std::string& Text)
		{
			const FMemory Memory(BIO_new_mem_buf(Text.data(), static_cast<int>(Text.size())));
			FX509 Out(PEM_read_bio_X509(Memory.get(), nullptr, nullptr, nullptr));
			Require(Out != nullptr, "the certificate cannot be read");
			return Out;
		}

		// A key file that itself wants a password is refused: nobody sits at a server to type one.
		int NoPassword(char*, int, int, void*) noexcept
		{
			return -1;
		}

		FPrivateKey ParseKey(const std::string& Text)
		{
			const FMemory Memory(BIO_new_mem_buf(Text.data(), static_cast<int>(Text.size())));
			FPrivateKey Out(PEM_read_bio_PrivateKey(Memory.get(), nullptr, NoPassword, nullptr));
			Require(Out != nullptr, "the key cannot be read (it has to be a PEM text that is not protected by a password)");
			return Out;
		}

		bool IsAddress(const std::string& Name)
		{
			ASN1_OCTET_STRING* const Bytes = a2i_IPADDRESS(Name.c_str());
			// untested: what is left out gives memory back, which no test sees
			ASN1_OCTET_STRING_free(Bytes);
			return Bytes != nullptr;
		}

		void AddExtension(X509* Certificate, int Kind, const std::string& Value)
		{
			X509V3_CTX Context;
			// untested: none of the extensions made here looks at it, but OpenSSL wants one
			X509V3_set_ctx(&Context, Certificate, Certificate, nullptr, nullptr, 0);
			const std::unique_ptr<X509_EXTENSION, TFree<X509_EXTENSION_free>> Extension(X509V3_EXT_conf_nid(nullptr, &Context, Kind, Value.c_str()));
			Require(Extension && X509_add_ext(Certificate, Extension.get(), -1) == 1, "the certificate cannot be made");
		}

		std::string ReadWhole(const std::filesystem::path& File)
		{
			std::ifstream In(File, std::ios::binary);
			return std::string(std::istreambuf_iterator<char>(In), {});
		}

		// Writes a file that only this user may read. On Windows that is the folder's doing (OwnCertificateFolder).
		// It is there whole or not at all: written under another name first.
		void WriteSecret(const std::filesystem::path& Final, const std::string& Text)
		{
			const std::filesystem::path File = Final.string() + ".new";
			{
				const std::ofstream Made(File, std::ios::binary | std::ios::trunc); // empty, until nobody else can open it
			}
			// untested: on Windows it says nothing
			std::filesystem::permissions(File, std::filesystem::perms::owner_read | std::filesystem::perms::owner_write);
			std::ofstream Out(File, std::ios::binary | std::ios::trunc);
			Out << Text;
			Out.close();
			if (!Out)
			{
				throw FError("cannot write " + File.string());
			}
			std::filesystem::rename(File, Final);
		}

		// Whether the key is the one the certificate was made for.
		bool BelongTogether(const FCertificate& Pair)
		{
			const bool bSame = X509_check_private_key(ParseCertificate(Pair.Certificate).get(), ParseKey(Pair.Key).get()) == 1;
			ERR_clear_error();
			return bSame;
		}

		// Whether a certificate that was kept still does: for every name, and not about to end. Throws when there is none.
		bool IsStillGood(const FCertificate& Kept, const std::vector<std::string>& Names)
		{
			if (!BelongTogether(Kept))
			{
				return false;
			}
			return CertificateDaysLeft(Kept.Certificate) >= RenewDays &&
			       std::all_of(Names.begin(), Names.end(), [&](const std::string& Name)
			{ return IsCertificateFor(Kept.Certificate, Name); });
		}
	} // namespace

	FCertificate MakeCertificate(const std::vector<std::string>& Names, int Days)
	{
		const FPrivateKey Key(EVP_PKEY_Q_keygen(nullptr, nullptr, "EC", "P-256"));
		const FX509 Certificate(X509_new());
		// untested: only a computer out of memory comes here
		Require(Key && Certificate, "the certificate cannot be made");
		X509* const Made = Certificate.get();
		// A number nobody can guess, as browsers ask: 127 random bits, so that it is never negative.
		const std::unique_ptr<BIGNUM, TFree<BN_free>> Serial(BN_new());
		// untested: only a computer out of memory comes here
		Require(Serial && BN_rand(Serial.get(), 127, BN_RAND_TOP_ONE, BN_RAND_BOTTOM_ANY) == 1 && BN_to_ASN1_INTEGER(Serial.get(), X509_get_serialNumber(Made)), "the certificate cannot be made");
		X509_set_version(Made, X509_VERSION_3);
		X509_gmtime_adj(X509_getm_notBefore(Made), -60 * 60); // the other computer's clock may be a little behind
		X509_time_adj_ex(X509_getm_notAfter(Made), Days, 0, nullptr);
		X509_set_pubkey(Made, Key.get());
		X509_NAME* const Subject = X509_get_subject_name(Made);
		// untested (left out): the name is for people who look at it
		Require(X509_NAME_add_entry_by_txt(Subject, "CN", MBSTRING_UTF8, reinterpret_cast<const unsigned char*>("Strata"), -1, -1, 0) == 1, "the certificate cannot be made");
		X509_set_issuer_name(Made, Subject);
		std::string For;
		for (const std::string& Name : Names)
		{
			if (Name.find_first_of(",:\n") != std::string::npos && !IsAddress(Name))
			{ // these would be read as the beginning of another entry
				throw FError("'" + Name + "' is not a name or an address of a computer");
			}
			For += (For.empty() ? "" : ",") + std::string(IsAddress(Name) ? "IP:" : "DNS:") + Name;
		}
		AddExtension(Made, NID_subject_alt_name, For);
		AddExtension(Made, NID_basic_constraints, "critical,CA:FALSE"); // trusting it trusts this server, and no other
		AddExtension(Made, NID_key_usage, "critical,digitalSignature");
		AddExtension(Made, NID_ext_key_usage, "serverAuth");
		Require(X509_sign(Made, Key.get(), EVP_sha256()) > 0, "the certificate cannot be signed");

		const FMemory CertificateText(BIO_new(BIO_s_mem())), KeyText(BIO_new(BIO_s_mem()));
		Require(PEM_write_bio_X509(CertificateText.get(), Made) == 1 && PEM_write_bio_PrivateKey(KeyText.get(), Key.get(), nullptr, nullptr, 0, nullptr, nullptr) == 1, "the certificate cannot be written");
		return {TextOf(CertificateText.get()), TextOf(KeyText.get())};
	}

	static bool IsMadeFor(X509* Certificate, const std::string& Name)
	{
		return X509_check_host(Certificate, Name.data(), Name.size(), 0, nullptr) == 1 || X509_check_ip_asc(Certificate, Name.c_str(), 0) == 1;
	}

	bool IsCertificateFor(const std::string& Certificate, const std::string& Name)
	{
		return IsMadeFor(ParseCertificate(Certificate).get(), Name);
	}

	std::vector<std::string> NamesOfCertificate(const std::string& Certificate)
	{
		const std::unique_ptr<GENERAL_NAMES, TFree<GENERAL_NAMES_free>> Names(static_cast<GENERAL_NAMES*>(X509_get_ext_d2i(ParseCertificate(Certificate).get(), NID_subject_alt_name, nullptr, nullptr)));
		std::vector<std::string> Out;
		for (int Index = 0; Index < sk_GENERAL_NAME_num(Names.get()); ++Index)
		{
			const FMemory Memory(BIO_new(BIO_s_mem()));
			GENERAL_NAME_print(Memory.get(), sk_GENERAL_NAME_value(Names.get(), Index)); // "DNS:localhost", "IP Address:127.0.0.1"
			const std::string Text = TextOf(Memory.get());
			for (const std::string_view Kind : {"DNS:", "IP Address:"})
			{
				if (Text.rfind(Kind, 0) == 0)
				{
					Out.push_back(Text.substr(Kind.size()));
				}
			}
		}
		return Out;
	}

	int CertificateDaysLeft(const std::string& Certificate)
	{
		int Days = 0, Seconds = 0;
		Require(ASN1_TIME_diff(&Days, &Seconds, nullptr, X509_get0_notAfter(ParseCertificate(Certificate).get())) == 1, "the certificate cannot be read");
		return Seconds < 0 ? Days - 1 : Days;
	}

	bool IsOwnCertificate(const std::string& Certificate)
	{
		return X509_self_signed(ParseCertificate(Certificate).get(), 1) == 1;
	}

	std::string CertificateFingerprint(const std::string& Certificate)
	{
		unsigned char Digest[EVP_MAX_MD_SIZE];
		unsigned int Size = 0;
		Require(X509_digest(ParseCertificate(Certificate).get(), EVP_sha256(), Digest, &Size) == 1, "the certificate cannot be read");
		const std::unique_ptr<char, decltype([](char* Text)
		{ OPENSSL_free(Text); })> // untested: what is left out gives memory back, which no test sees
			Text(OPENSSL_buf2hexstr(Digest, static_cast<long>(Size)));
		return Text ? Text.get() : "";
	}

	FCertificate ReadCertificate(const std::string& CertificateFile, const std::string& KeyFile)
	{
		const FCertificate Out{ReadWhole(PathFrom(CertificateFile)), ReadWhole(PathFrom(KeyFile))};
		for (const auto& [Text, File] : {std::pair(&Out.Certificate, &CertificateFile), std::pair(&Out.Key, &KeyFile)})
		{
			if (Text->empty())
			{
				throw FError("there is nothing to read in " + *File);
			}
		}
		if (!BelongTogether(Out))
		{
			throw FError("the key in " + KeyFile + " is not the one the certificate in " + CertificateFile + " was made for");
		}
		return Out;
	}

	FCertificate OwnCertificate(const std::string& Folder, const std::vector<std::string>& Names)
	{
		if (Folder.empty())
		{
			throw FError("there is no folder to keep Strata's own certificate in: this user has no data folder (LOCALAPPDATA on Windows, HOME on Linux). Set it, or name a certificate with --certificate and --key");
		}
		const std::filesystem::path In = PathFrom(Folder), CertificateFile = In / "strata.crt", KeyFile = In / "strata.key";
		FCertificate Kept{ReadWhole(CertificateFile), ReadWhole(KeyFile)};
		std::vector<std::string> All = Names;
		try
		{
			if (IsStillGood(Kept, Names))
			{
				return Kept;
			}
			const std::vector<std::string> Known = NamesOfCertificate(MakeCertificate(Names).Certificate); // as a certificate writes them
			for (const std::string& Name : NamesOfCertificate(Kept.Certificate))
			{
				if (All.size() < MostCertificateNames && std::find(Known.begin(), Known.end(), Name) == Known.end())
				{
					All.push_back(Name);
				}
			}
		}
		catch (const FError&)
		{ // what is kept there is no certificate: a new one takes its place
		}
		const FCertificate Made = MakeCertificate(All);
		std::filesystem::create_directories(In);
		// untested: on Windows it says nothing
		std::filesystem::permissions(In, std::filesystem::perms::owner_all);
		WriteSecret(KeyFile, Made.Key);
		WriteSecret(CertificateFile, Made.Certificate);
		return Made;
	}

	std::string OwnCertificateFolder()
	{
#ifdef _WIN32
		const std::string Home = EnvironmentValue("LOCALAPPDATA");
		return Home.empty() ? std::string() : Home + "\\Strata";
#else
		const std::string Home = EnvironmentValue("HOME");
		return Home.empty() ? std::string() : Home + "/.local/share/strata";
#endif
	}

	namespace
	{
		std::string AddressText(const sockaddr* Address, size_t Size)
		{
			char Text[NI_MAXHOST];
			return getnameinfo(Address, static_cast<socklen_t>(Size), Text, sizeof Text, nullptr, 0, NI_NUMERICHOST) == 0 ? Text : "";
		}

		// The computer's name, and then the addresses of its network cards.
		std::vector<std::string> NameAndAddresses()
		{
			char Called[256] = "";
			std::vector<std::string> Out;
#ifdef _WIN32
			WSADATA Unused;
			// untested (never so): only a Windows without a network at all refuses
			if (WSAStartup(MAKEWORD(2, 2), &Unused) != 0)
			{
				return Out;
			}
			gethostname(Called, sizeof Called - 1);
			Out.emplace_back(Called);
			addrinfo* All = nullptr;
			// untested (always so; never so): a computer that cannot find its own name has no network, and so no address
			if (getaddrinfo(Called, nullptr, nullptr, &All) == 0)
			{
				for (const addrinfo* One = All; One; One = One->ai_next)
				{
					// untested: which addresses there are is the computer's, and may be none
					Out.push_back(One->ai_family == AF_INET ? AddressText(One->ai_addr, One->ai_addrlen) : "");
				}
				// untested: what is left out gives memory back, which no test sees
				freeaddrinfo(All);
			}
			// untested: what is left out gives memory back, which no test sees
			WSACleanup();
#else
			gethostname(Called, sizeof Called - 1);
			Out.emplace_back(Called);
			ifaddrs* All = nullptr;
			if (getifaddrs(&All) == 0)
			{
				for (const ifaddrs* One = All; One; One = One->ifa_next)
				{
					Out.push_back(One->ifa_addr && One->ifa_addr->sa_family == AF_INET ? AddressText(One->ifa_addr, sizeof(sockaddr_in)) : "");
				}
				freeifaddrs(All);
			}
#endif
			return Out;
		}
	} // namespace

	std::vector<std::string> NamesOfThisComputer()
	{
		std::vector<std::string> Out{"localhost", "127.0.0.1", "::1"};
		for (const std::string& Found : NameAndAddresses())
		{
			const std::string Name = Lower(Found);
			// untested (without "std::find(Out.begin(), Out.end(), Name) == Out.end()"): a name said twice is the same name
			if (!Name.empty() && std::find(Out.begin(), Out.end(), Name) == Out.end())
			{
				Out.push_back(Name);
			}
		}
		return Out;
	}

	// A certificate as OpenSSL holds it: read once, shown many times.
	struct FServedCertificate::FLoaded
	{
		std::string Text;
		FX509 Own;
		FChain SignedBy; // the ones it was signed by, as they follow it in the text: a browser wants to see them too
		FPrivateKey Key;
	};

	void FServedCertificate::Take(const FCertificate& Pair)
	{
		auto Loaded = std::make_shared<FLoaded>();
		Loaded->Text = Pair.Certificate;
		const FMemory Memory(BIO_new_mem_buf(Pair.Certificate.data(), static_cast<int>(Pair.Certificate.size())));
		Loaded->Own.reset(PEM_read_bio_X509(Memory.get(), nullptr, nullptr, nullptr));
		Loaded->Key = ParseKey(Pair.Key);
		Loaded->SignedBy.reset(sk_X509_new_null());
		Require(Loaded->Own && Loaded->SignedBy && X509_check_private_key(Loaded->Own.get(), Loaded->Key.get()) == 1, "the key is not the one the certificate was made for");
		while (X509* const Next = PEM_read_bio_X509(Memory.get(), nullptr, nullptr, nullptr))
		{
			Require(sk_X509_push(Loaded->SignedBy.get(), Next) > 0, "the certificate cannot be read");
		}
		ERR_clear_error(); // the end of the text
		const std::lock_guard Lock(Mutex);
		Held = std::move(Loaded);
	}

	std::shared_ptr<const FServedCertificate::FLoaded> FServedCertificate::Now() const
	{
		const std::lock_guard Lock(Mutex);
		return Held;
	}

	std::string FServedCertificate::Certificate() const
	{
		return Now()->Text;
	}

	bool FServedCertificate::IsFor(const std::string& Name) const
	{
		return IsMadeFor(Now()->Own.get(), Name);
	}

	int FServedCertificate::Show(void* Ssl, void* Self)
	{
		const std::shared_ptr<const FLoaded> Loaded = static_cast<const FServedCertificate*>(Self)->Now();
		return SSL_use_cert_and_key(static_cast<SSL*>(Ssl), Loaded->Own.get(), Loaded->Key.get(), Loaded->SignedBy.get(), 1);
	}

	void FServedCertificate::ServeWith(void* SslContext)
	{
		SSL_CTX_set_cert_cb(static_cast<SSL_CTX*>(SslContext), [](SSL* Ssl, void* Self) noexcept
		{ return Show(Ssl, Self); }, this);
	}
} // namespace Strata::Core
