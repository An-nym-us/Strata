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
		bool Remote(const std::string& Name, uint64_t Sig)
		{
			if (Name.empty() || Name[0] == '_')
			{
				return false;
			}
			for (uint64_t Code : ArgCodes(Sig))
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

		FJson FieldJson(const FModelClass* Model, const Core::FField& Field)
		{
			FJson Json = FJson::object();
			const std::string Name = NameToText(Field.Name);
			Json["name"] = Name;
			Json["type"] = TypeName(Field.Type);
			Json["label"] = Shown(Model, "field." + Name, Field.Label);
			if (!Field.Help.empty())
			{
				Json["help"] = Shown(Model, "help." + Name, Field.Help);
			}
			Json["required"] = Field.Required();
			// A computed field is only read, unless a value set on it goes somewhere: a related field
			// declared with Readonly(false) (a company's name), or one with an inverse method.
			Json["readonly"] = (Field.Flags & ST_FF_READONLY) != 0 || (Field.Computed() && !Field.bWriteThrough && Field.InverseName.empty());
			Json["searchable"] = !Field.Computed() || Field.Stored();
			if (Field.Comodel)
			{
				Json["model"] = NameToText(Field.Comodel);
				if (Field.Type == ST_F_MANY2ONE && Field.Co && GAsking && Core::Allowed(GAsking, Field.Co, ST_PERM_READ))
				{ // the person asking may read such records: a screen can offer to open the one linked
					Json["open"] = true;
				}
				static const st_name ColorField = MakePermanentName("color");
				const int Color = Field.Co ? Field.Co->Find(ColorField) : -1;
				if (Color >= 0 && Field.Co->Fields[static_cast<size_t>(Color)].Type == ST_F_INT) // untested (>= as >): a model's first field is its name, not its colour
				{                                                                                // a tag, or a bar of a calendar, is drawn in the linked record's colour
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
			if (!Field.Selection.empty())
			{
				FJson Choices = FJson::array();
				for (const auto& [Value, Label] : Field.Selection)
				{
					FJson Choice = FJson::object();
					Choice["value"] = Value;
					Choice["label"] = Shown(Model, "selection." + Name + "." + Value, Label);
					Choices.push_back(std::move(Choice));
				}
				Json["selection"] = std::move(Choices);
			}
			if (Field.bHasDefault)
			{
				Json["default"] = ValJson(Field.Def);
			}
			if (const Core::FRegistry::FSetting* Setting = GAsking ? GAsking->Reg->SettingOf(Field.Name) : nullptr; Setting && Setting->Model == Model)
			{ // a setting: whose it is (the database's, each company's, each user's), and that its value is never shown
				static constexpr const char* Levels[] = {"database", "company", "user"};
				Json["level"] = Levels[Setting->Level];
				Json["secret"] = Setting->bSecret;
			}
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
			if (Field.Computed())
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
			if (Field.bInherited)
			{
				Json["kept_on"] = NameToText(Field.ParentModel);
			}
			if (Administers())
			{
				Json["apps"] = Field.Apps;
			}
			return Json;
		}

		FJson ModelSummary(const FModelClass* Model)
		{
			FJson Json = FJson::object();
			Json["model"] = Model->NameS;
			Json["description"] = Shown(Model, "model", Model->Description);
			Json["order"] = Model->OrderSpec.empty() ? "id" : Model->OrderSpec;
			Json["abstract"] = Model->bAbstract;
			Json["transient"] = Model->bTransient;
			return Json;
		}

	} // namespace

	std::vector<uint64_t> ArgCodes(uint64_t Sig)
	{
		std::vector<uint64_t> Codes;
		for (Sig >>= 4; Sig; Sig >>= 4)
		{
			Codes.push_back(Sig & 15);
		}
		return Codes;
	}

	// What a model shows people, in the language of the request (the context value
	// "lang"). The texts are keyed by model: "field.<name>" is a field's label,
	// "help.<name>" its help, "selection.<name>.<value>" a choice, "model" the
	// model's own description.
	std::string Shown(const FModelClass* Model, const std::string& Key, const std::string& Source)
	{
		if (Core::GLang.empty() || Source.empty())
		{
			return Source;
		}
		const std::string* Text = Core::TextFor(Core::GLang, Model->NameS, Key, Source);
		return Text ? *Text : Source;
	}

	// The models that are there for the person asking, each in a line.
	FJson ModelsJson(FRequest& Rq)
	{
		FJson Out = FJson::array();
		for (const auto& Model : Rq.Env->Reg->Models)
		{
			if (Core::KnowsModel(Rq.Env, Model.get()))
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
		Json["create"] = GAsking && Core::Allowed(GAsking, Model, ST_PERM_CREATE);
		Json["write"] = GAsking && Core::Allowed(GAsking, Model, ST_PERM_WRITE);
		Json["unlink"] = GAsking && Core::Allowed(GAsking, Model, ST_PERM_UNLINK);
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
			if (Seen(Model, Field))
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
			const uint64_t Sig = MethodSig(Id);
			const std::string Name = NameToText(MethodName(Id));
			FJson Method = FJson::object();
			Method["name"] = Name;
			FJson Args = FJson::array();
			for (uint64_t Code : ArgCodes(Sig))
			{
				Args.push_back(SigName(Code));
			}
			Method["args"] = std::move(Args);
			Method["returns"] = SigName(Sig & 15);
			Method["remote"] = Remote(Name, Sig);
			if (Administers())
			{
				Method["apps"] = Model->ChainOwner[Id]; // newest override first
			}
			Methods.push_back(std::move(Method));
		}
		Json["methods"] = std::move(Methods);
		return Json;
	}

	FJson InfoJson(FRequest& Rq)
	{
		FJson Json = FJson::object();
		Json["name"] = "strata";
		Json["interface"] = STRATA_ABI_VERSION;
		if (Administers())
		{
			FJson Apps = FJson::array();
			for (const FAppDef* AppDef : Rq.Env->Reg->Apps)
			{
				Apps.push_back(AppDef->Name);
			}
			Json["installed"] = std::move(Apps);
		}
		Json["default_limit"] = DefaultLimit;
		const FModelClass* const Inbox = Rq.Env->Reg->Get(FindPermanentName("mail.notification"));
		Json["inbox"] = Inbox && Allowed(Rq.Env, Inbox, ST_PERM_READ); // whether the top bar's bell and clock have something to show this person
		Json["languages"] = Host::Languages();                         // those the apps have texts for, besides the one they are written in
		return Json;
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
			Out.push_back({{"name", Info.Name}, {"version", Info.Version}, {"newer", Info.Newer}, {"summary", Info.Summary}, {"depends", Info.Depends}, {"needed_by", std::move(NeededBy)}, {"state", Info.State}, {"installed", Info.State == "installed"}});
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
		std::string Err;
		if (!Host::WhatUninstallDeletes(App, Deleted, Err))
		{
			Fail(422, Err);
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
			Fail(422, "uninstalling '" + App + "' deletes all its records for good: confirm it with its name, {\"confirm\": \"" + App + "\"}");
		}
	}

	// Does one thing to the apps; what it found goes into `Out`. False when it could not be done, with the reason.
	static bool CarryOut(const std::string& Action, const std::string& App, FJson& Out, std::string& Err)
	{
		if (Action == "look" && App.empty())
		{
			std::vector<std::string> Errors; // each is in the list too, as a refused library
			Out["found"] = Host::LookAgain(Errors);
			return true;
		}
		if (!App.empty() && Action == "install")
		{
			return Host::Install({App}, Err);
		}
		if (!App.empty() && Action == "upgrade")
		{
			return Host::Upgrade({App}, Err);
		}
		if (!App.empty() && Action == "uninstall")
		{
			return Host::Uninstall(App, Err);
		}
		if (!App.empty() && Action == "run_anyway")
		{
			return Host::RunWeak(App, Err);
		}
		Fail(404, "under /api/apps there are look, <app>/install, <app>/upgrade, <app>/what_goes, <app>/uninstall and <app>/run_anyway");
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
			const FRequest Rq(Who);
			if (!Administers())
			{
				Fail(404, NoSuchPath(Parts[1]));
			}
			if (Method != "POST")
			{
				Fail(405, "use POST to change the apps");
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
		std::string Err;
		const FAlone Alone;
		if (!CarryOut(Action, App, Out, Err))
		{
			Fail(422, Err);
		}
		std::cerr << "strata server: user " << Who.Uid << ": apps, " << Action << " " << App << "\n"; // who changed what the server runs
		Out["apps"] = AppsJson();
		return Reply(Out);
	}

} // namespace Strata::Server
