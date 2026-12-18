// The C++ public HTML renderer (WebsiteHtml.h): fixed semantic templates, escaped text, checked URLs and no script.
#include "WebsiteHtml.h"

#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

namespace Website
{

	namespace
	{

		// The object under `Key`, or an empty one: a reference into `Object` itself, never a copy, so a text view taken
		// from it lives as long as the tree does (value() returned a copy, and a link's address was read after it died).
		// review: fable: every text view the renderer writes out must point into the stored tree.
		const Studio::FJson& ObjectAt(const Studio::FJson& Object, const char* Key)
		{
			static const Studio::FJson Empty = Studio::FJson::object();
			if (!Object.is_object())
			{
				return Empty;
			}
			const auto Found = Object.find(Key);
			return Found != Object.end() && Found->is_object() ? *Found : Empty;
		}

		std::string_view StringOf(const Studio::FJson& Object, const char* Key, std::string_view Fallback = {})
		{
			return Object.is_object() && Object.contains(Key) && Object[Key].is_string() ? std::string_view(Object[Key].get_ref<const std::string&>()) : Fallback;
		}

		int64_t IntOf(const Studio::FJson& Object, const char* Key, int64_t Fallback = 0)
		{
			return Object.is_object() && Object.contains(Key) && Studio::IsWholeNumber(Object[Key]) ? Object[Key].get<int64_t>() : Fallback;
		}

		bool BoolOf(const Studio::FJson& Object, const char* Key)
		{
			return Object.is_object() && Object.contains(Key) && Object[Key].is_boolean() && Object[Key].get<bool>();
		}

		bool HasMark(const Studio::FJson& Node, std::string_view Kind, std::string_view* OutHref = nullptr)
		{
			if (!Node.contains("marks") || !Node["marks"].is_array())
			{
				return false;
			}
			for (const Studio::FJson& Mark : Node["marks"])
			{
				if (!Mark.is_object() || StringOf(Mark, "type") != Kind)
				{
					continue;
				}
				if (OutHref)
				{
					const Studio::FJson& Attributes = ObjectAt(Mark, "attrs");
					*OutHref = StringOf(Attributes, "href");
				}
				return true;
			}
			return false;
		}

		void RenderInline(const Studio::FJson& Node, std::string& Out)
		{
			if (!Node.is_object())
			{
				return;
			}
			const std::string_view Type = StringOf(Node, "type");
			if (Type == "hard_break")
			{
				Out += "<br>";
				return;
			}
			if (Type != "text")
			{
				return;
			}
			std::string_view Href;
			const bool bLink = HasMark(Node, "link", &Href);
			const bool bStrong = HasMark(Node, "strong");
			const bool bEm = HasMark(Node, "em");
			const bool bSafeLink = bLink && Studio::IsSafeUrl(Href);
			if (bSafeLink)
			{
				Out += "<a href=\"" + Studio::EscapeHtml(Href) + "\" rel=\"noopener noreferrer nofollow\">";
			}
			if (bStrong)
			{
				Out += "<strong>";
			}
			if (bEm)
			{
				Out += "<em>";
			}
			Out += Studio::EscapeHtml(StringOf(Node, "text"));
			if (bEm)
			{
				Out += "</em>";
			}
			if (bStrong)
			{
				Out += "</strong>";
			}
			if (bSafeLink)
			{
				Out += "</a>";
			}
		}

		void RenderInlineChildren(const Studio::FJson& Node, std::string& Out)
		{
			if (Node.contains("content") && Node["content"].is_array())
			{
				for (const Studio::FJson& Child : Node["content"])
				{
					RenderInline(Child, Out);
				}
			}
		}

		void RenderRichNode(const Studio::FJson& Node, std::string& Out, int Depth);

		void RenderRichChildren(const Studio::FJson& Node, std::string& Out, int Depth)
		{
			if (Node.contains("content") && Node["content"].is_array())
			{
				for (const Studio::FJson& Child : Node["content"])
				{
					RenderRichNode(Child, Out, Depth + 1);
				}
			}
		}

