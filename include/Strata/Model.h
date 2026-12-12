// Strata/Model.h
//
// Models declared as classes, the way Odoo declares them:
//
//   struct FSaleOrder : TModel<FSaleOrder>
//   {
//       static constexpr auto _name = "sale.order";
//       static constexpr auto _description = "Sales order";
//
//       FChar                  Name      = Char("name").Required();
//       TMany2one<FResPartner> PartnerId = Many2one("partner_id", "res.partner").Required();
//       FFloat                 Amount    = Float("amount").Default(0.0);
//
//       STRATA_METHOD("action_confirm", Confirm)
//       bool Confirm_Implementation()
//       {
//           for (FSaleOrder& Order : *this)
//           {
//               if (Order.Amount > Order.PartnerId->CreditLimit) { throw FError("over the limit"); }
//           }
//           return Write({{"state", "sale"}});
//       }
//   };
//
// and in the app:   App.Register<FSaleOrder>();
//
// A class with _inherit and no _name adds to a model another app owns. A method
// it declares under a name that exists overrides it; give it an FSuper
// parameter and Super(...) runs the version it replaced:
//
//       STRATA_METHOD("greeting", Greeting)
//       std::string Greeting_Implementation(FSuper Super)
//       {
//           return Super() + "!";
//       }
//
// Everything here is built on the definitions in Sdk.h, so classes and
// App.Model(...) can be mixed, also on the same model.
//
// A model class holds field members and methods only: no members of other
// kinds, and no constructor. One object per thread is reused for every call.
#pragma once

#include "Base.h"

#include <algorithm>
#include <atomic>
#include <concepts>
#include <cstring>
#include <deque>
#include <mutex>
#include <exception>
#include <string>
#include <tuple>
#include <vector>

// The small steps of setting up a model object must not become function calls.
#if defined(_MSC_VER)
#	define STRATA_INLINE __forceinline
#else
#	define STRATA_INLINE inline __attribute__((always_inline))
#endif

namespace Strata
{
	template <class T>
	class TModel;
	template <class M>
	M Cast(const FRecordset& Records);

	namespace Detail
	{
		// What a field member of a model class points at: one per member, made
		// once and kept for the life of the program.
		struct FMemberKeyBase
		{
			size_t Offset = 0; // where the member sits inside its model object
			const char* Text = nullptr;
		};
		template <class V>
		struct TMemberKey : FMemberKeyBase
		{
			TField<V> Field;
			explicit TMemberKey(const char* Name)
				: Field(Name)
			{
				Text = Name;
				Field.Bind();
			}
		};

		struct FClassInfo
		{
			std::recursive_mutex Mu;
			std::atomic<bool> bReady{false};
			bool bPreparing = false;
			std::vector<FMemberKeyBase*> Fields;
			std::deque<std::string> Names;
			void* Proto = nullptr; // an object of the class that is never used for records: its members name the fields
		};

		// How the next model object comes to life. A model class has no
		// constructor of its own, so its base reads this instead.
		struct FBirth
		{
			st_env* Env = nullptr;
			st_rs Rs{};
			FModelBuilder* Builder = nullptr; // where declarations go
			FClassInfo* DeclareFor = nullptr; // set: the object is read for what this class declares
			FClassInfo* CollectFor = nullptr; // set: the object is the one that names this class's fields
			bool bSet = false;                // unset: the next object starts out empty
		};
		inline thread_local FBirth GBirth;

		// The part of a model object that does not depend on its class.
		class FModelCore : public FRecordset
		{
			FModelBuilder* Builder = nullptr;
			FClassInfo* DeclareFor = nullptr;
			FClassInfo* CollectFor = nullptr;

		public:
			// These hold for the class whose members are being set up right now:
			// a class that extends another is set up in two steps, base first.
			FModelBuilder* Declaring = nullptr;
			FClassInfo* Info = nullptr;
			uint32_t NextField = 0;
			bool bCollecting = false;

			STRATA_INLINE FModelCore()
			{
				if (GBirth.bSet)
				{
					const FBirth Birth = GBirth;
					GBirth = FBirth{};
					static_cast<FRecordset&>(*this) = FRecordset(Birth.Env, Birth.Rs);
					Builder = Birth.Builder;
					DeclareFor = Birth.DeclareFor;
					CollectFor = Birth.CollectFor;
				}
			}
			FModelCore(const FModelCore&) = delete;
			FModelCore& operator=(const FModelCore&) = delete;

			// The members that follow belong to the class `Level` describes.
			STRATA_INLINE void EnterLevel(FClassInfo* Level)
			{
				Info = Level;
				NextField = 0;
				bCollecting = CollectFor == Level;
				Declaring = DeclareFor == Level ? Builder : nullptr;
			}
			// Points this object at other records. (Assigning one model object to another is not possible: use this, or a new variable.)
			STRATA_INLINE void Rebind(const FRecordset& Records)
			{
				static_cast<FRecordset&>(*this) = Records;
			}
		};

		// The first object of a class in a program names its fields and methods, once.
		template <class C>
		void PrepareClass(FClassInfo& Info)
		{
			std::lock_guard<std::recursive_mutex> Lock(Info.Mu);
			if (Info.bReady.load() || Info.bPreparing)
			{
				return;
			}
			Info.bPreparing = true;
			Info.Fields.clear();
			GBirth = FBirth{};
			GBirth.CollectFor = &Info;
			GBirth.bSet = true;
			try
			{
				Info.Proto = new C();
			}
			catch (...)
			{
				GBirth = FBirth{};
				Info.bPreparing = false;
				throw;
			}
			Info.bPreparing = false;
			Info.bReady.store(true);
		}

		// Walks records one at a time, as objects of the model class C.
		struct FRowEnd
		{
		};
		template <class C>
		class TRowIterator
		{
			C Row;
			FRecordset All;
			uint32_t Index = 0;

		public:
			explicit TRowIterator(const FRecordset& Records)
				: All(Records)
			{
				if (All.Num() > 0)
				{
					Row.Rebind(All[0]);
				}
			}
			C& operator*()
			{
				return Row;
			}
			TRowIterator& operator++()
			{
				if (++Index < All.Num())
				{
					Row.Rebind(All[Index]);
				}
				return *this;
			}
			bool operator!=(FRowEnd) const
			{
				return Index < All.Num();
			}
		};

		template <class Accessor>
		struct TFieldDecl
		{
			FModelCore* Owner;
			const char* Name;
			FFieldSpec* Spec; // only while the class is being declared; the field member that takes this frees it

			STRATA_INLINE TFieldDecl(FModelCore* Core, const char* Text, FFieldSpec* Made)
				: Owner(Core), Name(Text), Spec(Made)
			{
			}
			TFieldDecl(const TFieldDecl&) = delete;

