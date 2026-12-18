// What the model ir.secret does (ir_secret.h): seals and opens a secret with the key of src/basics/Secrets.cpp.
#include <base/models/ir_secret.h>
#include "basics/Secrets.h"

namespace Strata
{

	std::string_view FIrSecret::Seal_Implementation(std::string_view Purpose, std::string_view Text)
	{
		return Env().Hold(Core::SealSecret(Purpose, Text));
	}

	std::string_view FIrSecret::Open_Implementation(std::string_view Purpose, std::string_view Sealed)
	{
		return Env().Hold(Core::OpenSecret(Purpose, Sealed));
	}

} // namespace Strata