		// review: fable: fixed rich-text tags only; every text is escaped and unknown shapes emit nothing, never raw markup.
		// Fixed rich-text tags only; any shape the validator did not allow yields nothing rather than raw markup.
		void RenderRichNode(const Studio::FJson& Node, std::string& Out, int Depth)
		{
			if (!Node.is_object() || Depth > 22)
			{
				return;
			}
			const std::string_view Type = StringOf(Node, "type");
			if (Type == "doc")
			{
				RenderRichChildren(Node, Out, Depth);
			}
			else if (Type == "paragraph")
			{
				Out += "<p>";
				RenderInlineChildren(Node, Out);
				Out += "</p>";
			}
			else if (Type == "heading")
			{
				const Studio::FJson& Attributes = ObjectAt(Node, "attrs");
				const int64_t Level = std::clamp<int64_t>(IntOf(Attributes, "level", 2), 2, 4);
				Out += "<h" + std::to_string(Level) + ">";
				RenderInlineChildren(Node, Out);
				Out += "</h" + std::to_string(Level) + ">";
			}
			else if (Type == "bullet_list" || Type == "ordered_list")
			{
				const bool bOrdered = Type == "ordered_list";
				Out += bOrdered ? "<ol" : "<ul";
				if (bOrdered && Node.contains("attrs") && Node["attrs"].is_object() && Node["attrs"].contains("start") && Studio::IsWholeNumber(Node["attrs"]["start"]))
				{
					Out += " start=\"" + std::to_string(IntOf(Node["attrs"], "start", 1)) + "\"";
				}
				Out += ">";
				RenderRichChildren(Node, Out, Depth);
				Out += bOrdered ? "</ol>" : "</ul>";
			}
			else if (Type == "list_item")
			{
				Out += "<li>";
				RenderRichChildren(Node, Out, Depth);
				Out += "</li>";
			}
			else if (Type == "blockquote")
			{
				Out += "<blockquote>";
				RenderRichChildren(Node, Out, Depth);
				Out += "</blockquote>";
			}
		}

		void RenderSlots(const Studio::FJson& Node, std::string_view Slot, std::string_view SiteKey, std::string& Out, int Depth);

		void RenderHeading(const Studio::FJson& Props, std::string& Out)
		{
			const int64_t Level = std::clamp<int64_t>(IntOf(Props, "level", 2), 2, 4);
			const std::string Tone(Studio::EnumToken(StringOf(Props, "tone", "ink"), {"ink", "muted", "accent"}, "ink"));
			Out += "<h" + std::to_string(Level) + " class=\"site-heading site-tone-" + Tone + "\">" + Studio::EscapeHtml(StringOf(Props, "text")) + "</h" + std::to_string(Level) + ">";
		}

		void RenderImage(const Studio::FJson& Props, std::string_view SiteKey, std::string& Out)
		{
			const Studio::FJson& Asset = ObjectAt(Props, "asset");
			const int64_t AttachmentId = IntOf(Asset, "attachment_id");
			const bool bDecorative = BoolOf(Asset, "decorative");
			const std::string Alt = bDecorative ? std::string() : std::string(StringOf(Asset, "alt"));
			const std::string Width(Studio::EnumToken(StringOf(Props, "width", "content"), {"content", "wide"}, "content"));
			Out += "<figure class=\"site-figure site-figure-" + Width + "\">";
			Out += "<img src=\"/site/" + Studio::EscapeHtml(SiteKey) + "/assets/" + std::to_string(AttachmentId) + "\" alt=\"" + Studio::EscapeHtml(Alt) +
			       "\" loading=\"lazy\" decoding=\"async\">";
			Out += "</figure>";
		}

		void RenderBlock(const Studio::FJson& Node, std::string_view SiteKey, std::string& Out, int Depth)
		{
			if (!Node.is_object() || Depth > 24)
			{
				return;
			}
			const std::string_view Type = StringOf(Node, "type");
			const Studio::FJson& Props = ObjectAt(Node, "props");
			if (Type == "site.heading")
			{
				RenderHeading(Props, Out);
			}
			else if (Type == "site.rich_text")
			{
				const Studio::FJson& Content = ObjectAt(Props, "content");
				Out += "<div class=\"site-rich\">";
				RenderRichNode(Content, Out, 0);
				Out += "</div>";
			}
			else if (Type == "site.image")
			{
				RenderImage(Props, SiteKey, Out);
			}
			else if (Type == "site.section")
			{
				const std::string Tone(Studio::EnumToken(StringOf(Props, "tone", "plain"), {"plain", "soft", "accent"}, "plain"));
				const std::string Width(Studio::EnumToken(StringOf(Props, "width", "wide"), {"narrow", "wide"}, "wide"));
				const std::string Spacing(Studio::EnumToken(StringOf(Props, "spacing", "normal"), {"compact", "normal", "roomy"}, "normal"));
				Out += "<section class=\"site-section site-tone-" + Tone + " site-space-" + Spacing + "\"><div class=\"site-frame site-frame-" + Width + "\">";
				RenderSlots(Node, "body", SiteKey, Out, Depth + 1);
				Out += "</div></section>";
			}
			else if (Type == "site.card")
			{
				const std::string Tone(Studio::EnumToken(StringOf(Props, "tone", "plain"), {"plain", "soft"}, "plain"));
				const bool bOutlined = BoolOf(Props, "outlined");
				Out += "<article class=\"site-card site-card-" + Tone + (bOutlined ? " site-card-outlined" : "") + "\">";
				RenderSlots(Node, "body", SiteKey, Out, Depth + 1);
				Out += "</article>";
			}
		}

