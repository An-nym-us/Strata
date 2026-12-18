// What a model class does with its own data: its method chains, the places of its fields, and what it tells people.
#include "models/ModelClass.h"

#include "basics/Texts.h"

#include <algorithm>

namespace Strata::Core
{

	void FMethodChains::Link(const std::vector<const FModelDef*>& Definitions, uint32_t Count)
	{
		Versions.assign(Count, {});
		for (const FModelDef* ModelDef : Definitions)
		{
			for (const FMethodImpl& Impl : ModelDef->Methods)
			{
				if (Impl.Method >= Count)
				{
					continue;
				}
				FVersions& Known = Versions[Impl.Method];
				Known.Functions.push_back(Impl.FunctionPointer);
				Known.Thunks.push_back(Impl.Thunk);
				Known.Apps.push_back(ModelDef->App ? ModelDef->App->Name : "?");
			}
		}
		Chains.clear();
		for (const FVersions& Known : Versions)
		{
			Chains.push_back(st_chain{Known.Functions.data(), static_cast<uint32_t>(Known.Functions.size()), 0});
		}
	}

	void FFieldPlaces::MakeTable(const std::vector<FField>& Fields)
	{
		size_t Size = 8;
		while (Size < Fields.size() * 2)
		{
			Size *= 2;
		}
		const uint32_t Mask = static_cast<uint32_t>(Size - 1);
		Table.assign(Size, st_field_slot{});
		for (const FField& Field : Fields)
		{
			uint32_t Index = st_slot_hash(Field.Name) & Mask;
			while (Table[Index].name)
			{
				Index = (Index + 1) & Mask;
			}
			Table[Index] = st_field_slot{Field.Name, Field.Slot, Field.Type, Field.Flags};
		}
	}

	std::string DeclaredText(const FModelClass* Model, const std::string& Key, const std::string& Source)
	{
		const std::string* Text = GLang.empty() || Source.empty() ? nullptr : TextFor(GLang, Model->NameText, Key, Source);
		return Text ? *Text : Source;
	}

	std::string NoSuchField(const FModelClass* Model, std::string_view Field)
	{
		return "model '" + Model->NameText + "' has no field '" + std::string(Field) + "'";
	}

	bool IsMarked(const FField& Field, st_name Mark)
	{
		const std::string Text = NameToText(Mark);
		if (Text.starts_with("->"))
		{
			return Field.Type == ST_F_MANY2ONE && Field.LinkedModel && Field.LinkedModel->NameText == std::string_view(Text).substr(2);
		}
		const bool bWorkedOut = Text.starts_with('@');
		const st_name Attribute = bWorkedOut ? FindPermanentName(std::string_view(Text).substr(1)) : Mark;
		return std::find(Field.Marks.begin(), Field.Marks.end(), Attribute) != Field.Marks.end() && (!bWorkedOut || (Field.Computed() && Field.Stored()));
	}

} // namespace Strata::Core
