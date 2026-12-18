// Secrets the server must be able to read again: the password of a mailbox, a token another service gave. They are in
// the database sealed with a key that is not: whoever gets hold of the database, or of a backup of it, has none of them.
#pragma once

#include <filesystem>
#include <string>
#include <string_view>

namespace Strata::Core
{

	// Writes a file only this user may read, whatever its folder allows (282). It is there whole or not at all. `bReplace` off: one that is there already stays.
	void WritePrivateFile(const std::filesystem::path& File, const std::string& Text, bool bReplace = true);
	// Makes `Folder`, its parents as they come, for this account alone, and what is made in it on Windows too (247). False
	// when it was there already: it is then left as it is, its rights being somebody's choice.
	bool MakePrivateFolder(const std::filesystem::path& Folder);
	// From now on, every file and folder this process makes on Linux is its account's alone, wherever it is made: backups,
	// uploads and the files of a copied database among them (S17, S38). On Windows what is made takes the rights of its
	// folder, which MakePrivateFolder sets.
	void KeepNewFilesPrivate();

	// Where the key is kept: in `Folder`/secrets.key, made when it is first needed. Every server of one database needs the same
	// file. Until this is called the key is one of this process alone, so nothing sealed outlives it.
	void SetSecretsFolder(const std::string& Folder);

	// The text sealed (AES-256-GCM, through OpenSSL). `Purpose` is sealed in with it: a text sealed for one purpose does not
	// open for another, so that nobody who can write to the database moves a password to where it is sent elsewhere.
	std::string SealSecret(std::string_view Purpose, std::string_view Text);
	// Throws an FError when it was sealed with another key or for another purpose, or was changed since.
	std::string OpenSecret(std::string_view Purpose, std::string_view Sealed);

} // namespace Strata::Core
