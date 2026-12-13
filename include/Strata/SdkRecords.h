// Strata/SdkRecords.h
//
// Typed field handles and recordsets (part of Strata/Sdk.h).
#pragma once

#include "SdkValue.h"

namespace Strata
{

	// ---- typed field handles ---------------------------------------------------

	namespace Detail
	{
		template <class T>
		struct TCellCodec;
		template <>
		struct TCellCodec<bool>
		{
			static bool Ok(uint32_t Type)
			{
				return Type == ST_F_BOOL;
			}
			static bool Get(st_cell Cell)
			{
				return Cell.i != 0;
			}
			static bool Val(const st_value& Value)
			{
				return FValue(Value).AsBool();
			}
		};
		template <>
		struct TCellCodec<int64_t>
		{
			static bool Ok(uint32_t Type)
			{
				return Type == ST_F_INT || Type == ST_F_MANY2ONE || Type == ST_F_BOOL;
			}
			static int64_t Get(st_cell Cell)
			{
				return Cell.i;
			}
			static int64_t Val(const st_value& Value)
			{
				return FValue(Value).AsInt();
			}
		};
		template <>
		struct TCellCodec<double>
		{
			static bool Ok(uint32_t Type)
			{
				return Type == ST_F_FLOAT || Type == ST_F_MONETARY;
			}
			static double Get(st_cell Cell)
			{
				return Cell.f;
			}
			static double Val(const st_value& Value)
			{
				return FValue(Value).AsFloat();
			}
		};
		template <>
		struct TCellCodec<std::string_view>
		{
			static bool Ok(uint32_t Type)
			{
				return Type == ST_F_CHAR || Type == ST_F_TEXT || Type == ST_F_SELECTION || Type == ST_F_HTML || Type == ST_F_BINARY || Type == ST_F_JSON;
			}
			static std::string_view Get(st_cell Cell)
			{
				return Cell.p ? std::string_view(Cell.p->data, Cell.p->len) : std::string_view();
			}
			static std::string_view Val(const st_value& Value)
			{
				return FValue(Value).AsStr();
			}
		};
		template <>
		struct TCellCodec<FDateValue>
		{
			static bool Ok(uint32_t Type)
			{
				return Type == ST_F_DATE;
			}
			static FDateValue Get(st_cell Cell)
			{
				return FDateValue{Cell.i};
			}
			static FDateValue Val(const st_value& Value)
			{
				return FValue(Value).AsDate();
			}
		};
		template <>
		struct TCellCodec<FDatetimeValue>
		{
			static bool Ok(uint32_t Type)
			{
				return Type == ST_F_DATETIME;
			}
			static FDatetimeValue Get(st_cell Cell)
			{
				return FDatetimeValue{Cell.i};
			}
			static FDatetimeValue Val(const st_value& Value)
			{
				return FValue(Value).AsDatetime();
			}
		};
	} // namespace Detail

	// TField<double> CreditLimit{"credit_limit"};  T is bool, int64_t, double, std::string_view,
	// FDateValue or FDatetimeValue, or FRecordset for a many2one, one2many or many2many field read as records.
	template <class T>
	struct TField : Detail::FKey
	{
		const char* Text;
		st_name Name = 0;
		explicit TField(const char* Str)
			: Text(Str)
		{
		}
		void Bind() override
		{
			Name = Detail::MakePermanentName(Text);
		}
	};

	// ---- recordsets ------------------------------------------------------------

	namespace Detail
	{
		// How two values sort: nothing first, text by its letters, the rest as numbers.
		inline int ValueOrder(const st_value& Left, const st_value& Right)
		{
			if (Left.type == ST_NULL || Right.type == ST_NULL)
			{
				return (Left.type != ST_NULL) - (Right.type != ST_NULL);
			}
			if (Left.type == ST_STR && Right.type == ST_STR)
			{
				const int Order = std::string_view(Left.u.s, Left.len).compare(std::string_view(Right.u.s, Right.len));
				return (Order > 0) - (Order < 0);
			}
			const double First = Left.type == ST_FLOAT ? Left.u.f : static_cast<double>(Left.u.i);
			const double Second = Right.type == ST_FLOAT ? Right.u.f : static_cast<double>(Right.u.i);
			return (First > Second) - (First < Second);
		}
	} // namespace Detail

