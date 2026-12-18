// The keys, signatures and certificate requests of ACME. See Acme.h.
#include "server/Acme.h"
#include "basics/Crypto.h"
#include "server/OpenSslParts.h"

#include <openssl/core_names.h>
#include <openssl/x509v3.h>

#include <algorithm>
#include <cctype>

namespace Strata::Server::Acme
{
	using namespace Core::OpenSsl;

	namespace
	{
		using FNumber = std::unique_ptr<BIGNUM, TFree<BN_free>>;
		using FSignature = std::unique_ptr<ECDSA_SIG, TFree<ECDSA_SIG_free>>;
		using FRequest = std::unique_ptr<X509_REQ, TFree<X509_REQ_free>>;
		// OpenSSL's list of extensions, by a name that reads as a type (tools/breaks.mjs takes a macro for a call).
		using FExtensionList = STACK_OF(X509_EXTENSION);
		void FreeExtensions(FExtensionList* Held) noexcept
		{
			while (X509_EXTENSION* const One = sk_X509_EXTENSION_pop(Held))
			{
				// untested: what is left out gives memory back, which no test sees
				X509_EXTENSION_free(One);
			}
			// untested: what is left out gives memory back, which no test sees
			sk_X509_EXTENSION_free(Held);
		}
		using FExtensions = std::unique_ptr<FExtensionList, TFree<FreeExtensions>>;
		using FDigest = std::unique_ptr<EVP_MD_CTX, TFree<EVP_MD_CTX_free>>;

		constexpr int PartBytes = 32; // of a P-256 number

		// A number as the fixed 32 bytes JSON Web Keys and Signatures want, in base64url.
		std::string FixedBytes(const BIGNUM* Number)
		{
			std::string Out(PartBytes, '\0');
			Require(BN_bn2binpad(Number, reinterpret_cast<unsigned char*>(Out.data()), PartBytes) == PartBytes, "a number of the key is too long");
			return Out;
		}

		std::string PointPart(EVP_PKEY* Key, const char* Which)
		{
			BIGNUM* Found = nullptr;
			Require(EVP_PKEY_get_bn_param(Key, Which, &Found) == 1, "the key is not one of the P-256 curve");
			const FNumber Held(Found);
			return Core::Crypto::ToBase64(FixedBytes(Held.get()), Core::Crypto::EBase64::Url);
		}

		// Only P-256 keys are made and taken: the one curve ES256 is for.
		FPrivateKey ParseCurveKey(const std::string& Text)
		{
			FPrivateKey Key = ParseKey(Text);
			char Curve[32] = {};
			// an RSA key has no group, and a DH key's is not a curve
			if (EVP_PKEY_get_utf8_string_param(Key.get(), OSSL_PKEY_PARAM_GROUP_NAME, Curve, sizeof(Curve), nullptr) != 1 || std::string(Curve) != "prime256v1")
			{
				throw FError("the key is not one of the P-256 curve");
			}
			return Key;
		}

		FExtensions NamesExtension(const std::vector<std::string>& Names)
		{
			std::string For;
			for (const std::string& Name : Names)
			{
				if (Name.empty() || !std::all_of(Name.begin(), Name.end(), [](unsigned char Letter)
				{ return std::isalnum(Letter) || Letter == '-' || Letter == '.' || Letter == '*'; }))
				{
					throw FError("'" + Name + "' is not a name a certificate is asked for");
				}
				For += (For.empty() ? "DNS:" : ",DNS:") + Name;
			}
			FExtensions Out(sk_X509_EXTENSION_new_null());
			X509_EXTENSION* const Made = X509V3_EXT_conf_nid(nullptr, nullptr, NID_subject_alt_name, For.c_str());
			Require(Out && Made && sk_X509_EXTENSION_push(Out.get(), Made) > 0, "the names cannot be put in the request");
			return Out;
		}
	} // namespace

	std::string NewAcmeKey()
	{
		const FPrivateKey Key = NewKey();
		return PemOf(Key.get());
	}

