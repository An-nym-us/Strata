// Builds the model classes of one database from the definitions of its
// installed apps: base lists, resolution order, method chains and fields.
#include "RegistryParts.h"

namespace Strata::Core
{

	namespace
	{

		// "add" of an ordered set that moves an existing element to the end.
		void AddLast(std::vector<FNode>& Other, const FNode& Node)
		{
			Other.erase(std::remove(Other.begin(), Other.end(), Node), Other.end());
			Other.push_back(Node);
		}

	} // namespace

	const FVal* FModelDef::Attr(st_name Key) const
	{
		for (auto FoundEntry = Attributes.rbegin(); FoundEntry != Attributes.rend(); ++FoundEntry)
		{
			if (FoundEntry->first == Key)
			{
				return &FoundEntry->second;
			}
		}
		return nullptr;
	}

	FFieldDef& FModelDef::Field(st_name Wanted)
	{
		for (FFieldDef& FieldDef : Fields)
		{
			if (FieldDef.Name == Wanted) // untested: several definitions of one field are put together later all the same
			{
				return FieldDef;
			}
		}
		Fields.emplace_back();
		Fields.back().Name = Wanted;
		return Fields.back();
	}

	void FRegistry::Add(const FModelDef& Definition)
	{
		const st_name Name = Definition.Name;
		const std::string NameText = NameToText(Name);
		const std::string App = Definition.App ? Definition.App->Name : "?";

		// Parents: mixins first, then the model itself when extending, then 'base'.
		std::vector<st_name> Parents = Definition.Inherit;
		if (Definition.bExtends)
		{
			Parents.push_back(Name);
		}
		if (Name != AttributeNames().Base)
		{
			Parents.push_back(AttributeNames().Base);
		}

		FModelClass* ModelClass = Get(Name);
		if (Definition.bExtends)
		{
			if (!ModelClass)
			{
				throw FError("app '" + App + "' extends model '" + NameText +
				             "', which no installed app defines (add the defining app to this app's depends)");
			}
			if (Definition.Attr(AttributeNames().Table))
			{
				throw FError("app '" + App + "' cannot change the table of model '" + NameText + "' while extending it");
			}
		}
		else
		{
			if (ModelClass)
			{
				throw FError("model '" + NameText + "' is defined by both '" + ModelClass->OriginApp + "' and '" + App +
				             "' (use extend() to add to an existing model)");
			}
			auto Owned = std::make_unique<FModelClass>();
			ModelClass = Owned.get();
			ModelClass->ModelRegistry = this;
			ModelClass->Name = Name;
			ModelClass->NameText = NameText;
			ModelClass->OriginApp = App;
			ModelClass->Abi.index = static_cast<uint32_t>(Models.size());
			const FVal* Abs = Definition.Attr(AttributeNames().Abstract);
			ModelClass->bAbstract = Abs && IsTrue(*Abs);
			const FVal* Passing = Definition.Attr(AttributeNames().Transient);
			ModelClass->bTransient = Passing && IsTrue(*Passing);
			Models.push_back(std::move(Owned));
			ByName[Name] = ModelClass;
		}

		// The new definition goes first; existing bases keep their order after it.
		std::vector<FNode> Bases{FNode{nullptr, &Definition}};
		for (st_name Parent : Parents)
		{
			FModelClass* ParentModelClass = Get(Parent);
			if (!ParentModelClass)
			{
				throw FError("model '" + NameText + "' (app '" + App + "') inherits from unknown model '" + NameToText(Parent) + "'");
			}
			if (Parent == Name)
			{
				for (const FNode& Other : ModelClass->Bases)
				{
					AddLast(Bases, Other);
				}
			}
			else
			{
				if (ModelClass->bAbstract && !ParentModelClass->bAbstract)
				{
					throw FError("abstract model '" + NameText + "' cannot inherit from non-abstract model '" + ParentModelClass->NameText + "'");
				}
				AddLast(Bases, FNode{ParentModelClass, nullptr});
			}
		}
		ModelClass->Bases = std::move(Bases);
	}

