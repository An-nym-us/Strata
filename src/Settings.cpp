// The settings apps declare: the fields of res.config.settings (one value per company, or one for
// the whole database) and of res.users.settings (one per user). Checks the declarations, keeps the
// values as rows of ir.setting, reads them (a company without a value of its own uses its parent
// company's, then the one every company starts with) and answers the two screens that show them.
// Yes-or-no settings that stand for a role name (Odoo's implied_group) answer for it here.
#include "Core.h"

#include <Strata/BaseModels.h>

#include <algorithm>
#include <cstdio>

namespace Strata::Core
{
	namespace
	{
		using FSetting = FRegistry::FSetting;

		// Keeps the values a screen sends, {name: value}, for the current company or the user.
		TMethod<bool(FVals)> SetValues{"set_values"};

		// What a screen is given for a secret setting that has a value, and what it sends back
		// when nothing was typed over it.
		constexpr std::string_view Mask = "********";

		constexpr const char* CompanyModel = "res.config.settings";
		constexpr const char* UserModel = "res.users.settings";

		std::string NoSuch(st_name Key)
		{
			return "no installed app declares the setting '" + NameToText(Key) + "'";
		}

		const FSetting& DeclaredSetting(const FRegistry& ModelRegistry, st_name Key)
		{
			const FSetting* Found = ModelRegistry.SettingOf(Key);
			if (!Found)
			{
				throw FError(NoSuch(Key));
			}
			return *Found;
		}

		// The value a setting has where none is kept: the code's default; a yes-or-no one is never "nothing".
		FVal StartingValue(const FField& Field)
		{
			FVal Value = Field.DefaultValue;
			if (Field.Type == ST_F_BOOL)
			{
				Value.Type = ST_BOOL;
			}
			return Value;
		}

		// A kept text as the setting's value; false when it is none any more (another type in a
		// newer version of the app, a choice that is gone, a value a required setting cannot miss).
		bool ReadKeptText(const FField& Field, const FVal& Text, FVal& Out)
		{
			Out = FVal{};
			std::string ErrorText;
			FVal Read;
			if (Text.IsNull())
			{
				return !Field.Required() && Field.Type != ST_F_BOOL;
			}
			return !FromText(Field.Type, Text.StringValue, Read) && ConvertToFieldType(Field, Read, Out, ErrorText);
		}

		// The rows of ir.setting that meet these conditions, as (key, company, value) with the value
		// where the setting keeps it.
		struct FKept
		{
			st_name Key;
			st_id Company;
			FVal Text;
		};
		std::vector<FKept> KeptRows(FEnv* Env, const std::vector<FStoreTerm>& Terms)
		{
			const FModelClass* Rows = Env->ModelRegistry->Get(MakePermanentName("ir.setting"));
			std::vector<FKept> Out;
			// access: none, the values themselves; what a person is given of them is decided in CurrentValues
			const std::vector<st_id> Ids = Env->Store().Search(Rows->Table, Terms, {});
			for (const std::vector<FVal>& Row : Env->Store().Read(Rows->Table, Ids, {"key", "company_id", "is_secret", "secret_value", "value"})) // access: none, as above
			{
				if (Row.size() == 5) // untested: nothing is read of a row another user deleted between the two reads
				{
					Out.push_back({MakePermanentName(Row[0].StringValue), Row[1].IsNull() ? 0 : Row[1].IntValue, Row[2].IntValue ? Row[3] : Row[4]});
				}
			}
			return Out;
		}
		FStoreTerm OfUser(const FVal& Uid)
		{
			FStoreTerm Term;
			Term.Column = "user_id";
			Term.OperatorCode = ST_EQ;
			Term.Value = Uid;
			return Term;
		}

