// The fields of a model class as its members: they read like the value they hold and are assigned like one.
// Apps include Model.h (or BaseModels.h), never this file.
#pragma once

#include "ModelBasics.h"

namespace Strata
{

	// ---- field members -------------------------------------------------------------

	// A field holding one plain value. Reads like the value and is assigned like one:
	//   if (Order.Amount > 100.0) { Order.State = "sale"; }
	template <class ValueType, uint32_t Kind>
	class TValueField : public Detail::TFieldMember<ValueType>
	{
	public:
		STRATA_INLINE TValueField(Detail::TFieldDecl<TValueField>& Declaration)
			: Detail::TFieldMember<ValueType>(Declaration)
		{
		}
		STRATA_INLINE TValueField(Detail::TFieldDecl<TValueField>&& Declaration)
			: Detail::TFieldMember<ValueType>(Declaration)
		{
		}
		ValueType Get() const
		{
			return this->Owner().Get(this->Key->Field);
		}
		operator ValueType() const
		{
			return Get();
		}
		const TValueField& operator=(std::type_identity_t<ValueType> Value) const
		{
			this->Owner().Set(this->Key->Field, Value);
			return *this;
		}
		const TValueField& operator=(const TValueField& Other) const
		{
			return *this = Other.Get();
		}
		template <class OtherType>
			requires(!std::derived_from<OtherType, Detail::TFieldMember<ValueType>>) && requires(ValueType Mine, const OtherType& Theirs) { Mine == Theirs; }
		friend bool operator==(const TValueField& Left, const OtherType& Right)
		{
			return Left.Get() == Right;
		}
		friend bool operator==(const TValueField& Left, const TValueField& Right)
		{
			return Left.Get() == Right.Get();
		}

		// Text fields join with text:  "Hello " + Partner.Name
		operator std::string() const
			requires std::same_as<ValueType, std::string_view>
		{
			return std::string(Get());
		}
		friend std::string operator+(std::string Left, const TValueField& Right)
			requires std::same_as<ValueType, std::string_view>
		{
			Left.append(Right.Get());
			return Left;
		}
		friend std::string operator+(const TValueField& Left, std::string_view Right)
			requires std::same_as<ValueType, std::string_view>
		{
			std::string Out(Left.Get());
			Out.append(Right);
			return Out;
		}
		friend std::string operator+(const TValueField& Left, const TValueField& Right)
			requires std::same_as<ValueType, std::string_view>
		{
			std::string Out(Left.Get());
			Out.append(Right.Get());
			return Out;
		}
	};
	using FBoolean = TValueField<bool, ST_F_BOOL>;
	using FInteger = TValueField<int64_t, ST_F_INT>;
	using FFloat = TValueField<double, ST_F_FLOAT>;
	using FChar = TValueField<std::string_view, ST_F_CHAR>;
	using FText = TValueField<std::string_view, ST_F_TEXT>;
	using FSelection = TValueField<std::string_view, ST_F_SELECTION>;
	using FDate = TValueField<FDateValue, ST_F_DATE>;             // Order.DateOrder = Today();
	using FDatetime = TValueField<FDatetimeValue, ST_F_DATETIME>; // Order.ConfirmedAt = Now();
	using FMonetary = TValueField<double, ST_F_MONETARY>;
	using FHtml = TValueField<std::string_view, ST_F_HTML>;
	using FBinary = TValueField<std::string_view, ST_F_BINARY>;
	using FJson = TValueField<std::string_view, ST_F_JSON>;

	// A link to one record of another model. Reads as that record (empty when there is none).
	class FMany2one : public Detail::TFieldMember<FRecordset>
	{
	public:
		STRATA_INLINE FMany2one(Detail::TFieldDecl<FMany2one>& Declaration)
			: Detail::TFieldMember<FRecordset>(Declaration)
		{
		}
		STRATA_INLINE FMany2one(Detail::TFieldDecl<FMany2one>&& Declaration)
			: Detail::TFieldMember<FRecordset>(Declaration)
		{
		}
		FRecordset Get() const
		{
			return Owner().Get(Key->Field);
		}
		operator FRecordset() const
		{
			return Get();
		}
		// The linked record's id; 0 when there is none.
		st_id Id() const
		{
			const FRecordset Linked = Get();
			return Linked.IsEmpty() ? 0 : Linked.Id();
		}
		explicit operator bool() const
		{
			return Id() != 0;
		}
		// The linked record as an object of a model class.
		template <class ModelType>
		ModelType As() const
		{
			return Cast<ModelType>(Get());
		}
		const FMany2one& operator=(const FRecordset& Record) const
		{
			Owner().Set(Key->Text, Record.IsEmpty() ? FValue() : FValue::Ref(Record.Id()));
			return *this;
		}
		const FMany2one& operator=(const FMany2one& Other) const
		{
			return *this = Other.Get();
		}
	};

