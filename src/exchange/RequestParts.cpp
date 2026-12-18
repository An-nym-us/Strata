// Reading what a request to the exchange says (RequestParts.h).
#include "exchange/RequestParts.h"
#include "basics/Crypto.h"

namespace Strata::Server::Exchange
{
	using namespace Strata::Core;

	void RefuseImport(const std::string& What)
	{
		throw FMalformed(What);
	}

	std::string TextOf(const FJson& In, const char* Key, const char* Otherwise)
	{
		if (!In.contains(Key) || In[Key].is_null())
		{
			return Otherwise;
		}
		if (!In[Key].is_string())
		{
			RefuseImport("\"" + std::string(Key) + "\" is text");
		}
		return In[Key].get<std::string>();
	}

	bool FlagOf(const FJson& In, const char* Key)
	{
		if (In.contains(Key) && !In[Key].is_boolean())
		{
			RefuseImport("\"" + std::string(Key) + "\" is true or false");
		}
		return In.contains(Key) && In[Key].get<bool>();
	}

	std::string OneOf(const FJson& In, const char* Key, std::initializer_list<const char*> Words)
	{
		const std::string Said = TextOf(In, Key, *Words.begin());
		std::string List;
		for (const char* Word : Words)
		{
			if (Said == Word)
			{
				return Said;
			}
			List += (List.empty() ? "\"" : ", \"") + std::string(Word) + "\"";
		}
		RefuseImport("\"" + std::string(Key) + "\" is one of " + List);
	}

	const FJson& ListOf(const FJson& In, const char* Key, const char* What)
	{
		if (!In.contains(Key) || !In[Key].is_array()) // untested (without "!In.contains(Key)"): a name that is not there would be read
		{
			RefuseImport("\"" + std::string(Key) + "\" is " + What);
		}
		return In[Key];
	}

	std::string FileBytes(const std::string& Name, const std::vector<Sheets::FRow>& Rows, const std::string& Format)
	{
		return Format == "csv" ? Sheets::ToCsv(Rows) : Sheets::ToXlsx(Name, Rows);
	}

	FJson FileJson(const std::string& Name, const std::vector<Sheets::FRow>& Rows, const std::string& Format)
	{
		return FJson{{"name", Name + "." + Format}, {"data", Crypto::ToBase64(FileBytes(Name, Rows, Format), Crypto::EBase64::Standard)}};
	}

} // namespace Strata::Server::Exchange
