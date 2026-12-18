// The project app as a library Strata mounts: registers the models declared in Project.h.
#include "Project.h"

using namespace Strata;

STRATA_APP()
{
	App.Register<FProjectTags, FProjectTaskType, FProject, FProjectTask>();
}
