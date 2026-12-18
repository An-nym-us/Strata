// The one place the host core reads JSON text: checking what a Json field is given, and how deep JSON text goes.
#include "basics/OutsideJson.h"
#include "basics/Values.h"

#include <json.hpp>
#include <string>

namespace Strata::Core
{

	bool NestedDeeperThan(std::string_view Json, int Most)
	{
		int Depth = 0;
		bool bText = false;
		for (size_t At = 0; At < Json.size(); ++At)
		{
			const char Character = Json[At];
			if (bText)
			{
				At += Character == '\\' ? 1 : 0;
				bText = Character != '"';
			}
			else if (Character == '"')
			{
				bText = true;
			}
			else if (Character == '[' || Character == '{')
			{
				if (++Depth > Most)
				{
					return true;
				}
			}
			else if (Character == ']' || Character == '}')
			{
				--Depth;
			}
		}
		return false;
	}

	bool NormalizeJson(const std::string& In, std::string& Out)
	{
		if (NestedDeeperThan(In, DeepestJson))
		{ // nlohmann reads deep text without trouble, but writes it out by calling itself once per level
			return false;
		}
		// fuzzed: Json
		const nlohmann::json Parsed = nlohmann::json::parse(In, nullptr, false);
		if (Parsed.is_discarded())
		{
			return false;
		}
		Out = Parsed.dump();
		return true;
	}

	namespace
	{
		// The same value in the kind that keeps keys in order; `In` is given up. Its depth was checked before.
		nlohmann::ordered_json Ordered(nlohmann::json&& In)
		{
			if (In.is_object())
			{
				nlohmann::ordered_json Out = nlohmann::ordered_json::object();
				nlohmann::ordered_json::object_t& Pairs = Out.get_ref<nlohmann::ordered_json::object_t&>();
				Pairs.reserve(In.size());
				for (auto& [Key, Value] : In.get_ref<nlohmann::json::object_t&>())
				{
					Pairs.nlohmann::ordered_json::object_t::Container::emplace_back(Key, Ordered(std::move(Value))); // keys of a map are unique: none is looked up
				}
				return Out;
			}
			if (In.is_array())
			{
				nlohmann::ordered_json Out = nlohmann::ordered_json::array();
				nlohmann::ordered_json::array_t& Items = Out.get_ref<nlohmann::ordered_json::array_t&>();
				Items.reserve(In.size());
				for (nlohmann::json& Item : In.get_ref<nlohmann::json::array_t&>())
				{
					Items.push_back(Ordered(std::move(Item)));
				}
				return Out;
			}
			return nlohmann::ordered_json(In); // a single value: no keys
		}
	} // namespace

	nlohmann::ordered_json ReadOutsideJson(std::string_view Text, bool bThrow)
	{
		if (NestedDeeperThan(Text, DeepestJson))
		{
			if (bThrow)
			{
				throw nlohmann::ordered_json::parse_error::create(101, Text.size(), "nested deeper than " + std::to_string(DeepestJson), nullptr);
			}
			return nlohmann::ordered_json(nlohmann::ordered_json::value_t::discarded);
		}
		// fuzzed: Request, Routes, Session (every request body)
		nlohmann::json Read = nlohmann::json::parse(Text, nullptr, bThrow);
		if (Read.is_discarded())
		{
			return nlohmann::ordered_json(nlohmann::ordered_json::value_t::discarded);
		}
		return Ordered(std::move(Read));
	}

} // namespace Strata::Core