	class FRecordset
	{
		st_env* EnvPtr = nullptr;
		st_rs Rs{};

		void NeedOne() const
		{
			if (!Rs.cache || Rs.n == 0)
			{
				throw FError("expected a record, got an empty recordset");
			}
		}
		const st_field_slot* Slot(st_name Name, const char* Text) const
		{
			const st_field_slot* Fs = st_find_slot(Rs.cache->model, Name);
			if (!Fs)
			{
				throw FError("model '" + Detail::NameStr(Rs.cache->model->name) + "' has no field '" + Text + "'");
			}
			return Fs;
		}
		FRecordset Related(const st_field_slot* Fs) const
		{
			st_rs Result = GApi->rel_get(EnvPtr, Rs.cache, Rs.rows[0], Fs->slot);
			if (Detail::Failed(EnvPtr))
			{
				Detail::Raise(EnvPtr);
			}
			return FRecordset(EnvPtr, Result);
		}

	public:
		FRecordset() = default;
		FRecordset(st_env* InEnv, st_rs InRs)
			: EnvPtr(InEnv), Rs(InRs)
		{
		}

		uint32_t Num() const
		{
			return Rs.n;
		}
		bool IsEmpty() const
		{
			return Rs.n == 0;
		}
		st_id Id(uint32_t Index = 0) const
		{
			return Index < Rs.n ? Rs.cache->ids[Rs.rows[Index]] : 0;
		}
		std::vector<st_id> Ids() const
		{
			std::vector<st_id> Out(Rs.n);
			for (uint32_t Index = 0; Index < Rs.n; ++Index)
			{
				Out[Index] = Id(Index);
			}
			return Out;
		}
		FRecordset operator[](uint32_t Index) const
		{
			return FRecordset(EnvPtr, st_rs{Rs.cache, Rs.rows + Index, 1, 0});
		}
		std::string Model() const
		{
			return Detail::NameStr(Rs.cache->model->name);
		}

		struct FIterator
		{
			const FRecordset* Records;
			uint32_t Index;
			FRecordset operator*() const
			{
				return (*Records)[Index];
			}
			FIterator& operator++()
			{
				++Index;
				return *this;
			}
			bool operator!=(const FIterator& Other) const
			{
				return Index != Other.Index;
			}
		};
		FIterator begin() const
		{
			return FIterator{this, 0};
		}
		FIterator end() const
		{
			return FIterator{this, Rs.n};
		}

		// Typed read of the first record: a direct memory read when the value is loaded.
		template <class T>
		T Get(const TField<T>& Field) const
		{
			NeedOne();
			const st_field_slot* Fs = Slot(Field.Name, Field.Text);
			if (!Detail::TCellCodec<T>::Ok(Fs->type))
			{
				throw FError(std::string("field '") + Field.Text + "' is read with the wrong type");
			}
			uint32_t Row = Rs.rows[0];
			if (!(Fs->flags & ST_FF_INDIRECT))
			{
				const st_column& Col = Rs.cache->cols[Fs->slot];
				uint8_t State = Col.state[Row];
				if (State == 1)
				{
					return Detail::TCellCodec<T>::Get(Col.cells[Row]);
				}
				if (State == 2)
				{
					return T{};
				}
			}
			st_value Value{};
			if (!GApi->cell_get(EnvPtr, Rs.cache, Row, Fs->slot, &Value))
			{
				Detail::Raise(EnvPtr);
			}
			return Detail::TCellCodec<T>::Val(Value);
		}