		// The values every company starts with and each company's own, and which company is a branch
		// of which. Held like a user's access (PlanOf): read again once a committed transaction
		// changed a setting, and from this transaction's own rows once it did itself.
		const FSettings& KeptOf(FEnv* Env)
		{
			FDatabase* OwningDatabase = Env->OwningDatabase;
			const uint64_t Generation = OwningDatabase->AccessGeneration.load();
			const std::string& Noted = Env->NotedNow();
			const auto Current = [&](const std::shared_ptr<const FSettings>& Kept)
			{
				// untested: an environment opened before an install may meet the values of after it, and a second reading costs only time
				return Kept && Kept->ModelRegistry == Env->ModelRegistry.get() && (Env->bWroteAccess || (Kept->Generation == Generation && Kept->Noted == Noted));
			};
			if (Current(Env->Kept))
			{
				return *Env->Kept;
			}
			if (!Env->bWroteAccess) // untested (never so): the settings are then read again, which is only slower
			{
				const std::lock_guard Lock(OwningDatabase->PlanMu);
				if (Current(OwningDatabase->Kept)) // untested: reading them again gives the same, only later
				{
					Env->Kept = OwningDatabase->Kept;
					return *Env->Kept;
				}
			}
			auto Built = std::make_shared<FSettings>();
			Built->Generation = Generation;
			Built->Noted = Noted;
			Built->ModelRegistry = Env->ModelRegistry.get();
			for (const FKept& Row : KeptRows(Env, {OfUser(FVal{})}))
			{
				const FSetting* Setting = Env->ModelRegistry->SettingOf(Row.Key);
				FVal Value;
				// What the code no longer understands is as if it were not there: the next value that is stands in.
				if (Setting && ReadKeptText(Setting->Field(), Row.Text, Value))
				{
					Built->Values[Row.Key][Row.Company] = std::move(Value);
				}
			}
			const std::string& Companies = Env->ModelRegistry->Get(MakePermanentName("res.company"))->Table;
			// access: none, which company is a branch of which, to find whose value holds
			const std::vector<st_id> Ids = Env->Store().Search(Companies, {}, {});
			const std::vector<std::vector<FVal>> Parents = Env->Store().Read(Companies, Ids, {"parent_id"}); // access: none, as above
			for (size_t Index = 0; Index < Parents.size(); ++Index)
			{
				if (!Parents[Index].empty() && !Parents[Index][0].IsNull()) // untested: nothing is read of a company another user deleted between the two reads
				{
					Built->ParentOf[Ids[Index]] = Parents[Index][0].IntValue;
				}
			}
			Env->Kept = Built;
			if (!Env->bWroteAccess) // untested (never so): the settings are then read again, which is only slower
			{
				const std::lock_guard Lock(OwningDatabase->PlanMu);
				OwningDatabase->Kept = Env->Kept; // untested: without it everyone reads them for themselves, which only takes longer
			}
			return *Env->Kept;
		}

		// The company a setting is read and kept for: the one the work is done for.
		st_id CurrentCompany(FEnv* Env)
		{
			const FValue Company = Strata::FEnv(Env->Raw()).Context("company_id");
			return Company.IsNull() ? 0 : static_cast<st_id>(Company.AsInt());
		}

		// The user's own values, read once per environment.
		const std::map<st_name, FVal>& MineOf(FEnv* Env)
		{
			if (!Env->Mine)
			{
				std::map<st_name, FVal> Mine;
				FVal Uid;
				Uid.Type = ST_REF;
				Uid.IntValue = Env->Who.Uid;
				for (const FKept& Row : KeptRows(Env, {OfUser(Uid)}))
				{
					const FSetting* Setting = Env->ModelRegistry->SettingOf(Row.Key);
					FVal Value;
					if (Setting && ReadKeptText(Setting->Field(), Row.Text, Value))
					{
						Mine[Row.Key] = std::move(Value);
					}
				}
				Env->Mine = std::move(Mine);
			}
			return *Env->Mine;
		}

		// What a row of ir.setting says of a value: as text, where the setting keeps it.
		void PutValue(FVals& Values, const FSetting& Setting, const FVal& Value)
		{
			const std::string Text = Value.Text();
			const FValue Said = Value.IsNull() ? FValue() : FValue(Text);
			Values.Set("is_secret", FValue(Setting.bSecret));
			Values.Set("secret_value", Setting.bSecret ? Said : FValue());
			Values.Set("value", Setting.bSecret ? FValue() : Said);
		}

		constexpr const char* Levels[] = {"database", "company", "user"};

		// The least and the most a number among base's own settings takes.
		struct FBounds
		{
			std::string_view Key;
			int64_t Least, Most;
		};
		constexpr FBounds Bounds[] = {{"password_minlength", 8, 128}, {"session_days", 1, 3650}};

		// The app a setting belongs to: the one that declared it first.
		const std::string& AppOf(const FSetting& Setting)
		{
			return Setting.Field().Apps.front();
		}

