// The Studio app as a library Strata mounts: its models, its process-wide block registry service,
// and the ready/install hooks that keep the singleton setting row.
#include "Studio.h"
#include "StudioBlocks.h"
#include "StudioLifecycle.h"

STRATA_APP()
{
	App.Service<Studio::FBlockRegistry>("studio.blocks", ST_SCOPE_PROCESS);
	App.OnInstall([](Strata::FEnv Env)
	{ Studio::EnsureSetting(Env); });
	App.OnReady([](Strata::FEnv Env)
	{ Studio::EnsureSetting(Env); });
	App.Register<FStudioSetting, FStudioChangeSet, FStudioDraftRevision, FStudioPreview, FStudioPublishedRevision, FStudioEntity, FStudioEvent>();
}
