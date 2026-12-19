// Studio's generic block registry, tree validator, bounded JSON reader and lifecycle, tested without websites.
#include "worlds/LoginWorld.h"

#include <studio/StudioLifecycle.h>
#include <website/WebsiteBlocks.h>

#include <cstdio>
#include <string>
#include <vector>

using namespace Strata;

namespace
{

	std::string IdOf(int Number)
	{
		char Tail[12];
		std::snprintf(Tail, sizeof Tail, "%08x", static_cast<unsigned>(Number));
		return std::string(24, '0') + Tail;
	}

	Studio::FJson Block(const std::string& Id, const std::string& Type, const Studio::FJson& Props, const Studio::FJson& Body = nullptr)
	{
		Studio::FJson Out{{"id", Id}, {"type", Type}, {"version", 1}, {"props", Props}};
		if (!Body.is_null())
		{
			Out["slots"] = Studio::FJson{{"body", Body}};
		}
		return Out;
	}

	Studio::FJson TextNode(const std::string& Text, const Studio::FJson& Marks = nullptr)
	{
		Studio::FJson Out{{"type", "text"}, {"text", Text}};
		if (!Marks.is_null())
		{
			Out["marks"] = Marks;
		}
		return Out;
	}

	Studio::FJson RichContent()
	{
		Studio::FJson Marks = Studio::FJson::array({Studio::FJson{{"type", "strong"}},
		                                            Studio::FJson{{"type", "em"}},
		                                            Studio::FJson{{"type", "link"}, {"attrs", Studio::FJson{{"href", "https://example.org/a?b=1#c"}}}}});
		Studio::FJson Paragraph = Studio::FJson{{"type", "paragraph"}, {"content", Studio::FJson::array({TextNode("Some ", nullptr), TextNode("linked text", Marks)})}};
		Studio::FJson Heading = Studio::FJson{{"type", "heading"}, {"attrs", Studio::FJson{{"level", 3}}}, {"content", Studio::FJson::array({TextNode("Sub", nullptr)})}};
		Studio::FJson Item = Studio::FJson{{"type", "list_item"}, {"content", Studio::FJson::array({Paragraph})}};
		Studio::FJson Bullets = Studio::FJson{{"type", "bullet_list"}, {"content", Studio::FJson::array({Item})}};
		Studio::FJson Ordered = Studio::FJson{{"type", "ordered_list"}, {"attrs", Studio::FJson{{"start", 3}}}, {"content", Studio::FJson::array({Item})}};
		Studio::FJson Quote = Studio::FJson{{"type", "blockquote"}, {"content", Studio::FJson::array({Paragraph})}};
		return Studio::FJson{{"type", "doc"}, {"content", Studio::FJson::array({Paragraph, Heading, Bullets, Ordered, Quote})}};
	}

	Studio::FJson PageTree(int AttachmentId = 5)
	{
		Studio::FJson Body = Studio::FJson::array();
		Body.push_back(Block(IdOf(2), "site.heading", Studio::FJson{{"level", 2}, {"text", "Heading"}, {"tone", "ink"}}));
		Body.push_back(Block(IdOf(3), "site.rich_text", Studio::FJson{{"content", RichContent()}}));
		Body.push_back(Block(IdOf(4), "site.image", Studio::FJson{{"asset", Studio::FJson{{"attachment_id", AttachmentId}, {"alt", "A picture"}, {"decorative", false}}}, {"width", "wide"}}));
		Studio::FJson Card = Block(IdOf(6), "site.card", Studio::FJson{{"tone", "soft"}, {"outlined", true}}, Studio::FJson::array({Block(IdOf(7), "site.heading", Studio::FJson{{"level", 3}, {"text", "Card"}, {"tone", "muted"}})}));
		Studio::FJson Section = Block(IdOf(8), "site.section", Studio::FJson{{"tone", "accent"}, {"width", "narrow"}, {"spacing", "roomy"}}, Studio::FJson::array({Card}));
		Body.push_back(Section);
		Studio::FJson Root = Block(IdOf(1), "site.page", Studio::FJson{{"title", "Page title"}, {"width", "wide"}}, Body);
		return Studio::FJson{{"format", "strata.blocks"}, {"formatVersion", 1}, {"root", Root}};
	}

	Studio::FJson PageContent()
	{
		return Studio::FJson{{"format", "strata.page"}, {"formatVersion", 1}, {"name", "Home"}, {"url_path", "/"}, {"tree", PageTree()}};
	}