		// The records a relational field of the first record refers to.
		FRecordset Get(const TField<FRecordset>& Field) const
		{
			NeedOne();
			return Related(Slot(Field.Name, Field.Text));
		}
		FRecordset Related(std::string_view Field) const
		{
			NeedOne();
			std::string Text(Field);
			return Related(Slot(Detail::MakePermanentName(Field), Text.c_str()));
		}

		FValue Get(std::string_view Field) const
		{
			NeedOne();
			std::string Text(Field);
			const st_field_slot* Fs = Slot(Detail::MakePermanentName(Field), Text.c_str());
			st_value Value{};
			if (!GApi->cell_get(EnvPtr, Rs.cache, Rs.rows[0], Fs->slot, &Value))
			{
				Detail::Raise(EnvPtr);
			}
			return FValue(Value);
		}

		// Sets one field of the first record. Inside the field's compute method
		// this assigns the computed value; anywhere else it writes the field.
		void Set(std::string_view Field, const FValue& Value) const
		{
			NeedOne();
			std::string Text(Field);
			const st_field_slot* Fs = Slot(Detail::MakePermanentName(Field), Text.c_str());
			if (!GApi->cell_set(EnvPtr, Rs.cache, Rs.rows[0], Fs->slot, Value.Raw))
			{
				Detail::Raise(EnvPtr);
			}
		}
		template <class T>
		void Set(const TField<T>& Field, std::type_identity_t<T> Value) const
		{
			NeedOne();
			if (!GApi->cell_set(EnvPtr, Rs.cache, Rs.rows[0], Slot(Field.Name, Field.Text)->slot, FValue(Value).Raw))
			{
				Detail::Raise(EnvPtr);
			}
		}

		// Sum of a float field over every record: a tight loop over one column.
		double Sum(const TField<double>& Field) const
		{
			if (!Rs.cache || Rs.n == 0)
			{
				return 0;
			}
			const st_field_slot* Fs = Slot(Field.Name, Field.Text);
			if (Fs->flags & ST_FF_INDIRECT)
			{
				double Acc = 0;
				for (FRecordset Record : *this)
				{
					Acc += Record.Get(Field);
				}
				return Acc;
			}
			if (!GApi->ensure_loaded(EnvPtr, Rs.cache, Fs->slot))
			{
				Detail::Raise(EnvPtr);
			}
			const st_column& Col = Rs.cache->cols[Fs->slot];
			double Acc = 0;
			for (uint32_t Index = 0; Index < Rs.n; ++Index)
			{
				const uint32_t Row = Rs.rows[Index];
				if (Col.state[Row] == 0)
				{ // not loaded: a record the user may not read, which reading one value says (or it is gone)
					st_value Value{};
					if (!GApi->cell_get(EnvPtr, Rs.cache, Row, Fs->slot, &Value))
					{
						Detail::Raise(EnvPtr);
					}
				}
				Acc += Col.cells[Row].f;
			}
			return Acc;
		}

		// ---- big tables ----

		// Many records in one go: the rows are sent to the database together, which
		// is several times faster than one create after another.
		FRecordset CreateMany(const std::vector<FVals>& Values) const;
		// Adds to a whole-number field of this one record in a single step and gives
		// the value it had. Safe when several do it at once: each gets its own number.
		int64_t Increment(std::string_view Field, int64_t By = 1) const
		{
			int64_t Before = 0;
			if (!GApi->increment(EnvPtr, Rs, Detail::MakePermanentName(Field), By, &Before))
			{
				Detail::Raise(EnvPtr);
			}
			return Before;
		}
		// Totals worked out by the database, without loading the records:
		//   Orders.ReadGroup(FDomain(), {"partner_id", "date_order:month"}, {"amount_total:sum", "__count"})
		// gives one row per group: the group's values, then the totals, in the order asked for.
		std::vector<std::vector<FValue>> ReadGroup(const FDomain& Conditions, std::initializer_list<std::string_view> GroupBy,
		                                           std::initializer_list<std::string_view> Aggregates) const;
		// Works through everything a search finds, `BatchSize` records at a time, in id
		// order. Each batch is let go when the function returns, so memory stays flat
		// however many records there are. Use the batch it is given, not records from outside.
		template <class F>
		void ForEachBatch(const FDomain& Conditions, uint32_t BatchSize, F&& Body) const;

