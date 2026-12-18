// The process as a whole: it starts with the base app mounted, and works with one database at a time.
#include "mounting/Runtime.h"
#include "base/BaseApp.h"
#include "basics/Texts.h"
#include "mounting/AppOrder.h"
#include "mounting/Apps.h"

// Written by the build (strata_pack_files): the files apps/base/app.json lists, its pictures, and its words in other languages.
void StrataBaseFiles(::Strata::FApp& App);

namespace Strata::Core
{

	FRuntime::FRuntime()
	{
		FillAppApi(Api);
		FillEnvApi(Api);

		Strata::GApi = &Api;
		Detail::BindKeys(); // the host's own method and field keys
		FAppDef& Base = Apps.AddBase();
		DefineBaseApp(Base);
		DefineBaseModels(Base);
		Strata::FApp BaseApp(reinterpret_cast<st_appdef*>(&Base));
		StrataBaseFiles(BaseApp);
		for (const FAppDef::FFile& Table : Base.Texts)
		{
			Translations().Add(Table.Name, Table.Bytes);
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

	bool FRuntime::RegisterEntry(st_entry_fn Entry, const std::string& Path, std::string& ErrorText)
	{
		const FAppDef* const App = Apps.Declare(Entry, Path, Api, ErrorText);
		if (!App)
		{
			return false;
		}
		if (!Apps.Find(App->Name) || !Database || !(Database->Installed.count(App->Name) || Database->Off.count(App->Name)))
		{
			Apps.TakeNewer(App->Name);
		}
		return true;
	}

	FDatabase& FRuntime::OwningDatabase()
	{
		if (!Database)
		{
			throw FError("no database is open: Host::Open() names one first");
		}
		return *Database;
	}

	void FRuntime::UseDatabase(std::unique_ptr<FDatabase> Opened)
	{
		Database = std::move(Opened);
	}

} // namespace Strata::Core
