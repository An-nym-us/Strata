// Keys other apps use to work with sales.
#pragma once
#include <contacts/Contacts.h>

#include <atomic>

namespace Sale
{
	inline Strata::TField<double> CreditLimit{"credit_limit"};
	inline Strata::TField<int64_t> PartnerId{"partner_id"};
	inline Strata::TField<double> Amount{"amount"};
	inline Strata::TField<std::string_view> State{"state"};
	inline Strata::TField<Strata::FRecordset> LineIds{"line_ids"}; // on sale.order
	inline Strata::TField<int64_t> OrderId{"order_id"};            // on sale.order.line
	inline Strata::TField<double> Price{"price"};
	inline Strata::TMethod<bool()> Confirm{"confirm"};
	inline Strata::TMethod<double()> Total{"total"};
	// Computed fields, and the methods that work them out (another app can override those).
	inline Strata::TField<double> TotalAmount{"total_amount"};             // on sale.order: the sum of its lines, stored
	inline Strata::TField<std::string_view> PartnerEmail{"partner_email"}; // on sale.order: the customer's email
	inline Strata::TField<Strata::FRecordset> OrderIds{"order_ids"};       // on res.partner
	inline Strata::TField<double> Revenue{"revenue"};                      // on res.partner: the sum of its orders, stored
	inline Strata::TMethod<void()> ComputeTotal{"sale_compute_total"};
	inline Strata::TMethod<void()> ComputeRevenue{"sale_compute_revenue"};

	// A service kept for as long as the database is open: counts how often contacts
	// were changed. Every thread shares it, so the count is atomic.
	struct FCounter
	{
		std::atomic<int64_t> Changes{0};
	};
} // namespace Sale
