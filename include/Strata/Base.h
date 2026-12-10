// Strata/Base.h
//
// Methods every model has. They are implemented by the host on the built-in
// "base" model, and any app can override them on any model.
#pragma once

#include "Sdk.h"

namespace Strata::Base
{

	inline TMethod<FRecordset(FVals)> Create{"create"};
	inline TMethod<bool(FVals)> Write{"write"};
	inline TMethod<bool()> Unlink{"unlink"};
	inline TMethod<FRecordset(FDomain)> Search{"search"};
	inline TMethod<int64_t(FDomain)> SearchCount{"search_count"}; // how many records a search would find; limit and offset do not apply
	inline TMethod<std::string_view()> DisplayName{"display_name"};

	// Defaults any field can take: Date("day").DefaultFrom("_default_today").
	inline TMethod<FValue()> DefaultToday{"_default_today"};     // today's date
	inline TMethod<FValue()> DefaultNow{"_default_now"};         // this moment
	inline TMethod<FValue()> DefaultCompany{"_default_company"}; // the company the work is being done for

} // namespace Strata::Base
