// The website builder's own models: one website per company, its pages and the approved assets images may name.
#pragma once

#include <Strata/Model.h>

// A company's public website. The key is the first segment of /site/<key>/...; the whole site is public.
struct FWebsite : Strata::TModel<FWebsite>
{
	static constexpr auto _name = "website";
	static constexpr auto _description = "Website";
	static constexpr auto _order = "name, id";

	Strata::FChar Name = Char("name").String("Name").Required();
	Strata::FChar Key = Char("key").String("Key").Required().Index();
	Strata::FMany2one CompanyId = Many2one("company_id", "res.company").String("Company").Required().Index().OnDelete(Strata::Restrict);
	Strata::FChar PrimaryHostname = Char("primary_hostname").String("Primary Hostname");
	Strata::FSelection Status = Selection("status", {{"active", "Active"}, {"inactive", "Inactive"}}).String("Status").Required().Default("active").Index();
	Strata::FChar Theme = Char("theme").String("Theme").Default("default");
	Strata::FChar DefaultLanguage = Char("default_language").String("Language").Default("en");
	Strata::FOne2many PageIds = One2many("page_ids", "website.page", "website_id").String("Pages");

	Strata::FConstraint KeyOnce = Unique("website_key_once", {"key"}, "This website key is taken already.");
	Strata::FRecordRule CompanyRule =
		Rule("website_company_rule", Strata::FLocText("Website", "RuleWebsiteCompany", "Websites of the companies the user works in"), Strata::FDomain{{"company_id", ST_IN, Strata::UserCompanies}}).Global();
	// review: fable: the public sees active websites only.
	Strata::FRecordRule PublicRule =
		Rule("website_public_rule", Strata::FLocText("Website", "RuleWebsitePublic", "The public sees active websites"), Strata::FDomain{{"status", ST_EQ, "active"}}).OnFor({"base.group_public"});
};

// A page of one website. Its title, address and block tree are in Studio revisions; this row holds the current pointers.
struct FWebsitePage : Strata::TModel<FWebsitePage>
{
	static constexpr auto _name = "website.page";
	static constexpr auto _description = "Website Page";
	static constexpr auto _order = "website_id, url_path, id";

	Strata::FMany2one WebsiteId = Many2one("website_id", "website").String("Website").Required().Index().OnDelete(Strata::Cascade);
	Strata::FChar Name = Char("name").String("Name").Required();
	Strata::FChar Key = Char("key").String("Key").Required().Index();
	Strata::FChar UrlPath = Char("url_path").String("URL Path").Required().Index();
	Strata::FChar Language = Char("language").String("Language").Required().Default("en");
	Strata::FBoolean IsHome = Boolean("is_home").String("Home page").Default(false);
	Strata::FSelection Status = Selection("status", {{"draft", "Draft"}, {"previewed", "Previewed"}, {"published", "Published"}})
	                                .String("Status")
	                                .Required()
	                                .Default("draft")
	                                .Index();
	Strata::FMany2one ActiveChangeSetId = Many2one("active_change_set_id", "studio.change_set").String("Open Change Set").Index().OnDelete(Strata::SetNull);
	Strata::FInteger CurrentDraftRevisionId = Integer("current_draft_revision_id").String("Current Draft Revision").Default(0);
	Strata::FInteger CurrentPublishedRevisionId = Integer("current_published_revision_id").String("Current Published Revision").Default(0);

	Strata::FConstraint KeyOnce = Unique("website_page_key_once", {"website_id", "key"}, "This page key is taken on this website.");
	Strata::FConstraint PathOnce = Unique("website_page_path_once", {"website_id", "language", "url_path"}, "This page address is taken on this website.");
	Strata::FRecordRule CompanyRule =
		Rule("website_page_company_rule", Strata::FLocText("Website", "RulePageCompany", "Website pages of the companies the user works in"),
	         Strata::FDomain{{"website_id.company_id", ST_IN, Strata::UserCompanies}})
			.Global();
	// review: fable: the public sees a page of an active website once it has been published.
	Strata::FRecordRule PublicRule =
		Rule("website_page_public_rule", Strata::FLocText("Website", "RulePagePublic", "The public sees published pages of active websites"),
	         Strata::FDomain{{"current_published_revision_id", ST_NE, int64_t(0)}, {"website_id.status", ST_EQ, "active"}})
			.OnFor({"base.group_public"});
};

// An attachment approved for one website's image blocks; blocks name its attachment id, never a path or URL.
struct FWebsiteAsset : Strata::TModel<FWebsiteAsset>
{
	static constexpr auto _name = "website.asset";
	static constexpr auto _description = "Website Asset";
	static constexpr auto _order = "website_id, name, id";

	Strata::FMany2one WebsiteId = Many2one("website_id", "website").String("Website").Required().Index().OnDelete(Strata::Cascade);
	Strata::FMany2one AttachmentId = Many2one("attachment_id", "ir.attachment").String("Attachment").Required().Index().OnDelete(Strata::Cascade);
	Strata::FChar Name = Char("name").String("Name").Required();
	Strata::FChar Alt = Char("alt").String("Alternative text");
	Strata::FChar Mimetype = Char("mimetype").String("Mime Type");
	Strata::FInteger FileSize = Integer("file_size").String("File Size").Default(0);

	Strata::FConstraint Once = Unique("website_asset_once", {"website_id", "attachment_id"}, "This attachment is an asset of the website already.");
	Strata::FRecordRule CompanyRule =
		Rule("website_asset_company_rule", Strata::FLocText("Website", "RuleAssetCompany", "Website assets of the companies the user works in"),
	         Strata::FDomain{{"website_id.company_id", ST_IN, Strata::UserCompanies}})
			.Global();
	// review: fable: the public sees the pictures of active websites; which of them a published page names is checked in code.
	Strata::FRecordRule PublicRule =
		Rule("website_asset_public_rule", Strata::FLocText("Website", "RuleAssetPublic", "The public sees pictures of active websites"),
	         Strata::FDomain{{"website_id.status", ST_EQ, "active"}})
			.OnFor({"base.group_public"});
};
