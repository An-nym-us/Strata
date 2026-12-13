// Strata/SdkBoundary.h
//
// How each C++ type crosses the binary boundary, and typed method keys (part of Strata/Sdk.h).
#pragma once

#include "SdkEnv.h"

namespace Strata
{

	// ---- how each C++ type crosses the boundary --------------------------------
	// Using a type with no TAbi<> specialisation in a method signature is a compile
	// error, which is what keeps unsafe types (std::string, std::vector, ...) out.

	template <class T>
	struct TAbi;

	template <>
	struct TAbi<void>
	{
		using Raw = void;
		static constexpr uint64_t Code = ST_SIG_NOTHING;
	};
	template <>
	struct TAbi<bool>
	{
		using Raw = uint8_t;
		static constexpr uint64_t Code = ST_SIG_BOOL;
		static Raw ToRaw(const bool& bValue)
		{
			return bValue ? 1 : 0;
		}
		static bool FromRaw(st_env*, Raw RawValue)
		{
			return RawValue != 0;
		}
		static st_value ToValue(st_env*, Raw RawValue)
		{
			return FValue(RawValue != 0).Raw;
		}
		static Raw FromValue(st_env*, const st_value& Value)
		{
			return FValue(Value).AsBool() ? 1 : 0;
		}
	};
	template <>
	struct TAbi<int64_t>
	{
		using Raw = int64_t;
		static constexpr uint64_t Code = ST_SIG_INT;
		static Raw ToRaw(const int64_t& Value)
		{
			return Value;
		}
		static int64_t FromRaw(st_env*, Raw RawValue)
		{
			return RawValue;
		}
		static st_value ToValue(st_env*, Raw RawValue)
		{
			return FValue(RawValue).Raw;
		}
		static Raw FromValue(st_env*, const st_value& Value)
		{
			return FValue(Value).AsInt();
		}
	};
	template <>
	struct TAbi<double>
	{
		using Raw = double;
		static constexpr uint64_t Code = ST_SIG_FLOAT;
		static Raw ToRaw(const double& Value)
		{
			return Value;
		}
		static double FromRaw(st_env*, Raw RawValue)
		{
			return RawValue;
		}
		static st_value ToValue(st_env*, Raw RawValue)
		{
			return FValue(RawValue).Raw;
		}
		static Raw FromValue(st_env*, const st_value& Value)
		{
			return FValue(Value).AsFloat();
		}
	};
	template <>
	struct TAbi<std::string_view>
	{
		using Raw = st_str;
		static constexpr uint64_t Code = ST_SIG_TEXT;
		static Raw ToRaw(const std::string_view& Text)
		{
			return st_str{Text.data(), Text.size()};
		}
		static std::string_view FromRaw(st_env*, Raw RawValue)
		{
			return std::string_view(RawValue.ptr, static_cast<size_t>(RawValue.len));
		}
		static st_value ToValue(st_env*, Raw RawValue)
		{
			return FValue(std::string_view(RawValue.ptr, static_cast<size_t>(RawValue.len))).Raw;
		}
		static Raw FromValue(st_env*, const st_value& Value)
		{
			std::string_view Text = FValue(Value).AsStr();
			return st_str{Text.data(), Text.size()};
		}
	};
	template <>
	struct TAbi<FValue>
	{
		using Raw = st_value;
		static constexpr uint64_t Code = ST_SIG_VALUE;
		static Raw ToRaw(const FValue& Value)
		{
			return Value.Raw;
		}
		static FValue FromRaw(st_env*, Raw RawValue)
		{
			return FValue(RawValue);
		}
		static st_value ToValue(st_env*, Raw RawValue)
		{
			return RawValue;
		}
		static Raw FromValue(st_env*, const st_value& Value)
		{
			return Value;
		}
	};
	template <>
	struct TAbi<FVals>
	{
		using Raw = st_vals*;
		static constexpr uint64_t Code = ST_SIG_VALS;
		static Raw ToRaw(const FVals& Vals)
		{
			return Vals.Raw();
		}
		static FVals FromRaw(st_env*, Raw RawValue)
		{
			return FVals(RawValue);
		}
		static st_value ToValue(st_env*, Raw RawValue)
		{
			st_value Value{};
			Value.type = ST_PTR;
			Value.u.p = RawValue;
			return Value;
		}
		static Raw FromValue(st_env*, const st_value& Value)
		{
			return Value.type == ST_PTR ? static_cast<st_vals*>(const_cast<void*>(Value.u.p)) : nullptr;
		}
	};
	template <>
	struct TAbi<FRecordset>
	{
		using Raw = st_rs;
		static constexpr uint64_t Code = ST_SIG_RECORDS;
		static Raw ToRaw(const FRecordset& Record)
		{
			return Record.Raw();
		}
		static FRecordset FromRaw(st_env* Env, Raw RawValue)
		{
			return FRecordset(Env, RawValue);
		}
		static st_value ToValue(st_env* Env, Raw RawValue)
		{
			st_id* Ids = static_cast<st_id*>(GApi->alloc(Env, sizeof(st_id) * (RawValue.n ? RawValue.n : 1)));
			for (uint32_t Index = 0; Index < RawValue.n; ++Index)
			{
				Ids[Index] = RawValue.cache->ids[RawValue.rows[Index]];
			}
			st_value Value{};
			Value.type = ST_IDS;
			Value.len = RawValue.n;
			Value.u.ids = Ids;
			return Value;
		}
		static Raw FromValue(st_env* Env, const st_value&)
		{
			Detail::SetError(Env, "recordset arguments are not supported in name-based calls");
			return st_rs{};
		}
	};
	template <>
	struct TAbi<FDomain>
	{
		using Raw = st_domain;
		static constexpr uint64_t Code = ST_SIG_DOMAIN;
		static Raw ToRaw(const FDomain& Domain)
		{
			return Domain.Raw();
		}
		static FDomain FromRaw(st_env*, Raw RawValue)
		{
			return FDomain::FromRaw(RawValue);
		}
		static st_value ToValue(st_env*, Raw)
		{
			return st_value{};
		}
		static Raw FromValue(st_env*, const st_value& Value)
		{
			return Value.type == ST_PTR && Value.u.p ? *static_cast<const st_domain*>(Value.u.p) : st_domain{};
		}
	};

