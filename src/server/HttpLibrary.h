// The HTTP library (cpp-httplib), included the way Windows' own headers need it. Only the files that speak HTTP include this.
#pragma once
#ifdef _WIN32
#	ifndef NOMINMAX
#		define NOMINMAX
#	endif
#endif
#include <httplib.h>
