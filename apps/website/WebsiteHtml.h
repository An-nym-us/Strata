// The fixed server-side HTML renderer and stylesheet for public website pages and previews.
#pragma once

#include "WebsiteBlocks.h"

#include <string>
#include <string_view>

namespace Website
{

	// Renders an already validated page as semantic HTML with no page script. Text is escaped at every write.
	std::string RenderPageHtml(const Studio::FJson& Content, std::string_view SiteName, std::string_view SiteKey, bool bPreview);
	// The fixed token stylesheet served at /site/studio.css; no user CSS is ever accepted.
	std::string_view SiteStylesheet();
	// A small safe 404 page with no user content.
	std::string RenderNotFoundHtml();

} // namespace Website
