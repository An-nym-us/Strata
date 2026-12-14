// Declares an existing method with a different signature.
#include <Strata/Base.h>
#include <Strata/Sdk.h>

using namespace Strata;

inline TMethod<void()> OnlyHere{"_badsig_only_here"};
inline TMethod<int64_t()> Greeting{"greeting"}; // contacts declares it as returning text

void StrataAppFiles(Strata::FApp&);
void StrataAppFiles(Strata::FApp&)
{
}
STRATA_APP()
{
	App.Extend("res.partner").Method(Greeting, [](TCall<int64_t()>&)
	{ return int64_t(1); });
}
