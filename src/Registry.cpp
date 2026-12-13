// Builds the model classes of one database from the definitions of its
// installed apps: base lists, resolution order, method chains and fields.
#include "Core.h"

#include <algorithm>
#include <functional>

namespace Strata::Core
{

	namespace
	{

		struct FKeys
		{
			st_name Base = MakePermanentName("base"), Description = MakePermanentName("description"), Table = MakePermanentName("table"),
					RecName = MakePermanentName("rec_name"), Abstract = MakePermanentName("abstract"), Transient = MakePermanentName("transient"), Required = MakePermanentName("required"),
					Readonly = MakePermanentName("readonly"), Label = MakePermanentName("label"), Def = MakePermanentName("default"),
					Comodel = MakePermanentName("comodel"), Selection = MakePermanentName("selection"), SelectionAdd = MakePermanentName("selection_add"),
					Help = MakePermanentName("help"), Store = MakePermanentName("store"), Name = MakePermanentName("name"), Inverse = MakePermanentName("inverse"),
					Relation = MakePermanentName("relation"), Column1 = MakePermanentName("column1"), Column2 = MakePermanentName("column2"), Ondelete = MakePermanentName("ondelete"), Compute = MakePermanentName("compute"),
					Depends = MakePermanentName("depends"), Related = MakePermanentName("related"), Order = MakePermanentName("order"), Digits = MakePermanentName("digits"),
					Size = MakePermanentName("size"), Index = MakePermanentName("index"), Copy = MakePermanentName("copy"), CurrencyField = MakePermanentName("currency_field"),
					Domain = MakePermanentName("domain"), DefaultMethod = MakePermanentName("default_method"), GroupExpand = MakePermanentName("group_expand"), LogAccess = MakePermanentName("log_access"),
					CreateDate = MakePermanentName("create_date"), WriteDate = MakePermanentName("write_date"), Active = MakePermanentName("active"),
					CreateUid = MakePermanentName("create_uid"), WriteUid = MakePermanentName("write_uid"), ResUsers = MakePermanentName("res.users"),
					InverseMethod = MakePermanentName("inverse_method"), DependsContext = MakePermanentName("depends_context"), Secret = MakePermanentName("secret"),
					Groups = MakePermanentName("groups"), CheckCompany = MakePermanentName("check_company"),
					ForDatabase = MakePermanentName("for_database"), Replaces = MakePermanentName("replaces"), ImpliedGroup = MakePermanentName("implied_group"),
					OwnTable = MakePermanentName("own_table"), Through = MakePermanentName("access_through"), AboutField = MakePermanentName("about_field"), ByCode = MakePermanentName("by_code"), ResId = MakePermanentName("res_id");
		};
		const FKeys& K()
		{
			static FKeys Keys;
			return Keys;
		}

		bool Truthy(const FVal& Value)
		{
			return Value.Type == ST_FLOAT ? Value.FloatValue != 0 : (Value.Type != ST_NULL && Value.Type != ST_STR && Value.IntValue != 0);
		}

		std::vector<std::pair<std::string, std::string>> DecodeSelection(const std::string& Text)
		{
			std::vector<std::pair<std::string, std::string>> Out;
			size_t Pos = 0;
			while (Pos <= Text.size())
			{
				size_t Nl = Text.find('\n', Pos);
				std::string Line = Text.substr(Pos, Nl == std::string::npos ? std::string::npos : Nl - Pos);
				size_t Eq = Line.find('=');
				if (!Line.empty())
				{
					Out.emplace_back(Line.substr(0, Eq), Eq == std::string::npos ? Line : Line.substr(Eq + 1));
				}
				if (Nl == std::string::npos)
				{
					break;
				}
				Pos = Nl + 1;
			}
			return Out;
		}

		std::string Title(std::string Text)
		{
			if (Text.size() > 3 && Text.compare(Text.size() - 3, 3, "_id") == 0)
			{
				Text.resize(Text.size() - 3);
			}
			bool bUp = true;
			for (char& Ch : Text)
			{
				if (Ch == '_')
				{
					Ch = ' ';
					bUp = true;
				}
				else if (bUp)
				{
					Ch = static_cast<char>(std::toupper(static_cast<unsigned char>(Ch)));
					bUp = false;
				}
			}
			return Text;
		}

		// "add" of an ordered set that moves an existing element to the end.
		void AddLast(std::vector<FNode>& Other, const FNode& Node)
		{
			Other.erase(std::remove(Other.begin(), Other.end(), Node), Other.end());
			Other.push_back(Node);
		}

	} // namespace

