// Strata/SdkText.h
//
// Texts people read, errors, and names: the first part of the app author's layer (Strata/Sdk.h).
#pragma once

#include <algorithm>
#include <chrono>
#include <cmath>
#include <unordered_set>

#include "Strata/Abi.h"

#include <cstdio>
#include <cstring>
#include <deque>
#include <initializer_list>
#include <new>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace Strata
{

	inline const st_host_api* GApi = nullptr;

	namespace Detail
	{
		// Memory the host keeps for as long as the environment is open. None left: std::bad_alloc, thrown here in the app.
		inline void* TakeMemory(st_env* Env, size_t Bytes)
		{
			void* const Taken = GApi->alloc(Env, Bytes);
			if (!Taken)
			{
				throw std::bad_alloc();
			}
			return Taken;
		}
	} // namespace Detail

	// ---- texts people read, the way Unreal does them ---------------------------
	//
	//   #define LOCTEXT_NAMESPACE "Sale"
	//   ...
	//   throw FError(LOCTEXT("OverLimit", "The order is over the customer's credit limit"));
	//   FLocText::Format(LOCTEXT("LineCount", "Order {0} has {1} lines"), Name, Count)
	//
	// The text written in the code is the source, and what shows when there is
	// nothing better. A language is one table: the file i18n/fr.po in the app's
	// folder gives its text for each namespace and key. When the source has changed
	// since it was translated, the source shows until the table catches up.
	// The language is the context value "lang" of the work being done.
	class FLocText
	{
		const char* Namespace = "";
		const char* Key = "";
		const char* Source = "";

		template <class T>
		static std::string Piece(const T& Value)
		{
			if constexpr (std::is_same_v<T, FLocText>)
			{
				return Value.ToString();
			}
			else if constexpr (std::is_convertible_v<const T&, std::string_view>)
			{
				return std::string(std::string_view(Value));
			}
			else if constexpr (std::is_floating_point_v<T>)
			{
				char Buffer[40];
				std::snprintf(Buffer, sizeof(Buffer), "%.15g", static_cast<double>(Value));
				return Buffer;
			}
			else
			{
				return std::to_string(Value);
			}
		}

	public:
		constexpr FLocText() = default;
		constexpr FLocText(const char* InNamespace, const char* InKey, const char* InSource)
			: Namespace(InNamespace), Key(InKey), Source(InSource)
		{
		}
		// The text in the language of the work being done.
		std::string ToString() const
		{
			const st_str Text = GApi->translate(nullptr, Namespace, std::strlen(Namespace), Key, std::strlen(Key), Source, std::strlen(Source));
			return std::string(Text.ptr, static_cast<size_t>(Text.len));
		}
		constexpr const char* GetNamespace() const
		{
			return Namespace;
		}
		constexpr const char* GetKey() const
		{
			return Key;
		}
		constexpr const char* GetSource() const
		{
			return Source;
		}
		// Puts values where the text has {0}, {1}, ...: texts, numbers or other FTexts.
		template <class... ArgumentTypes>
		static std::string Format(const FLocText& Pattern, const ArgumentTypes&... Args)
		{
			const std::string Pieces[] = {std::string(), Piece(Args)...};
			const std::string Text = Pattern.ToString();
			std::string Out;
			for (size_t At = 0; At < Text.size(); ++At)
			{
				const size_t Close = Text[At] == '{' ? Text.find('}', At) : std::string::npos;
				if (Close != std::string::npos && Close > At + 1 && Close - At <= 3)
				{
					size_t Index = 0;
					bool bNumber = true;
					for (size_t Digit = At + 1; Digit < Close; ++Digit)
					{
						bNumber = bNumber && Text[Digit] >= '0' && Text[Digit] <= '9';
						Index = Index * 10 + static_cast<size_t>(Text[Digit] - '0');
					}
					if (bNumber && Index < sizeof...(Args))
					{
						Out += Pieces[Index + 1];
						At = Close;
						continue;
					}
				}
				Out += Text[At];
			}
			return Out;
		}
	};

	struct FError : std::runtime_error
	{
		using std::runtime_error::runtime_error;
		// An error people read: thrown in the language of the work being done.
		explicit FError(const FLocText& Text)
			: std::runtime_error(Text.ToString())
		{
		}
	};
	// Odoo's UserError: what was asked for cannot be done, said to the person who asked. Every other
	// refusal is one too, so code that catches this catches them all.
	using FUserError = FError;
	// Odoo's ValidationError: the values break a rule of the model (a required field left empty, a
	// constraint, what a check method finds wrong).
	struct FValidationError : FError
	{
		using FError::FError;
	};
	// Odoo's MissingError: the record is no longer there.
	struct FMissingError : FError
	{
		using FError::FError;
	};
	// Odoo's AccessError: the user may not do this (CheckAccess, the rights of their roles). It keeps
	// its kind across the host and back, through any number of methods.
	struct FAccessError : FError
	{
		using FError::FError;
	};

	// An exception that was not a refusal (std::out_of_range, a JSON library's own error, anything
	// not an FError: a bug) on its way through the host's plain-C interface, which carries errors as
	// text. It is an FError, so code that handles errors goes on as before; a test or a fuzz target
	// catches it first to tell a bug from a refusal.
	struct FFault : FError
	{
		using FError::FError;
	};

	class FRecordset;
	class FVals;
	class FDomain;
	class FEnv;
	template <class MethodSignature>
	struct TMethod;
	template <class MethodSignature>
	struct TCall;

	namespace Detail
	{

		// Every Field/Method/Name key in a binary links itself here and is bound to
		// host ids once, when the binary's app is defined.
		struct FKey
		{
			FKey* Next;
			virtual void Bind() = 0;
			FKey();

		protected:
			virtual ~FKey();
		};
		inline FKey*& KeyHead()
		{
			static FKey* Head = nullptr;
			return Head;
		}
		inline FKey::FKey()
			: Next(KeyHead())
		{
			KeyHead() = this;
		}
		// A key that goes away (one declared inside a function, say) leaves the list.
		inline FKey::~FKey()
		{
			for (FKey** Link = &KeyHead(); *Link; Link = &(*Link)->Next)
			{
				if (*Link == this)
				{
					*Link = Next;
					break;
				}
			}
		}
		inline void BindKeys()
		{
			for (FKey* Key = KeyHead(); Key; Key = Key->Next)
			{
				Key->Bind();
			}
		}

		inline st_name MakePermanentName(std::string_view Text)
		{
			return GApi->make_permanent_name(Text.data(), Text.size());
		}
		inline std::string NameStr(st_name Name)
		{
			st_str Text = GApi->name_str(Name);
			return std::string(Text.ptr, static_cast<size_t>(Text.len));
		}
		inline void SetError(st_env* Env, std::string_view Message, uint32_t Kind = ST_ERROR_REFUSAL)
		{
			GApi->set_error(Env, Kind, Message.data(), Message.size());
		}
		// Whether the work in this environment has an error waiting. It is kept on the plain
		// environment, which a sudo twin points to, so either one can be asked.
		inline bool Failed(const st_env* Env)
		{
			return Env->main->error != 0;
		}
		// A bug rather than a refusal: anything but an FError, or an FFault passed on (null: not even an std::exception).
		inline bool IsFault(const std::exception* Problem)
		{
			return !Problem || !dynamic_cast<const FError*>(Problem) || dynamic_cast<const FFault*>(Problem);
		}
		// The st_error_kind of a caught exception (null: not even an std::exception).
		inline uint32_t KindOf(const std::exception* Problem)
		{
			if (IsFault(Problem))
			{
				return ST_ERROR_FAULT;
			}
			if (dynamic_cast<const FAccessError*>(Problem))
			{
				return ST_ERROR_ACCESS;
			}
			if (dynamic_cast<const FValidationError*>(Problem))
			{
				return ST_ERROR_INVALID;
			}
			return dynamic_cast<const FMissingError*>(Problem) ? ST_ERROR_MISSING : ST_ERROR_REFUSAL;
		}
		// Throws an error of this kind: what a pending error is thrown again as.
		[[noreturn]] inline void Throw(uint32_t Kind, const std::string& Message)
		{
			if (Kind == ST_ERROR_FAULT)
			{
				throw FFault(Message);
			}
			if (Kind == ST_ERROR_ACCESS)
			{
				throw FAccessError(Message);
			}
			if (Kind == ST_ERROR_INVALID)
			{
				throw FValidationError(Message);
			}
			if (Kind == ST_ERROR_MISSING)
			{
				throw FMissingError(Message);
			}
			throw FError(Message);
		}
		// Turns a caught exception into the environment's pending error, with its kind.
		inline void Fail(st_env* Env, const std::exception* Problem)
		{
			SetError(Env, Problem ? Problem->what() : "unknown error", KindOf(Problem));
		}
		// Throws the pending error again, as the kind it was left as, and clears it.
		[[noreturn]] inline void Raise(st_env* Env)
		{
			st_str Message = GApi->get_error(Env);
			std::string MessageText(Message.ptr, static_cast<size_t>(Message.len));
			const uint32_t Kind = Env->main->error;
			GApi->clear_error(Env);
			Throw(Kind, MessageText);
		}

	} // namespace Detail

	// A name bound once, for model and event names used on hot paths.
	struct FName : Detail::FKey
	{
		const char* Text;
		st_name Id = 0;
		explicit FName(const char* Str)
			: Text(Str)
		{
		}
		void Bind() override
		{
			Id = Detail::MakePermanentName(Text);
		}
	};

} // namespace Strata

// Texts people read; see FLocText. LOCTEXT takes its namespace from LOCTEXT_NAMESPACE.
#define NSLOCTEXT(Namespace, Key, Source) ::Strata::FLocText(Namespace, Key, Source)
#define LOCTEXT(Key, Source) ::Strata::FLocText(LOCTEXT_NAMESPACE, Key, Source)