	// C3 linearisation over definitions and model classes (the order Python would
	// give a class with these bases).
	const std::vector<FNode>& FRegistry::OrderOfInheritance(FModelClass* Model)
	{
		auto FoundEntry = Memo.find(Model);
		if (FoundEntry != Memo.end())
		{
			return FoundEntry->second;
		}
		if (!Busy.insert(Model).second)
		{
			throw FError("model '" + Model->NameText + "' inherits from itself");
		}

		std::vector<std::vector<FNode>> Sequences;
		for (const FNode& Other : Model->Bases)
		{
			if (Other.Definition)
			{
				Sequences.push_back({Other});
			}
			else
			{
				Sequences.push_back(OrderOfInheritance(Other.ModelClass));
			}
		}
		Sequences.push_back(Model->Bases);

		std::vector<FNode> Out{FNode{Model, nullptr}};
		for (;;)
		{
			bool bAny = false, bFound = false;
			for (const auto& Sequence : Sequences)
			{
				bAny = bAny || !Sequence.empty();
			}
			if (!bAny)
			{
				break;
			}
			for (const auto& Sequence : Sequences)
			{
				if (Sequence.empty())
				{
					continue;
				}
				const FNode Cand = Sequence.front();
				bool bInTail = false;
				for (const auto& Other : Sequences)
				{
					for (size_t Index = 1; Index < Other.size() && !bInTail; ++Index)
					{
						bInTail = (Other[Index] == Cand);
					}
				}
				if (bInTail)
				{
					continue;
				}
				Out.push_back(Cand);
				for (auto& Left : Sequences)
				{
					if (!Left.empty() && Left.front() == Cand)
					{
						Left.erase(Left.begin());
					}
				}
				bFound = true;
				break;
			}
			if (!bFound)
			{
				throw FError("model '" + Model->NameText + "' has an inconsistent inheritance order");
			}
		}
		Busy.erase(Model);
		return Memo[Model] = std::move(Out);
	}

	// A mixin's list declared OwnTable() names an abstract model as the shape of its records; every
	// model that takes the mixin gets such a model of its own here, with a table of its own and a
	// real link (res_id) to the record, which goes with it. So one model's messages never share a
	// table, an index or a lock with another's, and the database itself keeps the link true.
	void FRegistry::MakeOwnTables()
	{
		const auto Place = [&](const FAppDef* App)
		{ return std::find(Apps.begin(), Apps.end(), App) - Apps.begin(); };
		const size_t Declared = Models.size(); // those made here have no such list
		for (size_t Index = 0; Index < Declared; ++Index)
		{
			FModelClass* Owner = Models[Index].get();
			if (Owner->bAbstract)
			{
				continue;
			}
			const std::vector<FNode> Order = OrderOfInheritance(Owner);
			for (const FNode& Node : Order)
			{
				for (size_t At = 0; Node.Definition && At < Node.Definition->Fields.size(); ++At)
				{
					const FFieldDef& List = Node.Definition->Fields[At];
					const auto Given = [&](st_name Key)
					{
						const auto Found = std::find_if(List.Attributes.begin(), List.Attributes.end(), [&](const auto& Attr)
						{ return Attr.first == Key; });
						return Found == List.Attributes.end() ? FVal{} : Found->second;
					};
					if (!IsTrue(Given(AttributeNames().OwnTable)))
					{
						continue;
					}
					const std::string Wanted = Given(AttributeNames().Comodel).StringValue;
					FModelClass* Template = Get(MakePermanentName(Wanted));
					if (List.Type != ST_F_ONE2MANY || !Template || !Template->bAbstract)
					{
						throw FError("field '" + NameToText(Node.Definition->Name) + "." + NameToText(List.Name) + "': OwnTable() belongs on a one2many of an abstract model, which says what its records look like");
					}
					const FModelDef* Taking = Node.Definition; // the definition that brought the list to this model
					for (const FNode& Own : Order)
					{
						if (Own.Definition && Own.Definition->Name == Owner->Name &&
						    std::any_of(Own.Definition->Inherit.begin(), Own.Definition->Inherit.end(), [&](st_name Parent)
						{
							const std::vector<FNode>& Above = OrderOfInheritance(Get(Parent));
							return std::find(Above.begin(), Above.end(), Node) != Above.end();
						}))
						{
							Taking = Own.Definition;
						}
					}
					FModelDef& Definition = Made.emplace_back();
					Definition.App = Place(Taking->App) > Place(Node.Definition->App) ? Taking->App : Node.Definition->App; // it comes and goes with the later of the two
					Definition.Name = MakePermanentName(OwnTableOf(Owner, Wanted));
					Definition.Inherit = {Template->Name};
					const std::vector<FNode>& Shape = OrderOfInheritance(Template);
					for (auto FoundEntry = Shape.rbegin(); FoundEntry != Shape.rend(); ++FoundEntry)
					{
						if (FoundEntry->Definition && FoundEntry->Definition->Name == Template->Name)
						{
							std::copy_if(FoundEntry->Definition->Attributes.begin(), FoundEntry->Definition->Attributes.end(), std::back_inserter(Definition.Attributes), [](const auto& Attr)
							{ return Attr.first != AttributeNames().Abstract && Attr.first != AttributeNames().Table; });
						}
					}
					Definition.Attributes.emplace_back(AttributeNames().Through, FVal::OfStr(NameToText(AttributeNames().ResId)));
					FFieldDef& Link = Definition.Field(AttributeNames().ResId);
					Link.Type = ST_F_MANY2ONE;
					Link.Attributes = {{AttributeNames().Comodel, FVal::OfStr(Owner->NameText)}, {AttributeNames().Required, FVal::OfInt(1)}, {AttributeNames().Index, FVal::OfInt(1)}, {AttributeNames().Ondelete, FVal::OfInt(ST_OD_CASCADE)}};
					for (const FNode& Own : Order)
					{
						const FVal* Called = Own.Definition && Own.Definition->Name == Owner->Name ? Own.Definition->Attr(AttributeNames().Description) : nullptr;
						if (Called)
						{
							Link.Attributes.emplace_back(AttributeNames().Label, *Called);
							break;
						}
					}
					Add(Definition);
				}
			}
		}
	}