			// The options Odoo's fields take, under the same names where C++ allows.
			STRATA_INLINE TFieldDecl& Required(bool bOn = true)
			{
				if (Spec)
				{
					Spec->Required(bOn);
				}
				return *this;
			}
			STRATA_INLINE TFieldDecl& Readonly(bool bOn = true)
			{
				if (Spec)
				{
					Spec->Readonly(bOn);
				}
				return *this;
			}
			// The label people see (Odoo: string="...").
			STRATA_INLINE TFieldDecl& String(std::string_view Text)
			{
				if (Spec)
				{
					Spec->Label(Text);
				}
				return *this;
			}
			STRATA_INLINE TFieldDecl& Help(std::string_view Text)
			{
				if (Spec)
				{
					Spec->Help(Text);
				}
				return *this;
			}
			STRATA_INLINE TFieldDecl& Default(FValue Value)
			{
				if (Spec)
				{
					Spec->Default(Value);
				}
				return *this;
			}
			STRATA_INLINE TFieldDecl& OnDelete(st_ondelete What)
			{
				if (Spec)
				{
					Spec->OnDelete(What);
				}
				return *this;
			}
			// A method that gives the default: DefaultFrom("_default_date").
			STRATA_INLINE TFieldDecl& DefaultFrom(std::string_view Method)
			{
				if (Spec)
				{
					Spec->DefaultFrom(Method);
				}
				return *this;
			}
			// A method that gives the columns of a board grouped by this link: GroupExpand("_read_group_stage_ids").
			STRATA_INLINE TFieldDecl& GroupExpand(std::string_view Method)
			{
				if (Spec)
				{
					Spec->GroupExpand(Method);
				}
				return *this;
			}
			STRATA_INLINE TFieldDecl& Digits(int Decimals)
			{
				if (Spec)
				{
					Spec->Digits(Decimals);
				}
				return *this;
			}
			STRATA_INLINE TFieldDecl& Size(int Characters)
			{
				if (Spec)
				{
					Spec->Size(Characters);
				}
				return *this;
			}
			STRATA_INLINE TFieldDecl& Index(bool bOn = true)
			{
				if (Spec)
				{
					Spec->Index(bOn);
				}
				return *this;
			}
			STRATA_INLINE TFieldDecl& Copy(bool bOn = true)
			{
				if (Spec)
				{
					Spec->Copy(bOn);
				}
				return *this;
			}
			// Never sent, searched or written from outside: a password, a key, a token's hash.
			STRATA_INLINE TFieldDecl& Secret(bool bOn = true)
			{
				if (Spec)
				{
					Spec->Secret(bOn);
				}
				return *this;
			}
			// The roles that see the field (Odoo's groups=); for everyone else it is not there.
			STRATA_INLINE TFieldDecl& Groups(std::string_view Roles)
			{
				if (Spec)
				{
					Spec->Groups(Roles);
				}
				return *this;
			}
			// A link held to records that every one of the record's companies shares (Odoo's check_company).
			STRATA_INLINE TFieldDecl& CheckCompany(bool bOn = true)
			{
				if (Spec)
				{
					Spec->CheckCompany(bOn);
				}
				return *this;
			}
			// On a mixin's One2many: a table of its own for each model that takes the mixin.
			STRATA_INLINE TFieldDecl& OwnTable(bool bOn = true)
			{
				if (Spec)
				{
					Spec->OwnTable(bOn);
				}
				return *this;
			}
			// The record's chatter tells every change of the field (Odoo's tracking=True).
			STRATA_INLINE TFieldDecl& Tracking(bool bOn = true)
			{
				if (Spec)
				{
					Spec->Tracking(bOn);
				}
				return *this;
			}
			// The people this link to res.users names follow the record, and the newly named are told.
			STRATA_INLINE TFieldDecl& Assigns(bool bOn = true)
			{
				if (Spec)
				{
					Spec->Assigns(bOn);
				}
				return *this;
			}
			// Kept beside the record: writing nothing else leaves its write_date and write_uid as they are.
			STRATA_INLINE TFieldDecl& Aside(bool bOn = true)
			{
				if (Spec)
				{
					Spec->Aside(bOn);
				}
				return *this;
			}
			// A setting with one value for the whole database, not one per company.
			STRATA_INLINE TFieldDecl& ForDatabase(bool bOn = true)
			{
				if (Spec)
				{
					Spec->ForDatabase(bOn);
				}
				return *this;
			}
			// The ir.config_parameter key a setting takes the place of.
			STRATA_INLINE TFieldDecl& Replaces(std::string_view Key)
			{
				if (Spec)
				{
					Spec->Replaces(Key);
				}
				return *this;
			}
			// The role name everyone passes while a yes-or-no setting is on (Odoo's implied_group).
			STRATA_INLINE TFieldDecl& ImpliedGroup(std::string_view Role)
			{
				if (Spec)
				{
					Spec->ImpliedGroup(Role);
				}
				return *this;
			}
			STRATA_INLINE TFieldDecl& CurrencyField(std::string_view Field)
			{
				if (Spec)
				{
					Spec->CurrencyField(Field);
				}
				return *this;
			}
			STRATA_INLINE TFieldDecl& Domain(std::string_view Text)
			{
				if (Spec)
				{
					Spec->Domain(Text);
				}
				return *this;
			}
			// The method that works the value out, by its Odoo name: "_compute_total".
			STRATA_INLINE TFieldDecl& Compute(std::string_view Method)
			{
				if (Spec)
				{
					Spec->Attr("compute", FValue(Method));
				}
				return *this;
			}
			// The method that carries a value given for a computed field over to what it is worked out from.
			STRATA_INLINE TFieldDecl& Inverse(std::string_view Method)
			{
				if (Spec)
				{
					Spec->Inverse(Method);
				}
				return *this;
			}
			STRATA_INLINE TFieldDecl& DependsContext(std::initializer_list<std::string_view> Keys)
			{
				if (Spec)
				{
					Spec->DependsContext(Keys);
				}
				return *this;
			}
			STRATA_INLINE TFieldDecl& Depends(std::initializer_list<std::string_view> Paths)
			{
				if (Spec)
				{
					Spec->Depends(Paths);
				}
				return *this;
			}
			STRATA_INLINE TFieldDecl& Store(bool bOn = true)
			{
				if (Spec)
				{
					Spec->Stored(bOn);
				}
				return *this;
			}
			// The value of a field on a linked record: Related("partner_id.email").
			TFieldDecl& Related(std::string_view Path)
			{
				if (Spec)
				{
					FFieldSpec* Fresh = new FFieldSpec(::Strata::Related(Path));
					for (const auto& [Key, Value] : Spec->Attrs)
					{
						Fresh->Attr(Key, Value);
					}
					delete Spec;
					Spec = Fresh;
				}
				return *this;
			}
			STRATA_INLINE TFieldDecl& Relation(std::string_view Table, std::string_view Column1 = {}, std::string_view Column2 = {})
			{
				if (Spec)
				{
					Spec->Relation(Table, Column1, Column2);
				}
				return *this;
			}
			STRATA_INLINE TFieldDecl& SelectionAdd(std::initializer_list<std::pair<std::string_view, std::string_view>> Items)
			{
				if (Spec)
				{
					Spec->SelectionAdd(Items);
				}
				return *this;
			}
		};

