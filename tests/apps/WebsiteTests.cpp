// Website and Studio M1: the API, lifecycle, refusal and public-rendering tests for the two apps.
#include "worlds/LoginWorld.h"

#include <studio/StudioBlocks.h>

#include <algorithm>
#include <atomic>
#include <string>
#include <thread>
#include <vector>

using namespace Strata;

namespace
{

	struct FWebsiteWorld : FLoginWorld
	{
		FKeptFiles Files;

		FWebsiteWorld()
			: FLoginWorld(true, {"sale", "thide", "studio", "website"})
		{
		}
	};

	FJsonDoc TextNode(const std::string& Text)
	{
		return FJsonDoc{{"type", "text"}, {"text", Text}};
	}

	FJsonDoc Paragraph(const std::string& Text)
	{
		return FJsonDoc{{"type", "paragraph"}, {"content", FJsonDoc::array({TextNode(Text)})}};
	}

	FJsonDoc RichDoc(const std::string& Text)
	{
		return FJsonDoc{{"type", "doc"}, {"content", FJsonDoc::array({Paragraph(Text)})}};
	}

	FJsonDoc Block(const std::string& Id, const std::string& Type, const FJsonDoc& Props, const FJsonDoc& Body = nullptr)
	{
		FJsonDoc Out = FJsonDoc{{"id", Id}, {"type", Type}, {"version", 1}, {"props", Props}};
		if (!Body.is_null())
		{
			Out["slots"] = FJsonDoc{{"body", Body}};
		}
		return Out;
	}

	FJsonDoc MakePageContent(const std::string& Title, const std::string& Heading, const std::string& Path = "/")
	{
		const FJsonDoc HeadingBlock = Block("00000000000000000000000000000002", "site.heading", FJsonDoc{{"level", 2}, {"text", Heading}, {"tone", "ink"}});
		const FJsonDoc RichBlock = Block("00000000000000000000000000000003", "site.rich_text", FJsonDoc{{"content", RichDoc("Some rich text with a story.")}});
		const FJsonDoc SectionRich = Block("00000000000000000000000000000007", "site.rich_text", FJsonDoc{{"content", RichDoc("More words in the section.")}});
		const FJsonDoc CardHeading = Block("00000000000000000000000000000005", "site.heading", FJsonDoc{{"level", 3}, {"text", "Inside a card"}, {"tone", "muted"}});
		const FJsonDoc Card = Block("00000000000000000000000000000004", "site.card", FJsonDoc{{"tone", "plain"}, {"outlined", true}}, FJsonDoc::array({CardHeading}));
		const FJsonDoc Section = Block("00000000000000000000000000000006", "site.section", FJsonDoc{{"tone", "soft"}, {"width", "wide"}, {"spacing", "normal"}},
		                               FJsonDoc::array({SectionRich, Card}));
		const FJsonDoc Root = Block("00000000000000000000000000000001", "site.page", FJsonDoc{{"title", Title}, {"width", "wide"}}, FJsonDoc::array({HeadingBlock, RichBlock, Section}));
		const FJsonDoc Tree = FJsonDoc{{"format", "strata.blocks"}, {"formatVersion", 1}, {"root", Root}};
		return FJsonDoc{{"format", "strata.page"}, {"formatVersion", 1}, {"name", "Home"}, {"url_path", Path}, {"tree", Tree}};
	}

	FRemote Api(const Server::FHeaders& Who, const char* Method, const std::string& Path, const FJsonDoc& Body = nullptr)
	{
		return AskAs(Who, Method, Path, Body);
	}

	// Publishes a change set as its publisher would: with the digest of the draft that was previewed.
	FRemote Publish(const Server::FHeaders& Who, st_id ChangeSetId)
	{
		std::string Digest;
		AsSystem([&](FEnv& Env)
		{
			const FRecordset ChangeSet = Env["studio.change_set"].Browse({ChangeSetId});
			Digest = Env["studio.draft_revision"].Browse({ChangeSet.Get("current_draft_revision_id").AsInt()}).Get("digest").AsStr();
		});
		return Api(Who, "POST", "/api/studio/changesets/" + std::to_string(ChangeSetId) + "/publish", FJsonDoc{{"expected_digest", Digest}});
	}

	st_id CreateSite(const Server::FHeaders& Admin, st_id Company, const std::string& Key)
	{
		const FRemote Made = Api(Admin, "POST", "/api/studio/sites", FJsonDoc{{"company_id", Company}, {"name", "Acme"}, {"key", Key}});
		CHECK_EQ(Made.Status, 200);
		return Made.Body["id"].get<st_id>();
	}

	FRemote CreatePage(const Server::FHeaders& Admin, st_id SiteId, const std::string& Title)
	{
		return Api(Admin, "POST", "/api/studio/changesets", FJsonDoc{{"site_id", SiteId}, {"name", "Home"}, {"url_path", "/"}, {"title", Title}});
	}

	st_id MakeOtherCompanyAndAdmin()
	{
		st_id CompanyId = 0;
		AsSystem([&](FEnv& Env)
		{
			const FRecordset Company = Base::Create(Env["res.company"], Env.Vals({{"name", "Other Company"}, {"currency_id", FValue::Ref(Env.Ref("base.USD").Id())}}));
			Base::Create(Env["res.users"], Env.Vals({{"name", "Other Admin"}, {"login", "other_admin"}, {"password", AdminPw}, {"group_ids", FValue::Ids({Env.Ref("base.group_system").Id()})}, {"company_id", FValue::Ref(Company.Id())}, {"company_ids", FValue::Ids({Company.Id()})}}));
			CompanyId = Company.Id();
			Env.Commit();
		});
		return CompanyId;
	}

