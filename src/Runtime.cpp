// Process-wide state: interned names, mounted apps, the database, and the
// function table handed to apps.
#include "Core.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <mutex>
#include <shared_mutex>
#include <sstream>

#ifdef _WIN32
#	define NOMINMAX
#	define WIN32_LEAN_AND_MEAN
#	include <windows.h>
#else
#	include <dlfcn.h>
#endif

// Written by the build (strata_pack_files): the words of the base app in other languages, src/i18n/*.po.
void StrataBaseFiles(::Strata::FApp& App);

namespace Strata::Core
{

	// ---- names and methods ----------------------------------------------------------

	namespace
	{

		struct FMethodTable
		{
			std::mutex Mutex;
			struct FInfo
			{
				st_name Name;
				uint64_t MethodSignature;
			};
			std::vector<FInfo> List{FInfo{0, 0}};
			std::unordered_map<st_name, uint32_t> ByName;
		};
		FMethodTable& Methods()
		{
			static FMethodTable Table;
			return Table;
		}

	} // namespace

	std::string Lower(std::string_view Text)
	{
		std::string Out(Text);
		std::transform(Out.begin(), Out.end(), Out.begin(), [](char Character)
		{ return static_cast<char>(Character >= 'A' && Character <= 'Z' ? Character + 32 : Character); });
		return Out;
	}

	uint32_t MethodId(st_name Name, uint64_t MethodSignature)
	{
		FMethodTable& Table = Methods();
		std::lock_guard Lock(Table.Mutex);
		auto FoundEntry = Table.ByName.find(Name);
		if (FoundEntry != Table.ByName.end())
		{
			return Table.List[FoundEntry->second].MethodSignature == MethodSignature ? FoundEntry->second : 0;
		}
		Table.List.push_back({Name, MethodSignature});
		uint32_t Id = static_cast<uint32_t>(Table.List.size() - 1);
		Table.ByName[Name] = Id;
		return Id;
	}

	void ForgetMethodsAfter(uint32_t Count)
	{
		FMethodTable& Table = Methods();
		std::lock_guard Lock(Table.Mutex);
		while (Table.List.size() > Count + size_t{1})
		{
			Table.ByName.erase(Table.List.back().Name);
			Table.List.pop_back();
		}
	}

	uint32_t MethodFind(st_name Name)
	{
		FMethodTable& Table = Methods();
		std::lock_guard Lock(Table.Mutex);
		auto FoundEntry = Table.ByName.find(Name);
		return FoundEntry == Table.ByName.end() ? 0 : FoundEntry->second;
	}

	uint32_t MethodCount()
	{
		FMethodTable& Table = Methods();
		std::lock_guard Lock(Table.Mutex);
		return static_cast<uint32_t>(Table.List.size() - 1);
	}

	uint64_t MethodSig(uint32_t Id)
	{
		FMethodTable& Table = Methods();
		std::lock_guard Lock(Table.Mutex);
		return Id < Table.List.size() ? Table.List[Id].MethodSignature : 0;
	}

	st_name MethodName(uint32_t Id)
	{
		FMethodTable& Table = Methods();
		std::lock_guard Lock(Table.Mutex);
		return Id < Table.List.size() ? Table.List[Id].Name : 0;
	}

	// ---- library loading --------------------------------------------------------------

	namespace
	{

#ifdef _WIN32
		void* LibOpen(const std::string& Path, std::string& ErrorText)
		{
			int Count = MultiByteToWideChar(CP_UTF8, 0, Path.c_str(), -1, nullptr, 0);
			std::wstring Wide(static_cast<size_t>(Count > 0 ? Count : 1), L'\0');
			MultiByteToWideChar(CP_UTF8, 0, Path.c_str(), -1, Wide.data(), Count);
			// For a damaged file Windows would open a window on the server's screen and wait for somebody to
			// close it, with every request behind it.
			DWORD Was = 0;
			SetThreadErrorMode(SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX, &Was); // untested: what it prevents is a window on the server's screen
			HMODULE Handle = LoadLibraryW(Wide.c_str());
			const DWORD Why = GetLastError();
			SetThreadErrorMode(Was, nullptr); // untested: puts back how this thread shows errors, which nothing here asks for
			if (!Handle)
			{
				ErrorText = "the system could not load it (error " + std::to_string(Why) + ")";
			}
			return Handle;
		}
		void* LibSymbol(void* Handle, const char* Name)
		{
			return reinterpret_cast<void*>(GetProcAddress(static_cast<HMODULE>(Handle), Name));
		}
		void LibClose(void* Handle)
		{
			FreeLibrary(static_cast<HMODULE>(Handle));
		}
#else
		void* LibOpen(const std::string& Path, std::string& ErrorText)
		{
			void* Handle = dlopen(Path.c_str(), RTLD_NOW | RTLD_LOCAL);
			if (!Handle)
			{
				ErrorText = std::string("the system could not load it (") + dlerror() + ")";
			}
			return Handle;
		}
		void* LibSymbol(void* Handle, const char* Name)
		{
			return dlsym(Handle, Name);
		}
		void LibClose(void* Handle)
		{
			dlclose(Handle);
		}
#endif

		FAppDef* AppDefinitionOf(st_appdef* AppDef)
		{
			return reinterpret_cast<FAppDef*>(AppDef);
		}
		FModelDef* ModelDefinitionOf(st_modeldef* ModelDef)
		{
			return reinterpret_cast<FModelDef*>(ModelDef);
		}

		// ---- host functions: definitions ----------------------------------------------------

		st_name STRATA_CALL ApiIntern(const char* Text, uint64_t TextLength)
		{
			return MakePermanentName(std::string_view(Text, static_cast<size_t>(TextLength)));
		}
		st_str STRATA_CALL ApiNameStr(st_name Name)
		{
			return NameToTextView(Name);
		}
		uint32_t STRATA_CALL ApiMethodId(st_name Name, uint64_t MethodSignature)
		{
			return MethodId(Name, MethodSignature);
		}

