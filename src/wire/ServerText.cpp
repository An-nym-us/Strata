// Text another server sent, in whatever character set it names, made UTF-8. See ServerConnection.h.
#ifdef _WIN32
#	ifndef NOMINMAX
#		define NOMINMAX
#	endif
#	include <windows.h>

#	include <icu.h>
#else
#	include <iconv.h>
#endif

#include "ServerConnection.h"

#include <algorithm>

namespace Strata::Network
{

#ifdef _WIN32
	std::string ToUtf8(std::string_view Bytes, const std::string& CharacterSet)
	{
		UErrorCode NoSuchSet = U_ZERO_ERROR, Wrong = U_ZERO_ERROR;
		const std::string Set = CharacterSet.empty() ? "utf-8" : CharacterSet;
		const std::string Known = ucnv_countAliases(Set.c_str(), &NoSuchSet) > 0 ? Set : "windows-1252";
		std::string Out(Bytes.size() * 4 + 16, '\0');
		ucnv_convert("UTF-8", Known.c_str(), Out.data(), static_cast<int32_t>(Out.size()), Bytes.data(), static_cast<int32_t>(Bytes.size()), &Wrong);
		std::erase(Out, '\0'); // the room that was not needed, and those in the text: some readers of one stop there
		return Out;
	}
#else
	std::string ToUtf8(std::string_view Bytes, const std::string& CharacterSet)
	{
		iconv_t Way = iconv_open("UTF-8", CharacterSet.empty() ? "UTF-8" : CharacterSet.c_str());
		Way = Way == reinterpret_cast<iconv_t>(-1) ? iconv_open("UTF-8", "WINDOWS-1252") : Way;
		std::string Out(Bytes.size() * 4 + 16, '\0');
		char* From = const_cast<char*>(Bytes.data());
		char* To = Out.data();
		size_t Left = Bytes.size(), Room = Out.size();
		while (Left > 0 && iconv(Way, &From, &Left, &To, &Room) == static_cast<size_t>(-1) && Room > 0 && Left > 0)
		{
			*To++ = '?';
			--Room;
			++From;
			--Left;
		}
		iconv_close(Way);
		Out.resize(Out.size() - Room);
		std::erase(Out, '\0'); // some readers of a text stop at one
		return Out;
	}
#endif

} // namespace Strata::Network
