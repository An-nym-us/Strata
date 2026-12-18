// The records an app's data files give: found by their external ids, made or updated, and deleted when no file gives them any more.
#include "mounting/DataLoad.h"
#include "mounting/Apps.h"
#include "mounting/DataFormats.h"
#include "records/Environment.h"

namespace Strata::Core
{

	std::string FullId(const std::string& App, std::string_view Id)
	{
		return Id.find('.') == std::string_view::npos ? App + "." + std::string(Id) : std::string(Id);
	}

	const IDataFormat& FormatOf(const std::string& FileName)
	{
		const bool bCsv = FileName.size() > 4 && FileName.compare(FileName.size() - 4, 4, ".csv") == 0;
		return bCsv ? CsvFormat() : XmlFormat();
	}

	void LoadDataFile(FEnv& Env, const std::string& App, const std::string& File, std::string_view Bytes)
	{
		FDataLoad(Env, App).LoadFile({File, Bytes});
	}

	std::vector<std::string> DataIds(const FAppDef& App)
	{
		std::vector<std::string> Out;
		for (const FAppDef::FFile& File : App.Data)
		{
			FormatOf(File.Name).AddIds(App.Name, File, Out);
		}
		return Out;
	}

	FDataLoad::FDataLoad(FEnv& LoadingEnv, const std::string& LoadedApp)
		: Env(LoadingEnv), EnvForApps(&LoadingEnv.Abi), App(LoadedApp)
	{
	}

	void FDataLoad::Fail(const std::string& Why) const
	{
		throw FError("app '" + App + "'" + (Place.empty() ? "" : ", " + Place) + ": " + Why);
	}

	void FDataLoad::LoadFile(const FAppDef::FFile& File)
	{
		Place = File.Name;
		try
		{
			FormatOf(File.Name).LoadRecords(*this, File);
		}
		catch (const FError& Problem)
		{ // what a model refused (a required field, a rule, a view that does not fit) is said with the file it came from
			const std::string Why = Problem.what();
			if (Why.rfind("app '", 0) == 0)
			{
				throw;
			}
			Fail(Why);
		}
		Place.clear();
	}

	const FModelClass* FDataLoad::ModelOf(const std::string& Name, const std::string& Where) const
	{
		const FModelClass* Model = Env.ModelRegistry->Get(FindPermanentName(Name));
		if (!Model || Model->bAbstract)
		{
			Fail(Where + ": there is no model '" + Name + "' (is the app that has it in \"depends\"?)");
		}
		if (Name == "ir.rule")
		{
			Fail(Where + ": record rules are declared in C++ next to the model's fields (Rule, switched on with RuleOn), not in data files");
		}
		return Model;
	}

	FRecordset FDataLoad::DataRow(const std::string& Full) const
	{
		const size_t DotAt = Full.find('.');
		return Base::Search(AppEnv()["ir.model.data"], FDomain{{"module", ST_EQ, Full.substr(0, DotAt)}, {"name", ST_EQ, Full.substr(DotAt + 1)}});
	}

	const FReferred& FDataLoad::RecordOf(std::string_view Id)
	{
		const std::string Full = FullId(App, Id);
		auto Found = Known.find(Full);
		if (Found == Known.end())
		{
			const FRecordset Row = DataRow(Full);
			if (Row.IsEmpty())
			{
				Fail("there is no record with the external id '" + Full + "'. Files load in the order app.json lists them, and a record must come before what refers to it");
			}
			Found = Known.emplace(Full, FReferred{std::string(Row.Get("model").AsStr()), static_cast<st_id>(Row.Get("res_id").AsInt())}).first;
		}
		return Found->second;
	}