		st_modeldef* STRATA_CALL ApiDefModel(st_appdef* AppDef, st_name Name, int Extends)
		{
			FAppDef* App = AppDefinitionOf(AppDef);
			App->Models.emplace_back();
			FModelDef& ModelDef = App->Models.back();
			ModelDef.App = App;
			ModelDef.Name = Name;
			ModelDef.bExtends = Extends != 0;
			return reinterpret_cast<st_modeldef*>(&ModelDef);
		}
		void STRATA_CALL ApiDefInherit(st_modeldef* ModelDef, st_name Parent)
		{
			ModelDefinitionOf(ModelDef)->Inherit.push_back(Parent);
		}
		void STRATA_CALL ApiDefDelegate(st_modeldef* ModelDef, st_name Parent, st_name Link)
		{
			ModelDefinitionOf(ModelDef)->Delegates.emplace_back(Parent, Link);
		}
		void STRATA_CALL ApiDefAttr(st_modeldef* ModelDef, st_name Key, st_value Value)
		{
			ModelDefinitionOf(ModelDef)->Attributes.emplace_back(Key, FVal::From(Value));
		}
		void STRATA_CALL ApiDefConstraint(st_modeldef* ModelDef, uint32_t Kind, st_name Name, const st_name* Fields, uint32_t FieldCount, const st_domain* Check,
		                                  const char* Message, uint64_t Length)
		{
			FConstraintDef Rule;
			Rule.Kind = Kind;
			Rule.Name = Name;
			Rule.Fields.assign(Fields, Fields + FieldCount);
			Rule.Message.assign(Message ? Message : "", Message ? static_cast<size_t>(Length) : 0);
			Rule.Check = KeepConditions(Check);
			ModelDefinitionOf(ModelDef)->Constraints.push_back(std::move(Rule));
		}
		void STRATA_CALL ApiDefRule(st_modeldef* ModelDef, st_name Key, st_name TextKey, const char* Sentence, uint64_t Length, const st_domain* Domain, uint32_t Perms,
		                            uint32_t Flags)
		{
			FRecordRuleDef Rule;
			Rule.Key = Key;
			Rule.TextKey = TextKey ? NameToText(TextKey) : std::string();
			Rule.Sentence.assign(Sentence ? Sentence : "", Sentence ? static_cast<size_t>(Length) : 0);
			Rule.Domain = KeepConditions(Domain);
			Rule.Perms = Perms;
			Rule.Flags = Flags;
			ModelDefinitionOf(ModelDef)->RecordRules.push_back(std::move(Rule)); // checked when the registry is built
		}
		void STRATA_CALL ApiDefRuleOn(st_modeldef* ModelDef, st_name Key, st_name Role, uint32_t Mode)
		{
			ModelDefinitionOf(ModelDef)->RuleSwitches.push_back({NameToText(Key), NameToText(Role), Mode}); // the role is looked up when the app is installed
		}
		void STRATA_CALL ApiDefField(st_modeldef* ModelDef, st_name Field, uint32_t Type)
		{
			FFieldDef& FieldDef = ModelDefinitionOf(ModelDef)->Field(Field);
			if (Type != ST_F_KEEP)
			{
				FieldDef.Type = Type;
			}
		}
		void STRATA_CALL ApiDefFieldAttr(st_modeldef* ModelDef, st_name Field, st_name Key, st_value Value)
		{
			ModelDefinitionOf(ModelDef)->Field(Field).Attributes.emplace_back(Key, FVal::From(Value));
		}
		void STRATA_CALL ApiDefMethod(st_modeldef* ModelDef, uint32_t Method, void* FunctionPointer, st_thunk Thunk)
		{
			if (!Method || !FunctionPointer || !Thunk)
			{
				ModelDefinitionOf(ModelDef)->App->Error = "a method was registered without a valid key or implementation";
				return;
			}
			ModelDefinitionOf(ModelDef)->Methods.push_back({Method, FunctionPointer, Thunk});
		}
		void STRATA_CALL ApiDefService(st_appdef* AppDef, st_name Name, uint32_t Scope, st_service_new Make, st_service_free Free)
		{
			AppDefinitionOf(AppDef)->Services.push_back({Name, Scope, Make, Free});
		}
		void STRATA_CALL ApiDefHook(st_appdef* AppDef, uint32_t Kind, st_hook_fn FunctionPointer)
		{
			AppDefinitionOf(AppDef)->Hooks.push_back({Kind, FunctionPointer});
		}
		void STRATA_CALL ApiDefSubscribe(st_appdef* AppDef, st_name Event, st_event_fn FunctionPointer, void* User)
		{
			AppDefinitionOf(AppDef)->Subs.push_back({Event, FunctionPointer, User});
		}
		void STRATA_CALL ApiDefFail(st_appdef* AppDef, const char* MessageText, uint64_t TextLength)
		{
			AppDefinitionOf(AppDef)->Error.assign(MessageText, static_cast<size_t>(TextLength));
		}
		void STRATA_CALL ApiDefData(st_appdef* AppDef, const char* Name, uint64_t NameLen, const char* Bytes, uint64_t TextLength)
		{
			const FAppDef::FFile File{std::string(Name, static_cast<size_t>(NameLen)), std::string_view(Bytes, static_cast<size_t>(TextLength))};
			FAppDef* const App = AppDefinitionOf(AppDef);
			(File.Name.rfind("static/", 0) == 0 ? App->Pictures : App->Data).push_back(File);
		}
		void STRATA_CALL ApiDefTexts(st_appdef* AppDef, const char* Lang, uint64_t LangLen, const char* Bytes, uint64_t TextLength)
		{
			AppDefinitionOf(AppDef)->Texts.push_back({std::string(Lang, static_cast<size_t>(LangLen)), std::string_view(Bytes, static_cast<size_t>(TextLength))});
		}
		void STRATA_CALL ApiDefMigration(st_appdef* AppDef, const char* Version, uint64_t TextLength, st_hook_fn FunctionPointer)
		{
			AppDefinitionOf(AppDef)->Migrations.push_back({std::string(Version, static_cast<size_t>(TextLength)), FunctionPointer});
		}
		st_str STRATA_CALL ApiTranslate(st_env* RawEnv, const char* Namespace, uint64_t NamespaceLen, const char* Key, uint64_t KeyLen, const char* Source, uint64_t SourceLen)
		{
			static const st_name LangKey = MakePermanentName("lang");
			std::string_view Lang = GLang;
			if (RawEnv)
			{
				const FVal* Set = Owner(RawEnv)->ContextValue(LangKey);
				Lang = Set && Set->IsText() ? std::string_view(Set->StringValue) : std::string_view();
			}
			if (!Lang.empty())
			{
				if (const std::string* Text = TextFor(Lang, std::string_view(Namespace, static_cast<size_t>(NamespaceLen)), std::string_view(Key, static_cast<size_t>(KeyLen)),
				                                      std::string_view(Source, static_cast<size_t>(SourceLen))))
				{
					return st_str{Text->data(), Text->size()};
				}
			}
			return st_str{Source, SourceLen};
		}

		// ---- host functions: services, events, settings ---------------------------------------

		void* STRATA_CALL ApiService(st_env* RawEnv, st_name Name)
		{
			const FEntry Env = Enter(RawEnv);
			if (auto FoundEntry = Env->Services.find(Name); FoundEntry != Env->Services.end())
			{
				return FoundEntry->second.first;
			}
			const auto Found = Env->ModelRegistry->Services.find(Name);
			if (Found == Env->ModelRegistry->Services.end())
			{
				Env->SetError("no installed app provides the service '" + NameToText(Name) + "'");
				return nullptr;
			}
			// Services kept for the whole database or process are shared by every thread;
			// what they do with their own data is theirs to guard.
			const FServiceDef& Declared = *Found->second;
			FRuntime& Runtime = TheRuntime();
			std::lock_guard Lock(Runtime.SharedMu);
			auto& Shared = (Declared.Scope == ST_SCOPE_DATABASE ? Env->OwningDatabase->Services : Runtime.Services).Made;
			if (const auto FoundEntry = Shared.find(&Declared); FoundEntry != Shared.end())
			{
				return FoundEntry->second;
			}
			void* Pointer = Declared.Make ? Declared.Make() : nullptr;
			if (!Pointer)
			{
				Env->SetError("service '" + NameToText(Name) + "' could not be created");
				return nullptr;
			}
			if (Declared.Scope == ST_SCOPE_REQUEST)
			{
				Env->Services[Name] = {Pointer, Declared.Free};
			}
			else
			{
				Shared[&Declared] = Pointer;
			}
			return Pointer;
		}

		void STRATA_CALL ApiEmit(st_env* RawEnv, st_name Event, const st_value* Args, uint32_t Count)
		{
			const FEntry Env = Enter(RawEnv);
			auto FoundEntry = Env->ModelRegistry->Subs.find(Event);
			if (FoundEntry == Env->ModelRegistry->Subs.end())
			{
				return;
			}
			for (const FSubDef& Sub : FoundEntry->second)
			{
				Sub.FunctionPointer(RawEnv, Sub.User, Args, Count);
				if (Env->Abi.error)
				{
					return;
				}
			}
		}

		int STRATA_CALL ApiSettingGet(st_env* RawEnv, st_name Key, st_value* Out)
		{
			const FEntry Env = Enter(RawEnv);
			try
			{
				const FVal Value = ReadSetting(Env, Key);
				*Out = Value.View();
				if (Value.IsText())
				{
					Out->u.s = Env->Blob(Value.StringValue)->data; // the caller's own copy
				}
				return 1;
			}
			catch (const std::exception& Problem)
			{
				Env->Fail(Problem);
				return 0;
			}
		}
		int STRATA_CALL ApiSettingSet(st_env* RawEnv, st_name Key, st_value Value)
		{
			const FEntry Env = Enter(RawEnv);
			try
			{
				WriteSetting(Env, Key, FVal::From(Value));
				return 1;
			}
			catch (const std::exception& Problem)
			{
				Env->Fail(Problem);
				return 0;
			}
		}