	// What a definition says of who makes a model's records and through what they are reached.
	static void TakeAccessOptions(FModelClass& Model, const FModelDef& Definition)
	{
		if (const FVal* Value = Definition.Attr(AttributeNames().LogAccess))
		{
			Model.bLogAccess = IsTrue(*Value);
		}
		if (const FVal* Value = Definition.Attr(AttributeNames().ByCode))
		{
			Model.bByCode = IsTrue(*Value);
		}
		if (const FVal* Value = Definition.Attr(AttributeNames().Through))
		{
			Model.Through = MakePermanentName(Value->StringValue);
		}
		if (const FVal* Value = Definition.Attr(AttributeNames().AboutField))
		{
			Model.AboutField = MakePermanentName(Value->StringValue);
		}
	}

	// What a model says of itself and what it delegates to: from its own definitions, oldest first.
	static void TakeAttributes(FModelClass* Model)
	{
		Model->Description = Model->NameText;
		Model->Table = Model->NameText;
		std::replace(Model->Table.begin(), Model->Table.end(), '.', '_');
		Model->RecName = 0;
		Model->OrderSpec.clear();
		Model->Delegates.clear();
		for (auto FoundEntry = Model->Defs.rbegin(); FoundEntry != Model->Defs.rend(); ++FoundEntry)
		{
			const FModelDef* ModelDef = *FoundEntry;
			if (ModelDef->Name == Model->Name)
			{
				if (const FVal* Value = ModelDef->Attr(AttributeNames().Description))
				{
					Model->Description = Value->StringValue;
				}
				if (const FVal* Value = ModelDef->Attr(AttributeNames().Table))
				{
					Model->Table = Value->StringValue;
				}
				if (const FVal* Value = ModelDef->Attr(AttributeNames().RecName))
				{
					Model->RecName = MakePermanentName(Value->StringValue);
				}
				if (const FVal* Value = ModelDef->Attr(AttributeNames().Order))
				{
					Model->OrderSpec = Value->StringValue;
				}
				TakeAccessOptions(*Model, *ModelDef);
			}
			for (const auto& DeclaredDelegate : ModelDef->Delegates)
			{
				auto Found = std::find_if(Model->Delegates.begin(), Model->Delegates.end(), [&](const auto& Delegate)
				{ return Delegate.first == DeclaredDelegate.first; });
				if (Found == Model->Delegates.end())
				{
					Model->Delegates.push_back(DeclaredDelegate);
				}
				else
				{
					Found->second = DeclaredDelegate.second;
				}
			}
		}
	}

	// Method chains: walking the resolution order once yields every chain already sorted newest override first.
	static void LinkMethods(FModelClass* Model, uint32_t Nmethods)
	{
		Model->ChainFns.assign(Nmethods, {});
		Model->ChainThunks.assign(Nmethods, {});
		Model->ChainOwner.assign(Nmethods, {});
		for (const FModelDef* ModelDef : Model->Defs)
		{
			for (const FMethodImpl& Impl : ModelDef->Methods)
			{
				if (Impl.Method >= Nmethods)
				{
					continue;
				}
				Model->ChainFns[Impl.Method].push_back(Impl.FunctionPointer);
				Model->ChainThunks[Impl.Method].push_back(Impl.Thunk);
				Model->ChainOwner[Impl.Method].push_back(ModelDef->App ? ModelDef->App->Name : "?");
			}
		}
		Model->Chains.assign(Nmethods, st_chain{});
		for (uint32_t Index = 0; Index < Nmethods; ++Index)
		{
			Model->Chains[Index] = st_chain{Model->ChainFns[Index].data(), static_cast<uint32_t>(Model->ChainFns[Index].size()), 0};
		}
	}

