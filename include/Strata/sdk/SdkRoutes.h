// HTTP routes an app answers itself (part of Strata/Sdk.h).
#pragma once

#include "SdkBoundary.h"

#include <cstring>
#include <string>
#include <utility>
#include <vector>

namespace Strata
{

	// review: fable: generic app route ABI and trampoline: request/reply memory is copied into the environment,
	// public/user identity is chosen by the host, and exceptions never cross back through the C interface.
	// What a route handler is given. `Path` includes any query string.
	struct FRouteRequest
	{
		std::string Method, Path, Body;
	};

	// What a route handler answers. The host copies the text and headers before the handler's environment closes.
	struct FRouteReply
	{
		int Status = 404;
		std::string ContentType = "application/json";
		std::string Body;
		std::vector<std::pair<std::string, std::string>> Headers;
	};

	namespace Detail
	{

		template <class F>
		struct TRouteTramp
		{
			static const char* Keep(st_env* Env, std::string_view Text, uint64_t& Length) noexcept
			{
				Length = Text.size();
				if (Text.empty())
				{
					return nullptr;
				}
				char* Kept = static_cast<char*>(GApi->alloc(Env, Text.size()));
				if (!Kept)
				{
					Length = 0;
					return nullptr;
				}
				std::memcpy(Kept, Text.data(), Text.size());
				return Kept;
			}

			static void Write(st_env* Env, const FRouteReply& From, st_route_reply* To) noexcept
			{
				To->status = From.Status;
				To->content_type = Keep(Env, From.ContentType, To->content_type_len);
				To->body = Keep(Env, From.Body, To->body_len);
				To->headers = nullptr;
				To->header_count = 0;
				const size_t Count = From.Headers.size();
				if (!Count || Count > 64)
				{
					return;
				}
				auto* Headers = static_cast<st_route_header*>(GApi->alloc(Env, sizeof(st_route_header) * Count));
				if (!Headers)
				{
					return;
				}
				for (size_t Index = 0; Index < Count; ++Index)
				{
					Headers[Index].name = Keep(Env, From.Headers[Index].first, Headers[Index].name_len);
					Headers[Index].value = Keep(Env, From.Headers[Index].second, Headers[Index].value_len);
				}
				To->headers = Headers;
				To->header_count = static_cast<uint32_t>(Count);
			}

			static void STRATA_CALL FunctionPointer(st_env* RawEnv, const st_route_request* RawRequest, st_route_reply* RawReply) noexcept
			{
				FRouteReply Reply;
				try
				{
					FRouteRequest Request;
					if (RawRequest)
					{
						Request.Method.assign(RawRequest->method ? RawRequest->method : "", static_cast<size_t>(RawRequest->method_len));
						Request.Path.assign(RawRequest->path ? RawRequest->path : "", static_cast<size_t>(RawRequest->path_len));
						Request.Body.assign(RawRequest->body ? RawRequest->body : "", static_cast<size_t>(RawRequest->body_len));
					}
					F{}(FEnv(RawEnv), Request, Reply);
				}
				catch (...)
				{
					Reply.Status = 500;
					Reply.ContentType = "application/json";
					Reply.Body = "{\"error\":{\"message\":\"the app could not answer\"}}";
					Reply.Headers.clear();
				}
				Write(RawEnv, Reply, RawReply);
			}
		};

	} // namespace Detail

} // namespace Strata
