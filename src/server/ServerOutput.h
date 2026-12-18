// Values on their way out to a client, as JSON.
#pragma once
#include "server/ServerRequest.h"

#include <cstdint>
#include <vector>

namespace Strata::Server
{
	FJson IdArray(const st_id* Ids, uint32_t Count);
	FJson IdsJson(const FRecordset& Records);

	FJson ValueToJson(const st_value& Value);

	// What a reference field holds, as the client reads it: {"model", "id", "name"}, or null when the record is gone.
	FJson ReferredJson(FRequest& ClientRequest, const st_value& Value);

	// Which fields a request asks for by name; with null, every field that is there for the person asking.
	std::vector<uint32_t> SlotsFrom(const FModelClass* Model, const FJson* Fields);

	FJson RecordsJson(FRequest& ClientRequest, const st_rs& RawRecords, const std::vector<uint32_t>& Slots);
} // namespace Strata::Server