		void STRATA_CALL ApiLog(int Level, const char* MessageText, uint64_t TextLength)
		{
			std::fprintf(stderr, "[strata %s] %.*s\n", Level >= 2 ? "error" : "info", static_cast<int>(TextLength), MessageText);
		}

	} // namespace

	void RunOwn(FEnv& Env, st_hook_fn FunctionPointer, const std::string& Where)
	{
		FunctionPointer(Env.Raw());
		if (Env.Abi.error)
		{
			Env.Abi.error = 0;
			throw FError(Where + ": " + Env.Error);
		}
	}

	void RunHooks(FEnv& Env, const FAppDef& App, uint32_t Kind)
	{
		for (const FHookDef& Hook : App.Hooks)
		{
			if (Hook.Kind == Kind)
			{
				RunOwn(Env, Hook.FunctionPointer, "app '" + App.Name + "'");
			}
		}
	}

	FServices::~FServices()
	{
		for (const auto& [Declared, Service] : Made)
		{
			if (Declared->Free) // untested: an app written with the headers always gives one; the interface allows none
			{
				Declared->Free(Service);
			}
		}
	}

	void FDatabase::FreeServicesGone()
	{
		std::set<const FServiceDef*> Declared;
		for (const auto& [Name, Service] : ModelRegistry->Services)
		{
			Declared.insert(Service);
		}
		std::lock_guard Lock(TheRuntime().SharedMu);
		std::erase_if(Services.Made, [&](const auto& One)
		{
			if (Declared.count(One.first))
			{
				return false;
			}
			if (One.first->Free) // untested: an app written with the headers always gives one; the interface allows none
			{
				One.first->Free(One.second);
			}
			return true;
		});
	}

	// ---- runtime -----------------------------------------------------------------------

	FRuntime::FRuntime()
	{
		Api.abi_version = STRATA_ABI_VERSION;
		Api.struct_size = sizeof(st_host_api);
		Api.make_permanent_name = &ApiIntern;
		Api.name_str = &ApiNameStr;
		Api.method_id = &ApiMethodId;
		Api.def_model = &ApiDefModel;
		Api.def_inherit = &ApiDefInherit;
		Api.def_delegate = &ApiDefDelegate;
		Api.def_attr = &ApiDefAttr;
		Api.def_constraint = &ApiDefConstraint;
		Api.def_rule = &ApiDefRule;
		Api.def_rule_on = &ApiDefRuleOn;
		Api.def_field = &ApiDefField;
		Api.def_field_attr = &ApiDefFieldAttr;
		Api.def_method = &ApiDefMethod;
		Api.def_service = &ApiDefService;
		Api.def_hook = &ApiDefHook;
		Api.def_subscribe = &ApiDefSubscribe;
		Api.def_fail = &ApiDefFail;
		Api.def_data = &ApiDefData;
		Api.def_texts = &ApiDefTexts;
		Api.def_migration = &ApiDefMigration;
		Api.translate = &ApiTranslate;
		Api.service = &ApiService;
		Api.emit = &ApiEmit;
		Api.setting_get = &ApiSettingGet;
		Api.setting_set = &ApiSettingSet;
		Api.log = &ApiLog;
		FillEnvApi(Api);

		Strata::GApi = &Api;
		Detail::BindKeys(); // the host's own method and field keys
		Apps.emplace_back();
		DefineBaseApp(Apps.back());
		DefineBaseModels(Apps.back());
		ByName["base"] = &Apps.back();
		Strata::FApp BaseApp(reinterpret_cast<st_appdef*>(&Apps.back()));
		StrataBaseFiles(BaseApp);
		for (const FAppDef::FFile& Table : Apps.back().Texts)
		{
			AddTexts(*this, Table.Name, Table.Bytes);
		}
	}

	FRuntime::~FRuntime()
	{
		Database.reset();
		// Mounted libraries are deliberately left loaded until the process exits.
	}

	FRuntime& TheRuntime()
	{
		static FRuntime Runtime;
		return Runtime;
	}

	static constexpr const char* BuiltIn = "(built in)"; // the path of an app compiled into the program

	// What a library says about itself; nullptr, with the reason, when this host cannot read it.
	static const st_app_info* InfoOf(st_entry_fn Entry, std::string& ErrorText)
	{
		const st_app_info* Info = Entry();
		if (!Info)
		{
			ErrorText = "its entry point returned nothing";
			return nullptr;
		}
		// The first two fields are checked before anything else is trusted.
		if (Info->abi_version != STRATA_ABI_VERSION)
		{
			ErrorText = "it was built for Strata interface v" + std::to_string(Info->abi_version) + ", this host speaks v" +
			            std::to_string(STRATA_ABI_VERSION) + (Info->abi_version < STRATA_ABI_VERSION ? ": it is stale, rebuild it" : "");
			return nullptr;
		}
		if (Info->struct_size != sizeof(st_app_info) || Info->layout_hash != STRATA_LAYOUT_HASH)
		{
			ErrorText = "its data layout does not match this host (different SDK headers or struct packing settings)";
			return nullptr;
		}
		if (!Info->name || !*Info->name || !Info->define)
		{
			ErrorText = "it does not declare an app name";
			return nullptr;
		}
		return Info;
	}

	const std::string* FRuntime::NewestOf(const std::string& Name) const
	{
		const auto Waiting = Newer.find(Name);
		const auto Had = ByName.find(Name);
		return Waiting != Newer.end() ? &Waiting->second->Version : Had != ByName.end() ? &Had->second->Version
		                                                                                : nullptr;
	}

	bool FRuntime::RegisterEntry(st_entry_fn Entry, const std::string& Path, void* Library, std::string& ErrorText)
	{
		const st_app_info* Info = InfoOf(Entry, ErrorText);
		if (!Info)
		{
			return false;
		}
		if (IsOutsideApps(Info->name))
		{
			ErrorText = "app names starting with '__' are kept for external ids made outside apps (__export__, __import__)";
			return false;
		}
		const std::string Given = Info->version ? Info->version : "";
		const auto Had = ByName.find(Info->name);
		if (Had != ByName.end())
		{
			const std::string& Best = *NewestOf(Info->name);
			if (Had->second->Path == BuiltIn || CompareVersions(Given, Best) <= 0) // untested (without "Had->second->Path == BuiltIn"): no test has a library named as an app built into the program
			{
				ErrorText = "an app named '" + std::string(Info->name) + "' is already mounted" + (Given == Best ? std::string() : ", at version " + Best + ", and this one is " + Given);
				return false;
			}
		}
		Apps.emplace_back();
		FAppDef& AppDef = Apps.back();
		AppDef.Name = Info->name;
		AppDef.Version = Info->version ? Info->version : "";
		AppDef.Summary = Info->summary ? Info->summary : "";
		AppDef.Path = Path;
		try
		{
			ReadDepends(AppDef, Info->depends ? Info->depends : "");
		}
		catch (const FError& Wrong)
		{
			ErrorText = Wrong.what();
			Apps.pop_back();
			return false;
		}
		AppDef.Library = Library;
		const uint32_t MethodsBefore = MethodCount();
		int Ok = Info->define(&Api, reinterpret_cast<st_appdef*>(&AppDef));
		if (!Ok || !AppDef.Error.empty())
		{
			ErrorText = AppDef.Error.empty() ? "its definition failed" : AppDef.Error;
			if (Had != ByName.end())
			{ // a method keeps the arguments it was first known with until the program ends
				ErrorText += ". Version " + Had->second->Version + " goes on; a version that declares a method differently is taken when the server starts again";
			}
			Apps.pop_back();
			ForgetMethodsAfter(MethodsBefore); // a corrected build may declare them otherwise
			return false;
		}
		Newer[AppDef.Name] = &AppDef;
		if (Had == ByName.end() || !Database || !(Database->Installed.count(AppDef.Name) || Database->Off.count(AppDef.Name)))
		{
			TakeNewer(AppDef.Name);
		}
		return true;
	}

