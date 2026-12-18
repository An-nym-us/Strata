// The mail app as a library Strata mounts: registers the models declared in Mail.h.
#include "MailIn.h"
#include "MailJobs.h"
#include "MailNotices.h"

using namespace Strata;

STRATA_APP()
{
	App.Register<FMailMessage, FMailActivityType, FMailActivity, FMailThread, FMailActivityMixin, FMailNotification, FMailJob, FMailNotice, FMailProvider, FMailPermission, FIrMailServer, FMailMailbox, FMailMail, FMailTemplate, FMailTemplateOther, FMailSettings, FMailUserSettings, FMailUsers, FMailMessageOut, FMailThreadOut, FFetchServer, FMailAliasMixin, FMailAlias, FMailReceived, FMailThreadIn>();
}