		// What a new setting starts with: the value found under the Odoo key it takes the place of,
		// which then goes away, or the code's default. A value found there that does not fit the
		// setting stays where it is, and is told of.
		FVal TakenOver(const Strata::FEnv& AppEnv, const FSetting& Setting)
		{
			const FField& Field = Setting.Field();
			const FRecordset Parameter = Field.Replaces.empty() ? FRecordset() : Base::Search(AppEnv["ir.config_parameter"], FDomain{{"key", ST_EQ, Field.Replaces}});
			FVal Value;
			if (Parameter.IsEmpty())
			{
				return StartingValue(Field);
			}
			if (!ReadKeptText(Field, FVal::OfStr(std::string(Parameter.Get("value").AsStr())), Value))
			{
				std::fprintf(stderr, "[strata info] the system parameter '%s' does not hold a value for the setting '%s'; the setting starts with its default\n", Field.Replaces.c_str(), NameToText(Field.Name).c_str());
				return StartingValue(Field);
			}
			Base::Unlink(Parameter);
			return Value;
		}

		// What the two settings models give a screen: the value of each setting that is there for the
		// person asking, for their company or themselves. Of a secret one only whether it has a value.
		FVals CurrentValues(TCall<FVals()>& Self)
		{
			FEnv* Env = HostEnv(Self);
			const FModelClass* Model = reinterpret_cast<FCache*>(Self.Raw().cache)->ModelClass;
			Self.CheckAccess(EPerm::Read);
			FVals Out = Self.Env().Vals();
			for (const auto& [Key, Setting] : Env->ModelRegistry->Settings)
			{
				if (Setting.Model == Model && FieldShown(Env, Model, Setting.Field()))
				{
					const FVal Value = ReadSetting(Env, Key);
					GApi->vals_set(Out.Raw(), Key, Setting.bSecret && !Value.IsNull() ? FValue(Mask).Raw : Value.View());
				}
			}
			return Out;
		}

		// Keeps what a screen sends, all of it or none.
		bool SaveValues(TCall<bool(FVals)>& Self, FVals Vals)
		{
			FEnv* Env = HostEnv(Self);
			const FModelClass* Model = reinterpret_cast<FCache*>(Self.Raw().cache)->ModelClass;
			Self.Env().Atomic([&]
			{
				for (const auto& [Key, Value] : reinterpret_cast<const FValsObj*>(Vals.Raw())->Items)
				{
					const FSetting& Setting = DeclaredSetting(*Env->ModelRegistry, Key);
					if (Setting.Model != Model)
					{
						throw FError(NoSuch(Key));
					}
					const FVal Given = FVal::From(Value);
					if (!Setting.bSecret || Given.StringValue != Mask)
					{
						WriteSetting(Env, Key, Given);
					}
				}
			});
			return true;
		}

		// Whether any of these rows of ir.setting holds for more than one user.
		bool AreShared(const FRecordset& Rows)
		{
			for (uint32_t Index = 0; Index < Rows.Num(); ++Index)
			{
				if (Rows[Index].Get("user_id").IsNull()) // untested: saying it of a user's own only makes everyone's be read again
				{
					return true;
				}
			}
			return false; // untested: as above
		}
		// Rows of ir.setting were written: what was read of them is read again. One user's own choice
		// is nothing to the others, so it does not make everyone's be read again.
		void SettingsWereWritten(const FRecordset& Rows, bool bShared)
		{
			FEnv* Env = HostEnv(Rows);
			Env->Mine.reset();
			if (bShared) // untested: doing it for a user's own only makes everyone's be read again
			{
				Env->AccessWritten();
			}
		}
	} // namespace

