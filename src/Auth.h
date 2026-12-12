// Strata: who a request is. Logins, sessions, API keys and the slowdown after wrong
// passwords. Everything here works as the system (it runs before there is a user) and
// keeps no secret as it is: tokens and keys are stored as SHA-256, passwords as Argon2id.
#pragma once
#include <atomic>
#include <Strata/Abi.h>

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace Strata::Core::Auth
{
	// A session ends this long after its last use (the owner's choice: 7 days, like Odoo).
	int64_t SessionLife();
	// last_seen is written at most this often, so a busy session does not write on every request.
	inline constexpr int64_t TouchSeconds = 300;
	// How long a browser that logged in once is known (its device cookie).
	inline constexpr int64_t DeviceSeconds = 180LL * 24 * 3600;
	// The fewest characters a password may have.
	inline constexpr size_t MinPassword = 8;
	// The longest a wrong password delays the next attempt, in seconds.
	inline constexpr double LongestWait = 30;
	// How many attempts may be waiting out a delay at once, for known browsers and for all
	// others apart. One more is answered "busy" at once: a flood cannot hold every thread.
	inline constexpr int MostWaiting = 4;

	// Who a request is. Uid 0: no one.
	struct FWho
	{
		st_id Uid = 0;
		bool bMustChange = false; // the password must be changed before anything else is allowed
		bool bKey = false;        // came with an API key, not a session
		bool bNoted = false;      // the session's use was noted with this request: it lasts longer from here
		// The companies the session's user chose to work in, the current one first, as kept; they
		// are checked against the user's own when used (Core::WorkIn). None: nothing was chosen.
		std::vector<st_id> Companies;
	};

	// The user of a session token (the cookie's value), if the session is alive and its user
	// active. Notes the use, at most every TouchSeconds.
	FWho BySession(std::string_view Token);
	// The user of an API key. A key that is revoked, expired, an archived user's, or of a user
	// who must change their password is no one's.
	FWho ByKey(std::string_view Key);

	enum class EResult
	{
		Ok,
		Wrong,   // wrong login or password: one answer for every reason, so none can be told apart
		Busy,    // too many attempts are waiting: try again in a moment
		Refused, // the new password is not acceptable; Why says so
	};

	struct FLogin
	{
		EResult Result = EResult::Wrong;
		FWho Who;
		std::string Token;  // the new session's token: given to the browser, never stored
		std::string Device; // the browser's new device token
	};
	// Checks a login and password and opens a session. `Device` is the device token the browser
	// sent, if any. A wrong password delays the next attempt on that login (doubling up to
	// LongestWait), and so does an attempt that is not answered yet; the right one is never
	// refused, only answered after the delay already running.
	FLogin Login(std::string_view Login, std::string_view Password, std::string_view Device);
	// Ends a session.
	void Logout(std::string_view Token);
	// Keeps with a session the companies its user chose to work in, the current one first.
	void KeepCompanies(std::string_view Token, const std::vector<st_id>& Companies);

	struct FChange
	{
		EResult Result = EResult::Wrong;
		std::string Why;   // for Refused
		std::string Token; // Ok: the session's new token; the user's other sessions are gone
	};
	// A user changes their own password: the old one is checked and slowed like a login.
	FChange ChangePassword(st_id Uid, std::string_view Old, std::string_view New);
	// A user who must choose a new password does. The old one is not asked: they logged in with it
	// to get this far, and their session reaches nothing else. Refused for anyone who need not.
	FChange ChooseFirstPassword(st_id Uid, std::string_view New);
	// Someone who manages users gives another user a password (a first one, or after it was
	// forgotten). They give their own password again, and the user must choose a new one at
	// their next login. Whether `ByUid` may do this is the caller's to check.
	FChange GivePassword(st_id ByUid, std::string_view OwnPassword, st_id UserId, std::string_view New);
	// A password made up to give to a user: 8 random bytes written as 16 characters. It is said once
	// to whoever gives it, and the user has to choose their own at the next login.
	std::string MadeUpPassword();
	// Sets a user's password from the console (strata passwd). False, with Err, when there is
	// no such user or the password is not acceptable.
	bool SetPassword(std::string_view Login, std::string_view New, std::string& Err);

	struct FKey
	{
		EResult Result = EResult::Wrong;
		st_id Id = 0;
		std::string Key; // shown once; only its hash is kept
		std::string Name;
		int64_t Created = 0, Expires = 0; // microseconds since 1970; 0: none
	};
	// Makes an API key for a user, who gives their password again. Expires: microseconds since
	// 1970, 0 for a key that does not expire.
	FKey NewKey(st_id Uid, std::string_view Password, std::string_view Name, int64_t Expires);
	// A user's keys, without the keys.
	std::vector<FKey> Keys(st_id Uid);
	// Deletes a key: the user's own, or anyone's when bAny. False when there is no such key for them.
	bool RevokeKey(st_id Uid, st_id KeyId, bool bAny);

	// Called with true before an attempt sleeps out its delay, and with false after it: the server lets
	// changes to the apps go ahead meanwhile. No environment is open then.
	extern std::atomic<void (*)(bool)> OnWaiting;

	// From how many logins and browsers with failures on, the slowdown looks for those whose quarter
	// of an hour is over and forgets them. None is forgotten before that.
	inline constexpr size_t MostKeys = 10000;
	// For tests: the clock the slowdown reads (seconds), how it waits and how many keys it keeps.
	// Empty functions put the real ones back. Also forgets every failure counted so far.
	void SetClock(std::function<double()> Now, std::function<void(double)> Sleep, size_t Most = MostKeys);
	// For tests: how many logins and browsers the slowdown keeps failures of now.
	size_t SlowedKeys();
	// For tests: how many password checks (real or dummy) ran since the last call.
	uint64_t PasswordChecks();
} // namespace Strata::Core::Auth
