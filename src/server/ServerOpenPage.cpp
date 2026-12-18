// Pages people open from an email (ServerOpenPage.h).
#include "server/HttpLibrary.h"

#include "server/ServerOpenPage.h"
#include <base/OpenPages.h>

namespace Strata::Server
{

	FReply AnswerOpenPage(const std::string& Method, const std::vector<std::string>& Parts, const std::string& Body)
	{
		const std::string Secret = Parts.size() > 1 ? Parts[1] : "", Pressed = Parts.size() > 2 ? Parts[2] : "";
		Core::OpenPages::FPage Page;
		if (Method == "POST")
		{
			httplib::Params Given;
			httplib::detail::parse_query_text(Body, Given);
			const auto Text = [&Given](const char* Key)
			{
				const auto Found = Given.find(Key);
				return Found == Given.end() ? std::string() : Found->second;
			};
			Page = Core::OpenPages::Take(Secret, Text("choice"), Text("comment"));
		}
		else
		{
			Page = Core::OpenPages::Show(Secret, Pressed);
		}
		FReply Out;
		Out.Status = Page.Status;
		Out.Body = Page.Html;
		Out.Headers = {{"Content-Type", "text/html; charset=utf-8"},
		               {"Content-Security-Policy", "default-src 'none'; style-src 'unsafe-inline'; form-action 'self'; base-uri 'none'; frame-ancestors 'none'"},
		               {"X-Frame-Options", "DENY"},
		               {"Referrer-Policy", "same-origin"}}; // the address is a secret; without any, the browser would not say that the answer comes from here
		return Out;
	}

} // namespace Strata::Server