	// The same, knowing the class of the record it links to, so its fields and
	// methods follow with an arrow as in Odoo:  Order.PartnerId->CreditLimit
	template <class ModelType>
	class TMany2one : public FMany2one
	{
		struct FHolder
		{
			ModelType Record;
			ModelType* operator->()
			{
				return &Record;
			}
		};

	public:
		STRATA_INLINE TMany2one(Detail::TFieldDecl<FMany2one>& Declaration)
			: FMany2one(Declaration)
		{
		}
		STRATA_INLINE TMany2one(Detail::TFieldDecl<FMany2one>&& Declaration)
			: FMany2one(Declaration)
		{
		}
		FHolder operator->() const
		{
			return FHolder{Cast<ModelType>(Get())};
		}
		using FMany2one::operator=;
	};

	// A link to one record of any of the models the field names. Reads as that record: empty when there
	// is none, or when it is gone. Its Model() says which model it is of.
	class FReference : public Detail::TFieldMember<FRecordset>
	{
	public:
		STRATA_INLINE FReference(Detail::TFieldDecl<FReference>& Declaration)
			: Detail::TFieldMember<FRecordset>(Declaration)
		{
		}
		STRATA_INLINE FReference(Detail::TFieldDecl<FReference>&& Declaration)
			: Detail::TFieldMember<FRecordset>(Declaration)
		{
		}
		FRecordset Get() const
		{
			return Owner().Related(Key->Text);
		}
		operator FRecordset() const
		{
			return Get();
		}
		explicit operator bool() const
		{
			return !Get().IsEmpty();
		}
		const FReference& operator=(const FRecordset& Record) const
		{
			const std::string To = Record.IsEmpty() ? std::string() : Record.Model() + "," + std::to_string(Record.Id());
			Owner().Set(Key->Text, To.empty() ? FValue() : FValue(std::string_view(To)));
			return *this;
		}
		const FReference& operator=(const FReference& Other) const
		{
			return *this = Other.Get();
		}
	};

	// The records linked to this one: a one2many or a many2many.
	template <uint32_t Kind>
	class TManyField : public Detail::TFieldMember<FRecordset>
	{
	public:
		STRATA_INLINE TManyField(Detail::TFieldDecl<TManyField>& Declaration)
			: Detail::TFieldMember<FRecordset>(Declaration)
		{
		}
		STRATA_INLINE TManyField(Detail::TFieldDecl<TManyField>&& Declaration)
			: Detail::TFieldMember<FRecordset>(Declaration)
		{
		}
		FRecordset Get() const
		{
			return Owner().Get(Key->Field);
		}
		operator FRecordset() const
		{
			return Get();
		}
		uint32_t Num() const
		{
			return Get().Num();
		}
		bool IsEmpty() const
		{
			return Get().IsEmpty();
		}
		// The linked records as objects of a model class.
		template <class ModelType>
		ModelType As() const
		{
			return Cast<ModelType>(Get());
		}
		// The total of one of their fields, by name: Order.LineIds.Sum("price")
		double Sum(std::string_view Field) const
		{
			double Total = 0;
			for (FRecordset Record : Get())
			{
				Total += Record.Get(Field).AsFloat();
			}
			return Total;
		}
		// Replaces the list.
		const TManyField& operator=(const FRecordset& Records) const
		{
			Owner().Set(Key->Text, FValue::Ids(Records));
			return *this;
		}
		const TManyField& operator=(const TManyField& Other) const
		{
			return *this = Other.Get();
		}
	};
	using FOne2many = TManyField<ST_F_ONE2MANY>;
	using FMany2many = TManyField<ST_F_MANY2MANY>;

	// The same, knowing the class of the records it lists:
	//   for (FSaleOrderLine& Line : Order.LineIds) { ... }
	//   Order.LineIds.Sum(&FSaleOrderLine::Price)
	template <class ModelType, uint32_t Kind>
	class TTypedMany : public TManyField<Kind>
	{
	public:
		STRATA_INLINE TTypedMany(Detail::TFieldDecl<TManyField<Kind>>& Declaration)
			: TManyField<Kind>(Declaration)
		{
		}
		STRATA_INLINE TTypedMany(Detail::TFieldDecl<TManyField<Kind>>&& Declaration)
			: TManyField<Kind>(Declaration)
		{
		}
		auto begin() const
		{
			return Detail::TRowIterator<ModelType>(this->Get());
		}
		auto end() const
		{
			return Detail::FRowEnd{};
		}
		// Straight from the column: no record is visited one by one.
		double Sum(FFloat ModelType::* Member) const
		{
			return this->Get().Sum((ModelType::Prototype().*Member).FieldKey());
		}
		using TManyField<Kind>::Sum;
		using TManyField<Kind>::operator=;
	};
	template <class ModelType>
	using TOne2many = TTypedMany<ModelType, ST_F_ONE2MANY>;
	template <class ModelType>
	using TMany2many = TTypedMany<ModelType, ST_F_MANY2MANY>;

} // namespace Strata