	FAppDef* FRuntime::TakeNewer(const std::string& Name)
	{
		FAppDef* const Next = Newer.at(Name);
		FAppDef* const Was = std::exchange(ByName[Name], Next);
		Newer.erase(Name);
		for (const FAppDef::FFile& Table : Next->Texts)
		{
			AddTexts(*this, Table.Name, Table.Bytes);
		}
		return Was;
	}

	void FRuntime::PutBack(const std::string& Name, FAppDef* Older)
	{
		Newer[Name] = std::exchange(ByName[Name], Older);
		for (const FAppDef::FFile& Table : Older->Texts)
		{ // where the newer version worded a text differently, the older one's own wording is the one it asks with
			AddTexts(*this, Table.Name, Table.Bytes);
		}
	}

	// The database is kept in memory unless Host::Open() chose other storage first.
	FDatabase& FRuntime::OwningDatabase()
	{
		if (!Database)
		{
			auto Fresh = std::make_unique<FDatabase>();
			Fresh->Store = MakeMemoryStore();
			Fresh->Rebuild({"base"});
			Database = std::move(Fresh);
			SyncApps(*Database, Order({"base"}), FSync{});
		}
		return *Database;
	}

	std::unique_ptr<IStore> FDatabase::TakeConnection()
	{
		{
			std::lock_guard Lock(PoolMu);
			if (!Idle.empty())
			{
				std::unique_ptr<IStore> Connection = std::move(Idle.back());
				Idle.pop_back();
				return Connection;
			}
		}
		return Store->Connect();
	}

	IStore& FDatabase::LiveSchemaStore()
	{
		if (!Store->Alive()) // untested (always so): a new connection every time would only take longer
		{
			Store = Store->Connect();
			std::lock_guard Lock(PoolMu);
			Idle.clear();
		}
		return *Store;
	}

	static constexpr size_t KeptIdle = 8; // connections kept waiting; more than this are closed instead

	// A connection that waited may have been dropped by the server meanwhile (a restart) with no word
	// of it. Nothing has been asked of it yet, so the next one is taken, and at last a new one: the
	// request goes on as if nothing had happened (the owner, 2026-12-12). One that answers is not at fault.
	void FDatabase::Begin(std::unique_ptr<IStore>& Connection)
	{
		for (size_t Tries = 0;; ++Tries)
		{
			try
			{
				Connection->Begin();
				return;
			}
			catch (...)
			{
				if (Tries > KeptIdle || Connection->Alive()) // untested: a server that answers and still refuses to begin, or one that keeps dropping new connections
				{
					throw; // untested: as above
				}
			}
			Connection = TakeConnection();
		}
	}

	void FDatabase::LetIdleConnectionsGo()
	{
		const std::lock_guard Lock(PoolMu);
		Idle.clear(); // untested: see Uninstall
	}

	void FDatabase::GiveBack(std::unique_ptr<IStore> Connection)
	{
		if (!Connection || !Connection->Reusable())
		{
			return;
		}
		std::lock_guard Lock(PoolMu);
		if (Idle.size() < KeptIdle)
		{
			Idle.push_back(std::move(Connection));
		}
	}

	// Notes on each model the records that switched-off apps' data files made in it.
	static void MarkOffRecords(IStore& Store, const FRegistry& Next, const std::set<std::string>& Off)
	{
		// What switched-off apps' data files put in the models that stay (views that change other apps'
		// screens, menus, actions, jobs, records) is kept out of every search until they are back.
		const FModelClass* ExternalIds = Next.Get(MakePermanentName("ir.model.data"));
		if (!Off.empty() && ExternalIds)
		{
			FStoreTerm OffApps;
			OffApps.Group = FStoreTerm::Any;
			for (const std::string& App : Off)
			{
				FStoreTerm One;
				One.Column = "module";
				One.OperatorCode = ST_EQ;
				One.Value = FVal::OfStr(App);
				OffApps.Parts.push_back(std::move(One));
			}
			// access: none, the system reads which records switched-off apps made
			for (const std::vector<FVal>& Row : Store.Read(ExternalIds->Table, Store.Search(ExternalIds->Table, {OffApps}, {}), {"model", "res_id"}))
			{
				FModelClass* Model = Row.size() == 2 && !Row[1].IsNull() ? Next.Get(MakePermanentName(Row[0].Text())) : nullptr;
				if (Model && Model != ExternalIds)
				{
					Model->OffRecords.push_back(static_cast<st_id>(Row[1].IntValue));
				}
			}
		}
	}

	std::shared_ptr<FRegistry> MakeRegistry(const std::set<std::string>& Apps)
	{
		auto Made = std::make_shared<FRegistry>();
		for (FAppDef* AppDef : TheRuntime().Order(Apps))
		{
			Made->Apps.push_back(AppDef);
			for (const FModelDef& ModelDef : AppDef->Models)
			{
				Made->Add(ModelDef);
			}
		}
		Made->Setup();
		return Made;
	}

	void FDatabase::FinishMoves(bool bDone)
	{
		if (Moved.empty())
		{
			return;
		}
		FStoredParts Old;
		for (const FMovedColumn& One : Moved)
		{
			Old.Columns.emplace_back(One.Table, bDone ? One.From : One.To);
		}
		Moved.clear();
		Store->Begin(); // untested: only so that a failure leaves them all, and the wait for a table ends
		try
		{
			Store->DeleteStored(Old);
			Store->Commit();
		}
		catch (...) // untested: a server that fails just then; both columns are then there, and the next start copies again
		{
			Store->Rollback(); // untested: as above
			throw;             // untested: as above
		}
		LetIdleConnectionsGo(); // untested: they may have looked at the table as it was, and plan for it once more
	}

	void FDatabase::Rebuild(const std::set<std::string>& Want)
	{
		LiveSchemaStore();  // it may have waited for days since the last change of apps
		FinishMoves(false); // of a change of apps that failed
		const std::shared_ptr<FRegistry> Next = MakeRegistry(Want);
		EnsureTables(*Store, *Next, Moved);
		MarkOffRecords(*Store, *Next, Off);
		// Everything succeeded: swap. Environments already open keep the old registry.
		for (const FAppDef* AppDef : Next->Apps)
		{
			for (const FSubDef& Sub : AppDef->Subs)
			{
				Next->Subs[Sub.Event].push_back(Sub);
			}
			for (const FServiceDef& Declared : AppDef->Services)
			{
				Next->Services.emplace(Declared.Name, &Declared);
			}
		}
		std::set<std::string> Staying = Want; // a switched-off app stays installed
		Staying.insert(Off.begin(), Off.end());
		Store->SaveApps(Staying);
		ModelRegistry = Next;
		FreeServicesGone();
		++AccessGeneration; // the models and the rules apps declare changed: every user's access is worked out again
		Installed = Want;
	}

	std::filesystem::path PathFrom(const std::string& Utf8)
	{
		return std::filesystem::path(std::u8string(Utf8.begin(), Utf8.end()));
	}
	static std::string Utf8Of(const std::filesystem::path& Path)
	{
		const std::u8string Text = Path.u8string();
		return std::string(Text.begin(), Text.end());
	}
	bool IsGone(const std::string& Path)
	{
		std::error_code FileError;
		return !std::filesystem::exists(PathFrom(Path), FileError);
	}

	// "postgres:<settings>", "postgres[<schema>]:<settings>", or a postgres:// address.
	// The settings are passed to libpq untouched and are never put in an error message.
	static bool ParsePostgres(const std::string& Text, std::string& Conninfo, std::string& Schema)
	{
		if (Text.rfind("postgresql://", 0) == 0 || Text.rfind("postgres://", 0) == 0)
		{
			Conninfo = Text;
			return true;
		}
		if (Text.rfind("postgres", 0) != 0)
		{
			return false;
		}
		size_t At = 8;
		if (At < Text.size() && Text[At] == '[')
		{
			size_t End = Text.find(']', At);
			if (End == std::string::npos)
			{
				return false;
			}
			Schema = Text.substr(At + 1, End - At - 1);
			At = End + 1;
		}
		if (At >= Text.size() || Text[At] != ':')
		{
			return false;
		}
		Conninfo = Text.substr(At + 1);
		return true;
	}

#ifdef _WIN32
	namespace
	{
		// What a program or library is built with, as its own header says it (strata_target_flags).
		std::vector<const char*> ProtectionsMissing(uint32_t Has)
		{
			std::vector<const char*> Out;
			for (const auto& [Bit, Name] : {std::pair<uint32_t, const char*>{IMAGE_DLLCHARACTERISTICS_GUARD_CF, "control-flow guard"},
			                                {IMAGE_DLLCHARACTERISTICS_DYNAMIC_BASE, "a random address"},
			                                {IMAGE_DLLCHARACTERISTICS_HIGH_ENTROPY_VA, "a random address over the whole range"},
			                                {IMAGE_DLLCHARACTERISTICS_NX_COMPAT, "data that never runs as code"}})
			{
				if (!(Has & Bit))
				{
					Out.push_back(Name);
				}
			}
			return Out;
		}