	const FVal* FModelDef::Attr(st_name Key) const
	{
		for (auto It = Attrs.rbegin(); It != Attrs.rend(); ++It)
		{
			if (It->first == Key)
			{
				return &It->second;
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

	bool FModelClass::IsA(const FModelClass* Other) const
	{
		return Other == this || std::binary_search(Ancestors.begin(), Ancestors.end(), const_cast<FModelClass*>(Other));
	}

	void FRegistry::Add(const FModelDef& Def)
	{
		const st_name Name = Def.Name;
		const std::string NameS = NameToText(Name);
		const std::string App = Def.App ? Def.App->Name : "?";

		// Parents: mixins first, then the model itself when extending, then 'base'.
		std::vector<st_name> Parents = Def.Inherit;
		if (Def.bExtends)
		{
			Parents.push_back(Name);
		}
		if (Name != K().Base)
		{
			Parents.push_back(K().Base);
		}

		FModelClass* Cls = Get(Name);
		if (Def.bExtends)
		{
			if (!Cls)
			{
				throw FError("app '" + App + "' extends model '" + NameS +
				             "', which no installed app defines (add the defining app to this app's depends)");
			}
			if (Def.Attr(K().Table))
			{
				throw FError("app '" + App + "' cannot change the table of model '" + NameS + "' while extending it");
			}
		}
		else
		{
			if (Cls)
			{
				throw FError("model '" + NameS + "' is defined by both '" + Cls->OriginApp + "' and '" + App +
				             "' (use extend() to add to an existing model)");
			}
			auto Owned = std::make_unique<FModelClass>();
			Cls = Owned.get();
			Cls->Reg = this;
			Cls->Name = Name;
			Cls->NameS = NameS;
			Cls->OriginApp = App;
			Cls->Abi.index = static_cast<uint32_t>(Models.size());
			const FVal* Abs = Def.Attr(K().Abstract);
			Cls->bAbstract = Abs && Truthy(*Abs);
			const FVal* Passing = Def.Attr(K().Transient);
			Cls->bTransient = Passing && Truthy(*Passing);
			Models.push_back(std::move(Owned));
			ByName[Name] = Cls;
		}

		// The new definition goes first; existing bases keep their order after it.
		std::vector<FNode> Bases{FNode{nullptr, &Def}};
		for (st_name Parent : Parents)
		{
			FModelClass* Pc = Get(Parent);
			if (!Pc)
			{
				throw FError("model '" + NameS + "' (app '" + App + "') inherits from unknown model '" + NameToText(Parent) + "'");
			}
			if (Parent == Name)
			{
				for (const FNode& Other : Cls->Bases)
				{
					AddLast(Bases, Other);
				}
			}
			else
			{
				if (Cls->bAbstract && !Pc->bAbstract)
				{
					throw FError("abstract model '" + NameS + "' cannot inherit from non-abstract model '" + Pc->NameS + "'");
				}
				AddLast(Bases, FNode{Pc, nullptr});
			}
		}
		Cls->Bases = std::move(Bases);
	}

	// C3 linearisation over definitions and model classes (the order Python would
	// give a class with these bases).
	const std::vector<FNode>& FRegistry::Linearize(FModelClass* Model)
	{
		auto It = Memo.find(Model);
		if (It != Memo.end())
		{
			return It->second;
		}
		if (!Busy.insert(Model).second)
		{
			throw FError("model '" + Model->NameS + "' inherits from itself");
		}

		std::vector<std::vector<FNode>> Seqs;
		for (const FNode& Other : Model->Bases)
		{
			if (Other.Def)
			{
				Seqs.push_back({Other});
			}
			else
			{
				Seqs.push_back(Linearize(Other.Cls));
			}
		}
		Seqs.push_back(Model->Bases);

		std::vector<FNode> Out{FNode{Model, nullptr}};
		for (;;)
		{
			bool bAny = false, bFound = false;
			for (const auto& Seq : Seqs)
			{
				bAny = bAny || !Seq.empty();
			}
			if (!bAny)
			{
				break;
			}
			for (const auto& Seq : Seqs)
			{
				if (Seq.empty())
				{
					continue;
				}
				const FNode Cand = Seq.front();
				bool bInTail = false;
				for (const auto& Other : Seqs)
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
				for (auto& Left : Seqs)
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
				throw FError("model '" + Model->NameS + "' has an inconsistent inheritance order");
			}
		}
		Busy.erase(Model);
		return Memo[Model] = std::move(Out);
	}

	namespace
	{
		// The model a list declared OwnTable() holds its records in, for the model `Owner` that has the
		// list: "project.task" and a list of "mail.message" give "project.task.message".
		std::string OwnTableOf(const FModelClass* Owner, const std::string& Template)
		{
			return Owner->NameS + Template.substr(std::min(Template.rfind('.'), Template.size()));
		}
	} // namespace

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
			const std::vector<FNode> Order = Linearize(Owner);
			for (const FNode& Node : Order)
			{
				for (size_t At = 0; Node.Def && At < Node.Def->Fields.size(); ++At)
				{
					const FFieldDef& List = Node.Def->Fields[At];
					const auto Given = [&](st_name Key)
					{
						const auto Found = std::find_if(List.Attrs.begin(), List.Attrs.end(), [&](const auto& Attr)
						{ return Attr.first == Key; });
						return Found == List.Attrs.end() ? FVal{} : Found->second;
					};
					if (!Truthy(Given(K().OwnTable)))
					{
						continue;
					}
					const std::string Wanted = Given(K().Comodel).StringValue;
					FModelClass* Template = Get(MakePermanentName(Wanted));
					if (List.Type != ST_F_ONE2MANY || !Template || !Template->bAbstract)
					{
						throw FError("field '" + NameToText(Node.Def->Name) + "." + NameToText(List.Name) + "': OwnTable() belongs on a one2many of an abstract model, which says what its records look like");
					}
					const FModelDef* Taking = Node.Def; // the definition that brought the list to this model
					for (const FNode& Own : Order)
					{
						if (Own.Def && Own.Def->Name == Owner->Name &&
						    std::any_of(Own.Def->Inherit.begin(), Own.Def->Inherit.end(), [&](st_name Parent)
						{
							const std::vector<FNode>& Above = Linearize(Get(Parent));
							return std::find(Above.begin(), Above.end(), Node) != Above.end();
						}))
						{
							Taking = Own.Def;
						}
					}
					FModelDef& Def = Made.emplace_back();
					Def.App = Place(Taking->App) > Place(Node.Def->App) ? Taking->App : Node.Def->App; // it comes and goes with the later of the two
					Def.Name = MakePermanentName(OwnTableOf(Owner, Wanted));
					Def.Inherit = {Template->Name};
					const std::vector<FNode>& Shape = Linearize(Template);
					for (auto It = Shape.rbegin(); It != Shape.rend(); ++It)
					{
						if (It->Def && It->Def->Name == Template->Name)
						{
							std::copy_if(It->Def->Attrs.begin(), It->Def->Attrs.end(), std::back_inserter(Def.Attrs), [](const auto& Attr)
							{ return Attr.first != K().Abstract && Attr.first != K().Table; });
						}
					}
					Def.Attrs.emplace_back(K().Through, FVal::OfStr(NameToText(K().ResId)));
					FFieldDef& Link = Def.Field(K().ResId);
					Link.Type = ST_F_MANY2ONE;
					Link.Attrs = {{K().Comodel, FVal::OfStr(Owner->NameS)}, {K().Required, FVal::OfInt(1)}, {K().Index, FVal::OfInt(1)}, {K().Ondelete, FVal::OfInt(ST_OD_CASCADE)}};
					for (const FNode& Own : Order)
					{
						const FVal* Called = Own.Def && Own.Def->Name == Owner->Name ? Own.Def->Attr(K().Description) : nullptr;
						if (Called)
						{
							Link.Attrs.emplace_back(K().Label, *Called);
							break;
						}
					}
					Add(Def);
				}
			}
		}
	}

	// What a definition says of who makes a model's records and through what they are reached.
	static void TakeAccessOptions(FModelClass& Model, const FModelDef& Def)
	{
		if (const FVal* Value = Def.Attr(K().LogAccess))
		{
			Model.bLogAccess = Truthy(*Value);
		}
		if (const FVal* Value = Def.Attr(K().ByCode))
		{
			Model.bByCode = Truthy(*Value);
		}
		if (const FVal* Value = Def.Attr(K().Through))
		{
			Model.Through = MakePermanentName(Value->StringValue);
		}
		if (const FVal* Value = Def.Attr(K().AboutField))
		{
			Model.AboutField = MakePermanentName(Value->StringValue);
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
			Model->Mro = Linearize(Model);
			Model->Defs.clear();
			Model->Ancestors.clear();
			for (const FNode& Node : Model->Mro)
			{
				if (Node.Def)
				{
					Model->Defs.push_back(Node.Def);
				}
				else if (Node.Cls != Model)
				{
					Model->Ancestors.push_back(Node.Cls);
				}
			}
			std::sort(Model->Ancestors.begin(), Model->Ancestors.end());

			// Attributes come from the model's own definitions, oldest first.
			Model->Description = Model->NameS;
			Model->Table = Model->NameS;
			std::replace(Model->Table.begin(), Model->Table.end(), '.', '_');
			Model->RecName = 0;
			Model->OrderSpec.clear();
			Model->Delegates.clear();
			for (auto It = Model->Defs.rbegin(); It != Model->Defs.rend(); ++It)
			{
				const FModelDef* ModelDef = *It;
				if (ModelDef->Name == Model->Name)
				{
					if (const FVal* Value = ModelDef->Attr(K().Description))
					{
						Model->Description = Value->StringValue;
					}
					if (const FVal* Value = ModelDef->Attr(K().Table))
					{
						Model->Table = Value->StringValue;
					}
					if (const FVal* Value = ModelDef->Attr(K().RecName))
					{
						Model->RecName = MakePermanentName(Value->StringValue);
					}
					if (const FVal* Value = ModelDef->Attr(K().Order))
					{
						Model->OrderSpec = Value->StringValue;
					}
					TakeAccessOptions(*Model, *ModelDef);
				}
				for (const auto& Dl : ModelDef->Delegates)
				{
					auto Found = std::find_if(Model->Delegates.begin(), Model->Delegates.end(), [&](const auto& Delegate)
					{ return Delegate.first == Dl.first; });
					if (Found == Model->Delegates.end())
					{
						Model->Delegates.push_back(Dl);
					}
					else
					{
						Found->second = Dl.second;
					}
				}
			}

			// Method chains: walking the resolution order once yields every chain
			// already sorted newest override first.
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
					Model->ChainFns[Impl.Method].push_back(Impl.Fn);
					Model->ChainThunks[Impl.Method].push_back(Impl.Thunk);
					Model->ChainOwner[Impl.Method].push_back(ModelDef->App ? ModelDef->App->Name : "?");
				}
			}
			Model->Chains.assign(Nmethods, st_chain{});
			for (uint32_t Index = 0; Index < Nmethods; ++Index)
			{
				Model->Chains[Index] = st_chain{Model->ChainFns[Index].data(), static_cast<uint32_t>(Model->ChainFns[Index].size()), 0};
			}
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
		{ // who may read such a record is asked of the one it belongs to, and so on up: it must end somewhere
			const FModelClass* Up2 = Up.get();
			for (size_t Steps = 0; Up2 && Up2->Through && !Up2->bAbstract; ++Steps)
			{
				const int Slot = Up2->Find(Up2->Through);
				const FField* Link = Slot < 0 ? nullptr : &Up2->Fields[static_cast<size_t>(Slot)];
				if (!Link || Link->Type != ST_F_MANY2ONE || !Link->Stored() || !Link->Required() || Link->bInherited || !Link->Co || Steps > Models.size()) // untested (without "!Link->Stored()"; without "!Link->Co"; > as >=): one that is worked out cannot be required, and a link to no model is refused before; a circle is as long a little later
				{
					throw FError("model '" + Up2->NameS + "' takes its access from the record in '" + NameToText(Up2->Through) + "', which has to be a stored, required many2one to a model with access of its own");
				}
				Up2 = Link->Co;
			}
		}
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
					Field.Co = Field.Comodel ? Get(Field.Comodel) : nullptr;
					continue;
				}
				if (Field.Type == ST_F_MANY2ONE)
				{
					Field.Co = Get(Field.Comodel);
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
						throw FError("field '" + Model->NameS + "." + NameToText(Field.Name) +
						             "' is required, so it cannot be cleared when the record it points at is deleted; use Restrict or Cascade");
					}
					if (Field.Co && !Field.Co->bAbstract && Field.Stored())
					{
						Field.Co->Referrers.emplace_back(Model, Field.Slot);
					}
				}
				if (!IsMany(Field.Type))
				{
					continue;
				}
				const std::string Where = "field '" + Model->NameS + "." + NameToText(Field.Name) + "'";
				Field.Co = Get(Field.Comodel);
				if (!Field.Co)
				{
					throw FError(Where + " refers to model '" + NameToText(Field.Comodel) + "', which no installed app defines");
				}
				if (Field.Co->bAbstract)
				{
					throw FError(Where + " refers to '" + Field.Co->NameS + "', which is abstract and holds no records");
				}
				if (Field.Computed())
				{
					continue; // its records come from a method, not from links kept in storage
				}
				if (Field.Type == ST_F_ONE2MANY)
				{
					int Inv = Field.Inverse ? Field.Co->Find(Field.Inverse) : -1;
					if (Inv < 0)
					{
						throw FError(Where + " finds its records through '" + Field.Co->NameS + "." + NameToText(Field.Inverse) + "', but there is no such field");
					}
					FField& Link = Field.Co->Fields[static_cast<size_t>(Inv)];
					if (Link.Type != ST_F_MANY2ONE || Link.bInherited || !Link.Stored())
					{
						throw FError(Where + " finds its records through '" + Field.Co->NameS + "." + NameToText(Field.Inverse) + "', which is not a stored many2one field");
					}
					Link.Watchers.emplace_back(Model, Field.Slot);
				}
				else
				{
					const std::string &Mine = Model->Table, &Theirs = Field.Co->Table;
					if (Field.RelTable.empty())
					{
						Field.RelTable = (Mine < Theirs ? Mine + "_" + Theirs : Theirs + "_" + Mine) + "_rel";
					}
					if (Field.RelCol1.empty())
					{ // Odoo's names; a relation of a model with itself needs two different ones
						Field.RelCol1 = Mine + "_id";
						Field.RelCol2 = Mine == Theirs ? Theirs + "_rel_id" : Theirs + "_id";
					}
					ByTable[Field.RelTable].emplace_back(Model, Field.Slot);
				}
			}
		}
		auto Cleanup = [](FModelClass* Model, FRelSpec Spec)
		{
			for (const FRelSpec& Relation : Model->RelCleanup)
			{
				if (Relation.Table == Spec.Table && Relation.Col1 == Spec.Col1)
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
					const std::string Both = "fields '" + UserModel->NameS + "." + NameToText(Field.Name) + "' and '" + OtherModel->NameS + "." + NameToText(Other.Name) + "'";
					if (Other.RelCol1 == Field.RelCol1 && Other.RelCol2 == Field.RelCol2)
					{
						throw FError(Both + " would share the relation table '" + Table + "'; give one of them its own with relation()");
					}
					if (Other.RelCol1 != Field.RelCol2 || Other.RelCol2 != Field.RelCol1 || Other.Co != UserModel || Field.Co != OtherModel)
					{ // the two sides of one relation see its columns the other way round, each from its own model
						throw FError(Both + " both use the relation table '" + Table + "', but not as its two sides: one reads (" + Field.RelCol1 + ", " + Field.RelCol2 + ") from '" +
						             UserModel->NameS + "' to '" + Field.Co->NameS + "', the other (" + Other.RelCol1 + ", " + Other.RelCol2 + ") from '" + OtherModel->NameS + "' to '" +
						             Other.Co->NameS + "'");
					}
					Field.Mirrors.emplace_back(OtherModel, OtherSlot);
				}
				Cleanup(UserModel, FRelSpec{Table, Field.RelCol1, Field.RelCol2});
				Cleanup(Field.Co, FRelSpec{Table, Field.RelCol2, Field.RelCol1});
				UserModel->RelDependents.emplace_back(UserModel, Slot);
				if (Field.Co != UserModel)
				{
					Field.Co->RelDependents.emplace_back(UserModel, Slot);
				}
			}
		}
	}

	void FRegistry::SetupFields(FModelClass* Model)
	{
		if (Model->bFieldsDone)
		{
			return;
		}
		if (Model->bFieldsBusy)
		{
			throw FError("model '" + Model->NameS + "' delegates to itself");
		}
		Model->bFieldsBusy = true;
		Model->Fields.clear();
		Model->FieldIndex.clear();

		// Every definition of each field name, oldest first.
		struct FPiece
		{
			const FModelDef* Def;
			const FFieldDef* Fd;
		};
		std::vector<st_name> Order;
		std::unordered_map<st_name, std::vector<FPiece>> Pieces;
		for (auto It = Model->Defs.rbegin(); It != Model->Defs.rend(); ++It)
		{
			for (const FFieldDef& Fd : (*It)->Fields)
			{
				auto& Piece = Pieces[Fd.Name];
				if (Piece.empty())
				{
					Order.push_back(Fd.Name);
				}
				Piece.push_back(FPiece{*It, &Fd});
			}
		}

		for (st_name Fname : Order)
		{
			FField Field;
			Field.Name = Fname;
			uint32_t Type = ST_F_KEEP;
			std::map<st_name, FVal> Attrs;
			std::string LastApp;
			for (const FPiece& Piece : Pieces[Fname])
			{
				if (Piece.Fd->Type != ST_F_KEEP)
				{
					if (Type != ST_F_KEEP && Type != Piece.Fd->Type)
					{ // incompatible redefinition: start over
						Attrs.clear();
						Field.Selection.clear();
					}
					Type = Piece.Fd->Type;
				}
				for (const auto& [Key, Value] : Piece.Fd->Attrs)
				{
					if (Key == K().Selection)
					{
						Field.Selection = DecodeSelection(Value.StringValue);
					}
					else if (Key == K().SelectionAdd)
					{
						for (auto& Kv : DecodeSelection(Value.StringValue))
						{
							auto Hit = std::find_if(Field.Selection.begin(), Field.Selection.end(), [&](const auto& Choice)
							{ return Choice.first == Kv.first; });
							if (Hit != Field.Selection.end())
							{
								Hit->second = Kv.second;
							}
							else
							{
								Field.Selection.push_back(Kv);
							}
						}
					}
					else
					{
						Attrs[Key] = Value;
					}
				}
				LastApp = Piece.Def->App ? Piece.Def->App->Name : "?";
				if (std::find(Field.Apps.begin(), Field.Apps.end(), LastApp) == Field.Apps.end())
				{
					Field.Apps.push_back(LastApp);
				}
			}
			const std::string FnameS = NameToText(Fname);
			if (Type == ST_F_KEEP)
			{
				throw FError("app '" + LastApp + "' overrides field '" + Model->NameS + "." + FnameS + "', but no installed app defines it");
			}

			Field.Type = Type;
			Field.Column = FnameS;
			Field.Flags = ST_FF_STORED;
			auto Has = [&](st_name Key)
			{ return Attrs.find(Key) != Attrs.end(); };
			if (Has(K().Store) && !Truthy(Attrs[K().Store]))
			{
				Field.Flags &= ~static_cast<uint32_t>(ST_FF_STORED);
			}
			if (Has(K().Required) && Truthy(Attrs[K().Required]))
			{
				Field.Flags |= ST_FF_REQUIRED;
			}
			if (Has(K().Readonly) && Truthy(Attrs[K().Readonly]))
			{
				Field.Flags |= ST_FF_READONLY;
			}
			if (Has(K().Secret) && Truthy(Attrs[K().Secret]))
			{
				Field.Flags |= ST_FF_SECRET;
			}
			for (const auto& [Key, Value] : Attrs)
			{
				if (Truthy(Value))
				{
					Field.Marks.push_back(Key);
				}
			}
			Field.bCheckCompany = Has(K().CheckCompany) && Truthy(Attrs[K().CheckCompany]);
			Field.bForDatabase = Truthy(Attrs[K().ForDatabase]);
			Field.Replaces = Has(K().Replaces) ? Attrs[K().Replaces].StringValue : std::string();
			Field.ImpliedGroup = Has(K().ImpliedGroup) ? Attrs[K().ImpliedGroup].StringValue : std::string();
			Field.Groups.clear();
			if (Has(K().Groups))
			{ // "sale.group_sale_manager,base.group_system": the roles that see the field
				Field.Groups = Split(Attrs[K().Groups].StringValue, ',');
			}
			Field.Label = Has(K().Label) ? Attrs[K().Label].StringValue : Title(FnameS);
			if (Has(K().Help))
			{
				Field.Help = Attrs[K().Help].StringValue;
			}
			if (Has(K().Comodel))
			{
				const std::string& Named = Attrs[K().Comodel].StringValue;
				Field.Comodel = MakePermanentName(Has(K().OwnTable) && !Model->bAbstract ? OwnTableOf(Model, Named) : Named);
			}
			if (Has(K().Inverse))
			{
				Field.Inverse = MakePermanentName(Attrs[K().Inverse].StringValue);
			}
			if (Has(K().Relation))
			{
				Field.RelTable = Attrs[K().Relation].StringValue;
				if (const size_t At = Field.RelTable.find('%'); At != std::string::npos)
				{ // a mixin's links: a table for each model that takes it
					Field.RelTable.replace(At, 1, Model->Table);
				}
			}
			if (Has(K().Column1) || Has(K().Column2))
			{ // Odoo's column1 and column2: on a many2many that names its table, both named, and different
				Field.RelCol1 = Has(K().Column1) ? Attrs[K().Column1].StringValue : std::string();
				Field.RelCol2 = Has(K().Column2) ? Attrs[K().Column2].StringValue : std::string();
				const auto Refuse = [&](const std::string& Why)
				{ throw FError("field '" + Model->NameS + "." + FnameS + "' " + Why + ": Relation(\"table\", \"column1\", \"column2\")"); };
				if (Type != ST_F_MANY2MANY)
				{
					Refuse("names relation table columns, which only a many2many has");
				}
				if (Field.RelTable.empty())
				{
					Refuse("names the columns of its relation table but not the table");
				}
				if (Field.RelCol1.empty() || Field.RelCol2.empty())
				{
					Refuse("names one column of its relation table; a many2many names both of its columns");
				}
				if (Field.RelCol1 == Field.RelCol2)
				{
					Refuse("names the same column twice; the two columns of a relation table are two different ones");
				}
			}
			if (Has(K().Ondelete))
			{
				Field.Ondelete = static_cast<uint32_t>(Attrs[K().Ondelete].IntValue);
				if (Type != ST_F_MANY2ONE || Field.Ondelete < ST_OD_SET_NULL || Field.Ondelete > ST_OD_CASCADE)
				{
					throw FError("field '" + Model->NameS + "." + FnameS + "': on_delete takes SetNull, Restrict or Cascade, on a many2one field");
				}
			}
			const std::string Where = "field '" + Model->NameS + "." + FnameS + "'";
			if (Has(K().Digits))
			{
				Field.Digits = static_cast<int>(Attrs[K().Digits].IntValue);
				if (Type != ST_F_FLOAT || Field.Digits < 0 || Field.Digits > 15)
				{
					throw FError(Where + ": Digits() takes 0 to 15 decimals, on a Float field");
				}
			}
			if (Has(K().Size))
			{
				if (Type != ST_F_CHAR || Attrs[K().Size].IntValue < 1)
				{
					throw FError(Where + ": Size() takes a number of characters, on a Char field");
				}
				Field.Size = static_cast<uint32_t>(Attrs[K().Size].IntValue);
			}
			Field.bIndex = Has(K().Index) && Truthy(Attrs[K().Index]);
			Field.bCopy = Has(K().Copy) ? Truthy(Attrs[K().Copy]) : Type != ST_F_ONE2MANY; // lines are copied only when asked, as in Odoo
			Field.ContextDefault = MakePermanentName("default_" + NameToText(Field.Name));
			if (Has(K().Domain))
			{
				Field.Domain = Attrs[K().Domain].StringValue;
			}
			if (Has(K().DefaultMethod))
			{
				Field.DefaultMethod = Attrs[K().DefaultMethod].StringValue;
			}
			Field.GroupExpand = Attrs[K().GroupExpand].StringValue;
			if (Type == ST_F_MONETARY)
			{
				Field.CurrencyField = Has(K().CurrencyField) ? Attrs[K().CurrencyField].StringValue : "currency_id";
				Field.CurrencyName = MakePermanentName(Field.CurrencyField);
			}
			else if (Has(K().CurrencyField))
			{
				throw FError(Where + ": CurrencyField() belongs on a Monetary field");
			}
			if (Has(K().DependsContext))
			{
				for (const std::string& Key : Split(Attrs[K().DependsContext].StringValue, ','))
				{
					Field.ContextKeys.push_back(MakePermanentName(Key));
				}
			}
			if (Has(K().Related))
			{
				for (const std::string& Step : Split(Attrs[K().Related].StringValue, '.'))
				{
					Field.Related.push_back(MakePermanentName(Step));
				}
				Field.Depends = {Attrs[K().Related].StringValue};
			}
			if ((Type == ST_F_RELATED) != !Field.Related.empty())
			{
				throw FError(Where + ": a related field is declared with Related(\"link.field\")");
			}
			if (Has(K().Compute))
			{
				Field.ComputeName = Attrs[K().Compute].StringValue;
			}
			if (Has(K().Depends) && Field.Related.empty())
			{
				Field.Depends = Split(Attrs[K().Depends].StringValue, ',');
			}
			if (!Field.ComputeName.empty() && !Field.Related.empty())
			{
				throw FError(Where + " is a related field; it cannot have a compute method as well");
			}
			if (Has(K().InverseMethod))
			{
				Field.InverseName = Attrs[K().InverseMethod].StringValue;
				if (Field.ComputeName.empty() || IsMany(Type))
				{
					throw FError(Where + ": Inverse() belongs on a computed field that holds one value");
				}
			}
			if (!Field.ComputeName.empty() || !Field.Related.empty())
			{
				if (IsMany(Type) && Has(K().Store) && Truthy(Attrs[K().Store]))
				{
					throw FError(Where + ": a computed list of records cannot be stored");
				}
				if (IsMany(Type) && !Field.Related.empty())
				{
					throw FError(Where + ": a related field cannot be a list of records");
				}
				// A related field is only read, unless it is declared with Readonly(false):
				// then a value set on it goes to the record it comes from.
				Field.bWriteThrough = !Field.Related.empty() && Has(K().Readonly) && !Truthy(Attrs[K().Readonly]);
				if ((Field.Flags & ST_FF_REQUIRED) && !Field.bWriteThrough && Field.InverseName.empty())
				{ // one that can be set may be (Odoo's res.company.name): a value given to it must not be empty
					throw FError(Where + " is computed and cannot be set, so it cannot be required");
				}
				if (Has(K().Def))
				{
					throw FError(Where + " is computed, so it cannot have a default");
				}
				Field.Flags |= ST_FF_COMPUTED | ST_FF_READONLY;
				if (Field.bWriteThrough || !Field.InverseName.empty())
				{
					Field.Flags &= ~static_cast<uint32_t>(ST_FF_READONLY);
				}
				if (!(Has(K().Store) && Truthy(Attrs[K().Store])))
				{
					Field.Flags &= ~static_cast<uint32_t>(ST_FF_STORED); // kept only when asked
				}
			}
			else if (!Field.Depends.empty())
			{
				throw FError(Where + " has depends() but no compute method");
			}
			if (IsMany(Type))
			{
				Field.Flags &= ST_FF_COMPUTED | ST_FF_READONLY | ST_FF_SECRET; // no column of its own, and an empty list is always allowed
			}
			if (Has(K().Def))
			{
				std::string Err;
				if (!Coerce(Field, Attrs[K().Def], Field.Def, Err))
				{
					throw FError("default of field '" + Model->NameS + "." + FnameS + "': " + Err);
				}
				Field.bHasDefault = true;
			}
			Field.Slot = static_cast<uint32_t>(Model->Fields.size());
			Model->FieldIndex[Fname] = Field.Slot;
			Model->Fields.push_back(std::move(Field));
		}

		// When each record was created and last changed, and by which user, is kept for every model, as in Odoo.
		Model->CreateDateSlot = Model->WriteDateSlot = Model->CreateUidSlot = Model->WriteUidSlot = Model->ActiveSlot = -1;
		if (!Model->bAbstract && Model->bLogAccess)
		{
			const auto Magic = [&](st_name Name, uint32_t Type, st_name Comodel, const char* Label)
			{
				if (Model->Find(Name) < 0)
				{
					FField Field;
					Field.Name = Name;
					Field.Type = Type;
					Field.Comodel = Comodel;
					Field.Ondelete = Comodel ? ST_OD_SET_NULL : 0; // a user who goes leaves the records they made
					Field.Column = NameToText(Name);
					Field.Label = Label;
					Field.Flags = ST_FF_STORED | ST_FF_READONLY;
					Field.bCopy = false;
					Field.Apps = {"base"};
					Field.Slot = static_cast<uint32_t>(Model->Fields.size());
					Model->FieldIndex[Name] = Field.Slot;
					Model->Fields.push_back(std::move(Field));
				}
				const FField& Found = Model->Fields[static_cast<size_t>(Model->Find(Name))];
				return Found.Type == Type && Found.Comodel == Comodel && Found.Stored() && !Found.Computed() ? static_cast<int>(Found.Slot) : -1;
			};
			Model->CreateDateSlot = Magic(K().CreateDate, ST_F_DATETIME, 0, "Created on");
			Model->WriteDateSlot = Magic(K().WriteDate, ST_F_DATETIME, 0, "Last Updated on");
			if (Get(K().ResUsers))
			{ // base declares the users, and every registry has base; without them there would be no one to name
				Model->CreateUidSlot = Magic(K().CreateUid, ST_F_MANY2ONE, K().ResUsers, "Created by");
				Model->WriteUidSlot = Magic(K().WriteUid, ST_F_MANY2ONE, K().ResUsers, "Last Updated by");
			}
		}
		if (const int Active = Model->Find(K().Active); Active >= 0 && Model->Fields[static_cast<size_t>(Active)].Type == ST_F_BOOL && Model->Fields[static_cast<size_t>(Active)].Stored())
		{
			Model->ActiveSlot = Active; // records with it off are archived: searches leave them out
		}

		// Delegation: expose the parent's fields, stored on the linked parent record.
		if (!Model->bAbstract)
		{
			for (const auto& [Parent, Link] : Model->Delegates)
			{
				int Li = Model->Find(Link);
				if (Li < 0 || Model->Fields[static_cast<size_t>(Li)].Type != ST_F_MANY2ONE)
				{
					throw FError("model '" + Model->NameS + "' delegates to '" + NameToText(Parent) + "' through '" + NameToText(Link) +
					             "', but has no many2one field with that name");
				}
				Model->Fields[static_cast<size_t>(Li)].Flags |= ST_FF_REQUIRED;
				FModelClass* Pc = Get(Parent);
				if (!Pc)
				{
					throw FError("model '" + Model->NameS + "' delegates to unknown model '" + NameToText(Parent) + "'");
				}
				SetupFields(Pc);
				for (const FField& Pf : Pc->Fields)
				{
					if (Model->Find(Pf.Name) >= 0)
					{
						continue; // redefined locally
					}
					FField Field = Pf;
					Field.Slot = static_cast<uint32_t>(Model->Fields.size());
					Field.Flags = ST_FF_INDIRECT | (Pf.Flags & (ST_FF_READONLY | ST_FF_SECRET));
					Field.Watchers.clear();
					Field.Mirrors.clear();
					Field.bInherited = true;
					Field.ViaLink = Link;
					Field.ParentModel = Parent;
					Field.bHasDefault = false;
					Model->FieldIndex[Field.Name] = Field.Slot;
					Model->Fields.push_back(std::move(Field));
				}
			}
		}

		Model->Defaults.assign(Model->Fields.size(), FVal{});
		Model->ReadBefore = std::make_unique<std::atomic<bool>[]>(Model->Fields.size());
		Model->MonetarySlots.clear();
		for (const FField& Field : Model->Fields)
		{
			if (Field.bHasDefault)
			{
				Model->Defaults[Field.Slot] = Field.Def;
			}
			if (Field.Type == ST_F_MONETARY && !Field.bInherited && !Field.Computed() && Model->Find(Field.CurrencyName) >= 0)
			{
				Model->MonetarySlots.push_back(Field.Slot);
			}
			if (!Field.ContextKeys.empty() && (!Field.Computed() || Field.Stored()))
			{
				throw FError("field '" + Model->NameS + "." + NameToText(Field.Name) + "': DependsContext() belongs on a computed field that is not stored");
			}
		}

		if (Model->RecName && Model->Find(Model->RecName) < 0)
		{
			throw FError("model '" + Model->NameS + "' names '" + NameToText(Model->RecName) + "' as its record name, but has no such field");
		}
		if (!Model->RecName && Model->Find(K().Name) >= 0)
		{
			Model->RecName = K().Name;
		}
		Model->Order = ParseOrder(Model, Model->OrderSpec);

		Model->bFieldsBusy = false;
		Model->bFieldsDone = true;
	}

	// A related field takes the type of the field its path ends at. That field may
	// be on any model, and may itself be related, so this runs once every model has
	// its fields, and goes round until nothing is left to settle.
	void FRegistry::ResolveRelated()
	{
		for (;;)
		{
			bool bProgress = false;
			std::string Waiting;
			for (auto& Up : Models)
			{
				FModelClass* Model = Up.get();
				for (FField& Field : Model->Fields)
				{
					if (Field.Type != ST_F_RELATED)
					{
						continue;
					}
					const std::string Where = "field '" + Model->NameS + "." + NameToText(Field.Name) + "'";
					const FField* End = nullptr;
					if (Field.bInherited)
					{ // a copy of a delegated parent's field
						FModelClass* Pm = Get(Field.ParentModel);
						End = &Pm->Fields[static_cast<size_t>(Pm->Find(Field.Name))];
					}
					else
					{
						FModelClass* Cur = Model;
						for (size_t Index = 0; Index < Field.Related.size(); ++Index)
						{
							const int Fi = Cur->Find(Field.Related[Index]);
							if (Fi < 0)
							{
								throw FError(Where + " reads '" + NameToText(Field.Related[Index]) + "', but model '" + Cur->NameS + "' has no such field");
							}
							const FField& Other = Cur->Fields[static_cast<size_t>(Fi)];
							End = &Other;
							if (Other.Type == ST_F_RELATED || Index + 1 == Field.Related.size())
							{
								break;
							}
							if (Other.Type != ST_F_MANY2ONE)
							{
								throw FError(Where + " goes through '" + Cur->NameS + "." + NameToText(Other.Name) + "', which is not a many2one link");
							}
							Cur = Get(Other.Comodel);
							if (!Cur)
							{
								throw FError(Where + " goes through model '" + NameToText(Other.Comodel) + "', which no installed app defines");
							}
						}
					}
					if (!End || End->Type == ST_F_RELATED)
					{
						Waiting = Where;
						continue;
					}
					if (IsMany(End->Type))
					{
						throw FError(Where + " ends at a list of records, which a related field cannot hold");
					}
					Field.Type = End->Type;
					Field.Comodel = End->Comodel;
					Field.Selection = End->Selection;
					Field.Flags |= End->Flags & ST_FF_SECRET; // a secret read through a link is as secret
					if (Field.Groups.empty())
					{
						Field.Groups = End->Groups; // and a field kept for some roles is kept for them here too
					}
					bProgress = true;
				}
			}
			if (Waiting.empty())
			{
				return;
			}
			if (!bProgress)
			{
				throw FError(Waiting + " is a related field that, through other related fields, reads itself");
			}
		}
	}

	void FRegistry::FinishFields(FModelClass* Model)
	{
		// Hash table apps use to turn a field name id into a slot.
		size_t Cap = 8;
		while (Cap < Model->Fields.size() * 2)
		{
			Cap *= 2;
		}
		Model->Ftab.assign(Cap, st_field_slot{});
		for (const FField& Field : Model->Fields)
		{
			uint32_t Index = st_slot_hash(Field.Name) & static_cast<uint32_t>(Cap - 1);
			while (Model->Ftab[Index].name)
			{
				Index = (Index + 1) & static_cast<uint32_t>(Cap - 1);
			}
			Model->Ftab[Index] = st_field_slot{Field.Name, Field.Slot, Field.Type, Field.Flags};
		}
	}

	// Works out, for every computed field, which changes anywhere mean it has to be
	// computed again, and leaves a note (a trigger) on each field it depends on.
	// The rules each model's records must keep, from every definition of the model.
	void FRegistry::SetupConstraints()
	{
		const uint64_t ReturnsNothing = Detail::Signature<void>();
		for (auto& Up : Models)
		{
			FModelClass* Model = Up.get();
			Model->Rules.clear();
			Model->Checks.clear();
			Model->Onchanges.clear();
			if (Model->bAbstract)
			{
				continue;
			}
			const auto OwnColumn = [&](st_name Name, const std::string& Rule) -> const FField&
			{
				const int Index = Model->Find(Name);
				if (Index < 0)
				{
					throw FError("rule '" + Rule + "' of model '" + Model->NameS + "' names the field '" + NameToText(Name) + "', which the model does not have");
				}
				const FField& Field = Model->Fields[static_cast<size_t>(Index)];
				if (Field.bInherited || !Field.Stored() || IsMany(Field.Type))
				{
					throw FError("rule '" + Rule + "' of model '" + Model->NameS + "' names the field '" + NameToText(Name) + "', which is not stored with the record");
				}
				return Field;
			};
			for (auto Def = Model->Defs.rbegin(); Def != Model->Defs.rend(); ++Def)
			{
				for (const FConstraintDef& Declared : (*Def)->Constraints)
				{
					const std::string RuleName = NameToText(Declared.Name);
					if (Declared.Kind == ST_C_METHOD || Declared.Kind == ST_C_ONCHANGE)
					{
						std::vector<FModelClass::FCheck>& List = Declared.Kind == ST_C_METHOD ? Model->Checks : Model->Onchanges;
						FModelClass::FCheck Check;
						Check.Method = MethodFind(Declared.Name);
						if (!Check.Method || Check.Method >= Model->Chains.size() || Model->Chains[Check.Method].len == 0)
						{
							throw FError("model '" + Model->NameS + "' is checked by method '" + RuleName + "', which it does not have");
						}
						if (MethodSig(Check.Method) != ReturnsNothing)
						{
							throw FError("model '" + Model->NameS + "' is checked by method '" + RuleName + "', which has to take and return nothing");
						}
						for (st_name Name : Declared.Fields)
						{
							const int Index = Model->Find(Name);
							if (Index < 0)
							{
								throw FError("method '" + RuleName + "' checks the field '" + NameToText(Name) + "', which model '" + Model->NameS + "' does not have");
							}
							Check.Slots.push_back(static_cast<uint32_t>(Index));
						}
						bool bKnown = false;
						for (FModelClass::FCheck& Existing : List)
						{
							if (Existing.Method == Check.Method)
							{ // declared again by another app: it watches those fields as well
								Existing.Slots.insert(Existing.Slots.end(), Check.Slots.begin(), Check.Slots.end());
								bKnown = true;
							}
						}
						if (!bKnown)
						{
							List.push_back(std::move(Check));
						}
						continue;
					}
					FModelClass::FRule Rule;
					Rule.Store.Name = Model->Table + "_" + RuleName;
					if (Rule.Store.Name.size() > 63)
					{
						Rule.Store.Name.resize(63); // PostgreSQL's limit for a name
					}
					Rule.Message = Declared.Message.empty() ? "a rule of " + Model->Description + " (" + RuleName + ") does not allow this" : Declared.Message;
					if (Declared.Kind == ST_C_UNIQUE)
					{
						if (Declared.Fields.empty())
						{
							throw FError("rule '" + RuleName + "' of model '" + Model->NameS + "' names no fields");
						}
						for (st_name Name : Declared.Fields)
						{
							Rule.Store.Unique.push_back(OwnColumn(Name, RuleName).Column);
						}
					}
					else
					{
						const std::vector<st_term> Terms = TermsOf(Declared.Check);
						for (const st_term& Term : Terms)
						{
							if (Term.op < ST_AND)
							{
								if (NameToText(Term.field).find('.') != std::string::npos)
								{
									throw FError("rule '" + RuleName + "' of model '" + Model->NameS + "' can only look at the record's own fields");
								}
								OwnColumn(Term.field, RuleName);
							}
						}
						Rule.Store.Check = StoreTerms(Model, st_domain{Terms.data(), static_cast<uint32_t>(Terms.size()), 0, 0, 0, nullptr});
					}
					bool bKnown = false;
					for (FModelClass::FRule& Existing : Model->Rules)
					{
						if (Existing.Store.Name == Rule.Store.Name)
						{ // a later definition replaces the rule
							Existing = Rule;
							bKnown = true;
						}
					}
					if (!bKnown)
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
			st_term Term{Condition.Field, Condition.Op, Condition.Value.View()};
			const bool bList = Condition.Op == ST_IN || Condition.Op == ST_NOT_IN;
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
		static const std::set<std::string> AccessTables = {"res.users", "res.company", "res.groups", "ir.model.access", "ir.rule", "ir.model", "ir.model.data"};
		static const std::map<std::string, std::vector<const char*>> Counted = {{"res.users", {"active", "partner_id", "company_id", "company_ids", "group_ids"}},
		                                                                        {"res.company", {"user_ids", "parent_id"}}}; // who works in it (the same links as a user's company_ids); whose settings a branch uses
		std::map<std::string, std::string> Taken;                                                                            // external id -> the model that declares it
		for (auto& Up : Models)
		{
			FModelClass* Model = Up.get();
			Model->bAccessTable = AccessTables.count(Model->NameS) != 0;
			Model->AccessSlots.clear();
			const auto Of = Counted.find(Model->NameS);
			for (const char* Name : Of == Counted.end() ? std::vector<const char*>() : Of->second)
			{
				if (const int Slot = Model->Find(MakePermanentName(Name)); Slot >= 0)
				{
					Model->AccessSlots.push_back(static_cast<uint32_t>(Slot));
				}
			}
			Model->RecordRules.clear();
			for (const FModelDef* Def : Model->Defs)
			{
				if (Def->Name != Model->Name || Def->RecordRules.empty())
				{
					continue;
				}
				const std::string App = Def->App ? Def->App->Name : std::string("?");
				for (const FRecordRuleDef& Rule : Def->RecordRules)
				{
					const std::string Key = NameToText(Rule.Key);
					const std::string Id = App + "." + Key;
					const std::string Where = "record rule '" + Id + "' of model '" + Model->NameS + "'";
					if (Key.empty() || Key.find('.') != std::string::npos)
					{
						throw FError("a record rule of model '" + Model->NameS + "' (app '" + App + "') is named '" + Key + "': a rule's key is its external id without the app, with no dot");
					}
					if (const auto [It, bNew] = Taken.emplace(Id, Model->NameS); !bNew)
					{
						throw FError(Where + " is declared twice (also on '" + It->second + "'): each rule of an app needs a key of its own");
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
						if (Condition.Op == ST_WITH_ARCHIVED)
						{
							throw FError(Where + " asks for archived records: a rule only narrows what a search finds");
						}
						if (Condition.Value.Type != ST_ENVREF)
						{
							continue;
						}
						const int64_t Which = Condition.Value.IntValue;
						const bool bList = Condition.Op == ST_IN || Condition.Op == ST_NOT_IN || Condition.Op == ST_PARENT_OF;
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
							Condition.Op = ST_IN; // parent_of is worked out when the rule is used (Compiled)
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

	void FRegistry::SetupComputed()
	{
		using FKey = std::pair<FModelClass*, uint32_t>;
		std::map<FKey, std::vector<FKey>> Uses; // a computed field -> the computed fields it reads
		const uint64_t ReturnsNothing = Detail::Signature<void>();
		auto Note = [](std::vector<FField::FTrigger>& List, FField::FTrigger Trigger)
		{
			for (FField::FTrigger& Existing : List)
			{
				if (Existing.Target == Trigger.Target && Existing.Slot == Trigger.Slot && Existing.Path == Trigger.Path)
				{
					Existing.bBoth = Existing.bBoth || Trigger.bBoth;
					return;
				}
			}
			List.push_back(std::move(Trigger));
		};
		for (auto& Up : Models)
		{
			Up->GoneTriggers.clear();
			Up->ComputedSlots.clear();
		}
		ContextDependents.clear();

		for (auto& Up : Models)
		{
			FModelClass* Model = Up.get();
			if (Model->bAbstract)
			{
				continue;
			}
			for (FField& Field : Model->Fields)
			{ // the columns of a board that a method gives
				if (Field.GroupExpand.empty() || Field.bInherited)
				{
					continue;
				}
				Field.GroupExpandId = MethodFind(MakePermanentName(Field.GroupExpand));
				const bool bThere = Field.GroupExpandId && Field.GroupExpandId < Model->Chains.size() && Model->Chains[Field.GroupExpandId].len > 0; // untested (without "Field.GroupExpandId"; without "Field.GroupExpandId < Model->Chains.size()"; < as <=; > as >=): a name that is no method has the number 0, whose chain is empty; every number has a chain
				if (Field.Type != ST_F_MANY2ONE || !bThere || MethodSig(Field.GroupExpandId) != Strata::Detail::Signature<FRecordset, FDomain>())
				{
					throw FError("field '" + Model->NameS + "." + NameToText(Field.Name) + "' takes a board's columns from '" + Field.GroupExpand +
					             "': it has to be a link to one record, and the method one of '" + Model->NameS + "' that takes conditions and gives records");
				}
			}
			for (FField& Field : Model->Fields)
			{ // a default that a method gives
				if (Field.DefaultMethod.empty() || Field.bInherited)
				{
					continue;
				}
				const std::string Where = "field '" + Model->NameS + "." + NameToText(Field.Name) + "'";
				Field.DefaultMethodId = MethodFind(MakePermanentName(Field.DefaultMethod));
				if (!Field.DefaultMethodId || Field.DefaultMethodId >= Model->Chains.size() || Model->Chains[Field.DefaultMethodId].len == 0)
				{
					throw FError(Where + " takes its default from method '" + Field.DefaultMethod + "', which model '" + Model->NameS + "' does not have");
				}
				if (MethodSig(Field.DefaultMethodId) >> 4 != 0)
				{
					throw FError(Where + " takes its default from method '" + Field.DefaultMethod + "', which has to take no arguments");
				}
				if (Field.Computed() || IsMany(Field.Type))
				{
					throw FError(Where + " cannot have a default: it is computed or lists records");
				}
			}
			for (uint32_t Slot = 0; Slot < Model->Fields.size(); ++Slot)
			{
				FField& Field = Model->Fields[Slot];
				if (!Field.Computed() || Field.bInherited)
				{
					continue;
				}
				const std::string Where = "field '" + Model->NameS + "." + NameToText(Field.Name) + "'";
				Model->ComputedSlots.push_back(Slot);
				for (st_name Key : Field.ContextKeys)
				{
					ContextDependents[Key].emplace_back(Model, Slot);
				}
				if (Field.Related.empty())
				{
					Field.Compute = MethodFind(MakePermanentName(Field.ComputeName));
					if (!Field.Compute || Field.Compute >= Model->Chains.size() || Model->Chains[Field.Compute].len == 0)
					{
						throw FError(Where + " is computed by method '" + Field.ComputeName + "', which model '" + Model->NameS + "' does not have");
					}
					if (MethodSig(Field.Compute) != ReturnsNothing)
					{
						throw FError(Where + " is computed by method '" + Field.ComputeName + "', which has to be declared as TMethod<void()>");
					}
					if (!Field.InverseName.empty())
					{
						Field.InverseId = MethodFind(MakePermanentName(Field.InverseName));
						if (!Field.InverseId || Field.InverseId >= Model->Chains.size() || Model->Chains[Field.InverseId].len == 0)
						{
							throw FError(Where + " is set through method '" + Field.InverseName + "', which model '" + Model->NameS + "' does not have");
						}
						if (MethodSig(Field.InverseId) != ReturnsNothing)
						{
							throw FError(Where + " is set through method '" + Field.InverseName + "', which has to take and return nothing");
						}
					}
				}
				for (const std::string& Path : Field.Depends)
				{
					// The fields the path goes through. One that is kept on a delegated
					// parent is reached through the link to that parent first.
					struct FStep
					{
						FModelClass* On;
						uint32_t Slot;
					};
					std::vector<FStep> Steps;
					const std::vector<std::string> Names = Split(Path, '.');
					FModelClass* Cur = Model;
					for (size_t Index = 0; Index < Names.size(); ++Index)
					{
						const st_name Name = MakePermanentName(Names[Index]);
						int Fi = Cur->Find(Name);
						if (Fi < 0)
						{
							throw FError(Where + " depends on '" + Path + "', but model '" + Cur->NameS + "' has no field '" + Names[Index] + "'");
						}
						while (Cur->Fields[static_cast<size_t>(Fi)].bInherited)
						{
							const FField& Other = Cur->Fields[static_cast<size_t>(Fi)];
							Steps.push_back({Cur, static_cast<uint32_t>(Cur->Find(Other.ViaLink))});
							Cur = Get(Other.ParentModel);
							Fi = Cur->Find(Name);
						}
						const FField& Other = Cur->Fields[static_cast<size_t>(Fi)];
						Steps.push_back({Cur, Other.Slot});
						if (Index + 1 == Names.size())
						{
							break;
						}
						const std::string Link = "'" + Cur->NameS + "." + Names[Index] + "'";
						if (Other.Type != ST_F_MANY2ONE && !IsMany(Other.Type))
						{
							throw FError(Where + " depends on '" + Path + "', but " + Link + " does not refer to other records");
						}
						if (Other.Type == ST_F_MANY2ONE && !Other.Stored())
						{
							throw FError(Where + " depends on '" + Path + "', which goes through " + Link +
							             "; that link is not stored, so changes behind it cannot be followed");
						}
						Cur = Get(Other.Comodel);
						if (!Cur)
						{
							throw FError(Where + " depends on '" + Path + "', but " + Link + " refers to a model that no installed app defines");
						}
					}
					std::string Before; // the path up to, not including, the step in hand
					for (const FStep& Step : Steps)
					{
						FField& OtherField = Step.On->Fields[Step.Slot];
						const std::string Through = Before.empty() ? NameToText(OtherField.Name) : Before + "." + NameToText(OtherField.Name);
						if (OtherField.Computed())
						{
							Uses[{Model, Slot}].push_back({Step.On, Step.Slot});
						}
						if (OtherField.Type == ST_F_ONE2MANY)
						{
							// The list changes when a record on the other side is pointed here or away.
							Note(OtherField.Co->Fields[static_cast<size_t>(OtherField.Co->Find(OtherField.Inverse))].Triggers, {Model, Slot, Through, true});
						}
						else
						{
							Note(OtherField.Triggers, {Model, Slot, Before, false});
							if (OtherField.Type == ST_F_MANY2MANY)
							{ // the same links can be changed from the other side, or go with a deleted record
								for (const auto& [Other, OtherSlot] : OtherField.Mirrors)
								{
									Note(Other->Fields[OtherSlot].Triggers, {Model, Slot, Through, true});
								}
								Note(OtherField.Co->GoneTriggers, {Model, Slot, Through, true});
							}
						}
						Before = Through;
					}
				}
			}
		}

		std::map<FKey, int> Seen; // 1 = being looked at, 2 = fine
		std::function<void(const FKey&)> Visit = [&](const FKey& Key)
		{
			if (Seen[Key] == 2)
			{
				return;
			}
			if (Seen[Key] == 1)
			{
				throw FError("computed field '" + Key.first->NameS + "." + NameToText(Key.first->Fields[Key.second].Name) +
				             "' depends on itself, directly or through other computed fields");
			}
			Seen[Key] = 1;
			const std::vector<FKey> Reads = Uses[Key];
			for (const FKey& Read : Reads)
			{
				Visit(Read);
			}
			Seen[Key] = 2;
		};
		for (auto& Up : Models)
		{
			for (uint32_t Slot : Up->ComputedSlots)
			{
				Visit({Up.get(), Slot});
			}
		}

		for (auto& Up : Models)
		{
			Up->bReacts = !Up->GoneTriggers.empty();
			for (const FField& Field : Up->Fields)
			{
				Up->bReacts = Up->bReacts || !Field.Triggers.empty();
			}
		}
	}

	std::string OrderColumn(const FModelClass* Model, st_name Field)
	{
		std::string Name = NameToText(Field);
		if (Name == "id")
		{
			return Name;
		}
		const int Index = Model->Find(Field);
		if (Index < 0)
		{
			throw FError(NoSuchField(Model, Name) + " to order by");
		}
		const FField& Found = Model->Fields[static_cast<size_t>(Index)];
		const std::string Where = "'" + Model->NameS + "." + Name + "'";
		if (IsMany(Found.Type))
		{
			throw FError("records cannot be ordered by " + Where + ": it lists records");
		}
		if (Found.Type == ST_F_MANY2ONE)
		{
			throw FError("ordering by " + Where + " is not supported yet: it is a link to another record");
		}
		if (Found.bInherited || !Found.Stored())
		{
			throw FError("records cannot be ordered by " + Where + ": it is not stored with the record");
		}
		return Found.Column;
	}

	std::vector<FStoreOrder> ParseOrder(const FModelClass* Model, std::string_view Spec)
	{
		std::vector<FStoreOrder> Order;
		while (!Spec.empty())
		{
			const size_t Comma = Spec.find(',');
			std::string Part(Spec.substr(0, Comma));
			Spec = Comma == std::string_view::npos ? std::string_view() : Spec.substr(Comma + 1);
			std::vector<std::string> Words;
			std::string Word;
			for (char Ch : Part + " ")
			{
				if (Ch != ' ')
				{
					Word += Ch;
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
				throw FError("the order of model '" + Model->NameS + "' is written like \"name desc, id\"; '" + Part + "' is not understood");
			}
			Order.push_back({OrderColumn(Model, MakePermanentName(Words[0])), Direction == "desc"});
		}
		return Order;
	}

} // namespace Strata::Core
