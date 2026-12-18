// The values of a record in a data file, read for the fields they are for: plain text, external ids, and Python.
#include "mounting/GivenRecord.h"
#include "basics/PythonText.h"
#include "basics/Text.h"
#include "mounting/DataLoad.h"
#include "records/Environment.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdlib>

namespace Strata::Core
{

	namespace
	{

		// A copy in the request's memory, where what a value points to has to be.
		template <class T>
		const T* Kept(FEnv& Env, const std::vector<T>& Items)
		{
			T* const Copy = static_cast<T*>(GApi->alloc(&Env.Abi, sizeof(T) * std::max<size_t>(1, Items.size())));
			std::copy(Items.begin(), Items.end(), Copy);
			return Copy;
		}

		// One entry of a list of commands, however it is spelled: the operation (the op of an st_command, -1 for none)
		// and what it is given.
		struct FWrittenCommand
		{
			int OperatorCode = -1;
			std::vector<const FPythonValue*> Given;
		};

		// Command.link(ref('a'))
		FWrittenCommand ReadNamedCommand(const FPythonValue& Item)
		{
			static const char* const Names[] = {"create", "update", "delete", "unlink", "link", "clear", "set"};
			FWrittenCommand Out;
			for (int Index = 0; Index < 7; ++Index)
			{
				if (Item.Text.substr(8) == Names[Index])
				{
					Out.OperatorCode = Index;
				}
			}
			for (const FPythonValue& Arg : Item.Items)
			{
				Out.Given.push_back(&Arg);
			}
			return Out;
		}

		// (4, ref('a')), (1, ref('a'), {...}), (6, 0, [ref('a')])
		FWrittenCommand ReadNumberedCommand(const FPythonValue& Item)
		{
			FWrittenCommand Out;
			const int OperatorCode = Out.OperatorCode = static_cast<int>(Item.Items[0].Number);
			const size_t Has = Item.Items.size();
			if ((OperatorCode == 0 || OperatorCode == 6) && Has > 2)
			{
				Out.Given.push_back(&Item.Items[2]);
			}
			else if (OperatorCode == 1 && Has > 2)
			{
				Out.Given.push_back(&Item.Items[1]);
				Out.Given.push_back(&Item.Items[2]);
			}
			else if (OperatorCode >= 2 && OperatorCode <= 4 && Has > 1)
			{
				Out.Given.push_back(&Item.Items[1]);
			}
			return Out;
		}

		FWrittenCommand ReadCommand(const FPythonValue& Item)
		{
			if (Item.Kind == FPythonValue::Call && Item.Text.starts_with("Command."))
			{
				return ReadNamedCommand(Item);
			}
			if (Item.Kind == FPythonValue::List && !Item.Items.empty() && Item.Items[0].Kind == FPythonValue::Int && Item.Items[0].Number >= 0 && Item.Items[0].Number <= 6)
			{
				return ReadNumberedCommand(Item);
			}
			return {};
		}

	} // namespace

	FGivenRecord::FGivenRecord(FDataLoad& In, const FModelClass* Of)
		: Load(In), Model(Of), Values(In.AppEnv().Vals())
	{
	}

	const FField& FGivenRecord::FieldOf(std::string_view Name) const
	{
		const int Slot = Model->Find(FindPermanentName(Name)); // looked up, not added: a name nobody has is no field
		if (Slot < 0)
		{
			Load.Fail("model '" + Model->NameText + "' has no field '" + std::string(Name) + "'");
		}
		return Model->Fields[static_cast<size_t>(Slot)];
	}

	std::string FGivenRecord::WhichField(const FField& Field) const
	{
		return "field '" + NameToText(Field.Name) + "' of " + Model->NameText;
	}

	void FGivenRecord::Give(const FField& Field, const FValue& Value)
	{
		GApi->vals_set(Values.Raw(), Field.Name, Value.Raw);
	}

	void FGivenRecord::SetText(const FField& Field, std::string_view Given)
	{
		Give(Field, TextValue(Field, Given));
	}

	void FGivenRecord::SetPython(const FField& Field, std::string_view Source)
	{
		Give(Field, PythonValue(Field, ReadPython(Source, [this](std::string_view Id)
		{ return Load.RecordOf(Id).Id; })));
	}

	void FGivenRecord::SetRecord(const FField& Field, std::string_view Id)
	{
		const FReferred& Target = Load.RecordOf(Id);
		if (Field.Type == ST_F_REFERENCE)
		{
			Give(Field, Load.AppEnv().Hold(Target.Text()));
			return;
		}
		Give(Field, Field.Type == ST_F_MANY2ONE ? FValue::Ref(Target.Id) : FValue(static_cast<int64_t>(Target.Id)));
	}

