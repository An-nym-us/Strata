// An ordinary library with no Strata entry point.
#include <Strata/Abi.h>
extern "C" STRATA_EXPORT int SomeOtherFunction(void);
extern "C" STRATA_EXPORT int SomeOtherFunction(void)
{
	return 42;
}
