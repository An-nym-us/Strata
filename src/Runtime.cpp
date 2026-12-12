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

namespace Strata::Core
{

	// ---- names and methods ----------------------------------------------------------

	namespace
	{

		struct FNameTable
		{
			std::shared_mutex Mu;
			std::deque<std::string> Strs{std::string()};
			std::unordered_map<std::string_view, st_name> Ids;
		};
		FNameTable& Names()
		{
			static FNameTable Table;
			return Table;
		}

		struct FMethodTable
		{
			std::mutex Mu;
			struct FInfo
			{
				st_name Name;
				uint64_t Sig;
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

	st_name Intern(std::string_view Text)
	{
		if (Text.empty())
		{
			return 0;
		}
		FNameTable& Table = Names();
		{
			std::shared_lock Lock(Table.Mu);
			auto It = Table.Ids.find(Text);
			if (It != Table.Ids.end())
			{
				return It->second;
			}
		}
		std::unique_lock Lock(Table.Mu);
		auto It = Table.Ids.find(Text);
		if (It != Table.Ids.end())
		{
			return It->second;
		}
		Table.Strs.emplace_back(Text);
		st_name Id = static_cast<st_name>(Table.Strs.size() - 1);
		Table.Ids.emplace(std::string_view(Table.Strs.back()), Id);
		return Id;
	}

	st_name FindName(std::string_view Text)
	{
		FNameTable& Table = Names();
		std::shared_lock Lock(Table.Mu);
		auto It = Table.Ids.find(Text);
		return It == Table.Ids.end() ? 0 : It->second;
	}

	st_str NameView(st_name Name)
	{
		FNameTable& Table = Names();
		std::shared_lock Lock(Table.Mu);
		if (Name >= Table.Strs.size())
		{
			return st_str{"", 0};
		}
		return st_str{Table.Strs[Name].data(), Table.Strs[Name].size()};
	}

	std::string Lower(std::string_view Text)
	{
		std::string Out(Text);
		std::transform(Out.begin(), Out.end(), Out.begin(), [](char Ch)
		{ return static_cast<char>(Ch >= 'A' && Ch <= 'Z' ? Ch + 32 : Ch); });
		return Out;
	}

	std::string NameOf(st_name Name)
	{
		st_str Text = NameView(Name);
		return std::string(Text.ptr, static_cast<size_t>(Text.len));
	}

	uint32_t MethodId(st_name Name, uint64_t Sig)
	{
		FMethodTable& Table = Methods();
		std::lock_guard Lock(Table.Mu);
		auto It = Table.ByName.find(Name);
		if (It != Table.ByName.end())
		{
			return Table.List[It->second].Sig == Sig ? It->second : 0;
		}
		Table.List.push_back({Name, Sig});
		uint32_t Id = static_cast<uint32_t>(Table.List.size() - 1);
		Table.ByName[Name] = Id;
		return Id;
	}

	uint32_t MethodFind(st_name Name)
	{
		FMethodTable& Table = Methods();
		std::lock_guard Lock(Table.Mu);
		auto It = Table.ByName.find(Name);
		return It == Table.ByName.end() ? 0 : It->second;
	}

	uint32_t MethodCount()
	{
		FMethodTable& Table = Methods();
		std::lock_guard Lock(Table.Mu);
		return static_cast<uint32_t>(Table.List.size() - 1);
	}

	uint64_t MethodSig(uint32_t Id)
	{
		FMethodTable& Table = Methods();
		std::lock_guard Lock(Table.Mu);
		return Id < Table.List.size() ? Table.List[Id].Sig : 0;
	}

	st_name MethodName(uint32_t Id)
	{
		FMethodTable& Table = Methods();
		std::lock_guard Lock(Table.Mu);
		return Id < Table.List.size() ? Table.List[Id].Name : 0;
	}

	// ---- library loading --------------------------------------------------------------

