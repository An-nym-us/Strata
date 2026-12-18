// strata passwd and strata master-password: passwords set from the console by whoever runs the server.
#include "commands/Commands.h"

#include "databases/DatabaseManager.h"
#include "login/Passwords.h"
#include "login/TwoFactor.h"

#include <iostream>

#ifdef _WIN32
#	define WIN32_LEAN_AND_MEAN
#	define NOMINMAX
#	include <windows.h>
#else
#	include <termios.h>
#	include <unistd.h>
#endif

namespace Strata::Commands
{

	namespace
	{

		// A line typed at the console, which does not show it. From a file or another program it is read as it comes.
		std::string ReadHidden()
		{
#ifdef _WIN32
			const HANDLE Console = GetStdHandle(STD_INPUT_HANDLE);
			DWORD Mode = 0;
			const bool bConsole = GetConsoleMode(Console, &Mode) && SetConsoleMode(Console, Mode & ~static_cast<DWORD>(ENABLE_ECHO_INPUT));
#else
			termios Mode{};
			const bool bConsole = tcgetattr(STDIN_FILENO, &Mode) == 0;
			termios Hidden = Mode;
			Hidden.c_lflag &= ~static_cast<tcflag_t>(ECHO);
			tcsetattr(STDIN_FILENO, TCSANOW, &Hidden);
#endif
			std::string Line;
			std::getline(std::cin, Line);
			if (bConsole)
			{
#ifdef _WIN32
				SetConsoleMode(Console, Mode);
#else
				tcsetattr(STDIN_FILENO, TCSANOW, &Mode);
#endif
			}
			if (!Line.empty() && Line.back() == '\r')
			{
				Line.pop_back();
			}
			return Line;
		}

	} // namespace

	int SetMasterPassword(const FArguments& Args)
	{
		std::vector<std::string> Left;
		const Server::FServerSettings Settings = ReadSettings(Args, Left);
		if (!Left.empty())
		{
			return Usage();
		}
		std::cout << "new master password of the database manager (it does not show as you type): " << std::flush;
		const std::string New = ReadHidden();
		std::cout << "\nthe same again: " << std::flush;
		const bool bSame = ReadHidden() == New;
		std::cout << "\n";
		if (!bSame)
		{
			std::cerr << "not changed: the two are not the same\n";
			return 1;
		}
		Databases::KeepMasterPassword(Settings.File, New);
		std::cout << "kept, sealed, as admin_passwd in " << Settings.File << ": a server that runs takes it up when it is started again\n";
		return 0;
	}

	int ChangePassword(const FArguments& Args)
	{
		std::vector<std::string> Left;
		Server::FServerSettings Settings = ReadSettings(Args, Left);
		const bool bTwoFactorOff = std::erase(Left, "--two-factor-off") > 0;
		if (Left.size() == 2)
		{
			TakeAppsFolder(Left, Settings);
		}
		if (Left.size() != 1 || Left.front().starts_with('-') || Settings.AppsFolders.empty())
		{
			return Usage();
		}
		const std::string& Login = Left.front();
		if (Settings.Storage.empty())
		{
			std::cerr << "say which database: db_name in the settings file, --db <storage>, or STRATA_DATABASE\n";
			return 2;
		}
		std::string ErrorText;
		MountAll(Settings);
		if (!Host::Open(Settings.Storage, ErrorText))
		{
			std::cerr << "could not open the database: " << ErrorText << "\n";
			return 1;
		}
		std::cout << "new password for " << Login << " (it does not show as you type): " << std::flush;
		const std::string New = ReadHidden();
		std::cout << "\n";
		if (!Core::Auth::SetPassword(Login, New, ErrorText))
		{
			std::cerr << "not changed: " << ErrorText << "\n";
			return 1;
		}
		std::cout << "the password of " << Login << " is changed, and their open sessions are ended\n";
		if (bTwoFactorOff)
		{
			std::cout << (Core::Auth::TwoFactor::TurnOffAtConsole(Login) ? "two-factor login is switched off for them\n" : "two-factor login was not on for them\n");
		}
		return Host::Close(ErrorText) ? 0 : 1;
	}

} // namespace Strata::Commands
