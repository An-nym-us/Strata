// The mail app as a library Strata mounts: registers the models declared in Mail.h.
#include "Mail.h"

using namespace Strata;

STRATA_APP()
{
	App.Register<FMailMessage, FMailActivityType, FMailActivity, FMailThread, FMailActivityMixin, FMailNotification>();
}
