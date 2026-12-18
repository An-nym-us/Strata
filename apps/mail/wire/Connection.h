// The connection to a mail server is the host's own connection to another server (src/wire/ServerConnection.h), built into
// this app as well; here it gets the names mail's code knows it by.
#pragma once

#include <ServerConnection.h> // src/wire, seen by every app

namespace Mail::Wire
{
	using Strata::Network::ESafety;
	using Strata::Network::ETrouble;
	using Strata::Network::FConnection;
	using Strata::Network::FServerAddress;
	using Strata::Network::FWireError;
} // namespace Mail::Wire
