// Reading the paths of columns and the fields they go through (Columns.h).
#include "exchange/Columns.h"
#include "access/Access.h"
#include "exchange/RequestParts.h"

#include <algorithm>
#include <set>

#define LOCTEXT_NAMESPACE "Exchange"

namespace Strata::Server::Exchange
{
	using namespace Strata::Core;

	const FField& FieldOf(Core::FEnv* Env, const FModelClass* Model, const std::string& Name)
	{
		const st_name Id = FindPermanentName(Name);
		const int Slot = Id ? Model->Find(Id) : -1;
		if (Slot < 0 || !FieldShown(Env, Model, Model->Fields[static_cast<size_t>(Slot)]))
		{
			RefuseImport(NoSuchField(Model, Name.size() > 80 ? Name.substr(0, 80) + "..." : Name));
		}
		return Model->Fields[static_cast<size_t>(Slot)];
	}

	bool IsId(const std::string& Step)
	{
		return Step == "id" || Step == ".id";
	}

	FError NoFiles(const FField& Field)
	{
		return FError(FLocText::Format(LOCTEXT("NoFiles", "'{0}' holds a file or a picture, which a sheet cannot."), Field.Label));
	}

	std::vector<std::string> StepsOfPath(const std::string& Path)
	{
		std::vector<std::string> Out;
		for (size_t At = 0; At <= Path.size();)
		{
			const size_t Next = std::min(Path.find('/', At), Path.size());
			Out.push_back(Path.substr(At, Next - At));
			At = Next + 1;
		}
		if (Out.size() > 8)
		{
			RefuseImport("a path goes through at most 8 fields");
		}
		for (size_t At = 0; At + 1 < Out.size(); ++At)
		{
			if (IsId(Out[At]))
			{
				RefuseImport("nothing follows '" + Out[At] + "' in a path");
			}
		}
		return Out;
	}

	const std::chrono::time_zone* ClockOf(Core::FEnv* Env)
	{
		const std::string Zone = ZoneOf(Env);
		return Zone.empty() ? nullptr : std::chrono::locate_zone(Zone);
	}

	std::vector<FColumn> ColumnsOf(Core::FEnv* Env, const FModelClass* Model, const FJson& Fields)
	{
		std::vector<FColumn> Out;
		std::set<std::string> Seen;
		for (size_t At = 0; At < Fields.size(); ++At)
		{
			if (Fields[At].is_null())
			{
				continue; // a column that is left out
			}
			if (!Fields[At].is_string())
			{
				RefuseImport("\"fields\" is a list of fields, one for each column, with null for a column to leave out");
			}
			const std::string Path = Fields[At].get<std::string>();
			const std::vector<std::string> Parts = StepsOfPath(Path);
			// A link is said once, by its name, "/id" or "/.id"; so is the record itself.
			if (!Seen.insert(!IsId(Parts.back()) ? Path : Parts.size() == 1 ? "id"
			                                                                : Path.substr(0, Path.rfind('/')))
			         .second)
			{
				throw FError(FLocText::Format(LOCTEXT("Twice", "Two columns are for the same field, '{0}'"), Path));
			}
			const FModelClass* On = Model;
			for (size_t Step = 0; Step < Parts.size() && !IsId(Parts[Step]); ++Step)
			{
				const FField& Field = FieldOf(Env, On, Parts[Step]);
				if (Step + 1 == Parts.size())
				{
					if (Field.Type == ST_F_BINARY)
					{
						throw NoFiles(Field);
					}
					break;
				}
				if (!Field.LinkedModel || (Field.Type != ST_F_ONE2MANY && !IsId(Parts[Step + 1])))
				{
					RefuseImport("'" + Path + "': a linked record is found by its name ('" + Parts[Step] + "'), or by '" + Parts[Step] + "/id' or '" + Parts[Step] + "/.id'");
				}
				On = Field.LinkedModel;
			}
			Out.push_back(FColumn{Parts, At});
		}
		if (Out.empty())
		{
			throw FError(LOCTEXT("NoColumns", "No column is for a field: there is nothing to import"));
		}
		return Out;
	}

} // namespace Strata::Server::Exchange

#undef LOCTEXT_NAMESPACE