		// ---- working with the set, as in Odoo ----

		// Exactly one record, or an error: ensure_one().
		const FRecordset& EnsureOne() const
		{
			if (Rs.n != 1)
			{
				throw FError("expected one record" + (Rs.cache ? " of '" + Model() + "'" : std::string()) + ", got " + std::to_string(Rs.n));
			}
			return *this;
		}
		bool Contains(st_id Wanted) const
		{
			for (uint32_t Index = 0; Index < Rs.n; ++Index)
			{
				if (Id(Index) == Wanted)
				{
					return true;
				}
			}
			return false;
		}
		// Those that are still stored: exists(). One may have been deleted since the set was made.
		FRecordset Exists() const;
		// Those the function says yes to: filtered(). The function is given one record at a time.
		template <class F>
		FRecordset Filtered(F&& Keep) const
		{
			std::vector<st_id> Kept;
			for (uint32_t Index = 0; Index < Rs.n; ++Index)
			{
				if (Keep((*this)[Index]))
				{
					Kept.push_back(Id(Index));
				}
			}
			return Rs.cache ? Browse(Kept.data(), static_cast<uint32_t>(Kept.size())) : *this;
		}
		// In the order of what the function gives for each record: sorted(key=...).
		template <class F>
			requires std::is_invocable_v<F&, FRecordset>
		FRecordset Sorted(F&& Key, bool bDescending = false) const
		{
			using FKeyType = std::decay_t<std::invoke_result_t<F&, FRecordset>>;
			std::vector<std::pair<FKeyType, st_id>> Keyed;
			Keyed.reserve(Rs.n);
			for (uint32_t Index = 0; Index < Rs.n; ++Index)
			{
				Keyed.emplace_back(Key((*this)[Index]), Id(Index));
			}
			std::stable_sort(Keyed.begin(), Keyed.end(), [bDescending](const auto& Left, const auto& Right)
			{ return bDescending ? Right.first < Left.first : Left.first < Right.first; });
			std::vector<st_id> Ordered;
			Ordered.reserve(Keyed.size());
			for (const auto& Entry : Keyed)
			{
				Ordered.push_back(Entry.second);
			}
			return Rs.cache ? Browse(Ordered.data(), static_cast<uint32_t>(Ordered.size())) : *this;
		}
		// In the order of one field: sorted("name").
		FRecordset Sorted(std::string_view Field, bool bDescending = false) const
		{
			std::vector<std::pair<st_value, st_id>> Keyed;
			Keyed.reserve(Rs.n);
			for (uint32_t Index = 0; Index < Rs.n; ++Index)
			{
				Keyed.emplace_back((*this)[Index].Get(Field).Raw, Id(Index));
			}
			std::stable_sort(Keyed.begin(), Keyed.end(), [bDescending](const auto& Left, const auto& Right)
			{ return (bDescending ? Detail::ValueOrder(Right.first, Left.first) : Detail::ValueOrder(Left.first, Right.first)) < 0; });
			std::vector<st_id> Ordered;
			Ordered.reserve(Keyed.size());
			for (const auto& Entry : Keyed)
			{
				Ordered.push_back(Entry.second);
			}
			return Rs.cache ? Browse(Ordered.data(), static_cast<uint32_t>(Ordered.size())) : *this;
		}
		// The records a link leads to, from all of these, each once: mapped("order_id.partner_id").
		FRecordset Mapped(std::string_view Path) const
		{
			FRecordset Current = *this;
			while (!Path.empty() && !Current.IsEmpty())
			{
				const size_t Dot = Path.find('.');
				const std::string_view Step = Path.substr(0, Dot);
				Path = Dot == std::string_view::npos ? std::string_view() : Path.substr(Dot + 1);
				FRecordset Other;
				std::vector<st_id> Found;
				std::unordered_set<st_id> Seen;
				for (uint32_t Index = 0; Index < Current.Num(); ++Index)
				{
					Other = Current[Index].Related(Step);
					for (uint32_t Linked = 0; Linked < Other.Num(); ++Linked)
					{
						if (Seen.insert(Other.Id(Linked)).second)
						{
							Found.push_back(Other.Id(Linked));
						}
					}
				}
				Current = Other.Browse(Found.data(), static_cast<uint32_t>(Found.size()));
			}
			return Path.empty() ? Current : FRecordset();
		}
		// One field of every record, in order: mapped("amount").
		std::vector<FValue> Values(std::string_view Field) const
		{
			std::vector<FValue> Out;
			Out.reserve(Rs.n);
			for (uint32_t Index = 0; Index < Rs.n; ++Index)
			{
				Out.push_back((*this)[Index].Get(Field));
			}
			return Out;
		}
		// Both sets together, each record once: a | b.
		FRecordset operator|(const FRecordset& Other) const
		{
			if (!Rs.cache || !Other.Rs.cache)
			{
				return Rs.cache ? *this : Other;
			}
			SameModel(Other);
			std::vector<st_id> All = Ids();
			std::unordered_set<st_id> Seen(All.begin(), All.end());
			for (uint32_t Index = 0; Index < Other.Rs.n; ++Index)
			{
				if (Seen.insert(Other.Id(Index)).second)
				{
					All.push_back(Other.Id(Index));
				}
			}
			return Browse(All.data(), static_cast<uint32_t>(All.size()));
		}
		// The records in both: a & b.
		FRecordset operator&(const FRecordset& Other) const
		{
			return Common(Other, true);
		}
		// The records of this set that are not in the other: a - b.
		FRecordset operator-(const FRecordset& Other) const
		{
			return Common(Other, false);
		}
		// The same records, in any order.
		bool SameAs(const FRecordset& Other) const
		{
			if (Rs.n != Other.Rs.n || (Rs.n && Rs.cache != Other.Rs.cache))
			{
				return false;
			}
			std::vector<st_id> Mine = Ids(), Theirs = Other.Ids();
			std::sort(Mine.begin(), Mine.end());
			std::sort(Theirs.begin(), Theirs.end());
			return Mine == Theirs;
		}

