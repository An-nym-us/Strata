// Files over the remote interface: /api/files.
#pragma once
#include "server/ServerRequest.h"

#include <string>
#include <string_view>
#include <vector>

namespace Strata::Server
{
	// Below this path a request's body is the bytes of a file, not JSON.
	inline constexpr std::string_view FilesPath = "/api/files/";

	// Adding a file piece by piece, and reading it.
	FReply AnswerFiles(const Core::Auth::FWho& Who, bool bPost, const std::vector<std::string>& Parts, const std::string& Body, const FHeaders& In);

	// A file as a value of a record: {"id", "name", "kind", "size", "small"}.
	FJson FileJson(FRequest& ClientRequest, st_id Id);
	// Refuses (429) a file of `Size` bytes more to someone who holds as many not yet saved on a record as the settings let
	// them, and (503) any file where the server keeps none.
	void RefuseTooManyUnsaved(const FRequest& ClientRequest, int64_t Size);
} // namespace Strata::Server
