// The log of changed records (ChangeLog.h).
#include "live/ChangeLog.h"

#include <algorithm>
#include <charconv>
#include <random>

namespace Strata::Live
{

	namespace
	{
		std::string NewName()
		{
			std::random_device Random;
			return std::to_string(Random()) + std::to_string(Random());
		}
	} // namespace

	FChangeLog::FChangeLog(size_t MostOfModel)
		: Most(MostOfModel), Name(NewName())
	{
	}

	void FChangeLog::Listen()
	{
		if (!bListening)
		{
			const std::lock_guard Lock(Mutex);
			Began = Count;
			bListening = true;
		}
	}

	void FChangeLog::Add(const FRecordsOf& Changed, int64_t Person)
	{
		AddFromElsewhere(Changed, Person);
		std::function<void(const FRecordsOf&, int64_t)> Tell;
		{
			const std::lock_guard Lock(Mutex);
			Tell = Teller;
		}
		if (Tell)
		{
			Tell(Changed, Person);
		}
	}

	void FChangeLog::TellOthersBy(std::function<void(const FRecordsOf&, int64_t)> InTeller)
	{
		const std::lock_guard Lock(Mutex);
		Teller = std::move(InTeller);
		bListening = true;
	}

	void FChangeLog::AddFromElsewhere(const FRecordsOf& Changed, int64_t Person)
	{
		const std::lock_guard Lock(Mutex);
		++Count;
		if (!bListening) // untested (never so): what changed before anybody listened is never asked for, and would only take room
		{
			return;
		}
		for (const auto& [Model, Ids] : Changed)
		{
			FOfModel& Of = Models[Model];
			for (const int64_t Id : Ids)
			{
				if (Id == 0)
				{
					Of.Forgotten = Count;
					Of.Changes.clear();
				}
				Of.Changes.push_back({Count, Id, Person});
				if (Of.Changes.size() > Most)
				{
					Of.Forgotten = Of.Changes.front().When;
					Of.Changes.pop_front();
				}
			}
		}
	}

	std::string FChangeLog::Place() const
	{
		const std::lock_guard Lock(Mutex);
		return Name + "." + std::to_string(Count);
	}

	std::optional<uint64_t> FChangeLog::CountAt(const std::string& Place) const
	{
		if (!Place.starts_with(Name + "."))
		{
			return std::nullopt;
		}
		const char* const End = Place.data() + Place.size();
		uint64_t After = 0;
		const auto [Stopped, Error] = std::from_chars(Place.data() + Name.size() + 1, End, After);
		if (Error != std::errc() || Stopped != End)
		{
			return std::nullopt;
		}
		return bListening && After >= Began ? std::optional(After) : std::nullopt;
	}

	std::optional<std::vector<int64_t>> FChangeLog::Since(const std::string& Place, const std::string& Model) const
	{
		const std::lock_guard Lock(Mutex);
		const std::optional<uint64_t> After = CountAt(Place);
		if (!After)
		{
			return std::nullopt;
		}
		const auto Found = Models.find(Model);
		if (Found == Models.end()) // untested (never so): reading past the end of the map is undefined, not an answer a test can tell from another
		{
			return std::vector<int64_t>();
		}
		if (Found->second.Forgotten > *After)
		{
			return std::nullopt;
		}
		std::vector<int64_t> Out;
		for (auto Change = Found->second.Changes.rbegin(); Change != Found->second.Changes.rend() && Change->When > *After; ++Change)
		{
			Out.push_back(Change->Record);
		}
		return Out;
	}

	bool FChangeLog::HasFrom(int64_t Person, const std::string& Place, const std::string& Model) const
	{
		const std::lock_guard Lock(Mutex);
		const std::optional<uint64_t> After = CountAt(Place);
		const auto Found = Models.find(Model);
		return After && Found != Models.end() && std::ranges::any_of(Found->second.Changes, [&](const FChange& Change)
		{ return Change.When > *After && Change.Person == Person; });
	}

	FChangeLog& Changes()
	{
		static FChangeLog Log;
		return Log;
	}

} // namespace Strata::Live
