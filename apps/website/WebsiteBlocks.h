// The site.* block types registered with Studio, and the page content checker every website route calls.
#pragma once

#include <studio/StudioBlocks.h>
#include <Strata/Base.h>

#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

namespace Website
{

	using namespace Strata;
	using Studio::FJson;
	inline constexpr int64_t MostAssetBytes = int64_t(16) * 1024 * 1024;

	inline void RegisterSiteBlocks(Studio::FBlockRegistry& Registry)
	{
		const std::vector<std::string> All{"site.heading", "site.rich_text", "site.image", "site.section", "site.card"};
		const std::vector<std::string> InSection{"site.heading", "site.rich_text", "site.image", "site.card"};
		const std::vector<std::string> InCard{"site.heading", "site.rich_text", "site.image"};
		Studio::FBlockTypeDef Page{"site.page", 1, {}, {Studio::SlotDef("body", All)}, {"page"}};
		Page.Props = {Studio::TextProp("title", 1, Studio::MostTitleChars), Studio::EnumProp("width", {"narrow", "wide"})};
		Studio::FBlockTypeDef Section{"site.section", 1, {}, {Studio::SlotDef("body", InSection)}, {"page"}};
		Section.Props = {Studio::EnumProp("tone", {"plain", "soft", "accent"}), Studio::EnumProp("width", {"narrow", "wide"}), Studio::EnumProp("spacing", {"compact", "normal", "roomy"})};
		Studio::FBlockTypeDef Card{"site.card", 1, {}, {Studio::SlotDef("body", InCard)}, {"page"}};
		Card.Props = {Studio::EnumProp("tone", {"plain", "soft"}), Studio::BoolProp("outlined")};
		Studio::FBlockTypeDef Heading{"site.heading", 1, {}, {}, {"page"}};
		Heading.Props = {Studio::IntProp("level", 2, 4), Studio::TextProp("text", 1, Studio::MostTitleChars), Studio::EnumProp("tone", {"ink", "muted", "accent"})};
		Studio::FBlockTypeDef RichText{"site.rich_text", 1, {}, {}, {"page"}};
		RichText.Props = {Studio::RichTextProp("content")};
		Studio::FBlockTypeDef Image{"site.image", 1, {}, {}, {"page"}};
		Image.Props = {Studio::AssetProp("asset"), Studio::EnumProp("width", {"content", "wide"})};
		for (const Studio::FBlockTypeDef& One : {Page, Section, Card, Heading, RichText, Image})
		{
			Registry.Register(One);
		}
	}

	// The draft's metadata is normalized on the way in; structural validation below is still authoritative.
	inline FJson CanonicalPageContent(const FJson& Raw)
	{
		if (!Raw.is_object())
		{
			return Raw;
		}
		FJson Out = FJson::object();
		for (const char* Key : {"format", "formatVersion", "name", "url_path", "tree"})
		{
			if (Raw.contains(Key))
			{
				Out[Key] = Raw[Key];
			}
		}
		if (Raw.contains("name") && Raw["name"].is_string())
		{
			Out["name"] = Studio::TrimText(Raw["name"].get<std::string>());
		}
		if (Raw.contains("url_path") && Raw["url_path"].is_string())
		{
			const std::optional<std::string> Normal = Studio::NormalizeUrlPath(Raw["url_path"].get<std::string>());
			Out["url_path"] = Normal ? FJson(*Normal) : Raw["url_path"];
		}
		return Out;
	}

	// review: fable: only link rows belonging to the page's site may be named by an image block.
	inline std::vector<st_id> ApprovedAssets(const FEnv& SudoEnv, st_id WebsiteId)
	{
		std::vector<st_id> Out;
		const FRecordset Found = Strata::Base::Search(SudoEnv["website.asset"], FDomain{{"website_id", ST_EQ, FValue::Ref(WebsiteId)}});
		for (uint32_t At = 0; At < Found.Num(); ++At)
		{
			Out.push_back(Found[At].Get("attachment_id").AsInt());
		}
		return Out;
	}

