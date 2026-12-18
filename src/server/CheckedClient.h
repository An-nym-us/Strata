// A client that sends only to a server whose certificate it checks: one signed by somebody this computer trusts, or by
// whoever signed `TrustedFile`, for the very name it was asked under. Every request Strata sends outside goes so.
#pragma once

#include <httplib.h>

#include <string>

namespace Strata::Server
{
	inline void CheckServersOf(httplib::Client& Client, const std::string& TrustedFile)
	{
		// untested (always so): httplib checks both by itself; said here so that it never depends on that
		Client.enable_server_certificate_verification(true);
		Client.enable_server_hostname_verification(true);
		// untested (always so): only a server the system trusts, as Let's Encrypt or Sentry, tells the two apart
		if (!TrustedFile.empty())
		{
			Client.set_ca_cert_path(TrustedFile);
		}
	}
} // namespace Strata::Server
