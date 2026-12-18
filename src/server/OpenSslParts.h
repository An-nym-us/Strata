// What the files of src/server that call OpenSSL for keys and certificates share: owners that give OpenSSL's objects back,
// and reading and writing them as PEM texts.
#pragma once

#include <Strata/sdk/SdkText.h>

#include <openssl/bio.h>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/x509.h>

#include <memory>
#include <string>

namespace Strata::Core::OpenSsl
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

	// Stops with OpenSSL's own reason when one of its steps did not work.
	inline void Require(bool bWorked, const char* What)
	{
		if (bWorked)
		{
			return;
		}
		const char* Reason = ERR_reason_error_string(ERR_get_error());
		ERR_clear_error();
		throw FError(std::string(What) + (Reason ? std::string(": ") + Reason : std::string()));
	}

	inline std::string TextOf(BIO* Memory)
	{
		char* Text = nullptr;
		const long Size = BIO_get_mem_data(Memory, &Text);
		return std::string(Text, static_cast<size_t>(Size));
	}

	// A key file that itself wants a password is refused: nobody sits at a server to type one.
	inline int NoPassword(char*, int, int, void*) noexcept
	{
		return -1;
	}

	inline FPrivateKey ParseKey(const std::string& Text)
	{
		const FMemory Memory(BIO_new_mem_buf(Text.data(), static_cast<int>(Text.size())));
		FPrivateKey Out(PEM_read_bio_PrivateKey(Memory.get(), nullptr, NoPassword, nullptr));
		Require(Out != nullptr, "the key cannot be read (it has to be a PEM text that is not protected by a password)");
		return Out;
	}

	inline std::string PemOf(EVP_PKEY* Key)
	{
		const FMemory Memory(BIO_new(BIO_s_mem()));
		Require(Memory && PEM_write_bio_PrivateKey(Memory.get(), Key, nullptr, nullptr, 0, nullptr, nullptr) == 1, "the key cannot be written");
		return TextOf(Memory.get());
	}

	// A new key on the P-256 curve, as browsers and certificate authorities take it.
	inline FPrivateKey NewKey()
	{
		FPrivateKey Key(EVP_PKEY_Q_keygen(nullptr, nullptr, "EC", "P-256"));
		// untested: only a computer out of memory comes here
		Require(Key != nullptr, "a key cannot be made");
		return Key;
	}
} // namespace Strata::Core::OpenSsl
