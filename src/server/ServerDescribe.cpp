// Describing the models, their fields and their methods to a client (ServerDescribe.h).
#include "server/ServerDescribe.h"
#include "access/Access.h"
#include "basics/Texts.h"
#include "models/Registry.h"

#include <algorithm>

namespace Strata::Server
{

	namespace
	{

		const char* SigName(uint64_t Code)
		{
			switch (Code)
			{
				case ST_SIG_NOTHING:
					return "nothing";
				case ST_SIG_BOOL:
					return "boolean";
				case ST_SIG_INT:
					return "integer";
				case ST_SIG_FLOAT:
					return "float";
				case ST_SIG_TEXT:
					return "text";
				case ST_SIG_VALUE:
					return "value";
				case ST_SIG_VALS:
					return "values";
				case ST_SIG_RECORDS:
					return "records";
				case ST_SIG_DOMAIN:
					return "conditions";
				default:
					return "?";
			}
		}

		// Methods whose name starts with '_' are an app's own helpers. Records cannot
		// be passed as an argument from outside (the records a method runs on can).
		bool IsCallableFromOutside(const std::string& Name, uint64_t MethodSignature)
		{
			if (Name.starts_with('_'))
			{
				return false;
			}
			for (uint64_t Code : ArgCodes(MethodSignature))
			{
				if (Code == ST_SIG_RECORDS)
				{
					return false;
				}
			}
			return true;
		}

		FJson ValJson(const FVal& Value)
		{
			switch (Value.Type)
			{
				case ST_BOOL:
					return Value.IntValue != 0;
				case ST_INT:
				case ST_REF:
					return Value.IntValue;
				case ST_FLOAT:
					return Value.FloatValue;
				case ST_STR:
					return Value.StringValue;
				case ST_DATE:
				case ST_DATETIME:
					return Value.Text();
				default:
					return nullptr;
			}
		}

		// Where a field's records are: their model, and what a screen may do with them. A field is only described when
		// IsVisibleToUser lets it through, which needs a person asking: here and below FRequest::AskingEnv() is never none.
		void DescribeLink(FJson& Json, const Core::FField& Field)
		{
			if (Field.Comodel)
			{
				Json["model"] = NameToText(Field.Comodel);
				if (Field.LinkedModel && Field.LinkedModel->bFiles)
				{ // how a screen shows it: a picture, one file, or any number
					static const st_name ImageMark = MakePermanentName("image");
					const bool bImage = std::find(Field.Marks.begin(), Field.Marks.end(), ImageMark) != Field.Marks.end();
					Json["file"] = bImage ? "image" : Field.Type == ST_F_MANY2ONE ? "file"
					                                                              : "files";
				}
				if (Field.Type == ST_F_MANY2ONE && Field.LinkedModel && Core::IsOperationAllowed(FRequest::AskingEnv(), Field.LinkedModel, ST_PERM_READ))
				{ // the person asking may read such records: a screen can offer to open the one linked
					Json["open"] = true;
				}
				static const st_name PictureField = MakePermanentName("image_1920");
				// untested (>= as >): no model has its picture as its first field (res.partner's, which res.users has too, comes after the name)
				if (Field.LinkedModel && Field.LinkedModel->Find(PictureField) >= 0)
				{ // people, mostly: they are shown with their face
					Json["pictured"] = true;
				}
				static const st_name ColorField = MakePermanentName("color");
				const int Color = Field.LinkedModel ? Field.LinkedModel->Find(ColorField) : -1;
				if (Color >= 0 && Field.LinkedModel->Fields[static_cast<size_t>(Color)].Type == ST_F_INT) // untested (>= as >): a model's first field is its name, not its colour
				{                                                                                         // a tag, or a bar of a calendar, is drawn in the linked record's colour
					Json["colored"] = true;
				}
			}
			if (Field.Inverse)
			{
				Json["inverse"] = NameToText(Field.Inverse);
			}
			if (Field.Type == ST_F_MANY2ONE)
			{
				Json["on_delete"] = Field.Ondelete == ST_OD_CASCADE ? "cascade" : Field.Ondelete == ST_OD_RESTRICT ? "restrict"
				                                                                                                   : "set null";
			}
		}

