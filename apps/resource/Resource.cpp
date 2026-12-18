// The resource app as a library Strata mounts: registers the models declared in Resource.h.
#include "Resource.h"

using namespace Strata;

STRATA_APP()
{
	App.Register<FResourceCalendar, FResourceCalendarAttendance, FResourceCalendarLeaves, FResourceCompany>();
}
