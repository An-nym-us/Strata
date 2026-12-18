// The /api/studio/... routes the website screens call: catalog, sites, assets, change sets,
// preview, publication, rollback and history. Every change is checked and performed by Studio's models/services.
#include "WebsiteRoutes.h"
#include "Website.h"
#include "WebsiteBlocks.h"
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

		using Studio::IsCleanText;
		using Studio::NormalizeKey;
		using Studio::NormalizeUrlPath;
		using Studio::TrimText;

		struct FChangeParts
		{
			FRecordset ChangeSet, Draft, Page, Site;
			FJson Content;
		};

		void UpdatePage(const FEnv& SudoEnv, const FRecordset& Page, const FJson& Content, st_id ChangeSetId, int64_t DraftRevisionId)
		{
			Base::Write(Page, SudoEnv.Vals({{"name", PageName(Content)}, {"url_path", PageUrlPath(Content)}, {"status", "draft"}, {"active_change_set_id", FValue::Ref(ChangeSetId)}, {"current_draft_revision_id", DraftRevisionId}}));
		}

		void MarkPagePreviewed(const FEnv& SudoEnv, const FRecordset& Page, const FJson& Content, st_id ChangeSetId, int64_t DraftRevisionId)
		{
			Base::Write(Page, SudoEnv.Vals({{"name", PageName(Content)}, {"url_path", PageUrlPath(Content)}, {"status", "previewed"}, {"active_change_set_id", FValue::Ref(ChangeSetId)}, {"current_draft_revision_id", DraftRevisionId}}));
		}

		void MarkPagePublished(const FEnv& SudoEnv, const FRecordset& Page, const FJson& Content, int64_t PublishedRevisionId, int64_t DraftRevisionId)
		{
			Base::Write(Page, SudoEnv.Vals({{"name", PageName(Content)}, {"url_path", PageUrlPath(Content)}, {"status", "published"}, {"current_published_revision_id", PublishedRevisionId}, {"current_draft_revision_id", DraftRevisionId}, {"active_change_set_id", FValue()}}));
		}

		FChangeParts LoadChangeParts(const FEnv& SudoEnv, st_id ChangeSetId)
		{
			FChangeParts Out;
			Out.ChangeSet = Studio::LoadOne(SudoEnv, "studio.change_set", ChangeSetId);
			if (Out.ChangeSet.IsEmpty())
			{
				throw FMissingError("there is no such change set");
			}
			Out.Draft = Studio::LoadOne(SudoEnv, "studio.draft_revision", Out.ChangeSet.Get("current_draft_revision_id").AsInt());
			if (Out.Draft.IsEmpty())
			{
				throw FError("the change set has no current draft revision");
			}
			Out.Content = ParseStoredContent(Out.Draft.Get("content").AsStr());
			const std::optional<st_id> PageId = NumberOf(Out.ChangeSet.Get("entity_key").AsStr());
			const bool bPage = Out.ChangeSet.Get("entity_kind").AsStr() == std::string_view("website.page"); // another app's change sets are not pages
			Out.Page = PageId && bPage ? Studio::LoadOne(SudoEnv, "website.page", *PageId) : FRecordset();
			if (Out.Page.IsEmpty())
			{
				throw FError("the change set target is missing");
			}
			Out.Site = Studio::LoadOne(SudoEnv, "website", Out.Page.Get("website_id").AsInt());
			if (Out.Site.IsEmpty() || Out.Site.Get("company_id").AsInt() != Out.ChangeSet.Get("company_id").AsInt())
			{
				throw FError("the page's website is missing");
			}
			return Out;
		}

		bool HasPublishedPage(const FRecordset& Page)
		{
			return Page.Get("current_published_revision_id").AsInt() != 0;
		}

		std::string PublicUrlOf(const FEnv& SudoEnv, const FRecordset& Page, const FRecordset& Site)
		{
			if (!HasPublishedPage(Page))
			{
				return {};
			}
			const FRecordset Published = Studio::LoadOne(SudoEnv, "studio.published_revision", Page.Get("current_published_revision_id").AsInt());
			if (Published.IsEmpty())
			{
				return {};
			}
			const FJson Content = ParseStoredContent(Published.Get("content").AsStr());
			return PublicPath(Site.Get("key").AsStr(), PageUrlPath(Content));
		}

		FJson NullableId(st_id Id)
		{
			return Id > 0 ? FJson(Id) : FJson();
		}

		FJson PageSummaryJson(const FEnv& SudoEnv, const FRecordset& Page, const FRecordset& Site)
		{
			const st_id ActiveId = Page.Get("active_change_set_id").AsInt();
			FRecordset ChangeSet = ActiveId ? Studio::LoadOne(SudoEnv, "studio.change_set", ActiveId) : FRecordset();
			const std::string State = ChangeSet.IsEmpty() ? std::string("published") : std::string(ChangeSet.Get("state").AsStr());
			const bool bOpen = !ChangeSet.IsEmpty() && (State == "draft" || State == "previewed");
			FRecordset Source;
			if (bOpen)
			{
				Source = Studio::LoadOne(SudoEnv, "studio.draft_revision", ChangeSet.Get("current_draft_revision_id").AsInt());
			}
			else
			{
				Source = Studio::LoadOne(SudoEnv, "studio.published_revision", Page.Get("current_published_revision_id").AsInt());
			}
			const FJson Content = Source.IsEmpty() ? FJson::object() : ParseStoredContent(Source.Get("content").AsStr());
			FJson Out = FJson::object();
			Out["id"] = Page.Id();
			Out["key"] = std::string(Page.Get("key").AsStr());
			Out["name"] = PageName(Content);
			Out["url_path"] = PageUrlPath(Content);
			Out["title"] = PageTitle(Content);
			Out["status"] = bOpen ? State : "published";
			Out["change_set_id"] = bOpen ? FJson(ChangeSet.Id()) : FJson();
			Out["draft_revision_id"] = bOpen ? FJson(Source.Id()) : FJson();
			Out["digest"] = Source.IsEmpty() ? FJson() : FJson(std::string(Source.Get("digest").AsStr()));
			Out["preview_url"] = bOpen && State == "previewed" ? FJson("/api/studio/preview/" + std::to_string(ChangeSet.Id()) + "/" + std::to_string(Source.Id())) : FJson();
			const std::string Public = bOpen ? PublicUrlOf(SudoEnv, Page, Site) : PublicUrlOf(SudoEnv, Page, Site);
			Out["public_url"] = Public.empty() ? FJson() : FJson(Public);
			Out["published_revision_id"] = NullableId(Page.Get("current_published_revision_id").AsInt());
			return Out;
		}

		FJson SiteJson(const FEnv& SudoEnv, const FRecordset& Site, bool bPages)
		{
			FJson Out = FJson::object();
			Out["id"] = Site.Id();
			Out["name"] = std::string(Site.Get("name").AsStr());
			Out["key"] = std::string(Site.Get("key").AsStr());
			Out["company_id"] = Site.Get("company_id").AsInt();
			Out["status"] = std::string(Site.Get("status").AsStr());
			Out["pages"] = FJson::array();
			if (bPages)
			{
				const FRecordset Pages = Base::Search(SudoEnv["website.page"], FDomain{{"website_id", ST_EQ, FValue::Ref(Site.Id())}}.OrderBy("url_path, id"));
				for (uint32_t At = 0; At < Pages.Num(); ++At)
				{
					Out["pages"].push_back(PageSummaryJson(SudoEnv, Pages[At], Site));
				}
			}
			return Out;
		}

		FJson AssetJson(const FRecordset& Asset)
		{
			FJson Out = FJson::object();
			Out["id"] = Asset.Id();
			Out["site_id"] = Asset.Get("website_id").AsInt();
			Out["attachment_id"] = Asset.Get("attachment_id").AsInt();
			Out["name"] = std::string(Asset.Get("name").AsStr());
			Out["alt"] = std::string(Asset.Get("alt").AsStr());
			Out["size"] = Asset.Get("file_size").AsInt();
			Out["url"] = "/api/studio/sites/" + std::to_string(Asset.Get("website_id").AsInt()) + "/assets/" + std::to_string(Asset.Get("attachment_id").AsInt());
			return Out;
		}

		FRecordset LoadEditableSite(const FEnv& Env, const FEnv& SudoEnv, st_id SiteId)
		{
			const FRecordset Site = Studio::LoadOne(SudoEnv, "website", SiteId);
			if (Site.IsEmpty() || !Studio::MayUseCompany(Env, Site.Get("company_id").AsInt()))
			{
				throw FMissingError("there is no such website");
			}
			return Site;
		}

		FRecordset LoadVisibleChangeSet(const FEnv& Env, const FEnv& SudoEnv, st_id ChangeSetId)
		{
			const FRecordset ChangeSet = Studio::LoadOne(SudoEnv, "studio.change_set", ChangeSetId);
			if (ChangeSet.IsEmpty() || !Studio::MayUseCompany(Env, ChangeSet.Get("company_id").AsInt()))
			{
				throw FMissingError("there is no such change set");
			}
			return ChangeSet;
		}

		FJson ChangeSetJson(const FEnv& SudoEnv, st_id ChangeSetId)
		{
			const FChangeParts Parts = LoadChangeParts(SudoEnv, ChangeSetId);
			const FJson& Content = Parts.Content;
			const std::string State(Parts.ChangeSet.Get("state").AsStr());
			const bool bPreviewed = State == "previewed" && Parts.ChangeSet.Get("preview_revision_id").AsInt() == Parts.Draft.Id() &&
			                        !Studio::FindReadyPreview(SudoEnv, Parts.ChangeSet.Id(), Parts.Draft.Id(), Parts.Draft.Get("digest").AsStr()).IsEmpty();
			FJson Out = FJson::object();
			Out["id"] = Parts.ChangeSet.Id();
			Out["state"] = State;
			Out["page_id"] = Parts.Page.Id();
			Out["site_id"] = Parts.Site.Id();
			Out["site_key"] = std::string(Parts.Site.Get("key").AsStr());
			Out["site_name"] = std::string(Parts.Site.Get("name").AsStr());
			Out["page_key"] = std::string(Parts.Page.Get("key").AsStr());
			Out["page_name"] = PageName(Content);
			Out["url_path"] = PageUrlPath(Content);
			Out["title"] = PageTitle(Content);
			Out["draft_revision_id"] = Parts.Draft.Id();
			Out["draft_number"] = Parts.Draft.Get("number").AsInt();
			Out["digest"] = std::string(Parts.Draft.Get("digest").AsStr());
			Out["content"] = Content;
			Out["preview_url"] = bPreviewed ? FJson("/api/studio/preview/" + std::to_string(Parts.ChangeSet.Id()) + "/" + std::to_string(Parts.Draft.Id())) : FJson();
			Out["preview_ready"] = bPreviewed;
			Out["can_publish"] = bPreviewed;
			Out["published_revision_id"] = NullableId(Parts.ChangeSet.Get("published_revision_id").AsInt());
			const std::string Public = PublicUrlOf(SudoEnv, Parts.Page, Parts.Site);
			Out["public_url"] = Public.empty() ? FJson() : FJson(Public);
			return Out;
		}

		FJson CatalogCompanies(const FEnv& Env, const FEnv& SudoEnv)
		{
			FJson Out = FJson::array();
			for (const st_id Id : Studio::AllowedCompanies(Env))
			{
				const FRecordset Company = SudoEnv["res.company"].Browse({Id});
				if (!Company.IsEmpty())
				{
					Out.push_back(FJson{{"id", Id}, {"name", std::string(Company.Get("name").AsStr())}});
				}
			}
			return Out;
		}

		FJson CatalogSites(const FEnv& Env, const FEnv& SudoEnv)
		{
			const std::vector<st_id> Allowed = Studio::AllowedCompanies(Env);
			FJson Out = FJson::array();
			if (Allowed.empty())
			{
				return Out;
			}
			const FRecordset Sites = Base::Search(SudoEnv["website"], FDomain{{"company_id", ST_IN, FValue::Ids(Allowed)}}.OrderBy("id"));
			for (uint32_t At = 0; At < Sites.Num(); ++At)
			{
				Out.push_back(SiteJson(SudoEnv, Sites[At], true));
			}
			return Out;
		}

		FJson CatalogAssets(const FEnv& Env, const FEnv& SudoEnv)
		{
			const std::vector<st_id> Allowed = Studio::AllowedCompanies(Env);
			FJson Out = FJson::array();
			if (Allowed.empty())
			{
				return Out;
			}
			const FRecordset Sites = Base::Search(SudoEnv["website"], FDomain{{"company_id", ST_IN, FValue::Ids(Allowed)}});
			const std::vector<st_id> SiteIds = Sites.Ids();
			if (SiteIds.empty())
			{
				return Out;
			}
			const FRecordset Assets = Base::Search(SudoEnv["website.asset"], FDomain{{"website_id", ST_IN, FValue::Ids(SiteIds)}}.OrderBy("id"));
			for (uint32_t At = 0; At < Assets.Num(); ++At)
			{
				Out.push_back(AssetJson(Assets[At]));
			}
			return Out;
		}

		FJson CatalogJson(const FEnv& Env)
		{
			const FEnv SudoEnv = Env.Sudo();
			FJson Limits = FJson::object();
			Limits["tree_bytes"] = Studio::MostTreeBytes;
			Limits["nodes"] = Studio::MostBlockNodes;
			Limits["depth"] = Studio::MostBlockDepth;
			Limits["children"] = Studio::MostSlotChildren;
			Limits["rich_text_nodes"] = Studio::MostRichTextNodes;
			Limits["text_bytes"] = Studio::MostTextBytes;
			Limits["link_chars"] = Studio::MostLinkChars;
			FJson Blocks = FJson::array();
			const auto Types = SudoEnv.Service<Studio::FBlockRegistry>("studio.blocks").All();
			for (const Studio::FBlockTypeDef& Definition : *Types)
			{
				Blocks.push_back(FJson{{"name", Definition.Name}, {"version", Definition.Version}});
			}
			return FJson{{"companies", CatalogCompanies(Env, SudoEnv)}, {"sites", CatalogSites(Env, SudoEnv)}, {"assets", CatalogAssets(Env, SudoEnv)}, {"block_types", Blocks}, {"limits", Limits}};
		}

		void AnswerCatalog(const FEnv& Env, FRouteReply& Reply)
		{
			ReplyJson(Reply, 200, CatalogJson(Env));
		}

		void AnswerCreateSite(const FEnv& Env, const FRouteRequest& Request, FRouteReply& Reply)
		{
			const FJson Body = ParseObject(Request);
			CheckKeys(Body, {"company_id", "name", "key"}, "creating a site");
			const st_id CompanyId = RequireInt(Body, "company_id", "creating a site");
			const std::string Name = TrimText(RequireText(Body, "name", "creating a site"));
			const std::optional<std::string> Key = NormalizeKey(RequireText(Body, "key", "creating a site"), Studio::MostSiteKeyChars);
			if (Name.empty() || Name.size() > Studio::MostNameChars || !IsCleanText(Name) || !Key)
			{
				throw FValidationError("a site needs a clean name and a key of lower-case letters, digits and hyphens");
			}
			Studio::RequireMayUseCompany(Env, CompanyId);
			const FEnv SudoEnv = Env.Sudo();
			if (SudoEnv["res.company"].Browse({CompanyId}).IsEmpty())
			{
				throw FMissingError("there is no such company");
			}
			if (!Base::Search(SudoEnv["website"], FDomain{{"key", ST_EQ, *Key}}.Limit(1)).IsEmpty())
			{
				throw FError("conflict: this website key is already used");
			}
			const FRecordset Site = Base::Create(SudoEnv["website"], SudoEnv.Vals({{"name", Name}, {"key", *Key}, {"company_id", FValue::Ref(CompanyId)}, {"status", "active"}}));
			ReplyJson(Reply, 200, SiteJson(SudoEnv, Site, true));
		}

		// review: fable: asset link requires the Settings editor's own uploaded raster, bounded size, ready bytes and a valid site.
		void AnswerCreateAsset(const FEnv& Env, const FRouteRequest& Request, st_id SiteId, FRouteReply& Reply)
		{
			const FJson Body = ParseObject(Request);
			CheckKeys(Body, {"attachment_id", "name", "alt"}, "adding an asset");
			const st_id AttachmentId = RequireInt(Body, "attachment_id", "adding an asset");
			const std::string Alt = Body.contains("alt") ? RequireText(Body, "alt", "adding an asset") : std::string();
			const FEnv SudoEnv = Env.Sudo();
			const FRecordset Site = LoadEditableSite(Env, SudoEnv, SiteId);
			// access: a file is the editor's own upload, not yet attached to anything, before anything else of it is looked at
			// or told: someone else's file answers as no file at all.
			const FRecordset File = Studio::LoadOne(SudoEnv, "ir.attachment", AttachmentId);
			if (File.IsEmpty() || !File.Get("res_model").IsNull() || File.Get("create_uid").AsInt() != Env.Uid())
			{
				throw FMissingError("there is no such ready raster image");
			}
			if (!File.Get("ready").AsBool() || !IsAllowedPictureMime(File.Get("mimetype").AsStr()))
			{
				throw FMissingError("there is no such ready raster image");
			}
			const std::string Name = Body.contains("name") ? TrimText(RequireText(Body, "name", "adding an asset")) : TrimText(std::string(File.Get("name").AsStr()));
			if (Name.empty() || Name.size() > Studio::MostAssetNameChars || !IsCleanText(Name) || Alt.size() > Studio::MostAltChars || !IsCleanText(Alt) || File.Get("file_size").AsInt() > MostAssetBytes)
			{
				throw FValidationError("an asset needs a clean name, clean alt text and is a raster image within the size limit");
			}
			const FRecordset Asset = Base::Create(SudoEnv["website.asset"], SudoEnv.Vals({{"website_id", FValue::Ref(Site.Id())}, {"attachment_id", FValue::Ref(AttachmentId)}, {"name", Name}, {"alt", Alt}, {"mimetype", std::string_view(File.Get("mimetype").AsStr())}, {"file_size", File.Get("file_size").AsInt()}}));
			Base::Write(File, SudoEnv.Vals({{"res_model", "website.asset"}, {"res_field", "attachment_id"}, {"res_id", Asset.Id()}}));
			ReplyJson(Reply, 200, AssetJson(Asset));
		}

		// review: fable: editor asset reads require Settings and the site's company.
		void AnswerReadAsset(const FEnv& Env, st_id SiteId, st_id AttachmentId, FRouteReply& Reply)
		{
			const FEnv SudoEnv = Env.Sudo();
			LoadEditableSite(Env, SudoEnv, SiteId);
			const FRecordset Asset = Base::Search(SudoEnv["website.asset"], FDomain{{"website_id", ST_EQ, FValue::Ref(SiteId)}, {"attachment_id", ST_EQ, FValue::Ref(AttachmentId)}}.Limit(1));
			if (Asset.IsEmpty())
			{
				throw FMissingError("there is no such asset on this site");
			}
			const FRecordset File = Studio::LoadOne(SudoEnv, "ir.attachment", AttachmentId);
			const std::string Mime(File.Get("mimetype").AsStr());
			if (File.IsEmpty() || !File.Get("ready").AsBool() || !IsAllowedPictureMime(Mime))
			{
				throw FMissingError("there is no such image");
			}
			ReplyText(Reply, 200, Mime, AttachmentBytes(File), {{"Cache-Control", "private, no-cache"}, {"Content-Security-Policy", "default-src 'none'; sandbox"}});
		}

		FJson DefaultPageContent(const std::string& Name, const std::string& UrlPath, const std::string& Title)
		{
			FJson Root = FJson::object();
			Root["id"] = Studio::NewNodeId();
			Root["type"] = "site.page";
			Root["version"] = 1;
			Root["props"] = FJson{{"title", Title}, {"width", "wide"}};
			Root["slots"] = FJson{{"body", FJson::array()}};
			FJson Tree = FJson{{"format", "strata.blocks"}, {"formatVersion", 1}, {"root", Root}};
			return FJson{{"format", "strata.page"}, {"formatVersion", 1}, {"name", Name}, {"url_path", UrlPath}, {"tree", Tree}};
		}

		std::string PageKeyFor(const FJson& Body, const std::string& UrlPath)
		{
			if (Body.contains("key"))
			{
				const std::optional<std::string> Given = NormalizeKey(RequireText(Body, "key", "creating a page"), Studio::MostPageKeyChars);
				if (!Given)
				{
					throw FValidationError("a page key is lower-case letters, digits and hyphens");
				}
				return *Given;
			}
			std::string Key = UrlPath == "/" ? "home" : UrlPath.substr(1);
			std::replace(Key.begin(), Key.end(), '/', '-');
			const std::optional<std::string> Given = NormalizeKey(Key, Studio::MostPageKeyChars);
			if (!Given)
			{
				throw FValidationError("give a page key of lower-case letters, digits and hyphens");
			}
			return *Given;
		}

		void RequirePagePathFree(const FEnv& SudoEnv, st_id SiteId, const std::string& Key, const std::string& UrlPath, st_id ExcludeId)
		{
			const FRecordset ByKey = Base::Search(SudoEnv["website.page"], FDomain{{"website_id", ST_EQ, FValue::Ref(SiteId)}, {"key", ST_EQ, Key}}.Limit(1));
			if (!ByKey.IsEmpty() && ByKey.Id() != ExcludeId)
			{
				throw FError("conflict: this page key is taken on this website");
			}
			const FRecordset ByPath = Base::Search(SudoEnv["website.page"], FDomain{{"website_id", ST_EQ, FValue::Ref(SiteId)}, {"language", ST_EQ, "en"}, {"url_path", ST_EQ, UrlPath}}.Limit(1));
			if (!ByPath.IsEmpty() && ByPath.Id() != ExcludeId)
			{
				throw FError("conflict: this page address is taken on this website");
			}
		}

		FRecordset CreatePageRecord(const FEnv& SudoEnv, const FRecordset& Site, const FJson& Body, FJson& OutContent)
		{
			std::string Key;
			if (Body.contains("content"))
			{
				CheckKeys(Body, {"site_id", "key", "content"}, "creating a page");
				if (!Body["content"].is_object())
				{
					throw FValidationError("page content must be a JSON object");
				}
				OutContent = CanonicalPageContent(Body["content"]);
				RequireValidPage(SudoEnv, Site.Id(), OutContent);
				Key = PageKeyFor(Body, PageUrlPath(OutContent));
			}
			else
			{
				CheckKeys(Body, {"site_id", "name", "url_path", "title", "key"}, "creating a page");
				const std::string Name = TrimText(RequireText(Body, "name", "creating a page"));
				const std::optional<std::string> Path = NormalizeUrlPath(RequireText(Body, "url_path", "creating a page"));
				const std::string Title = TrimText(RequireText(Body, "title", "creating a page"));
				if (!Path)
				{
					throw FValidationError("a page URL path is lower-case segments separated by /");
				}
				OutContent = DefaultPageContent(Name, *Path, Title);
				RequireValidPage(SudoEnv, Site.Id(), OutContent);
				Key = PageKeyFor(Body, *Path);
			}
			const std::string Name = PageName(OutContent);
			const std::string UrlPath = PageUrlPath(OutContent);
			RequirePagePathFree(SudoEnv, Site.Id(), Key, UrlPath, 0);
			return Base::Create(SudoEnv["website.page"], SudoEnv.Vals({{"website_id", FValue::Ref(Site.Id())}, {"name", Name}, {"key", Key}, {"url_path", UrlPath}, {"language", "en"}, {"is_home", UrlPath == "/"}, {"status", "draft"}}));
		}

		FJson CreatePageRoute(const FEnv& Env, const FEnv& SudoEnv, const FJson& Body)
		{
			const st_id SiteId = RequireInt(Body, "site_id", "creating a page");
			const FRecordset Site = LoadEditableSite(Env, SudoEnv, SiteId);
			FJson Content;
			const FRecordset Page = CreatePageRecord(SudoEnv, Site, Body, Content);
			const FRecordset ChangeSet = Studio::CreateChangeSet(Env, "New page " + PageName(Content), "", Site.Get("company_id").AsInt(), "website.page", std::to_string(Page.Id()), Studio::DumpJson(Content), 0);
			UpdatePage(SudoEnv, Page, Content, ChangeSet.Id(), ChangeSet.Get("current_draft_revision_id").AsInt());
			return ChangeSetJson(SudoEnv, ChangeSet.Id());
		}

		FJson EditPageRoute(const FEnv& Env, const FEnv& SudoEnv, st_id PageId)
		{
			const FRecordset Page = Studio::LoadOne(SudoEnv, "website.page", PageId);
			const FRecordset Site = Page.IsEmpty() ? FRecordset() : Studio::LoadOne(SudoEnv, "website", Page.Get("website_id").AsInt());
			if (Page.IsEmpty() || Site.IsEmpty() || !Studio::MayUseCompany(Env, Site.Get("company_id").AsInt()))
			{
				throw FMissingError("there is no such page");
			}
			const FRecordset Published = Studio::LoadOne(SudoEnv, "studio.published_revision", Page.Get("current_published_revision_id").AsInt());
			if (Published.IsEmpty())
			{
				throw FError("conflict: this page has no published revision to edit yet");
			}
			const FJson Content = ParseStoredContent(Published.Get("content").AsStr());
			RequireValidPage(SudoEnv, Site.Id(), Content);
			const FRecordset ChangeSet = Studio::CreateChangeSet(Env, "Edit " + PageName(Content), "", Site.Get("company_id").AsInt(), "website.page", std::to_string(Page.Id()),
			                                                     Published.Get("content").AsStr(), Published.Id());
			UpdatePage(SudoEnv, Page, Content, ChangeSet.Id(), ChangeSet.Get("current_draft_revision_id").AsInt());
			return ChangeSetJson(SudoEnv, ChangeSet.Id());
		}

		void AnswerCreateChangeSet(const FEnv& Env, const FRouteRequest& Request, FRouteReply& Reply)
		{
			const FJson Body = ParseObject(Request);
			const FEnv SudoEnv = Env.Sudo();
			FJson Out;
			if (Body.contains("page_id"))
			{
				CheckKeys(Body, {"page_id"}, "starting a draft of a page");
				Out = EditPageRoute(Env, SudoEnv, RequireInt(Body, "page_id", "starting a draft of a page"));
			}
			else
			{
				Out = CreatePageRoute(Env, SudoEnv, Body);
			}
			ReplyJson(Reply, 200, Out);
		}

		void AnswerGetChangeSet(const FEnv& Env, st_id ChangeSetId, FRouteReply& Reply)
		{
			const FEnv SudoEnv = Env.Sudo();
			LoadVisibleChangeSet(Env, SudoEnv, ChangeSetId);
			ReplyJson(Reply, 200, ChangeSetJson(SudoEnv, ChangeSetId));
		}

		// review: fable: stores only after Studio's serialized digest check; validation runs before commit and rolls back on refusal.
		void AnswerSave(const FEnv& Env, const FRouteRequest& Request, st_id ChangeSetId, FRouteReply& Reply)
		{
			const FJson Body = ParseObject(Request);
			CheckKeys(Body, {"expected_digest", "content"}, "saving a draft");
			const std::string Expected = RequireText(Body, "expected_digest", "saving a draft");
			if (!Body.contains("content") || !Body["content"].is_object())
			{
				throw FValidationError("saving a draft needs content as a JSON object");
			}
			const FJson Content = CanonicalPageContent(Body["content"]);
			const std::string Canonical = Studio::DumpJson(Content);
			Studio::AppendDraft(Env, ChangeSetId, Expected, Canonical);
			const FEnv SudoEnv = Env.Sudo();
			const FChangeParts Parts = LoadChangeParts(SudoEnv, ChangeSetId);
			RequireValidPage(SudoEnv, Parts.Site.Id(), Parts.Content);
			UpdatePage(SudoEnv, Parts.Page, Parts.Content, ChangeSetId, Parts.Draft.Id());
			ReplyJson(Reply, 200, ChangeSetJson(SudoEnv, ChangeSetId));
		}

		void AnswerPreview(const FEnv& Env, const FRouteRequest& Request, st_id ChangeSetId, FRouteReply& Reply)
		{
			const FJson Body = ParseObject(Request, true);
			CheckKeys(Body, {}, "previewing a change set");
			Studio::PreviewChangeSet(Env, ChangeSetId);
			const FEnv SudoEnv = Env.Sudo();
			const FChangeParts Parts = LoadChangeParts(SudoEnv, ChangeSetId);
			RequireValidPage(SudoEnv, Parts.Site.Id(), Parts.Content);
			MarkPagePreviewed(SudoEnv, Parts.Page, Parts.Content, ChangeSetId, Parts.Draft.Id());
			ReplyJson(Reply, 200, ChangeSetJson(SudoEnv, ChangeSetId));
		}

		// review: fable: publish runs in Studio's serialized transaction, revalidates stored content, then updates page pointers in the same transaction.
		void AnswerPublish(const FEnv& Env, const FRouteRequest& Request, st_id ChangeSetId, FRouteReply& Reply)
		{
			const FJson Body = ParseObject(Request, true);
			CheckKeys(Body, {"expected_digest"}, "publishing a change set");
			const std::string Expected = Body.contains("expected_digest") ? RequireText(Body, "expected_digest", "publishing a change set") : std::string();
			const FRecordset Published = Studio::PublishChangeSet(Env, ChangeSetId, Expected);
			const st_id RealId = Published.Get("change_set_id").AsInt();
			const FEnv SudoEnv = Env.Sudo();
			const FChangeParts Parts = LoadChangeParts(SudoEnv, RealId);
			RequireValidPage(SudoEnv, Parts.Site.Id(), Parts.Content);
			MarkPagePublished(SudoEnv, Parts.Page, Parts.Content, Published.Id(), Parts.Draft.Id());
			ReplyJson(Reply, 200, ChangeSetJson(SudoEnv, RealId));
		}

		// review: fable: rollback checks the revision belongs to the named page and updates page pointers in one transaction.
		void AnswerRollback(const FEnv& Env, const FRouteRequest& Request, FRouteReply& Reply)
		{
			const FJson Body = ParseObject(Request);
			CheckKeys(Body, {"page_id", "revision_id"}, "rolling back a page");
			const st_id PageId = RequireInt(Body, "page_id", "rolling back a page");
			const st_id RevisionId = RequireInt(Body, "revision_id", "rolling back a page");
			const FRecordset Published = Studio::RollbackPublishedRevision(Env, RevisionId);
			if (std::string(Published.Get("entity_kind").AsStr()) != "website.page" || std::string(Published.Get("entity_key").AsStr()) != std::to_string(PageId))
			{
				throw FMissingError("that revision does not belong to this page");
			}
			const FEnv SudoEnv = Env.Sudo();
			const st_id CsId = Published.Get("change_set_id").AsInt();
			const FChangeParts Parts = LoadChangeParts(SudoEnv, CsId);
			RequireValidPage(SudoEnv, Parts.Site.Id(), Parts.Content);
			MarkPagePublished(SudoEnv, Parts.Page, Parts.Content, Published.Id(), Parts.Draft.Id());
			FJson Out = FJson::object();
			Out["page_id"] = Parts.Page.Id();
			Out["revision_id"] = Published.Id();
			Out["number"] = Published.Get("number").AsInt();
			Out["current_revision_id"] = Published.Id();
			Out["public_url"] = PublicPath(Parts.Site.Get("key").AsStr(), PageUrlPath(Parts.Content));
			Out["state"] = "published";
			ReplyJson(Reply, 200, Out);
		}

		void AnswerHistory(const FEnv& Env, st_id PageId, FRouteReply& Reply)
		{
			const FEnv SudoEnv = Env.Sudo();
			const FRecordset Page = Studio::LoadOne(SudoEnv, "website.page", PageId);
			const FRecordset Site = Page.IsEmpty() ? FRecordset() : Studio::LoadOne(SudoEnv, "website", Page.Get("website_id").AsInt());
			if (Page.IsEmpty() || Site.IsEmpty() || !Studio::MayUseCompany(Env, Site.Get("company_id").AsInt()))
			{
				throw FMissingError("there is no such page");
			}
			const FRecordset Revisions = Base::Search(SudoEnv["studio.published_revision"], FDomain{{"entity_kind", ST_EQ, "website.page"}, {"entity_key", ST_EQ, std::to_string(PageId)}}.OrderBy("number asc"));
			FJson Out = FJson::object();
			Out["page_id"] = Page.Id();
			Out["site_id"] = Site.Id();
			Out["site_key"] = std::string(Site.Get("key").AsStr());
			Out["current_revision_id"] = Page.Get("current_published_revision_id").AsInt();
			Out["revisions"] = FJson::array();
			for (uint32_t At = 0; At < Revisions.Num(); ++At)
			{
				const FRecordset& Rev = Revisions[At];
				const FJson Content = ParseStoredContent(Rev.Get("content").AsStr());
				Out["revisions"].push_back(FJson{{"id", Rev.Id()},
				                                 {"number", Rev.Get("number").AsInt()},
				                                 {"parent_revision_id", Rev.Get("parent_revision_id").AsInt()},
				                                 {"origin_draft_revision_id", Rev.Get("origin_draft_revision_id").AsInt()},
				                                 {"change_set_id", Rev.Get("change_set_id").AsInt()},
				                                 {"schema_version", Rev.Get("schema_version").AsInt()},
				                                 {"digest", std::string(Rev.Get("digest").AsStr())},
				                                 {"published_by", Rev.Get("published_by").AsInt()},
				                                 {"published_at", Rev.Get("published_at").AsDatetime().ToString()},
				                                 {"title", PageTitle(Content)},
				                                 {"name", PageName(Content)},
				                                 {"url_path", PageUrlPath(Content)},
				                                 {"is_current", Rev.Id() == Page.Get("current_published_revision_id").AsInt()}});
			}
			ReplyJson(Reply, 200, Out);
		}

		bool RouteSites(const FEnv& Env, const FRouteRequest& Request, const std::vector<std::string>& Parts, FRouteReply& Reply)
		{
			if (Parts.size() == 3 && Request.Method == "POST")
			{
				AnswerCreateSite(Env, Request, Reply);
				return true;
			}
			if (Parts.size() < 5 || Parts[4] != "assets")
			{
				return false;
			}
			const std::optional<st_id> SiteId = NumberOf(Parts[3]);
			if (!SiteId)
			{
				throw FMissingError("there is no such website");
			}
			if (Parts.size() == 5 && Request.Method == "POST")
			{
				AnswerCreateAsset(Env, Request, *SiteId, Reply);
				return true;
			}
			const std::optional<st_id> AttachmentId = Parts.size() == 6 ? NumberOf(Parts[5]) : std::nullopt;
			if (Parts.size() == 6 && Request.Method == "GET" && AttachmentId)
			{
				AnswerReadAsset(Env, *SiteId, *AttachmentId, Reply);
				return true;
			}
			return false;
		}

		bool RouteChangeSets(const FEnv& Env, const FRouteRequest& Request, const std::vector<std::string>& Parts, FRouteReply& Reply)
		{
			if (Parts.size() == 3 && Request.Method == "POST")
			{
				AnswerCreateChangeSet(Env, Request, Reply);
				return true;
			}
			const std::optional<st_id> Id = Parts.size() >= 4 ? NumberOf(Parts[3]) : std::nullopt;
			if (Id && Parts.size() == 4 && Request.Method == "GET")
			{
				AnswerGetChangeSet(Env, *Id, Reply);
				return true;
			}
			if (!Id || Parts.size() != 5 || Request.Method != "POST")
			{
				return false;
			}
			if (Parts[4] == "save")
			{
				AnswerSave(Env, Request, *Id, Reply);
				return true;
			}
			if (Parts[4] == "preview")
			{
				AnswerPreview(Env, Request, *Id, Reply);
				return true;
			}
			if (Parts[4] == "publish")
			{
				AnswerPublish(Env, Request, *Id, Reply);
				return true;
			}
			return false;
		}

		void RouteApi(const FEnv& Env, const FRouteRequest& Request, FRouteReply& Reply)
		{
			const std::vector<std::string> Parts = SplitPath(Request.Path);
			if (Parts.size() < 3 || Parts[0] != "api" || Parts[1] != "studio")
			{
				throw FMissingError("there is no such Studio route");
			}
			const std::string& What = Parts[2];
			if (What == "catalog" && Parts.size() == 3)
			{
				if (Request.Method != "GET")
				{
					RefuseHttp(405, "use GET for the catalog", "MethodNotAllowed");
				}
				AnswerCatalog(Env, Reply);
				return;
			}
			if (What == "sites")
			{
				if (RouteSites(Env, Request, Parts, Reply))
				{
					return;
				}
			}
			if (What == "changesets")
			{
				if (RouteChangeSets(Env, Request, Parts, Reply))
				{
					return;
				}
			}
			if (What == "rollback" && Parts.size() == 3 && Request.Method == "POST")
			{
				AnswerRollback(Env, Request, Reply);
				return;
			}
			if (What == "history" && Parts.size() == 5 && Parts[3] == "page" && Request.Method == "GET")
			{
				const std::optional<st_id> PageId = NumberOf(Parts[4]);
				if (PageId)
				{
					AnswerHistory(Env, *PageId, Reply);
					return;
				}
			}
			throw FMissingError("there is no such Studio route");
		}

	} // namespace

	// review: fable: every API route is for the Settings role first; refusals keep a stable status without leaking internals.
	// Every API route is for the Settings role first; refusals keep a stable HTTP status and error name.
	void HandleApi(const FEnv& Env, const FRouteRequest& Request, FRouteReply& Reply) noexcept
	{
		try
		{
			if (!Env.HasGroup("base.group_system"))
			{
				throw FAccessError("Studio is for the Settings role");
			}
			RouteApi(Env, Request, Reply);
		}
		catch (const FHttpRefusal& Refusal)
		{
			ReplyProblem(Reply, Refusal.Status, Refusal.what(), Refusal.Kind);
		}
		catch (const FAccessError& Error)
		{
			ReplyProblem(Reply, 403, Error.what(), "AccessError");
		}
		catch (const FMissingError& Error)
		{
			ReplyProblem(Reply, 404, Error.what(), "MissingError");
		}
		catch (const FValidationError& Error)
		{
			ReplyProblem(Reply, 422, Error.what(), "ValidationError");
		}
		catch (const FError& Error)
		{
			const std::string Message(Error.what());
			if (Message.rfind("conflict: ", 0) == 0)
			{
				ReplyProblem(Reply, 409, std::string_view(Message).substr(10), "Conflict");
			}
			else if (Message.rfind("bad_request: ", 0) == 0)
			{
				ReplyProblem(Reply, 400, std::string_view(Message).substr(13), "BadRequest");
			}
			else
			{
				ReplyProblem(Reply, 422, Message, "UserError");
			}
		}
		catch (const std::exception&)
		{
			ReplyProblem(Reply, 500, "the server could not carry out the request", "ServerError");
		}
	}

} // namespace Website
