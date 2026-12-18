// Answers the HTTP routes apps register through the generic hook (ServerAppRoutes.h).
#include "server/ServerAppRoutes.h"
#include "mounting/PublicRoute.h"
#include "mounting/Runtime.h"
#include "records/Environment.h"
#include "server/ServerRequest.h"

#include <Strata/Server.h>

#include <algorithm>
#include <cctype>
#include <memory>
#include <set>

namespace Strata::Server
{

	namespace
	{

		// A route's prefix covers the path as a whole segment: /site covers /site and /site/a, not /sitewide.
		bool Covers(const std::string& Path, const std::string& Prefix)
		{
			if (Path.rfind(Prefix, 0) != 0)
			{
				return false;
			}
			return Path.size() == Prefix.size() || Prefix.back() == '/' || Path[Prefix.size()] == '/' || Path[Prefix.size()] == '?';
		}

		// The first segments under /api that the server answers itself (models, session, files, ...).
		const std::set<std::string>& CoreApiSegments()
		{
			static const std::set<std::string> Segments = []
			{
				std::set<std::string> Out;
				for (const std::string& Known : Paths())
				{
					const size_t From = std::string("/api/").size(), To = Known.find('/', From);
					if (Known.rfind("/api/", 0) == 0)
					{
						Out.insert(Known.substr(From, To == std::string::npos ? std::string::npos : To - From));
					}
				}
				return Out;
			}();
			return Segments;
		}

		// review: fable: which paths an app may answer. A user route lies under /api/, never under one of the server's own
		// segments; a public one never under /api or /open, and is never the whole site ("/"). A route that breaks this is
		// never answered, so an app cannot take over the interface or answer it as somebody else.
		bool MayAnswer(const Core::FRouteDef& Route)
		{
			const std::string& Prefix = Route.Prefix;
			const size_t Second = Prefix.find('/', 1);
			const std::string First = Prefix.substr(1, Second == std::string::npos ? std::string::npos : Second - 1);
			if (Route.Access == ST_ROUTE_PUBLIC)
			{
				return !First.empty() && First != "api" && First != "open";
			}
			if (First != "api" || Second == std::string::npos)
			{
				return false;
			}
			const size_t Third = Prefix.find('/', Second + 1);
			const std::string Segment = Prefix.substr(Second + 1, Third == std::string::npos ? std::string::npos : Third - Second - 1);
			return !Segment.empty() && !CoreApiSegments().count(Segment);
		}

		// The route of an installed app that answers `Path`. Two apps whose prefixes both cover it answer nothing: which one
		// was mounted first must not decide who answers. Within one app, the first route it declared that covers it.
		const Core::FRouteDef* FindRoute(const std::string& Path, uint32_t Access)
		{
			const Core::FRuntime& Runtime = Core::TheRuntime();
			const Core::FDatabase* Database = Runtime.OpenDatabase();
			if (!Database)
			{
				return nullptr;
			}
			const Core::FRouteDef* Found = nullptr;
			for (const Core::FAppDef* App : Runtime.Apps.Mounted())
			{
				if (!Database->Installed.count(App->Name) || Database->Off.count(App->Name))
				{
					continue;
				}
				for (const Core::FRouteDef& Route : App->Routes)
				{
					if (Route.Access == Access && Route.FunctionPointer && MayAnswer(Route) && Covers(Path, Route.Prefix))
					{
						if (Found)
						{
							return nullptr;
						}
						Found = &Route;
						break;
					}
				}
			}
			return Found;
		}

		// The headers an app may set on its answer. The session cookie and the server's own security headers stay the
		// server's: a route cannot log anybody in, or loosen what the edge sends.
		bool IsAppHeader(std::string_view Name)
		{
			static const std::set<std::string, std::less<>> AppHeaderNames{"cache-control", "content-disposition", "content-security-policy", "etag", "last-modified", "location", "referrer-policy", "vary", "x-frame-options"};
			std::string Lower(Name);
			std::transform(Lower.begin(), Lower.end(), Lower.begin(), [](unsigned char Letter)
			{ return static_cast<char>(std::tolower(Letter)); });
			return AppHeaderNames.count(Lower) > 0;
		}