	// Who may read a record that takes its access from another one is asked of that one, and so on up: it must end somewhere.
	void FRegistry::CheckThroughLinks() const
	{
		for (auto& Up : Models)
		{
			const FModelClass* AccessHolder = Up.get();
			for (size_t Steps = 0; AccessHolder && AccessHolder->Through && !AccessHolder->bAbstract; ++Steps)
			{
				const int Slot = AccessHolder->Find(AccessHolder->Through);
				const FField* Link = Slot < 0 ? nullptr : &AccessHolder->Fields[static_cast<size_t>(Slot)];
				if (!Link || Link->Type != ST_F_MANY2ONE || !Link->Stored() || !Link->Required() || Link->bInherited || !Link->LinkedModel || Steps > Models.size()) // untested (without "Link->Type != ST_F_MANY2ONE"; without "!Link->Stored()"; without "!Link->LinkedModel"; > as >=): what is no link has no model, lists and what is worked out cannot be required, and a link to no model is refused before; a circle is as long a little later
				{
					throw FError("model '" + AccessHolder->NameText + "' takes its access from the record in '" + NameToText(AccessHolder->Through) + "', which has to be a stored, required many2one to a model with access of its own");
				}
				AccessHolder = Link->LinkedModel;
			}
		}
	}

	void FRegistry::Setup()
	{
		Memo.clear();
		Busy.clear();
		MakeOwnTables();
		const uint32_t Nmethods = MethodCount() + 1;
		for (auto& Up : Models)
		{
			FModelClass* Model = Up.get();
			Model->InheritanceOrder = OrderOfInheritance(Model);
			Model->Defs.clear();
			for (const FNode& Node : Model->InheritanceOrder)
			{
				if (Node.Definition)
				{
					Model->Defs.push_back(Node.Definition);
				}
			}
			TakeAttributes(Model);
			LinkMethods(Model, Nmethods);
			Model->bFieldsDone = Model->bFieldsBusy = false;
		}

		for (auto& Up : Models)
		{
			SetupFields(Up.get());
		}
		ResolveRelated();
		for (auto& Up : Models)
		{
			FinishFields(Up.get());
		}
		SetupRelations();
		for (auto& Up : Models)
		{ // the order of a link is that of the model it leads to
			Up->Order = ParseOrder(Up.get(), Up->OrderSpec);
		}
		CheckThroughLinks();
		SetupComputed();
		SetupConstraints();
		SetupRecordRules();
		SetupSettings();

		for (auto& Up : Models)
		{
			FModelClass* Model = Up.get();
			Model->Abi.name = Model->Name;
			Model->Abi.chains = Model->Chains.data();
			Model->Abi.nchains = Nmethods;
			Model->Abi.ftab = Model->Ftab.data();
			Model->Abi.fmask = static_cast<uint32_t>(Model->Ftab.size() - 1);
			Model->Abi.nfields = static_cast<uint32_t>(Model->Fields.size());
			Model->Abi.flags = Model->bAbstract ? ST_MF_ABSTRACT : 0;
		}
	}