		// The choices of a selection field, worded for who asks.
		FJson ChoicesJson(const FModelClass* Model, const Core::FField& Field)
		{
			FJson Choices = FJson::array();
			for (const auto& [Value, Label] : Field.Selection)
			{
				const bool bModels = Field.ModelsWith || Field.Type == ST_F_REFERENCE;
				const FModelClass* const Target = bModels ? FRequest::AskingEnv()->ModelRegistry->Get(Core::FindPermanentName(Value)) : nullptr;
				if (bModels)
				{ // the models the person asking may link to: the others are not named
					if (!Target || !Core::IsOperationAllowed(FRequest::AskingEnv(), Target, ST_PERM_READ))
					{
						continue;
					}
				}
				FJson Choice = FJson::object();
				Choice["value"] = Value;
				Choice["label"] = Field.ModelsWith && Target ? DeclaredText(Target, "model", Target->Description) : DeclaredText(Model, "selection." + NameToText(Field.Name) + "." + Value, Label);
				Choices.push_back(std::move(Choice));
			}
			return Choices;
		}

		// What a value of the field has to be.
		void DescribeLimits(FJson& Json, const Core::FField& Field)
		{
			if (Field.Digits >= 0)
			{
				Json["digits"] = Field.Digits;
			}
			if (Field.Size)
			{
				Json["size"] = Field.Size;
			}
			if (!Field.CurrencyField.empty())
			{
				Json["currency_field"] = Field.CurrencyField;
			}
			if (!Field.Domain.empty())
			{
				Json["domain"] = Field.Domain;
			}
		}

		// What a computed field is worked out from.
		void DescribeComputed(FJson& Json, const Core::FField& Field)
		{
			Json["computed"] = true;
			Json["stored"] = Field.Stored();
			Json["depends"] = Field.Depends;
			if (!Field.Related.empty())
			{
				std::string Path;
				for (st_name Step : Field.Related)
				{
					Path += (Path.empty() ? "" : ".") + NameToText(Step);
				}
				Json["related"] = Path;
			}
		}

		FJson FieldJson(const FModelClass* Model, const Core::FField& Field)
		{
			FJson Json = FJson::object();
			const std::string Name = NameToText(Field.Name);
			Json["name"] = Name;
			Json["type"] = TypeName(Field.Type);
			Json["label"] = DeclaredText(Model, "field." + Name, Field.Label);
			if (!Field.Help.empty())
			{
				Json["help"] = DeclaredText(Model, "help." + Name, Field.Help);
			}
			Json["required"] = Field.Required();
			Json["readonly"] = (Field.Flags & ST_FF_READONLY) != 0;
			Core::FStorePath Through;
			const Core::FField& Kept = Core::KeptField(Model, Field, Through);
			Json["sortable"] = (!Kept.Computed() || Kept.Stored()) && Field.Type != ST_F_REFERENCE; // and grouped by: the database has it, and what it has is what is shown
			Json["searchable"] = !Field.Computed() || Field.Stored() || Field.SearchMethodId;
			DescribeLink(Json, Field);
			if (!Field.Selection.empty())
			{
				Json["selection"] = ChoicesJson(Model, Field);
			}
			if (Field.bHasDefault)
			{
				Json["default"] = ValJson(Field.DefaultValue);
			}
			if (const Core::FRegistry::FSetting* Setting = FRequest::AskingEnv()->ModelRegistry->SettingOf(Field.Name); Setting && Setting->Model == Model)
			{ // a setting: whose it is (the database's, each company's, each user's), and that its value is never shown
				static constexpr const char* Levels[] = {"database", "company", "user"};
				Json["level"] = Levels[Setting->Level];
				Json["secret"] = Setting->bSecret;
			}
			DescribeLimits(Json, Field);
			if (Field.Computed())
			{
				DescribeComputed(Json, Field);
			}
			if (Field.bInherited)
			{
				Json["kept_on"] = NameToText(Field.ParentModel);
			}
			if (IsAdministrator())
			{
				Json["apps"] = Field.Apps;
			}
			return Json;
		}

		FJson ModelSummary(const FModelClass* Model)
		{
			FJson Json = FJson::object();
			Json["model"] = Model->NameText;
			Json["description"] = DeclaredText(Model, "model", Model->Description);
			bool bAllShown = true;
			const std::string Order = Core::OrderShownTo(FRequest::AskingEnv(), Model, bAllShown); // no name of a field kept from the user (S3)
			Json["order"] = Order.empty() ? "id" : Order;
			Json["abstract"] = Model->bAbstract;
			Json["transient"] = Model->bTransient;
			return Json;
		}