		// Shared by every field member: finds its key, and declares the field when asked to.
		template <class V>
		class TFieldMember
		{
		protected:
			const TMemberKey<V>* Key;

			template <class Accessor>
			STRATA_INLINE explicit TFieldMember(TFieldDecl<Accessor>& Decl)
			{
				FModelCore& Core = *Decl.Owner;
				const uint32_t Index = Core.NextField++;
				if (Core.bCollecting)
				{
					auto* Made = new TMemberKey<V>(Core.Info->Names.emplace_back(Decl.Name).c_str());
					Made->Offset = static_cast<size_t>(reinterpret_cast<const char*>(this) - reinterpret_cast<const char*>(&Core));
					Core.Info->Fields.push_back(Made);
				}
				Key = static_cast<const TMemberKey<V>*>(Core.Info->Fields[Index]);
				if (Decl.Spec)
				{
					Core.Declaring->Field(Decl.Name, *Decl.Spec);
					delete Decl.Spec;
					Decl.Spec = nullptr;
				}
			}
			TFieldMember(const TFieldMember&) = delete;

			// The record this member belongs to.
			const FModelCore& Owner() const
			{
				return *reinterpret_cast<const FModelCore*>(reinterpret_cast<const char*>(this) - Key->Offset);
			}

		public:
			const TField<V>& FieldKey() const
			{
				return Key->Field;
			}
			const char* FieldName() const
			{
				return Key->Text;
			}
		};

		// A method is written with plain C++ types; text crosses to the host as a view of it.
		template <class X>
		struct TWire
		{
			using FType = X;
		};
		template <>
		struct TWire<std::string>
		{
			using FType = std::string_view;
		};

		// What Super() may be handed, as the type the host passes on.
		template <class X>
		struct TSuperArg
		{
			using FType = std::conditional_t<std::is_same_v<X, bool>, bool,
			                                 std::conditional_t<std::is_integral_v<X>, int64_t,
			                                                    std::conditional_t<std::is_floating_point_v<X>, double,
			                                                                       std::conditional_t<std::is_convertible_v<X, std::string_view>, std::string_view,
			                                                                                          std::conditional_t<std::is_base_of_v<FRecordset, X>, FRecordset, X>>>>>;
		};
	} // namespace Detail

	// What Super(...) gives back inside a method. It turns into whatever the
	// method returns, so it is written without naming a type:
	//   return Super(Vals);      std::string Text = Super();      Super();
	// Give a number a name before doing sums with it:  int64_t Before = Super(Count);
	template <class... A>
	class TSuperResult
	{
		st_call* Frame;
		uint64_t Sig;
		std::tuple<A...> Args;
		bool bRan = false;

		template <class W>
		STRATA_INLINE W Run()
		{
			if (Sig != Detail::Signature<W, A...>())
			{
				throw FError("Super() is used as another type than the method returns, or with other arguments than it takes");
			}
			bRan = true;
			return std::apply([this](const A&... Each)
			{
				return TCall<W(A...)>(Frame).Super(Each...);
			}, Args);
		}
		// The result is not used: run it all the same, whatever it gives back.
		void RunDiscarded()
		{
			const uint64_t Code = Sig & 15;
			if (Code == TAbi<void>::Code)
			{
				Run<void>();
			}
			else if (Code == TAbi<bool>::Code)
			{
				(void)Run<bool>();
			}
			else if (Code == TAbi<int64_t>::Code)
			{
				(void)Run<int64_t>();
			}
			else if (Code == TAbi<double>::Code)
			{
				(void)Run<double>();
			}
			else if (Code == TAbi<std::string_view>::Code)
			{
				(void)Run<std::string_view>();
			}
			else if (Code == TAbi<FValue>::Code)
			{
				(void)Run<FValue>();
			}
			else if (Code == TAbi<FVals>::Code)
			{
				(void)Run<FVals>();
			}
			else
			{
				(void)Run<FRecordset>();
			}
		}

	public:
		template <class... ArgTypes>
		STRATA_INLINE TSuperResult(st_call* Call, uint64_t Code, ArgTypes&&... Values)
			: Frame(Call), Sig(Code), Args(std::forward<ArgTypes>(Values)...)
		{
		}
		TSuperResult(const TSuperResult&) = delete;
		STRATA_INLINE ~TSuperResult() noexcept(false)
		{
			if (!bRan && std::uncaught_exceptions() == 0)
			{
				RunDiscarded();
			}
		}
		template <class R>
			requires requires { TAbi<typename Detail::TWire<R>::FType>::Code; }
		STRATA_INLINE operator R()
		{
			return R(Run<typename Detail::TWire<R>::FType>());
		}
		// Text joins straight on:  return Super() + "!";
		friend std::string operator+(TSuperResult&& Left, const char* Right)
		{
			std::string Out = Left;
			return Out.append(Right);
		}
		friend std::string operator+(TSuperResult&& Left, const std::string& Right)
		{
			std::string Out = Left;
			return Out.append(Right);
		}
		friend std::string operator+(const char* Left, TSuperResult&& Right)
		{
			std::string Out = Right;
			return Left + Out;
		}
		friend std::string operator+(const std::string& Left, TSuperResult&& Right)
		{
			std::string Out = Right;
			return Left + Out;
		}
	};

	// A method that takes an FSuper can run the version of itself that it
	// replaced, as super() does in Odoo:
	//   std::string Greeting_Implementation(FSuper Super) { return Super() + "!"; }
	class FSuper
	{
		st_call* Frame;
		uint64_t Sig;

	public:
		FSuper(st_call* Call, uint64_t Code)
			: Frame(Call), Sig(Code)
		{
		}
		template <class... ArgTypes>
		STRATA_INLINE TSuperResult<typename Detail::TSuperArg<std::decay_t<ArgTypes>>::FType...> operator()(ArgTypes&&... Args) const
		{
			return TSuperResult<typename Detail::TSuperArg<std::decay_t<ArgTypes>>::FType...>(Frame, Sig, std::forward<ArgTypes>(Args)...);
		}
	};