	// Ties relational fields to the models they refer to. Runs after every model
	// has its fields, because each end of a relation needs to see the other.
	void FRegistry::SetupRelations()
	{
		std::map<std::string, FField::FTargets> ByTable;
		for (auto& Up : Models)
		{
			FModelClass* Model = Up.get();
			Model->RelCleanup.clear();
			Model->RelDependents.clear();
			Model->Referrers.clear();
		}
		for (auto& Up : Models)
		{
			FModelClass* Model = Up.get();
			if (Model->bAbstract)
			{
				continue;
			}
			for (FField& Field : Model->Fields)
			{
				if (Field.bInherited)
				{
					// The field lives on the delegated parent, which is handled as itself; here it only
					// needs to know whose records it names: the access checks ask by that model.
					Field.LinkedModel = Field.Comodel ? Get(Field.Comodel) : nullptr;
					continue;
				}
				if (Field.Type == ST_F_MANY2ONE)
				{
					Field.LinkedModel = Get(Field.Comodel);
					// A record that cannot exist without its link goes with it (a delegated
					// parent) or blocks the delete (any other required link).
					bool bDelegated = false;
					for (const auto& Delegate : Model->Delegates)
					{
						bDelegated = bDelegated || Delegate.second == Field.Name;
					}
					if (!Field.Ondelete)
					{
						Field.Ondelete = bDelegated ? ST_OD_CASCADE : (Field.Required() ? ST_OD_RESTRICT : ST_OD_SET_NULL);
					}
					if (Field.Ondelete == ST_OD_SET_NULL && Field.Required())
					{
						throw FError("field '" + Model->NameText + "." + NameToText(Field.Name) +
						             "' is required, so it cannot be cleared when the record it points at is deleted; use Restrict or Cascade");
					}
					if (Field.LinkedModel && !Field.LinkedModel->bAbstract && Field.Stored())
					{
						Field.LinkedModel->Referrers.emplace_back(Model, Field.Slot);
					}
				}
				if (!IsMany(Field.Type))
				{
					continue;
				}
				const std::string Where = "field '" + Model->NameText + "." + NameToText(Field.Name) + "'";
				Field.LinkedModel = Get(Field.Comodel);
				if (!Field.LinkedModel)
				{
					throw FError(Where + " refers to model '" + NameToText(Field.Comodel) + "', which no installed app defines");
				}
				if (Field.LinkedModel->bAbstract)
				{
					throw FError(Where + " refers to '" + Field.LinkedModel->NameText + "', which is abstract and holds no records");
				}
				if (Field.Computed())
				{
					continue; // its records come from a method, not from links kept in storage
				}
				if (Field.Type == ST_F_ONE2MANY)
				{
					int InversePosition = Field.Inverse ? Field.LinkedModel->Find(Field.Inverse) : -1;
					if (InversePosition < 0)
					{
						throw FError(Where + " finds its records through '" + Field.LinkedModel->NameText + "." + NameToText(Field.Inverse) + "', but there is no such field");
					}
					FField& Link = Field.LinkedModel->Fields[static_cast<size_t>(InversePosition)];
					if (Link.Type != ST_F_MANY2ONE || Link.bInherited || !Link.Stored())
					{
						throw FError(Where + " finds its records through '" + Field.LinkedModel->NameText + "." + NameToText(Field.Inverse) + "', which is not a stored many2one field");
					}
					Link.Watchers.emplace_back(Model, Field.Slot);
				}
				else
				{
					const std::string &Mine = Model->Table, &Theirs = Field.LinkedModel->Table;
					if (Field.RelationTableName.empty())
					{
						Field.RelationTableName = (Mine < Theirs ? Mine + "_" + Theirs : Theirs + "_" + Mine) + "_rel";
					}
					if (Field.RelationColumn1.empty())
					{ // Odoo's names; a relation of a model with itself needs two different ones
						Field.RelationColumn1 = Mine + "_id";
						Field.RelationColumn2 = Mine == Theirs ? Theirs + "_rel_id" : Theirs + "_id";
					}
					ByTable[Field.RelationTableName].emplace_back(Model, Field.Slot);
				}
			}
		}
		auto Cleanup = [](FModelClass* Model, FRelSpec Spec)
		{
			for (const FRelSpec& Relation : Model->RelCleanup)
			{
				if (Relation.Table == Spec.Table && Relation.HolderColumn == Spec.HolderColumn)
				{
					return;
				}
			}
			Model->RelCleanup.push_back(std::move(Spec));
		};
		for (auto& [Table, Users] : ByTable)
		{
			for (auto& [UserModel, Slot] : Users)
			{
				FField& Field = UserModel->Fields[Slot];
				for (auto& [OtherModel, OtherSlot] : Users)
				{
					if (OtherModel == UserModel && OtherSlot == Slot)
					{
						continue;
					}
					const FField& Other = OtherModel->Fields[OtherSlot];
					const std::string Both = "fields '" + UserModel->NameText + "." + NameToText(Field.Name) + "' and '" + OtherModel->NameText + "." + NameToText(Other.Name) + "'";
					if (Other.RelationColumn1 == Field.RelationColumn1 && Other.RelationColumn2 == Field.RelationColumn2)
					{
						throw FError(Both + " would share the relation table '" + Table + "'; give one of them its own with relation()");
					}
					if (Other.RelationColumn1 != Field.RelationColumn2 || Other.RelationColumn2 != Field.RelationColumn1 || Other.LinkedModel != UserModel || Field.LinkedModel != OtherModel)
					{ // the two sides of one relation see its columns the other way round, each from its own model
						throw FError(Both + " both use the relation table '" + Table + "', but not as its two sides: one reads (" + Field.RelationColumn1 + ", " + Field.RelationColumn2 + ") from '" +
						             UserModel->NameText + "' to '" + Field.LinkedModel->NameText + "', the other (" + Other.RelationColumn1 + ", " + Other.RelationColumn2 + ") from '" + OtherModel->NameText + "' to '" +
						             Other.LinkedModel->NameText + "'");
					}
					Field.Mirrors.emplace_back(OtherModel, OtherSlot);
				}
				Cleanup(UserModel, FRelSpec{Table, Field.RelationColumn1, Field.RelationColumn2});
				Cleanup(Field.LinkedModel, FRelSpec{Table, Field.RelationColumn2, Field.RelationColumn1});
				UserModel->RelDependents.emplace_back(UserModel, Slot);
				if (Field.LinkedModel != UserModel)
				{
					Field.LinkedModel->RelDependents.emplace_back(UserModel, Slot);
				}
			}
		}
	}

