// The website app as a library Strata mounts: its models, its block types registered with Studio,
// its API and public route handlers, and the removal of its attachment bytes when it is uninstalled.
#include "Website.h"
#include "WebsiteBlocks.h"
#include "WebsiteRoutes.h"

#include <base/models/ir_attachment.h>

STRATA_APP()
{
	App.OnReady([](Strata::FEnv Env)
	{ Website::RegisterSiteBlocks(Env.Service<Studio::FBlockRegistry>("studio.blocks")); });
	// review: opus: uninstall hook removes only attachments linked to this app's assets; Studio models stay.
	App.OnUninstall([](Strata::FEnv Env)
	{
		const Strata::FEnv SudoEnv = Env.Sudo();
		const Strata::FRecordset Assets = Strata::Base::Search(SudoEnv["website.asset"], Strata::FDomain());
		for (uint32_t At = 0; At < Assets.Num(); ++At)
		{
			const Strata::FRecordset File = SudoEnv["ir.attachment"].Browse({Assets[At].Get("attachment_id").AsInt()});
			if (!File.IsEmpty())
			{
				Strata::Base::Unlink(File);
			}
		}
	});
	// review: fable: registration order matters: the preview prefix is before the general Studio API prefix,
	// and /studio/preview is public only to redirect to that signed-in preview API.
	App.Route("/api/studio/preview", ST_ROUTE_USER, [](Strata::FEnv Env, const Strata::FRouteRequest& Request, Strata::FRouteReply& Reply)
	{ Website::HandlePreview(Env, Request, Reply); });
	App.Route("/api/studio", ST_ROUTE_USER, [](Strata::FEnv Env, const Strata::FRouteRequest& Request, Strata::FRouteReply& Reply)
	{ Website::HandleApi(Env, Request, Reply); });
	App.Route("/studio/preview", ST_ROUTE_PUBLIC, [](Strata::FEnv Env, const Strata::FRouteRequest& Request, Strata::FRouteReply& Reply)
	{ Website::HandlePreviewRedirect(Env, Request, Reply); });
	App.Route("/site", ST_ROUTE_PUBLIC, [](Strata::FEnv Env, const Strata::FRouteRequest& Request, Strata::FRouteReply& Reply)
	{ Website::HandlePublic(Env, Request, Reply); });
	App.Register<FWebsite, FWebsitePage, FWebsiteAsset>();
}
