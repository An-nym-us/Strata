// Strata: who a request is. Logins, sessions, API keys and the slowdown after wrong
// passwords. Everything here works as the system (it runs before there is a user) and
// keeps no secret as it is: tokens and keys are stored as SHA-256, passwords as Argon2id.
#pragma once
#include <atomic>
#include <Strata/Abi.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace Strata::Core
{
	struct FAgentLimits;
}

namespace Strata::Core::Auth
{
	// A user's session ends this long after its last use, in seconds: the fewest days one of their roles says, else
	// what the settings say (the owner's choice: 7 days, like Odoo).
	int64_t SessionLife(st_id Uid);
	// last_seen is written at most this often, so a busy session does not write on every request.
	inline constexpr int64_t TouchSeconds = 300;
	// How long a browser that logged in once is known (its device cookie).
	inline constexpr int64_t DeviceSeconds = 180LL * 24 * 3600;
	// The fewest characters a password may have.
	inline constexpr size_t MinPassword = 8;
	// The longest a wrong password delays the next attempt, in seconds.
	inline constexpr double LongestWait = 30;
	// How many attempts may be waiting out a delay at once, for known browsers and for all
	// others apart. One more is answered "busy" at once: a flood cannot hold every thread. Of the places for known
	// browsers, and for passwords given again while logged in, one person has MostWaitingEach at the most.
	inline constexpr int MostWaiting = 4;
	inline constexpr int MostWaitingEach = 2;

	// Who a request is. Uid 0: no one.
	struct FWho
	{
		st_id Uid = 0;
		bool bMustChange = false; // the password must be changed before anything else is allowed
		bool bMustSetUp = false;  // the settings ask two-factor login of them and it is not on: they set it up before anything else
		bool bKey = false;        // came with an API key, not a session
		bool bNoted = false;      // the session's use was noted with this request: it lasts longer from here
		// The companies the session's user chose to work in, the current one first, as kept; they
		// are checked against the user's own when used (Core::WorkIn). None: nothing was chosen.
		std::vector<st_id> Companies;
		// An AI agent of the user's, and what it may touch (Agents.h); none: the user, or a script of theirs.
		std::shared_ptr<const FAgentLimits> Agent = nullptr;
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
		Wrong,      // wrong login or password: one answer for every reason, so none can be told apart
		Busy,       // too many attempts are waiting: try again in a moment
		Refused,    // the new password is not acceptable; Why says so
		CodeNeeded, // the password was right and two-factor login is on: say the code too
		CodeWrong,  // a code that is not right, or was used before
		CodeLocked, // too many wrong codes came before this one: it was not looked at
		BeginAgain, // two-factor login was not begun, or too long ago, or too many wrong codes were typed since
		LoggedOut,  // the login this was asked from was ended meanwhile
		NotAllowed, // it is for whoever manages users, and they do so no longer
	};

	// Somebody logged in who gives their own password again: from which login they ask, and whether what they ask is for
	// whoever manages users alone. Both are looked at once more after the password was, which may have had to wait.
	struct FAsker
	{
		st_id Uid = 0;
		std::string Token;
		bool bAsManager = false;
		st_id About = 0; // whose way of logging in is changed, when it is another's
	};

	// What is sent to log in with.
	struct FAttempt
	{
		std::string Login, Password;
		std::string Device;  // the device token the browser sent, if any
		std::string Code;    // the second step, for who has switched it on
		bool bTrust = false; // the browser is not asked for a code again for a while
	};
	struct FLogin
	{
		EResult Result = EResult::Wrong;
		FWho Who;
		std::string Token;  // the new session's token: given to the browser, never stored
		std::string Device; // the browser's new device token
	};
	// Checks a login and password, and the code of who has two-factor login, and opens a session. A
	// wrong password or code delays the next attempt on that login (doubling up to LongestWait),
	// and so does an attempt that is not answered yet; the right one is never refused, only
	// answered after the delay already running.
	FLogin Login(const FAttempt& Attempt);
	// Ends a session.
	void Logout(std::string_view Token);

	// A login that is still good, and where it was made.
	struct FOpenLogin
	{
		st_id Id = 0;
		std::string Browser, System, Address;
		int64_t Begun = 0, Seen = 0; // microseconds since 1970
		bool bThis = false;          // the one of the token given
		int64_t Trusted = 0;         // until when its browser is asked for no code
		bool bEnded = false;         // logged out there: only the browser is trusted still
	};
	// Keeps where a login was made, for its owner to know it by. `Agent`: how the browser describes itself.
	void NoteWhere(std::string_view Token, std::string_view Agent, std::string_view Address);
	// A user's logins, the last used first; and browsers they logged out in that are still trusted to come back without a code.
	std::vector<FOpenLogin> OpenLogins(st_id Uid, std::string_view Token);
	// Ends a login, or the trust in a browser: the user's own, or anyone's when bAny. The browser is then trusted no longer. False when there is
	// no such login for them.
	bool EndLogin(st_id Uid, st_id LoginId, bool bAny);
	// Ends every login of a user but the one of this token, and trusts no other browser. How many logins there were.
	size_t EndOtherLogins(st_id Uid, std::string_view Token);
	// Keeps with a session the companies its user chose to work in, the current one first.
	void KeepCompanies(std::string_view Token, const std::vector<st_id>& Companies);

	struct FChange
	{
		EResult Result = EResult::Wrong;
		std::string Why;   // for Refused
		std::string Token; // Ok: the session's new token; the user's other sessions are gone
	};
	// A user changes their own password: the old one is checked and slowed like a login.
	FChange ChangePassword(const FAsker& By, std::string_view Old, std::string_view New);
	// A user who must choose a new password does. The old one is not asked: they logged in with it
	// to get this far, and their session reaches nothing else. Refused for anyone who need not.
	FChange ChooseFirstPassword(st_id Uid, std::string_view Token, std::string_view New);
	// Someone who manages users gives another user a password (a first one, or after it was
	// forgotten). They give their own password again, and the user must choose a new one at
	// their next login.
	FChange GivePassword(const FAsker& By, std::string_view OwnPassword, st_id UserId, std::string_view New);
	// A password made up to give to a user: 8 random bytes written as 16 characters. It is said once
	// to whoever gives it, and the user has to choose their own at the next login.
	std::string MadeUpPassword();
	// Sets a user's password from the console (strata passwd). False, with Err, when there is
	// no such user or the password is not acceptable.
	bool SetPassword(std::string_view Login, std::string_view New, std::string& ErrorText);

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
	FKey NewKey(const FAsker& By, std::string_view Password, std::string_view Name, int64_t Expires);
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