		void RenderSlots(const Studio::FJson& Node, std::string_view Slot, std::string_view SiteKey, std::string& Out, int Depth)
		{
			if (Depth > 24 || !Node.is_object() || !Node.contains("slots") || !Node["slots"].is_object() || !Node["slots"].contains(Slot) || !Node["slots"][Slot].is_array())
			{
				return;
			}
			for (const Studio::FJson& Child : Node["slots"][Slot])
			{
				RenderBlock(Child, SiteKey, Out, Depth);
			}
		}

	} // namespace

	// review: fable: public renderer escaping/URL gate: titles, site name and text are escaped; classes are validated tokens; no script.
	std::string RenderPageHtml(const Studio::FJson& Content, std::string_view SiteName, std::string_view SiteKey, bool bPreview)
	{
		const Studio::FJson& Tree = ObjectAt(Content, "tree");
		const Studio::FJson& Root = ObjectAt(Tree, "root");
		const Studio::FJson& Props = ObjectAt(Root, "props");
		const std::string Title = Studio::EscapeHtml(PageTitle(Content));
		const std::string Width(Studio::EnumToken(StringOf(Props, "width", "wide"), {"narrow", "wide"}, "wide"));
		std::string Body;
		Body.reserve(8192);
		Body += "<!doctype html>\n<html lang=\"en\">\n<head>\n<meta charset=\"utf-8\">\n<meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">\n";
		Body += "<meta name=\"referrer\" content=\"same-origin\">\n<title>" + Title + "</title>\n<link rel=\"stylesheet\" href=\"/site/studio.css\">\n</head>\n";
		Body += "<body class=\"site-body\">";
		if (bPreview)
		{
			Body += "<div class=\"studio-preview-banner\" role=\"status\">Preview: this page is not published yet.</div>";
		}
		Body += "<a class=\"site-skip\" href=\"#main\">Skip to content</a>";
		Body += "<header class=\"site-header\"><div class=\"site-frame site-frame-" + Width + "\">";
		if (!SiteName.empty())
		{
			Body += "<p class=\"site-site-name\">" + Studio::EscapeHtml(SiteName) + "</p>";
		}
		Body += "<h1 class=\"site-title\">" + Title + "</h1></div></header>";
		Body += "<main id=\"main\" class=\"site-main\"><div class=\"site-frame site-frame-" + Width + " site-flow\">";
		RenderSlots(Root, "body", SiteKey, Body, 1);
		Body += "</div></main><footer class=\"site-footer\"><div class=\"site-frame site-frame-" + Width + "\"><p>Built with Strata.</p></div></footer></body>\n</html>\n";
		return Body;
	}

	std::string RenderNotFoundHtml()
	{
		return "<!doctype html><html lang=\"en\"><head><meta charset=\"utf-8\"><meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">"
			   "<title>Page not found</title><link rel=\"stylesheet\" href=\"/site/studio.css\"></head><body class=\"site-body\"><main class=\"site-main\"><div class=\"site-frame site-frame-narrow\">"
			   "<h1 class=\"site-title\">Page not found</h1><p>There is no published page at this address.</p><p><a href=\"/\">Back to Strata</a></p></div></main></body></html>";
	}

