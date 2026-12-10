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
	// A copy of each record, with the given values in place of the copied ones. Fields
	// declared .Copy(false) start from their default; lines are copied when their field says .Copy(true).
	inline TMethod<FRecordset(FVals)> Copy{"copy"};
	// The values a new record starts with. A model that overrides this decides them for every create.
	inline TMethod<FVals()> DefaultGet{"default_get"};
	// The records whose name has this text in it, that also meet the conditions; at most `limit` of them (0: all).
	inline TMethod<FRecordset(std::string_view, FDomain, int64_t)> NameSearch{"name_search"};
	// What a form shows after the user changed a field: the values are put on the
	// record (a new one when called on the model), the methods watching that field
	// run, and what the record then holds comes back. Nothing is saved.
	inline TMethod<FVals(FVals, std::string_view)> Onchange{"onchange"};

	// Defaults any field can take: Date("day").DefaultFrom("_default_today").
	inline TMethod<FValue()> DefaultToday{"_default_today"};     // today's date
	inline TMethod<FValue()> DefaultNow{"_default_now"};         // this moment
	inline TMethod<FValue()> DefaultCompany{"_default_company"}; // the company the work is being done for

} // namespace Strata::Base

namespace Strata
{
	inline FRecordset FRecordset::Exists() const
	{
		if (!Rs.cache || !Rs.n)
		{
			return *this;
		}
		const FRecordset Found = Base::Search(Browse(nullptr, 0), FDomain{{"id", ST_IN, FValue::Ids(*this)}}.WithArchived());
		return Filtered([&Found](const FRecordset& Record)
		{ return Found.Contains(Record.Id()); });
	}
} // namespace Strata