		// A redirect stays on this server: a path of its own, never "//elsewhere" or "/\\elsewhere", which browsers read as another host.
		bool IsOwnLocation(std::string_view Name, std::string_view Value)
		{
			const bool bLocation = Name.size() == 8 && std::equal(Name.begin(), Name.end(), "location", [](char Left, char Right)
			{ return std::tolower(static_cast<unsigned char>(Left)) == Right; });
			return !bLocation || (Value.size() >= 1 && Value[0] == '/' && (Value.size() == 1 || (Value[1] != '/' && Value[1] != '\\')));
		}

		FReply ToServerReply(const st_route_reply& Reply)
		{
			FReply Out;
			Out.Status = Reply.status >= 100 && Reply.status <= 599 ? Reply.status : 500;
			if (Reply.body && Reply.body_len)
			{
				Out.Body.assign(Reply.body, static_cast<size_t>(Reply.body_len));
			}
			const std::string ContentType = Reply.content_type ? std::string(Reply.content_type, static_cast<size_t>(Reply.content_type_len)) : std::string();
			Out.Headers.emplace_back("Content-Type", ContentType.empty() ? "application/json" : ContentType);
			if (Reply.headers)
			{
				for (uint32_t At = 0; At < Reply.header_count && At < 64; ++At)
				{
					const st_route_header& Header = Reply.headers[At];
					const std::string_view Name = Header.name ? std::string_view(Header.name, static_cast<size_t>(Header.name_len)) : std::string_view();
					const std::string_view Value = Header.value ? std::string_view(Header.value, static_cast<size_t>(Header.value_len)) : std::string_view();
					const bool bPlain = std::none_of(Value.begin(), Value.end(), [](unsigned char Letter)
					{ return Letter < 0x20 || Letter == 0x7f; }); // no line break that would start a header of the app's own
					if (Header.name && Header.value && bPlain && IsAppHeader(Name) && IsOwnLocation(Name, Value))
					{
						Out.Headers.emplace_back(std::string(Header.name, static_cast<size_t>(Header.name_len)), std::string(Header.value, static_cast<size_t>(Header.value_len)));
					}
				}
			}
			return Out;
		}

		// review: fable: user routes work in the signed-in person's environment; public routes in the public user's.
		// Only responses below 400 are committed; any refusal rolls the request transaction back.
		// One request in an environment the host owns; the app handler never commits it itself.
		FReply CallRoute(const Core::FRouteDef& Route, st_env* RawEnv, const std::string& Method, const std::string& Path, const std::string& Body, FRequest* CommitAfter)
		{
			const st_route_request Request{Method.data(), Method.size(), Path.data(), Path.size(), Body.data(), Body.size()};
			st_route_reply Reply{};
			Route.FunctionPointer(RawEnv, &Request, &Reply);
			if (Reply.status >= 100 && Reply.status < 400 && CommitAfter)
			{
				CommitAfter->KeepChanges();
			}
			return ToServerReply(Reply);
		}

	} // namespace

	bool HasUserAppRoute(const std::string& Path)
	{
		return FindRoute(Path, ST_ROUTE_USER) != nullptr;
	}

	std::optional<FReply> AnswerPublicAppRoute(const std::string& Method, const std::string& Path, const std::string& Body)
	{
		const Core::FRouteDef* const Route = FindRoute(Path, ST_ROUTE_PUBLIC);
		if (!Route)
		{
			return std::nullopt;
		}
		Host::FEnvPtr Environment = Core::OpenPublicRouteEnvironment();
		if (!Environment)
		{
			return Problem(503, "this page is not open to the public yet: the database waits for the base app to be upgraded");
		}
		return CallRoute(*Route, Environment.get(), Method, Path, Body, nullptr);
	}

	std::optional<FReply> AnswerUserAppRoute(const Core::Auth::FWho& Who, const std::string& Method, const std::string& Path, const std::string& Body)
	{
		const Core::FRouteDef* const Route = FindRoute(Path, ST_ROUTE_USER);
		if (!Route)
		{
			return std::nullopt;
		}
		FRequest Request(Who);
		Core::FEnv* Environment = Request.Env();
		if (!Environment)
		{
			return std::nullopt;
		}
		return CallRoute(*Route, Environment->Raw(), Method, Path, Body, &Request);
	}

} // namespace Strata::Server
