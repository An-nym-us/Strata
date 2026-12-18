// The route entry points of the website app, reached through the generic core route hook.
#pragma once

#include <Strata/Sdk.h>

namespace Website
{

	void HandleApi(const Strata::FEnv& Env, const Strata::FRouteRequest& Request, Strata::FRouteReply& Reply) noexcept;
	void HandlePreview(const Strata::FEnv& Env, const Strata::FRouteRequest& Request, Strata::FRouteReply& Reply) noexcept;
	void HandlePreviewRedirect(const Strata::FEnv& Env, const Strata::FRouteRequest& Request, Strata::FRouteReply& Reply) noexcept;
	void HandlePublic(const Strata::FEnv& Env, const Strata::FRouteRequest& Request, Strata::FRouteReply& Reply) noexcept;

} // namespace Website