	bool IsMarked(const FField& Field, st_name Mark)
	{
		const std::string Text = NameToText(Mark);
		const bool bWorkedOut = Text.starts_with('@');
		const st_name Attribute = bWorkedOut ? FindPermanentName(std::string_view(Text).substr(1)) : Mark;
		return std::find(Field.Marks.begin(), Field.Marks.end(), Attribute) != Field.Marks.end() && (!bWorkedOut || (Field.Computed() && Field.Stored()));
	}

	namespace
	{

		// Adds a method that is run when one of some fields changes: the ones it names are the model's own.
		void AddWatch(FModelClass* Model, const FConstraintDef& Declared)
		{
			const std::string MethodNamed = NameToText(Declared.Name);
			const char* Does = Declared.Kind == ST_C_CHANGED ? "is told of changes" : "is checked";
			FModelClass::FCheck Watch;
			Watch.Method = MethodFor(*Model, MethodNamed, Detail::Signature<void>(), "model '" + Model->NameText + "' " + Does + " by", "take and return nothing");
			for (const st_name Name : Declared.Fields)
			{
				if (NameToText(Name).starts_with('@'))
				{ // whichever fields of this model are declared so; there may be none
					for (FField& Field : Model->Fields)
					{
						if (IsMarked(Field, Name))
						{
							Field.bFollowed = true;
							Watch.Slots.push_back(Field.Slot);
						}
					}
					continue;
				}
				const int Index = Model->Find(Name);
				if (Index < 0)
				{
					throw FError("method '" + MethodNamed + "' " + (Declared.Kind == ST_C_CHANGED ? "follows" : "checks") + " the field '" + NameToText(Name) + "', which model '" + Model->NameText + "' does not have");
				}
				FField& Field = Model->Fields[static_cast<size_t>(Index)];
				if (Declared.Kind == ST_C_CHANGED)
				{
					if (!Field.Stored())
					{
						throw FError("method '" + MethodNamed + "' follows " + WhereOf(*Model, Field) + ", which is not one value stored with the record");
					}
					Field.bFollowed = true;
				}
				Watch.Slots.push_back(static_cast<uint32_t>(Index));
			}
			if (Watch.Slots.empty()) // untested: a method that follows nothing is never told of anything
			{
				return;
			}
			std::vector<FModelClass::FCheck>& List = Declared.Kind == ST_C_METHOD ? Model->Checks : Declared.Kind == ST_C_ONCHANGE ? Model->Onchanges
			                                                                                                                       : Model->AfterChanges;
			const auto Known = std::find_if(List.begin(), List.end(), [&](const FModelClass::FCheck& Each)
			{ return Each.Method == Watch.Method; });
			if (Known != List.end())
			{ // declared again by another app: it watches those fields as well
				Known->Slots.insert(Known->Slots.end(), Watch.Slots.begin(), Watch.Slots.end());
				return;
			}
			List.push_back(std::move(Watch));
		}

	} // namespace

	// The rules each model's records must keep, from every definition of the model.
	namespace
	{
		// The column of a field a rule of the store names: one of the model itself, kept with the record.
		const std::string& OwnColumn(const FModelClass* Model, st_name Name, const std::string& Rule)
		{
			const int Index = Model->Find(Name);
			if (Index < 0)
			{
				throw FError("rule '" + Rule + "' of model '" + Model->NameText + "' names the field '" + NameToText(Name) + "', which the model does not have");
			}
			const FField& Field = Model->Fields[static_cast<size_t>(Index)];
			if (!Field.Stored())
			{
				throw FError("rule '" + Rule + "' of model '" + Model->NameText + "' names the field '" + NameToText(Name) + "', which is not stored with the record");
			}
			return Field.Column;
		}

		// The conditions of a check, for the store.
		std::vector<FStoreTerm> CheckOf(FModelClass* Model, const FConstraintDef& Declared, const std::string& RuleName)
		{
			const std::vector<st_term> Terms = TermsOf(Declared.Check);
			for (const st_term& Term : Terms)
			{
				if (Term.op < ST_AND)
				{
					if (NameToText(Term.field).find('.') != std::string::npos)
					{
						throw FError("rule '" + RuleName + "' of model '" + Model->NameText + "' can only look at the record's own fields");
					}
					OwnColumn(Model, Term.field, RuleName);
				}
			}
			return StoreTerms(Model, st_domain{Terms.data(), static_cast<uint32_t>(Terms.size()), 0, 0, 0, nullptr});
		}