	st_id UploadFile(const Server::FHeaders& Who, const std::string& Bytes, const std::string& Name)
	{
		const FRemote Started = AskAs(Who, "POST", "/api/files", FJsonDoc{{"name", Name}, {"size", Bytes.size()}});
		CHECK_EQ(Started.Status, 200);
		const st_id Id = Started.Body["id"].get<st_id>();
		CHECK_EQ(Server::Handle("POST", "/api/files/" + std::to_string(Id) + "/0", Bytes, Who).Status, 200);
		return Id;
	}

	std::string TinyPng()
	{
		return std::string("\x89PNG\r\n\x1a\n", 8) + "fuzzed raster image bytes";
	}

	FJsonDoc WithImage(FJsonDoc Content, st_id AttachmentId, const std::string& Alt = "A small picture")
	{
		FJsonDoc Image = Block("00000000000000000000000000000008", "site.image",
		                       FJsonDoc{{"asset", FJsonDoc{{"attachment_id", AttachmentId}, {"alt", Alt}, {"decorative", Alt.empty()}}}}, nullptr);
		// The image block takes no slot; keep only its typed props.
		Image.erase("slots");
		Image["props"] = FJsonDoc{{"asset", FJsonDoc{{"attachment_id", AttachmentId}, {"alt", Alt}, {"decorative", Alt.empty()}}}, {"width", "content"}};
		Content["tree"]["root"]["slots"]["body"].push_back(Image);
		return Content;
	}

} // namespace

static void WebsiteLifecycleTests()
{
	Run("website: draft, save, owner and viewer preview, publish, edit, rollback and public HTML with CSP work end to end", []
	{
		const FWebsiteWorld World;
		const Server::FHeaders Admin = LogIn("admin", AdminPw);
		const Server::FHeaders Viewer = LogIn("nia", NiaPw);
		CHECK(!Admin.empty() && !Viewer.empty());
		const FRemote Catalog = Api(Admin, "GET", "/api/studio/catalog");
		CHECK_EQ(Catalog.Status, 200);
		CHECK(Catalog.Body["block_types"].size() >= 6);
		const st_id SiteId = CreateSite(Admin, World.Company, "acme");
		const FRemote Created = CreatePage(Admin, SiteId, "Welcome");
		CHECK_EQ(Created.Status, 200);
		CHECK_EQ(Created.Body["state"], "draft");
		const st_id PageId = Created.Body["page_id"].get<st_id>();
		const st_id ChangeSetId = Created.Body["id"].get<st_id>();
		const FJsonDoc Content = MakePageContent("Welcome", "Made for shorter days");
		const FRemote Saved = Api(Admin, "POST", "/api/studio/changesets/" + std::to_string(ChangeSetId) + "/save",
		                          FJsonDoc{{"expected_digest", Created.Body["digest"]}, {"content", Content}});
		CHECK_EQ(Saved.Status, 200);
		CHECK_EQ(Saved.Body["draft_number"], 2);
		const FRemote Stale = Api(Admin, "POST", "/api/studio/changesets/" + std::to_string(ChangeSetId) + "/save",
		                          FJsonDoc{{"expected_digest", Created.Body["digest"]}, {"content", Content}});
		CHECK_EQ(Stale.Status, 409);
		const FRemote Preview = Api(Admin, "POST", "/api/studio/changesets/" + std::to_string(ChangeSetId) + "/preview", FJsonDoc::object());
		CHECK_EQ(Preview.Status, 200);
		CHECK_EQ(Preview.Body["state"], "previewed");
		CHECK_EQ(Preview.Body["can_publish"], true);
		const std::string PreviewUrl = Preview.Body["preview_url"].get<std::string>();
		const Server::FReply OwnerPreview = Server::Handle("GET", PreviewUrl, "", Admin);
		CHECK_EQ(OwnerPreview.Status, 200);
		CHECK(Has(OwnerPreview.Body, "Made for shorter days"));
		const Server::FReply ViewerPreview = Server::Handle("GET", PreviewUrl, "", Viewer);
		CHECK_EQ(ViewerPreview.Status, 200);
		CHECK(Has(ViewerPreview.Body, "Preview: this page is not published yet."));
		CHECK_EQ(Api({}, "GET", PreviewUrl).Status, 401);
		CHECK_EQ(Server::Handle("GET", "/site/acme/", "").Status, 404);
		CHECK_EQ(Api(Viewer, "GET", "/api/studio/catalog").Status, 403);
		const FRemote Published = Publish(Admin, ChangeSetId);
		CHECK_EQ(Published.Status, 200);
		CHECK_EQ(Published.Body["state"], "published");
		CHECK_EQ(Published.Body["public_url"], "/site/acme/");
		const Server::FReply Public = Server::Handle("GET", "/site/acme/", "");
		CHECK_EQ(Public.Status, 200);
		CHECK(Has(Public.Header("Content-Security-Policy"), "default-src 'none'"));
		CHECK(Has(Public.Header("Content-Security-Policy"), "script-src") == false);
		CHECK(Has(Public.Body, "Made for shorter days"));
		CHECK(Has(Public.Body, "Inside a card"));
		CHECK(!Has(Public.Body, "<script"));
		const FRemote History1 = Api(Admin, "GET", "/api/studio/history/page/" + std::to_string(PageId));
		CHECK_EQ(History1.Status, 200);
		CHECK_EQ(History1.Body["revisions"].size(), size_t(1));
		const st_id FirstRevision = History1.Body["revisions"][0]["id"].get<st_id>();
		const FRemote NewDraft = Api(Admin, "POST", "/api/studio/changesets", FJsonDoc{{"page_id", PageId}});
		CHECK_EQ(NewDraft.Status, 200);
		const st_id SecondChangeSet = NewDraft.Body["id"].get<st_id>();
		const FRemote Saved2 = Api(Admin, "POST", "/api/studio/changesets/" + std::to_string(SecondChangeSet) + "/save",
		                           FJsonDoc{{"expected_digest", NewDraft.Body["digest"]}, {"content", MakePageContent("Welcome again", "A new title")}});
		CHECK_EQ(Saved2.Status, 200);
		CHECK_EQ(Api(Admin, "POST", "/api/studio/changesets/" + std::to_string(SecondChangeSet) + "/preview", FJsonDoc::object()).Status, 200);
		CHECK_EQ(Publish(Admin, SecondChangeSet).Status, 200);
		CHECK(Has(Server::Handle("GET", "/site/acme/", "").Body, "A new title"));
		const FRemote Rolled = Api(Admin, "POST", "/api/studio/rollback", FJsonDoc{{"page_id", PageId}, {"revision_id", FirstRevision}});
		CHECK_EQ(Rolled.Status, 200);
		CHECK(Rolled.Body["revision_id"].get<st_id>() != FirstRevision);
		CHECK_EQ(Rolled.Body["number"], 3);
		const Server::FReply Restored = Server::Handle("GET", "/site/acme/", "");
		CHECK_EQ(Restored.Status, 200);
		CHECK(Has(Restored.Body, "Welcome"));
		CHECK(Has(Restored.Body, "Made for shorter days"));
		const FRemote History2 = Api(Admin, "GET", "/api/studio/history/page/" + std::to_string(PageId));
		CHECK_EQ(History2.Body["revisions"].size(), size_t(3));
		CHECK_EQ(History2.Body["current_revision_id"], Rolled.Body["revision_id"]);
	});
}

