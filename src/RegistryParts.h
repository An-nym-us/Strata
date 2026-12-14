// What the files that build the model classes share with each other and nobody else: Registry.cpp and
// the Registry*.cpp beside it.
#pragma once

#include "Core.h"

#include <algorithm>

namespace Strata::Core
{

	// The options of models and fields, as names.
	struct FKeys
	{
		st_name Base = MakePermanentName("base"), Description = MakePermanentName("description"), Table = MakePermanentName("table"),
				RecName = MakePermanentName("rec_name"), Abstract = MakePermanentName("abstract"), Transient = MakePermanentName("transient"), Required = MakePermanentName("required"),
				Readonly = MakePermanentName("readonly"), Label = MakePermanentName("label"), DefaultValue = MakePermanentName("default"),
				Comodel = MakePermanentName("comodel"), Selection = MakePermanentName("selection"), SelectionAdd = MakePermanentName("selection_add"),
				Help = MakePermanentName("help"), Store = MakePermanentName("store"), Name = MakePermanentName("name"), Inverse = MakePermanentName("inverse"),
				Relation = MakePermanentName("relation"), Column1 = MakePermanentName("column1"), Column2 = MakePermanentName("column2"), Ondelete = MakePermanentName("ondelete"), Compute = MakePermanentName("compute"),
				Depends = MakePermanentName("depends"), Related = MakePermanentName("related"), Order = MakePermanentName("order"), Digits = MakePermanentName("digits"),
				Size = MakePermanentName("size"), Index = MakePermanentName("index"), TextIndex = MakePermanentName("text_index"), Copy = MakePermanentName("copy"), CurrencyField = MakePermanentName("currency_field"),
				Domain = MakePermanentName("domain"), DefaultMethod = MakePermanentName("default_method"), GroupExpand = MakePermanentName("group_expand"), SearchMethod = MakePermanentName("search_method"), RenamedFrom = MakePermanentName("renamed_from"), LogAccess = MakePermanentName("log_access"),
				CreateDate = MakePermanentName("create_date"), WriteDate = MakePermanentName("write_date"), Active = MakePermanentName("active"),
				CreateUid = MakePermanentName("create_uid"), WriteUid = MakePermanentName("write_uid"), ResUsers = MakePermanentName("res.users"),
				InverseMethod = MakePermanentName("inverse_method"), DependsContext = MakePermanentName("depends_context"), Secret = MakePermanentName("secret"),
				Groups = MakePermanentName("groups"), CheckCompany = MakePermanentName("check_company"),
				ForDatabase = MakePermanentName("for_database"), Replaces = MakePermanentName("replaces"), ImpliedGroup = MakePermanentName("implied_group"),
				OwnTable = MakePermanentName("own_table"), Through = MakePermanentName("access_through"), AboutField = MakePermanentName("about_field"), ByCode = MakePermanentName("by_code"), ResId = MakePermanentName("res_id");
	};
	inline const FKeys& AttributeNames()
	{
		static FKeys Keys;
		return Keys;
	}

	inline bool IsTrue(const FVal& Value)
	{
		return Value.Type == ST_FLOAT ? Value.FloatValue != 0 : (Value.Type != ST_NULL && Value.Type != ST_STR && Value.IntValue != 0);
	}

	// The model a list declared OwnTable() holds its records in, for the model `Owner` that has the
	// list: "project.task" and a list of "mail.message" give "project.task.message".
	inline std::string OwnTableOf(const FModelClass* Owner, const std::string& Template)
	{
		return Owner->NameText + Template.substr(std::min(Template.rfind('.'), Template.size()));
	}

	// "field 'sale.order.name'", as errors about a field start.
	inline std::string WhereOf(const FModelClass& Model, const FField& Field)
	{
		return "field '" + Model.NameText + "." + NameToText(Field.Name) + "'";
	}

	// The number of the method `Named` that `Model` has and that is declared with `Signature`; throws an error
	// that starts with `Where` ("field 'x.y' is computed by") and ends with `Shape` ("take nothing") otherwise.
	uint32_t MethodFor(const FModelClass& Model, const std::string& Named, uint64_t Signature, const std::string& Where, const char* Shape);

} // namespace Strata::Core