	// The fields of the two settings models, each checked: it holds one value that can be written as
	// text, its name is not taken twice, and its options fit. Anything else fails the install, naming it.
	void FRegistry::SetupSettings()
	{
		std::map<std::string, st_name> Replaced;
		for (const auto& Model : Models)
		{
			const bool bCompany = Model->NameText == CompanyModel, bUser = Model->NameText == UserModel;
			for (FField& Field : Model->Fields)
			{
				const std::string Name = NameToText(Field.Name);
				const std::string Where = "setting '" + Name + "' (" + Model->NameText + ", app '" + (Field.Apps.empty() ? std::string("?") : Field.Apps.front()) + "')";
				if (!bCompany && !bUser)
				{
					if (Field.bForDatabase || !Field.Replaces.empty() || !Field.ImpliedGroup.empty())
					{
						throw FError("field '" + Model->NameText + "." + Name + "': ForDatabase(), Replaces() and ImpliedGroup() are for settings, the fields of " + CompanyModel + " and " + UserModel);
					}
					continue;
				}
				static const std::set<uint32_t> Kinds = {ST_F_BOOL, ST_F_INT, ST_F_FLOAT, ST_F_CHAR, ST_F_TEXT, ST_F_SELECTION, ST_F_DATE, ST_F_DATETIME, ST_F_MANY2ONE};
				if (!Kinds.count(Field.Type) || Field.Computed())
				{
					throw FError(Where + " cannot be kept: a setting is a Boolean, Integer, Float, Char, Text, Selection, Date, Datetime or Many2one field, not worked out from others");
				}
				if (!Field.DefaultMethod.empty())
				{
					throw FError(Where + ": a setting starts with the value Default() gives; DefaultFrom() is not for settings");
				}
				FSetting Setting;
				Setting.Level = bUser ? FSetting::User : (Field.bForDatabase ? FSetting::Database : FSetting::Company);
				Setting.Model = Model.get();
				Setting.Slot = Field.Slot;
				Setting.bSecret = (Field.Flags & ST_FF_SECRET) != 0;
				// It is there for whoever may open the screen: CurrentValues sends no more than whether it has a value.
				Field.Flags &= ~static_cast<uint32_t>(ST_FF_SECRET);
				if (Setting.bSecret && Field.Type != ST_F_CHAR && Field.Type != ST_F_TEXT)
				{
					throw FError(Where + ": only a Char or Text setting can be Secret()");
				}
				if (Setting.bSecret && Field.bHasDefault)
				{
					throw FError(Where + " is secret, so it has no Default(): everyone who has the code could read it");
				}
				if (Field.Required() && !Field.bHasDefault)
				{
					throw FError(Where + " is required, so it needs a Default() to start with");
				}
				if (bUser && Field.bForDatabase)
				{
					throw FError(Where + " is each user's own; a setting for the whole database goes on " + CompanyModel);
				}
				if (Field.Type == ST_F_MANY2ONE)
				{
					Field.LinkedModel = Get(Field.Comodel);
					if (Field.bHasDefault)
					{
						throw FError(Where + ": a record cannot be given as a Default()");
					}
					if (!Field.LinkedModel || Field.LinkedModel->bAbstract) // untested (without "!Field.LinkedModel"): a link to a model that is not there is refused before, as every field's is
					{
						throw FError(Where + " links to '" + NameToText(Field.Comodel) + "', which holds no records here");
					}
				}
				if (!Settings.emplace(Field.Name, Setting).second)
				{
					throw FError(Where + ": a setting of that name is on both " + CompanyModel + " and " + UserModel);
				}
				if (!Field.Replaces.empty())
				{
					if (const auto [FoundEntry, bNew] = Replaced.emplace(Field.Replaces, Field.Name); !bNew)
					{
						throw FError(Where + " replaces '" + Field.Replaces + "', and so does '" + NameToText(FoundEntry->second) + "'");
					}
				}
				if (!Field.ImpliedGroup.empty())
				{
					if (Field.Type != ST_F_BOOL || Setting.Level != FSetting::Database || Field.ImpliedGroup.find('.') == std::string::npos)
					{ // one company's choice cannot say what a screen that shows several looks like
						throw FError(Where + ": ImpliedGroup(\"app.role\") is for a Boolean setting with ForDatabase()");
					}
					if (const auto [FoundEntry, bNew] = Switches.emplace(Field.ImpliedGroup, Field.Name); !bNew)
					{
						throw FError(Where + " answers for '" + Field.ImpliedGroup + "', and so does '" + NameToText(FoundEntry->second) + "'");
					}
				}
			}
		}
	}