static void WebsiteAccessTests()
{
	Run("website: every route refuses no session, a non-Settings user and a Settings user of another company", []
	{
		const FWebsiteWorld World;
		const Server::FHeaders Admin = LogIn("admin", AdminPw);
		const Server::FHeaders Viewer = LogIn("nia", NiaPw);
		CHECK(!Admin.empty() && !Viewer.empty());
		const st_id SiteA = CreateSite(Admin, World.Company, "alpha");
		const FRemote Created = CreatePage(Admin, SiteA, "Alpha");
		CHECK_EQ(Created.Status, 200);
		const st_id PageA = Created.Body["page_id"].get<st_id>();
		const st_id ChangeSetA = Created.Body["id"].get<st_id>();
		const FRemote Saved = Api(Admin, "POST", "/api/studio/changesets/" + std::to_string(ChangeSetA) + "/save",
		                          FJsonDoc{{"expected_digest", Created.Body["digest"]}, {"content", MakePageContent("Alpha", "Alpha heading")}});
		CHECK_EQ(Saved.Status, 200);
		const FRemote Previewed = Api(Admin, "POST", "/api/studio/changesets/" + std::to_string(ChangeSetA) + "/preview", FJsonDoc::object());
		CHECK_EQ(Previewed.Status, 200);
		const std::string PreviewUrl = Previewed.Body["preview_url"].get<std::string>();
		const FRemote Published = Publish(Admin, ChangeSetA);
		CHECK_EQ(Published.Status, 200);
		const st_id RevisionA = Published.Body["published_revision_id"].get<st_id>();
		const FRemote History = Api(Admin, "GET", "/api/studio/history/page/" + std::to_string(PageA));
		CHECK_EQ(History.Status, 200);

		const st_id CompanyB = MakeOtherCompanyAndAdmin();
		CHECK(CompanyB != World.Company);
		const Server::FHeaders OtherAdmin = LogIn("other_admin", AdminPw);
		CHECK(!OtherAdmin.empty());
		const st_id SiteB = CreateSite(OtherAdmin, CompanyB, "beta");
		const FRemote OtherCatalog = Api(OtherAdmin, "GET", "/api/studio/catalog");
		CHECK_EQ(OtherCatalog.Status, 200);
		bool bSawAlpha = false;
		for (const FJsonDoc& Site : OtherCatalog.Body["sites"])
		{
			bSawAlpha = bSawAlpha || Site["id"].get<st_id>() == SiteA;
		}
		CHECK(!bSawAlpha);

		const std::vector<std::pair<const char*, std::pair<std::string, FJsonDoc>>> Routes{
			{"GET", {"/api/studio/catalog", nullptr}},
			{"POST", {"/api/studio/sites", FJsonDoc{{"company_id", World.Company}, {"name", "Intruder"}, {"key", "intruder"}}}},
			{"POST", {"/api/studio/changesets", FJsonDoc{{"site_id", SiteA}, {"name", "Bad"}, {"url_path", "/bad"}, {"title", "Bad"}}}},
			{"GET", {"/api/studio/changesets/" + std::to_string(ChangeSetA), nullptr}},
			{"POST", {"/api/studio/changesets/" + std::to_string(ChangeSetA) + "/save", FJsonDoc{{"expected_digest", Published.Body["digest"]}, {"content", MakePageContent("Alpha", "Stolen")}}}},
			{"POST", {"/api/studio/changesets/" + std::to_string(ChangeSetA) + "/preview", FJsonDoc::object()}},
			{"POST", {"/api/studio/changesets/" + std::to_string(ChangeSetA) + "/publish", FJsonDoc::object()}},
			{"POST", {"/api/studio/rollback", FJsonDoc{{"page_id", PageA}, {"revision_id", RevisionA}}}},
			{"GET", {"/api/studio/history/page/" + std::to_string(PageA), nullptr}},
		};
		for (const auto& [Method, Route] : Routes)
		{
			const auto& [Path, Body] = Route;
			CHECK_EQ(Api({}, Method, Path, Body).Status, 401);
			CHECK_EQ(Api(Viewer, Method, Path, Body).Status, 403);
			const FRemote WrongCompany = Api(OtherAdmin, Method, Path, Body);
			if (std::string(Method) == "GET" && Path == "/api/studio/catalog")
			{
				CHECK_EQ(WrongCompany.Status, 200);
			}
			else
			{
				CHECK(WrongCompany.Status == 403 || WrongCompany.Status == 404);
			}
		}
		// Preview and public pages have an identity rule of their own: a preview is of an open change set, for the
		// company's own people, and is over once its change set is published.
		CHECK_EQ(Server::Handle("GET", PreviewUrl, "", Admin).Status, 404);
		const FRemote Reopened = Api(Admin, "POST", "/api/studio/changesets", FJsonDoc{{"page_id", PageA}});
		CHECK_EQ(Reopened.Status, 200);
		const std::string ReopenedPath = "/api/studio/changesets/" + std::to_string(Reopened.Body["id"].get<st_id>());
		CHECK_EQ(Api(Admin, "POST", ReopenedPath + "/save", FJsonDoc{{"expected_digest", Reopened.Body["digest"]}, {"content", MakePageContent("Alpha", "Alpha again")}}).Status, 200);
		const FRemote Repreviewed = Api(Admin, "POST", ReopenedPath + "/preview", FJsonDoc::object());
		CHECK_EQ(Repreviewed.Status, 200);
		const std::string OpenPreview = Repreviewed.Body["preview_url"].get<std::string>();
		CHECK_EQ(Server::Handle("GET", OpenPreview, "", {}).Status, 401);
		CHECK_EQ(Server::Handle("GET", OpenPreview, "", OtherAdmin).Status, 404);
		const Server::FReply SeenByViewer = Server::Handle("GET", OpenPreview, "", Viewer);
		CHECK_EQ(SeenByViewer.Status, 200);
		CHECK(Has(SeenByViewer.Body, "Alpha again"));
		CHECK_EQ(Server::Handle("GET", "/site/alpha/", "").Status, 200);
		const FRemote Uploaded = AskAs(Admin, "POST", "/api/files", FJsonDoc{{"name", "not-public.txt"}, {"size", 4}});
		CHECK_EQ(Uploaded.Status, 200);
		const st_id FileId = Uploaded.Body["id"].get<st_id>();
		CHECK_EQ(Server::Handle("POST", "/api/files/" + std::to_string(FileId) + "/0", "text", Admin).Status, 200);
		CHECK_EQ(Api(Admin, "POST", "/api/studio/sites/" + std::to_string(SiteA) + "/assets", FJsonDoc{{"attachment_id", FileId}, {"name", "Not a picture"}}).Status, 404);
		CHECK_EQ(Api(Viewer, "GET", "/api/studio/sites/" + std::to_string(SiteA) + "/assets/" + std::to_string(FileId)).Status, 403);
		CHECK_EQ(Api(Admin, "GET", "/api/studio/sites/" + std::to_string(SiteA) + "/assets/" + std::to_string(FileId)).Status, 404);
		CHECK_EQ(Server::Handle("GET", "/api/studio/sites/" + std::to_string(SiteA) + "/assets/" + std::to_string(FileId), "", {}).Status, 401);
		CHECK_EQ(Server::Handle("GET", "/api/studio/sites/" + std::to_string(SiteA) + "/assets/" + std::to_string(FileId), "", OtherAdmin).Status, 404);
		// The other company has its own site and still sees no Alpha page.
		CHECK(SiteB != SiteA);
		CHECK_EQ(Server::Handle("GET", "/site/beta/", "").Status, 404);
		// A company made after the database is the public's as well: its published page is for everyone.
		const FRemote BetaPage = CreatePage(OtherAdmin, SiteB, "Beta");
		CHECK_EQ(BetaPage.Status, 200);
		const st_id BetaSet = BetaPage.Body["id"].get<st_id>();
		CHECK_EQ(Api(OtherAdmin, "POST", "/api/studio/changesets/" + std::to_string(BetaSet) + "/save",
		             FJsonDoc{{"expected_digest", BetaPage.Body["digest"]}, {"content", MakePageContent("Beta", "Beta heading")}})
		             .Status,
		         200);
		CHECK_EQ(Api(OtherAdmin, "POST", "/api/studio/changesets/" + std::to_string(BetaSet) + "/preview", FJsonDoc::object()).Status, 200);
		CHECK_EQ(Publish(OtherAdmin, BetaSet).Status, 200);
		const Server::FReply BetaSeen = Server::Handle("GET", "/site/beta/", "");
		CHECK_EQ(BetaSeen.Status, 200);
		CHECK(Has(BetaSeen.Body, "Beta heading"));
		CHECK_EQ(Api(Viewer, "GET", "/studio/preview/not-a-number/1").Status, 404);
		// The model API is read-only for Settings too: Studio's own routes are the only way to change its data.
		CHECK_EQ(On(Admin, "website", "write", FJsonDoc{{"ids", {SiteA}}, {"values", {{"name", "Changed without Studio"}}}}).Status, 403);
		CHECK_EQ(On(Admin, "studio.change_set", "unlink", FJsonDoc{{"ids", {ChangeSetA}}}).Status, 403);
	});
}