	namespace
	{

#ifdef _WIN32
		void* LibOpen(const std::string& Path, std::string& Err)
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
				Err = "the system could not load it (error " + std::to_string(Why) + ")";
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
		void* LibOpen(const std::string& Path, std::string& Err)
		{
			void* Handle = dlopen(Path.c_str(), RTLD_NOW | RTLD_LOCAL);
			if (!Handle)
			{
				Err = std::string("the system could not load it (") + dlerror() + ")";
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

		FAppDef* A(st_appdef* AppDef)
		{
			return reinterpret_cast<FAppDef*>(AppDef);
		}
		FModelDef* M(st_modeldef* ModelDef)
		{
			return reinterpret_cast<FModelDef*>(ModelDef);
		}

		// ---- host functions: definitions ----------------------------------------------------

		st_name STRATA_CALL ApiIntern(const char* Text, uint64_t Len)
		{
			return Intern(std::string_view(Text, static_cast<size_t>(Len)));
		}
		st_str STRATA_CALL ApiNameStr(st_name Name)
		{
			return NameView(Name);
		}
		uint32_t STRATA_CALL ApiMethodId(st_name Name, uint64_t Sig)
		{
			return MethodId(Name, Sig);
		}

		st_modeldef* STRATA_CALL ApiDefModel(st_appdef* AppDef, st_name Name, int Extends)
		{
			FAppDef* App = A(AppDef);
			App->Models.emplace_back();
			FModelDef& ModelDef = App->Models.back();
			ModelDef.App = App;
			ModelDef.Name = Name;
			ModelDef.bExtends = Extends != 0;
			return reinterpret_cast<st_modeldef*>(&ModelDef);
		}
		void STRATA_CALL ApiDefInherit(st_modeldef* ModelDef, st_name Parent)
		{
			M(ModelDef)->Inherit.push_back(Parent);
		}
		void STRATA_CALL ApiDefDelegate(st_modeldef* ModelDef, st_name Parent, st_name Link)
		{
			M(ModelDef)->Delegates.emplace_back(Parent, Link);
		}
		void STRATA_CALL ApiDefAttr(st_modeldef* ModelDef, st_name Key, st_value Value)
		{
			M(ModelDef)->Attrs.emplace_back(Key, FVal::From(Value));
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
			M(ModelDef)->Constraints.push_back(std::move(Rule));
		}
		void STRATA_CALL ApiDefRule(st_modeldef* ModelDef, st_name Key, st_name TextKey, const char* Sentence, uint64_t Length, const st_domain* Domain, uint32_t Perms,
		                            uint32_t Flags)
		{
			FRecordRuleDef Rule;
			Rule.Key = Key;
			Rule.TextKey = TextKey ? NameOf(TextKey) : std::string();
			Rule.Sentence.assign(Sentence ? Sentence : "", Sentence ? static_cast<size_t>(Length) : 0);
			Rule.Domain = KeepConditions(Domain);
			Rule.Perms = Perms;
			Rule.Flags = Flags;
			M(ModelDef)->RecordRules.push_back(std::move(Rule)); // checked when the registry is built
		}
		void STRATA_CALL ApiDefRuleOn(st_modeldef* ModelDef, st_name Key, st_name Role, uint32_t Mode)
		{
			M(ModelDef)->RuleSwitches.push_back({NameOf(Key), NameOf(Role), Mode}); // the role is looked up when the app is installed
		}
		void STRATA_CALL ApiDefField(st_modeldef* ModelDef, st_name Field, uint32_t Type)
		{
			FFieldDef& FieldDef = M(ModelDef)->Field(Field);
			if (Type != ST_F_KEEP)
			{
				FieldDef.Type = Type;
			}
		}
		void STRATA_CALL ApiDefFieldAttr(st_modeldef* ModelDef, st_name Field, st_name Key, st_value Value)
		{
			M(ModelDef)->Field(Field).Attrs.emplace_back(Key, FVal::From(Value));
		}
		void STRATA_CALL ApiDefMethod(st_modeldef* ModelDef, uint32_t Method, void* Fn, st_thunk Thunk)
		{
			if (!Method || !Fn || !Thunk)
			{
				M(ModelDef)->App->Error = "a method was registered without a valid key or implementation";
				return;
			}
			M(ModelDef)->Methods.push_back({Method, Fn, Thunk});
		}
		void STRATA_CALL ApiDefService(st_appdef* AppDef, st_name Name, uint32_t Scope, st_service_new Make, st_service_free Free)
		{
			A(AppDef)->Services.push_back({Name, Scope, Make, Free});
		}
		void STRATA_CALL ApiDefHook(st_appdef* AppDef, uint32_t Kind, st_hook_fn Fn)
		{
			A(AppDef)->Hooks.push_back({Kind, Fn});
		}
		void STRATA_CALL ApiDefSubscribe(st_appdef* AppDef, st_name Event, st_event_fn Fn, void* User)
		{
			A(AppDef)->Subs.push_back({Event, Fn, User});
		}
		void STRATA_CALL ApiDefFail(st_appdef* AppDef, const char* Msg, uint64_t Len)
		{
			A(AppDef)->Error.assign(Msg, static_cast<size_t>(Len));
		}
		void STRATA_CALL ApiDefData(st_appdef* AppDef, const char* Name, uint64_t NameLen, const char* Bytes, uint64_t Len)
		{
			A(AppDef)->Data.push_back({std::string(Name, static_cast<size_t>(NameLen)), std::string_view(Bytes, static_cast<size_t>(Len))});
		}
		void STRATA_CALL ApiDefTexts(st_appdef* AppDef, const char* Lang, uint64_t LangLen, const char* Bytes, uint64_t Len)
		{
			A(AppDef)->Texts.push_back({std::string(Lang, static_cast<size_t>(LangLen)), std::string_view(Bytes, static_cast<size_t>(Len))});
		}
		void STRATA_CALL ApiDefMigration(st_appdef* AppDef, const char* Version, uint64_t Len, st_hook_fn Fn)
		{
			A(AppDef)->Migrations.push_back({std::string(Version, static_cast<size_t>(Len)), Fn});
		}
		st_str STRATA_CALL ApiTranslate(st_env* RawEnv, const char* Namespace, uint64_t NamespaceLen, const char* Key, uint64_t KeyLen, const char* Source, uint64_t SourceLen)
		{
			static const st_name LangKey = Intern("lang");
			std::string_view Lang = GLang;
			if (RawEnv)
			{
				const FVal* Set = Owner(RawEnv)->Ctx(LangKey);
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
			if (auto It = Env->Services.find(Name); It != Env->Services.end())
			{
				return It->second.first;
			}
			const auto Found = Env->Reg->Services.find(Name);
			if (Found == Env->Reg->Services.end())
			{
				Env->SetError("no installed app provides the service '" + NameOf(Name) + "'");
				return nullptr;
			}
			// Services kept for the whole database or process are shared by every thread;
			// what they do with their own data is theirs to guard.
			const FServiceDef& Declared = *Found->second;
			FRuntime& Runtime = Rt();
			std::lock_guard Lock(Runtime.SharedMu);
			auto& Shared = (Declared.Scope == ST_SCOPE_DATABASE ? Env->Db->Services : Runtime.Services).Made;
			if (const auto It = Shared.find(&Declared); It != Shared.end())
			{
				return It->second;
			}
			void* Ptr = Declared.Make ? Declared.Make() : nullptr;
			if (!Ptr)
			{
				Env->SetError("service '" + NameOf(Name) + "' could not be created");
				return nullptr;
			}
			if (Declared.Scope == ST_SCOPE_REQUEST)
			{
				Env->Services[Name] = {Ptr, Declared.Free};
			}
			else
			{
				Shared[&Declared] = Ptr;
			}
			return Ptr;
		}

		void STRATA_CALL ApiEmit(st_env* RawEnv, st_name Event, const st_value* Args, uint32_t Count)
		{
			const FEntry Env = Enter(RawEnv);
			auto It = Env->Reg->Subs.find(Event);
			if (It == Env->Reg->Subs.end())
			{
				return;
			}
			for (const FSubDef& Sub : It->second)
			{
				Sub.Fn(RawEnv, Sub.User, Args, Count);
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

		void STRATA_CALL ApiLog(int Level, const char* Msg, uint64_t Len)
		{
			std::fprintf(stderr, "[strata %s] %.*s\n", Level >= 2 ? "error" : "info", static_cast<int>(Len), Msg);
		}

	} // namespace

	void RunOwn(FEnv& Env, st_hook_fn Fn, const std::string& Where)
	{
		Fn(Env.Raw());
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
				RunOwn(Env, Hook.Fn, "app '" + App.Name + "'");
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
		for (const auto& [Name, Service] : Reg->Services)
		{
			Declared.insert(Service);
		}
		std::lock_guard Lock(Rt().SharedMu);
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
		Api.intern = &ApiIntern;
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
	}

	FRuntime::~FRuntime()
	{
		Database.reset();
		// Mounted libraries are deliberately left loaded until the process exits.
	}

	FRuntime& Rt()
	{
		static FRuntime Runtime;
		return Runtime;
	}

	static constexpr const char* BuiltIn = "(built in)"; // the path of an app compiled into the program

	// What a library says about itself; nullptr, with the reason, when this host cannot read it.
	static const st_app_info* InfoOf(st_entry_fn Entry, std::string& Err)
	{
		const st_app_info* Info = Entry();
		if (!Info)
		{
			Err = "its entry point returned nothing";
			return nullptr;
		}
		// The first two fields are checked before anything else is trusted.
		if (Info->abi_version != STRATA_ABI_VERSION)
		{
			Err = "it was built for Strata interface v" + std::to_string(Info->abi_version) + ", this host speaks v" +
			      std::to_string(STRATA_ABI_VERSION) + (Info->abi_version < STRATA_ABI_VERSION ? ": it is stale, rebuild it" : "");
			return nullptr;
		}
		if (Info->struct_size != sizeof(st_app_info) || Info->layout_hash != STRATA_LAYOUT_HASH)
		{
			Err = "its data layout does not match this host (different SDK headers or struct packing settings)";
			return nullptr;
		}
		if (!Info->name || !*Info->name || !Info->define)
		{
			Err = "it does not declare an app name";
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

	bool FRuntime::RegisterEntry(st_entry_fn Entry, const std::string& Path, void* Lib, std::string& Err)
	{
		const st_app_info* Info = InfoOf(Entry, Err);
		if (!Info)
		{
			return false;
		}
		if (IsOutsideApps(Info->name))
		{
			Err = "app names starting with '__' are kept for external ids made outside apps (__export__, __import__)";
			return false;
		}
		const std::string Given = Info->version ? Info->version : "";
		const auto Had = ByName.find(Info->name);
		if (Had != ByName.end())
		{
			const std::string& Best = *NewestOf(Info->name);
			if (Had->second->Path == BuiltIn || CompareVersions(Given, Best) <= 0) // untested (without "Had->second->Path == BuiltIn"): no test has a library named as an app built into the program
			{
				Err = "an app named '" + std::string(Info->name) + "' is already mounted" + (Given == Best ? std::string() : ", at version " + Best + ", and this one is " + Given);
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
			Err = Wrong.what();
			Apps.pop_back();
			return false;
		}
		AppDef.Lib = Lib;
		int Ok = Info->define(&Api, reinterpret_cast<st_appdef*>(&AppDef));
		if (!Ok || !AppDef.Error.empty())
		{
			Err = AppDef.Error.empty() ? "its definition failed" : AppDef.Error;
			if (Had != ByName.end())
			{ // a method keeps the arguments it was first known with until the program ends
				Err += ". Version " + Had->second->Version + " goes on; a version that declares a method differently is taken when the server starts again";
			}
			Apps.pop_back();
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
	FDatabase& FRuntime::Db()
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

	std::unique_ptr<IStore> FDatabase::Lease()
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

	IStore& FDatabase::Awake()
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
			Connection = Lease();
		}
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

	// A table for every model that holds records, with its columns, indexes and rules.
	static void EnsureTables(IStore& Store, const FRegistry& Next)
	{
		for (const auto& Model : Next.Models)
		{
			if (Model->bAbstract)
			{
				continue;
			}
			std::vector<FColumnSpec> Cols;
			for (const FField& Field : Model->Fields)
			{
				if (!Field.bInherited && Field.Stored())
				{
					Cols.push_back({Field.Column, Field.Type, Field.Required(), Field.Digits});
				}
			}
			Store.EnsureTable(Model->Table, Cols);
			for (const FField& Field : Model->Fields)
			{
				if (Field.bIndex && !Field.bInherited && Field.Stored() && !IsMany(Field.Type))
				{
					Store.EnsureIndex(Model->Table, Field.Column);
				}
			}
			std::vector<FStoreConstraint> Rules;
			for (const FModelClass::FRule& Rule : Model->Rules)
			{
				Rules.push_back(Rule.Store);
			}
			Store.EnsureConstraints(Model->Table, Rules);
		}
	}

	// The link tables of lists, and the references between tables: none is made to a record that is not there.
	static void EnsureLinks(IStore& Store, const FRegistry& Next)
	{
		for (const auto& Model : Next.Models)
		{
			if (Model->bAbstract)
			{
				continue;
			}
			for (const FField& Field : Model->Fields)
			{
				if (!Field.bInherited && Field.Type == ST_F_MANY2MANY && !Field.Computed())
				{
					Store.EnsureRelation(FRelSpec{Field.RelTable, Field.RelCol1, Field.RelCol2});
					// The links go with the records on either side, and none is made to a record that is not there.
					Store.EnsureReference(Field.RelTable, Field.RelCol1, Model->Table, ST_OD_CASCADE); // untested: a record's own links are taken away with it by BaseUnlink already; this is the database's second guard
					Store.EnsureReference(Field.RelTable, Field.RelCol2, Field.Co->Table, ST_OD_CASCADE);
				}
			}
		}
		for (const auto& Model : Next.Models)
		{
			for (const auto& [Owner, Slot] : Model->Referrers)
			{
				if (Owner->IsLogField(static_cast<int>(Slot)))
				{ // who made and changed a record: always somebody who is there, and cleared when a user is deleted (BaseUnlink),
					// so that not every row of every table pays PostgreSQL for two checks (the owner's decision, 2026-12-11)
					Store.DropReference(Owner->Table, Owner->Fields[Slot].Column); // untested: only a database from before that decision has such a check to drop
					continue;
				}
				Store.EnsureReference(Owner->Table, Owner->Fields[Slot].Column, Model->Table, Owner->Fields[Slot].Ondelete);
				// Finding the records that point at one (an order's lines, what a delete touches) must not read the whole table.
				// Not for create_uid and write_uid, as in Odoo: every table has them, every insert would pay for two
				// more indexes, and users are archived rather than deleted.
				Store.EnsureIndex(Owner->Table, Owner->Fields[Slot].Column); // untested: an index only makes the finding faster
			}
		}
	}

	// Notes on each model the records that switched-off apps' data files made in it.
	static void MarkOffRecords(IStore& Store, const FRegistry& Next, const std::set<std::string>& Off)
	{
		// What switched-off apps' data files put in the models that stay (views that change other apps'
		// screens, menus, actions, jobs, records) is kept out of every search until they are back.
		const FModelClass* ExternalIds = Next.Get(Intern("ir.model.data"));
		if (!Off.empty() && ExternalIds)
		{
			FStoreTerm OffApps;
			OffApps.Group = FStoreTerm::Any;
			for (const std::string& App : Off)
			{
				FStoreTerm One;
				One.Column = "module";
				One.Op = ST_EQ;
				One.Value = FVal::OfStr(App);
				OffApps.Parts.push_back(std::move(One));
			}
			// access: none, the system reads which records switched-off apps made
			for (const std::vector<FVal>& Row : Store.Read(ExternalIds->Table, Store.Search(ExternalIds->Table, {OffApps}, {}), {"model", "res_id"}))
			{
				FModelClass* Model = Row.size() == 2 && !Row[1].IsNull() ? Next.Get(Intern(Row[0].Text())) : nullptr;
				if (Model && Model != ExternalIds)
				{
					Model->OffRecords.push_back(static_cast<st_id>(Row[1].IntValue));
				}
			}
		}
	}

	void FDatabase::Rebuild(const std::set<std::string>& Want)
	{
		Awake(); // it may have waited for days since the last change of apps
		std::vector<FAppDef*> Order = Rt().Order(Want);
		auto Next = std::make_shared<FRegistry>();
		for (FAppDef* AppDef : Order)
		{
			Next->Apps.push_back(AppDef);
			for (const FModelDef& ModelDef : AppDef->Models)
			{
				Next->Add(ModelDef);
			}
		}
		Next->Setup();
		EnsureTables(*Store, *Next);
		EnsureLinks(*Store, *Next);
		MarkOffRecords(*Store, *Next, Off);
		// Everything succeeded: swap. Environments already open keep the old registry.
		for (FAppDef* AppDef : Order)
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
		Reg = std::move(Next);
		FreeServicesGone();
		++AccessGen; // the models and the rules apps declare changed: every user's access is worked out again
		Installed = Want;
	}

	// A library's path is kept as UTF-8, whatever letters the folder or the file has: what Windows calls
	// "the" narrow text of a path is in an alphabet of the computer's country and cannot say every name.
	static std::filesystem::path PathFrom(const std::string& Utf8)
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
		std::error_code Ec;
		return !std::filesystem::exists(PathFrom(Path), Ec);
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
			IMAGE_DOS_HEADER Dos{};
			IMAGE_NT_HEADERS64 Nt{};
			In.read(reinterpret_cast<char*>(&Dos), sizeof(Dos));
			In.seekg(Dos.e_lfanew);
			In.read(reinterpret_cast<char*>(&Nt), sizeof(Nt));
			if (!In || Dos.e_magic != IMAGE_DOS_SIGNATURE || Nt.Signature != IMAGE_NT_SIGNATURE || Nt.OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) // untested (without "!In"): what could not be read is zeros, which no mark of a library is
			{
				return std::string();
			}
			const char* const Self = reinterpret_cast<const char*>(GetModuleHandleW(nullptr));
			const auto* const Mine = reinterpret_cast<const IMAGE_NT_HEADERS64*>(Self + reinterpret_cast<const IMAGE_DOS_HEADER*>(Self)->e_lfanew);
			std::string Out;
			// What this program lacks itself (a build made to measure a protection) is not asked of an app.
			for (const char* Name : ProtectionsMissing(Nt.OptionalHeader.DllCharacteristics | ~static_cast<uint32_t>(Mine->OptionalHeader.DllCharacteristics)))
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
		const size_t Cut = File.rfind('-');
		const bool bVersion = Cut != std::string::npos && Cut + 1 < File.size() && File.find_first_not_of("0123456789.", Cut + 1) == std::string::npos;
		return bVersion ? File.substr(0, Cut) : File;
	}

	// A library that was loaded and not mounted yet, or why it could not be.
	struct FLoaded
	{
		std::string Path, File, App, Version, Missing, Why; // Missing: the protections it was built without
		void* Lib = nullptr;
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
			Rt().Weak[Out.File] = {Path, Out.Missing, false};
			if (!bAnyway)
			{
				Out.Why = "it was built without protections this server has (" + Out.Missing + "): build it again with strata_add_app, or choose to run it anyway";
				return Out;
			}
		}
		Out.Lib = LibOpen(Path, Out.Why);
		Out.Entry = Out.Lib ? reinterpret_cast<st_entry_fn>(LibSymbol(Out.Lib, STRATA_ENTRY_SYMBOL)) : nullptr;
		if (Out.Lib && !Out.Entry)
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
	static bool MountLoaded(FLoaded& Given, std::string& Err)
	{
		FRuntime& Runtime = Rt();
		if (!Given.Entry || !Runtime.RegisterEntry(Given.Entry, Given.Path, Given.Lib, Given.Why))
		{
			if (Given.Lib)
			{
				LibClose(Given.Lib);
			}
			Runtime.Unmounted[Given.File] = {Given.Path, Given.App, Given.Why};
			Err = Given.Path + ": " + Given.Why;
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

	bool MountLibrary(const std::string& Path, std::string& Err, bool bAnyway)
	{
		FLoaded Given = LoadLibraryFile(Path, bAnyway);
		return MountLoaded(Given, Err);
	}

	std::vector<std::string> MountFolder(const std::string& Dir, bool bAgain, std::vector<std::string>& Errors)
	{
		FRuntime& Runtime = Rt();
		std::vector<std::string> Files, Mounted;
		std::error_code Ec;
		for (const auto& Entry : std::filesystem::directory_iterator(Dir, Ec))
		{
			const std::filesystem::path Ext = Entry.path().extension();
			const std::string File = Utf8Of(Entry.path());
			if ((Ext == ".dll" || Ext == ".so") && !(bAgain && Runtime.Read.count(File))) // untested (without "Ext == ".so""): there are no such files on Windows
			{
				Files.push_back(File);
			}
		}
		if (Ec)
		{
			Errors.push_back(Dir + ": " + Ec.message());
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
				LibClose(Each.Lib);
				Runtime.Read.insert(Each.Path);
				continue;
			}
			std::string Err;
			if (MountLoaded(Each, Err))
			{
				Mounted.push_back(Each.App);
			}
			else
			{
				Errors.push_back(Err);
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
		return &Rt().Api;
	}

	bool LoadApp(const std::string& Path, std::string& Err)
	{
		std::unique_lock Lock(Rt().Mu);
		return MountLibrary(Path, Err);
	}

	std::vector<std::string> MountDir(const std::string& Dir, std::vector<std::string>& Errors)
	{
		std::unique_lock Lock(Rt().Mu);
		if (std::find(Rt().Folders.begin(), Rt().Folders.end(), Dir) == Rt().Folders.end())
		{
			Rt().Folders.push_back(Dir);
		}
		return MountFolder(Dir, false, Errors);
	}

	std::vector<std::string> LookAgain(std::vector<std::string>& Errors)
	{
		std::unique_lock Lock(Rt().Mu);
		// What was refused and is not in the folder any more has nothing left to say.
		std::erase_if(Rt().Unmounted, [](const auto& Each)
		{ return IsGone(Each.second.Path); });
		std::erase_if(Rt().Weak, [](const auto& Each)
		{ return !Each.second.bRuns && IsGone(Each.second.Path); });
		std::vector<std::string> Out;
		for (const std::string& Dir : Rt().Folders)
		{
			const std::vector<std::string> Found = MountFolder(Dir, true, Errors);
			Out.insert(Out.end(), Found.begin(), Found.end());
		}
		return Out;
	}

	bool RegisterStatic(st_entry_fn Entry, std::string& Err)
	{
		std::unique_lock Lock(Rt().Mu);
		return Rt().RegisterEntry(Entry, BuiltIn, nullptr, Err);
	}

	std::vector<FAppInfo> Apps()
	{
		const FRuntime& Runtime = Rt();
		std::shared_lock Lock(Rt().Mu);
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
		const FRuntime& Runtime = Rt();
		std::shared_lock Lock(Rt().Mu);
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
		const auto It = Runtime.ByName.find(Name);
		if (It == Runtime.ByName.end())
		{
			throw FError("app '" + Name + "' is not mounted");
		}
		if (Database.Off.count(Name))
		{
			throw FError("app '" + Name + "' is switched off: bring it back with strata apps check --on " + Name);
		}
		Want.insert(Name);
		for (const std::string& Dep : It->second->Depends)
		{
			if (!Runtime.ByName.count(Dep))
			{
				throw FError("app '" + Name + "' depends on '" + Dep + "', which is not mounted");
			}
			if (!Want.count(Dep))
			{
				AddWithNeeds(Runtime, Database, Dep, Want);
			}
		}
	}

	// A library built against another major version of an app it needs is not set up. Throws FError.
	static void RefuseBreaks(const std::set<std::string>& Apps)
	{
		std::vector<FAppProblem> Built;
		for (const std::string& Name : Apps)
		{
			BuildProblems(*Rt().ByName[Name], {}, Built);
		}
		for (const FAppProblem& Found : Built)
		{
			if (Found.Kind == FAppProblem::Error)
			{
				throw FError(Found.Text);
			}
		}
	}

	bool Install(const std::vector<std::string>& Names, std::string& Err)
	{
		try
		{
			FRuntime& Runtime = Rt();
			std::unique_lock Lock(Runtime.Mu);
			FDatabase& Database = Runtime.Db();
			std::set<std::string> Want = Database.Installed;
			const std::set<std::string> Before = Database.Installed;
			const std::shared_ptr<FRegistry> ClassesBefore = Database.Reg;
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
			Err = Exception.what();
			return false;
		}
	}

	bool Uninstall(const std::string& App, std::string& Err)
	{
		try
		{
			FRuntime& Runtime = Rt();
			std::unique_lock Lock(Runtime.Mu);
			FDatabase& Database = Runtime.Db();
			if (App == "base")
			{
				throw FError("the base app cannot be removed");
			}
			if (!Database.Installed.count(App))
			{
				throw FError("app '" + App + "' is " + (Database.Off.count(App) ? "switched off: switch it on first" : "not installed"));
			}
			std::set<std::string> Others = Database.Installed;
			Others.insert(Database.Off.begin(), Database.Off.end()); // a switched-off app still needs what it needs
			for (const std::string& Other : Others)
			{
				const auto It = Runtime.ByName.find(Other);
				const std::vector<std::string> Deps = It == Runtime.ByName.end() ? std::vector<std::string>() : It->second->Depends;
				if (std::find(Deps.begin(), Deps.end(), App) != Deps.end())
				{
					throw FError("app '" + App + "' is still needed by '" + Other + "'");
				}
			}
			const std::set<std::string> Before = Database.Installed;
			std::set<std::string> Want = Before;
			Want.erase(App);
			// The app's own hook and the taking away of its records are one transaction: when either
			// fails the app is as it was, with nothing its hook did. The hook works with the classes
			// the app is part of, which this environment keeps; what follows works without them.
			Core::FEnv WithApp(&Database);
			try
			{
				Database.Rebuild(Want); // stored data is kept; only the models and behaviour go away
				RunHooks(WithApp, *Runtime.ByName[App], ST_HOOK_UNINSTALL);
				Core::FEnv Without(&Database);
				Lend(WithApp, Without, [&]
				{ DropAppRecords(Without, *Runtime.ByName[App]); }); // what its data files put in models that stay goes with it
				WithApp.Commit();
			}
			catch (...)
			{
				WithApp.Rollback();
				Database.Rebuild(Before);
				throw;
			}
			if (Runtime.Newer.count(App))
			{ // nothing runs on the older one any more
				Runtime.TakeNewer(App);
			}
			return true;
		}
		catch (const std::exception& Exception)
		{
			Err = Exception.what();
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
			const FAppDef& Def = *(Waits == Runtime.Newer.end() ? Runtime.ByName.at(App) : Waits->second);
			return std::find(Def.Depends.begin(), Def.Depends.end(), Other) != Def.Depends.end();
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

	bool Upgrade(const std::vector<std::string>& Names, std::string& Err)
	{
		try
		{
			FRuntime& Runtime = Rt();
			std::unique_lock Lock(Runtime.Mu);
			FDatabase& Database = Runtime.Db();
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
			const std::shared_ptr<FRegistry> ClassesBefore = Database.Reg;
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
			Err = Exception.what();
			return false;
		}
	}

	std::string Translate(const std::string& Lang, const std::string& Namespace, const std::string& Key, const std::string& Source)
	{
		const std::string* Text = Core::TextFor(Lang, Namespace, Key, Source);
		return Text ? *Text : Source;
	}

	std::vector<FTextInfo> ModelTexts(const std::string& App)
	{
		FRuntime& Runtime = Rt();
		std::unique_lock Lock(Runtime.Mu);
		std::vector<FTextInfo> Out;
		for (const auto& Model : Runtime.Db().Reg->Models)
		{
			// The model's own description belongs to the app that first declared it.
			for (const FNode& Node : Model->Mro)
			{
				if (Node.Def && !Node.Def->bExtends && Node.Def->Name == Model->Name && Node.Def->App->Name == App && !Model->Description.empty())
				{
					Out.push_back({Model->NameS, "model", Model->Description});
				}
			}
			for (const Core::FField& Field : Model->Fields)
			{
				if (std::find(Field.Apps.begin(), Field.Apps.end(), App) == Field.Apps.end() || Field.bInherited)
				{
					continue;
				}
				const std::string Name = NameOf(Field.Name);
				if (!Field.Label.empty())
				{
					Out.push_back({Model->NameS, "field." + Name, Field.Label});
				}
				if (!Field.Help.empty())
				{
					Out.push_back({Model->NameS, "help." + Name, Field.Help});
				}
				for (const auto& [Value, Label] : Field.Selection)
				{
					Out.push_back({Model->NameS, "selection." + Name + "." + Value, Label});
				}
			}
		}
		std::vector<std::array<std::string, 3>> Screens;
		ScreenTexts(Runtime.Db(), App, Screens);
		for (const auto& Text : Screens)
		{
			Out.push_back({Text[0], Text[1], Text[2]});
		}
		return Out;
	}

	std::vector<std::string> Languages()
	{
		FRuntime& Runtime = Rt();
		std::shared_lock Lock(Runtime.TextMu);
		std::vector<std::string> Out;
		for (const auto& Table : Runtime.Texts)
		{
			Out.push_back(Table.first);
		}
		std::sort(Out.begin(), Out.end());
		return Out;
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

	int RunDueJobs(std::string& Err)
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
			Err = Exception.what();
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
					Err += (Err.empty() ? "" : "\n") + ("scheduled job '" + Name + "': " + Problem);
				}
				Base::Write(Env["ir.cron"].Browse({Id}), Values);
				Env.Commit();
				++Ran;
			}
			catch (const std::exception& Exception)
			{
				Err += (Err.empty() ? "" : "\n") + std::string(Exception.what());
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

	bool Open(const std::string& Storage, std::string& Err)
	{
		try
		{
			FRuntime& Runtime = Rt();
			std::unique_lock Lock(Runtime.Mu);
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
			Err = Exception.what();
			return false;
		}
	}

	bool Close(std::string& Err)
	{
		FRuntime& Runtime = Rt();
		std::unique_lock Lock(Runtime.Mu);
		if (!Runtime.Database)
		{
			Err = "the database is not open";
			return false;
		}
		if (Runtime.Database->OpenEnvs > 0)
		{
			Err = "the database still has open environments";
			return false;
		}
		Runtime.Database.reset();
		return true;
	}

	std::vector<std::string> Installed()
	{
		FRuntime& Runtime = Rt();
		std::unique_lock Lock(Runtime.Mu);
		FDatabase& Database = Runtime.Db();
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
		FRuntime& Runtime = Rt();
		Core::FEnv* Made = nullptr;
		{
			std::shared_lock Lock(Runtime.Mu);
			if (Runtime.Database)
			{
				Made = new Core::FEnv(Runtime.Database.get());
			}
		}
		if (!Made)
		{
			std::unique_lock Lock(Runtime.Mu); // nothing was opened yet: start the in-memory database
			Made = new Core::FEnv(&Runtime.Db());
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
		return Rt().Db().Reg->Get(Intern(Model));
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
		for (const auto& Model : Owner(Handle.get())->Reg->Models)
		{
			if (Model->bTransient && !Model->bAbstract && Model->CreateDateSlot >= 0)
			{
				Names.push_back(Model->NameS);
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

	std::vector<std::string> Mro(const std::string& Model)
	{
		std::unique_lock Lock(Rt().Mu);
		std::vector<std::string> Out;
		if (FModelClass* Cls = ModelOrNull(Model))
		{
			for (const FNode& Node : Cls->Mro)
			{
				Out.push_back(Node.Cls ? Node.Cls->NameS : Node.Def->App->Name + ":" + NameOf(Node.Def->Name));
			}
		}
		return Out;
	}

	std::vector<std::string> Chain(const std::string& Model, const std::string& Method)
	{
		std::unique_lock Lock(Rt().Mu);
		FModelClass* Cls = ModelOrNull(Model);
		uint32_t Mid = MethodFind(Intern(Method));
		if (!Cls || !Mid || Mid >= Cls->ChainOwner.size())
		{
			return {};
		}
		return Cls->ChainOwner[Mid];
	}

	FFieldInfo Field(const std::string& Model, const std::string& Name)
	{
		std::unique_lock Lock(Rt().Mu);
		FFieldInfo Info;
		FModelClass* Cls = ModelOrNull(Model);
		int Fi = Cls ? Cls->Find(Intern(Name)) : -1;
		if (Fi < 0)
		{
			return Info;
		}
		const Core::FField& Field = Cls->Fields[static_cast<size_t>(Fi)];
		Info.bFound = true;
		Info.Type = TypeName(Field.Type);
		Info.Label = Field.Label;
		Info.DefaultValue = Field.bHasDefault ? Field.Def.Text() : "";
		for (const auto& Kv : Field.Selection)
		{
			Info.Selection += (Info.Selection.empty() ? "" : ",") + Kv.first;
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
		Info.Comodel = NameOf(Field.Comodel);
		Info.Relation = Field.RelTable;
		Info.Column1 = Field.RelCol1;
		Info.Column2 = Field.RelCol2;
		return Info;
	}

	std::string Describe()
	{
		FRuntime& Runtime = Rt();
		std::unique_lock Lock(Runtime.Mu);
		FDatabase& Database = Runtime.Db();
		std::ostringstream Out;
		Out << "installed apps:";
		for (FAppDef* AppDef : Runtime.Order(Database.Installed))
		{
			Out << ' ' << AppDef->Name;
		}
		Out << '\n';
		for (const auto& Model : Database.Reg->Models)
		{
			Out << "\nmodel " << Model->NameS << (Model->bAbstract ? " (abstract)" : "  table " + Model->Table) << "\n  order:";
			for (const FNode& Node : Model->Mro)
			{
				Out << ' ' << (Node.Cls ? Node.Cls->NameS : "[" + Node.Def->App->Name + "]");
			}
			Out << '\n';
			for (const Core::FField& Field : Model->Fields)
			{
				Out << "  field " << Field.Column << ": " << TypeName(Field.Type);
				if (Field.Comodel)
				{
					Out << " -> " << NameOf(Field.Comodel);
				}
				if (Field.Required())
				{
					Out << ", required";
				}
				if (Field.bHasDefault)
				{
					Out << ", default " << Field.Def.Text();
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
					Out << ", stored on " << NameOf(Field.ParentModel);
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
				Out << "  method " << NameOf(MethodName(Index)) << ":";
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