	Studio::FValidation Check(const Studio::FBlockRegistry& Registry, const Studio::FJson& Content, std::vector<st_id> Assets = {5})
	{
		return Website::CheckPageContent(Registry, Content, Assets);
	}

	struct FStudioRuleWorld : FLoginWorld
	{
		FStudioRuleWorld()
			: FLoginWorld(true, {"sale", "thide", "studio"})
		{
		}
	};

} // namespace

static void StudioReaderTests()
{
	Run("studio: bounded JSON reader refuses duplicate keys, deep nesting, oversize text and malformed JSON", []
	{
		CHECK(Studio::ParseJson(R"({"a":1,"b":[true,null,"x"]})").bOk);
		CHECK(!Studio::ParseJson(R"({"a":1,"a":2})").bOk);
		CHECK(!Studio::ParseJson(R"({"a":1,"\u0061":2})").bOk);
		CHECK(!Studio::ParseJson("{broken").bOk);
		CHECK(!Studio::ParseJson("").bOk);
		CHECK(!Studio::ParseJson(std::string(65, '[') + std::string(65, ']')).bOk);
		CHECK(!Studio::ParseJson(std::string(5, ' ')).bOk);
		CHECK(!Studio::ParseJson(R"({"a":"x"})", 4).bOk);
		Studio::FJsonRead Escaped = Studio::ParseJson(R"({"\u0061":"\u20ac","b":"line\nnext"})");
		CHECK(Escaped.bOk);
		CHECK_EQ(std::string(Escaped.Value["a"]), std::string("\xE2\x82\xAC"));
		CHECK_EQ(std::string(Escaped.Value["b"]), std::string("line\nnext"));
		CHECK_EQ(Studio::EscapeHtml("<b>&\"'"), std::string("&lt;b&gt;&amp;&quot;&#39;"));
		CHECK(Studio::IsCleanText("Spa\u00DF \xE2\x82\xAC"));
		CHECK(!Studio::IsCleanText(std::string("bad\x01text")));
		CHECK(!Studio::IsCleanText(std::string("bad\x7ftext")));
		CHECK(Studio::IsCleanText("line\nnext", true));
		CHECK(!Studio::IsCleanText("line\nnext"));
	});
	Run("studio: only safe absolute http and https URLs are accepted", []
	{
		for (const char* Good : {"https://example.org/a?b=1#c", "http://example.org:8080/x%20y", "http://127.0.0.1:65535/", "https://[::1]/x"})
		{
			CHECK(Studio::IsSafeUrl(Good));
		}
		for (const char* Bad : {"", "javascript:alert(1)", "JaVaScRiPt:alert(1)", "data:text/html,x", "ftp://example.org/x", "//example.org/x", "http://", "http:///x", "http://user@example.org/",
		                        "http://example.org:0/", "http://example.org:65536/", "http://example.org/a b", "http://example.org/a\\b", "http://example.org/%zz", "https://example.org/<x>",
		                        "https://example.org/\"x\"", "https://example.org/a`b", "https://example.org/a\n"})
		{
			CHECK(!Studio::IsSafeUrl(Bad));
		}
		CHECK(!Studio::IsSafeUrl("https://example.org/" + std::string(Studio::MostLinkChars, 'a')));
		CHECK(Studio::IsSafeUrl("https://example.org/" + std::string(Studio::MostLinkChars - 20, 'a')));
		CHECK_EQ(*Studio::NormalizeUrlPath(" About/Offer/ "), std::string("/about/offer"));
		CHECK(!Studio::NormalizeUrlPath("../secret"));
		CHECK(!Studio::NormalizeUrlPath("/a//b"));
		CHECK(!Studio::NormalizeUrlPath("/a?b=1"));
		CHECK_EQ(*Studio::NormalizeKey("Help-Desk-2", 40), std::string("help-desk-2"));
		CHECK(!Studio::NormalizeKey("Help Desk", 40));
		CHECK(!Studio::NormalizeKey("-bad", 40));
	});
}