	void FGivenRecord::SetRecords(const FField& Field, const std::vector<st_id>& Ids)
	{
		Give(Field, CommandsValue({SetCommand(Ids)}));
	}

	void FGivenRecord::Save(const std::string& Id)
	{
		Load.MakeOrUpdateRecord(Model, Id, Values);
	}

	FValue FGivenRecord::TextValue(const FField& Field, std::string_view Given) const
	{
		const bool bKeepSpace = Field.Type == ST_F_TEXT || Field.Type == ST_F_HTML;
		const std::string Text(bKeepSpace ? Given : Trimmed(Given));
		if (IsMany(Field.Type))
		{
			Load.Fail(WhichField(Field) + " lists records: give it with eval=\"[...]\", or in a CSV column named '" + NameToText(Field.Name) + "/id'");
		}
		FVal Value;
		if (const char* Kind = FromText(Field.Type, Text, Value))
		{
			Load.Fail("'" + Text + "' is not " + Kind + " (" + WhichField(Field) + ")");
		}
		return Value.IsText() ? FValue(Load.AppEnv().Hold(Text)) : FValue(Value.View());
	}

	FValue FGivenRecord::PythonValue(const FField& Field, const FPythonValue& Python) const
	{
		if (IsMany(Field.Type))
		{
			return PythonCommands(Field, Python);
		}
		const bool bNumber = Field.Type == ST_F_FLOAT || Field.Type == ST_F_MONETARY;
		switch (Python.Kind)
		{
			case FPythonValue::None:
				return FValue();
			case FPythonValue::Bool:
				if (Field.Type == ST_F_BOOL)
				{
					return FValue(Python.Number != 0);
				}
				if (!Python.Number)
				{
					return FValue(); // False: nothing, as Odoo writes it
				}
				break;
			case FPythonValue::Int:
				if (Field.Type == ST_F_MANY2ONE)
				{
					return FValue::Ref(Python.Number);
				}
				if (Field.Type == ST_F_BOOL)
				{
					return FValue(Python.Number != 0);
				}
				return bNumber ? FValue(static_cast<double>(Python.Number)) : Field.Type == ST_F_INT ? FValue(Python.Number)
				                                                                                     : TextValue(Field, std::to_string(Python.Number));
			case FPythonValue::Float:
				if (bNumber)
				{
					return FValue(Python.Real);
				}
				if (Field.Type == ST_F_INT)
				{
					return FValue(static_cast<int64_t>(std::llround(Python.Real)));
				}
				break;
			case FPythonValue::Str:
				return TextValue(Field, Python.Text);
			case FPythonValue::List:
			case FPythonValue::Dict:
			case FPythonValue::Call:
				break;
		}
		Load.Fail("that value does not fit " + WhichField(Field));
	}

	FValue FGivenRecord::CommandsValue(const std::vector<st_command>& Commands) const
	{
		FValue Out;
		Out.Raw.type = ST_COMMANDS;
		Out.Raw.len = static_cast<uint32_t>(Commands.size());
		Out.Raw.u.p = Kept(Load.HostEnv(), Commands);
		return Out;
	}

	st_command FGivenRecord::SetCommand(const std::vector<st_id>& Ids) const
	{
		st_command Command{};
		Command.op = ST_CMD_SET;
		Command.ids = Kept(Load.HostEnv(), Ids);
		Command.n = static_cast<uint32_t>(Ids.size());
		return Command;
	}

	st_command FGivenRecord::SetCommand(const FField& Field, const FPythonValue& List) const
	{
		const bool bRecords = List.Kind == FPythonValue::List && std::all_of(List.Items.begin(), List.Items.end(), [](const FPythonValue& Item)
		{ return Item.Kind == FPythonValue::Int; });
		if (!bRecords)
		{
			Load.Fail(WhichField(Field) + ": a list of records is expected, like [ref('a'), ref('b')]");
		}
		std::vector<st_id> Ids;
		for (const FPythonValue& Item : List.Items)
		{
			Ids.push_back(Item.Number);
		}
		return SetCommand(Ids);
	}

	FValue FGivenRecord::PythonCommands(const FField& Field, const FPythonValue& Python) const
	{
		if (Python.Kind == FPythonValue::None || (Python.Kind == FPythonValue::Bool && !Python.Number))
		{
			st_command Clear{};
			Clear.op = ST_CMD_CLEAR;
			return CommandsValue({Clear});
		}
		if (Python.Kind != FPythonValue::List)
		{
			Load.Fail(WhichField(Field) + " lists records: give it a list");
		}
		const bool bPlain = std::all_of(Python.Items.begin(), Python.Items.end(), [](const FPythonValue& Item)
		{ return Item.Kind == FPythonValue::Int; });
		if (bPlain)
		{
			return CommandsValue({SetCommand(Field, Python)});
		}
		std::vector<st_command> Commands;
		for (const FPythonValue& Item : Python.Items)
		{
			Commands.push_back(PythonCommand(Field, Item));
		}
		return CommandsValue(Commands);
	}