	FVal ReadSetting(FEnv* Env, st_name Key)
	{
		const FSetting& Setting = DeclaredSetting(*Env->ModelRegistry, Key);
		const FField& Field = Setting.Field();
		const FVal* Found = nullptr;
		const auto Values = KeptOf(Env).Values.find(Key);
		const std::map<st_id, FVal> None;
		const std::map<st_id, FVal>& ByCompany = Values == KeptOf(Env).Values.end() ? None : Values->second;
		const auto Kept = [&](st_id Company)
		{
			const auto One = ByCompany.find(Company);
			return One == ByCompany.end() ? nullptr : &One->second;
		};
		if (Setting.Level == FSetting::User)
		{
			const auto Own = MineOf(Env).find(Key);
			Found = Own == MineOf(Env).end() ? nullptr : &Own->second;
		}
		else if (Setting.Level == FSetting::Company)
		{
			std::set<st_id> Asked; // companies are kept from being their own branch, but this must end whatever the table says
			const std::map<st_id, st_id>& ParentOf = KeptOf(Env).ParentOf;
			for (st_id Company = CurrentCompany(Env); Company && !Found && Asked.insert(Company).second;)
			{
				Found = Kept(Company);
				const auto Parent = ParentOf.find(Company);
				Company = Parent == ParentOf.end() ? 0 : Parent->second;
			}
		}
		Found = Found ? Found : Kept(0);
		FVal Value = Found ? *Found : StartingValue(Field);
		if (Value.Type == ST_REF && Strata::FEnv(&Env->SudoAbi)[Field.LinkedModel->NameText].Browse({Value.IntValue}).Exists().IsEmpty())
		{
			return FVal{}; // the record was deleted since: the setting says nothing
		}
		return Value;
	}

	void WriteSetting(FEnv* Env, st_name Key, const FVal& Given)
	{
		const FSetting& Setting = DeclaredSetting(*Env->ModelRegistry, Key);
		const FField& Field = Setting.Field();
		RequireRight(Env, Setting.Model, ST_PERM_WRITE);
		if (!FieldShown(Env, Setting.Model, Field))
		{
			throw FError(NoSuch(Key));
		}
		FVal Value;
		std::string ErrorText;
		if (!ConvertToFieldType(Field, Given, Value, ErrorText))
		{
			throw FError("'" + Field.Label + "' " + ErrorText);
		}
		for (const FBounds& Bound : Bounds)
		{
			if (NameToText(Key) == Bound.Key && !Value.IsNull() && (Value.IntValue < Bound.Least || Value.IntValue > Bound.Most))
			{
				throw FError("'" + Field.Label + "' is a number from " + std::to_string(Bound.Least) + " to " + std::to_string(Bound.Most));
			}
		}
		if (Value.IsNull() || (Value.IsText() && Value.StringValue.empty()))
		{
			if (Field.Required())
			{
				throw FError("'" + Field.Label + "' is required");
			}
			Value = FVal{};
			Value.Type = Field.Type == ST_F_BOOL ? ST_BOOL : ST_NULL;
		}
		const Strata::FEnv SystemEnv(&Env->SudoAbi);
		if (Value.Type == ST_REF && SystemEnv[Field.LinkedModel->NameText].Browse({Value.IntValue}).Exists().IsEmpty())
		{
			throw FError("'" + Field.Label + "': there is no " + Field.LinkedModel->Description + " record with id " + std::to_string(Value.IntValue));
		}
		const st_id Company = Setting.Level == FSetting::Company ? CurrentCompany(Env) : 0;
		const st_id User = Setting.Level == FSetting::User ? Env->Who.Uid : 0;
		const std::string Scope = Company ? "company," + std::to_string(Company) : (User ? "user," + std::to_string(User) : std::string("default"));
		const FRecordset Rows = SystemEnv["ir.setting"];
		const std::string Name = NameToText(Key);
		const FRecordset Had = Base::Search(Rows, FDomain{{"key", ST_EQ, Name}, {"scope", ST_EQ, Scope}});
		FVals Values = SystemEnv.Vals();
		PutValue(Values, Setting, Value);
		if (!Had.IsEmpty())
		{
			Base::Write(Had, Values);
			return;
		}
		Values.Set("key", FValue(Name));
		Values.Set("app", FValue(AppOf(Setting)));
		Values.Set("level", FValue(Levels[Setting.Level]));
		Values.Set("scope", FValue(Scope));
		Values.Set("company_id", Company ? FValue::Ref(Company) : FValue());
		Values.Set("user_id", User ? FValue::Ref(User) : FValue());
		Base::Create(Rows, Values);
	}

	std::optional<bool> SwitchFor(FEnv* Env, const std::string& Role)
	{
		const auto Switch = Env->ModelRegistry->Switches.find(Role);
		if (Switch == Env->ModelRegistry->Switches.end())
		{
			return std::nullopt;
		}
		return ReadSetting(Env, Switch->second).IntValue != 0;
	}