		// A rule the store keeps, as an app declared it.
		FModelClass::FRule StoreRuleOf(FModelClass* Model, const FConstraintDef& Declared)
		{
			const std::string RuleName = NameToText(Declared.Name);
			FModelClass::FRule Rule;
			Rule.Store.Name = Model->Table + "_" + RuleName;
			if (Rule.Store.Name.size() > 63)
			{
				Rule.Store.Name.resize(63); // PostgreSQL's limit for a name
			}
			Rule.TextKey = "rule." + RuleName;
			Rule.Message = Declared.Message.empty() ? "a rule of " + Model->Description + " (" + RuleName + ") does not allow this" : Declared.Message;
			if (Declared.Kind != ST_C_UNIQUE)
			{
				Rule.Store.Check = CheckOf(Model, Declared, RuleName);
				return Rule;
			}
			if (Declared.Fields.empty())
			{
				throw FError("rule '" + RuleName + "' of model '" + Model->NameText + "' names no fields");
			}
			for (const st_name Name : Declared.Fields)
			{
				Rule.Store.Unique.push_back(OwnColumn(Model, Name, RuleName));
			}
			return Rule;
		}
	} // namespace

	void FRegistry::SetupConstraints()
	{
		for (auto& Up : Models)
		{
			FModelClass* Model = Up.get();
			Model->Rules.clear();
			Model->Checks.clear();
			Model->Onchanges.clear();
			Model->AfterChanges.clear();
			if (Model->bAbstract)
			{
				continue;
			}
			for (auto Definition = Model->Defs.rbegin(); Definition != Model->Defs.rend(); ++Definition)
			{
				for (const FConstraintDef& Declared : (*Definition)->Constraints)
				{
					if (Declared.Kind >= ST_C_METHOD)
					{
						AddWatch(Model, Declared);
						continue;
					}
					FModelClass::FRule Rule = StoreRuleOf(Model, Declared);
					const auto Earlier = std::find_if(Model->Rules.begin(), Model->Rules.end(), [&](const FModelClass::FRule& One)
					{ return One.Store.Name == Rule.Store.Name; });
					if (Earlier != Model->Rules.end())
					{
						*Earlier = std::move(Rule); // a later definition replaces the rule
					}
					else
					{
						Model->Rules.push_back(std::move(Rule));
					}
				}
			}
		}
	}

	std::vector<FConstraintDef::FCondition> KeepConditions(const st_domain* Domain)
	{
		std::vector<FConstraintDef::FCondition> Out;
		for (uint32_t Index = 0; Domain && Index < Domain->n; ++Index)
		{
			const st_term& Term = Domain->terms[Index];
			FConstraintDef::FCondition Condition{Term.field, Term.op, FVal::From(Term.value), {}};
			if (Term.value.type == ST_IDS)
			{
				Condition.Ids.assign(Term.value.u.ids, Term.value.u.ids + Term.value.len);
			}
			Out.push_back(std::move(Condition));
		}
		return Out;
	}

	std::vector<st_term> TermsOf(const std::vector<FConstraintDef::FCondition>& Conditions)
	{
		std::vector<st_term> Terms;
		for (const FConstraintDef::FCondition& Condition : Conditions)
		{
			st_term Term{Condition.Field, Condition.OperatorCode, Condition.Value.View()};
			const bool bList = Condition.OperatorCode == ST_IN || Condition.OperatorCode == ST_NOT_IN;
			if (Condition.Value.Type != ST_ENVREF && (!Condition.Ids.empty() || bList))
			{
				Term.value.type = ST_IDS;
				Term.value.len = static_cast<uint32_t>(Condition.Ids.size());
				Term.value.u.ids = Condition.Ids.data();
			}
			Terms.push_back(Term);
		}
		return Terms;
	}

