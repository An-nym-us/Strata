// In which order the definitions of a model and the models it takes from are looked at: the one Python gives a class with
// these bases (C3).
#include "models/RegistryParts.h"

namespace Strata::Core
{

	namespace
	{

		using FOrders = std::vector<std::vector<FNode>>;

		// Whether another base goes before this one in any of the orders.
		bool HasToWait(const FOrders& Orders, const FNode& Node)
		{
			return std::any_of(Orders.begin(), Orders.end(), [&](const std::vector<FNode>& Order)
			{ return !Order.empty() && std::find(Order.begin() + 1, Order.end(), Node) != Order.end(); });
		}

		// The first of the orders that begins with a base that need not wait; its end when there is none.
		FOrders::const_iterator NextOf(const FOrders& Orders)
		{
			return std::find_if(Orders.begin(), Orders.end(), [&](const std::vector<FNode>& Order)
			{ return !Order.empty() && !HasToWait(Orders, Order.front()); });
		}

		// Takes a base off the orders that begin with it.
		void TakeOff(FOrders& Orders, const FNode& Node)
		{
			for (std::vector<FNode>& Order : Orders)
			{
				if (!Order.empty() && Order.front() == Node)
				{
					Order.erase(Order.begin());
				}
			}
		}

	} // namespace

	const std::vector<FNode>& FInheritance::OrderOf(FModelClass* Model)
	{
		const auto FoundEntry = Known.find(Model);
		if (FoundEntry != Known.end()) // a model once begun stays in Busy: asked again, it is known
		{
			return FoundEntry->second;
		}
		if (!Busy.insert(Model).second)
		{
			throw FError("model '" + Model->NameText + "' inherits from itself");
		}

		FOrders Orders; // what the result has to agree with: the order of each base, and that of the bases themselves
		for (const FNode& Other : Model->Bases)
		{
			Orders.push_back(Other.Definition ? std::vector<FNode>{Other} : OrderOf(Other.ModelClass));
		}
		Orders.push_back(Model->Bases);

		std::vector<FNode> Out{FNode{Model, nullptr}};
		while (std::any_of(Orders.begin(), Orders.end(), [](const std::vector<FNode>& Order)
		{ return !Order.empty(); }))
		{
			const auto Next = NextOf(Orders);
			if (Next == Orders.end())
			{
				throw FError("model '" + Model->NameText + "' has an inconsistent inheritance order");
			}
			Out.push_back(Next->front());
			TakeOff(Orders, Out.back());
		}
		return Known[Model] = std::move(Out);
	}

} // namespace Strata::Core
