// The certificate encrypted connections (HTTPS) are made with: Strata's own, made when it is needed, or one
// that was bought or given out. All of the work is OpenSSL's; this file only says what is in a certificate and where it is kept.
#pragma once

#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace Strata::Core
{
	// A certificate and its private key, as PEM texts.
	struct FCertificate
	{
		std::string Certificate; // with those it was signed by, if there are any
		std::string Key;         // secret: never printed, and kept where only this user can read it
	};

	// How long a certificate Strata makes is good for, and how long before the end a new one is made.
	inline constexpr int CertificateDays = 397, RenewDays = 30;
	// How many names one of Strata's own is for at the most: those of networks the computer was on stay in it.
	inline constexpr size_t MostCertificateNames = 64;

	// A certificate signed by itself for the names and addresses given ("erp.example.com", "192.168.1.20").
	FCertificate MakeCertificate(const std::vector<std::string>& Names, int Days = CertificateDays);
	// Whether a certificate was made for a name or an address, read as a browser reads it.
	bool IsCertificateFor(const std::string& Certificate, const std::string& Name);
	// The names and addresses it was made for, the first one first.
	std::vector<std::string> NamesOfCertificate(const std::string& Certificate);
	// How many whole days it is still good for; below 0 when it has ended.
	int CertificateDaysLeft(const std::string& Certificate);
	// Whether it is signed by itself, as Strata's own is: a browser asks before it trusts one.
	bool IsOwnCertificate(const std::string& Certificate);
	// Its SHA-256 fingerprint as browsers show it ("AB:CD:..."), to compare before trusting it.
	std::string CertificateFingerprint(const std::string& Certificate);

	// Reads a certificate and its key from two files; throws an FError that says what is wrong with them.
	FCertificate ReadCertificate(const std::string& CertificateFile, const std::string& KeyFile);
	// Strata's own certificate from a folder: the one that is kept there, or a new one where there is none, it is
	// not for all of the names, or it ends soon. A new one is for the names of the one before it as well, so that a
	// computer that moves between networks does not need another at every move: people have to trust each anew.
	FCertificate OwnCertificate(const std::string& Folder, const std::vector<std::string>& Names);
	// Where it is kept when nobody names a folder: in the user's own data, which other users cannot read.
	std::string OwnCertificateFolder();

	// What this computer is called and the addresses it has, with "localhost" and its own address. Not its long (IPv6)
	// addresses: systems change those every day, and each change would mean a certificate people have to trust again.
	std::vector<std::string> NamesOfThisComputer();

	// The certificate a server that is running shows to whoever connects. It can be changed at any time: connections
	// that begin after that get the new one.
	class FServedCertificate
	{
	public:
		// Throws an FError, and goes on with the one before, when the two cannot be used together.
		void Take(const FCertificate& Pair);
		std::string Certificate() const;
		bool IsFor(const std::string& Name) const;
		// Has an SSL_CTX show it. This object has to live as long as the context.
		void ServeWith(void* SslContext);

	private:
		struct FLoaded;
		std::shared_ptr<const FLoaded> Now() const;
		static int Show(void* Ssl, void* Self);
		mutable std::mutex Mutex;
		std::shared_ptr<const FLoaded> Held;
	};
} // namespace Strata::Core