	private:
		void SameModel(const FRecordset& Other) const
		{
			if (Rs.cache != Other.Rs.cache)
			{
				throw FError("records of '" + Model() + "' and of '" + Other.Model() + "' cannot be put together");
			}
		}
		FRecordset Common(const FRecordset& Other, bool bWanted) const
		{
			if (!Rs.cache)
			{
				return *this;
			}
			std::unordered_set<st_id> Theirs;
			if (Other.Rs.cache)
			{
				SameModel(Other);
				for (uint32_t Index = 0; Index < Other.Rs.n; ++Index)
				{
					Theirs.insert(Other.Id(Index));
				}
			}
			std::vector<st_id> Kept;
			for (uint32_t Index = 0; Index < Rs.n; ++Index)
			{
				if ((Theirs.count(Id(Index)) > 0) == bWanted)
				{
					Kept.push_back(Id(Index));
				}
			}
			return Browse(Kept.data(), static_cast<uint32_t>(Kept.size()));
		}

	public:
		// The fields declared with this attribute switched on ("tracking"), of those the user may see.
		std::vector<std::string> FieldsWith(std::string_view Attr) const
		{
			const st_name* Names = nullptr;
			uint32_t Count = 0;
			if (!GApi->fields_with(EnvPtr, Rs, Detail::MakePermanentName(Attr), &Names, &Count)) // untested (never so): only a failure of the host itself
			{
				Detail::Raise(EnvPtr); // untested: only after a failure of the host itself
			}
			std::vector<std::string> Out;
			for (uint32_t Index = 0; Index < Count; ++Index)
			{
				Out.push_back(Detail::NameStr(Names[Index]));
			}
			return Out;
		}
		// Those of these records that another user may read (or do `Perm` to), by that user's own
		// rights and rules: whom a record may be given to, or shown to.
		FRecordset AllowedFor(st_id Uid, EPerm Perm = EPerm::Read) const
		{
			const st_id* Found = nullptr;
			uint32_t Count = 0;
			if (!GApi->user_may(EnvPtr, Uid, Rs, static_cast<uint32_t>(Perm), &Found, &Count)) // untested (never so): only a failure of the database
			{
				Detail::Raise(EnvPtr); // untested: only after a failure of the database
			}
			return Browse(Found, Count);
		}
		FRecordset Browse(const std::vector<st_id>& Ids) const
		{
			return Browse(Ids.data(), static_cast<uint32_t>(Ids.size()));
		}
		FRecordset Browse(std::initializer_list<st_id> Ids) const
		{
			return Browse(Ids.begin(), static_cast<uint32_t>(Ids.size()));
		}
		FRecordset Browse(const st_id* Ids, uint32_t Count) const
		{
			st_rs Result = GApi->browse(EnvPtr, Rs.cache, Ids, Count);
			if (Detail::Failed(EnvPtr))
			{
				Detail::Raise(EnvPtr);
			}
			return FRecordset(EnvPtr, Result);
		}

