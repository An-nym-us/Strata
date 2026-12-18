// Loading a library file through the system, and reading how it was built: the only place that differs between Windows and Linux.
#include "mounting/LibraryFile.h"
#include "basics/Text.h"

#include <cstring>
#include <fstream>
#include <vector>

#ifdef _WIN32
#	define NOMINMAX
#	define WIN32_LEAN_AND_MEAN
#	include <windows.h>
#else
#	include <dlfcn.h>
#	include <elf.h>
#endif

namespace Strata::Core
{

#ifdef _WIN32
	bool FLibraryFile::Open(const std::string& Path, std::string& ErrorText)
	{
		// The whole path, so the file loaded is the file checked whatever folder the server was started in.
		std::error_code PathError;
		const std::wstring Wide = std::filesystem::absolute(PathFrom(Path), PathError).wstring(); // untested: a path that is whole already stays as it is
		// For a damaged file Windows would open a window on the server's screen and wait for somebody to
		// close it, with every request behind it.
		DWORD Was = 0;
		SetThreadErrorMode(SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX, &Was); // untested: what it prevents is a window on the server's screen
		// What the library needs itself is looked for beside it and in the system's folders, never in the current folder or PATH.
		Handle = LoadLibraryExW(Wide.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS); // untested: only a library planted in the current folder or PATH would show it
		const DWORD Why = GetLastError();
		SetThreadErrorMode(Was, nullptr); // untested: puts back how this thread shows errors, which nothing here asks for
		if (!Handle)
		{
			ErrorText = "the system could not load it (error " + std::to_string(Why) + ")";
		}
		return Handle != nullptr;
	}
	st_entry_fn FLibraryFile::Entry() const
	{
		// NOLINTNEXTLINE(bugprone-casting-through-void): straight from one kind of function to another, both compilers warn
		return reinterpret_cast<st_entry_fn>(reinterpret_cast<void*>(GetProcAddress(static_cast<HMODULE>(Handle), STRATA_ENTRY_SYMBOL)));
	}
	FLibraryFile::~FLibraryFile()
	{
		if (Handle) // untested (always so): the system is asked to let go of no library then, and does nothing
		{
			FreeLibrary(static_cast<HMODULE>(Handle));
		}
	}

	namespace
	{
		// What a program or library is built with, as its own header says it (strata_target_flags).
		std::vector<const char*> ProtectionsMissing(uint32_t Has)
		{
			std::vector<const char*> Out;
			for (const auto& [Bit, Name] : {std::pair<uint32_t, const char*>{IMAGE_DLLCHARACTERISTICS_GUARD_CF, "control-flow guard"},
			                                {IMAGE_DLLCHARACTERISTICS_DYNAMIC_BASE, "a random address"},
			                                {IMAGE_DLLCHARACTERISTICS_HIGH_ENTROPY_VA, "a random address over the whole range"},
			                                {IMAGE_DLLCHARACTERISTICS_NX_COMPAT, "data that never runs as code"}})
			{
				if (!(Has & Bit))
				{
					Out.push_back(Name);
				}
			}
			return Out;
		}
	} // namespace

	std::string WeakerThanHost(const std::string& Path)
	{
		std::ifstream In(PathFrom(Path), std::ios::binary);
		IMAGE_DOS_HEADER DosHeader{};
		IMAGE_NT_HEADERS64 NtHeaders{};
		In.read(reinterpret_cast<char*>(&DosHeader), sizeof(DosHeader));
		In.seekg(DosHeader.e_lfanew);
		In.read(reinterpret_cast<char*>(&NtHeaders), sizeof(NtHeaders));
		if (!In || DosHeader.e_magic != IMAGE_DOS_SIGNATURE || NtHeaders.Signature != IMAGE_NT_SIGNATURE || NtHeaders.OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) // untested (without "!In"): what could not be read is zeros, which no mark of a library is
		{
			return std::string();
		}
		const char* const Self = reinterpret_cast<const char*>(GetModuleHandleW(nullptr));
		const auto* const Mine = reinterpret_cast<const IMAGE_NT_HEADERS64*>(Self + reinterpret_cast<const IMAGE_DOS_HEADER*>(Self)->e_lfanew);
		std::string Out;
		// What this program lacks itself (a build made to measure a protection) is not asked of an app.
		for (const char* Name : ProtectionsMissing(NtHeaders.OptionalHeader.DllCharacteristics | ~static_cast<uint32_t>(Mine->OptionalHeader.DllCharacteristics)))
		{
			Out += (Out.empty() ? "" : ", ") + std::string(Name);
		}
		return Out;
	}
#else
	namespace
	{
		// Whether `Size` bytes from `Offset` are inside a file of `Whole` bytes, without a sum that could wrap round.
		bool IsInside(uint64_t Offset, uint64_t Size, uint64_t Whole)
		{
			return Offset <= Whole && Size <= Whole - Offset;
		}

