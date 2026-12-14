// What each field of a model class is, put together from every definition of it: its type, its options, the
// fields every model has, and those of the parent models it delegates to.
#include "RegistryParts.h"

namespace Strata::Core
{

	namespace
	{

		std::vector<std::pair<std::string, std::string>> DecodeSelection(const std::string& Text)
		{
			std::vector<std::pair<std::string, std::string>> Out;
			size_t FoundAt = 0;
			while (FoundAt <= Text.size())
			{
				size_t LineEnd = Text.find('\n', FoundAt);
				std::string Line = Text.substr(FoundAt, LineEnd == std::string::npos ? std::string::npos : LineEnd - FoundAt);
				size_t EqualsAt = Line.find('=');
				if (!Line.empty())
				{
					Out.emplace_back(Line.substr(0, EqualsAt), EqualsAt == std::string::npos ? Line : Line.substr(EqualsAt + 1));
				}
				if (LineEnd == std::string::npos)
				{
					break;
				}
				FoundAt = LineEnd + 1;
			}
			return Out;
		}

		std::string TitleFromName(std::string Text)
		{
			if (Text.size() > 3 && Text.compare(Text.size() - 3, 3, "_id") == 0)
			{
				Text.resize(Text.size() - 3);
			}
			bool bUp = true;
			for (char& Character : Text)
			{
				if (Character == '_')
				{
					Character = ' ';
					bUp = true;
				}
				else if (bUp)
				{
					Character = static_cast<char>(std::toupper(static_cast<unsigned char>(Character)));
					bUp = false;
				}
			}
			return Text;
		}

		// Every definition of a field's name, the oldest first.
		struct FPiece
		{
			const FModelDef* Definition;
			const FFieldDef* FieldDefinition;
		};

		// Reads one field out of its definitions. The steps run in the order Read() has them: each may lean on the ones before.
		struct FFieldReader
		{
			FModelClass* Model;
			FField Field;
			std::string Where; // "field 'sale.order.name'", as errors start
			uint32_t Type = ST_F_KEEP;
			std::map<st_name, FVal> Attributes;

			FFieldReader(FModelClass* Owner, st_name Name)
				: Model(Owner), Where("field '" + Owner->NameText + "." + NameToText(Name) + "'")
			{
				Field.Name = Name;
			}
			bool Has(st_name Key) const
			{
				return Attributes.count(Key) != 0;
			}
			const FVal& Given(st_name Key) const
			{
				static const FVal Nothing;
				const auto Found = Attributes.find(Key);
				return Found == Attributes.end() ? Nothing : Found->second;
			}
			const std::string& Text(st_name Key) const
			{
				return Given(Key).StringValue;
			}
			int64_t Number(st_name Key) const
			{
				return Given(Key).IntValue;
			}
			bool On(st_name Key) const
			{
				return IsTrue(Given(Key));
			}

			void Read(const std::vector<FPiece>& Pieces)
			{
				for (const FPiece& Piece : Pieces)
				{
					Merge(Piece);
				}
				if (Type == ST_F_KEEP)
				{
					throw FError("app '" + Field.Apps.back() + "' overrides " + Where + ", but no installed app defines it");
				}
				Field.Type = Type;
				Field.Column = NameToText(Field.Name);
				ReadFlags();
				ReadSettings();
				ReadLinks();
				ReadRelationColumns();
				ReadLimits();
				ReadOptions();
				ReadPaths();
				if (!Field.ComputeName.empty() || !Field.Related.empty())
				{
					ReadComputed();
				}
				else if (!Field.Depends.empty())
				{
					throw FError(Where + " has depends() but no compute method");
				}
				if (IsMany(Type))
				{
					Field.Flags &= ST_FF_COMPUTED | ST_FF_READONLY | ST_FF_SECRET; // no column of its own, and an empty list is always allowed
				}
				ReadDefault();
			}