	std::string PublicKeyJson(const std::string& Key)
	{
		const FPrivateKey Parsed = ParseCurveKey(Key);
		return R"({"crv":"P-256","kty":"EC","x":")" + PointPart(Parsed.get(), OSSL_PKEY_PARAM_EC_PUB_X) + R"(","y":")" + PointPart(Parsed.get(), OSSL_PKEY_PARAM_EC_PUB_Y) + R"("})";
	}

	std::string KeyThumbprint(const std::string& Key)
	{
		return Core::Crypto::ToBase64(Core::Crypto::Sha256(PublicKeyJson(Key)), Core::Crypto::EBase64::Url);
	}

	std::string SignForAcme(const std::string& Key, const std::string& Text)
	{
		const FPrivateKey Parsed = ParseCurveKey(Key);
		const FDigest Context(EVP_MD_CTX_new());
		size_t Size = 0;
		Require(Context && EVP_DigestSignInit(Context.get(), nullptr, EVP_sha256(), nullptr, Parsed.get()) == 1 &&
		            EVP_DigestSign(Context.get(), nullptr, &Size, reinterpret_cast<const unsigned char*>(Text.data()), Text.size()) == 1,
		        "the request cannot be signed");
		std::string Der(Size, '\0');
		Require(EVP_DigestSign(Context.get(), reinterpret_cast<unsigned char*>(Der.data()), &Size, reinterpret_cast<const unsigned char*>(Text.data()), Text.size()) == 1, "the request cannot be signed");
		const unsigned char* Reading = reinterpret_cast<const unsigned char*>(Der.data());
		const FSignature Signature(d2i_ECDSA_SIG(nullptr, &Reading, static_cast<long>(Size)));
		// untested (always so): OpenSSL's own signature, just made, is always one it reads
		Require(Signature != nullptr, "the signature cannot be read");
		return FixedBytes(ECDSA_SIG_get0_r(Signature.get())) + FixedBytes(ECDSA_SIG_get0_s(Signature.get()));
	}

	std::string CertificateRequest(const std::vector<std::string>& Names, const std::string& Key)
	{
		if (Names.empty())
		{
			throw FError("a certificate is asked for at least one name");
		}
		const FPrivateKey Parsed = ParseCurveKey(Key);
		const FRequest Request(X509_REQ_new());
		const FExtensions Extensions = NamesExtension(Names);
		Require(Request && X509_REQ_set_version(Request.get(), X509_REQ_VERSION_1) == 1 && X509_REQ_set_pubkey(Request.get(), Parsed.get()) == 1 &&
		            X509_REQ_add_extensions(Request.get(), Extensions.get()) == 1 && X509_REQ_sign(Request.get(), Parsed.get(), EVP_sha256()) > 0,
		        "the request for a certificate cannot be made");
		const int Size = i2d_X509_REQ(Request.get(), nullptr);
		std::string Out(static_cast<size_t>(std::max(Size, 0)), '\0');
		unsigned char* Writing = reinterpret_cast<unsigned char*>(Out.data());
		Require(Size > 0 && i2d_X509_REQ(Request.get(), &Writing) == Size, "the request for a certificate cannot be written");
		return Out;
	}

	std::string OriginOf(const std::string& Address)
	{
		const std::string Start = "https://";
		std::string Scheme = Address.substr(0, Start.size());
		std::transform(Scheme.begin(), Scheme.end(), Scheme.begin(), [](unsigned char Letter)
		{ return static_cast<char>(std::tolower(Letter)); });
		if (Scheme != Start)
		{
			return "";
		}
		const size_t End = Address.find_first_of("/?#", Start.size());
		std::string Origin = Address.substr(0, End);
		if (Origin.size() == Start.size() || Origin.find_first_of("@\\ ") != std::string::npos)
		{ // no name, or one with somebody's login in front of it
			return "";
		}
		std::transform(Origin.begin(), Origin.end(), Origin.begin(), [](unsigned char Letter)
		{ return static_cast<char>(std::tolower(Letter)); });
		return Origin;
	}
} // namespace Strata::Server::Acme