		// The methods a model has, its apps' helpers too: "remote" says which may be called from outside.
		FJson MethodsJson(const FModelClass* Model)
		{
			FJson Methods = FJson::array();
			for (uint32_t Id = 1; Id < Model->Chains.Num(); ++Id)
			{
				if (!Model->Chains.Has(Id))
				{
					continue;
				}
				const uint64_t MethodSignature = MethodSig(Id);
				const std::string Name = NameToText(MethodName(Id));
				FJson Method = FJson::object();
				Method["name"] = Name;
				FJson Args = FJson::array();
				for (uint64_t Code : ArgCodes(MethodSignature))
				{
					Args.push_back(SigName(Code));
				}
				Method["args"] = std::move(Args);
				Method["returns"] = SigName(MethodSignature & 15);
				Method["remote"] = IsCallableFromOutside(Name, MethodSignature);
				if (IsAdministrator())
				{
					Method["apps"] = Model->Chains.AppsOf(Id); // newest override first
				}
				Methods.push_back(std::move(Method));
			}
			return Methods;
		}

	} // namespace

	std::vector<uint64_t> ArgCodes(uint64_t MethodSignature)
	{
		std::vector<uint64_t> Codes;
		for (MethodSignature >>= 4; MethodSignature; MethodSignature >>= 4)
		{
			Codes.push_back(MethodSignature & 15);
		}
		return Codes;
	}

	FJson ModelsJson(FRequest& ClientRequest)
	{
		FJson Out = FJson::array();
		for (const auto& Model : ClientRequest.Env()->ModelRegistry->AllModels())
		{
			if (Core::KnowsModel(ClientRequest.Env(), Model.get()))
			{
				Out.push_back(ModelSummary(Model.get()));
			}
		}
		return Out;
	}

	FJson MayJson(const FModelClass* Model)
	{
		FJson Json = FJson::object();
		Json["create"] = FRequest::AskingEnv() && Core::IsOperationAllowed(FRequest::AskingEnv(), Model, ST_PERM_CREATE);
		Json["write"] = FRequest::AskingEnv() && Core::IsOperationAllowed(FRequest::AskingEnv(), Model, ST_PERM_WRITE);
		Json["unlink"] = FRequest::AskingEnv() && Core::IsOperationAllowed(FRequest::AskingEnv(), Model, ST_PERM_UNLINK);
		return Json;
	}

	FJson ModelJson(const FModelClass* Model)
	{
		FJson Json = ModelSummary(Model);
		Json["may"] = MayJson(Model);
		if (Model->RecName)
		{
			Json["name_field"] = NameToText(Model->RecName);
		}
		FJson Fields = FJson::array();
		for (const Core::FField& Field : Model->Fields)
		{
			if (IsVisibleToUser(Model, Field))
			{ // a field that is not there for the person asking is not described
				Fields.push_back(FieldJson(Model, Field));
			}
		}
		Json["fields"] = std::move(Fields);
		Json["methods"] = MethodsJson(Model);
		return Json;
	}

	FJson InfoJson(FRequest& ClientRequest)
	{
		FJson Json = FJson::object();
		Json["name"] = "strata";
		Json["interface"] = STRATA_ABI_VERSION;
		if (IsAdministrator())
		{
			FJson Apps = FJson::array();
			for (const FAppDef* AppDef : ClientRequest.Env()->ModelRegistry->AllApps())
			{
				Apps.push_back(AppDef->Name);
			}
			Json["installed"] = std::move(Apps);
		}
		Json["default_limit"] = DefaultLimit;
		const FModelClass* const Inbox = ClientRequest.Env()->ModelRegistry->Get(FindPermanentName("mail.notification"));
		Json["inbox"] = Inbox && IsOperationAllowed(ClientRequest.Env(), Inbox, ST_PERM_READ); // whether the top bar's bell and clock have something to show this person
		Json["languages"] = Host::Languages();                                                 // those the apps have texts for, besides the one they are written in
		return Json;
	}

} // namespace Strata::Server