		// The protections this program was built with and the library was not, read from the file: "" for
		// none, and for a file that is no library, which loading it says better.
		std::string WeakerThanHost(const std::string& Path)
		{
			std::ifstream In(PathFrom(Path), std::ios::binary);
			IMAGE_DOS_HEADER DosHeader{};
			IMAGE_NT_HEADERS64 NtHeaders{};
			In.read(reinterpret_cast<char*>(&DosHeader), sizeof(DosHeader));
			In.seekg(DosHeader.e_lfanew);
			In.read(reinterpret_cast<char*>(&NtHeaders), sizeof(NtHeaders));
			if (!In || DosHeader.e_magic != IMAGE_DOS_SIGNATURE || NtHeaders.Signature != IMAGE_NT_SIGNATURE || NtHeaders.OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) // untested (without "!In"): what could not be read is zeros, which no mark of a library is
			{
				return std::string();
			}
			const char* const Self = reinterpret_cast<const char*>(GetModuleHandleW(nullptr));
			const auto* const Mine = reinterpret_cast<const IMAGE_NT_HEADERS64*>(Self + reinterpret_cast<const IMAGE_DOS_HEADER*>(Self)->e_lfanew);
			std::string Out;
			// What this program lacks itself (a build made to measure a protection) is not asked of an app.
			for (const char* Name : ProtectionsMissing(NtHeaders.OptionalHeader.DllCharacteristics | ~static_cast<uint32_t>(Mine->OptionalHeader.DllCharacteristics)))
			{
				Out += (Out.empty() ? "" : ", ") + std::string(Name);
			}
			return Out;
		}
	} // namespace
#else
	// Linux says these things in other places of a library (its notes and segments): not read yet, so nothing is refused for it.
	static std::string WeakerThanHost(const std::string&)
	{
		return std::string();
	}
#endif

	// The app a library holds, as its file is named, for one that cannot be read: "sale-1.3" is sale.
	static std::string AppOfFile(const std::string& File)
	{
		const size_t Cut = File.rfind('-'); // npos without one: the whole name is taken then, whatever is in it
		const bool bVersion = Cut + 1 < File.size() && File.find_first_not_of("0123456789.", Cut + 1) == std::string::npos;
		return bVersion ? File.substr(0, Cut) : File;
	}

	// A library that was loaded and not mounted yet, or why it could not be.
	struct FLoaded
	{
		std::string Path, File, App, Version, Missing, Why; // Missing: the protections it was built without
		void* Library = nullptr;
		st_entry_fn Entry = nullptr;
	};
	static FLoaded LoadLibraryFile(const std::string& Path, bool bAnyway)
	{
		FLoaded Out;
		Out.Path = Path;
		Out.File = Utf8Of(PathFrom(Path).stem());
		Out.App = AppOfFile(Out.File);
		Out.Missing = WeakerThanHost(Path);
		if (!Out.Missing.empty())
		{
			TheRuntime().Weak[Out.File] = {Path, Out.Missing, false};
			if (!bAnyway)
			{
				Out.Why = "it was built without protections this server has (" + Out.Missing + "): build it again with strata_add_app, or choose to run it anyway";
				return Out;
			}
		}
		Out.Library = LibOpen(Path, Out.Why);
		Out.Entry = Out.Library ? reinterpret_cast<st_entry_fn>(LibSymbol(Out.Library, STRATA_ENTRY_SYMBOL)) : nullptr;
		if (Out.Library && !Out.Entry)
		{
			Out.Why = "not a Strata app (no '" STRATA_ENTRY_SYMBOL "' entry point)";
		}
		if (const st_app_info* Info = Out.Entry ? InfoOf(Out.Entry, Out.Why) : nullptr)
		{
			Out.App = Info->name;
			Out.Version = Info->version ? Info->version : "";
		}
		return Out;
	}

	// A library that is refused is remembered, so a database that has the app installed can say why it is missing.
	static bool MountLoaded(FLoaded& Given, std::string& ErrorText)
	{
		FRuntime& Runtime = TheRuntime();
		if (!Given.Entry || !Runtime.RegisterEntry(Given.Entry, Given.Path, Given.Library, Given.Why))
		{
			if (Given.Library)
			{
				LibClose(Given.Library);
			}
			Runtime.Unmounted[Given.File] = {Given.Path, Given.App, Given.Why};
			ErrorText = Given.Path + ": " + Given.Why;
			return false;
		}
		Runtime.Unmounted.erase(Given.File);
		Runtime.Read.insert(Given.Path);
		if (!Given.Missing.empty())
		{
			Runtime.Weak[Given.File].bRuns = true;
		}
		return true;
	}

	bool MountLibrary(const std::string& Path, std::string& ErrorText, bool bAnyway)
	{
		FLoaded Given = LoadLibraryFile(Path, bAnyway);
		return MountLoaded(Given, ErrorText);
	}

	std::vector<std::string> MountFolder(const std::string& FolderPath, bool bAgain, std::vector<std::string>& Errors)
	{
		FRuntime& Runtime = TheRuntime();
		std::vector<std::string> Files, Mounted;
		std::error_code FileError;
		for (const auto& Entry : std::filesystem::directory_iterator(FolderPath, FileError))
		{
			const std::filesystem::path Extension = Entry.path().extension();
			const std::string File = Utf8Of(Entry.path());
			if ((Extension == ".dll" || Extension == ".so") && !(bAgain && Runtime.Read.count(File))) // untested (without "Extension == ".so""): there are no such files on Windows
			{
				Files.push_back(File);
			}
		}
		if (FileError)
		{
			Errors.push_back(FolderPath + ": " + FileError.message());
		}
		std::sort(Files.begin(), Files.end());
		std::vector<FLoaded> Found;
		for (const std::string& File : Files)
		{
			Found.push_back(LoadLibraryFile(File, false));
		}
		// Of several versions the newest comes first and is the only one whose definitions are read; should it be
		// refused, the one before it is tried.
		std::stable_sort(Found.begin(), Found.end(), [](const FLoaded& Left, const FLoaded& Right)
		{ return Left.App != Right.App ? Left.App < Right.App : CompareVersions(Left.Version, Right.Version) > 0; });
		for (FLoaded& Each : Found)
		{
			const std::string* const Newest = Each.Version.empty() ? nullptr : Runtime.NewestOf(Each.App);
			if (Newest && CompareVersions(Each.Version, *Newest) < 0)
			{ // an older version left beside a newer one: nothing is wrong with it, and nothing is done with it
				LibClose(Each.Library);
				Runtime.Read.insert(Each.Path);
				continue;
			}
			std::string ErrorText;
			if (MountLoaded(Each, ErrorText))
			{
				Mounted.push_back(Each.App);
			}
			else
			{
				Errors.push_back(ErrorText);
			}
		}
		return Mounted;
	}

	std::unique_ptr<IStore> MakeStore(const std::string& Storage)
	{
		std::string Conninfo, Schema;
		if (Storage == "memory")
		{
			return MakeMemoryStore();
		}
		if (Storage.rfind("memory:", 0) == 0 && Storage.size() > 7)
		{
			return MakeMemoryStore(Storage.substr(7));
		}
		if (ParsePostgres(Storage, Conninfo, Schema))
		{
			return MakePostgresStore(Conninfo, Schema);
		}
		throw FError("unknown kind of storage (use \"memory\" or \"postgres:<connection settings>\")");
	}

} // namespace Strata::Core

