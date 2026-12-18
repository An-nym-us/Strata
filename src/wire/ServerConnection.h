// A connection to another server, for mail and for Redis: encrypted, and only with the server it says it is.
// The encryption and the checking of certificates are OpenSSL's. Built into the host and into the mail app, which knows it
// under its own names (apps/mail/wire/Connection.h).
#pragma once

#include <chrono>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace Strata::Network
{

	// Text in another character set as UTF-8. An unknown set is read as Windows' western one. What a server says is written
	// down for people this way, whatever bytes it sent.
	std::string ToUtf8(std::string_view Bytes, const std::string& CharacterSet);

	// What became of an attempt that did not work.
	enum class ETrouble
	{
		Later,   // the server is away or busy: try again after a while
		ForGood, // it was refused: the same again would be refused again
		Unsure,  // it was handed over, and the connection broke before the server said so: it may have arrived
		Login    // the name or the password is wrong, or the permission was withdrawn
	};

	struct FWireError : std::runtime_error
	{
		ETrouble Trouble;
		// `What` may hold what a server said. It is kept as text, whatever bytes those were: it is written down for people.
		FWireError(ETrouble InTrouble, const std::string& What);
	};

	enum class ESafety
	{
		None,     // nothing is encrypted: no password is sent this way, but to this computer itself
		StartTls, // the connection begins open and is encrypted before anything is said on it
		Tls       // encrypted from the first byte
	};

	struct FServerAddress
	{
		std::string Host;
		int Port = 0;
		ESafety Safety = ESafety::Tls;
		std::string Certificate = {}; // of a server that signs its own, as PEM: trusted for this connection
		std::chrono::milliseconds Patience = std::chrono::seconds(30);
	};

	class FConnection
	{
	public:
		// Connects, and encrypts at once where the address says Tls. Throws an FWireError, as all of the rest does.
		explicit FConnection(const FServerAddress& InAddress);
		~FConnection();
		FConnection(const FConnection&) = delete;
		FConnection& operator=(const FConnection&) = delete;

		// Encrypts a connection that began open (StartTls). What came before it, unencrypted, is refused and not read on.
		void Encrypt();
		bool IsEncrypted() const;
		// Whether a password may be sent: nobody on the way can read it.
		bool IsPrivate() const;

		void Write(std::string_view Text);
		// One line without its end. A server that sends one longer than `Most` is not listened to.
		std::string ReadLine(size_t Most = 65536);
		std::string ReadBytes(size_t Count);
		// Waits until the server says something, this long at the most.
		bool Wait(std::chrono::milliseconds Most);
		// From now on the server has until this moment to send what is read: after it, it is not waited for any more.
		void ReadUntil(std::chrono::steady_clock::time_point Moment);

	private:
		struct FSocket;
		std::unique_ptr<FSocket> Socket;
		FServerAddress Address;
		std::string Came; // read from the connection and not asked for yet
		// As much as is encrypted in one piece at the most: none of it stays behind in OpenSSL, where Wait would not see it.
		// Kept here, not on the stack of each read.
		static constexpr size_t PieceSize = 16384;
		std::vector<char> Piece = std::vector<char>(PieceSize);
		std::chrono::steady_clock::time_point Deadline = (std::chrono::steady_clock::time_point::max)();
		void ReadMore();
	};

} // namespace Strata::Network