			void AddChoices(const std::string& Choices)
			{
				for (const auto& NameAndValue : DecodeSelection(Choices))
				{
					const auto Hit = std::find_if(Field.Selection.begin(), Field.Selection.end(), [&](const auto& Choice)
					{ return Choice.first == NameAndValue.first; });
					if (Hit != Field.Selection.end())
					{
						Hit->second = NameAndValue.second;
					}
					else
					{
						Field.Selection.push_back(NameAndValue);
					}
				}
			}
			// Takes what one definition says: over what the older ones said, unless it makes the field another type.
			void Merge(const FPiece& Piece)
			{
				if (Piece.FieldDefinition->Type != ST_F_KEEP)
				{
					if (Type != ST_F_KEEP && Type != Piece.FieldDefinition->Type)
					{ // incompatible redefinition: start over
						Attributes.clear();
						Field.Selection.clear();
					}
					Type = Piece.FieldDefinition->Type;
				}
				for (const auto& [Key, Value] : Piece.FieldDefinition->Attributes)
				{
					if (Key == AttributeNames().Selection)
					{
						Field.Selection = DecodeSelection(Value.StringValue);
					}
					else if (Key == AttributeNames().SelectionAdd)
					{
						AddChoices(Value.StringValue);
					}
					else
					{
						Attributes[Key] = Value;
					}
				}
				const std::string App = Piece.Definition->App ? Piece.Definition->App->Name : "?";
				if (std::find(Field.Apps.begin(), Field.Apps.end(), App) == Field.Apps.end())
				{
					Field.Apps.push_back(App);
				}
			}
			void ReadFlags()
			{
				Field.Flags = !Has(AttributeNames().Store) || On(AttributeNames().Store) ? ST_FF_STORED : 0;
				const std::pair<st_name, uint32_t> Switches[] = {{AttributeNames().Required, ST_FF_REQUIRED}, {AttributeNames().Readonly, ST_FF_READONLY}, {AttributeNames().Secret, ST_FF_SECRET}};
				for (const auto& [Key, Flag] : Switches)
				{
					Field.Flags |= On(Key) ? Flag : 0;
				}
				for (const auto& [Key, Value] : Attributes)
				{
					if (IsTrue(Value))
					{
						Field.Marks.push_back(Key);
					}
				}
				Field.bCheckCompany = On(AttributeNames().CheckCompany);
			}
			void ReadSettings()
			{
				Field.bForDatabase = On(AttributeNames().ForDatabase);
				Field.Replaces = Text(AttributeNames().Replaces);
				Field.ImpliedGroup = Text(AttributeNames().ImpliedGroup);
				Field.Groups = Split(Text(AttributeNames().Groups), ','); // "sale.group_sale_manager,base.group_system": the roles that see the field
				Field.Label = Has(AttributeNames().Label) ? Text(AttributeNames().Label) : TitleFromName(NameToText(Field.Name));
				Field.Help = Text(AttributeNames().Help);
			}
			void ReadLinks()
			{
				if (Has(AttributeNames().Comodel))
				{
					const std::string& Named = Text(AttributeNames().Comodel);
					Field.Comodel = MakePermanentName(Has(AttributeNames().OwnTable) && !Model->bAbstract ? OwnTableOf(Model, Named) : Named);
				}
				if (Has(AttributeNames().Inverse))
				{
					Field.Inverse = MakePermanentName(Text(AttributeNames().Inverse));
				}
				if (Has(AttributeNames().Relation))
				{
					Field.RelationTableName = Text(AttributeNames().Relation);
					if (const size_t At = Field.RelationTableName.find('%'); At != std::string::npos)
					{ // a mixin's links: a table for each model that takes it
						Field.RelationTableName.replace(At, 1, Model->Table);
					}
				}
			}
			// Odoo's column1 and column2: on a many2many that names its table, both named, and different.
			void ReadRelationColumns()
			{
				if (!Has(AttributeNames().Column1) && !Has(AttributeNames().Column2))
				{
					return;
				}
				Field.RelationColumn1 = Text(AttributeNames().Column1);
				Field.RelationColumn2 = Text(AttributeNames().Column2);
				const auto Refuse = [&](const std::string& Why)
				{ throw FError(Where + " " + Why + ": Relation(\"table\", \"column1\", \"column2\")"); };
				if (Type != ST_F_MANY2MANY)
				{
					Refuse("names relation table columns, which only a many2many has");
				}
				if (Field.RelationTableName.empty())
				{
					Refuse("names the columns of its relation table but not the table");
				}
				if (Field.RelationColumn1.empty() || Field.RelationColumn2.empty())
				{
					Refuse("names one column of its relation table; a many2many names both of its columns");
				}
				if (Field.RelationColumn1 == Field.RelationColumn2)
				{
					Refuse("names the same column twice; the two columns of a relation table are two different ones");
				}
			}
			void ReadLimits()
			{
				if (Has(AttributeNames().Ondelete))
				{
					Field.Ondelete = static_cast<uint32_t>(Number(AttributeNames().Ondelete));
					if (Type != ST_F_MANY2ONE || Field.Ondelete < ST_OD_SET_NULL || Field.Ondelete > ST_OD_CASCADE)
					{
						throw FError(Where + ": on_delete takes SetNull, Restrict or Cascade, on a many2one field");
					}
				}
				if (Has(AttributeNames().Digits))
				{
					Field.Digits = static_cast<int>(Number(AttributeNames().Digits));
					if (Type != ST_F_FLOAT || Field.Digits < 0 || Field.Digits > 15)
					{
						throw FError(Where + ": Digits() takes 0 to 15 decimals, on a Float field");
					}
				}
				if (Has(AttributeNames().Size))
				{
					if (Type != ST_F_CHAR || Number(AttributeNames().Size) < 1)
					{
						throw FError(Where + ": Size() takes a number of characters, on a Char field");
					}
					Field.Size = static_cast<uint32_t>(Number(AttributeNames().Size));
				}
			}
			void ReadOptions()
			{
				if (Type == ST_F_REFERENCE && Field.Selection.empty())
				{
					throw FError(Where + " names no models it may link to");
				}
				Field.bIndex = On(AttributeNames().Index);
				Field.bTextIndex = On(AttributeNames().TextIndex);
				if (Field.bTextIndex && Type != ST_F_CHAR && Type != ST_F_TEXT)
				{
					throw FError(Where + ": TextIndex() is for a Char or a Text");
				}
				Field.bCopy = Has(AttributeNames().Copy) ? On(AttributeNames().Copy) : Type != ST_F_ONE2MANY; // lines are copied only when asked, as in Odoo
				Field.ContextDefault = MakePermanentName("default_" + NameToText(Field.Name));
				if (Has(AttributeNames().Domain))
				{
					Field.Domain = Text(AttributeNames().Domain);
				}
				if (Has(AttributeNames().DefaultMethod))
				{
					Field.DefaultMethod = Text(AttributeNames().DefaultMethod);
				}
				Field.GroupExpand = Text(AttributeNames().GroupExpand);
				Field.SearchMethod = Text(AttributeNames().SearchMethod);
				Field.Formerly = Split(Text(AttributeNames().RenamedFrom), ',');
				if (Type == ST_F_MONETARY)
				{
					Field.CurrencyField = Has(AttributeNames().CurrencyField) ? Text(AttributeNames().CurrencyField) : "currency_id";
					Field.CurrencyName = MakePermanentName(Field.CurrencyField);
				}
				else if (Has(AttributeNames().CurrencyField))
				{
					throw FError(Where + ": CurrencyField() belongs on a Monetary field");
				}
			}
			// What the field is worked out from, and by what.
			void ReadPaths()
			{
				if (Has(AttributeNames().DependsContext))
				{
					for (const std::string& Key : Split(Text(AttributeNames().DependsContext), ','))
					{
						Field.ContextKeys.push_back(MakePermanentName(Key));
					}
				}
				if (Has(AttributeNames().Related))
				{
					for (const std::string& Step : Split(Text(AttributeNames().Related), '.'))
					{
						Field.Related.push_back(MakePermanentName(Step));
					}
					Field.Depends = {Text(AttributeNames().Related)};
				}
				if ((Type == ST_F_RELATED) != !Field.Related.empty())
				{
					throw FError(Where + ": a related field is declared with Related(\"link.field\")");
				}
				if (Has(AttributeNames().Compute))
				{
					Field.ComputeName = Text(AttributeNames().Compute);
				}
				if (Has(AttributeNames().Depends) && Field.Related.empty())
				{
					Field.Depends = Split(Text(AttributeNames().Depends), ',');
				}
				if (!Field.ComputeName.empty() && !Field.Related.empty())
				{
					throw FError(Where + " is a related field; it cannot have a compute method as well");
				}
				if (Has(AttributeNames().InverseMethod))
				{
					Field.InverseName = Text(AttributeNames().InverseMethod);
					if (Field.ComputeName.empty() || IsMany(Type))
					{
						throw FError(Where + ": Inverse() belongs on a computed field that holds one value");
					}
				}
			}
			void ReadComputed()
			{
				if (IsMany(Type) && On(AttributeNames().Store))
				{
					throw FError(Where + ": a computed list of records cannot be stored");
				}
				if (IsMany(Type) && !Field.Related.empty())
				{
					throw FError(Where + ": a related field cannot be a list of records");
				}
				// Such a field is only read, unless it has an inverse method or is declared with Readonly(false): then a
				// value set on a related field goes to the record it comes from, and one set on a stored field stays
				// until what the field is worked out from changes (Odoo's editable computed fields).
				const bool bEditable = Has(AttributeNames().Readonly) && !On(AttributeNames().Readonly);
				Field.bWriteThrough = bEditable && !Field.Related.empty();
				Field.bOverwritable = bEditable && Field.Related.empty() && Field.InverseName.empty() && On(AttributeNames().Store);
				const bool bTakesValues = Field.bWriteThrough || Field.bOverwritable || !Field.InverseName.empty();
				if ((Field.Flags & ST_FF_REQUIRED) && !bTakesValues)
				{ // one that can be set may be (Odoo's res.company.name): a value given to it must not be empty
					throw FError(Where + " is computed and cannot be set, so it cannot be required");
				}
				if (Has(AttributeNames().DefaultValue))
				{
					throw FError(Where + " is computed, so it cannot have a default");
				}
				Field.Flags |= ST_FF_COMPUTED | ST_FF_READONLY;
				if (bTakesValues)
				{
					Field.Flags &= ~static_cast<uint32_t>(ST_FF_READONLY);
				}
				if (!On(AttributeNames().Store))
				{
					Field.Flags &= ~static_cast<uint32_t>(ST_FF_STORED); // kept only when asked
				}
			}
			void ReadDefault()
			{
				if (Has(AttributeNames().DefaultValue))
				{
					std::string ErrorText;
					if (!ConvertToFieldType(Field, Given(AttributeNames().DefaultValue), Field.DefaultValue, ErrorText))
					{
						throw FError("default of " + Where + ": " + ErrorText);
					}
					Field.bHasDefault = true;
				}
			}
		};

