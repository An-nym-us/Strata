// A file opened through the C library, which closes by itself: for what reads and writes pieces of large files.
#pragma once

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>

namespace Strata::Core
{

	using FOpenFile = std::unique_ptr<std::FILE, int (*)(std::FILE*)>;

	// Whether Windows takes this name for a device (con, nul, com1 and the like; before Windows 11 also with a dot after) and not
	// for a file or folder: Windows itself is asked, since what it reserves has changed between its versions. Never so
	// elsewhere.
	bool IsDeviceName(const std::filesystem::path& Path);

	// Opened as fopen() does it, under any name the system takes; none when it cannot be.
	inline FOpenFile OpenFile(const std::filesystem::path& Path, const char* Mode)
	{
#ifdef _WIN32
		std::FILE* Opened = nullptr;
		_wfopen_s(&Opened, Path.c_str(), std::wstring(Mode, Mode + std::string_view(Mode).size()).c_str());
		return FOpenFile(Opened, &std::fclose);
#else
		return FOpenFile(std::fopen(Path.c_str(), Mode), &std::fclose);
#endif
	}

	// Goes to a byte of it, past 4 GB as well.
	inline bool GoTo(std::FILE* File, uint64_t At)
	{
#ifdef _WIN32
		return _fseeki64(File, static_cast<int64_t>(At), SEEK_SET) == 0;
#else
		return fseeko(File, static_cast<off_t>(At), SEEK_SET) == 0;
#endif
	}

} // namespace Strata::Core
