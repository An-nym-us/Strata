// The public /site/... routes and the authenticated preview API, both rendered by the fixed C++ renderer.
#include "WebsiteRoutes.h"
#include "Website.h"
#include "WebsiteBlocks.h"
#include "WebsiteHtml.h"
#include "WebsiteSupport.h"

#include <studio/StudioLifecycle.h>

#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

namespace Website
{

	using namespace Strata;

	namespace
	{

		struct FPublishedPage
		{
			FRecordset Page, Revision;
			FJson Content;
			bool bFound = false;
		};

		// review: fable: strict CSP for public pages (no script, self styles/images, no framing) and preview framing rules.
		std::vector<std::pair<std::string, std::string>> PageHeaders(bool bPreview)
		{
			const std::string Csp = std::string("default-src 'none'; img-src 'self'; style-src 'self'; font-src 'self'; base-uri 'none'; object-src 'none'; form-action 'none'; ") +
			                        (bPreview ? "frame-ancestors 'self'" : "frame-ancestors 'none'");
			return {{"Content-Security-Policy", Csp},
			        {"Referrer-Policy", "same-origin"},
			        {"X-Frame-Options", bPreview ? "SAMEORIGIN" : "DENY"},
			        {"Cache-Control", "no-store"}};
		}

		FRecordset ActiveSite(const FEnv& PublicEnv, std::string_view Key)
		{
			return Base::Search(PublicEnv["website"], FDomain{{"key", ST_EQ, Key}, {"status", ST_EQ, "active"}}.Limit(1));
		}

		FJson RevisionContent(const FRecordset& Revision)
		{
			return ParseStoredContent(Revision.Get("content").AsStr());
		}

		// speed: every published page of the site is read and parsed to find the one at an address; an indexed published
		// address would find it at once (ROADMAP 369 needs the same column).
		FPublishedPage FindPublishedPage(const FEnv& PublicEnv, const FRecordset& Site, const std::string& RequestedPath)
		{
			FPublishedPage Out;
			const FRecordset Pages = Base::Search(PublicEnv["website.page"], FDomain{{"website_id", ST_EQ, FValue::Ref(Site.Id())}}.OrderBy("id"));
			for (uint32_t At = 0; At < Pages.Num(); ++At)
			{
				const FRecordset Page = Pages[At];
				const FRecordset Revision = Studio::LoadOne(PublicEnv, "studio.published_revision", Page.Get("current_published_revision_id").AsInt());
				if (Revision.IsEmpty())
				{
					continue;
				}
				const FJson Content = RevisionContent(Revision);
				if (PageUrlPath(Content) != RequestedPath)
				{
					continue;
				}
				Out.Page = Page;
				Out.Revision = Revision;
				Out.Content = Content;
				Out.bFound = true;
				break;
			}
			return Out;
		}

		bool SiteUsesAttachment(const FEnv& PublicEnv, const FRecordset& Site, st_id AttachmentId)
		{
			const FRecordset Pages = Base::Search(PublicEnv["website.page"], FDomain{{"website_id", ST_EQ, FValue::Ref(Site.Id())}});
			for (uint32_t At = 0; At < Pages.Num(); ++At)
			{
				const FRecordset Revision = Studio::LoadOne(PublicEnv, "studio.published_revision", Pages[At].Get("current_published_revision_id").AsInt());
				if (!Revision.IsEmpty() && ContentUsesAttachment(RevisionContent(Revision), AttachmentId))
				{
					return true;
				}
			}
			return false;
		}

		// review: fable: a public asset is served only when it belongs to an active site and a current published page names it.
		void AnswerPublicAsset(const FEnv& PublicEnv, const FRecordset& Site, st_id AttachmentId, FRouteReply& Reply)
		{
			const FRecordset Asset = Base::Search(PublicEnv["website.asset"], FDomain{{"website_id", ST_EQ, FValue::Ref(Site.Id())}, {"attachment_id", ST_EQ, FValue::Ref(AttachmentId)}}.Limit(1));
			if (Asset.IsEmpty() || !SiteUsesAttachment(PublicEnv, Site, AttachmentId))
			{
				throw FMissingError("there is no such public asset");
			}
			// access: the public reads no files; this one only after the checks above found it is a picture of this active
			// site that a page shown now names, and it is read as such, nothing else of the file record goes out.
			// review: fable: the one read past the public user's rights on a public route.
			const FRecordset File = Studio::LoadOne(PublicEnv.Sudo(), "ir.attachment", AttachmentId);
			const std::string Mime = File.IsEmpty() ? std::string() : std::string(File.Get("mimetype").AsStr());
			if (File.IsEmpty() || !File.Get("ready").AsBool() || !IsAllowedPictureMime(Mime) || File.Get("file_size").AsInt() > MostAssetBytes)
			{
				throw FMissingError("there is no such public asset");
			}
			ReplyText(Reply, 200, Mime, AttachmentBytes(File),
			          {{"Cache-Control", "no-store"}, {"Content-Security-Policy", "default-src 'none'; sandbox"}, {"Referrer-Policy", "no-referrer"}});
		}

