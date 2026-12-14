// Describing the models, their fields and the apps to a client.
#include "ServerParts.h"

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
			if (Name.empty() || Name[0] == '_')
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

		// Where a field's records are: their model, and what a screen may do with them.
		void DescribeLink(FJson& Json, const Core::FField& Field)
		{
			if (Field.Comodel)
			{
				Json["model"] = NameToText(Field.Comodel);
				if (Field.Type == ST_F_MANY2ONE && Field.LinkedModel && GAskingEnv && Core::IsOperationAllowed(GAskingEnv, Field.LinkedModel, ST_PERM_READ))
				{ // the person asking may read such records: a screen can offer to open the one linked
					Json["open"] = true;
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
				if (Field.Type == ST_F_REFERENCE && GAskingEnv)
				{ // the models the person asking may link to: the others are not named
					const FModelClass* Target = GAskingEnv->ModelRegistry->Get(Core::FindPermanentName(Value));
					if (!Target || !Core::IsOperationAllowed(GAskingEnv, Target, ST_PERM_READ))
					{
						continue;
					}
				}
				FJson Choice = FJson::object();
				Choice["value"] = Value;
				Choice["label"] = DeclaredText(Model, "selection." + NameToText(Field.Name) + "." + Value, Label);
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
			if (const Core::FRegistry::FSetting* Setting = GAskingEnv ? GAskingEnv->ModelRegistry->SettingOf(Field.Name) : nullptr; Setting && Setting->Model == Model)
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
			Json["order"] = Model->OrderSpec.empty() ? "id" : Model->OrderSpec;
			Json["abstract"] = Model->bAbstract;
			Json["transient"] = Model->bTransient;
			return Json;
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

	// The models that are there for the person asking, each in a line.
	FJson ModelsJson(FRequest& ClientRequest)
	{
		FJson Out = FJson::array();
		for (const auto& Model : ClientRequest.Env->ModelRegistry->Models)
		{
			if (Core::KnowsModel(ClientRequest.Env, Model.get()))
			{
				Out.push_back(ModelSummary(Model.get()));
			}
		}
		return Out;
	}

	// What the person asking may do with the model's records besides reading them, by the rights
	// of their roles: a client leaves out the buttons that would be refused. A record rule may
	// still refuse a single record; that is found when it is tried.
	FJson MayJson(const FModelClass* Model)
	{
		FJson Json = FJson::object();
		Json["create"] = GAskingEnv && Core::IsOperationAllowed(GAskingEnv, Model, ST_PERM_CREATE);
		Json["write"] = GAskingEnv && Core::IsOperationAllowed(GAskingEnv, Model, ST_PERM_WRITE);
		Json["unlink"] = GAskingEnv && Core::IsOperationAllowed(GAskingEnv, Model, ST_PERM_UNLINK);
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
		FJson Methods = FJson::array();
		for (uint32_t Id = 1; Id < Model->ChainOwner.size(); ++Id)
		{
			if (Model->ChainOwner[Id].empty())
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
				Method["apps"] = Model->ChainOwner[Id]; // newest override first
			}
			Methods.push_back(std::move(Method));
		}
		Json["methods"] = std::move(Methods);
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
			for (const FAppDef* AppDef : ClientRequest.Env->ModelRegistry->Apps)
			{
				Apps.push_back(AppDef->Name);
			}
			Json["installed"] = std::move(Apps);
		}
		Json["default_limit"] = DefaultLimit;
		const FModelClass* const Inbox = ClientRequest.Env->ModelRegistry->Get(FindPermanentName("mail.notification"));
		Json["inbox"] = Inbox && IsOperationAllowed(ClientRequest.Env, Inbox, ST_PERM_READ); // whether the top bar's bell and clock have something to show this person
		Json["languages"] = Host::Languages();                                               // those the apps have texts for, besides the one they are written in
		return Json;
	}

	// What an app says it is for, in the language of the request.
	static std::string AppSummary(const Host::FAppInfo& App)
	{
		return Host::Translate(Core::GLang, "app." + App.Name, "summary", App.Summary);
	}

	// Every app whose library is in the folder: its state ("installed", "off", "uninstalled", or
	// "refused" with the reason), the newer version that waits ("newer"), and which apps need it.
	FJson AppsJson()
	{
		FJson Out = FJson::array();
		const std::vector<Host::FAppInfo> Apps = Host::Apps();
		for (const Host::FAppInfo& Info : Apps)
		{
			FJson NeededBy = FJson::array(); // of those in use: they keep it from being removed
			for (const Host::FAppInfo& Other : Apps)
			{
				if (Other.State != "uninstalled" && std::find(Other.Depends.begin(), Other.Depends.end(), Info.Name) != Other.Depends.end())
				{
					NeededBy.push_back(Other.Name);
				}
			}
			Out.push_back({{"name", Info.Name}, {"version", Info.Version}, {"newer", Info.Newer}, {"summary", AppSummary(Info)}, {"icon", Host::Picture(Info.Name, "static/icon.svg")}, {"depends", Info.Depends}, {"needed_by", std::move(NeededBy)}, {"state", Info.State}, {"installed", Info.State == "installed"}});
		}
		for (const Host::FRefused& Each : Host::Refused())
		{
			Out.push_back({{"name", Each.Name}, {"state", "refused"}, {"why", Each.Why}, {"weak", Each.bWeak}, {"installed", false}});
		}
		return Out;
	}

	// What uninstalling an app would delete, for the question that is asked first: its models that have
	// records, with how many, the most first.
	static FReply WhatGoes(const std::string& App)
	{
		std::vector<Host::FDeletedRecords> Deleted;
		std::string ErrorText;
		if (!Host::WhatUninstallDeletes(App, Deleted, ErrorText))
		{
			RefuseRequest(422, ErrorText);
		}
		std::ranges::stable_sort(Deleted, std::ranges::greater{}, &Host::FDeletedRecords::Count);
		FJson Out = FJson::object();
		Out["records"] = FJson::array();
		for (const Host::FDeletedRecords& One : Deleted)
		{
			if (One.Count)
			{
				Out["records"].push_back({{"model", One.Model}, {"description", One.Description}, {"count", One.Count}});
			}
		}
		return Reply(Out);
	}

	// Uninstalling deletes all the app keeps, for good: whoever asks for it has to name the app once more.
	static void RequireConfirmed(const std::string& App, const std::string& Body)
	{
		const FJson Given = FJson::parse(Body, nullptr, false);
		if (!Given.contains("confirm") || Given["confirm"] != App)
		{
			RefuseRequest(422, "uninstalling '" + App + "' deletes all its records for good: confirm it with its name, {\"confirm\": \"" + App + "\"}");
		}
	}

	// Does one thing to the apps; what it found goes into `Out`. False when it could not be done, with the reason.
	static bool CarryOut(const std::string& Action, const std::string& App, FJson& Out, std::string& ErrorText)
	{
		if (Action == "look" && App.empty())
		{
			std::vector<std::string> Errors; // each is in the list too, as a refused library
			Out["found"] = Host::LookAgain(Errors);
			return true;
		}
		if (!App.empty() && Action == "install")
		{
			return Host::Install({App}, ErrorText);
		}
		if (!App.empty() && Action == "upgrade")
		{
			return Host::Upgrade({App}, ErrorText);
		}
		if (!App.empty() && Action == "uninstall")
		{
			return Host::Uninstall(App, ErrorText);
		}
		if (!App.empty() && Action == "run_anyway")
		{
			return Host::RunWeak(App, ErrorText);
		}
		RefuseRequest(404, "under /api/apps there are look, <app>/install, <app>/upgrade, <app>/what_goes, <app>/uninstall and <app>/run_anyway");
	}

	// POST /api/apps/look                  looks through the folder again, for new apps and newer versions
	// POST /api/apps/<app>/install         with the apps it needs
	// POST /api/apps/<app>/upgrade         to the newer version that waits; without one, its data files again
	// POST /api/apps/<app>/what_goes       what uninstalling it would delete; changes nothing
	// POST /api/apps/<app>/uninstall       {"confirm": "<app>"}: the app and all it keeps
	// POST /api/apps/<app>/run_anyway      a library that was refused for the protections it was built without
	// Only for administrators (Settings), to anyone else there is no such path. A library is never
	// taken from a request: only the folder on the server is looked at. Answers {"apps": [...], "found": [...]}.
	FReply ChangeApps(const Core::Auth::FWho& Who, const std::string& Method, const std::vector<std::string>& Parts, const std::string& Body)
	{
		const std::string Action = Parts.size() > 4 ? "" : Parts.back(), App = Parts.size() == 4 ? Parts[2] : "";
		{
			const FInside Inside;
			const FRequest ClientRequest(Who);
			if (!IsAdministrator())
			{
				RefuseRequest(404, NoSuchPath(Parts[1]));
			}
			if (Method != "POST")
			{
				RefuseRequest(405, "use POST to change the apps");
			}
			if (Action == "what_goes" && !App.empty())
			{
				return WhatGoes(App);
			}
		}
		if (Action == "uninstall" && !App.empty())
		{
			RequireConfirmed(App, Body);
		}
		FJson Out = FJson::object();
		std::string ErrorText;
		const FAlone Alone;
		if (!CarryOut(Action, App, Out, ErrorText))
		{
			RefuseRequest(422, ErrorText);
		}
		std::cerr << "strata server: user " << Who.Uid << ": apps, " << Action << " " << App << "\n"; // who changed what the server runs
		const FSpoken Language(FJson::parse(Body, nullptr, false));
		Out["apps"] = AppsJson();
		return Reply(Out);
	}

} // namespace Strata::Server