	// review: fable: page metadata plus Studio's tree checker plus the site's approved assets, called by save/preview/publish.
	inline Studio::FValidation CheckPageContent(const Studio::FBlockRegistry& Registry, const FJson& Content, const std::vector<st_id>& Assets)
	{
		if (!Content.is_object())
		{
			return Studio::FValidation::Fail("invalid_page", "page", "page content must be a JSON object");
		}
		std::string Extra, Missing;
		if (!Studio::ExactKeys(Content, {"format", "formatVersion", "name", "url_path", "tree"}, Extra, Missing))
		{
			return Studio::FValidation::Fail("invalid_page", "page", "page content has format, formatVersion, name, url_path and tree only");
		}
		if (!Content["format"].is_string() || Content["format"].get<std::string>() != "strata.page")
		{
			return Studio::FValidation::Fail("unsupported_format", "page.format", "page format must be strata.page");
		}
		if (!Studio::IsWholeNumber(Content["formatVersion"]) || Content["formatVersion"].get<int64_t>() != 1)
		{
			return Studio::FValidation::Fail("unsupported_version", "page.formatVersion", "page formatVersion 1 is supported");
		}
		if (!Content["name"].is_string())
		{
			return Studio::FValidation::Fail("wrong_type", "page.name", "page name must be text");
		}
		const Studio::FValidation Name = Studio::CheckTextValue(Content["name"].get<std::string>(), 1, Studio::MostNameChars, true, false, "page.name");
		if (!Name.bOk)
		{
			return Name;
		}
		if (!Content["url_path"].is_string())
		{
			return Studio::FValidation::Fail("wrong_type", "page.url_path", "page url_path must be text");
		}
		const std::optional<std::string> Path = Studio::NormalizeUrlPath(Content["url_path"].get<std::string>());
		if (!Path || *Path != Content["url_path"].get<std::string>())
		{
			return Studio::FValidation::Fail("invalid_url_path", "page.url_path", "url_path must be normalized: lower-case segments separated by /");
		}
		return Registry.ValidateTree("site.page", Content["tree"], Assets);
	}

	inline Studio::FValidation CheckPageForSite(const FEnv& SudoEnv, st_id WebsiteId, const FJson& Content)
	{
		const std::vector<st_id> Assets = ApprovedAssets(SudoEnv, WebsiteId);
		return CheckPageContent(SudoEnv.Service<Studio::FBlockRegistry>("studio.blocks"), Content, Assets);
	}

	inline void RequireValidPage(const FEnv& SudoEnv, st_id WebsiteId, const FJson& Content)
	{
		const Studio::FValidation Checked = CheckPageForSite(SudoEnv, WebsiteId, Content);
		if (!Checked.bOk)
		{
			throw FValidationError(Checked.Text());
		}
	}

	inline std::string PageTitle(const FJson& Content)
	{
		if (Content.is_object() && Content.contains("tree") && Content["tree"].is_object() && Content["tree"].contains("root") && Content["tree"]["root"].is_object())
		{
			const FJson& Root = Content["tree"]["root"];
			if (Root.contains("props") && Root["props"].is_object() && Root["props"].contains("title") && Root["props"]["title"].is_string())
			{
				return Root["props"]["title"].get<std::string>();
			}
		}
		if (Content.is_object() && Content.contains("name") && Content["name"].is_string())
		{
			return Content["name"].get<std::string>();
		}
		return "Untitled page";
	}

	inline std::string PageName(const FJson& Content)
	{
		return Content.is_object() && Content.contains("name") && Content["name"].is_string() ? Content["name"].get<std::string>() : std::string();
	}

	inline std::string PageUrlPath(const FJson& Content)
	{
		return Content.is_object() && Content.contains("url_path") && Content["url_path"].is_string() ? Content["url_path"].get<std::string>() : std::string("/");
	}

	// Whether a validated page tree names this attachment in an image block.
	// review: fable: public asset exposure is derived from current published page trees, never from draft content.
	inline bool ContentUsesAttachment(const FJson& Content, st_id AttachmentId)
	{
		if (!Content.is_object() || !Content.contains("tree") || !Content["tree"].is_object() || !Content["tree"].contains("root"))
		{
			return false;
		}
		std::vector<const FJson*> Stack{&Content["tree"]["root"]};
		while (!Stack.empty())
		{
			const FJson* Node = Stack.back();
			Stack.pop_back();
			if (!Node->is_object())
			{
				continue;
			}
			if (Node->contains("type") && (*Node)["type"].is_string() && (*Node)["type"].get<std::string>() == "site.image" && Node->contains("props") && (*Node)["props"].is_object())
			{
				const FJson& Asset = (*Node)["props"].value("asset", FJson::object());
				if (Asset.is_object() && Asset.value("attachment_id", int64_t(0)) == AttachmentId)
				{
					return true;
				}
			}
			if (Node->contains("slots") && (*Node)["slots"].is_object())
			{
				for (const auto& [Slot, Children] : (*Node)["slots"].items())
				{
					if (Children.is_array())
					{
						for (const FJson& Child : Children)
						{
							Stack.push_back(&Child);
						}
					}
				}
			}
		}
		return false;
	}

} // namespace Website
