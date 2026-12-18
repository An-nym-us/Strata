// What the files behind Crypto.h share.
#pragma once

#include "basics/Crypto.h"

namespace Strata::Core::Crypto
{
	// Stops what was asked: an algorithm could not be run.
	[[noreturn]] void Fail(const char* What);
} // namespace Strata::Core::Crypto