	namespace Detail
	{
		// The signature the host is told: 4 bits per type, the return type first (see st_sig).
		template <class R, class... A>
		constexpr uint64_t Signature()
		{
			static_assert(sizeof...(A) <= 15, "a method takes at most 15 arguments");
			const uint64_t Codes[] = {TAbi<R>::Code, TAbi<A>::Code...};
			uint64_t Sig = 0;
			int Shift = 0;
			for (uint64_t Code : Codes)
			{
				Sig |= Code << Shift;
				Shift += 4;
			}
			return Sig;
		}
		template <class R, class... A>
		using TRawFn = typename TAbi<R>::Raw(STRATA_CALL*)(st_call*, typename TAbi<A>::Raw...);
	} // namespace Detail

	template <class T>
	T FEnv::Setting(const TField<T>& Key) const
	{
		return TAbi<T>::FromRaw(Ptr, TAbi<T>::FromValue(Ptr, Setting(Key.Text).Raw));
	}

	// ---- typed method keys -----------------------------------------------------
	// TMethod<bool(FVals)> Write{"write"};   then   Write(Records, Vals)

	template <class R, class... A>
	struct TMethod<R(A...)> : Detail::FKey
	{
		const char* Text;
		st_name Name = 0;
		uint32_t Id = 0;
		explicit TMethod(const char* Str)
			: Text(Str)
		{
		}

		void Bind() override
		{
			Name = Detail::MakePermanentName(Text);
			Id = GApi->method_id(Name, Detail::Signature<R, A...>());
			if (!Id)
			{
				throw FError(std::string("method '") + Text + "' is already declared with a different signature");
			}
		}

		R operator()(const FRecordset& Rs, std::type_identity_t<A>... Args) const
		{
			st_rs Self = Rs.Raw();
			st_env* Env = Rs.RawEnv();
			if (!Self.cache)
			{
				throw FError(std::string("method '") + Text + "' called on a null recordset");
			}
			const st_model* Model = Self.cache->model;
			if (Id >= Model->nchains || Model->chains[Id].len == 0)
			{
				throw FError("model '" + Detail::NameStr(Model->name) + "' has no method '" + Text + "'");
			}
			const st_chain* Ch = &Model->chains[Id];
			st_call Call{Env, Self, Ch, 0, Id};
			auto Fn = reinterpret_cast<Detail::TRawFn<R, A...>>(Ch->fns[0]);
			if constexpr (std::is_void_v<R>)
			{
				Fn(&Call, TAbi<A>::ToRaw(Args)...);
				if (Detail::Failed(Env))
				{
					Detail::Raise(Env);
				}
			}
			else
			{
				auto Result = Fn(&Call, TAbi<A>::ToRaw(Args)...);
				if (Detail::Failed(Env))
				{
					Detail::Raise(Env);
				}
				return TAbi<R>::FromRaw(Env, Result);
			}
		}
	};

	// What an implementation receives: the records it runs on, plus Super().
	template <class R, class... A>
	struct TCall<R(A...)> : FRecordset
	{
		st_call* Frame;
		explicit TCall(st_call* Call)
			: FRecordset(Call->env, Call->self), Frame(Call)
		{
		}

