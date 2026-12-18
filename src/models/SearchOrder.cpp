// The order a search gives its records in: read from its text, and followed through links to the records they lead to.
#include "models/ModelClass.h"
#include "models/Registry.h"

namespace Strata::Core
{

	const FField& KeptField(const FModelClass* Model, const FField& Field, FStorePath& Through)
	{
		const FModelClass* Holder = Model;
		const FField* Found = &Field;
		while (Found->bInherited)
		{
			const FModelClass* Parent = Holder->ModelRegistry->Get(Found->ParentModel);
			Through.push_back({Holder->Fields[static_cast<size_t>(Holder->Find(Found->ViaLink))].Column, Parent->Table});
			Found = &Parent->Fields[static_cast<size_t>(Parent->Find(Found->Name))];
			Holder = Parent;
		}
		return *Found;
	}

	void AddOrder(const FModelClass* Model, st_name Field, bool bDescending, std::vector<FStoreOrder>& Order, int Depth, const FMayFollow& MayFollow)
	{
		const std::string Name = NameToText(Field);
		if (Name == "id")
		{
			Order.push_back({Name, bDescending, {}});
			return;
		}
		const int Index = Model->Find(Field);
		if (Index < 0)
		{
			throw FError(NoSuchField(Model, Name) + " to order by");
		}
		FStorePath Through;
		const FField& Kept = KeptField(Model, Model->Fields[static_cast<size_t>(Index)], Through);
		const std::string Where = "'" + Model->NameText + "." + Name + "'";
		if (IsMany(Kept.Type))
		{
			throw FError("records cannot be ordered by " + Where + ": it lists records");
		}
		if (!Kept.Stored())
		{
			throw FError("records cannot be ordered by " + Where + ": it is not stored with the record");
		}
		// The order of a tree may name the link to the parent, and so on up: a few steps tell enough.
		if (Kept.Type == ST_F_MANY2ONE && Kept.LinkedModel && Depth < 3 && (!MayFollow || MayFollow(Kept.LinkedModel)))
		{
			for (FStoreOrder& Key : ParseOrder(Kept.LinkedModel, Kept.LinkedModel->OrderSpec, Depth + 1, MayFollow))
			{
				FStorePath Path = Through;
				Path.push_back({Kept.Column, Kept.LinkedModel->Table});
				Path.insert(Path.end(), Key.Through.begin(), Key.Through.end());
				Order.push_back({std::move(Key.Column), Key.bDescending != bDescending, std::move(Path)});
			}
		}
		Order.push_back({Kept.Column, bDescending, std::move(Through)}); // of a link: two records alike in all that stay apart
	}

	std::vector<FStoreOrder> ParseOrder(const FModelClass* Model, std::string_view Spec, int Depth, const FMayFollow& MayFollow)
	{
		std::vector<FStoreOrder> Order;
		while (!Spec.empty())
		{
			const size_t Comma = Spec.find(',');
			std::string Part(Spec.substr(0, Comma));
			Spec = Comma == std::string_view::npos ? std::string_view() : Spec.substr(Comma + 1);
			std::vector<std::string> Words;
			std::string Word;
			for (char Character : Part + " ")
			{
				if (Character != ' ')
				{
					Word += Character;
				}
				else if (!Word.empty())
				{
					Words.push_back(std::move(Word));
					Word.clear();
				}
			}
			const std::string Direction = Words.size() == 2 ? Lower(Words[1]) : "";
			if (Words.empty() || Words.size() > 2 || (Words.size() == 2 && Direction != "asc" && Direction != "desc"))
			{
				throw FError("the order of model '" + Model->NameText + "' is written like \"name desc, id\"; '" + Part + "' is not understood");
			}
			AddOrder(Model, MakePermanentName(Words[0]), Direction == "desc", Order, Depth, MayFollow);
		}
		return Order;
	}

} // namespace Strata::Core
