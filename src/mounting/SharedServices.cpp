// Making the services apps offer, sharing them between threads, and freeing those no installed app offers any more.
#include "mounting/SharedServices.h"
#include "mounting/Runtime.h"
#include "records/Environment.h"

namespace Strata::Core
{

	FServices::~FServices()
	{
		for (const auto& [Declared, Service] : Made)
		{
			if (Declared->Free) // untested: an app written with the headers always gives one; the interface allows none
			{
				Declared->Free(Service);
			}
		}
	}

	void FDatabase::FreeServicesGone(FRegistry* Before)
	{
		TheRuntime().Services.HandOver(Services, ModelRegistry, Before);
	}

	void FSharedServices::HandOver(FServices& Of, const std::shared_ptr<const FRegistry>& Next, FRegistry* Before)
	{
		auto Gone = std::make_shared<FServices>(); // with no registry before, it frees them as it goes, after the lock
		const std::set<const FServiceDef*> Declared = Next->AllServices();
		std::lock_guard Lock(Mutex); // FindOrMake walks from one registry to the next under it
		std::erase_if(Of.Made, [&](const auto& One)
		{
			if (Declared.count(One.first))
			{
				return false;
			}
			Gone->Made.insert(One);
			return true;
		});
		if (Before)
		{ // review: 270, freed when the last environment that began under the registry before (or one older) goes
			Before->HandOver(Next, std::move(Gone));
		}
	}

	void* FSharedServices::FindOrMake(FEnv& Env, const FServiceDef& Declared)
	{
		std::lock_guard Lock(Mutex);
		auto& Shared = (Declared.Scope == ST_SCOPE_DATABASE ? Env.OwningDatabase->Services : OfTheProcess).Made;
		if (const auto FoundEntry = Shared.find(&Declared); FoundEntry != Shared.end())
		{
			return FoundEntry->second;
		}
		for (const FRegistry* Since = Env.ModelRegistry.get(); Since; Since = Since->NextRegistry())
		{ // the environment began before its app went: it goes on with the one it had (270)
			if (const auto* Gone = static_cast<const FServices*>(Since->KeptServicesGone()); Gone && Gone->Made.count(&Declared))
			{
				return Gone->Made.at(&Declared);
			}
		}
		void* Pointer = Declared.Make ? Declared.Make() : nullptr;
		if (!Pointer)
		{
			return nullptr;
		}
		if (Declared.Scope == ST_SCOPE_REQUEST)
		{
			Env.Services[Declared.Name] = {Pointer, Declared.Free};
		}
		else
		{
			Shared[&Declared] = Pointer;
		}
		return Pointer;
	}

} // namespace Strata::Core