// ---- the embedding interface ----------------------------------------------------------

namespace Strata::Host
{

	using namespace Strata::Core;

	void FEnvDeleter::operator()(st_env* Env) const
	{
		delete Owner(Env);
	}

	const st_host_api* Api()
	{
		return &TheRuntime().Api;
	}

	bool LoadApp(const std::string& Path, std::string& ErrorText)
	{
		std::unique_lock Lock(TheRuntime().Mutex);
		return MountLibrary(Path, ErrorText);
	}

	std::vector<std::string> MountDir(const std::string& FolderPath, std::vector<std::string>& Errors)
	{
		std::unique_lock Lock(TheRuntime().Mutex);
		if (std::find(TheRuntime().Folders.begin(), TheRuntime().Folders.end(), FolderPath) == TheRuntime().Folders.end())
		{
			TheRuntime().Folders.push_back(FolderPath);
		}
		return MountFolder(FolderPath, false, Errors);
	}

	std::vector<std::string> LookAgain(std::vector<std::string>& Errors)
	{
		std::unique_lock Lock(TheRuntime().Mutex);
		// What was refused and is not in the folder any more has nothing left to say.
		std::erase_if(TheRuntime().Unmounted, [](const auto& Each)
		{ return IsGone(Each.second.Path); });
		std::erase_if(TheRuntime().Weak, [](const auto& Each)
		{ return !Each.second.bRuns && IsGone(Each.second.Path); });
		std::vector<std::string> Out;
		for (const std::string& FolderPath : TheRuntime().Folders)
		{
			const std::vector<std::string> Found = MountFolder(FolderPath, true, Errors);
			Out.insert(Out.end(), Found.begin(), Found.end());
		}
		return Out;
	}

	bool RegisterStatic(st_entry_fn Entry, std::string& ErrorText)
	{
		std::unique_lock Lock(TheRuntime().Mutex);
		return TheRuntime().RegisterEntry(Entry, BuiltIn, nullptr, ErrorText);
	}

	std::vector<FAppInfo> Apps()
	{
		const FRuntime& Runtime = TheRuntime();
		std::shared_lock Lock(TheRuntime().Mutex);
		std::vector<FAppInfo> Out;
		for (const FAppDef& AppDef : Runtime.Apps)
		{
			if (!Runtime.IsMounted(AppDef))
			{
				continue;
			}
			FAppInfo Info{AppDef.Name, AppDef.Version, AppDef.Summary, AppDef.Path, AppDef.Depends, {}, AppDef.After, AppDef.Interface, {}, {}};
			for (const FAppDef::FNeed& Need : AppDef.Needs)
			{
				Info.Needs.push_back(Need.App + (Need.Min.empty() ? "" : " " + Need.Min) + (Need.Built.empty() ? "" : " @" + Need.Built) +
				                     (Need.Interface.empty() ? "" : ":" + Need.Interface));
			}
			const auto Newer = Runtime.Newer.find(AppDef.Name);
			Info.Newer = Newer == Runtime.Newer.end() ? "" : Newer->second->Version;
			const FDatabase* const Database = Runtime.Database.get();
			Info.State = Database && Database->Off.count(AppDef.Name) ? "off" : Database && Database->Installed.count(AppDef.Name) ? "installed"
			                                                                                                                       : "uninstalled";
			Out.push_back(std::move(Info));
		}
		return Out;
	}

	std::vector<FRefused> Refused()
	{
		const FRuntime& Runtime = TheRuntime();
		std::shared_lock Lock(TheRuntime().Mutex);
		std::vector<FRefused> Out;
		for (const auto& [File, Refusal] : Runtime.Unmounted)
		{
			Out.push_back({File, Refusal.Why, Runtime.Weak.count(File) != 0});
		}
		return Out;
	}

	// The apps to set up when `Name` joins those of `Want`: with it whatever it needs. Throws FError.
	static void AddWithNeeds(const FRuntime& Runtime, const FDatabase& Database, const std::string& Name, std::set<std::string>& Want)
	{
		const auto FoundEntry = Runtime.ByName.find(Name);
		if (FoundEntry == Runtime.ByName.end())
		{
			throw FError("app '" + Name + "' is not mounted");
		}
		if (Database.Off.count(Name))
		{
			throw FError("app '" + Name + "' is switched off: bring it back with strata apps check --on " + Name);
		}
		Want.insert(Name);
		for (const std::string& NeededApp : FoundEntry->second->Depends)
		{
			if (!Runtime.ByName.count(NeededApp))
			{
				throw FError("app '" + Name + "' depends on '" + NeededApp + "', which is not mounted");
			}
			if (!Want.count(NeededApp))
			{
				AddWithNeeds(Runtime, Database, NeededApp, Want);
			}
		}
	}

	// A library built against another major version of an app it needs is not set up. Throws FError.
	static void RefuseBreaks(const std::set<std::string>& Apps)
	{
		std::vector<FAppProblem> Built;
		for (const std::string& Name : Apps)
		{
			BuildProblems(*TheRuntime().ByName[Name], {}, Built);
		}
		for (const FAppProblem& Found : Built)
		{
			if (Found.Kind == FAppProblem::Error)
			{
				throw FError(Found.Text);
			}
		}
	}

	bool Install(const std::vector<std::string>& Names, std::string& ErrorText)
	{
		try
		{
			FRuntime& Runtime = TheRuntime();
			std::unique_lock Lock(Runtime.Mutex);
			FDatabase& Database = Runtime.OwningDatabase();
			std::set<std::string> Want = Database.Installed;
			const std::set<std::string> Before = Database.Installed;
			const std::shared_ptr<FRegistry> ClassesBefore = Database.ModelRegistry;
			for (const std::string& Name : Names)
			{
				AddWithNeeds(Runtime, Database, Name, Want);
			}
			FSync What;
			std::set_difference(Want.begin(), Want.end(), Before.begin(), Before.end(), std::inserter(What.Fresh, What.Fresh.end()));
			RefuseBreaks(What.Fresh);
			What.Before = ClassesBefore.get();
			What.bReady = true;
			try
			{
				Database.Rebuild(Want);
				SyncApps(Database, Runtime.Order(Want), What); // the new apps' data files and hooks
			}
			catch (...)
			{
				Database.Rebuild(Before); // the app does not stay half installed
				throw;
			}
			return true;
		}
		catch (const std::exception& Exception)
		{
			ErrorText = Exception.what();
			return false;
		}
	}

	// The apps to upgrade with these: of the installed ones that have a newer version waiting, those that need one of
	// them (built against the older version, they might not run with the new one) and those the new versions need.
	static std::set<std::string> WithWaiting(const FRuntime& Runtime, const std::set<std::string>& Installed, const std::vector<std::string>& Names)
	{
		std::set<std::string> Out(Names.begin(), Names.end());
		const auto Needs = [&](const std::string& App, const std::string& Other)
		{
			const auto Waits = Runtime.Newer.find(App);
			const FAppDef& Definition = *(Waits == Runtime.Newer.end() ? Runtime.ByName.at(App) : Waits->second);
			return std::find(Definition.Depends.begin(), Definition.Depends.end(), Other) != Definition.Depends.end();
		};
		for (size_t Had = 0; Had != Out.size();)
		{
			Had = Out.size();
			for (const auto& [App, Newer] : Runtime.Newer)
			{
				if (Installed.count(App) && std::any_of(Out.begin(), Out.end(), [&](const std::string& Other) // untested (without "Installed): a newer version waits for an app that is installed or switched off, and a switched-off one keeps its library until it is switched on
				{ return Needs(App, Other) || Needs(Other, App); }))
				{
					Out.insert(App);
				}
			}
		}
		return Out;
	}

