// What a request says of itself besides its body: its headers, the two cookies of a login among them.
#pragma once
#include "Strata/Server.h"

#include <cstddef>
#include <cstdint>
#include <string>

namespace Strata::Server::Session
{
	inline constexpr size_t LongestSecret = 1024; // a login, password or token longer than this is not one

	// The session's cookie is for /api only and is never shown to scripts; the device cookie
	// goes to the session routes alone. SameSite=Strict: no other site's page can make a
	// browser send them.
	// Over an encrypted connection their names say so ("__Secure-session_id"): a browser takes such a cookie from
	// an encrypted page only, so a page that only pretends to be this server cannot plant one.
	class FSentHeaders
	{
	public:
		explicit FSentHeaders(const FHeaders& InHeaders)
			: Headers(InHeaders)
		{
		}

		// A header by its name in small letters; empty for none.
		std::string Of(const char* Name) const;
		// Whether the request was made on the computer the server runs on.
		bool IsFromHere() const;

		// What the browser sent back of the cookies it was given.
		std::string SessionToken() const;
		std::string DeviceToken() const;
		// The cookies as a Set-Cookie header gives them, for so many seconds.
		std::string SessionCookie(const std::string& Token, int64_t Seconds) const;
		std::string DeviceCookie(const std::string& Token, int64_t Seconds) const;

	private:
		bool IsEncrypted() const;
		std::string CookieName(const char* Name) const;
		std::string CookieOf(const char* Wanted) const;
		std::string Cookie(const char* Name, const std::string& Value, const char* Path, int64_t Seconds) const;

		const FHeaders& Headers; // the request's: they outlive this
	};
} // namespace Strata::Server::Session
