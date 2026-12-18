// Which of the operations on a model an AI agent has, from the apps its person ticked for it.
#include "access/AgentLimits.h"
#include "models/Registry.h"

namespace Strata::Core
{
	const std::string& AppOf(const FModelClass* Model)
	{
		for (const FNode& Node : Model->InheritanceOrder)
		{
			if (Node.Definition && !Node.Definition->bExtends && Node.Definition->Name == Model->Name)
			{
				return Node.Definition->App->Name;
			}
		}
		static const std::string Nobody;
		return Nobody; // untested: every model is declared by an app
	}

	uint32_t AgentMay(const FAgentLimits& Limits, const FModelClass* Model)
	{
		if (const FField* const Link = Model->ThroughLink())
		{ // what hangs on a record (its messages, its activities) is ticked with it
			return AgentMay(Limits, Link->LinkedModel);
		}
		const std::string& App = AppOf(Model);
		const auto Ticked = Limits.Apps.find(App);
		if (Ticked == Limits.Apps.end())
		{
			return 0;
		}
		if (App != "base")
		{
			return Ticked->second;
		}
		// A model added to base is closed to agents until it is named here.
		static const std::map<std::string, uint32_t> Open{{"res.partner", ST_PERM_ALL}, {"res.currency", ST_PERM_ALL}, {"res.currency.rate", ST_PERM_ALL}, {"res.company", ST_PERM_READ}};
		const auto Found = Open.find(Model->NameText);
		return Found == Open.end() ? 0 : Ticked->second & Found->second;
	}
} // namespace Strata::Core