		void AddField(FModelClass* Model, FField Field)
		{
			Field.Slot = static_cast<uint32_t>(Model->Fields.size());
			Model->FieldIndex[Field.Name] = Field.Slot;
			Model->Fields.push_back(std::move(Field));
		}

		// The fields that say when each record was created and last changed, and by which user: every model has them, as in Odoo.
		void AddLogFields(FModelClass* Model, bool bUsers)
		{
			Model->CreateDateSlot = Model->WriteDateSlot = Model->CreateUidSlot = Model->WriteUidSlot = -1;
			if (Model->bAbstract || !Model->bLogAccess)
			{
				return;
			}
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
					AddField(Model, std::move(Field));
				}
				const FField& Found = Model->Fields[static_cast<size_t>(Model->Find(Name))];
				return Found.Type == Type && Found.Comodel == Comodel && Found.Stored() && !Found.Computed() ? static_cast<int>(Found.Slot) : -1;
			};
			Model->CreateDateSlot = Magic(AttributeNames().CreateDate, ST_F_DATETIME, 0, "Created on");
			Model->WriteDateSlot = Magic(AttributeNames().WriteDate, ST_F_DATETIME, 0, "Last Updated on");
			if (bUsers)
			{ // base declares the users, and every registry has base; without them there would be no one to name
				Model->CreateUidSlot = Magic(AttributeNames().CreateUid, ST_F_MANY2ONE, AttributeNames().ResUsers, "Created by");
				Model->WriteUidSlot = Magic(AttributeNames().WriteUid, ST_F_MANY2ONE, AttributeNames().ResUsers, "Last Updated by");
			}
		}

		// What is known once the model has all its fields.
		void FinishModel(FModelClass* Model)
		{
			const int Active = Model->Find(AttributeNames().Active);
			const bool bArchives = Active >= 0 && Model->Fields[static_cast<size_t>(Active)].Type == ST_F_BOOL && Model->Fields[static_cast<size_t>(Active)].Stored();
			Model->ActiveSlot = bArchives ? Active : -1; // records with it off are archived: searches leave them out
			Model->Defaults.assign(Model->Fields.size(), FVal{});
			Model->ReadBefore = std::make_unique<std::atomic<bool>[]>(Model->Fields.size());
			Model->MonetarySlots.clear();
			for (const FField& Field : Model->Fields)
			{
				if (Field.bHasDefault)
				{
					Model->Defaults[Field.Slot] = Field.DefaultValue;
				}
				if (Field.Type == ST_F_MONETARY && !Field.bInherited && (!Field.Computed() || Field.bOverwritable) && Model->Find(Field.CurrencyName) >= 0)
				{
					Model->MonetarySlots.push_back(Field.Slot);
				}
				if (!Field.ContextKeys.empty() && (!Field.Computed() || Field.Stored()))
				{
					throw FError("field '" + Model->NameText + "." + NameToText(Field.Name) + "': DependsContext() belongs on a computed field that is not stored");
				}
			}

			if (Model->RecName && Model->Find(Model->RecName) < 0)
			{
				throw FError("model '" + Model->NameText + "' names '" + NameToText(Model->RecName) + "' as its record name, but has no such field");
			}
			if (!Model->RecName && Model->Find(AttributeNames().Name) >= 0)
			{
				Model->RecName = AttributeNames().Name;
			}
		}

	} // namespace

	void FRegistry::SetupFields(FModelClass* Model)
	{
		if (Model->bFieldsDone)
		{
			return;
		}
		if (Model->bFieldsBusy)
		{
			throw FError("model '" + Model->NameText + "' delegates to itself");
		}
		Model->bFieldsBusy = true;
		Model->Fields.clear();
		Model->FieldIndex.clear();

		std::vector<st_name> Order;
		std::unordered_map<st_name, std::vector<FPiece>> Pieces;
		for (auto Definition = Model->Defs.rbegin(); Definition != Model->Defs.rend(); ++Definition)
		{
			for (const FFieldDef& FieldDefinition : (*Definition)->Fields)
			{
				std::vector<FPiece>& Known = Pieces[FieldDefinition.Name];
				if (Known.empty())
				{
					Order.push_back(FieldDefinition.Name);
				}
				Known.push_back(FPiece{*Definition, &FieldDefinition});
			}
		}
		for (const st_name Name : Order)
		{
			FFieldReader Reader(Model, Name);
			Reader.Read(Pieces[Name]);
			AddField(Model, std::move(Reader.Field));
		}
		AddLogFields(Model, Get(AttributeNames().ResUsers) != nullptr); // base declares the users, and every registry has base; without them there would be no one to name
		if (!Model->bAbstract)
		{
			AddParentFields(Model);
		}
		FinishModel(Model);
		Model->bFieldsBusy = false;
		Model->bFieldsDone = true;
	}

	// Delegation: the fields of the parent models, stored on the linked parent record.
	void FRegistry::AddParentFields(FModelClass* Model)
	{
		for (const auto& [Parent, Link] : Model->Delegates)
		{
			int LinkPosition = Model->Find(Link);
			if (LinkPosition < 0 || Model->Fields[static_cast<size_t>(LinkPosition)].Type != ST_F_MANY2ONE)
			{
				throw FError("model '" + Model->NameText + "' delegates to '" + NameToText(Parent) + "' through '" + NameToText(Link) +
				             "', but has no many2one field with that name");
			}
			Model->Fields[static_cast<size_t>(LinkPosition)].Flags |= ST_FF_REQUIRED;
			FModelClass* ParentModelClass = Get(Parent);
			if (!ParentModelClass)
			{
				throw FError("model '" + Model->NameText + "' delegates to unknown model '" + NameToText(Parent) + "'");
			}
			SetupFields(ParentModelClass);
			for (const FField& ParentField : ParentModelClass->Fields)
			{
				if (Model->Find(ParentField.Name) >= 0)
				{
					continue; // redefined locally
				}
				FField Field = ParentField;
				Field.Flags = ST_FF_INDIRECT | (ParentField.Flags & (ST_FF_READONLY | ST_FF_SECRET));
				Field.Watchers.clear();
				Field.Mirrors.clear();
				Field.bInherited = true;
				Field.ViaLink = Link;
				Field.ParentModel = Parent;
				Field.bHasDefault = false;
				AddField(Model, std::move(Field));
			}
		}
	}

	namespace
	{

		// The field a related one reads, at the end of its path, or the first one on the way that is related itself.
		const FField& EndOf(const FRegistry& Registry, const FModelClass* Model, const FField& Field)
		{
			if (Field.bInherited)
			{ // a copy of a delegated parent's field
				const FModelClass* Parent = Registry.Get(Field.ParentModel);
				return Parent->Fields[static_cast<size_t>(Parent->Find(Field.Name))];
			}
			const std::string Where = WhereOf(*Model, Field);
			const FModelClass* CurrentModel = Model;
			for (size_t Index = 0;; ++Index)
			{
				const int FieldPosition = CurrentModel->Find(Field.Related[Index]);
				if (FieldPosition < 0)
				{
					throw FError(Where + " reads '" + NameToText(Field.Related[Index]) + "', but model '" + CurrentModel->NameText + "' has no such field");
				}
				const FField& Other = CurrentModel->Fields[static_cast<size_t>(FieldPosition)];
				if (Other.Type == ST_F_RELATED || Index + 1 == Field.Related.size())
				{
					return Other;
				}
				if (Other.Type != ST_F_MANY2ONE)
				{
					throw FError(Where + " goes through '" + CurrentModel->NameText + "." + NameToText(Other.Name) + "', which is not a many2one link");
				}
				CurrentModel = Registry.Get(Other.Comodel);
				if (!CurrentModel)
				{
					throw FError(Where + " goes through model '" + NameToText(Other.Comodel) + "', which no installed app defines");
				}
			}
		}

		// A related field is what the field it reads is.
		void TakeAfter(FField& Field, const FField& End)
		{
			Field.Type = End.Type;
			Field.Comodel = End.Comodel;
			Field.Selection = End.Selection;
			Field.Flags |= End.Flags & ST_FF_SECRET; // a secret read through a link is as secret
			if (Field.Groups.empty())
			{
				Field.Groups = End.Groups; // and a field kept for some roles is kept for them here too
			}
		}

	} // namespace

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
				for (FField& Field : Up->Fields)
				{
					if (Field.Type != ST_F_RELATED)
					{
						continue;
					}
					const FField& End = EndOf(*this, Up.get(), Field);
					if (End.Type == ST_F_RELATED)
					{
						Waiting = WhereOf(*Up, Field);
						continue;
					}
					if (IsMany(End.Type))
					{
						throw FError(WhereOf(*Up, Field) + " ends at a list of records, which a related field cannot hold");
					}
					TakeAfter(Field, End);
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

} // namespace Strata::Core