		void AnswerPublicPage(const FEnv& PublicEnv, const FRecordset& Site, const std::string& RequestedPath, FRouteReply& Reply)
		{
			const FPublishedPage Found = FindPublishedPage(PublicEnv, Site, RequestedPath);
			if (!Found.bFound)
			{
				ReplyText(Reply, 404, "text/html; charset=utf-8", RenderNotFoundHtml(), PageHeaders(false));
				return;
			}
			ReplyText(Reply, 200, "text/html; charset=utf-8", RenderPageHtml(Found.Content, Site.Get("name").AsStr(), Site.Get("key").AsStr(), false), PageHeaders(false));
		}

		// review: fable: unauthenticated public route answers only GET for active sites, published pages and approved assets.
		void RoutePublic(const FEnv& PublicEnv, const FRouteRequest& Request, FRouteReply& Reply)
		{
			if (Request.Method != "GET")
			{
				throw FHttpRefusal(405, "use GET for a public page", "MethodNotAllowed");
			}
			const std::vector<std::string> Parts = SplitPath(Request.Path);
			if (Parts.size() < 2 || Parts[0] != "site")
			{
				throw FMissingError("there is no such public page");
			}
			if (Parts.size() == 2 && Parts[1] == "studio.css")
			{
				ReplyText(Reply, 200, "text/css; charset=utf-8", SiteStylesheet(), {{"Cache-Control", "no-store"}, {"Referrer-Policy", "no-referrer"}});
				return;
			}
			const FRecordset Site = ActiveSite(PublicEnv, Parts[1]);
			if (Site.IsEmpty())
			{
				ReplyText(Reply, 404, "text/html; charset=utf-8", RenderNotFoundHtml(), PageHeaders(false));
				return;
			}
			if (Parts.size() == 4 && Parts[2] == "assets")
			{
				const std::optional<st_id> AttachmentId = NumberOf(Parts[3]);
				if (!AttachmentId)
				{
					throw FMissingError("there is no such public asset");
				}
				AnswerPublicAsset(PublicEnv, Site, *AttachmentId, Reply);
				return;
			}
			std::string Path = "/";
			for (size_t At = 2; At < Parts.size(); ++At)
			{
				Path += (At == 2 ? "" : "/") + Parts[At];
			}
			AnswerPublicPage(PublicEnv, Site, Path, Reply);
		}

		// review: fable: a preview is for the internal people of the change set's company (a reviewer need not be an editor),
		// never a portal or public user; only of the draft that is current now, while the change set is open and the preview
		// has not expired. Anything else answers as no preview at all.
		void AnswerPreview(const FEnv& Env, st_id ChangeSetId, st_id RevisionId, FRouteReply& Reply)
		{
			const FRecordset Viewer = Env.User();
			if (Viewer.IsEmpty() || Viewer.Get("share").AsBool())
			{
				throw FMissingError("there is no such preview");
			}
			// access: Studio's rows are the Settings role's; a reviewer reads them past that only after the checks below:
			// internal, in the change set's company, the current draft of an open change set, an unexpired preview.
			const FEnv SudoEnv = Env.Sudo();
			const FRecordset ChangeSet = Studio::LoadOne(SudoEnv, "studio.change_set", ChangeSetId);
			const std::string State = ChangeSet.IsEmpty() ? std::string() : std::string(ChangeSet.Get("state").AsStr());
			if (ChangeSet.IsEmpty() || !Studio::MayUseCompany(Env, ChangeSet.Get("company_id").AsInt()) || (State != "draft" && State != "previewed") ||
			    ChangeSet.Get("current_draft_revision_id").AsInt() != RevisionId || ChangeSet.Get("entity_kind").AsStr() != std::string_view("website.page"))
			{
				throw FMissingError("there is no such preview");
			}
			const FRecordset Draft = Studio::LoadOne(SudoEnv, "studio.draft_revision", RevisionId);
			const FRecordset Preview = Draft.IsEmpty() ? FRecordset() : Studio::FindReadyPreview(SudoEnv, ChangeSetId, RevisionId, Draft.Get("digest").AsStr());
			if (Preview.IsEmpty())
			{
				throw FMissingError("there is no such preview");
			}
			const std::string_view CompiledText = Preview.Get("compiled_content").AsStr();
			const FJson Content = ParseStoredContent(CompiledText);
			const std::optional<st_id> PageId = NumberOf(ChangeSet.Get("entity_key").AsStr());
			const FRecordset Page = PageId ? Studio::LoadOne(SudoEnv, "website.page", *PageId) : FRecordset();
			if (Page.IsEmpty() || Sha256Hex(CompiledText) != Preview.Get("digest").AsStr())
			{
				throw FMissingError("there is no such preview");
			}
			const FRecordset Site = Studio::LoadOne(SudoEnv, "website", Page.Get("website_id").AsInt());
			if (Site.IsEmpty() || Site.Get("company_id").AsInt() != ChangeSet.Get("company_id").AsInt() || !CheckPageForSite(SudoEnv, Site.Id(), Content).bOk)
			{
				throw FMissingError("there is no such preview");
			}
			ReplyText(Reply, 200, "text/html; charset=utf-8", RenderPageHtml(Content, Site.Get("name").AsStr(), Site.Get("key").AsStr(), true), PageHeaders(true));
		}

	} // namespace