	std::vector<st_id> WithParents(FEnv* Env, const std::vector<st_id>& Companies)
	{
		const std::map<st_id, st_id>& ParentOf = KeptOf(Env).ParentOf;
		std::vector<st_id> Out = Companies;
		for (size_t Index = 0; Index < Out.size(); ++Index)
		{
			const auto Up = ParentOf.find(Out[Index]);
			if (Up != ParentOf.end() && std::find(Out.begin(), Out.end(), Up->second) == Out.end())
			{
				Out.push_back(Up->second);
			}
		}
		return Out;
	}

	void SyncSettings(FEnv& Env, const FAppDef& App)
	{
		const Strata::FEnv AppEnv(&Env.Abi);
		const FRecordset Rows = AppEnv["ir.setting"];
		for (const auto& [Key, Setting] : Env.ModelRegistry->Settings)
		{
			if (AppOf(Setting) != App.Name)
			{
				continue;
			}
			const FField& Field = Setting.Field();
			const FRecordset Had = Base::Search(Rows, FDomain{{"key", ST_EQ, NameToText(Key)}});
			bool bStarts = false; // there is a row with the value everyone starts with
			for (uint32_t Index = 0; Index < Had.Num(); ++Index)
			{
				const FRecordset Row = Had[Index];
				const bool bDefault = Row.Get("scope").AsStr() == "default";
				const FValue Text = Row.Get(Row.Get("is_secret").AsBool() ? "secret_value" : "value");
				FVal Value;
				const bool bFits = ReadKeptText(Field, FVal::From(Text.Raw), Value);
				// A value the setting, as it is now, has no place for: it does not fit, or is one company's
				// or user's where the setting is kept for others. What everyone starts with always has one.
				if (!bFits || (!bDefault && Row.Get("level").AsStr() != Levels[Setting.Level]))
				{
					Base::Unlink(Row);
					continue;
				}
				bStarts = bStarts || bDefault;
				FVals Values = AppEnv.Vals({{"app", App.Name}, {"level", Levels[Setting.Level]}});
				PutValue(Values, Setting, Value);
				Base::Write(Row, Values);
			}
			if (!bStarts)
			{
				FVals Values = AppEnv.Vals({{"key", NameToText(Key)}, {"app", App.Name}, {"level", Levels[Setting.Level]}, {"scope", "default"}});
				PutValue(Values, Setting, TakenOver(AppEnv, Setting));
				Base::Create(Rows, Values);
			}
		}
		// Settings no app declares any more. One that another app declares now is that app's: its values stay.
		const FRecordset Theirs = Base::Search(Rows, FDomain{{"app", ST_EQ, App.Name}});
		for (uint32_t Index = 0; Index < Theirs.Num(); ++Index)
		{
			if (!Env.ModelRegistry->SettingOf(MakePermanentName(Theirs[Index].Get("key").AsStr())))
			{
				Base::Unlink(Theirs[Index]);
			}
		}
	}

	void DropSettings(FEnv& Env, const std::string& App)
	{
		Base::Unlink(Base::Search(Strata::FEnv(&Env.Abi)["ir.setting"], FDomain{{"app", ST_EQ, App}}));
	}

	void DefineSettingMethods(FAppDef& App)
	{
		for (const char* Model : {CompanyModel, UserModel})
		{
			FModelBuilder(ModelDefOf(App, Model))
				.Method(Base::DefaultGet, [](TCall<FVals()>& Self)
			{ return CurrentValues(Self); })
				.Method(SetValues, [](TCall<bool(FVals)>& Self, FVals Vals)
			{ return SaveValues(Self, Vals); });
		}
		FModelBuilder(ModelDefOf(App, "ir.setting"))
			.Method(Base::Create, [](TCall<FRecordset(FVals)>& Self, FVals Vals)
		{
			const FRecordset Made = Self.Super(Vals);
			SettingsWereWritten(Made, AreShared(Made));
			return Made;
		}).Method(Base::Write, [](TCall<bool(FVals)>& Self, FVals Vals)
		{
			const bool bDone = Self.Super(Vals);
			SettingsWereWritten(Self, AreShared(Self));
			return bDone;
		}).Method(Base::Unlink, [](TCall<bool()>& Self)
		{
			const bool bShared = AreShared(Self);
			const bool bDone = Self.Super();
			SettingsWereWritten(Self, bShared);
			return bDone;
		});
	}

} // namespace Strata::Core
