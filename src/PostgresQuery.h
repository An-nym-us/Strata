// What a statement sent through libpq carries and gives back: its parameters, its result, the types of its columns.
// Only StorePostgres.cpp uses it.
#pragma once

#include "PostgresWire.h"

#include <libpq-fe.h>

#include <deque>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace Strata::Core
{

	// Gives a query's result back to libpq when it is no longer held.
	struct FClearResult
	{
		void operator()(PGresult* Result) const
		{
			PQclear(Result);
		}
	};
	using FQueryResult = std::unique_ptr<PGresult, FClearResult>;

	// The statements a connection has prepared, by their text. What people search for shapes the text, so there is no end
	// to them: once there are many they are all forgotten, and those in use are soon prepared again.
	class FPreparedStatements
	{
	public:
		static constexpr size_t Most = 500, MostText = 1 << 20;

		// The name the server knows the statement by; null when it is not prepared.
		const std::string* Find(const std::string& Sql) const
		{
			const auto Found = Names.find(Sql);
			return Found == Names.end() ? nullptr : &Found->second;
		}
		bool IsFull() const
		{
			return Names.size() >= Most || Text >= MostText;
		}
		std::string NextName() const
		{
			return "strata_" + std::to_string(Names.size());
		}
		// Notes the statement as prepared under NextName().
		const std::string& Add(const std::string& Sql)
		{
			Text += Sql.size();
			return Names.emplace(Sql, NextName()).first->second;
		}
		void Clear()
		{
			Names.clear();
			Text = 0;
		}

	private:
		std::unordered_map<std::string, std::string> Names;
		size_t Text = 0; // the length of them all
	};

	// PostgreSQL's ids for the column types this store reads back.
	inline constexpr Oid OidBool = 16, OidBytea = 17, OidInt8 = 20, OidInt2 = 21, OidInt4 = 23, OidFloat4 = 700, OidFloat8 = 701, OidDate = 1082,
						 OidTimestamp = 1114, OidTimestampTz = 1184, OidNumeric = 1700, OidJsonb = 3802;

	// The values that travel with a statement, never as part of its text.
	struct FParams
	{
		std::deque<std::string> Texts;
		std::vector<const char*> Pointer;
		std::vector<int> Length, Format; // beside Ptr; 1: in binary form, and only then does the length count
		bool bPlanEachTime = false;      // how the statement is best answered depends on these values

		void Push(std::string TextValue, bool bBinary = false)
		{
			Texts.push_back(std::move(TextValue));
			Pointer.push_back(Texts.back().c_str());
			Length.push_back(static_cast<int>(Texts.back().size()));
			Format.push_back(bBinary);
		}
		void Add(const FVal& Value)
		{
			if (Value.IsNull())
			{
				Pointer.push_back(nullptr);
				Length.push_back(0);
				Format.push_back(0);
			}
			else
			{
				Push(Wire::AsText(Value));
			}
		}
		// A text to be found anywhere in another one, as a pattern: what means "anything" there is taken literally.
		void AddAnyPart(const FVal& Value)
		{
			std::string Pattern = "%";
			for (const char Character : Wire::AsText(Value))
			{
				if (Character == '%' || Character == '_' || Character == '\\')
				{
					Pattern += '\\';
				}
				Pattern += Character;
			}
			Push(Pattern + "%");
			// untested: the same answer, only slower
			bPlanEachTime = true; // a word that few records have is looked for in another way than one that many have
		}
		// Values as a text[] literal: `ValueAt` gives each.
		template <class FValueAt>
		void AddList(size_t Number, const FValueAt& ValueAt)
		{
			std::string Text = "{";
			for (size_t Index = 0; Index < Number; ++Index)
			{
				if (Index)
				{
					Text += ',';
				}
				const FVal& Value = ValueAt(Index);
				if (Value.IsNull())
				{
					Text += "NULL";
					continue;
				}
				Text += '"';
				for (char Character : Wire::AsText(Value))
				{
					if (Character == '"' || Character == '\\')
					{
						Text += '\\';
					}
					Text += Character;
				}
				Text += '"';
			}
			Text += "}";
			Push(std::move(Text));
		}
		// One column of a table of values.
		void AddColumn(const std::vector<std::vector<FVal>>& Rows, size_t From, size_t Number, size_t Column)
		{
			AddList(Number, [&](size_t Index) -> const FVal&
			{ return Rows[From + Index][Column]; });
		}
		void AddIds(const std::vector<st_id>& Ids)
		{ // a bigint[]
			Push(Wire::Ids(Ids), true);
		}
		int Count() const
		{
			return static_cast<int>(Pointer.size());
		}
	};

} // namespace Strata::Core
