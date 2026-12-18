// Sealing the secrets kept in the database. See Secrets.h.
#include "basics/Secrets.h"
#include "basics/Values.h"

#include "basics/Crypto.h"

#include <openssl/evp.h>

#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <system_error>
#include <vector>
#ifdef _WIN32
#	ifndef NOMINMAX
#		define NOMINMAX
#	endif
#	include <windows.h>

#	include <sddl.h>
#else
#	include <cerrno>
#	include <fcntl.h>
#	include <sys/stat.h>
#	include <unistd.h>
#endif

namespace Strata::Core
{
	namespace
	{

		constexpr size_t KeyBytes = 32, NonceBytes = 12, TagBytes = 16;
		constexpr std::string_view Mark = "s1:"; // how the texts sealed this way begin, should there ever be another

		std::mutex GKeyMutex;
		std::string GFolder, GKey;

		std::string TextIn(const std::filesystem::path& File)
		{
			const std::ifstream In(File, std::ios::binary);
			std::ostringstream Out;
			Out << In.rdbuf();
			return Out.str();
		}

		// The key in the file. Sealing makes it when it is not there; whoever made it first wins: the file is read again. Opening never
		// does: something was sealed, so the file was lost, and a new key would only hide that.
		std::string KeyFromFile(const std::filesystem::path& File, bool bSeal)
		{
			if (!std::filesystem::exists(File))
			{
				if (!bSeal)
				{
					throw FError("the key of the secrets in this database is missing. Put the file back, or type the passwords again: " + File.string());
				}
				MakePrivateFolder(File.parent_path());
				WritePrivateFile(File, Crypto::ToBase64(Crypto::RandomBytes(KeyBytes), Crypto::EBase64::Standard), false);
			}
			std::string Key;
			if (!Crypto::FromBase64(TextIn(File), Crypto::EBase64::Standard, Key) || Key.size() != KeyBytes)
			{
				throw FError("the key of the secrets in this database cannot be read from " + File.string());
			}
			return Key;
		}

		std::string Key(bool bSeal)
		{
			const std::lock_guard Lock(GKeyMutex);
			if (GKey.empty())
			{
				GKey = GFolder.empty() ? Crypto::RandomBytes(KeyBytes) : KeyFromFile(std::filesystem::path(GFolder) / "secrets.key", bSeal);
			}
			return GKey;
		}

		const unsigned char* Bytes(std::string_view Text)
		{
			return reinterpret_cast<const unsigned char*>(Text.data());
		}
		unsigned char* Bytes(std::string& Text, size_t At = 0)
		{
			return reinterpret_cast<unsigned char*>(Text.data()) + At;
		}

		// AES-256-GCM over the whole text, one way or the other. `Tag` is written when sealing and checked when opening.
		bool Run(bool bSeal, std::string_view Purpose, std::string_view Nonce, std::string_view In, std::string& Out, std::string& Tag)
		{
			const std::unique_ptr<EVP_CIPHER_CTX, decltype(&EVP_CIPHER_CTX_free)> Context(EVP_CIPHER_CTX_new(), &EVP_CIPHER_CTX_free);
			const std::string Secret = Key(bSeal);
			Out.assign(In.size() + TagBytes, '\0');
			int Length = 0, Rest = 0;
			// untested (without "Context"): only when memory runs out
			const bool bRun = Context && EVP_CipherInit_ex2(Context.get(), EVP_aes_256_gcm(), Bytes(Secret), Bytes(Nonce), bSeal, nullptr) == 1 &&
			                  EVP_CipherUpdate(Context.get(), nullptr, &Length, Bytes(Purpose), static_cast<int>(Purpose.size())) == 1 &&
			                  EVP_CipherUpdate(Context.get(), Bytes(Out), &Length, Bytes(In), static_cast<int>(In.size())) == 1 &&
			                  (bSeal || EVP_CIPHER_CTX_ctrl(Context.get(), EVP_CTRL_AEAD_SET_TAG, static_cast<int>(TagBytes), Tag.data()) == 1) &&
			                  EVP_CipherFinal_ex(Context.get(), Bytes(Out, static_cast<size_t>(Length)), &Rest) == 1 &&
			                  (!bSeal || EVP_CIPHER_CTX_ctrl(Context.get(), EVP_CTRL_AEAD_GET_TAG, static_cast<int>(TagBytes), Tag.data()) == 1);
			Out.resize(bRun ? static_cast<size_t>(Length + Rest) : 0);
			return bRun;
		}