	bool Upgrade(const std::vector<std::string>& Names, std::string& ErrorText)
	{
		try
		{
			FRuntime& Runtime = TheRuntime();
			std::unique_lock Lock(Runtime.Mutex);
			FDatabase& Database = Runtime.OwningDatabase();
			for (const std::string& Name : Names)
			{
				if (!Database.Installed.count(Name))
				{
					throw FError("app '" + Name + "' is not installed");
				}
			}
			const std::set<std::string> Before = Database.Installed;
			FSync What;
			What.Upgrade = WithWaiting(Runtime, Before, Names);
			std::map<std::string, FAppDef*> Was; // the libraries that ran until now, of the apps that have a newer one
			for (const std::string& Name : What.Upgrade)
			{
				if (Runtime.Newer.count(Name))
				{
					Was[Name] = Runtime.TakeNewer(Name);
				}
			}
			if (Was.empty()) // untested (never so): the same is then done the longer way
			{
				SyncApps(Database, Runtime.Order(Before), What);
				return true;
			}
			const std::shared_ptr<FRegistry> ClassesBefore = Database.ModelRegistry;
			try
			{
				std::set<std::string> Want = Before;
				for (const auto& [Name, Older] : Was)
				{
					AddWithNeeds(Runtime, Database, Name, Want);
				}
				RefuseBreaks(Want); // the apps that were built against the older version, too
				// Installed along: what the new version has come to need.
				std::set_difference(Want.begin(), Want.end(), Before.begin(), Before.end(), std::inserter(What.Fresh, What.Fresh.end()));
				What.Before = ClassesBefore.get();
				What.bReady = true;
				Database.Rebuild(Want);
				SyncApps(Database, Runtime.Order(Want), What);
			}
			catch (...)
			{ // the older libraries go on; the newer ones still wait
				for (const auto& [Name, Older] : Was)
				{
					Runtime.PutBack(Name, Older);
				}
				Database.Rebuild(Before);
				throw;
			}
			return true;
		}
		catch (const std::exception& Exception)
		{
			ErrorText = Exception.what();
			return false;
		}
	}

	// A moment some calendar months later, on the same day of the month where there is one.
	static FDatetimeValue AddMonths(FDatetimeValue Moment, int64_t Months)
	{
		const FDateValue Day{Moment.Micros / Detail::MicrosPerDay};
		const int64_t Rest = Moment.Micros - Day.Days * Detail::MicrosPerDay;
		const int64_t Month = static_cast<int64_t>(Day.Year()) * 12 + (Day.Month() - 1) + Months;
		const int Year = static_cast<int>(Month / 12), InYear = static_cast<int>(Month % 12) + 1;
		const int64_t First = FDateValue::Of(Year, InYear, 1).Days;
		const int64_t Length = FDateValue::Of(InYear == 12 ? Year + 1 : Year, InYear == 12 ? 1 : InYear + 1, 1).Days - First;
		return FDatetimeValue{(First + std::min<int64_t>(Day.Day(), Length) - 1) * Detail::MicrosPerDay + Rest};
	}

	int RunDueJobs(std::string& ErrorText)
	{
		std::vector<st_id> Due;
		try
		{
			FEnvPtr Handle = NewEnv();
			const Strata::FEnv Env(Handle.get());
			Due = Base::Search(Env["ir.cron"], FDomain{{"nextcall", ST_LE, FValue(Now())}}.OrderBy("priority, id")).Ids();
		}
		catch (const std::exception& Exception)
		{
			ErrorText = Exception.what();
			return 0;
		}
		int Ran = 0;
		for (const st_id Id : Due)
		{
			try
			{
				FEnvPtr Handle = NewEnv();
				const Strata::FEnv Env(Handle.get());
				const FRecordset Job = Env["ir.cron"].Browse({Id});
				const std::string Name(Job.Get("name").AsStr()), Model(Job.Get("model").AsStr()), Method(Job.Get("method").AsStr()), Unit(Job.Get("interval_type").AsStr());
				const int64_t Every = std::max<int64_t>(1, Job.Get("interval_number").AsInt()), Failures = Job.Get("failure_count").AsInt();
				FDatetimeValue Next = Job.Get("nextcall").AsDatetime();
				std::string Problem;
				try
				{
					Env[Model].CallDynamic(Method);
					Env.Commit();
				}
				catch (const std::exception& Exception)
				{
					Problem = Exception.what();
					Env.Rollback();
				}
				// When it runs next: the first time after now, in its own rhythm.
				const FDatetimeValue Moment = Now();
				if (Unit == "months")
				{
					do
					{
						Next = AddMonths(Next, Every);
					} while (Next.Micros <= Moment.Micros);
				}
				else
				{
					const int64_t Step = Every * (Unit == "minutes" ? 60 : Unit == "hours" ? 3600
					                                                   : Unit == "weeks"   ? 604800
					                                                                       : 86400) *
					                     1000000LL;
					Next.Micros += ((Moment.Micros - Next.Micros) / Step + 1) * Step;
				}
				FVals Values = Env.Vals({{"lastcall", FValue(Moment)}, {"nextcall", FValue(Next)}, {"failure_count", Problem.empty() ? int64_t(0) : Failures + 1}});
				if (!Problem.empty())
				{
					Values.Set("last_error", Problem);
					ErrorText += (ErrorText.empty() ? "" : "\n") + ("scheduled job '" + Name + "': " + Problem);
				}
				Base::Write(Env["ir.cron"].Browse({Id}), Values);
				Env.Commit();
				++Ran;
			}
			catch (const std::exception& Exception)
			{
				ErrorText += (ErrorText.empty() ? "" : "\n") + std::string(Exception.what());
			}
		}
		return Ran;
	}

	// A database just opened with the apps `Want`, of which it had `Had` the last time: apps new
	// to it get their data, apps whose version moved on are upgraded, and what a removal that was
	// cut short left behind goes.
	static void SyncOpened(FRuntime& Runtime, const std::set<std::string>& Want, const std::set<std::string>& Had)
	{
		DropLeftovers(*Runtime.Database);
		FSync What;
		for (const std::string& Name : Want)
		{
			// untested (without "!Had.empty()"; without "Name != "base""): in a new database every app is set up as new anyway, and base is in every list
			if (!Had.empty() && Name != "base" && !Had.count(Name))
			{
				What.Fresh.insert(Name); // installed along: an installed app has come to need it
			}
		}
		SyncApps(*Runtime.Database, Runtime.Order(Want), What);
	}

	bool Open(const std::string& Storage, std::string& ErrorText)
	{
		try
		{
			FRuntime& Runtime = TheRuntime();
			std::unique_lock Lock(Runtime.Mutex);
			if (Runtime.Database)
			{
				throw FError("the database is already open");
			}
			auto Fresh = std::make_unique<FDatabase>();
			Fresh->Store = MakeStore(Storage);
			// What it had installed last time, checked against the libraries mounted now: every problem is said at once.
			FStoredApps Stored = ReadStoredApps(*Fresh->Store);
			MountAccepted(Stored);
			const std::set<std::string> Had = Stored.Installed;
			const std::vector<FAppProblem> Problems = StartProblems(Stored, Fresh->Off);
			std::string Refused;
			for (const FAppProblem& Found : Problems)
			{
				Refused += Found.Kind == FAppProblem::Error ? "\n  " + Found.Text : "";
			}
			if (!Refused.empty())
			{
				throw FError("the database was not opened, because of its apps:" + Refused);
			}
			std::set<std::string> Want{"base"};
			for (const std::string& AppName : Stored.Installed)
			{
				if (!Fresh->Off.count(AppName))
				{
					Want.insert(AppName);
				}
			}
			Fresh->Rebuild(Want);
			Runtime.Database = std::move(Fresh);
			try
			{
				SyncOpened(Runtime, Want, Had);
			}
			catch (...)
			{
				Runtime.Database.reset();
				throw;
			}
			return true;
		}
		catch (const std::exception& Exception)
		{
			ErrorText = Exception.what();
			return false;
		}
	}

