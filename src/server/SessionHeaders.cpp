// What a request says of itself besides its body (SessionHeaders.h).
#include "server/SessionHeaders.h"
#include "basics/Values.h"

#include <string_view>

namespace Strata::Server::Session
{

	namespace
	{
		constexpr const char* SessionName = "session_id";
		constexpr const char* DeviceName = "strata_device";
	} // namespace

	std::string FSentHeaders::Of(const char* Name) const
	{
		for (const auto& [Key, Value] : Headers)
		{
			if (Core::Lower(Key) == Name)
			{
				return Value;
			}
		}
		return {};
	}

	bool FSentHeaders::IsEncrypted() const
	{
		return Of("encrypted-connection") == "1";
	}

	bool FSentHeaders::IsFromHere() const
	{
		// review: fable: a server in front of this one (a proxy, a tunnel such as Cloudflare's) makes every request come from
		// this computer's own address. So "here" also asks that the request names this computer and that it does not say
		// another server passed it on; behind such a server nobody is here, the owner at the keyboard included.
		const std::string From = Of("remote-address");
		const std::string Name = Of("host-name");
		const bool bOwnAddress = From.empty() || From == "::1" || From.rfind("127.", 0) == 0 || From.rfind("::ffff:127.", 0) == 0;
		const bool bOwnName = Name.empty() || Name == "localhost" || Name == "127.0.0.1" || Name == "::1" || Name.ends_with(".localhost");
		return bOwnAddress && bOwnName && Of("passed-on").empty();
	}

	std::string FSentHeaders::SessionToken() const
	{
		return CookieOf(SessionName);
	}

	std::string FSentHeaders::DeviceToken() const
	{
		return CookieOf(DeviceName);
	}

	std::string FSentHeaders::SessionCookie(const std::string& Token, int64_t Seconds) const
	{
		return Cookie(SessionName, Token, "/api", Seconds);
	}

	std::string FSentHeaders::DeviceCookie(const std::string& Token, int64_t Seconds) const
	{
		return Cookie(DeviceName, Token, "/api/session", Seconds);
	}

	std::string FSentHeaders::CookieName(const char* Name) const
	{
		return (IsEncrypted() ? "__Secure-" : "") + std::string(Name);
	}

	// The value of one of the server's cookies in the request's Cookie header.
	std::string FSentHeaders::CookieOf(const char* Wanted) const
	{
		const std::string All = Of("cookie"), Name = CookieName(Wanted);
		for (size_t At = 0; At < All.size();)
		{
			size_t End = All.find(';', At);
			End = End == std::string::npos ? All.size() : End;
			std::string_view Pair = std::string_view(All).substr(At, End - At);
			while (!Pair.empty() && Pair.front() == ' ')
			{
				Pair.remove_prefix(1);
			}
			if (Pair.size() > Name.size() && Pair.substr(0, Name.size()) == Name && Pair[Name.size()] == '=')
			{
				const std::string_view Value = Pair.substr(Name.size() + 1);
				return Value.size() > LongestSecret ? std::string() : std::string(Value);
			}
			At = End + 1;
		}
		return {};
	}

	std::string FSentHeaders::Cookie(const char* Name, const std::string& Value, const char* Path, int64_t Seconds) const
	{
		return CookieName(Name) + "=" + Value + "; Path=" + Path + "; Max-Age=" + std::to_string(Seconds) + "; HttpOnly; SameSite=Strict" + (IsEncrypted() ? "; Secure" : "");
	}

} // namespace Strata::Server::Session