		// What the system said of the last thing it refused.
		std::string LastProblem()
		{
#ifdef _WIN32
			return std::system_category().message(static_cast<int>(GetLastError()));
#else
			return std::system_category().message(errno);
#endif
		}

#ifdef _WIN32
		// The rights of a file this account alone may use, and nobody it would take from its folder: "D:P(A;;FA;;;<its SID>)".
		// A folder's are handed on to what is made in it (OICI).
		std::wstring OwnRights(bool bFolder)
		{
			HANDLE Token = nullptr;
			if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Token))
			{
				throw FError("cannot ask Windows who runs the server"); // untested: Windows always tells a process its own account
			}
			const std::unique_ptr<void, decltype(&CloseHandle)> Owned(Token, &CloseHandle);
			DWORD Size = 0;
			GetTokenInformation(Token, TokenUser, nullptr, 0, &Size);
			std::vector<unsigned char> User(Size);
			LPWSTR Sid = nullptr;
			if (!GetTokenInformation(Token, TokenUser, User.data(), Size, &Size) || !ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(User.data())->User.Sid, &Sid))
			{
				throw FError("cannot ask Windows who runs the server"); // untested: as above
			}
			const std::unique_ptr<void, decltype(&LocalFree)> Freed(Sid, &LocalFree);
			return std::wstring(bFolder ? L"D:P(A;OICI;FA;;;" : L"D:P(A;;FA;;;") + Sid + L")";
		}

		// The rights of OwnRights, as Windows takes them when a file or folder is made.
		class FOwnRights
		{
		public:
			explicit FOwnRights(bool bFolder)
			{
				if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(OwnRights(bFolder).c_str(), SDDL_REVISION_1, &Descriptor, nullptr))
				{
					throw FError("Windows did not take the rights of a private file"); // untested: the text is always the same
				}
				Attributes = {sizeof(SECURITY_ATTRIBUTES), Descriptor, FALSE};
			}
			~FOwnRights()
			{
				LocalFree(Descriptor);
			}
			FOwnRights(const FOwnRights&) = delete;
			FOwnRights& operator=(const FOwnRights&) = delete;
			SECURITY_ATTRIBUTES* Get() const
			{
				return &Attributes;
			}

		private:
			PSECURITY_DESCRIPTOR Descriptor = nullptr;
			mutable SECURITY_ATTRIBUTES Attributes{};
		};