static void WebsiteHostileTests()
{
	Run("website: hostile URLs, markup, unknown fields and stale previews are refused while plain markup is escaped", []
	{
		const FWebsiteWorld World;
		const Server::FHeaders Admin = LogIn("admin", AdminPw);
		const st_id SiteId = CreateSite(Admin, World.Company, "guarded");
		const FRemote Created = CreatePage(Admin, SiteId, "Safe");
		CHECK_EQ(Created.Status, 200);
		const st_id ChangeSetId = Created.Body["id"].get<st_id>();
		const st_id PageId = Created.Body["page_id"].get<st_id>();
		const std::string SavePath = "/api/studio/changesets/" + std::to_string(ChangeSetId) + "/save";
		auto Save = [&](const FJsonDoc& Content)
		{ return Api(Admin, "POST", SavePath, FJsonDoc{{"expected_digest", Created.Body["digest"]}, {"content", Content}}); };
		FJsonDoc Base = MakePageContent("Safe", "Plain heading");

		FJsonDoc Bad = Base;
		Bad["tree"]["root"]["slots"]["body"][0]["props"]["text"] = "<script>alert(1)</script>";
		FJsonDoc BadLink = Base;
		BadLink["tree"]["root"]["slots"]["body"][1]["props"]["content"]["content"][0]["content"][0]["marks"] =
			FJsonDoc::array({FJsonDoc{{"type", "link"}, {"attrs", FJsonDoc{{"href", "javascript:alert(1)"}}}}});
		FJsonDoc BadNode = Base;
		BadNode["tree"]["root"]["slots"]["body"].push_back(FJsonDoc{{"id", "00000000000000000000000000000009"}, {"type", "site.script"}, {"version", 1}, {"props", FJsonDoc::object()}});
		FJsonDoc BadProperty = Base;
		BadProperty["tree"]["root"]["slots"]["body"][0]["props"]["style"] = "color:red";
		FJsonDoc BadImage = Base;
		BadImage["tree"]["root"]["slots"]["body"].push_back(FJsonDoc{{"id", "00000000000000000000000000000010"}, {"type", "site.image"}, {"version", 1}, {"props", FJsonDoc{{"asset", FJsonDoc{{"attachment_id", 999999}, {"alt", "x"}, {"decorative", false}}}, {"width", "content"}}}});
		for (const FJsonDoc& Hostile : {BadLink, BadNode, BadProperty, BadImage})
		{
			const FRemote Refused = Save(Hostile);
			CHECK_EQ(Refused.Status, 422);
			CHECK(Has(Refused.Body["error"]["message"].dump(), "at "));
		}
		// Plain text is data, not markup: it is stored and rendered escaped.
		const FRemote Saved = Save(Bad);
		CHECK_EQ(Saved.Status, 200);
		const FRemote Preview = Api(Admin, "POST", "/api/studio/changesets/" + std::to_string(ChangeSetId) + "/preview", FJsonDoc::object());
		CHECK_EQ(Preview.Status, 200);
		const std::string PreviewUrl = Preview.Body["preview_url"].get<std::string>();
		const Server::FReply PreviewHtml = Server::Handle("GET", PreviewUrl, "", Admin);
		CHECK_EQ(PreviewHtml.Status, 200);
		CHECK(Has(PreviewHtml.Body, "&lt;script&gt;alert(1)&lt;/script&gt;"));
		CHECK(!Has(PreviewHtml.Body, "<script>"));
		const FRemote Published = Publish(Admin, ChangeSetId);
		CHECK_EQ(Published.Status, 200);
		const Server::FReply Public = Server::Handle("GET", "/site/guarded/", "");
		CHECK_EQ(Public.Status, 200);
		CHECK(!Has(Public.Body, "<script"));
		CHECK(Has(Public.Header("Content-Security-Policy"), "frame-ancestors 'none'"));
		CHECK(Has(Public.Header("Referrer-Policy"), "same-origin"));
		CHECK(Has(Public.Header("X-Frame-Options"), "DENY"));
		CHECK(Has(Server::Handle("GET", "/site/guarded/", "", Admin).Body, "&lt;script&gt;"));
		// Malformed and duplicate-key JSON, and extra fields, are client errors with no change.
		CHECK_EQ(Server::Handle("POST", SavePath, R"({"expected_digest":"x","expected_digest":"y"})", Admin).Status, 400);
		CHECK_EQ(Server::Handle("POST", SavePath, "{not json", Admin).Status, 400);
		CHECK_EQ(Api(Admin, "POST", SavePath, FJsonDoc{{"expected_digest", Published.Body["digest"]}, {"content", Base}, {"extra", 1}}).Status, 400);
		CHECK_EQ(Api(Admin, "POST", "/api/studio/changesets", FJsonDoc{{"site_id", SiteId}, {"name", "X"}, {"url_path", "/x"}, {"title", "X"}, {"extra", 1}}).Status, 400);
		// A save after a preview makes the old preview history: publishing needs a new preview.
		const FRemote Draft = Api(Admin, "POST", "/api/studio/changesets", FJsonDoc{{"page_id", PageId}});
		CHECK_EQ(Draft.Status, 200);
		const st_id Cs2 = Draft.Body["id"].get<st_id>();
		const FRemote Changed = Api(Admin, "POST", "/api/studio/changesets/" + std::to_string(Cs2) + "/save",
		                            FJsonDoc{{"expected_digest", Draft.Body["digest"]}, {"content", MakePageContent("Safe", "Changed heading")}});
		CHECK_EQ(Changed.Status, 200);
		CHECK_EQ(Publish(Admin, Cs2).Status, 409);
		const FRemote P2 = Api(Admin, "POST", "/api/studio/changesets/" + std::to_string(Cs2) + "/preview", FJsonDoc::object());
		CHECK_EQ(P2.Status, 200);
		const std::string OldPreview = P2.Body["preview_url"].get<std::string>();
		const FRemote Saved2 = Api(Admin, "POST", "/api/studio/changesets/" + std::to_string(Cs2) + "/save",
		                           FJsonDoc{{"expected_digest", P2.Body["digest"]}, {"content", MakePageContent("Safe", "Newest heading")}});
		CHECK_EQ(Saved2.Status, 200);
		CHECK_EQ(Publish(Admin, Cs2).Status, 409);
		CHECK_EQ(Server::Handle("GET", OldPreview, "", Admin).Status, 404); // a preview of what is no longer the draft is over
		CHECK_EQ(Api(Admin, "POST", "/api/studio/changesets/" + std::to_string(Cs2) + "/preview", FJsonDoc::object()).Status, 200);
	});
}

