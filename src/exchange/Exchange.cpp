// Files a person chose as rows, and rows as a file (Exchange.h). The files themselves are read and written by Sheets.h.
#include "exchange/Exchange.h"
#include "basics/Crypto.h"
#include "exchange/RequestParts.h"

#include <charconv>

namespace Strata::Server::Exchange
{
	using namespace Strata::Core;
	using EKind = Sheets::FCell::EKind;

	FJson ReadFile(const FJson& In)
	{
		std::string Bytes;
		if (!In.contains("data") || !In["data"].is_string() || !Crypto::FromBase64(In["data"].get_ref<const std::string&>(), Crypto::EBase64::Standard, Bytes))
		{
			RefuseImport("\"data\" is the file's bytes as base64 text");
		}
		const std::string Separator = TextOf(In, "separator", "");
		if (Separator.size() > 1 || Separator == "\"" || Separator == "\n" || Separator == "\r")
		{
			RefuseImport("\"separator\" is one character");
		}
		Sheets::FBook Book = Sheets::Read(Bytes, TextOf(In, "sheet", ""), Separator.empty() ? char(0) : Separator[0]);
		FJson Out = FJson::object();
		Out["sheets"] = std::move(Book.Names);
		Out["sheet"] = std::move(Book.Name);
		Out["separator"] = Book.Separator ? FJson(std::string(1, Book.Separator)) : FJson(nullptr);
		FJson Rows = FJson::array();
		for (size_t Row = 0; Row < Book.Rows.size(); ++Row)
		{
			FJson& Line = Rows.emplace_back(FJson::array());
			for (size_t Column = 0; Column < Book.Rows[Row].size(); ++Column)
			{
				std::string& Text = Book.Rows[Row][Column];
				double Value = 0;
				const bool bNumber = !Book.Numbers.empty() && Book.Numbers[Row][Column];
				std::from_chars(Text.data(), Text.data() + (bNumber ? Text.size() : 0), Value);
				Line.push_back(bNumber ? FJson(Value) : FJson(std::move(Text)));
			}
			Book.Rows[Row] = {};
		}
		Out["rows"] = std::move(Rows);
		return Out;
	}

	FJson MakeFile(const FJson& In)
	{
		std::vector<Sheets::FRow> Rows;
		for (const FJson& Row : ListOf(In, "rows", "a list of rows, each a list of texts and numbers"))
		{
			if (!Row.is_array())
			{
				RefuseImport("\"rows\" is a list of rows, each a list of texts and numbers");
			}
			Sheets::FRow& Line = Rows.emplace_back();
			for (const FJson& Cell : Row)
			{
				Line.push_back(Cell.is_string() ? Sheets::FCell{Cell.get<std::string>(), EKind::Text} : Cell.is_number() ? Sheets::FCell{Sheets::NumberText(Cell.get<double>()), EKind::Number}
				                                                                                                         : Sheets::FCell{});
			}
		}
		return FileJson(TextOf(In, "name", "Sheet"), Rows, OneOf(In, "format", {"xlsx", "csv"}));
	}

} // namespace Strata::Server::Exchange