	namespace Detail
	{
		template <class Sig>
		struct TMemberSig;
		template <class C, class R, class... A>
		struct TMemberSig<R (C::*)(A...)>
		{
			using FClass = C;
			using FResult = R;
			using FKey = TMethod<typename TWire<R>::FType(typename TWire<A>::FType...)>;
		};
		template <class C, class R, class... A>
		struct TMemberSig<R (C::*)(FSuper, A...)> : TMemberSig<R (C::*)(A...)>
		{
		};

		// The key of a method declared with STRATA_METHOD, made when its class is first used.
		template <auto Fn>
		struct TMethodSlot
		{
			static inline typename TMemberSig<decltype(Fn)>::FKey* Key = nullptr;
		};

		// One object of each model class per thread, used for every method call on that thread.
		template <class C>
		STRATA_INLINE C& ThreadObject()
		{
			static thread_local C Object;
			return Object;
		}
		// Points the thread's object at the records of one call, and back afterwards:
		// a method may call another method of the same class on other records.
		struct FCallScope
		{
			FModelCore& Core;
			FRecordset Saved;
			STRATA_INLINE FCallScope(FModelCore& Object, st_call* Call)
				: Core(Object), Saved(Object)
			{
				Core.Rebind(FRecordset(Call->env, Call->self));
			}
			STRATA_INLINE ~FCallScope()
			{
				Core.Rebind(Saved);
			}
		};
		template <class C, class R, class Body>
		STRATA_INLINE typename TWire<R>::FType RunMember(st_call* Frame, Body&& Call)
		{
			C& Object = ThreadObject<C>();
			const FCallScope Scope(Object, Frame);
			if constexpr (std::is_void_v<R>)
			{
				Call(Object);
			}
			else if constexpr (std::is_same_v<R, std::string>)
			{
				return FEnv(Frame->env).Hold(Call(Object)); // kept until the request ends
			}
			else
			{
				return Call(Object);
			}
		}

		// What the host calls for such a method.
		template <auto Fn, class Sig = decltype(Fn)>
		struct TMemberCall;
		template <auto Fn, class C, class R, class... A>
		struct TMemberCall<Fn, R (C::*)(A...)>
		{
			using FWireResult = typename TWire<R>::FType;
			FWireResult operator()(TCall<FWireResult(typename TWire<A>::FType...)>& Self, typename TWire<A>::FType... Args) const
			{
				return RunMember<C, R>(Self.Frame, [&](C& Object) -> R
				{
					return (Object.*Fn)(static_cast<A>(Args)...);
				});
			}
		};
		template <auto Fn, class C, class R, class... A>
		struct TMemberCall<Fn, R (C::*)(FSuper, A...)>
		{
			using FWireResult = typename TWire<R>::FType;
			FWireResult operator()(TCall<FWireResult(typename TWire<A>::FType...)>& Self, typename TWire<A>::FType... Args) const
			{
				static constexpr uint64_t Sig = Signature<FWireResult, typename TWire<A>::FType...>();
				return RunMember<C, R>(Self.Frame, [&](C& Object) -> R
				{
					return (Object.*Fn)(FSuper(Self.Frame, Sig), static_cast<A>(Args)...);
				});
			}
		};

		struct FMethodMember
		{
		};
		struct FConstraintMember
		{
		};

		// A record rule being declared: Rule(...) gives one, its options follow, and the
		// FRecordRule member it is assigned to hands it to the model (when the class is declared).
		struct FRuleDecl
		{
			FModelBuilder* Declaring;
			std::string_view Key;
			FLocText Sentence;
			FDomain Domain;
			EPerm Ops = EPerm::All;
			bool bGlobal = false;
			std::vector<std::pair<std::string_view, st_rule_mode>> Switches;

			// Holds for every user (Odoo's global rule): typically the company rule.
			FRuleDecl& Global()
			{
				bGlobal = true;
				return *this;
			}
			// The operations it applies to; all four unless said (Odoo).
			FRuleDecl& Perms(EPerm Which)
			{
				Ops = Which;
				return *this;
			}
			// Switched on as an allow for these roles (external ids): their users see what it lets through.
			FRuleDecl& OnFor(std::initializer_list<std::string_view> Roles)
			{
				for (std::string_view Role : Declaring ? Roles : std::initializer_list<std::string_view>())
				{
					Switches.emplace_back(Role, ST_RULE_ALLOW);
				}
				return *this;
			}
			// Switched on as a forbid for these roles: their users, and those of every role built on them, never see it.
			FRuleDecl& ForbidFor(std::initializer_list<std::string_view> Roles)
			{
				for (std::string_view Role : Declaring ? Roles : std::initializer_list<std::string_view>())
				{
					Switches.emplace_back(Role, ST_RULE_FORBID);
				}
				return *this;
			}
		};
	} // namespace Detail

	// A record rule (Odoo's ir.rule), declared as a member of its model's class next to the fields:
	//   FRecordRule CompanyRule = Rule("sale_order_comp_rule", LOCTEXT("RuleCompany", "Orders of the user's companies"),
	//                                  FDomain{{"company_id", ST_IN, Strata::UserCompanies}}).Global();
	//   FRecordRule Personal = Rule("sale_order_personal_rule", LOCTEXT("RulePersonal", "The user's own orders"),
	//                               FDomain{{"user_id", ST_EQ, Strata::UserId}}).OnFor({"sale.group_sale_salesman"});
	// The key is the rule's external id within the app; the sentence is what administrators read
	// and switch the rule on by. The member itself holds nothing.
	class FRecordRule
	{
	public:
		STRATA_INLINE FRecordRule(const Detail::FRuleDecl& Decl)
		{
			if (Decl.Declaring)
			{
				Decl.Declaring->Rule(Decl.Key, Decl.Sentence, Decl.Domain, Decl.Ops, Decl.bGlobal);
				for (const auto& [Role, Mode] : Decl.Switches)
				{
					Decl.Declaring->RuleOn(Decl.Key, Role, Mode);
				}
			}
		}
	};

	// A rule the database keeps for a model, declared as a member of its class:
	//   FConstraint NameUnique = Unique("name_uniq", {"name"}, "That name is taken");
	//   FConstraint NotNegative = Check("amount_positive", FDomain{{"amount", ST_GE, 0.0}}, "The amount cannot be negative");
	using FConstraint = Detail::FConstraintMember;

	// ---- field members -------------------------------------------------------------

