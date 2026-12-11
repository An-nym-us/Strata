// Strata: passwords, tokens and hashes, through OpenSSL (3.2 or newer). Nothing here
// is written by hand: every algorithm is OpenSSL's; this file only chooses them,
// sets their costs and writes their results in the formats other programs read.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace Strata::Core::Crypto
{
	// The ways bytes are written as base64 text. Standard: with '=' padding, as Odoo sends
	// file contents in JSON; reading it also takes the URL-safe letters and line breaks.
	// Plain: the standard letters without padding (the PHC format of kept passwords).
	// Url: '-' and '_' without padding (tokens). Passlib: '.' and '/' without padding.
	enum class EBase64
	{
		Standard,
		Plain,
		Url,
		Passlib
	};
	std::string ToBase64(std::string_view Bytes, EBase64 Kind);
	// False when the text is not base64 of that kind.
	bool FromBase64(std::string_view Text, EBase64 Kind, std::string& Out);

	// Bytes from the operating system's random source, through OpenSSL. Throws when
	// none can be had: a weak token is never handed out instead.
	std::string RandomBytes(size_t Count);

	// A token to give out (a session, an API key): 32 random bytes, written with
	// the URL-safe base64 alphabet so it fits in a cookie or a header as it is.
	std::string NewToken();

	// SHA-256 of a text, as 64 lowercase hex digits. Tokens are stored this way only:
	// the database never holds a token that could be used as it is.
	std::string Sha256Hex(std::string_view Text);

	// Two texts compared in a time that does not depend on where they first differ.
	bool SameSecret(std::string_view Left, std::string_view Right);

	// A password made into the text kept in res_users.password. Argon2id, in the
	// PHC format other programs read: $argon2id$v=19$m=65536,t=2,p=1$<salt>$<hash>
	std::string HashPassword(std::string_view Password);

	// Whether a password matches a kept text. Reads the Argon2id format above and
	// Odoo's ($pbkdf2-sha512$<rounds>$<salt>$<hash>, passlib's alphabet), so the
	// users of an imported Odoo database can log in. bReplace is set when the kept
	// text should be made again with HashPassword (it is Odoo's, or older costs).
	bool CheckPassword(std::string_view Password, std::string_view Kept, bool& bReplace);

	// Holds this OpenSSL's Argon2id to RFC 9106's published test value. False, with the
	// reason in Err, when there is no Argon2id or it gives another value: the server then
	// refuses to start rather than keep passwords it could not check again.
	bool SelfTest(std::string& Err);

	// At most this many Argon2id runs go at once in the process; the others wait their
	// turn. A run takes 64 MiB at most (a kept text asking for more is refused), so a
	// crowd of logins takes 256 MiB at most.
	constexpr int Argon2idAtOnce = 4;
	// The most Argon2id runs seen going at the same time since the last call, which starts
	// the count again. For tests.
	int Argon2idMostAtOnce();

	// A fault a test puts into Argon2id, to see that what depends on it stops: NoArgon2id
	// acts as an OpenSSL without it, WrongArgon2id changes the first byte of every result.
	enum class EFault
	{
		None,
		NoArgon2id,
		WrongArgon2id
	};
	void InjectFault(EFault Fault);

	// The algorithms themselves, for tests that hold them to published values.
	std::string Argon2id(std::string_view Password, std::string_view Salt, uint32_t Passes, uint32_t MemoryKiB, uint32_t Lanes,
	                     std::string_view Secret, std::string_view Extra, size_t Length);
	std::string Pbkdf2Sha512(std::string_view Password, std::string_view Salt, uint32_t Rounds, size_t Length);
	std::string Hex(std::string_view Bytes);
} // namespace Strata::Core::Crypto
