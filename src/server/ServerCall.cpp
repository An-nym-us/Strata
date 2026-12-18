// Calling a method of a model from outside, as an app declared it: the arguments checked one by one, the result as JSON.
#include "models/Registry.h"
#include "server/ServerActions.h"
#include "server/ServerDescribe.h"
#include "server/ServerInput.h"
#include "server/ServerOutput.h"

#include <string>
#include <vector>

namespace Strata::Server
{

	namespace
	{

		// The number of a method that may be called from outside. A model that has none of that name says so, and one
		// that has it as its app's own business refuses.
		uint32_t CallableMethod(const FModelClass* Model, const std::string& Name, st_name NameId)
		{
			const uint32_t Id = NameId ? MethodFind(NameId) : 0;
			if (!Model->Chains.Has(Id))
			{
				RefuseRequest(404, "model '" + Model->NameText + "' has no method '" + NameForMessage(Name) + "'");
			}
			if (Name[0] == '_')
			{
				RefuseRequest(403, "method '" + Name + "' is internal to its app (its name starts with '_') and cannot be called from outside");
			}
			return Id;
		}

		st_value PointerTo(const void* Object)
		{
			st_value Value{};
			Value.type = ST_PTR;
			Value.u.p = Object;
			return Value;
		}

		// One argument, of the type (an ST_SIG code) the method was declared with.
		st_value ArgumentFrom(FRequest& ClientRequest, const FModelClass* Model, const std::string& Method, uint64_t Type, const FJson& Item, size_t Place)
		{
			const std::string What = "argument " + std::to_string(Place) + " of '" + Method + "'";
			switch (Type)
			{
				case ST_SIG_BOOL:
					return BooleanFrom(Item, What);
				case ST_SIG_INT:
					return WholeNumberFrom(Item, What);
				case ST_SIG_FLOAT:
					return NumberFrom(Item, What);
				case ST_SIG_TEXT:
					return TextFrom(Item, What);
				case ST_SIG_VALUE:
					return ValueOfAnyType(ClientRequest, Item, What);
				case ST_SIG_VALS:
					return PointerTo(ValsFrom(ClientRequest, Model, Item, What).Raw());
				case ST_SIG_DOMAIN:
					return PointerTo(ClientRequest.Keep(DomainFrom(ClientRequest, Model, Item, 0).Raw()));
				default:
					RefuseRequest(400, "method '" + Method + "' takes records as an argument, which a remote call cannot pass");
			}
		}

		std::vector<st_value> ArgumentsFrom(FRequest& ClientRequest, const FModelClass* Model, const std::string& Method, uint64_t Signature, const FJson& In)
		{
			static const FJson None = FJson::array();
			const FJson& Given = In.contains("args") ? In["args"] : None;
			const std::vector<uint64_t> Types = ArgCodes(Signature);
			if (!Given.is_array() || Given.size() != Types.size())
			{
				RefuseRequest(400, "method '" + Method + "' takes " + std::to_string(Types.size()) + (Types.size() == 1 ? " argument" : " arguments") +
				                       ", given as the list \"args\"");
			}
			std::vector<st_value> Arguments;
			for (size_t Index = 0; Index < Types.size(); ++Index)
			{
				Arguments.push_back(ArgumentFrom(ClientRequest, Model, Method, Types[Index], Given[Index], Index + 1));
			}
			return Arguments;
		}

		// What a method gave back, of the type it was declared with.
		FJson ResultJson(uint64_t Signature, const st_value& Returned)
		{
			switch (Signature & 15)
			{
				case ST_SIG_BOOL:
					return Returned.u.i != 0;
				case ST_SIG_RECORDS:
					return Returned.type == ST_IDS ? IdArray(Returned.u.ids, Returned.len) : FJson::array();
				case ST_SIG_INT:
				case ST_SIG_FLOAT:
				case ST_SIG_TEXT:
				case ST_SIG_VALUE:
					return ValueToJson(Returned);
				default:
					return nullptr;
			}
		}

	} // namespace

	FJson DoCall(FRequest& ClientRequest, FModelClass* Model, const std::string& Name, const FJson& In)
	{
		RefuseUnknownKeys(In, {"ids", "args"}, "call");
		const st_name NameId = FindPermanentName(Name);
		const uint64_t Signature = MethodSig(CallableMethod(Model, Name, NameId));
		const std::vector<st_value> Arguments = ArgumentsFrom(ClientRequest, Model, Name, Signature, In);
		const FRecordset Self = RecordsFrom(ClientRequest, Model, In, false);
		st_value Returned{};
		if (!GApi->call_dynamic(ClientRequest.Env()->Raw(), Self.Raw(), NameId, Arguments.data(), static_cast<uint32_t>(Arguments.size()), &Returned))
		{
			ClientRequest.ThrowPendingError();
		}
		FJson Out = FJson::object();
		Out["result"] = ResultJson(Signature, Returned);
		return Out;
	}

} // namespace Strata::Server
