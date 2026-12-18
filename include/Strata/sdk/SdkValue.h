// Strata/SdkValue.h
//
// FValue: one value of any field type (part of Strata/Sdk.h).
#pragma once

#include "SdkDates.h"

#include <cmath>
#include <cstdint>

// The list given here is not copied, and must live as long as the value made from it. clang warns where it does not.
#ifdef __clang__
#	define STRATA_NOT_COPIED [[clang::lifetimebound]]
#else
#	define STRATA_NOT_COPIED
#endif

namespace Strata
{

	// ---- dynamic value ---------------------------------------------------------

	struct FValue
	{
		st_value Raw{};
		FValue() = default;
		FValue(st_value Value)
			: Raw(Value)
		{
		}
		FValue(bool bValue)
		{
			Raw.type = ST_BOOL;
			Raw.u.i = bValue ? 1 : 0;
		}
		FValue(int Index)
		{
			Raw.type = ST_INT;
			Raw.u.i = Index;
		}
		FValue(int64_t Index)
		{
			Raw.type = ST_INT;
			Raw.u.i = Index;
		}
		FValue(double Value)
		{
			Raw.type = ST_FLOAT;
			Raw.u.f = Value;
		}
		FValue(std::string_view Text)
		{
			Raw.type = ST_STR;
			Raw.len = static_cast<uint32_t>(Text.size());
			Raw.u.s = Text.data();
		}
		FValue(const char* Text)
			: FValue(std::string_view(Text))
		{
		}
		FValue(const std::string& Text)
			: FValue(std::string_view(Text))
		{
		}
		FValue(FDateValue Date)
		{
			Raw.type = ST_DATE;
			Raw.u.i = Date.Days;
		}
		FValue(FDatetimeValue Moment)
		{
			Raw.type = ST_DATETIME;
			Raw.u.i = Moment.Micros;
		}
		// Any bytes, for a Binary field. They are not copied here.
		static FValue Bytes(std::string_view Data)
		{
			FValue Result(Data);
			Result.Raw.type = ST_BYTES;
			return Result;
		}
		static FValue Ref(st_id Id)
		{
			FValue Result;
			Result.Raw.type = ST_REF;
			Result.Raw.u.i = Id;
			return Result;
		}
		// Values for to-many fields. Ids() replaces the links, Link() adds, Unlink() removes.
		// The list is not copied here: pass the value on (into vals) before the list goes away.
		static FValue Ids(const st_id* Ids, uint32_t Count, uint32_t Type = ST_IDS)
		{
			FValue Result;
			Result.Raw.type = Type;
			Result.Raw.len = Count;
			Result.Raw.u.ids = Ids;
			return Result;
		}
		static FValue Ids(std::initializer_list<st_id> List STRATA_NOT_COPIED)
		{
			return Ids(List.begin(), static_cast<uint32_t>(List.size()));
		}
		static FValue Ids(const std::vector<st_id>& List STRATA_NOT_COPIED)
		{
			return Ids(List.data(), static_cast<uint32_t>(List.size()));
		}
		static FValue Ids(const FRecordset& Records);
		static FValue Link(const FRecordset& Records);
		static FValue Unlink(const FRecordset& Records);
		bool IsIds() const
		{
			return Raw.type == ST_IDS || Raw.type == ST_IDS_ADD || Raw.type == ST_IDS_REMOVE;
		}
		uint32_t Count() const
		{
			return IsIds() ? Raw.len : 0;
		}
		st_id IdAt(uint32_t Index) const
		{
			return Raw.u.ids[Index];
		}
		bool IsNull() const
		{
			return Raw.type == ST_NULL;
		}
		bool IsText() const
		{
			return Raw.type == ST_STR || Raw.type == ST_BYTES;
		}
		bool AsBool() const
		{
			return Raw.type == ST_FLOAT ? Raw.u.f != 0 : AsInt() != 0;
		}
		int64_t AsInt() const
		{
			switch (Raw.type)
			{
				case ST_FLOAT: // cut towards zero; past what a whole number holds, the nearest it holds, and not a number is 0
					return std::isnan(Raw.u.f) ? 0 : Raw.u.f >= 0x1p63 ? INT64_MAX
					                             : Raw.u.f < -0x1p63   ? INT64_MIN
					                                                   : static_cast<int64_t>(Raw.u.f);
				case ST_BOOL:
				case ST_INT:
				case ST_REF:
				case ST_DATE:
				case ST_DATETIME:
					return Raw.u.i;
				default: // the others hold a pointer or nothing
					return 0;
			}
		}
		FDateValue AsDate() const
		{
			return Raw.type == ST_DATE ? FDateValue{Raw.u.i} : (Raw.type == ST_DATETIME ? FDatetimeValue{Raw.u.i}.Date() : FDateValue{});
		}
		FDatetimeValue AsDatetime() const
		{
			return Raw.type == ST_DATETIME ? FDatetimeValue{Raw.u.i} : (Raw.type == ST_DATE ? FDatetimeValue{Raw.u.i * Detail::MicrosPerDay} : FDatetimeValue{});
		}
		double AsFloat() const
		{
			return Raw.type == ST_FLOAT ? Raw.u.f : static_cast<double>(AsInt());
		}
		std::string_view AsStr() const
		{
			return IsText() ? std::string_view(Raw.u.s, Raw.len) : std::string_view();
		}
	};
	static_assert(sizeof(FValue) == sizeof(st_value), "Value must be layout-compatible with st_value");

	// Stand-ins for the user in a record rule's conditions, worked out for each environment the
	// rule is applied in (Odoo's user.id, user.partner_id.id, company_id and company_ids):
	//   FDomain{{"user_id", ST_EQ, Strata::UserId}}   FDomain{{"company_id", ST_IN, Strata::UserCompanies}}
	// Anywhere else (a search, a value to write) they are refused.
	inline FValue EnvRef(st_envref Which)
	{
		st_value Raw{};
		Raw.type = ST_ENVREF;
		Raw.u.i = Which;
		return FValue(Raw);
	}
	inline const FValue UserId = EnvRef(ST_ENVREF_USER);
	inline const FValue UserPartner = EnvRef(ST_ENVREF_PARTNER);
	inline const FValue UserCompany = EnvRef(ST_ENVREF_COMPANY);
	// A list: with ST_IN or ST_NOT_IN, or with ST_PARENT_OF for those companies and every one above them.
	inline const FValue UserCompanies = EnvRef(ST_ENVREF_COMPANIES);

	// What may be done to records, for CheckAccess and record rules (Odoo's perm_read, ...).
	enum class EPerm : uint32_t
	{
		Read = ST_PERM_READ,
		Write = ST_PERM_WRITE,
		Create = ST_PERM_CREATE,
		Unlink = ST_PERM_UNLINK,
		All = ST_PERM_ALL
	};
	constexpr EPerm operator|(EPerm Left, EPerm Right)
	{
		return static_cast<EPerm>(static_cast<uint32_t>(Left) | static_cast<uint32_t>(Right));
	}

} // namespace Strata
