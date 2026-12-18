// What an app shows people, for its translators: the words of its models and screens; and the pictures it ships.
#include "basics/Crypto.h"
#include "mounting/Runtime.h"
#include "views/Views.h"

#include <algorithm>
#include <mutex>

namespace Strata::Host
{

	using namespace Strata::Core;

	std::vector<FTextInfo> ModelTexts(const std::string& App)
	{
		FRuntime& Runtime = TheRuntime();
		std::unique_lock Lock(Runtime.Mutex);
		std::vector<FTextInfo> Out;
		for (const auto& Model : Runtime.OwningDatabase().ModelRegistry->AllModels())
		{
			// The model's own description belongs to the app that first declared it.
			for (const FNode& Node : Model->InheritanceOrder)
			{
				if (Node.Definition && !Node.Definition->bExtends && Node.Definition->Name == Model->Name && Node.Definition->App->Name == App && !Model->Description.empty())
				{
					Out.push_back({Model->NameText, "model", Model->Description});
				}
			}
			for (const FModelDef* const Definition : Model->Defs)
			{
				for (const FConstraintDef& Rule : Definition->Constraints)
				{
					if (Definition->App->Name == App && !Rule.Message.empty())
					{
						Out.push_back({Model->NameText, "rule." + NameToText(Rule.Name), Rule.Message});
					}
				}
			}
			for (const Core::FField& Field : Model->Fields)
			{
				if (std::find(Field.Apps.begin(), Field.Apps.end(), App) == Field.Apps.end() || Field.bInherited)
				{
					continue;
				}
				const std::string Name = NameToText(Field.Name);
				if (!Field.Label.empty())
				{
					Out.push_back({Model->NameText, "field." + Name, Field.Label});
				}
				if (!Field.Help.empty())
				{
					Out.push_back({Model->NameText, "help." + Name, Field.Help});
				}
				for (const auto& [Value, Label] : Field.ModelsWith ? decltype(Field.Selection)() : Field.Selection)
				{
					Out.push_back({Model->NameText, "selection." + Name + "." + Value, Label});
				}
			}
		}
		std::vector<std::array<std::string, 3>> Screens;
		ScreenTexts(Runtime.OwningDatabase(), App, Screens);
		for (const auto& Text : Screens)
		{
			Out.push_back({Text[0], Text[1], Text[2]});
		}
		return Out;
	}

	std::string Picture(const std::string& App, const std::string& Name)
	{
		FRuntime& Runtime = TheRuntime();
		std::shared_lock Lock(Runtime.Mutex);
		const size_t DotAt = Name.rfind('.');
		const std::string Kind = DotAt == std::string::npos ? "" : Name.substr(DotAt + 1);
		const char* const Type = Kind == "svg" ? "image/svg+xml" : Kind == "png" ? "image/png"
		                                                                         : nullptr;
		const FAppDef* const Found = Runtime.Apps.Find(App);
		if (!Type || !Found)
		{
			return "";
		}
		for (const FAppDef::FFile& File : Found->Pictures)
		{
			if (File.Name == Name)
			{
				return std::string("data:") + Type + ";base64," + Crypto::ToBase64(File.Bytes, Crypto::EBase64::Standard);
			}
		}
		return "";
	}

} // namespace Strata::Host