static void StudioValidatorTests()
{
	Run("studio: the generic validator accepts every site block and rich-text form", []
	{
		Studio::FBlockRegistry Registry;
		Website::RegisterSiteBlocks(Registry);
		CHECK(Check(Registry, PageContent()).bOk);
		CHECK(Website::ContentUsesAttachment(PageContent(), 5));
		CHECK(!Website::ContentUsesAttachment(PageContent(), 6));
		CHECK_EQ(Website::PageTitle(PageContent()), std::string("Page title"));
		CHECK_EQ(Website::CanonicalPageContent(Studio::FJson{{"name", " Home "}, {"url_path", "About/"}, {"format", "strata.page"}})["url_path"], std::string("/about"));
	});
	Run("studio: validator refuses unknown types, properties, slots, invalid tokens, ids and bounds", []
	{
		Studio::FBlockRegistry Registry;
		Website::RegisterSiteBlocks(Registry);
		auto Bad = [&](Studio::FJson Content, const char* Code, const char* PathPart = "")
		{
			const Studio::FValidation Checked = Check(Registry, Content);
			CHECK(!Checked.bOk);
			CHECK(Has(Checked.Text(), Code));
			CHECK(Has(Checked.Path, PathPart));
		};
		Studio::FJson Content = PageContent();
		Content["format"] = "other";
		Bad(Content, "unsupported_format", "page.format");
		Content = PageContent();
		Content["tree"]["formatVersion"] = 2;
		Bad(Content, "unsupported_version", "tree.formatVersion");
		Content = PageContent();
		Content["tree"]["extra"] = true;
		Bad(Content, "invalid_tree", "tree");
		Content = PageContent();
		Content["extra"] = true;
		Bad(Content, "invalid_page", "page");
		Content = PageContent();
		Content["name"] = " ";
		Bad(Content, "text_empty", "page.name");
		Content = PageContent();
		Content["url_path"] = "/About";
		Bad(Content, "invalid_url_path", "page.url_path");
		Content = PageContent();
		Content["tree"]["root"]["type"] = "site.section";
		Bad(Content, "wrong_type", "root.type");
		Content = PageContent();
		Content["tree"]["root"]["slots"]["body"][0]["type"] = "site.script";
		Bad(Content, "wrong_slot_child", "root.slots.body[0]");
		Content = PageContent();
		Content["tree"]["root"]["slots"]["body"][0]["version"] = 2;
		Bad(Content, "unsupported_version", "root.slots.body[0].version");
		Content = PageContent();
		Content["tree"]["root"]["slots"]["body"][0]["props"]["style"] = "color:red";
		Bad(Content, "unknown_property", "root.slots.body[0].props.style");
		Content = PageContent();
		Content["tree"]["root"]["slots"]["body"][0]["props"].erase("tone");
		Bad(Content, "missing_property", "root.slots.body[0].props.tone");
		Content = PageContent();
		Content["tree"]["root"]["slots"]["body"][0]["props"]["level"] = 1;
		Bad(Content, "out_of_range", "root.slots.body[0].props.level");
		Content = PageContent();
		Content["tree"]["root"]["slots"]["body"][0]["props"]["level"] = 5;
		Bad(Content, "out_of_range", "root.slots.body[0].props.level");
		Content = PageContent();
		Content["tree"]["root"]["slots"]["body"][0]["props"]["tone"] = "loud";
		Bad(Content, "unknown_token", "root.slots.body[0].props.tone");
		Content = PageContent();
		Content["tree"]["root"]["slots"]["body"][1]["id"] = Content["tree"]["root"]["slots"]["body"][0]["id"];
		Bad(Content, "duplicate_id", "root.slots.body[1].id");
		Content = PageContent();
		Content["tree"]["root"]["slots"]["body"][0]["id"] = "short";
		Bad(Content, "invalid_id", "root.slots.body[0].id");
		Content = PageContent();
		Content["tree"]["root"]["slots"]["body"][3]["price"] = 1;
		Bad(Content, "unknown_key", "root.slots.body[3]");
		Content = PageContent();
		Content["tree"]["root"]["slots"]["body"][3]["props"].erase("spacing");
		Bad(Content, "missing_property", "root.slots.body[3].props.spacing");
		Content = PageContent();
		Content["tree"]["root"]["slots"]["body"][3] = Block(IdOf(15), "site.section", Studio::FJson{{"tone", "plain"}, {"width", "wide"}, {"spacing", "compact"}},
		                                                    Studio::FJson::array({Block(IdOf(16), "site.section", Studio::FJson{{"tone", "plain"}, {"width", "wide"}, {"spacing", "compact"}}, Studio::FJson::array())}));
		Bad(Content, "wrong_slot_child", "root.slots.body[3].slots.body[0]");
		Content = PageContent();
		Content["tree"]["root"]["slots"]["other"] = Studio::FJson::array();
		Bad(Content, "unknown_slot", "root.slots.other");
		Content = PageContent();
		Content["tree"]["root"]["slots"]["body"][3]["props"]["asset"] = true;
		Bad(Content, "unknown_property", "root.slots.body[3].props.asset");
		Content = PageContent();
		Content["tree"]["root"]["slots"]["body"].push_back(Block(IdOf(17), "site.heading", Studio::FJson{{"level", 2}, {"text", std::string(16 * 1024 + 1, 'a')}, {"tone", "ink"}}));
		Bad(Content, "text_length", "root.slots.body[4].props.text");
		Content = PageContent();
		Studio::FJson Root = Content["tree"]["root"];
		Studio::FJson Body = Studio::FJson::array();
		for (int At = 0; At < 201; ++At)
		{
			Body.push_back(Block(IdOf(1000 + At), "site.heading", Studio::FJson{{"level", 2}, {"text", "x"}, {"tone", "ink"}}));
		}
		Root["slots"]["body"] = Body;
		Content["tree"]["root"] = Root;
		Bad(Content, "slot_size", "root.slots.body");
	});
	Run("studio: validator checks the closed rich-text schema and every limit", []
	{
		Studio::FBlockRegistry Registry;
		Website::RegisterSiteBlocks(Registry);
		auto RichAt = [&](Studio::FJson Doc)
		{
			Studio::FJson Content = PageContent();
			Content["tree"]["root"]["slots"]["body"][1]["props"]["content"] = std::move(Doc);
			return Check(Registry, Content);
		};
		auto BadRich = [&](Studio::FJson Doc, const char* Code)
		{
			const Studio::FValidation Checked = RichAt(std::move(Doc));
			CHECK(!Checked.bOk);
			CHECK(Has(Checked.Text(), Code));
		};
		Studio::FJson Doc = RichContent();
		Doc["content"].push_back(Studio::FJson{{"type", "script"}, {"text", "alert(1)"}});
		BadRich(Doc, "unknown_rich_node");
		Doc = RichContent();
		Doc["content"][0]["content"][0]["marks"] = Studio::FJson::array({Studio::FJson{{"type", "strike"}}});
		BadRich(Doc, "unknown_mark");
		Doc = RichContent();
		Doc["content"][0]["content"][0]["marks"] = Studio::FJson::array({Studio::FJson{{"type", "strong"}, {"attrs", Studio::FJson{{"x", 1}}}}});
		BadRich(Doc, "unknown_attribute");
		Doc = RichContent();
		Doc["content"][0]["content"][0]["marks"] = Studio::FJson::array({Studio::FJson{{"type", "strong"}}, Studio::FJson{{"type", "strong"}}});
		BadRich(Doc, "duplicate_mark");
		Doc = RichContent();
		Doc["content"][0]["content"][0]["marks"] = Studio::FJson::array({Studio::FJson{{"type", "link"}, {"attrs", Studio::FJson{{"href", "javascript:alert(1)"}}}}});
		BadRich(Doc, "unsafe_url");
		Doc = RichContent();
		Doc["content"][0]["content"][0]["marks"] = Studio::FJson::array({Studio::FJson{{"type", "strong"}}});
		Doc["content"][0]["content"][0]["marks"][0]["attrs"] = Studio::FJson{{"x", true}};
		BadRich(Doc, "unknown_attribute");
		Doc = RichContent();
		Doc["content"][0]["attrs"] = Studio::FJson{{"level", 2}};
		BadRich(Doc, "unknown_key");
		Doc = RichContent();
		Doc["content"][1]["attrs"]["level"] = 5;
		BadRich(Doc, "out_of_range");
		Doc = RichContent();
		Doc["content"][3]["attrs"]["start"] = 0;
		BadRich(Doc, "out_of_range");
		Doc = RichContent();
		Doc["content"][2]["content"][0]["content"] = Studio::FJson::array({TextNode("direct", nullptr)});
		BadRich(Doc, "wrong_slot_child");
		Doc = RichContent();
		Doc["content"][4]["content"] = Studio::FJson::array();
		BadRich(Doc, "child_count");
		Doc = RichContent();
		Doc["content"][0]["content"][0]["text"] = "";
		BadRich(Doc, "text_value");
		Doc = RichContent();
		Doc["content"][0]["content"][0]["text"] = std::string("bad\x01", 4);
		BadRich(Doc, "text_value");
		Doc = Studio::FJson{{"type", "doc"}, {"content", Studio::FJson::array()}};
		CHECK(RichAt(Doc).bOk);
		// 2,001 text nodes across three paragraphs: over the page-wide rich-text node limit.
		Doc = Studio::FJson{{"type", "doc"}, {"content", Studio::FJson::array()}};
		for (int Paragraph = 0; Paragraph < 3; ++Paragraph)
		{
			Studio::FJson Inline = Studio::FJson::array();
			const int Count = Paragraph == 2 ? 1 : 1000;
			for (int At = 0; At < Count; ++At)
			{
				Inline.push_back(TextNode("x", nullptr));
			}
			Doc["content"].push_back(Studio::FJson{{"type", "paragraph"}, {"content", Inline}});
		}
		BadRich(Doc, "too_many_rich_nodes");
	});
	Run("studio: validator checks assets, tree size, node count and arbitrary block nesting depth", []
	{
		Studio::FBlockRegistry Registry;
		Website::RegisterSiteBlocks(Registry);
		Studio::FJson Content = PageContent();
		Content["tree"]["root"]["slots"]["body"][2]["props"]["asset"]["attachment_id"] = 99;
		CHECK(Has(Check(Registry, Content).Text(), "unknown_asset"));
		Content = PageContent();
		Content["tree"]["root"]["slots"]["body"][2]["props"]["asset"]["alt"] = "";
		CHECK(Has(Check(Registry, Content).Text(), "missing_alt"));
		Content = PageContent();
		Content["tree"]["root"]["slots"]["body"][2]["props"]["asset"]["decorative"] = true;
		CHECK(Has(Check(Registry, Content).Text(), "decorative_alt"));
		Content = PageContent();
		Content["tree"]["root"]["slots"]["body"][2]["props"]["asset"]["extra"] = true;
		CHECK(Has(Check(Registry, Content).Text(), "unknown_property"));
		// Over 1 MiB of tree before traversal can parse unwieldy depth.
		Content = PageContent();
		Studio::FJson BigBody = Studio::FJson::array();
		for (int At = 0; At < 200; ++At)
		{
			BigBody.push_back(Block(IdOf(100 + At), "site.heading", Studio::FJson{{"level", 2}, {"text", std::string(6000, 'a')}, {"tone", "ink"}}));
		}
		Content["tree"]["root"]["slots"]["body"] = BigBody;
		CHECK(Has(Check(Registry, Content).Text(), "tree_too_large"));
		// 2,001 blocks: root + 10 sections + 199 headings each.
		Content = PageContent();
		Studio::FJson Sections = Studio::FJson::array();
		int Next = 1000;
		for (int Section = 0; Section < 10; ++Section)
		{
			Studio::FJson Headings = Studio::FJson::array();
			for (int At = 0; At < 199; ++At)
			{
				Headings.push_back(Block(IdOf(++Next), "site.heading", Studio::FJson{{"level", 2}, {"text", "x"}, {"tone", "ink"}}));
			}
			Sections.push_back(Block(IdOf(++Next), "site.section", Studio::FJson{{"tone", "plain"}, {"width", "wide"}, {"spacing", "normal"}}, Headings));
		}
		Content["tree"]["root"]["slots"]["body"] = Sections;
		CHECK(Has(Check(Registry, Content).Text(), "too_many_blocks"));
		// A synthetic recursive type proves the depth guard itself (site.* never nests that far).
		Studio::FBlockTypeDef Group{"test.group", 1, {}, {Studio::SlotDef("body", {"test.group"}, 0, 1)}, {"test"}};
		Registry.Register(Group);
		Studio::FJson Node = Block(IdOf(5000), "test.group", Studio::FJson::object(), Studio::FJson::array());
		for (int Step = 0; Step < 24; ++Step)
		{
			Node = Block(IdOf(5001 + Step), "test.group", Studio::FJson::object(), Studio::FJson::array({Node}));
		}
		const Studio::FJson DeepTree{{"format", "strata.blocks"}, {"formatVersion", 1}, {"root", Node}};
		const Studio::FValidation Deep = Registry.ValidateTree("test.group", DeepTree, {});
		CHECK(!Deep.bOk && Has(Deep.Text(), "too_deep"));
	});
}

