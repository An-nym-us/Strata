// The library file of an app, as the system loads it, and what the file says of itself before any of its code runs.
#pragma once

#include "models/Definitions.h"

#include <filesystem>
#include <string>
#include <utility>

namespace Strata::Core
{

	// A library that was loaded. It goes again with this object, unless it is kept.
	class FLibraryFile
	{
	public:
		FLibraryFile() = default; // none
		FLibraryFile(FLibraryFile&& Other) noexcept
			: Handle(std::exchange(Other.Handle, nullptr))
		{
		}
		FLibraryFile& operator=(FLibraryFile&& Other) noexcept
		{
			std::swap(Handle, Other.Handle);
			return *this;
		}
		~FLibraryFile();

		// Loads a file; says why when the system does not.
		bool Open(const std::string& Path, std::string& ErrorText);
		// It stays loaded until the program ends: its code and its texts are in use.
		void KeepLoaded()
		{
			Handle = nullptr;
		}
		// The function every app has; null in a library that is no app.
		st_entry_fn Entry() const;

	private:
		void* Handle = nullptr;
	};

	// The protections this program was built with and the library was not, read from the file: "" for
	// none, and for a file that is no library, which loading it says better.
	std::string WeakerThanHost(const std::string& Path);
	// Whether a library's file is there no more.
	bool IsGone(const std::string& Path);

} // namespace Strata::Core