	// The record rules each model's own definitions declare (not a mixin's: a rule names its
	// model's records). Each is checked the way a search on the model would be, with a stand-in
	// for the user, so a field, a path or a stand-in that does not fit fails the install, naming the rule.
	void FRegistry::SetupRecordRules()
	{
		// The tables a user's access is worked out from. Of a user only these fields count, so that
		// a login or a changed name does not make everyone's access be worked out again.
		static const std::set<std::string> AccessTables = {"res.users", "res.company", "res.groups", "res.groups.limit", "ir.model.access", "ir.rule", "ir.model", "ir.model.data"};
		static const std::map<std::string, std::vector<const char*>> Counted = {{"res.users", {"active", "partner_id", "company_id", "company_ids", "group_ids"}},
		                                                                        {"res.company", {"user_ids", "parent_id", "active"}}}; // who works in it (the same links as a user's company_ids); whose settings a branch uses
		std::map<std::string, std::string> Taken;                                                                                      // external id -> the model that declares it
		for (auto& Up : Models)
		{
			FModelClass* Model = Up.get();
			Model->bAccessTable = AccessTables.count(Model->NameText) != 0;
			Model->AccessSlots.clear();
			const auto Of = Counted.find(Model->NameText);
			for (const char* Name : Of == Counted.end() ? std::vector<const char*>() : Of->second)
			{
				if (const int Slot = Model->Find(MakePermanentName(Name)); Slot >= 0)
				{
					Model->AccessSlots.push_back(static_cast<uint32_t>(Slot));
				}
			}
			Model->RecordRules.clear();
			for (const FModelDef* Definition : Model->Defs)
			{
				if (Definition->Name != Model->Name || Definition->RecordRules.empty())
				{
					continue;
				}
				const std::string App = Definition->App ? Definition->App->Name : std::string("?");
				for (const FRecordRuleDef& Rule : Definition->RecordRules)
				{
					const std::string Key = NameToText(Rule.Key);
					const std::string Id = App + "." + Key;
					const std::string Where = "record rule '" + Id + "' of model '" + Model->NameText + "'";
					if (Key.empty() || Key.find('.') != std::string::npos)
					{
						throw FError("a record rule of model '" + Model->NameText + "' (app '" + App + "') is named '" + Key + "': a rule's key is its external id without the app, with no dot");
					}
					if (const auto [FoundEntry, bNew] = Taken.emplace(Id, Model->NameText); !bNew)
					{
						throw FError(Where + " is declared twice (also on '" + FoundEntry->second + "'): each rule of an app needs a key of its own");
					}
					if (Model->bAbstract)
					{
						throw FError(Where + ": an abstract model has no records for a rule to choose from");
					}
					if (Rule.Sentence.empty())
					{
						throw FError(Where + " has no sentence: administrators switch rules on by what they say");
					}
					if (Rule.Perms == 0 || (Rule.Perms & ~static_cast<uint32_t>(ST_PERM_ALL)) || (Rule.Flags & ~static_cast<uint32_t>(ST_RULE_GLOBAL)))
					{
						throw FError(Where + " applies to unknown operations or has unknown flags");
					}
					// Stand-ins for the user take a value of the right shape, so the rule can be checked as a search.
					std::vector<FConstraintDef::FCondition> Shaped = Rule.Domain;
					for (FConstraintDef::FCondition& Condition : Shaped)
					{
						if (Condition.OperatorCode == ST_WITH_ARCHIVED)
						{
							throw FError(Where + " asks for archived records: a rule only narrows what a search finds");
						}
						if (Condition.Value.Type != ST_ENVREF)
						{
							continue;
						}
						const int64_t Which = Condition.Value.IntValue;
						const bool bList = Condition.OperatorCode == ST_IN || Condition.OperatorCode == ST_NOT_IN || Condition.OperatorCode == ST_PARENT_OF;
						if (Which < ST_ENVREF_USER || Which > ST_ENVREF_COMPANIES || (Which == ST_ENVREF_COMPANIES) != bList)
						{
							throw FError(Where + " compares '" + NameToText(Condition.Field) + "' with a stand-in for the user it cannot take: UserCompanies goes with in, not in and parent_of, the others with the rest");
						}
						// A list stand-in becomes a list of one id; the others one id, as `id = 1` takes it.
						Condition.Value = FVal{};
						Condition.Value.Type = ST_REF;
						Condition.Value.IntValue = 1;
						if (bList)
						{
							Condition.Ids = {1};
							Condition.OperatorCode = ST_IN; // parent_of is worked out when the rule is used (Compiled)
						}
					}
					try
					{
						const std::vector<st_term> Terms = TermsOf(Shaped);
						StoreTerms(Model, st_domain{Terms.data(), static_cast<uint32_t>(Terms.size()), 0, 0, 0, nullptr});
					}
					catch (const std::exception& Problem)
					{
						throw FError(Where + ": " + Problem.what());
					}
					Model->RecordRules.push_back({Id, &Rule});
				}
			}
		}
	}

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

	void AddOrder(const FModelClass* Model, st_name Field, bool bDescending, std::vector<FStoreOrder>& Order, int Depth)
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
		if (Kept.Type == ST_F_MANY2ONE && Kept.LinkedModel && Depth < 3)
		{
			for (FStoreOrder& Key : ParseOrder(Kept.LinkedModel, Kept.LinkedModel->OrderSpec, Depth + 1))
			{
				FStorePath Path = Through;
				Path.push_back({Kept.Column, Kept.LinkedModel->Table});
				Path.insert(Path.end(), Key.Through.begin(), Key.Through.end());
				Order.push_back({std::move(Key.Column), Key.bDescending != bDescending, std::move(Path)});
			}
		}
		Order.push_back({Kept.Column, bDescending, std::move(Through)}); // of a link: two records alike in all that stay apart
	}

	std::vector<FStoreOrder> ParseOrder(const FModelClass* Model, std::string_view Spec, int Depth)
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
			AddOrder(Model, MakePermanentName(Words[0]), Direction == "desc", Order, Depth);
		}
		return Order;
	}

} // namespace Strata::Core