static void WebsiteImageTests()
{
	Run("website: an image names an approved attachment, is public only while published, and disappears on rollback", []
	{
		const FWebsiteWorld World;
		const Server::FHeaders Admin = LogIn("admin", AdminPw);
		const Server::FHeaders Other = LogIn("nia", NiaPw);
		const st_id SiteId = CreateSite(Admin, World.Company, "pictures");
		const FRemote Created = CreatePage(Admin, SiteId, "Gallery");
		CHECK_EQ(Created.Status, 200);
		const st_id ChangeSetId = Created.Body["id"].get<st_id>();
		const st_id PageId = Created.Body["page_id"].get<st_id>();
		const st_id AttachmentId = UploadFile(Admin, TinyPng(), "small.png");
		const FRemote Asset = Api(Admin, "POST", "/api/studio/sites/" + std::to_string(SiteId) + "/assets",
		                          FJsonDoc{{"attachment_id", AttachmentId}, {"name", "small.png"}, {"alt", "A tiny picture"}});
		CHECK_EQ(Asset.Status, 200);
		CHECK_EQ(Asset.Body["attachment_id"], AttachmentId);
		// Once it is an asset the file is attached to something, so it is no file to add any more (the database's
		// website_asset_once holds two that come at the same moment).
		CHECK_EQ(Api(Admin, "POST", "/api/studio/sites/" + std::to_string(SiteId) + "/assets",
		             FJsonDoc{{"attachment_id", AttachmentId}, {"name", "again.png"}})
		             .Status,
		         404);
		const FRemote EditorImage = Api(Admin, "GET", "/api/studio/sites/" + std::to_string(SiteId) + "/assets/" + std::to_string(AttachmentId));
		CHECK_EQ(EditorImage.Status, 200);
		const st_id OtherUpload = UploadFile(Other, TinyPng(), "other.png");
		CHECK_EQ(Api(Admin, "POST", "/api/studio/sites/" + std::to_string(SiteId) + "/assets",
		             FJsonDoc{{"attachment_id", OtherUpload}, {"name", "other.png"}})
		             .Status,
		         404);
		const FRemote Saved = Api(Admin, "POST", "/api/studio/changesets/" + std::to_string(ChangeSetId) + "/save",
		                          FJsonDoc{{"expected_digest", Created.Body["digest"]}, {"content", WithImage(MakePageContent("Gallery", "With a picture"), AttachmentId)}});
		CHECK_EQ(Saved.Status, 200);
		CHECK_EQ(Server::Handle("GET", "/site/pictures/assets/" + std::to_string(AttachmentId), "").Status, 404);
		CHECK_EQ(Api(Admin, "POST", "/api/studio/changesets/" + std::to_string(ChangeSetId) + "/preview", FJsonDoc::object()).Status, 200);
		const FRemote Published = Publish(Admin, ChangeSetId);
		CHECK_EQ(Published.Status, 200);
		const Server::FReply PublicImage = Server::Handle("GET", "/site/pictures/assets/" + std::to_string(AttachmentId), "");
		CHECK_EQ(PublicImage.Status, 200);
		CHECK_EQ(PublicImage.Body, TinyPng());
		CHECK(Has(PublicImage.Header("Content-Type"), "image/png"));
		CHECK(Has(PublicImage.Header("Content-Security-Policy"), "sandbox"));
		const Server::FReply PublicPage = Server::Handle("GET", "/site/pictures/", "");
		CHECK_EQ(PublicPage.Status, 200);
		CHECK(Has(PublicPage.Body, "/site/pictures/assets/" + std::to_string(AttachmentId)));
		CHECK(Has(PublicPage.Body, "alt=\"A small picture\""));
		// A new revision without the picture makes the asset private again after rollback.
		const FRemote Next = Api(Admin, "POST", "/api/studio/changesets", FJsonDoc{{"page_id", PageId}});
		CHECK_EQ(Next.Status, 200);
		const st_id Cs2 = Next.Body["id"].get<st_id>();
		CHECK_EQ(Api(Admin, "POST", "/api/studio/changesets/" + std::to_string(Cs2) + "/save",
		             FJsonDoc{{"expected_digest", Next.Body["digest"]}, {"content", MakePageContent("Gallery", "No picture")}})
		             .Status,
		         200);
		CHECK_EQ(Api(Admin, "POST", "/api/studio/changesets/" + std::to_string(Cs2) + "/preview", FJsonDoc::object()).Status, 200);
		CHECK_EQ(Publish(Admin, Cs2).Status, 200);
		CHECK_EQ(Server::Handle("GET", "/site/pictures/assets/" + std::to_string(AttachmentId), "").Status, 404);
		const st_id FirstRevision = Published.Body["published_revision_id"].get<st_id>();
		CHECK_EQ(Api(Admin, "POST", "/api/studio/rollback", FJsonDoc{{"page_id", PageId}, {"revision_id", FirstRevision}}).Status, 200);
		CHECK_EQ(Server::Handle("GET", "/site/pictures/assets/" + std::to_string(AttachmentId), "").Status, 200);
	});
}