	// A field holding one plain value. Reads like the value and is assigned like one:
	//   if (Order.Amount > 100.0) { Order.State = "sale"; }
	template <class V, uint32_t Kind>
	class TValueField : public Detail::TFieldMember<V>
	{
	public:
		STRATA_INLINE TValueField(Detail::TFieldDecl<TValueField>& Decl)
			: Detail::TFieldMember<V>(Decl)
		{
		}
		STRATA_INLINE TValueField(Detail::TFieldDecl<TValueField>&& Decl)
			: Detail::TFieldMember<V>(Decl)
		{
		}
		V Get() const
		{
			return this->Owner().Get(this->Key->Field);
		}
		operator V() const
		{
			return Get();
		}
		const TValueField& operator=(std::type_identity_t<V> Value) const
		{
			this->Owner().Set(this->Key->Field, Value);
			return *this;
		}
		const TValueField& operator=(const TValueField& Other) const
		{
			return *this = Other.Get();
		}
		template <class X>
			requires(!std::derived_from<X, Detail::TFieldMember<V>>) && requires(V Mine, const X& Theirs) { Mine == Theirs; }
		friend bool operator==(const TValueField& Left, const X& Right)
		{
			return Left.Get() == Right;
		}
		friend bool operator==(const TValueField& Left, const TValueField& Right)
		{
			return Left.Get() == Right.Get();
		}

