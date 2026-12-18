// Small HTTP, JSON and attachment helpers the website app's route files share.
#pragma once

#include "WebsiteBlocks.h"

#include <base/models/ir_attachment.h>

#include <algorithm>
#include <charconv>
#include <initializer_list>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Website
{

	// A refusal that already knows its HTTP status; it never crosses a library boundary.
	struct FHttpRefusal : FError
	{
		int Status;
		std::string Kind;
		FHttpRefusal(int InStatus, std::string InMessage, std::string InKind = "UserError")
			: FError(InMessage), Status(InStatus), Kind(std::move(InKind))
		{
		}
	};

	inline void RefuseHttp(int Status, std::string Message, std::string Kind = "UserError")
	{
		throw FHttpRefusal(Status, std::move(Message), std::move(Kind));
	}

	inline void ReplyJson(FRouteReply& Reply, int Status, const FJson& Body)
	{
		Reply.Status = Status;
		Reply.ContentType = "application/json";
		Reply.Headers.clear();
		Reply.Body = Studio::DumpJson(Body);
	}

	inline void ReplyProblem(FRouteReply& Reply, int Status, std::string_view Message, std::string_view Kind)
	{
		FJson Out = FJson::object();
		FJson Error = FJson::object();
		Error["message"] = std::string(Message);
		Error["name"] = std::string(Kind);
		Out["error"] = Error;
		ReplyJson(Reply, Status, Out);
	}

	inline void ReplyText(FRouteReply& Reply, int Status, std::string_view ContentType, std::string_view Body, const std::vector<std::pair<std::string, std::string>>& Headers)
	{
		Reply.Status = Status;
		Reply.ContentType = std::string(ContentType);
		Reply.Body = std::string(Body);
		Reply.Headers = Headers;
	}

	inline std::vector<std::string> SplitPath(const std::string& Path)
	{
		std::vector<std::string> Parts;
		const size_t End = std::min(Path.find('?'), Path.size());
		size_t At = 0;
		while (At < End)
		{
			while (At < End && Path[At] == '/')
			{
				++At;
			}
			const size_t Next = At < End ? std::min(Path.find('/', At), End) : End;
			if (Next > At)
			{
				Parts.push_back(Path.substr(At, Next - At));
			}
			At = Next + 1;
		}
		return Parts;
	}

	inline std::optional<st_id> NumberOf(std::string_view Text)
	{
		st_id Value = 0;
		if (Text.empty() || Text.size() > 18 || !std::all_of(Text.begin(), Text.end(), [](char Letter)
		{ return Letter >= '0' && Letter <= '9'; }))
		{
			return std::nullopt;
		}
		const auto Result = std::from_chars(Text.data(), Text.data() + Text.size(), Value);
		if (Result.ec != std::errc() || Value <= 0)
		{
			return std::nullopt;
		}
		return Value;
	}

	inline FJson ParseObject(const FRouteRequest& Request, bool bAllowEmpty = false)
	{
		if (Request.Body.find_first_not_of(" \t\r\n") == std::string::npos)
		{
			if (bAllowEmpty)
			{
				return FJson::object();
			}
			RefuseHttp(400, "the request body is required JSON", "BadRequest");
		}
		const Studio::FJsonRead Read = Studio::ParseJson(Request.Body, Studio::MostRequestBytes);
		if (!Read.bOk)
		{
			RefuseHttp(400, Read.Message, "BadRequest");
		}
		if (!Read.Value.is_object())
		{
			RefuseHttp(400, "the request body must be a JSON object", "BadRequest");
		}
		return Read.Value;
	}

	inline void CheckKeys(const FJson& Body, std::initializer_list<const char*> Allowed, const char* What)
	{
		for (const auto& [Key, Value] : Body.items())
		{
			if (std::find_if(Allowed.begin(), Allowed.end(), [&](const char* Name)
			{ return std::string_view(Name) == Key; }) == Allowed.end())
			{
				RefuseHttp(400, std::string(What) + " does not accept \"" + Key + "\"", "BadRequest");
			}
		}
	}

	inline std::string RequireText(const FJson& Object, const char* Key, const char* What)
	{
		if (!Object.contains(Key) || !Object[Key].is_string())
		{
			RefuseHttp(400, std::string(What) + " needs \"" + Key + "\" as text", "BadRequest");
		}
		return Object[Key].get<std::string>();
	}

	inline int64_t RequireInt(const FJson& Object, const char* Key, const char* What)
	{
		if (!Object.contains(Key) || !Studio::IsWholeNumber(Object[Key]))
		{
			RefuseHttp(400, std::string(What) + " needs \"" + Key + "\" as a whole number", "BadRequest");
		}
		return Object[Key].get<int64_t>();
	}

	inline Studio::FJson ParseStoredContent(std::string_view Text)
	{
		const Studio::FJsonRead Read = Studio::ParseJson(Text, Studio::MostContentBytes);
		if (!Read.bOk || !Read.Value.is_object())
		{
			throw FError("the stored page content is not valid JSON");
		}
		return Read.Value;
	}

	inline std::string PublicPath(std::string_view SiteKey, std::string_view UrlPath)
	{
		if (UrlPath == "/" || UrlPath.empty())
		{
			return "/site/" + std::string(SiteKey) + "/";
		}
		return "/site/" + std::string(SiteKey) + (UrlPath.front() == '/' ? "" : "/") + std::string(UrlPath);
	}

	inline bool IsAllowedPictureMime(std::string_view Mime)
	{
		return Mime == "image/png" || Mime == "image/jpeg" || Mime == "image/gif" || Mime == "image/webp";
	}

	inline std::string AttachmentBytes(const FRecordset& File)
	{
		const int64_t Size = File.Get("file_size").AsInt();
		if (Size < 0 || Size > MostAssetBytes)
		{
			RefuseHttp(422, "the image is larger than the asset limit", "ValidationError");
		}
		return std::string(Base::BytesOf(File, 0, Size));
	}

} // namespace Website
