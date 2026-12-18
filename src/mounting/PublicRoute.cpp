// The environment of a public app route (PublicRoute.h).
#include "mounting/PublicRoute.h"
#include "records/Environment.h"

#include <Strata/Sdk.h>

namespace Strata::Core
{

	Host::FEnvPtr OpenPublicRouteEnvironment()
	{
		st_id Public = 0;
		{
			const Host::FEnvPtr System = Host::NewEnv(); // access: only to find the public user's id, read by its external id
			Public = Strata::FEnv(System.get()).Ref("base.user_public", false).Id();
		}
		return Public ? Host::NewEnvAs(Public) : Host::FEnvPtr();
	}

} // namespace Strata::Core