	// review: fable: public route entry catches all failures into safe HTML/JSON; no session is required or created.
	// Public pages carry no session and no script; only currently published pages and assets of an active site answer.
	void HandlePublic(const FEnv& Env, const FRouteRequest& Request, FRouteReply& Reply) noexcept
	{
		try
		{
			RoutePublic(Env, Request, Reply); // the public user's: active sites, published pages and their pictures only
		}
		catch (const FHttpRefusal& Refusal)
		{
			ReplyProblem(Reply, Refusal.Status, Refusal.what(), Refusal.Kind);
		}
		catch (const FError&)
		{
			ReplyText(Reply, 404, "text/html; charset=utf-8", RenderNotFoundHtml(), PageHeaders(false));
		}
		catch (const std::exception&)
		{
			ReplyText(Reply, 500, "text/html; charset=utf-8", "<!doctype html><html lang=\"en\"><head><meta charset=\"utf-8\"><title>Server error</title></head><body><p>The server could not answer.</p></body></html>", PageHeaders(false));
		}
	}

	// review: fable: preview route resolves the signed-in viewer and refuses other companies' change sets.
	// A preview resolves the viewer's session (the host did that) and answers the internal people of the change set's company.
	void HandlePreview(const FEnv& Env, const FRouteRequest& Request, FRouteReply& Reply) noexcept
	{
		try
		{
			if (Request.Method != "GET")
			{
				throw FHttpRefusal(405, "use GET for a preview", "MethodNotAllowed");
			}
			const std::vector<std::string> Parts = SplitPath(Request.Path);
			const bool bPath = (Parts.size() == 5 && Parts[0] == "api" && Parts[1] == "studio" && Parts[2] == "preview") || (Parts.size() == 4 && Parts[0] == "studio" && Parts[1] == "preview");
			const size_t At = Parts.size() == 5 ? size_t(3) : size_t(2);
			const std::optional<st_id> CsId = bPath ? NumberOf(Parts[At]) : std::nullopt;
			const std::optional<st_id> RevisionId = CsId ? NumberOf(Parts[At + 1]) : std::nullopt;
			if (!CsId || !RevisionId)
			{
				throw FMissingError("there is no such preview");
			}
			AnswerPreview(Env, *CsId, *RevisionId, Reply);
		}
		catch (const FHttpRefusal& Refusal)
		{
			ReplyProblem(Reply, Refusal.Status, Refusal.what(), Refusal.Kind);
		}
		catch (const FError&)
		{
			ReplyProblem(Reply, 404, "there is no such preview", "MissingError");
		}
		catch (const std::exception&)
		{
			ReplyProblem(Reply, 500, "the server could not answer", "ServerError");
		}
	}

	// The session cookie is scoped to /api. The human-facing preview address therefore redirects to the signed-in
	// preview API, where the browser sends the cookie; the API route checks who may view the change set.
	// review: fable: the redirect target is built only from parsed numeric ids on a fixed /api path.
	void HandlePreviewRedirect(const FEnv&, const FRouteRequest& Request, FRouteReply& Reply) noexcept
	{
		try
		{
			if (Request.Method != "GET")
			{
				throw FHttpRefusal(405, "use GET for a preview", "MethodNotAllowed");
			}
			const std::vector<std::string> Parts = SplitPath(Request.Path);
			const std::optional<st_id> CsId = Parts.size() == 4 && Parts[0] == "studio" && Parts[1] == "preview" ? NumberOf(Parts[2]) : std::nullopt;
			const std::optional<st_id> RevisionId = CsId ? NumberOf(Parts[3]) : std::nullopt;
			if (!CsId || !RevisionId)
			{
				throw FMissingError("there is no such preview");
			}
			ReplyText(Reply, 302, "text/plain; charset=utf-8", "",
			          {{"Location", "/api/studio/preview/" + std::to_string(*CsId) + "/" + std::to_string(*RevisionId)}, {"Cache-Control", "no-store"}, {"Referrer-Policy", "no-referrer"}});
		}
		catch (const FHttpRefusal& Refusal)
		{
			ReplyProblem(Reply, Refusal.Status, Refusal.what(), Refusal.Kind);
		}
		catch (const std::exception&)
		{
			ReplyProblem(Reply, 404, "there is no such preview", "MissingError");
		}
	}

} // namespace Website