static void WebsitePublicUserTests()
{
	Run("website: the public user cannot log in or be changed, and a preview answers only while it is current and unexpired", []
	{
		const FWebsiteWorld World;
		const Server::FHeaders Admin = LogIn("admin", AdminPw);
		CHECK(!Admin.empty());
		st_id Public = 0;
		AsSystem([&](FEnv& Env)
		{ Public = Env.Ref("base.user_public").Id(); });
		CHECK(Public > 0);
		CHECK(LogIn("__public__", AdminPw).empty());
		const auto ChangePublic = [&](const FJsonDoc& Values)
		{ return Api(Admin, "POST", "/api/models/res.users/write", FJsonDoc{{"ids", {Public}}, {"values", Values}}).Status; };
		CHECK(ChangePublic(FJsonDoc{{"password", AdminPw}}) >= 400);
		CHECK(ChangePublic(FJsonDoc{{"active", true}}) >= 400);
		CHECK(ChangePublic(FJsonDoc{{"login", "visitor"}}) >= 400);
		CHECK(Api(Admin, "POST", "/api/models/res.users/unlink", FJsonDoc{{"ids", {Public}}}).Status >= 400);

		const st_id SiteId = CreateSite(Admin, World.Company, "gamma");
		const FRemote Created = CreatePage(Admin, SiteId, "Gamma");
		CHECK_EQ(Created.Status, 200);
		const std::string Set = "/api/studio/changesets/" + std::to_string(Created.Body["id"].get<st_id>());
		const FRemote Previewed = Api(Admin, "POST", Set + "/preview", FJsonDoc::object());
		CHECK_EQ(Previewed.Status, 200);
		const std::string FirstUrl = Previewed.Body["preview_url"].get<std::string>();
		CHECK_EQ(Server::Handle("GET", FirstUrl, "", Admin).Status, 200);
		CHECK_EQ(Server::Handle("GET", "/site/gamma/", "").Status, 404); // nothing published: the public sees nothing

		MakeOtherCompanyAndAdmin();
		const Server::FHeaders OtherAdmin = LogIn("other_admin", AdminPw);
		CHECK(!OtherAdmin.empty());
		CHECK_EQ(Server::Handle("GET", FirstUrl, "", OtherAdmin).Status, 404); // another company's Settings user

		// An expired preview shows nothing, and cannot be published from.
		AsSystem([&](FEnv& Env)
		{
			Base::Write(Base::Search(Env["studio.preview"], FDomain()), Env.Vals({{"expires_at", FDatetimeValue::Now().AddSeconds(-60)}}));
			Env.Commit();
		});
		CHECK_EQ(Server::Handle("GET", FirstUrl, "", Admin).Status, 404);
		CHECK(Api(Admin, "POST", Set + "/publish", FJsonDoc{{"expected_digest", Previewed.Body["digest"]}}).Status >= 400);

		// A saved draft leaves the older preview behind; publishing needs the digest its publisher saw.
		const FRemote Saved = Api(Admin, "POST", Set + "/save", FJsonDoc{{"expected_digest", Previewed.Body["digest"]}, {"content", MakePageContent("Gamma", "Second draft")}});
		CHECK_EQ(Saved.Status, 200);
		const FRemote Again = Api(Admin, "POST", Set + "/preview", FJsonDoc::object());
		CHECK_EQ(Again.Status, 200);
		CHECK_EQ(Server::Handle("GET", FirstUrl, "", Admin).Status, 404);
		const std::string SecondUrl = Again.Body["preview_url"].get<std::string>();
		CHECK_EQ(Server::Handle("GET", SecondUrl, "", Admin).Status, 200);
		CHECK(Api(Admin, "POST", Set + "/publish", FJsonDoc::object()).Status >= 400);
		CHECK_EQ(Api(Admin, "POST", Set + "/publish", FJsonDoc{{"expected_digest", Again.Body["digest"]}}).Status, 200);
		CHECK_EQ(Server::Handle("GET", SecondUrl, "", Admin).Status, 404); // a published change set has no preview
		CHECK(Has(Server::Handle("GET", "/site/gamma/", "").Body, "Second draft"));
	});
}