		// Name-based call with dynamic arguments (the slow path, for RPC-style use).
		FValue CallDynamic(std::string_view Method, std::initializer_list<FValue> Args = {}) const
		{
			st_value Ret{};
			const st_value* Left = Args.size() ? &Args.begin()->Raw : nullptr;
			if (!GApi->call_dynamic(EnvPtr, Rs, Detail::MakePermanentName(Method), Left, static_cast<uint32_t>(Args.size()), &Ret))
			{
				Detail::Raise(EnvPtr);
			}
			return FValue(Ret);
		}

		template <class R, class... A>
		R Call(const TMethod<R(A...)>& Method, std::type_identity_t<A>... Args) const
		{
			return Method(*this, Args...);
		}

		// The same records with rights and record rules not checked (On), or checked again (Off),
		// as Odoo's sudo(). The user stays the same. Records reached from these (links, method
		// calls) carry the same choice; nothing carries into the next request.
		FRecordset Sudo(bool bOn = true) const
		{
			return FRecordset(GApi->env_sudo(EnvPtr, bOn ? 1 : 0), Rs);
		}
		// Whether these records skip the checks: reached through Sudo(), or the system's own.
		bool IsSudo() const
		{
			return (EnvPtr->flags & ST_ENV_SU) != 0;
		}
		// Throws unless the environment's user may do `Perm` (one operation) to these records:
		// Odoo's check_access. Under sudo it always passes.
		void CheckAccess(EPerm Perm) const
		{
			if (!GApi->check_access(EnvPtr, Rs, static_cast<uint32_t>(Perm)))
			{
				Detail::Raise(EnvPtr);
			}
		}

		FEnv Env() const;
		st_env* RawEnv() const
		{
			return EnvPtr;
		}
		st_rs Raw() const
		{
			return Rs;
		}
	};

	inline FValue FValue::Ids(const FRecordset& Records)
	{
		uint32_t Count = Records.RawEnv() ? Records.Num() : 0;
		if (!Count)
		{
			return Ids(nullptr, 0);
		}
		st_id* List = static_cast<st_id*>(GApi->alloc(Records.RawEnv(), sizeof(st_id) * Count)); // lives as long as the environment
		for (uint32_t Index = 0; Index < Count; ++Index)
		{
			List[Index] = Records.Id(Index);
		}
		return Ids(List, Count);
	}
	inline FValue FValue::Link(const FRecordset& Records)
	{
		FValue Result = Ids(Records);
		Result.Raw.type = ST_IDS_ADD;
		return Result;
	}
	inline FValue FValue::Unlink(const FRecordset& Records)
	{
		FValue Result = Ids(Records);
		Result.Raw.type = ST_IDS_REMOVE;
		return Result;
	}

} // namespace Strata