	bool Close(std::string& ErrorText)
	{
		FRuntime& Runtime = TheRuntime();
		std::unique_lock Lock(Runtime.Mutex);
		if (!Runtime.Database)
		{
			ErrorText = "the database is not open";
			return false;
		}
		if (Runtime.Database->OpenEnvs > 0)
		{
			ErrorText = "the database still has open environments";
			return false;
		}
		Runtime.Database.reset();
		return true;
	}

	std::vector<std::string> Installed()
	{
		FRuntime& Runtime = TheRuntime();
		std::unique_lock Lock(Runtime.Mutex);
		FDatabase& Database = Runtime.OwningDatabase();
		std::vector<std::string> Out;
		for (FAppDef* AppDef : Runtime.Order(Database.Installed))
		{
			Out.push_back(AppDef->Name);
		}
		return Out;
	}

	// Many threads may open environments at once; each environment is then used by one thread at a time.
	static FEnvPtr NewEnvFor(const FPrincipal& Who)
	{
		FRuntime& Runtime = TheRuntime();
		Core::FEnv* Made = nullptr;
		{
			std::shared_lock Lock(Runtime.Mutex);
			if (Runtime.Database)
			{
				Made = new Core::FEnv(Runtime.Database.get());
			}
		}
		if (!Made)
		{
			std::unique_lock Lock(Runtime.Mutex); // nothing was opened yet: start the in-memory database
			Made = new Core::FEnv(&Runtime.OwningDatabase());
		}
		Made->SetWho(Who);
		return FEnvPtr(&Made->Abi);
	}

	FEnvPtr NewEnv()
	{
		return NewEnvFor(FPrincipal{});
	}

	FEnvPtr NewEnvAs(st_id Uid)
	{
		if (Uid < 2)
		{
			throw FError("an environment for user " + std::to_string(Uid) + " is refused: user 1 is the system, which never logs in (use NewEnv), and 0 is no one");
		}
		return NewEnvFor(FPrincipal{Uid, false});
	}

	// The caller holds the runtime lock.
	static FModelClass* ModelOrNull(const std::string& Model)
	{
		return TheRuntime().OwningDatabase().ModelRegistry->Get(MakePermanentName(Model));
	}

	void SetMemoryLimit(size_t Megabytes)
	{
		GMemoryLimit.store(Megabytes * 1024 * 1024);
	}

	int64_t Vacuum(int64_t OlderThanSeconds)
	{
		FEnvPtr Handle = NewEnv();
		Strata::FEnv Env(Handle.get());
		std::vector<std::string> Names;
		for (const auto& Model : Owner(Handle.get())->ModelRegistry->Models)
		{
			if (Model->bTransient && !Model->bAbstract && Model->CreateDateSlot >= 0)
			{
				Names.push_back(Model->NameText);
			}
		}
		int64_t Gone = 0;
		const FDatetimeValue Before = Now().AddSeconds(-static_cast<double>(OlderThanSeconds));
		for (const std::string& Name : Names)
		{
			const FRecordset Old = Base::Search(Env[Name], FDomain{{"create_date", ST_LT, FValue(Before)}}.WithArchived());
			if (!Old.IsEmpty())
			{
				Gone += Old.Num();
				Base::Unlink(Old);
			}
		}
		Env.Commit();
		return Gone;
	}

	std::vector<std::string> InheritanceOrder(const std::string& Model)
	{
		std::unique_lock Lock(TheRuntime().Mutex);
		std::vector<std::string> Out;
		if (FModelClass* ModelClass = ModelOrNull(Model))
		{
			for (const FNode& Node : ModelClass->InheritanceOrder)
			{
				Out.push_back(Node.ModelClass ? Node.ModelClass->NameText : Node.Definition->App->Name + ":" + NameToText(Node.Definition->Name));
			}
		}
		return Out;
	}

	std::vector<std::string> Chain(const std::string& Model, const std::string& Method)
	{
		std::unique_lock Lock(TheRuntime().Mutex);
		FModelClass* ModelClass = ModelOrNull(Model);
		uint32_t MethodNumber = MethodFind(MakePermanentName(Method));
		if (!ModelClass || !MethodNumber || MethodNumber >= ModelClass->ChainOwner.size())
		{
			return {};
		}
		return ModelClass->ChainOwner[MethodNumber];
	}

	FFieldInfo Field(const std::string& Model, const std::string& Name)
	{
		std::unique_lock Lock(TheRuntime().Mutex);
		FFieldInfo Info;
		FModelClass* ModelClass = ModelOrNull(Model);
		int FieldPosition = ModelClass ? ModelClass->Find(MakePermanentName(Name)) : -1;
		if (FieldPosition < 0)
		{
			return Info;
		}
		const Core::FField& Field = ModelClass->Fields[static_cast<size_t>(FieldPosition)];
		Info.bFound = true;
		Info.Type = TypeName(Field.Type);
		Info.Label = Field.Label;
		Info.DefaultValue = Field.bHasDefault ? Field.DefaultValue.Text() : "";
		for (const auto& NameAndValue : Field.Selection)
		{
			Info.Selection += (Info.Selection.empty() ? "" : ",") + NameAndValue.first;
		}
		for (const auto& AppName : Field.Apps)
		{
			Info.Apps += (Info.Apps.empty() ? "" : ",") + AppName;
		}
		Info.bRequired = Field.Required();
		Info.bReadonly = (Field.Flags & ST_FF_READONLY) != 0;
		Info.bInherited = Field.bInherited;
		Info.bComputed = Field.Computed();
		Info.bStored = Field.Stored();
		for (const auto& Dependency : Field.Depends)
		{
			Info.Depends += (Info.Depends.empty() ? "" : ",") + Dependency;
		}
		Info.Comodel = NameToText(Field.Comodel);
		Info.Relation = Field.RelationTableName;
		Info.Column1 = Field.RelationColumn1;
		Info.Column2 = Field.RelationColumn2;
		return Info;
	}

	std::string Describe()
	{
		FRuntime& Runtime = TheRuntime();
		std::unique_lock Lock(Runtime.Mutex);
		FDatabase& Database = Runtime.OwningDatabase();
		std::ostringstream Out;
		Out << "installed apps:";
		for (FAppDef* AppDef : Runtime.Order(Database.Installed))
		{
			Out << ' ' << AppDef->Name;
		}
		Out << '\n';
		for (const auto& Model : Database.ModelRegistry->Models)
		{
			Out << "\nmodel " << Model->NameText << (Model->bAbstract ? " (abstract)" : "  table " + Model->Table) << "\n  order:";
			for (const FNode& Node : Model->InheritanceOrder)
			{
				Out << ' ' << (Node.ModelClass ? Node.ModelClass->NameText : "[" + Node.Definition->App->Name + "]");
			}
			Out << '\n';
			for (const Core::FField& Field : Model->Fields)
			{
				Out << "  field " << Field.Column << ": " << TypeName(Field.Type);
				if (Field.Comodel)
				{
					Out << " -> " << NameToText(Field.Comodel);
				}
				if (Field.Required())
				{
					Out << ", required";
				}
				if (Field.bHasDefault)
				{
					Out << ", default " << Field.DefaultValue.Text();
				}
				if (Field.Computed())
				{
					Out << (Field.Related.empty() ? ", computed by " + Field.ComputeName : std::string(", related")) << (Field.Stored() ? " (stored)" : "") << " from";
					for (const auto& Dependency : Field.Depends)
					{
						Out << ' ' << Dependency;
					}
				}
				if (Field.bInherited)
				{
					Out << ", stored on " << NameToText(Field.ParentModel);
				}
				if (Field.Apps.size() > 1)
				{
					Out << ", merged from";
					for (const auto& AppName : Field.Apps)
					{
						Out << ' ' << AppName;
					}
				}
				Out << '\n';
			}
			for (uint32_t Index = 1; Index < Model->ChainOwner.size(); ++Index)
			{
				if (Model->ChainOwner[Index].empty())
				{
					continue;
				}
				Out << "  method " << NameToText(MethodName(Index)) << ":";
				for (const auto& Owner : Model->ChainOwner[Index])
				{
					Out << ' ' << Owner;
				}
				Out << '\n';
			}
		}
		return Out.str();
	}

} // namespace Strata::Host