static void WebsiteConcurrencyTests()
{
	Run("website: concurrent saves and publishes have one winner; history stays append-only and numbers stay unique", []
	{
		const FWebsiteWorld World;
		const Server::FHeaders Admin = LogIn("admin", AdminPw);
		const st_id SiteId = CreateSite(Admin, World.Company, "race");
		const FRemote Created = CreatePage(Admin, SiteId, "Race");
		CHECK_EQ(Created.Status, 200);
		const st_id ChangeSetId = Created.Body["id"].get<st_id>();
		const st_id PageId = Created.Body["page_id"].get<st_id>();
		const std::string SavePath = "/api/studio/changesets/" + std::to_string(ChangeSetId) + "/save";
		const FJsonDoc Digest = Created.Body["digest"];
		const FJsonDoc One = MakePageContent("Race", "First racer");
		const FJsonDoc Two = MakePageContent("Race", "Second racer");
		std::vector<st_id> SaveStatus;
		std::vector<std::string> SaveDigest;
		std::vector<std::thread> Savers;
		for (int At = 0; At < 2; ++At)
		{
			Savers.emplace_back([&, At]
			{
				const FRemote Got = Api(Admin, "POST", SavePath, FJsonDoc{{"expected_digest", Digest}, {"content", At == 0 ? One : Two}});
				SaveStatus.push_back(static_cast<st_id>(Got.Status));
				SaveDigest.push_back(Got.Status == 200 ? Got.Body["digest"].get<std::string>() : std::string());
			});
		}
		for (std::thread& OneThread : Savers)
		{
			OneThread.join();
		}
		std::sort(SaveStatus.begin(), SaveStatus.end());
		CHECK_EQ(SaveStatus, (std::vector<st_id>{200, 409}));
		std::sort(SaveDigest.begin(), SaveDigest.end());
		CHECK(!SaveDigest[1].empty());
		const FRemote AfterSave = Api(Admin, "GET", "/api/studio/changesets/" + std::to_string(ChangeSetId));
		CHECK_EQ(AfterSave.Status, 200);
		CHECK_EQ(AfterSave.Body["digest"], SaveDigest[1]);
		CHECK_EQ(AfterSave.Body["draft_number"], 2);
		CHECK_EQ(Api(Admin, "POST", "/api/studio/changesets/" + std::to_string(ChangeSetId) + "/preview", FJsonDoc::object()).Status, 200);
		std::vector<st_id> PublishStatus;
		std::vector<std::thread> Publishers;
		for (int At = 0; At < 2; ++At)
		{
			Publishers.emplace_back([&]
			{
				const FRemote Got = Publish(Admin, ChangeSetId);
				PublishStatus.push_back(static_cast<st_id>(Got.Status));
			});
		}
		for (std::thread& OneThread : Publishers)
		{
			OneThread.join();
		}
		std::sort(PublishStatus.begin(), PublishStatus.end());
		CHECK_EQ(PublishStatus, (std::vector<st_id>{200, 409}));
		const FRemote History = Api(Admin, "GET", "/api/studio/history/page/" + std::to_string(PageId));
		CHECK_EQ(History.Status, 200);
		CHECK_EQ(History.Body["revisions"].size(), size_t(1));
		CHECK_EQ(History.Body["revisions"][0]["number"], 1);
		CHECK_EQ(History.Body["current_revision_id"], History.Body["revisions"][0]["id"]);
		// Rolling back the current revision is refused; no history row is changed in place.
		const st_id First = History.Body["revisions"][0]["id"].get<st_id>();
		CHECK_EQ(Api(Admin, "POST", "/api/studio/rollback", FJsonDoc{{"page_id", PageId}, {"revision_id", First}}).Status, 409);
		CHECK_EQ(Api(Admin, "GET", "/api/studio/history/page/" + std::to_string(PageId)).Body["revisions"].size(), size_t(1));
	});
}

