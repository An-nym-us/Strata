// The methods there are, by number: the same name is the same number in every app, and always has the same signature.
#include "basics/Values.h"

#include <mutex>
#include <utility>
#include <unordered_map>
#include <vector>

namespace Strata::Core
{

	namespace
	{

		struct FMethodTable
		{
			std::mutex Mutex;
			struct FInfo
			{
				st_name Name;
				uint64_t MethodSignature;
			};
			std::vector<FInfo> List{FInfo{0, 0}};
			std::unordered_map<st_name, uint32_t> ByName;
		};
		FMethodTable& Methods()
		{
			static FMethodTable Table;
			return Table;
		}

		// Where the methods this thread declares are noted (FMethodsDeclaredHere); none: they are not.
		thread_local std::vector<uint32_t>* GDeclaredHere = nullptr;

	} // namespace

	uint32_t MethodId(st_name Name, uint64_t MethodSignature)
	{
		FMethodTable& Table = Methods();
		std::lock_guard Lock(Table.Mutex);
		auto FoundEntry = Table.ByName.find(Name);
		if (FoundEntry != Table.ByName.end())
		{
			return Table.List[FoundEntry->second].MethodSignature == MethodSignature ? FoundEntry->second : 0;
		}
		Table.List.push_back({Name, MethodSignature});
		uint32_t Id = static_cast<uint32_t>(Table.List.size() - 1);
		Table.ByName[Name] = Id;
		if (GDeclaredHere)
		{
			GDeclaredHere->push_back(Id);
		}
		return Id;
	}

	FMethodsDeclaredHere::FMethodsDeclaredHere()
	{
		GDeclaredHere = &Made;
	}

	FMethodsDeclaredHere::~FMethodsDeclaredHere()
	{
		GDeclaredHere = nullptr; // untested: left out, the next method would be noted in a list that is gone, which no check sees without the sanitizers
	}

	void FMethodsDeclaredHere::TakeBack()
	{
		FMethodTable& Table = Methods();
		std::lock_guard Lock(Table.Mutex);
		for (const uint32_t Id : std::exchange(Made, {}))
		{
			Table.ByName.erase(Table.List[Id].Name);
			Table.List[Id] = {0, 0}; // the place stays: a number is given once
		}
	}

	uint32_t MethodFind(st_name Name)
	{
		FMethodTable& Table = Methods();
		std::lock_guard Lock(Table.Mutex);
		auto FoundEntry = Table.ByName.find(Name);
		return FoundEntry == Table.ByName.end() ? 0 : FoundEntry->second;
	}

	uint32_t MethodCount()
	{
		FMethodTable& Table = Methods();
		std::lock_guard Lock(Table.Mutex);
		return static_cast<uint32_t>(Table.List.size() - 1);
	}

	uint64_t MethodSig(uint32_t Id)
	{
		FMethodTable& Table = Methods();
		std::lock_guard Lock(Table.Mutex);
		return Id < Table.List.size() ? Table.List[Id].MethodSignature : 0;
	}

	st_name MethodName(uint32_t Id)
	{
		FMethodTable& Table = Methods();
		std::lock_guard Lock(Table.Mutex);
		return Id < Table.List.size() ? Table.List[Id].Name : 0;
	}

} // namespace Strata::Core