		// Text fields join with text:  "Hello " + Partner.Name
		operator std::string() const
			requires std::same_as<V, std::string_view>
		{
			return std::string(Get());
		}
		friend std::string operator+(std::string Left, const TValueField& Right)
			requires std::same_as<V, std::string_view>
		{
			Left.append(Right.Get());
			return Left;
		}
		friend std::string operator+(const TValueField& Left, std::string_view Right)
			requires std::same_as<V, std::string_view>
		{
			std::string Out(Left.Get());
			Out.append(Right);
			return Out;
		}
		friend std::string operator+(const TValueField& Left, const TValueField& Right)
			requires std::same_as<V, std::string_view>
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
		STRATA_INLINE FMany2one(Detail::TFieldDecl<FMany2one>& Decl)
			: Detail::TFieldMember<FRecordset>(Decl)
		{
		}
		STRATA_INLINE FMany2one(Detail::TFieldDecl<FMany2one>&& Decl)
			: Detail::TFieldMember<FRecordset>(Decl)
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
		template <class M>
		M As() const
		{
			return Cast<M>(Get());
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
	template <class M>
	class TMany2one : public FMany2one
	{
		struct FHolder
		{
			M Record;
			M* operator->()
			{
				return &Record;
			}
		};

	public:
		STRATA_INLINE TMany2one(Detail::TFieldDecl<FMany2one>& Decl)
			: FMany2one(Decl)
		{
		}
		STRATA_INLINE TMany2one(Detail::TFieldDecl<FMany2one>&& Decl)
			: FMany2one(Decl)
		{
		}
		FHolder operator->() const
		{
			return FHolder{Cast<M>(Get())};
		}
		using FMany2one::operator=;
	};

	// The records linked to this one: a one2many or a many2many.
	template <uint32_t Kind>
	class TManyField : public Detail::TFieldMember<FRecordset>
	{
	public:
		STRATA_INLINE TManyField(Detail::TFieldDecl<TManyField>& Decl)
			: Detail::TFieldMember<FRecordset>(Decl)
		{
		}
		STRATA_INLINE TManyField(Detail::TFieldDecl<TManyField>&& Decl)
			: Detail::TFieldMember<FRecordset>(Decl)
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
		template <class M>
		M As() const
		{
			return Cast<M>(Get());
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
	template <class M, uint32_t Kind>
	class TTypedMany : public TManyField<Kind>
	{
	public:
		STRATA_INLINE TTypedMany(Detail::TFieldDecl<TManyField<Kind>>& Decl)
			: TManyField<Kind>(Decl)
		{
		}
		STRATA_INLINE TTypedMany(Detail::TFieldDecl<TManyField<Kind>>&& Decl)
			: TManyField<Kind>(Decl)
		{
		}
		auto begin() const
		{
			return Detail::TRowIterator<M>(this->Get());
		}
		auto end() const
		{
			return Detail::FRowEnd{};
		}
		// Straight from the column: no record is visited one by one.
		double Sum(FFloat M::* Member) const
		{
			return this->Get().Sum((M::Prototype().*Member).FieldKey());
		}
		using TManyField<Kind>::Sum;
		using TManyField<Kind>::operator=;
	};
	template <class M>
	using TOne2many = TTypedMany<M, ST_F_ONE2MANY>;
	template <class M>
	using TMany2many = TTypedMany<M, ST_F_MANY2MANY>;

	// ---- the records, as objects of their own class -----------------------------------

	namespace Detail
	{
		// What TModel and TExtend both give a model class: its records come back as that
		// class from create, search, copy, filtered, sorted and the set operators, and
		// for (FSaleOrder& Order : Orders) visits them one at a time.
		template <class Self, class Parent>
		class TTyped : public Parent
		{
		public:
			using FIterator = Detail::TRowIterator<Self>;
			FIterator begin() const
			{
				return FIterator(*this);
			}
			Detail::FRowEnd end() const
			{
				return {};
			}
			Self Create(std::initializer_list<std::pair<std::string_view, FValue>> Values) const
			{
				return Cast<Self>(Base::Create(*this, this->Env().Vals(Values)));
			}
			Self Search(const FDomain& Domain) const
			{
				return Cast<Self>(Base::Search(*this, Domain));
			}
			// Many records in one go; the rows are sent to the database together.
			Self CreateMany(const std::vector<FVals>& Values) const
			{
				return Cast<Self>(FRecordset::CreateMany(Values));
			}
			// Works through everything a search finds, a batch at a time, with flat memory:
			//   Orders.ForEachBatch(FDomain{{"state", ST_EQ, "draft"}}, 10000, [](FSaleOrder& Batch) { ... });
			template <class F>
			void ForEachBatch(const FDomain& Conditions, uint32_t BatchSize, F&& Body) const
			{
				FRecordset::ForEachBatch(Conditions, BatchSize, [&Body](const FRecordset& Batch)
				{
					Self Typed = Cast<Self>(Batch);
					Body(Typed);
				});
			}
			// A copy of every record: Order.Copy({{"name", "Again"}}).
			Self Copy(std::initializer_list<std::pair<std::string_view, FValue>> Values = {}) const
			{
				return Cast<Self>(Base::Copy(*this, this->Env().Vals(Values)));
			}
			Self Browse(std::initializer_list<st_id> Ids) const
			{
				return Cast<Self>(FRecordset::Browse(Ids));
			}
			Self Exists() const
			{
				return Cast<Self>(FRecordset::Exists());
			}
			Self NameSearch(std::string_view Name, const FDomain& Conditions = FDomain(), int64_t Limit = 100) const
			{
				return Cast<Self>(Base::NameSearch(*this, Name, Conditions, Limit));
			}
			// The records the function says yes to: Orders.Filtered([](FSaleOrder& Order) { return Order.State == "draft"; }).
			template <class F>
			Self Filtered(F&& Keep) const
			{
				std::vector<st_id> Kept;
				for (auto Row = begin(); Row != end(); ++Row)
				{
					if (Keep(*Row))
					{
						Kept.push_back((*Row).Id());
					}
				}
				return Cast<Self>(FRecordset::Browse(Kept.data(), static_cast<uint32_t>(Kept.size())));
			}
			// In the order of what the function gives: Orders.Sorted([](FSaleOrder& Order) { return Order.AmountTotal.Get(); }).
			template <class F>
				requires std::is_invocable_v<F&, Self&>
			Self Sorted(F&& Key, bool bDescending = false) const
			{
				using FKeyType = std::decay_t<std::invoke_result_t<F&, Self&>>;
				std::vector<std::pair<FKeyType, st_id>> Keyed;
				for (auto Row = begin(); Row != end(); ++Row)
				{
					Keyed.emplace_back(Key(*Row), (*Row).Id());
				}
				std::stable_sort(Keyed.begin(), Keyed.end(), [bDescending](const auto& Left, const auto& Right)
				{ return bDescending ? Right.first < Left.first : Left.first < Right.first; });
				std::vector<st_id> Ordered;
				for (const auto& Entry : Keyed)
				{
					Ordered.push_back(Entry.second);
				}
				return Cast<Self>(FRecordset::Browse(Ordered.data(), static_cast<uint32_t>(Ordered.size())));
			}
			Self Sorted(std::string_view Field, bool bDescending = false) const
			{
				return Cast<Self>(FRecordset::Sorted(Field, bDescending));
			}
			// What the function gives for each record, in order: Orders.Mapped([](FSaleOrder& Order) { return Order.Name.Get(); }).
			template <class F>
				requires std::is_invocable_v<F&, Self&>
			auto Mapped(F&& Value) const
			{
				std::vector<std::decay_t<std::invoke_result_t<F&, Self&>>> Out;
				for (auto Row = begin(); Row != end(); ++Row)
				{
					Out.push_back(Value(*Row));
				}
				return Out;
			}
			FRecordset Mapped(std::string_view Path) const
			{
				return FRecordset::Mapped(Path);
			}
			Self operator|(const FRecordset& Other) const
			{
				return Cast<Self>(FRecordset::operator|(Other));
			}
			Self operator&(const FRecordset& Other) const
			{
				return Cast<Self>(FRecordset::operator&(Other));
			}
			Self operator-(const FRecordset& Other) const
			{
				return Cast<Self>(FRecordset::operator-(Other));
			}
		};
	} // namespace Detail

	// ---- the base of every model class ----------------------------------------------

	// What a model class declares with: its fields, its rules and its methods.
	template <class T>
	class TModelBase : public Detail::FModelCore
	{
		static inline Detail::FClassInfo SharedInfo;

		template <class Accessor>
		STRATA_INLINE Detail::TFieldDecl<Accessor> Decl(const char* Name, FFieldSpec (*Make)())
		{
			return Detail::TFieldDecl<Accessor>(this, Name, Declaring ? new FFieldSpec(Make()) : nullptr);
		}

	public:
		using ThisClass = T;

		STRATA_INLINE TModelBase()
		{
			EnterLevel(&SharedInfo);
			if (!SharedInfo.bReady.load(std::memory_order_acquire) && !bCollecting)
			{
				Detail::PrepareClass<T>(SharedInfo);
			}
		}

		static Detail::FClassInfo& LevelInfo()
		{
			return SharedInfo;
		}
		// The object whose members name this class's fields; never used for records.
		static const T& Prototype()
		{
			if (!SharedInfo.bReady.load(std::memory_order_acquire))
			{
				Detail::PrepareClass<T>(SharedInfo);
			}
			return *static_cast<const T*>(SharedInfo.Proto);
		}

		// ---- declaring fields, as in Odoo: Name = Char("name").Required() ----

		STRATA_INLINE Detail::TFieldDecl<FChar> Char(const char* Name)
		{
			return Decl<FChar>(Name, &::Strata::Char);
		}
		STRATA_INLINE Detail::TFieldDecl<FText> Text(const char* Name)
		{
			return Decl<FText>(Name, &::Strata::Text);
		}
		STRATA_INLINE Detail::TFieldDecl<FInteger> Integer(const char* Name)
		{
			return Decl<FInteger>(Name, &::Strata::Integer);
		}
		STRATA_INLINE Detail::TFieldDecl<FFloat> Float(const char* Name)
		{
			return Decl<FFloat>(Name, &::Strata::Float);
		}
		STRATA_INLINE Detail::TFieldDecl<FBoolean> Boolean(const char* Name)
		{
			return Decl<FBoolean>(Name, &::Strata::Boolean);
		}
		STRATA_INLINE Detail::TFieldDecl<FDate> Date(const char* Name)
		{
			return Decl<FDate>(Name, &::Strata::Date);
		}
		STRATA_INLINE Detail::TFieldDecl<FDatetime> Datetime(const char* Name)
		{
			return Decl<FDatetime>(Name, &::Strata::Datetime);
		}
		STRATA_INLINE Detail::TFieldDecl<FMonetary> Monetary(const char* Name)
		{
			return Decl<FMonetary>(Name, &::Strata::Monetary);
		}
		STRATA_INLINE Detail::TFieldDecl<FHtml> Html(const char* Name)
		{
			return Decl<FHtml>(Name, &::Strata::Html);
		}
		STRATA_INLINE Detail::TFieldDecl<FBinary> Binary(const char* Name)
		{
			return Decl<FBinary>(Name, &::Strata::Binary);
		}
		STRATA_INLINE Detail::TFieldDecl<FJson> Json(const char* Name)
		{
			return Decl<FJson>(Name, &::Strata::Json);
		}
		STRATA_INLINE Detail::TFieldDecl<FSelection> Selection(const char* Name, std::initializer_list<std::pair<std::string_view, std::string_view>> Items)
		{
			return Detail::TFieldDecl<FSelection>(this, Name, Declaring ? new FFieldSpec(::Strata::Selection(Items)) : nullptr);
		}
		// A selection another app defined, to add choices to: Selection("kind").SelectionAdd({...})
		STRATA_INLINE Detail::TFieldDecl<FSelection> Selection(const char* Name)
		{
			return Detail::TFieldDecl<FSelection>(this, Name, Declaring ? new FFieldSpec(ST_F_SELECTION) : nullptr);
		}
		STRATA_INLINE Detail::TFieldDecl<FMany2one> Many2one(const char* Name, std::string_view Comodel)
		{
			return Detail::TFieldDecl<FMany2one>(this, Name, Declaring ? new FFieldSpec(::Strata::Many2one(Comodel)) : nullptr);
		}
		STRATA_INLINE Detail::TFieldDecl<FOne2many> One2many(const char* Name, std::string_view Comodel, std::string_view Inverse = {})
		{
			return Detail::TFieldDecl<FOne2many>(this, Name, Declaring ? new FFieldSpec(::Strata::One2many(Comodel, Inverse)) : nullptr);
		}
		STRATA_INLINE Detail::TFieldDecl<FMany2many> Many2many(const char* Name, std::string_view Comodel)
		{
			return Detail::TFieldDecl<FMany2many>(this, Name, Declaring ? new FFieldSpec(::Strata::Many2many(Comodel)) : nullptr);
		}

		// ---- rules the records must keep ----

		STRATA_INLINE FConstraint Unique(std::string_view Name, std::initializer_list<std::string_view> Fields, std::string_view Message)
		{
			if (Declaring)
			{
				Declaring->Unique(Name, Fields, Message);
			}
			return {};
		}
		template <class D>
		STRATA_INLINE FConstraint Check(std::string_view Name, D&& MustHold, std::string_view Message)
		{
			if (Declaring)
			{
				Declaring->Check(Name, FDomain(std::forward<D>(MustHold)), Message);
			}
			return {};
		}
		STRATA_INLINE Detail::FRuleDecl Rule(std::string_view Key, const FLocText& Sentence, FDomain LetsThrough)
		{
			return Detail::FRuleDecl{Declaring, Key, Sentence, Declaring ? std::move(LetsThrough) : FDomain(), EPerm::All, false, {}};
		}
		STRATA_INLINE Detail::FMethodMember DeclareOnchange(std::string_view Method, std::initializer_list<std::string_view> Fields)
		{
			if (Declaring)
			{
				Declaring->Onchange(Method, Fields);
			}
			return {};
		}
		STRATA_INLINE Detail::FMethodMember DeclareConstrains(std::string_view Method, std::initializer_list<std::string_view> Fields)
		{
			if (Declaring)
			{
				Declaring->Constrains(Method, Fields);
			}
			return {};
		}

		// ---- methods (used through STRATA_METHOD) ----

		template <auto Fn>
		STRATA_INLINE Detail::FMethodMember DeclareMethod(const char* Name)
		{
			using FSig = Detail::TMemberSig<decltype(Fn)>;
			if (bCollecting)
			{
				auto* Made = new typename FSig::FKey(Info->Names.emplace_back(Name).c_str());
				Made->Bind();
				Detail::TMethodSlot<Fn>::Key = Made;
			}
			if (Declaring)
			{
				Declaring->Method(*Detail::TMethodSlot<Fn>::Key, Detail::TMemberCall<Fn>{});
			}
			return {};
		}
		// Calls the method on these records: the newest override runs first.
		template <auto Fn, class... ArgTypes>
		typename Detail::TMemberSig<decltype(Fn)>::FResult CallMethod(ArgTypes&&... Args) const
		{
			using FResult = typename Detail::TMemberSig<decltype(Fn)>::FResult;
			if (!Detail::TMethodSlot<Fn>::Key)
			{
				Detail::TMemberSig<decltype(Fn)>::FClass::Prototype();
			}
			const auto* Key = Detail::TMethodSlot<Fn>::Key;
			if (!Key)                                                           // untested (never so): see below
			{                                                                   // untested: every method STRATA_METHOD declares has its key once the prototype is made
				throw FError("that method is not declared with STRATA_METHOD"); // untested: every method STRATA_METHOD declares has its key once the prototype is made
			}
			if constexpr (std::is_void_v<FResult>)
			{
				(*Key)(*this, std::forward<ArgTypes>(Args)...);
			}
			else
			{
				return FResult((*Key)(*this, std::forward<ArgTypes>(Args)...));
			}
		}

		// ---- what every model can do, whatever its class ----

		bool Write(std::initializer_list<std::pair<std::string_view, FValue>> Values) const
		{
			return Base::Write(*this, Env().Vals(Values));
		}
		bool Unlink() const
		{
			return Base::Unlink(*this);
		}
		int64_t SearchCount(const FDomain& Domain) const
		{
			return Base::SearchCount(*this, Domain);
		}
		std::string DisplayName() const
		{
			return std::string(Base::DisplayName(*this));
		}
	};

	// The base of a model class: struct FSaleOrder : TModel<FSaleOrder>.
	template <class T>
	class TModel : public Detail::TTyped<T, TModelBase<T>>
	{
	};

	// Adds to a model whose class another app publishes in a header. It is
	// _inherit with that class in hand: its fields and methods are members here
	// too, next to the ones this class adds.
	//
	//   struct FSalePartner : TExtend<FSalePartner, FResPartner>
	//   {
	//       FFloat CreditLimit = Float("credit_limit").Default(100.0);
	//
	//       STRATA_METHOD("greeting", Greeting)
	//       std::string Greeting_Implementation(FSuper Super)
	//       {
	//           return Super() + " (" + Email + ")";    // Email is declared by FResPartner
	//       }
	//   };
	template <class D, class B>
	class TExtend : public Detail::TTyped<D, B>
	{
		static inline Detail::FClassInfo SharedInfo;

	public:
		using ThisClass = D;
		using FExtends = B;

		STRATA_INLINE TExtend()
		{
			this->EnterLevel(&SharedInfo);
			if (!SharedInfo.bReady.load(std::memory_order_acquire) && !this->bCollecting)
			{
				Detail::PrepareClass<D>(SharedInfo);
			}
		}
		static Detail::FClassInfo& LevelInfo()
		{
			return SharedInfo;
		}
		static const D& Prototype()
		{
			if (!SharedInfo.bReady.load(std::memory_order_acquire))
			{
				Detail::PrepareClass<D>(SharedInfo);
			}
			return *static_cast<const D*>(SharedInfo.Proto);
		}
	};

	// Records of any kind, as an object of the model class M:
	//   FResPartner Partners = Cast<FResPartner>(Env["res.partner"]);
	template <class M>
	M Cast(const FRecordset& Records)
	{
		static_assert(std::is_trivially_destructible_v<M>, "a model class holds field members and methods only");
		Detail::GBirth = Detail::FBirth{};
		Detail::GBirth.Env = Records.RawEnv();
		Detail::GBirth.Rs = Records.Raw();
		Detail::GBirth.bSet = true;
		return M();
	}

	namespace Detail
	{
		// The model a class is about: its own _name, or the one it adds to.
		template <class M>
		const char* ModelNameOf()
		{
			if constexpr (requires { typename M::FExtends; })
			{
				return ModelNameOf<typename M::FExtends>();
			}
			else if constexpr (requires { M::_name; })
			{
				return M::_name;
			}
			else
			{
				return M::_inherit;
			}
		}

		// Sends the options a model class states (_description, _order, ...) to the host.
		template <class M>
		void DeclareOptions(FModelBuilder& Builder)
		{
			if constexpr (requires { M::_description; })
			{
				Builder.Description(M::_description);
			}
			if constexpr (requires { M::_order; })
			{
				Builder.Order(M::_order);
			}
			if constexpr (requires { M::_rec_name; })
			{
				Builder.RecName(M::_rec_name);
			}
			if constexpr (requires { M::_table; })
			{
				Builder.Table(M::_table); // untested: a table's name shows in the database alone, where an importer from Odoo will look for it
			}
			if constexpr (requires { M::_abstract; })
			{
				Builder.Abstract(M::_abstract);
			}
			if constexpr (requires { M::_transient; })
			{
				Builder.Transient(M::_transient);
			}
			if constexpr (requires { M::_by_code; })
			{
				Builder.ByCode(M::_by_code);
			}
			if constexpr (requires { M::_about_field; })
			{
				Builder.AboutField(M::_about_field);
			}
			if constexpr (requires { M::_log_access; })
			{
				Builder.LogAccess(M::_log_access);
			}
			if constexpr (requires { M::_inherits; })
			{ // {parent model, link field}: part of each record is kept on a parent record
				Builder.Delegate(M::_inherits.first, M::_inherits.second);
			}
		}

		// Sends a model class's name, options, fields and methods to the host.
		template <class M>
		void DeclareModel(FApp& App)
		{
			const char* Name = nullptr;
			const char* Inherit = nullptr;
			bool bExtends = false;
			if constexpr (requires { typename M::FExtends; })
			{
				Inherit = ModelNameOf<M>();
				bExtends = true;
			}
			else
			{
				if constexpr (requires { M::_name; })
				{
					Name = M::_name;
				}
				if constexpr (requires { M::_inherit; })
				{
					Inherit = M::_inherit;
				}
				if (!Name && !Inherit)
				{
					throw FError("a model class says which model it is with _name, or which one it adds to with _inherit");
				}
				bExtends = !Name;
			}
			std::vector<std::string_view> Parents;
			if (Name && Inherit)
			{ // several parents are written in one text: _inherit = "mail.thread, portal.mixin"
				std::string_view Rest = Inherit;
				while (!Rest.empty())
				{
					const size_t Comma = Rest.find(',');
					std::string_view One = Rest.substr(0, Comma);
					Rest = Comma == std::string_view::npos ? std::string_view() : Rest.substr(Comma + 1);
					while (!One.empty() && One.front() == ' ')
					{
						One.remove_prefix(1);
					}
					while (!One.empty() && One.back() == ' ')
					{
						One.remove_suffix(1);
					}
					if (One == Name)
					{ // its own name among them: it adds to that model (_inherit = "res.partner, mail.thread")
						bExtends = true;
					}
					else
					{
						Parents.push_back(One);
					}
				}
			}
			FModelBuilder Builder = bExtends ? App.Extend(Name ? Name : Inherit) : App.Model(Name);
			for (const std::string_view Parent : Parents)
			{
				Builder.Inherit(Parent);
			}
			// A class made with TExtend sees the options of the class it extends: those are not its own.
			if constexpr (!requires { typename M::FExtends; })
			{
				DeclareOptions<M>(Builder);
			}
			M::Prototype();
			GBirth = FBirth{};
			GBirth.Builder = &Builder;
			GBirth.DeclareFor = &M::LevelInfo();
			GBirth.bSet = true;
			M Declared; // its members declare themselves
			(void)Declared;
		}
	} // namespace Detail

	template <class... M>
	FApp& FApp::Register()
	{
		(Detail::DeclareModel<M>(*this), ...);
		return *this;
	}

} // namespace Strata

// Put above a method of a model class, with the name Odoo knows it by:
//
//   STRATA_METHOD("action_confirm", Confirm)
//   bool Confirm_Implementation()
//   {
//       ...
//   }
//
// Order.Confirm() then runs the newest override first, as a method call does
// in Odoo; the body you write is Confirm_Implementation, the way Unreal splits
// native events. To override a method and still run what it replaced, take an
// FSuper as the first parameter and call it: Super(...).
#define STRATA_METHOD(OdooName, Func)                                                                                         \
	::Strata::Detail::FMethodMember Func##Member = this->template DeclareMethod<&ThisClass::Func##_Implementation>(OdooName); \
	template <class... ArgTypes>                                                                                              \
	auto Func(ArgTypes&&... Args) const                                                                                       \
	{                                                                                                                         \
		return this->template CallMethod<&ThisClass::Func##_Implementation>(std::forward<ArgTypes>(Args)...);                 \
	}

// A method that checks records, as @api.constrains does in Odoo. It is run
// when a record is created and when one of the named fields is written, and
// throws to refuse the change:
//
//   STRATA_CONSTRAINS("_check_dates", CheckDates, "date_start", "date_end")
//   void CheckDates_Implementation()
//   {
//       for (FTask& Task : *this)
//       {
//           if (Task.DateEnd.Get() < Task.DateStart.Get()) { throw FError("A task cannot end before it starts"); }
//       }
//   }
#define STRATA_CONSTRAINS(OdooName, Func, ...)                                                      \
	::Strata::Detail::FMethodMember Func##Watch = this->DeclareConstrains(OdooName, {__VA_ARGS__}); \
	STRATA_METHOD(OdooName, Func)

// A method run on the record a form is showing, when the user changes one of
// the named fields: @api.onchange in Odoo. It sets other fields of the record;
// nothing is saved until the user saves.
//
//   STRATA_ONCHANGE("_onchange_partner", OnchangePartner, "partner_id")
//   void OnchangePartner_Implementation()
//   {
//       for (FSaleOrder& Order : *this) { Order.Note = Order.PartnerId->Comment; }
//   }
#define STRATA_ONCHANGE(OdooName, Func, ...)                                                      \
	::Strata::Detail::FMethodMember Func##Watch = this->DeclareOnchange(OdooName, {__VA_ARGS__}); \
	STRATA_METHOD(OdooName, Func)