static void WebsiteUninstallTests()
{
	Run("website: uninstalling the website app removes its data and attachments, and Studio stays installed", []
	{
		FWebsiteWorld World;
		const Server::FHeaders Admin = LogIn("admin", AdminPw);
		const st_id SiteId = CreateSite(Admin, World.Company, "leaving");
		const FRemote Created = CreatePage(Admin, SiteId, "Leaving");
		CHECK_EQ(Created.Status, 200);
		const st_id CsId = Created.Body["id"].get<st_id>();
		const st_id AttachmentId = UploadFile(Admin, TinyPng(), "leaving.png");
		CHECK_EQ(Api(Admin, "POST", "/api/studio/sites/" + std::to_string(SiteId) + "/assets", FJsonDoc{{"attachment_id", AttachmentId}, {"name", "leaving.png"}}).Status, 200);
		CHECK_EQ(Api(Admin, "POST", "/api/studio/changesets/" + std::to_string(CsId) + "/save",
		             FJsonDoc{{"expected_digest", Created.Body["digest"]}, {"content", WithImage(MakePageContent("Leaving", "Bye"), AttachmentId)}})
		             .Status,
		         200);
		CHECK_EQ(Api(Admin, "POST", "/api/studio/changesets/" + std::to_string(CsId) + "/preview", FJsonDoc::object()).Status, 200);
		CHECK_EQ(Publish(Admin, CsId).Status, 200);
		std::string Why;
		CHECK(Host::Uninstall("website", Why));
		bool bStudio = false, bWebsite = false;
		for (const Host::FAppInfo& Info : Host::Apps())
		{
			if (Info.Name == "studio")
			{
				bStudio = Info.State == "installed";
			}
			if (Info.Name == "website")
			{
				bWebsite = Info.State == "uninstalled";
			}
		}
		CHECK(bStudio && bWebsite);
		AsSystem([&](FEnv& Env)
		{
			CHECK(Base::SearchCount(Env["studio.published_revision"], FDomain()) >= 1);
			CHECK(Base::SearchCount(Env["studio.change_set"], FDomain()) >= 1);
			CHECK_EQ(Base::SearchCount(Env["ir.attachment"], FDomain{{"res_model", ST_EQ, "website.asset"}}), 0);
			CHECK_EQ(Base::SearchCount(Env["ir.attachment"], FDomain{{"id", ST_EQ, FValue::Ref(AttachmentId)}}), 0);
		});
		CHECK_EQ(Server::Handle("GET", "/site/leaving/", "").Status, 404);
		CHECK_EQ(Api(Admin, "GET", "/api/studio/catalog").Status, 404); // no app registers the route any more
	});
}

static const FArea GArea("website", {}, []
{
	WebsiteLifecycleTests();
	WebsiteAccessTests();
	WebsiteHostileTests();
	WebsiteImageTests();
	WebsitePublicUserTests();
	WebsiteConcurrencyTests();
	WebsiteUninstallTests();
});