	inline constexpr std::string_view GSiteStylesheet = R"CSS(/* Fixed stylesheet for public Strata website pages: no user CSS, no inline style, no script. */
:root {
  color-scheme: light;
  --site-ink: #1d2733;
  --site-muted: #52606d;
  --site-paper: #fbfaf7;
  --site-surface: #ffffff;
  --site-soft: #f2efe8;
  --site-line: #d9d4ca;
  --site-accent: #7a3f0d;
  --site-radius: 14px;
  font-family: "Segoe UI", system-ui, -apple-system, "Helvetica Neue", Arial, sans-serif;
  font-size: 16px;
  line-height: 1.65;
  color: var(--site-ink);
  background: var(--site-paper);
}
*, *::before, *::after { box-sizing: border-box; }
html { scroll-behavior: smooth; }
body { margin: 0; background: var(--site-paper); color: var(--site-ink); }
a { color: var(--site-accent); text-decoration-thickness: .08em; text-underline-offset: .16em; }
a:hover { text-decoration-thickness: .14em; }
img { max-width: 100%; height: auto; }
.site-skip { position: absolute; left: -9999px; top: 0; padding: .65rem 1rem; background: var(--site-ink); color: #fff; z-index: 10; border-radius: 0 0 var(--site-radius) 0; }
.site-skip:focus { left: 0; outline: 3px solid #fff; outline-offset: -5px; }
.site-frame { width: min(100% - 2.5rem, 72rem); margin-inline: auto; }
.site-frame-narrow { width: min(100% - 2.5rem, 46rem); }
.site-frame-wide { width: min(100% - 2.5rem, 72rem); }
.site-header { padding: 2.5rem 0 1.25rem; border-bottom: 1px solid var(--site-line); }
.site-site-name { margin: 0 0 .25rem; color: var(--site-muted); font-size: .85rem; letter-spacing: .08em; text-transform: uppercase; }
.site-title { margin: 0; font-size: clamp(2rem, 5vw, 3.5rem); line-height: 1.12; letter-spacing: -.025em; }
.site-main { padding: 2rem 0 3rem; }
.site-flow { display: flow-root; }
.site-section { padding-block: 2.5rem; margin-block: .5rem; border-radius: var(--site-radius); }
.site-section > .site-frame { width: auto; margin: 0; }
.site-space-compact { padding-block: 1.25rem; }
.site-space-normal { padding-block: 2.5rem; }
.site-space-roomy { padding-block: 4rem; }
.site-tone-plain { background: transparent; color: var(--site-ink); }
.site-tone-soft { background: var(--site-soft); color: var(--site-ink); }
.site-tone-accent { background: #6f3b10; color: #fffaf4; }
.site-tone-muted { color: var(--site-muted); }
.site-heading { margin: 1.4rem 0 .55rem; line-height: 1.2; letter-spacing: -.015em; }
h2.site-heading { font-size: clamp(1.5rem, 3vw, 2rem); }
h3.site-heading { font-size: 1.35rem; }
h4.site-heading { font-size: 1.15rem; }
.site-tone-accent .site-heading, .site-tone-accent a { color: #fffaf4; }
.site-tones-accent .site-tone-muted, .site-tone-accent .site-tone-muted { color: #f4dcc4; }
.site-rich { margin: 1rem 0; }
.site-rich p { margin: 0 0 1rem; }
.site-rich h2, .site-rich h3, .site-rich h4 { line-height: 1.2; margin: 1.4rem 0 .5rem; }
.site-rich ul, .site-rich ol { padding-left: 1.4rem; margin: .65rem 0 1rem; }
.site-rich li { margin: .25rem 0; }
.site-rich blockquote { margin: 1rem 0; padding: .35rem 0 .35rem 1.1rem; border-left: 4px solid var(--site-accent); color: var(--site-muted); }
.site-tone-accent .site-rich blockquote { border-color: #f4dcc4; color: #fffaf4; }
.site-card { background: var(--site-surface); border-radius: var(--site-radius); padding: 1.5rem; margin: 1.25rem 0; box-shadow: 0 1px 2px rgb(29 39 51 / 8%); }
.site-card-soft { background: var(--site-soft); }
.site-card-outlined { border: 1px solid var(--site-line); box-shadow: none; }
.site-card > :first-child { margin-top: 0; }
.site-card > :last-child { margin-bottom: 0; }
.site-figure { margin: 1.5rem 0; }
.site-figure img { display: block; width: 100%; border-radius: var(--site-radius); background: var(--site-soft); }
.site-figure-content { max-width: 42rem; }
.site-figure-wide { max-width: none; }
.site-footer { padding: 1.5rem 0 2.5rem; border-top: 1px solid var(--site-line); color: var(--site-muted); font-size: .875rem; }
.studio-preview-banner { padding: .65rem 1rem; background: #7a3f0d; color: #fff; text-align: center; font-weight: 600; }
@media (max-width: 640px) {
  .site-frame, .site-frame-narrow, .site-frame-wide { width: min(100% - 1.5rem, 72rem); }
  .site-section { border-radius: 0; margin-inline: -.75rem; padding-inline: .75rem; }
  .site-card { padding: 1.1rem; }
}
@media (prefers-reduced-motion: reduce) {
  *, *::before, *::after { animation: none !important; transition: none !important; scroll-behavior: auto !important; }
}
)CSS";

	std::string_view SiteStylesheet()
	{
		return GSiteStylesheet;
	}

} // namespace Website
