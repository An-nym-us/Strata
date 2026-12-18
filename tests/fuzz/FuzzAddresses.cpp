// Fuzz target: the addresses in a header line (ParseAddresses), and the word of a provider about who signed in
// (ReadIdentity), which another server sends.
#include "Fuzz.h"

#include <mail/wire/Mime.h>
#include <mail/wire/Web.h>

STRATA_FUZZ_TARGET(Addresses)
{
	using namespace Strata;
	for (const Mail::Wire::FAddress& One : Mail::Wire::ParseAddresses(Input))
	{
		Fuzz::Expect(One.Address.find_first_of("\r\n\0<>") == std::string::npos, "an address holds what would end its line");
	}
	Mail::Wire::ReadIdentity(Input);
}
