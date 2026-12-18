// Whether a name is a device's on Windows. See OpenFile.h.
#include "basics/OpenFile.h"

#ifdef _WIN32
#	define WIN32_LEAN_AND_MEAN
#	include <windows.h>
#endif

#include <vector>

namespace Strata::Core
{

	bool IsDeviceName(const std::filesystem::path& Path)
	{
#ifdef _WIN32
		// A device's full name is \\.\ and the device, wherever the name stood ("C:\data\con" is "\\.\con").
		const DWORD Needed = GetFullPathNameW(Path.c_str(), 0, nullptr, nullptr);
		if (Needed == 0)
		{
			return false; // untested: a name Windows cannot make whole is refused when it is opened
		}
		std::vector<wchar_t> Full(Needed);
		const DWORD Written = GetFullPathNameW(Path.c_str(), Needed, Full.data(), nullptr);
		return Written > 0 && Written < Needed && std::wstring_view(Full.data(), Written).starts_with(L"\\\\.\\");
#else
		(void)Path;
		return false;
#endif
	}

} // namespace Strata::Core
