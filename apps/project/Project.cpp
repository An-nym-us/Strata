// The project app as a library Strata mounts: registers the models declared in Project.h.
#include "Project.h"

using namespace Strata;

STRATA_APP()
{
	// untested: the tests have the app built in, and mount other libraries
	App.Register<FProjectTags, FProjectTaskType, FProject, FProjectTask>();
}
