// Strata: views. A screen is XML kept in ir.ui.view, and any app can change
// any other app's screen with a view that inherits from it. What a client gets
// is the view with every such change applied, as in Odoo.
#include "views/Views.h"
#include "access/Access.h"
#include "basics/PythonText.h"
#include "records/Database.h"
#include "records/Environment.h"
#include "views/DefaultViews.h"
#include "views/InheritedViews.h"
#include "views/ViewChecks.h"
#include "views/ViewForUser.h"

#include <Strata/BaseModels.h>
#include <pugixml.hpp>

#include <sstream>

namespace Strata::Core
{
	namespace
	{
		// Checks a view when it is saved: well-formed, its changes find their place, its fields exist.
		TMethod<void()> CheckXml{"_check_xml"};

		void CheckViews(TCall<void()>& Self)
		{
			for (uint32_t Index = 0; Index < Self.Num(); ++Index)
			{
				const FRecordset View = Self[Index];
				if (View.Get("arch_db").IsNull() || View.Get("arch_db").AsStr().empty())
				{
					continue; // nothing to draw yet
				}
				CheckView(View);
			}
		}

		// ---- what a client gets ----------------------------------------------------------

		std::string Print(const pugi::xml_node& Node)
		{
			std::ostringstream Out;
			Node.print(Out, "", pugi::format_raw);
			return Out.str();
		}

		// What only the host can do for a client: conditions and contexts written
		// as Python lists are also given as JSON (domain-json, context-json), and
		// the texts people read come in the language of the request. Those twins are
		// the host's alone: one a view's author wrote is dropped, not passed on.
		void FinishForClient(pugi::xml_node Node, const FModelClass* Model)
		{
			TranslateNode(Node, Model);
			if (Node.type() != pugi::node_element)
			{
				return;
			}
			if (std::string_view(Node.name()) == "tree")
			{
				Node.set_name("list");
			}
			for (const char* Name : {"domain", "context", "filter_domain"})
			{
				const pugi::xml_attribute Written = Node.attribute(Name);
				const std::string Twin = std::string(Name) + "-json";
				std::string Json;
				while (Node.remove_attribute(Twin.c_str()))
				{ // every one of them, should a view kept from before hold the attribute twice
				}
				if (Written && PythonToJson(Written.value(), Json))
				{
					Node.append_attribute(Twin.c_str()).set_value(Json.c_str());
				}
			}
			for (pugi::xml_node Child : Node.children())
			{
				FinishForClient(Child, Model);
			}
		}

		// The view with this id, or the one that stands on its own which it changes.
		FRecordset ViewOfId(const FRecordset& Views, int64_t ViewId, const FModelClass* Model)
		{
			const FRecordset Asked = Views.Browse({static_cast<st_id>(ViewId)}).Exists();
			if (Asked.IsEmpty())
			{
				throw FError("there is no view with id " + std::to_string(ViewId));
			}
			FRecordset View = RootOf(Asked);
			if (View.Get("model").IsNull() || View.Get("model").AsStr() != Model->NameText)
			{
				ViewFail(View, "it is not a view of " + Model->NameText);
			}
			return View;
		}

		// The view of this type that comes first for a model; none when nobody wrote one.
		FRecordset ViewOfType(const FRecordset& Views, const std::string& Type, const FModelClass* Model)
		{
			// "active" is asked for by name: a request's active_test=false does not bring an archived view back (S24)
			const FRecordset Found = Base::Search(Views, FDomain{{"model", ST_EQ, Model->NameText}, {"type", ST_EQ, Type}, {"active", ST_EQ, true}}.OrderBy("priority, id"));
			for (uint32_t Index = 0; Index < Found.Num(); ++Index)
			{
				if (!IsExtension(Found[Index]))
				{
					return Found[Index];
				}
			}
			return {};
		}

		FVals ViewOf(TCall<FVals(int64_t, std::string_view)>& Self, int64_t ViewId, std::string_view AskedType)
		{
			const FModelClass* Model = reinterpret_cast<FCache*>(Self.Raw().cache)->ModelClass;
			// Whoever may read a model may have its screens; the views themselves are the
			// administrators' to change, so they are read as the system (as Odoo reads them).
			Self.CheckAccess(EPerm::Read);
			const Strata::FEnv Env = Self.Env().Sudo();
			const FRecordset Views = Env["ir.ui.view"];
			std::string Type(AskedType == "tree" ? std::string_view("list") : AskedType);
			FRecordset View;
			if (ViewId)
			{
				View = ViewOfId(Views, ViewId, Model);
				Type = std::string(View.Get("type").AsStr());
			}
			else
			{
				if (Type.empty())
				{
					Type = "form";
				}
				View = ViewOfType(Views, Type, Model);
			}
			pugi::xml_document Document;
			if (View.IsEmpty())
			{
				const std::string Made = DefaultArch(Model, Type);
				// not fuzzed: the view the server makes itself when a model has none
				Document.load_buffer(Made.data(), Made.size());
			}
			else
			{
				CombineView(Env, View, Document);
			}
			const pugi::xml_node Top = Document.document_element();
			Document.document_element().remove_attribute("groups");
			RemoveHidden(HostEnv(Self), Top, Model);
			FinishForClient(Top, Model);
			return Env.Vals({{"arch", Print(Top)}, {"id", static_cast<int64_t>(View.IsEmpty() ? 0 : View.Id())}, {"type", Type}, {"model", Model->NameText}});
		}

	} // namespace

	void DefineViewMethods(FAppDef& App)
	{
		FModelBuilder(ModelDefOf(App, "base")).Method(Base::GetView, [](TCall<FVals(int64_t, std::string_view)>& Self, int64_t ViewId, std::string_view Type)
		{ return ViewOf(Self, ViewId, Type); });
		FModelBuilder(ModelDefOf(App, "ir.ui.view"))
			.Method(CheckXml, [](TCall<void()>& Self)
		{ CheckViews(Self); })
			.Constrains("_check_xml", {"arch_db", "inherit_id", "model", "type", "mode", "active", "priority"});
	}

} // namespace Strata::Core
