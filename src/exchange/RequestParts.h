// What a request to the exchange says, read one by one with a refusal in words, and how a file is answered.
#pragma once

#include "exchange/Exchange.h"
#include "exchange/Sheets.h"

#include <initializer_list>

namespace Strata::Server::Exchange
{

	// The request is not put together as it should be.
	[[noreturn]] void RefuseImport(const std::string& What);
	std::string TextOf(const FJson& In, const char* Key, const char* Otherwise);
	bool FlagOf(const FJson& In, const char* Key);
	// One of a few words; the first is what nothing said means.
	std::string OneOf(const FJson& In, const char* Key, std::initializer_list<const char*> Words);
	const FJson& ListOf(const FJson& In, const char* Key, const char* What);
	// Rows as the bytes of a file of this format, "xlsx" or "csv".
	std::string FileBytes(const std::string& Name, const std::vector<Core::Sheets::FRow>& Rows, const std::string& Format);
	// Rows as a file a client can save: {"name", "data" (base64)}.
	FJson FileJson(const std::string& Name, const std::vector<Core::Sheets::FRow>& Rows, const std::string& Format);

} // namespace Strata::Server::Exchange