	void FDataLoad::MakeOrUpdateRecord(const FModelClass* Model, const std::string& Id, const FVals& Values)
	{
		if (Id.empty())
		{
			Fail("a record of " + Model->NameText + " has no id. Every record needs one, so that loading the file again updates it instead of making another");
		}
		const FRecordset Records = AppEnv()[Model->NameText];
		const std::string Full = FullId(App, Id);
		const size_t DotAt = Full.find('.');
		Seen.insert(Full);
		const FRecordset Row = DataRow(Full);
		st_id RecordId = 0;
		if (!Row.IsEmpty())
		{
			if (Row.Get("model").AsStr() != Model->NameText)
			{
				Fail("the external id '" + Full + "' belongs to a record of " + std::string(Row.Get("model").AsStr()) + ", not of " + Model->NameText);
			}
			const FRecordset Record = Records.Browse({static_cast<st_id>(Row.Get("res_id").AsInt())}).Exists();
			if (!Record.IsEmpty())
			{
				Base::Write(Record, Values);
				RecordId = Record.Id();
			}
			else
			{ // someone deleted it: it is made again
				RecordId = Base::Create(Records, Values).Id();
				Base::Write(Row, AppEnv().Vals({{"res_id", static_cast<int64_t>(RecordId)}}));
			}
		}
		else
		{
			RecordId = Base::Create(Records, Values).Id();
			Base::Create(AppEnv()["ir.model.data"], AppEnv().Vals({{"module", Full.substr(0, DotAt)}, {"name", Full.substr(DotAt + 1)}, {"model", Model->NameText}, {"res_id", static_cast<int64_t>(RecordId)}}));
			if (Model->NameText == "res.groups")
			{
				MadeRoles.push_back(RecordId);
			}
		}
		Known[Full] = {Model->NameText, RecordId};
	}

	void FDataLoad::DeleteRecord(std::string_view Id)
	{
		const std::string Full = FullId(App, Id);
		const FRecordset Row = DataRow(Full);
		if (Row.IsEmpty())
		{
			return;
		}
		const std::string ModelName(Row.Get("model").AsStr());
		if (Env.ModelRegistry->Get(MakePermanentName(ModelName)))
		{
			const FRecordset Record = AppEnv()[ModelName].Browse({static_cast<st_id>(Row.Get("res_id").AsInt())}).Exists();
			if (!Record.IsEmpty())
			{
				Base::Unlink(Record);
			}
		}
		Base::Unlink(Row);
		Known.erase(Full);
	}

	bool FDataLoad::DeleteUnlessNeeded(const FRecordset& Row, const std::string& ModelName) const
	{
		const FRecordset Record = AppEnv()[ModelName].Browse({static_cast<st_id>(Row.Get("res_id").AsInt())}).Exists();
		if (!Record.IsEmpty())
		{
			try
			{
				AppEnv().Atomic([&]
				{ Base::Unlink(Record); });
			}
			catch (const FFault&)
			{
				throw; // a bug is no reason to keep a record
			}
			catch (const FError&)
			{
				return false;
			}
		}
		return true;
	}

	void FDataLoad::DropUnseen(bool bLeaving)
	{
		const FRecordset Rows = Base::Search(AppEnv()["ir.model.data"], FDomain{{"module", ST_EQ, App}}.OrderBy("id", true));
		for (uint32_t Index = 0; Index < Rows.Num(); ++Index)
		{
			const FRecordset Row = Rows[Index];
			if (Seen.count(App + "." + std::string(Row.Get("name").AsStr())) || Row.Get("noupdate").AsBool())
			{ // still in the files, or made by code and not by a file: the id of a model, say, that other apps have too
				if (bLeaving)
				{
					Base::Unlink(Row); // the app's name for it goes, and not what it names
				}
				continue;
			}
			const std::string ModelName(Row.Get("model").AsStr());
			const FModelClass* Model = Env.ModelRegistry->Get(MakePermanentName(ModelName));
			const bool bHasRecords = Model && !Model->bAbstract;
			if (bHasRecords ? DeleteUnlessNeeded(Row, ModelName) : !bLeaving)
			{
				Base::Unlink(Row);
			}
		}
	}

} // namespace Strata::Core
