/* Strata: zlib's names, answered by miniz. */
#include "../../miniz/miniz.h"
#define deflateInit_(Stream, Level, Version, Size) mz_deflateInit((Stream), (Level))