static void StudioLifecycleTests()
{
	Run("studio: change sets, previews, publication and rollback work for a generic entity with no website app", []
	{
		const FStudioRuleWorld World;
		std::vector<st_id> Events;
		FRecordset ChangeSet;
		AsSystem([&](FEnv& Env)
		{
			const std::string First = Studio::DumpJson(Studio::FJson{{"title", "One"}, {"body", Studio::FJson::array({1, 2})}});
			ChangeSet = Studio::CreateChangeSet(Env, "Generic demo", "", World.Company, "demo.thing", "42", First, 0);
			CHECK_EQ(std::string(ChangeSet.Get("state").AsStr()), std::string("draft"));
			CHECK_EQ(ChangeSet.Get("author_id").AsInt(), Env.Uid());
			const std::string Second = Studio::DumpJson(Studio::FJson{{"title", "Two"}});
			const FRecordset FirstDraft = Base::Search(Env["studio.draft_revision"], FDomain{{"change_set_id", ST_EQ, FValue::Ref(ChangeSet.Id())}});
			ChangeSet = Studio::AppendDraft(Env, ChangeSet.Id(), FirstDraft.Get("digest").AsStr(), Second);
			CHECK_EQ(ChangeSet.Get("current_draft_revision_id").AsInt(), Base::Search(Env["studio.draft_revision"], FDomain{{"change_set_id", ST_EQ, FValue::Ref(ChangeSet.Id())}}.OrderBy("number desc").Limit(1)).Id());
			const FRecordset Preview = Studio::PreviewChangeSet(Env, ChangeSet.Id());
			CHECK_EQ(std::string(Preview.Get("state").AsStr()), std::string("previewed"));
			CHECK_ERROR("the draft changed", Studio::PublishChangeSet(Env, ChangeSet.Id(), "")); // the digest its publisher saw is always said
			const FRecordset Published = Studio::PublishChangeSet(Env, ChangeSet.Id(), Studio::LoadOne(Env, "studio.draft_revision", ChangeSet.Get("current_draft_revision_id").AsInt()).Get("digest").AsStr());
			CHECK_EQ(Published.Get("number").AsInt(), 1);
			CHECK_EQ(std::string(Published.Get("entity_kind").AsStr()), std::string("demo.thing"));
			CHECK_EQ(Published.Get("generation").AsInt(), 1);
			const FRecordset Entity = Base::Search(Env["studio.entity"], FDomain{{"entity_kind", ST_EQ, "demo.thing"}, {"entity_key", ST_EQ, "42"}});
			CHECK_EQ(Entity.Get("current_published_revision_id").AsInt(), Published.Id());
			CHECK_EQ(Base::SearchCount(Env["studio.event"], FDomain{{"change_set_id", ST_EQ, FValue::Ref(ChangeSet.Id())}}), 4); // saved twice, previewed, published
			for (const FRecordset Event : Base::Search(Env["studio.event"], FDomain{{"change_set_id", ST_EQ, FValue::Ref(ChangeSet.Id())}}.OrderBy("id")))
			{
				Events.push_back(Event.Id());
			}
			CHECK_EQ(Base::SearchCount(Env["studio.published_revision"], FDomain{{"entity_kind", ST_EQ, "demo.thing"}}), 1);
			Env.Commit();
		});
		CHECK_EQ(Events.size(), size_t(4));
		// A second revision and a rollback through a new publication, all in Studio alone.
		AsSystem([&](FEnv& Env)
		{
			const st_id FirstRevision = Base::Search(Env["studio.published_revision"], FDomain{{"entity_kind", ST_EQ, "demo.thing"}}.OrderBy("number")).Id();
			const FRecordset Next = Studio::CreateChangeSet(Env, "Second", "", World.Company, "demo.thing", "42", Studio::DumpJson(Studio::FJson{{"title", "Two"}}), FirstRevision);
			Studio::PreviewChangeSet(Env, Next.Id());
			const FRecordset Published = Studio::PublishChangeSet(Env, Next.Id(), Studio::LoadOne(Env, "studio.draft_revision", Next.Get("current_draft_revision_id").AsInt()).Get("digest").AsStr());
			CHECK_EQ(Published.Get("number").AsInt(), 2);
			const FRecordset Restored = Studio::RollbackPublishedRevision(Env, FirstRevision);
			CHECK_EQ(Restored.Get("number").AsInt(), 3);
			CHECK(Restored.Id() != FirstRevision);
			CHECK_EQ(std::string(Restored.Get("content").AsStr()), std::string(Base::Search(Env["studio.published_revision"], FDomain{{"id", ST_EQ, FirstRevision}}).Get("content").AsStr()));
			CHECK_EQ(Base::SearchCount(Env["studio.published_revision"], FDomain{{"entity_kind", ST_EQ, "demo.thing"}}), 3);
			Env.Commit();
		});
	});
}

static const FArea GArea("studio", {}, []
{
	StudioReaderTests();
	StudioValidatorTests();
	StudioLifecycleTests();
});