		// Runs the next implementation in the chain: the app installed before this one.
		R Super(std::type_identity_t<A>... Args) const
		{
			if (Frame->pos + 1 >= Frame->chain->len)
			{
				if constexpr (std::is_void_v<R>)
				{
					return;
				}
				else
				{
					return R{};
				}
			}
			// The frame is reused: step to the next implementation, call it, step
			// back. Implementations never throw across the boundary, so the step
			// back always runs.
			auto Fn = reinterpret_cast<Detail::TRawFn<R, A...>>(Frame->chain->fns[Frame->pos + 1]);
			if constexpr (std::is_void_v<R>)
			{
				Frame->pos++;
				Fn(Frame, TAbi<A>::ToRaw(Args)...);
				Frame->pos--;
				if (Detail::Failed(Frame->env))
				{
					Detail::Raise(Frame->env);
				}
			}
			else
			{
				Frame->pos++;
				auto Result = Fn(Frame, TAbi<A>::ToRaw(Args)...);
				Frame->pos--;
				if (Detail::Failed(Frame->env))
				{
					Detail::Raise(Frame->env);
				}
				return TAbi<R>::FromRaw(Frame->env, Result);
			}
		}
	};

	namespace Detail
	{

		// Wraps a stateless callable as a plain C function. Exceptions stop here.
		template <class F, class R, class... A>
		struct TTramp
		{
			static typename TAbi<R>::Raw STRATA_CALL Fn(st_call* Call, typename TAbi<A>::Raw... Args) noexcept
			{
				try
				{
					TCall<R(A...)> Self(Call);
					if constexpr (std::is_void_v<R>)
					{
						F{}(Self, TAbi<A>::FromRaw(Call->env, Args)...);
						return;
					}
					else
					{
						return TAbi<R>::ToRaw(F{}(Self, TAbi<A>::FromRaw(Call->env, Args)...));
					}
				}
				catch (const std::exception& Exception)
				{
					Fail(Call->env, &Exception);
				}
				catch (...)
				{
					Fail(Call->env, nullptr);
				}
				if constexpr (!std::is_void_v<R>)
				{
					return typename TAbi<R>::Raw{};
				}
			}
		};

		// Unpacks dynamic arguments and calls any implementation with this signature.
		template <class R, class... A>
		struct TThunk
		{
			template <size_t... I>
			static int Run(void* Function, st_call* Call, const st_value* Args, st_value* Ret, std::index_sequence<I...>)
			{
				(void)Args;
				auto Fn = reinterpret_cast<TRawFn<R, A...>>(Function);
				if constexpr (std::is_void_v<R>)
				{
					Fn(Call, TAbi<A>::FromValue(Call->env, Args[I])...);
					*Ret = st_value{};
				}
				else
				{
					auto Result = Fn(Call, TAbi<A>::FromValue(Call->env, Args[I])...);
					*Ret = TAbi<R>::ToValue(Call->env, Result);
				}
				return Failed(Call->env) ? 0 : 1;
			}
			static int STRATA_CALL Fn(void* Function, st_call* Call, const st_value* Args, uint32_t Count, st_value* Ret) noexcept
			{
				if (Count != sizeof...(A))
				{
					SetError(Call->env, "wrong number of arguments");
					return 0;
				}
				return Run(Function, Call, Args, Ret, std::index_sequence_for<A...>{});
			}
		};

		template <class S>
		struct TServiceTramp
		{
			static void* STRATA_CALL Make() noexcept
			{
				try
				{
					return new S();
				}
				catch (...)
				{
					return nullptr;
				}
			}
			static void STRATA_CALL Free(void* Ptr) noexcept
			{
				delete static_cast<S*>(Ptr);
			}
		};

		template <class F>
		struct THookTramp
		{
			static void STRATA_CALL Fn(st_env* Env) noexcept
			{
				try
				{
					F{}(FEnv(Env));
				}
				catch (const std::exception& Ex)
				{
					Fail(Env, &Ex);
				}
				catch (...)
				{
					Fail(Env, nullptr);
				}
			}
		};

		template <class F>
		struct TEventTramp
		{
			static void STRATA_CALL Fn(st_env* Env, void*, const st_value* Args, uint32_t Count) noexcept
			{
				try
				{
					F{}(FEnv(Env), reinterpret_cast<const FValue*>(Args), Count);
				}
				catch (const std::exception& Ex)
				{
					Fail(Env, &Ex);
				}
				catch (...)
				{
					Fail(Env, nullptr);
				}
			}
		};

	} // namespace Detail

} // namespace Strata