		// review: a reader of a file of the apps folder, which only the server's administrator fills; bounded by e_phnum, not fuzzed
		// Whether a file that says it is a library holds all its header says it does; one that does not say so is the system's to
		// refuse. Linux maps a library's parts straight from the file, and a part
		// past the end of a cut-off file (one half copied) ends this whole program with SIGBUS the moment it is read; Windows
		// refuses such a file by itself.
		bool IsWholeLibrary(const std::filesystem::path& Path)
		{
			std::error_code SizeError;
			const uint64_t Whole = std::filesystem::file_size(Path, SizeError);
			std::ifstream In(Path, std::ios::binary);
			Elf64_Ehdr Header{};
			In.read(reinterpret_cast<char*>(&Header), sizeof(Header));
			if (SizeError || !In || std::memcmp(Header.e_ident, ELFMAG, SELFMAG) != 0 || Header.e_ident[EI_CLASS] != ELFCLASS64)
			{
				return true; // no library of this system's kind: dlopen says so
			}
			if (Header.e_phentsize != sizeof(Elf64_Phdr))
			{
				return false;
			}
			if (!IsInside(Header.e_phoff, uint64_t{Header.e_phnum} * sizeof(Elf64_Phdr), Whole) || !IsInside(Header.e_shoff, uint64_t{Header.e_shnum} * Header.e_shentsize, Whole))
			{
				return false;
			}
			In.seekg(static_cast<std::streamoff>(Header.e_phoff));
			for (uint16_t Index = 0; Index < Header.e_phnum; ++Index)
			{
				Elf64_Phdr Part{};
				In.read(reinterpret_cast<char*>(&Part), sizeof(Part));
				if (!In || !IsInside(Part.p_offset, Part.p_filesz, Whole))
				{
					return false;
				}
			}
			return true;
		}
	} // namespace

	bool FLibraryFile::Open(const std::string& Path, std::string& ErrorText)
	{
		if (!IsWholeLibrary(PathFrom(Path)))
		{ // untested (always so) on Windows; on Linux "a damaged one is refused" (LiveAppTests) ends in SIGBUS without it
			ErrorText = "the system could not load it (it ends before what its header says it holds)";
			return false;
		}
		std::error_code PathError;                                                                            // the whole path, so the file loaded is the file checked whatever folder the server was started in
		Handle = dlopen(std::filesystem::absolute(PathFrom(Path), PathError).c_str(), RTLD_NOW | RTLD_LOCAL); // untested: as on Windows
		if (!Handle)
		{
			ErrorText = std::string("the system could not load it (") + dlerror() + ")";
		}
		return Handle != nullptr;
	}
	st_entry_fn FLibraryFile::Entry() const
	{
		return reinterpret_cast<st_entry_fn>(dlsym(Handle, STRATA_ENTRY_SYMBOL));
	}
	FLibraryFile::~FLibraryFile()
	{
		if (Handle)
		{
			dlclose(Handle);
		}
	}

	// Linux says these things in other places of a library (its notes and segments): not read yet, so nothing is refused for it.
	std::string WeakerThanHost(const std::string&)
	{
		return std::string();
	}
#endif

	bool IsGone(const std::string& Path)
	{
		std::error_code FileError;
		return !std::filesystem::exists(PathFrom(Path), FileError);
	}

} // namespace Strata::Core
