// What apps declare, as the host keeps it: names, methods, models, fields, rules; and FVal, a value of its own.
#pragma once

#include "Strata/Base.h"
#include "Strata/Host.h"
#include "Strata/Sdk.h"

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace Strata::Core
{

	// ---- owned dynamic value ----------------------------------------------------

	struct FVal
	{
		uint32_t Type = ST_NULL;
		int64_t IntValue = 0;
		double FloatValue = 0;
		std::string StringValue;

		static FVal From(const st_value& Value);
		static FVal OfInt(int64_t Value)
		{
			FVal Result;
			Result.Type = ST_INT;
			Result.IntValue = Value;
			return Result;
		}
		static FVal OfStr(std::string Text)
		{
			FVal Result;
			Result.Type = ST_STR;
			Result.StringValue = std::move(Text);
			return Result;
		}
		st_value View() const;
		bool IsNull() const
		{
			return Type == ST_NULL;
		}
		// Text or bytes: the value is in StringValue.
		bool IsText() const
		{
			return Type == ST_STR || Type == ST_BYTES;
		}
		double Num() const
		{
			return Type == ST_FLOAT ? FloatValue : static_cast<double>(IntValue);
		}
		std::string Text() const;
	};
	int Compare(const FVal& Left, const FVal& Right);
	// Checks that `In` is JSON and gives it back in one fixed spelling; false if it is not JSON,
	// or nested deeper than JSON from a request may be (DeepestJson).
	bool NormalizeJson(const std::string& In, std::string& Out);
	// Whether JSON text opens more than `Most` brackets inside each other, found in one pass
	// without reading it. What reads JSON calls itself once per level, so a text of a million
	// brackets would run the program out of stack: this is checked before anything reads it.
	bool NestedDeeperThan(std::string_view Json, int Most);
	inline constexpr int DeepestJson = 64;

	// ---- names and methods (process-wide) ----------------------------------------

	st_name MakePermanentName(std::string_view Text);
	st_name FindPermanentName(std::string_view Text); // 0 if nothing has used this name yet; never adds it

	// A name once interned is kept for as long as the process runs, so only code may make one: the texts
	// in it are counted, those a request can think up are not. A text from outside gets its name from
	// MakeRequestName: the kept one if there is one, else one that is lent, which means nothing once the
	// FRequestNamesScope it was made in is over. Lent names belong to the thread that answers the request.
	st_name MakeRequestName(std::string_view Text);
	inline constexpr st_name RequestNameBit = 0x80000000u;
	class FRequestNamesScope
	{
	public:
		FRequestNamesScope();
		~FRequestNamesScope();
		FRequestNamesScope(const FRequestNamesScope&) = delete;
		FRequestNamesScope& operator=(const FRequestNamesScope&) = delete;

	private:
		size_t Before; // how many were lent when it began: one request may answer inside another
	};
	// Whether two names are one text: code may have made a name kept after it was lent to a request.
	bool IsSameName(st_name Left, st_name Right);
	std::string NameToText(st_name Name);
	st_str NameToTextView(st_name Name);

	// A text with its letters A to Z made small, whatever the computer's language; other letters stay.
	std::string Lower(std::string_view Text);
	uint32_t MethodId(st_name Name, uint64_t MethodSignature);
	uint32_t MethodFind(st_name Name);
	// Takes back every method declared after the first `Count`: those of a library that was refused.
	void ForgetMethodsAfter(uint32_t Count);
	uint32_t MethodCount();
	uint64_t MethodSig(uint32_t Id);
	st_name MethodName(uint32_t Id);

	// ---- definitions (what apps declare; shared by every database) ----------------

	struct FAppDef;

	struct FFieldDef
	{
		st_name Name = 0;
		uint32_t Type = ST_F_KEEP;
		std::vector<std::pair<st_name, FVal>> Attributes;
	};

	struct FMethodImpl
	{
		uint32_t Method;
		void* FunctionPointer;
		st_thunk Thunk;
	};

	// Search operators as Odoo writes them, each name once; the spellings after the first of an operator are also read.
	inline constexpr std::pair<const char*, st_op> OpNames[] = {{"=", ST_EQ}, {"!=", ST_NE}, {"<", ST_LT}, {"<=", ST_LE}, {">", ST_GT}, {">=", ST_GE}, {"like", ST_LIKE}, {"ilike", ST_ILIKE}, {"in", ST_IN}, {"not in", ST_NOT_IN}, {"not like", ST_NOT_LIKE}, {"not ilike", ST_NOT_ILIKE}, {"=like", ST_EQ_LIKE}, {"=ilike", ST_EQ_ILIKE}, {"child_of", ST_CHILD_OF}, {"parent_of", ST_PARENT_OF}, {"<>", ST_NE}, {"==", ST_EQ}};

	// A rule as an app declares it.
	struct FConstraintDef
	{
		uint32_t Kind = 0;
		st_name Name = 0; // the rule's name, or the method's
		std::vector<st_name> Fields;
		struct FCondition
		{
			st_name Field;
			uint32_t OperatorCode;
			FVal Value;
			std::vector<st_id> Ids;
		};
		std::vector<FCondition> Check;
		std::string Message;
	};
	// Search conditions as an app gave them, kept by the host (their texts and id lists are copied).
	std::vector<FConstraintDef::FCondition> KeepConditions(const st_domain* Domain);
	// The same conditions as search terms again; they point into `Conditions`, which must outlive them.
	std::vector<st_term> TermsOf(const std::vector<FConstraintDef::FCondition>& Conditions);

	// A record rule as an app declares it (def_rule): the ir.rule "<app>.<Key>".
	struct FRecordRuleDef
	{
		st_name Key = 0;
		std::string TextKey;  // "Namespace,Key": what its sentence is translated under
		std::string Sentence; // what administrators read; the ir.rule's name
		std::vector<FConstraintDef::FCondition> Domain;
		uint32_t Perms = ST_PERM_ALL;
		uint32_t Flags = 0; // st_rule_flags
	};
	// Conditions written as Odoo writes a domain, for ir.rule's domain_force: shown and compared, never
	// read back. A stand-in for the user is written as Odoo's rule context has it (user.id, company_ids).
	std::string DomainText(const std::vector<FConstraintDef::FCondition>& Conditions);
	// A record rule an app's code switches on for a role (def_rule_on).
	struct FRuleSwitchDef
	{
		std::string Rule;  // as given: a key of the declaring app's, or "<app>.<key>"
		std::string Role;  // the role's external id
		uint32_t Mode = 0; // st_rule_mode
	};

	struct FModelDef
	{
		FAppDef* App = nullptr;
		st_name Name = 0;
		bool bExtends = false;
		std::vector<st_name> Inherit;
		std::vector<std::pair<st_name, st_name>> Delegates; // parent model -> link field
		std::vector<std::pair<st_name, FVal>> Attributes;
		std::deque<FFieldDef> Fields;
		std::vector<FMethodImpl> Methods;
		std::vector<FConstraintDef> Constraints;
		std::vector<FRecordRuleDef> RecordRules;
		std::vector<FRuleSwitchDef> RuleSwitches;

		const FVal* Attr(st_name Key) const;
		FFieldDef& Field(st_name Name);
	};

	struct FServiceDef
	{
		st_name Name;
		uint32_t Scope;
		st_service_new Make;
		st_service_free Free;
	};
	struct FHookDef
	{
		uint32_t Kind;
		st_hook_fn FunctionPointer;
	};
	struct FSubDef
	{
		st_name Event;
		st_event_fn FunctionPointer;
		void* User;
	};

	struct FAppDef
	{
		std::string Name, Version, Summary, Path, Error;
		std::vector<std::string> Depends; // the names of the apps in Needs
		// One app this one depends on: the oldest version it accepts ("": any; "1.2" takes 1.2 or
		// newer, below 2.0), and the version and interface of it that the build saw ("": not known).
		struct FNeed
		{
			std::string App, Min, Built, Interface;
		};
		std::vector<FNeed> Needs;
		std::vector<std::string> After; // apps it is set up after when they are installed too; no need for them
		std::string Interface;          // a fingerprint of this app's headers, given by its build; "" if not known
		std::deque<FModelDef> Models;
		std::vector<FServiceDef> Services;
		std::vector<FHookDef> Hooks;
		std::vector<FSubDef> Subs;
		// What it ships besides code; the bytes live in the app's library.
		struct FFile
		{
			std::string Name; // "data/sequences.xml"; for texts, the language
			std::string_view Bytes;
		};
		std::vector<FFile> Data, Texts, Pictures;
		struct FMigration
		{
			std::string Version;
			st_hook_fn FunctionPointer;
		};
		std::vector<FMigration> Migrations;
		void* Library = nullptr;
	};

} // namespace Strata::Core