#endif

		// Makes `File` empty, for this account alone from its first moment, and fails when it is there: on Linux with the rights
		// 0600 as it is made, on Windows with rights of its own that name this account only, whatever its folder allows (282).
		void MakeOwnFile(const std::filesystem::path& File)
		{
#ifdef _WIN32
			const FOwnRights Rights(false);
			const HANDLE Made = CreateFileW(File.c_str(), GENERIC_WRITE, 0, Rights.Get(), CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
			const bool bMade = Made != INVALID_HANDLE_VALUE;
			if (bMade)
			{
				CloseHandle(Made);
			}
#else
			const int Made = ::open(File.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
			const bool bMade = Made >= 0;
			if (bMade)
			{
				::close(Made);
			}
#endif
			if (!bMade)
			{
				throw FError("cannot write " + File.string() + ": " + LastProblem());
			}
		}

		// Puts `File` where `Final` is, unless something is there already: false then. Asked of the file system in one step,
		// so of two servers that make the file at the same moment one wins and the other reads what it made (282).
		bool MoveIntoPlaceIfNone(const std::filesystem::path& File, const std::filesystem::path& Final)
		{
#ifdef _WIN32
			if (MoveFileExW(File.c_str(), Final.c_str(), MOVEFILE_WRITE_THROUGH)) // no MOVEFILE_REPLACE_EXISTING
			{
				return true;
			}
			const bool bThere = GetLastError() == ERROR_ALREADY_EXISTS || GetLastError() == ERROR_FILE_EXISTS;
#else
			if (::link(File.c_str(), Final.c_str()) == 0) // a link fails where a name is taken; a rename would replace it
			{
				::unlink(File.c_str());
				return true;
			}
			const bool bThere = errno == EEXIST;
#endif
			if (!bThere)
			{
				throw FError("cannot write " + Final.string()); // untested: a folder that went away just then
			}
			return false;
		}

	} // namespace

	bool MakePrivateFolder(const std::filesystem::path& Folder)
	{
		if (std::filesystem::is_directory(Folder))
		{
			return false;
		}
		std::error_code SaidBelow; // a parent that cannot be made leaves this one unmade, which says why
		std::filesystem::create_directories(Folder.parent_path(), SaidBelow);
#ifdef _WIN32
		const FOwnRights Rights(true);
		const bool bMade = CreateDirectoryW(Folder.c_str(), Rights.Get()) != 0;
		const bool bThere = !bMade && GetLastError() == ERROR_ALREADY_EXISTS;
#else
		const bool bMade = ::mkdir(Folder.c_str(), 0700) == 0;
		const bool bThere = !bMade && errno == EEXIST;
#endif
		if (!bMade && !bThere) // untested: a folder whose parent cannot be written to
		{
			throw FError("cannot make the folder " + Folder.string() + ": " + LastProblem());
		}
		return bMade;
	}

	void KeepNewFilesPrivate()
	{
#ifndef _WIN32
		::umask(S_IRWXG | S_IRWXO);
#endif
	}

	void WritePrivateFile(const std::filesystem::path& Final, const std::string& Text, bool bReplace)
	{
		std::filesystem::path File = Final;
		File += "." + Crypto::Hex(Crypto::RandomBytes(4)) + ".new";
		MakeOwnFile(File); // empty, and nobody else can open it
		std::ofstream Out(File, std::ios::binary | std::ios::trunc);
		Out << Text;
		Out.close();
		if (!Out) // untested (never so): only when the disk is full
		{
			throw FError("cannot write " + File.string()); // untested: as above
		}
		if (bReplace)
		{
			std::filesystem::rename(File, Final);
		}
		else if (!MoveIntoPlaceIfNone(File, Final))
		{
			std::filesystem::remove(File);
		}
	}

	void SetSecretsFolder(const std::string& Folder)
	{
		const std::lock_guard Lock(GKeyMutex);
		GFolder = Folder;
		GKey.clear();
	}

	// review: how mailbox passwords are sealed, and that the key never gets into the database or a log
	std::string SealSecret(std::string_view Purpose, std::string_view Text)
	{
		const std::string Nonce = Crypto::RandomBytes(NonceBytes);
		std::string Out, Tag(TagBytes, '\0');
		if (!Run(true, Purpose, Nonce, Text, Out, Tag))
		{
			throw FError("OpenSSL could not seal a secret"); // untested: OpenSSL without its best known cipher
		}
		return std::string(Mark) + Crypto::ToBase64(Nonce + Out + Tag, Crypto::EBase64::Standard);
	}

	std::string OpenSecret(std::string_view Purpose, std::string_view Sealed)
	{
		std::string Whole, Out;
		if (Sealed.starts_with(Mark) && Crypto::FromBase64(Sealed.substr(Mark.size()), Crypto::EBase64::Standard, Whole) && Whole.size() >= NonceBytes + TagBytes)
		{
			const std::string_view All = Whole;
			std::string Tag(All.substr(All.size() - TagBytes));
			if (Run(false, Purpose, All.substr(0, NonceBytes), All.substr(NonceBytes, All.size() - NonceBytes - TagBytes), Out, Tag))
			{
				return Out;
			}
		}
		throw FError(FLocText("Base", "SecretNotOurs", "This password was kept by a server with another key file. Type it again."));
	}

} // namespace Strata::Core