	st_command FGivenRecord::PythonCommand(const FField& Field, const FPythonValue& Item) const
	{
		static const size_t Needs[] = {1, 2, 1, 1, 1, 0, 1};
		const auto [OperatorCode, Given] = ReadCommand(Item);
		if (OperatorCode < 0 || Given.size() != Needs[OperatorCode])
		{
			Load.Fail(WhichField(Field) + ": each entry is a command, like (0, 0, {'name': 'x'}), (4, ref('a')), (6, 0, [ref('a')]) or Command.link(ref('a'))");
		}
		if (OperatorCode == ST_CMD_SET)
		{
			return SetCommand(Field, *Given[0]);
		}
		st_command Command{};
		Command.op = static_cast<uint32_t>(OperatorCode);
		if (OperatorCode == ST_CMD_CREATE)
		{
			Command.vals = NestedValues(Field.LinkedModel, *Given[0]);
		}
		else if (OperatorCode != ST_CMD_CLEAR)
		{
			if (Given[0]->Kind != FPythonValue::Int)
			{
				Load.Fail(WhichField(Field) + ": a command names its record with ref('id')");
			}
			Command.id = Given[0]->Number;
			if (OperatorCode == ST_CMD_UPDATE)
			{
				Command.vals = NestedValues(Field.LinkedModel, *Given[1]);
			}
		}
		return Command;
	}

	st_vals* FGivenRecord::NestedValues(const FModelClass* Of, const FPythonValue& Dict) const
	{
		if (Dict.Kind != FPythonValue::Dict || !Of)
		{
			Load.Fail("the values of a record are written {'field': value, ...}");
		}
		FGivenRecord Nested(Load, Of);
		for (size_t Index = 0; Index + 1 < Dict.Items.size(); Index += 2)
		{
			if (Dict.Items[Index].Kind != FPythonValue::Str)
			{
				Load.Fail("the values of a record are written {'field': value, ...}");
			}
			const FField& Field = Nested.FieldOf(Dict.Items[Index].Text);
			Nested.Give(Field, Nested.PythonValue(Field, Dict.Items[Index + 1]));
		}
		return Nested.Values.Raw();
	}

	const char* FromText(uint32_t Type, const std::string& Text, FVal& Out)
	{
		Out = FVal{};
		switch (Type)
		{
			case ST_F_BOOL:
				Out.Type = ST_BOOL;
				Out.IntValue = Text == "1" || Text == "true" || Text == "True";
				return Out.IntValue || Text.empty() || Text == "0" || Text == "false" || Text == "False" ? nullptr : "true or false";
			case ST_F_INT:
			case ST_F_MANY2ONE:
				Out.Type = Type == ST_F_INT ? ST_INT : ST_REF;
				{ // digits and nothing else: no number too large for 64 bits, no spaces or other signs after it
					const std::optional<int64_t> Whole = WholeNumber(Text);
					Out.IntValue = Whole.value_or(0);
					return Whole ? nullptr : "a whole number";
				}
			case ST_F_FLOAT:
			case ST_F_MONETARY:
				Out.Type = ST_FLOAT;
				{ // written in decimals, and one there is: not hex, nan or inf, nor too large for a double
					const char* const Last = Text.data() + Text.size();
					const auto [Stopped, Error] = std::from_chars(Text.data(), Last, Out.FloatValue);
					return Error == std::errc() && Stopped == Last && std::isfinite(Out.FloatValue) ? nullptr : "a number";
				}
			case ST_F_DATE:
			{
				FDateValue Day;
				const bool bRead = FDateValue::Parse(Text, Day);
				Out.Type = ST_DATE;
				Out.IntValue = Day.Days;
				return bRead ? nullptr : "a date (write it like 2026-12-31)";
			}
			case ST_F_DATETIME:
			{
				FDatetimeValue Moment;
				const bool bRead = FDatetimeValue::Parse(Text, Moment);
				Out.Type = ST_DATETIME;
				Out.IntValue = Moment.Micros;
				return bRead ? nullptr : "a date and time (write it like 2026-12-31 18:30:00)";
			}
			default:
				Out = FVal::OfStr(Text);
				return nullptr;
		}
	}

} // namespace Strata::Core
