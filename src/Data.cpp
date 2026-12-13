// Strata: what an app ships besides code. Records to load when it is installed
// or upgraded (Odoo's XML and CSV data files), texts per language (.po files),
// and the bookkeeping of which app is in the database at which version.
#include "Core.h"

#include <Strata/BaseModels.h>
#include <pugixml.hpp>

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <sstream>

namespace Strata::Core
{
	namespace
	{
		// ---- .po files: one language's texts ------------------------------------------

		struct FPoEntry
		{
			std::string Context, Source, Text;
		};

		// What a line holds between its first and last quote.
		std::string PoString(std::string_view Line)
		{
			const size_t First = Line.find('"'), Last = Line.rfind('"');
			std::string Out;
			if (First == std::string_view::npos || Last <= First)
			{
				return Out;
			}
			for (size_t At = First + 1; At < Last; ++At)
			{
				char Ch = Line[At];
				if (Ch == '\\' && At + 1 < Last)
				{
					const char Next = Line[++At];
					Ch = Next == 'n' ? '\n' : Next == 't' ? '\t'
					                      : Next == 'r'   ? '\r'
					                                      : Next;
				}
				Out += Ch;
			}
			return Out;
		}

		bool StartsWith(std::string_view Text, std::string_view Start)
		{
			return Text.substr(0, Start.size()) == Start;
		}

		std::vector<FPoEntry> ParsePo(std::string_view Bytes)
		{
			if (StartsWith(Bytes, "\xEF\xBB\xBF"))
			{
				Bytes.remove_prefix(3);
			}
			std::vector<FPoEntry> Out;
			FPoEntry Entry;
			std::string* Into = nullptr;
			bool bHasText = false;
			const auto Flush = [&]
			{
				if (bHasText)
				{
					Out.push_back(std::move(Entry));
				}
				Entry = FPoEntry{};
				Into = nullptr;
				bHasText = false;
			};
			for (size_t At = 0; At <= Bytes.size();)
			{
				size_t End = Bytes.find('\n', At);
				if (End == std::string_view::npos)
				{
					End = Bytes.size();
				}
				std::string_view Line = Bytes.substr(At, End - At);
				At = End + 1;
				while (!Line.empty() && std::isspace(static_cast<unsigned char>(Line.back())))
				{
					Line.remove_suffix(1);
				}
				while (!Line.empty() && std::isspace(static_cast<unsigned char>(Line.front())))
				{
					Line.remove_prefix(1);
				}
				if (Line.empty())
				{
					Flush();
				}
				else if (Line[0] == '#')
				{
					continue;
				}
				else if (StartsWith(Line, "msgctxt"))
				{
					if (bHasText)
					{
						Flush();
					}
					Entry.Context = PoString(Line);
					Into = &Entry.Context;
				}
				else if (StartsWith(Line, "msgid_plural"))
				{
					Into = nullptr;
				}
				else if (StartsWith(Line, "msgid"))
				{
					if (bHasText)
					{
						Flush();
					}
					Entry.Source = PoString(Line);
					Into = &Entry.Source;
				}
				else if (StartsWith(Line, "msgstr"))
				{
					Entry.Text = PoString(Line);
					Into = &Entry.Text;
					bHasText = true;
				}
				else if (Line[0] == '"' && Into)
				{
					*Into += PoString(Line);
				}
			}
			Flush();
			return Out;
		}

		// ---- data files ------------------------------------------------------------------

		struct FLoad
		{
			FEnv* Env;
			Strata::FEnv Sdk;
			std::string App, File;
			std::set<std::string> Seen;                                           // "app.id" of every record the files gave
			std::unordered_map<std::string, std::pair<std::string, st_id>> Known; // external id: (model, record)
			std::vector<st_id> NewRoles;                                          // the roles the files gave that the database did not have

			[[noreturn]] void Fail(const std::string& Why) const
			{
				throw FError("app '" + App + "'" + (File.empty() ? "" : ", " + File) + ": " + Why);
			}
		};

		std::string FullId(const std::string& App, std::string_view Id)
		{
			return Id.find('.') == std::string_view::npos ? App + "." + std::string(Id) : std::string(Id);
		}

		// The row of ir.model.data for an external id; empty when there is none.
		FRecordset DataRow(FLoad& Load, const std::string& Full)
		{
			const size_t Dot = Full.find('.');
			return Base::Search(Load.Sdk["ir.model.data"], FDomain{{"module", ST_EQ, Full.substr(0, Dot)}, {"name", ST_EQ, Full.substr(Dot + 1)}});
		}

		// The record an external id names.
		st_id RefId(FLoad& Load, std::string_view Id)
		{
			const std::string Full = FullId(Load.App, Id);
			auto Found = Load.Known.find(Full);
			if (Found == Load.Known.end())
			{
				const FRecordset Row = DataRow(Load, Full);
				if (Row.IsEmpty())
				{
					Load.Fail("there is no record with the external id '" + Full + "'. Files load in the order app.json lists them, and a record must come before what refers to it");
				}
				Found = Load.Known.emplace(Full, std::make_pair(std::string(Row.Get("model").AsStr()), static_cast<st_id>(Row.Get("res_id").AsInt()))).first;
			}
			return Found->second.second;
		}

		// A view's text with each %(external id)d in it as the number of that record, as Odoo writes the
		// action a button opens: <button type="action" name="%(action_tasks)d"/>.
		std::string WithIds(FLoad& Load, const std::string& Text)
		{
			std::string Out;
			size_t From = 0;
			for (size_t At = Text.find("%("); At != std::string::npos; At = Text.find("%(", From))
			{
				const size_t End = Text.find(")d", At);
				if (End == std::string::npos)
				{
					break;
				}
				Out += Text.substr(From, At - From) + std::to_string(RefId(Load, Text.substr(At + 2, End - At - 2)));
				From = End + 2;
			}
			return Out + Text.substr(From);
		}

		const FField& FieldOf(const FLoad& Load, const FModelClass* Model, std::string_view Name)
		{
			const int Slot = Model->Find(FindPermanentName(Name)); // looked up, not added: a name nobody has is no field
			if (Slot < 0)
			{
				Load.Fail("model '" + Model->NameS + "' has no field '" + std::string(Name) + "'");
			}
			return Model->Fields[static_cast<size_t>(Slot)];
		}

		// A value written as text, for a field of this type.
		FValue TextValue(FLoad& Load, const FModelClass* Model, const FField& Field, std::string_view Given)
		{
			const bool bKeepSpace = Field.Type == ST_F_TEXT || Field.Type == ST_F_HTML;
			const std::string Text(bKeepSpace ? Given : Trimmed(Given));
			if (IsMany(Field.Type))
			{
				Load.Fail("field '" + NameToText(Field.Name) + "' of " + Model->NameS + " lists records: give it with eval=\"[...]\", or in a CSV column named '" + NameToText(Field.Name) + "/id'");
			}
			FVal Value;
			if (const char* Kind = FromText(Field.Type, Text, Value))
			{
				Load.Fail("'" + Text + "' is not " + Kind + " (field '" + NameToText(Field.Name) + "' of " + Model->NameS + ")");
			}
			return Value.IsText() ? FValue(Load.Sdk.Hold(Text)) : FValue(Value.View());
		}

		// ---- eval="...": the small part of Python that data files use ---------------------

		struct FPy
		{
			enum EKind
			{
				None,
				Bool,
				Int,
				Float,
				Str,
				List,
				Dict,
				Call
			} Kind = None;
			int64_t Number = 0;
			double Real = 0;
			std::string Text;       // Str: the text; Call: the function's name
			std::vector<FPy> Items; // List: its items; Dict: key, value, key, value; Call: what it is given
		};

		class FPyReader
		{
			FLoad& Load;
			std::string_view Src;
			size_t At = 0;

			[[noreturn]] void Bad(const std::string& Why) const
			{
				Load.Fail("eval=\"" + std::string(Src) + "\": " + Why +
				          ". An eval can hold True, False, None, numbers, quoted texts, ref('id'), lists, and Command.create, update, delete, unlink, link, clear or set");
			}
			void Skip()
			{
				while (At < Src.size() && std::isspace(static_cast<unsigned char>(Src[At])))
				{
					++At;
				}
			}
			bool Take(char Ch)
			{
				Skip();
				if (At < Src.size() && Src[At] == Ch)
				{
					++At;
					return true;
				}
				return false;
			}
			std::vector<FPy> Sequence(char Close)
			{
				std::vector<FPy> Items;
				while (!Take(Close))
				{
					Items.push_back(Value());
					if (!Take(','))
					{
						if (!Take(Close))
						{
							Bad(std::string("',' or '") + Close + "' is missing");
						}
						break;
					}
				}
				return Items;
			}
			// A value inside a value inside a value: each level is a call inside a call, and a
			// text made of a hundred thousand brackets would run the program out of stack.
			int Depth = 0;
			struct FDeeper
			{
				int& Depth;
				explicit FDeeper(int& In)
					: Depth(In)
				{
					++Depth;
				}
				~FDeeper()
				{
					--Depth;
				}
			};
			FPy Value()
			{
				const FDeeper Deeper(Depth);
				if (Depth > 64)
				{
					Bad("it is nested more than 64 deep");
				}
				Skip();
				if (At >= Src.size())
				{
					Bad("it ends too soon");
				}
				const char Ch = Src[At];
				FPy Out;
				if (Ch == '[' || Ch == '(')
				{
					++At;
					Out.Kind = FPy::List;
					Out.Items = Sequence(Ch == '[' ? ']' : ')');
					return Out;
				}
				if (Ch == '{')
				{
					++At;
					Out.Kind = FPy::Dict;
					while (!Take('}'))
					{
						Out.Items.push_back(Value());
						if (!Take(':'))
						{
							Bad("':' is missing after a key");
						}
						Out.Items.push_back(Value());
						if (!Take(','))
						{
							if (!Take('}'))
							{
								Bad("',' or '}' is missing");
							}
							break;
						}
					}
					return Out;
				}
				if (Ch == '\'' || Ch == '"')
				{
					Out.Kind = FPy::Str;
					for (++At; At < Src.size() && Src[At] != Ch; ++At)
					{
						if (Src[At] == '\\' && At + 1 < Src.size())
						{
							const char Next = Src[++At];
							Out.Text += Next == 'n' ? '\n' : Next == 't' ? '\t'
							                                             : Next;
						}
						else
						{
							Out.Text += Src[At];
						}
					}
					if (At >= Src.size())
					{
						Bad("a text is not closed");
					}
					++At;
					return Out;
				}
				if (std::isdigit(static_cast<unsigned char>(Ch)) || Ch == '-' || Ch == '+' || Ch == '.')
				{
					size_t End = At + 1;
					bool bFloat = Ch == '.';
					while (End < Src.size() && (std::isdigit(static_cast<unsigned char>(Src[End])) || Src[End] == '.'))
					{
						bFloat = bFloat || Src[End] == '.';
						++End;
					}
					const std::string Number(Src.substr(At, End - At));
					At = End;
					Out.Kind = bFloat ? FPy::Float : FPy::Int;
					bool bFits = true;
					char* Read = nullptr; // where the number read ends: all of what was written, or it is not one ('1.2.3', a lone '-')
					errno = 0;
					if (bFloat)
					{
						Out.Real = std::strtod(Number.c_str(), &Read);
						bFits = std::isfinite(Out.Real);
					}
					else
					{
						Out.Number = std::strtoll(Number.c_str(), &Read, 10);
						bFits = errno != ERANGE;
					}
					if (Read != Number.c_str() + Number.size() || Number.find_first_of("0123456789") == std::string::npos)
					{
						Bad("'" + Number + "' is not a number");
					}
					if (!bFits)
					{ // a number held as "inf" or cut to the largest there is would not be the one written
						Bad("the number " + Number + " is too big");
					}
					return Out;
				}
				if (std::isalpha(static_cast<unsigned char>(Ch)) || Ch == '_')
				{
					size_t End = At;
					while (End < Src.size() && (std::isalnum(static_cast<unsigned char>(Src[End])) || Src[End] == '_' || Src[End] == '.'))
					{
						++End;
					}
					const std::string Name(Src.substr(At, End - At));
					At = End;
					if (Name == "True" || Name == "False")
					{
						Out.Kind = FPy::Bool;
						Out.Number = Name == "True";
						return Out;
					}
					if (Name == "None")
					{
						return Out;
					}
					if (!Take('('))
					{
						Bad("'" + Name + "' is not known");
					}
					Out.Kind = FPy::Call;
					Out.Text = Name;
					Out.Items = Sequence(')');
					if (Name == "ref")
					{
						if (!Load.Env)
						{
							Bad("ref() is for data files");
						}
						if (Out.Items.size() != 1 || Out.Items[0].Kind != FPy::Str)
						{
							Bad("ref takes one external id in quotes");
						}
						FPy Id;
						Id.Kind = FPy::Int;
						Id.Number = RefId(Load, Out.Items[0].Text);
						return Id;
					}
					return Out;
				}
				Bad(std::string("'") + Ch + "' is not expected there");
			}

		public:
			FPyReader(FLoad& InLoad, std::string_view Source)
				: Load(InLoad), Src(Source)
			{
			}
			FPy Whole()
			{
				FPy Out = Value();
				Skip();
				if (At != Src.size())
				{
					Bad("there is more after the value");
				}
				return Out;
			}
		};

		FVals PyVals(FLoad& Load, const FModelClass* Model, const FPy& Dict);

		template <class T>
		T* Kept(FLoad& Load, size_t Count)
		{
			return static_cast<T*>(GApi->alloc(&Load.Env->Abi, sizeof(T) * std::max<size_t>(1, Count)));
		}

		FValue CommandsValue(const st_command* Commands, uint32_t Count)
		{
			FValue Out;
			Out.Raw.type = ST_COMMANDS;
			Out.Raw.len = Count;
			Out.Raw.u.p = Commands;
			return Out;
		}

		// Commands for a field that lists records: Odoo's [(0, 0, {...}), (4, id), (6, 0, [ids])],
		// Command.create({...}) and the rest, or a plain list of ids (these records and no others).
		FValue PyCommands(FLoad& Load, const FModelClass* Model, const FField& Field, const FPy& Py)
		{
			const std::string Where = "field '" + NameToText(Field.Name) + "' of " + Model->NameS;
			if (Py.Kind == FPy::None || (Py.Kind == FPy::Bool && !Py.Number))
			{
				st_command* Clear = Kept<st_command>(Load, 1);
				*Clear = st_command{};
				Clear->op = ST_CMD_CLEAR;
				return CommandsValue(Clear, 1);
			}
			if (Py.Kind != FPy::List)
			{
				Load.Fail(Where + " lists records: give it a list");
			}
			const auto IdsOf = [&](const FPy& List, st_command& Command)
			{
				if (List.Kind != FPy::List)
				{
					Load.Fail(Where + ": a list of records is expected, like [ref('a'), ref('b')]");
				}
				st_id* Ids = Kept<st_id>(Load, List.Items.size());
				for (size_t Index = 0; Index < List.Items.size(); ++Index)
				{
					if (List.Items[Index].Kind != FPy::Int)
					{
						Load.Fail(Where + ": a list of records is expected, like [ref('a'), ref('b')]");
					}
					Ids[Index] = List.Items[Index].Number;
				}
				Command.ids = Ids;
				Command.n = static_cast<uint32_t>(List.Items.size());
			};
			st_command* Commands = Kept<st_command>(Load, Py.Items.size());
			uint32_t Count = 0;
			const bool bPlain = std::all_of(Py.Items.begin(), Py.Items.end(), [](const FPy& Item)
			{ return Item.Kind == FPy::Int; });
			if (bPlain)
			{
				st_command Command{};
				Command.op = ST_CMD_SET;
				IdsOf(Py, Command);
				Commands[Count++] = Command;
				return CommandsValue(Commands, Count);
			}
			static const char* const Names[] = {"create", "update", "delete", "unlink", "link", "clear", "set"};
			for (const FPy& Item : Py.Items)
			{
				// Both spellings come down to an operation and what it is given.
				int Op = -1;
				std::vector<const FPy*> Given;
				if (Item.Kind == FPy::Call && StartsWith(Item.Text, "Command."))
				{
					for (int Index = 0; Index < 7; ++Index)
					{
						if (Item.Text.substr(8) == Names[Index])
						{
							Op = Index;
						}
					}
					for (const FPy& Arg : Item.Items)
					{
						Given.push_back(&Arg);
					}
				}
				else if (Item.Kind == FPy::List && !Item.Items.empty() && Item.Items[0].Kind == FPy::Int && Item.Items[0].Number >= 0 && Item.Items[0].Number <= 6)
				{
					Op = static_cast<int>(Item.Items[0].Number);
					const size_t Has = Item.Items.size();
					if ((Op == 0 || Op == 6) && Has > 2)
					{
						Given.push_back(&Item.Items[2]);
					}
					else if (Op == 1 && Has > 2)
					{
						Given.push_back(&Item.Items[1]);
						Given.push_back(&Item.Items[2]);
					}
					else if (Op >= 2 && Op <= 4 && Has > 1)
					{
						Given.push_back(&Item.Items[1]);
					}
				}
				static const size_t Needs[] = {1, 2, 1, 1, 1, 0, 1};
				if (Op < 0 || Given.size() != Needs[Op])
				{
					Load.Fail(Where + ": each entry is a command, like (0, 0, {'name': 'x'}), (4, ref('a')), (6, 0, [ref('a')]) or Command.link(ref('a'))");
				}
				st_command Command{};
				Command.op = static_cast<uint32_t>(Op);
				if (Op == ST_CMD_CREATE)
				{
					Command.vals = PyVals(Load, Field.Co, *Given[0]).Raw();
				}
				else if (Op == ST_CMD_SET)
				{
					IdsOf(*Given[0], Command);
				}
				else if (Op != ST_CMD_CLEAR)
				{
					if (Given[0]->Kind != FPy::Int)
					{
						Load.Fail(Where + ": a command names its record with ref('id')");
					}
					Command.id = Given[0]->Number;
					if (Op == ST_CMD_UPDATE)
					{
						Command.vals = PyVals(Load, Field.Co, *Given[1]).Raw();
					}
				}
				Commands[Count++] = Command;
			}
			return CommandsValue(Commands, Count);
		}

		FValue PyValue(FLoad& Load, const FModelClass* Model, const FField& Field, const FPy& Py)
		{
			if (IsMany(Field.Type))
			{
				return PyCommands(Load, Model, Field, Py);
			}
			const bool bNumber = Field.Type == ST_F_FLOAT || Field.Type == ST_F_MONETARY;
			switch (Py.Kind)
			{
				case FPy::None:
					return FValue();
				case FPy::Bool:
					if (Field.Type == ST_F_BOOL)
					{
						return FValue(Py.Number != 0);
					}
					if (!Py.Number)
					{
						return FValue(); // False: nothing, as Odoo writes it
					}
					break;
				case FPy::Int:
					if (Field.Type == ST_F_MANY2ONE)
					{
						return FValue::Ref(Py.Number);
					}
					if (Field.Type == ST_F_BOOL)
					{
						return FValue(Py.Number != 0);
					}
					return bNumber ? FValue(static_cast<double>(Py.Number)) : Field.Type == ST_F_INT ? FValue(Py.Number)
					                                                                                 : TextValue(Load, Model, Field, std::to_string(Py.Number));
				case FPy::Float:
					if (bNumber)
					{
						return FValue(Py.Real);
					}
					if (Field.Type == ST_F_INT)
					{
						return FValue(static_cast<int64_t>(std::llround(Py.Real)));
					}
					break;
				case FPy::Str:
					return TextValue(Load, Model, Field, Py.Text);
				case FPy::List:
				case FPy::Dict:
				case FPy::Call:
					break;
			}
			Load.Fail("that value does not fit field '" + NameToText(Field.Name) + "' of " + Model->NameS);
		}

		FVals PyVals(FLoad& Load, const FModelClass* Model, const FPy& Dict)
		{
			if (Dict.Kind != FPy::Dict || !Model)
			{
				Load.Fail("the values of a record are written {'field': value, ...}");
			}
			FVals Values = Load.Sdk.Vals();
			for (size_t Index = 0; Index + 1 < Dict.Items.size(); Index += 2)
			{
				if (Dict.Items[Index].Kind != FPy::Str)
				{
					Load.Fail("the values of a record are written {'field': value, ...}");
				}
				const FField& Field = FieldOf(Load, Model, Dict.Items[Index].Text);
				Values.Set(Dict.Items[Index].Text, PyValue(Load, Model, Field, Dict.Items[Index + 1]));
			}
			return Values;
		}

		// ---- one record -------------------------------------------------------------------

		// Makes the record an external id names, or updates it when it is there already.
		void Apply(FLoad& Load, const FModelClass* Model, const std::string& Id, const FVals& Values)
		{
			if (Id.empty())
			{
				Load.Fail("a record of " + Model->NameS + " has no id. Every record needs one, so that loading the file again updates it instead of making another");
			}
			const FRecordset Records = Load.Sdk[Model->NameS];
			const std::string Full = FullId(Load.App, Id);
			const size_t Dot = Full.find('.');
			Load.Seen.insert(Full);
			const FRecordset Row = DataRow(Load, Full);
			st_id RecordId = 0;
			if (!Row.IsEmpty())
			{
				if (Row.Get("model").AsStr() != Model->NameS)
				{
					Load.Fail("the external id '" + Full + "' belongs to a record of " + std::string(Row.Get("model").AsStr()) + ", not of " + Model->NameS);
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
					Base::Write(Row, Load.Sdk.Vals({{"res_id", static_cast<int64_t>(RecordId)}}));
				}
			}
			else
			{
				RecordId = Base::Create(Records, Values).Id();
				Base::Create(Load.Sdk["ir.model.data"], Load.Sdk.Vals({{"module", Full.substr(0, Dot)}, {"name", Full.substr(Dot + 1)}, {"model", Model->NameS}, {"res_id", static_cast<int64_t>(RecordId)}}));
				if (Model->NameS == "res.groups")
				{
					Load.NewRoles.push_back(RecordId);
				}
			}
			Load.Known[Full] = {Model->NameS, RecordId};
		}

		const FModelClass* ModelOf(const FLoad& Load, const std::string& Name, const std::string& Where)
		{
			const FModelClass* Model = Load.Env->Reg->Get(FindPermanentName(Name));
			if (!Model || Model->bAbstract)
			{
				Load.Fail(Where + ": there is no model '" + Name + "' (is the app that has it in \"depends\"?)");
			}
			if (Name == "ir.rule")
			{
				Load.Fail(Where + ": record rules are declared in C++ next to the model's fields (Rule, switched on with RuleOn), not in data files");
			}
			return Model;
		}

		// ---- XML --------------------------------------------------------------------------

		void LoadRecord(FLoad& Load, const pugi::xml_node& Node)
		{
			const std::string Id = Node.attribute("id").value();
			const FModelClass* Model = ModelOf(Load, Node.attribute("model").value(), "<record id=\"" + Id + "\">");
			FVals Values = Load.Sdk.Vals();
			for (const pugi::xml_node& FieldNode : Node.children("field"))
			{
				const std::string Name = FieldNode.attribute("name").value();
				const FField& Field = FieldOf(Load, Model, Name);
				FValue Value;
				if (const pugi::xml_attribute Ref = FieldNode.attribute("ref"))
				{
					if (IsMany(Field.Type))
					{
						Load.Fail("field '" + Name + "' of " + Model->NameS + " lists records: give it with eval=\"[ref('...')]\"");
					}
					const st_id Target = RefId(Load, Ref.value());
					Value = Field.Type == ST_F_MANY2ONE ? FValue::Ref(Target) : FValue(static_cast<int64_t>(Target));
				}
				else if (const pugi::xml_attribute Eval = FieldNode.attribute("eval"))
				{
					Value = PyValue(Load, Model, Field, FPyReader(Load, Eval.value()).Whole());
				}
				else if (FieldNode.attribute("search") || FieldNode.attribute("file"))
				{
					Load.Fail("field '" + Name + "': search= and file= are not supported; give the other record an id and use ref=");
				}
				else if (Field.Type == ST_F_HTML || std::string_view(FieldNode.attribute("type").value()) == "html" || std::string_view(FieldNode.attribute("type").value()) == "xml")
				{ // the markup inside, as it is written
					std::ostringstream Markup;
					for (const pugi::xml_node& Child : FieldNode.children())
					{
						Child.print(Markup, "", pugi::format_raw);
					}
					Value = FValue(Load.Sdk.Hold(std::string_view(FieldNode.attribute("type").value()) == "xml" ? WithIds(Load, Markup.str()) : Markup.str()));
				}
				else
				{
					Value = TextValue(Load, Model, Field, FieldNode.text().get());
				}
				Values.Set(Name, Value);
			}
			Apply(Load, Model, Id, Values);
		}

		// <menuitem id="menu_orders" name="Orders" parent="menu_sale_root" action="action_orders" sequence="10"/>
		// A menu entry written inside another is its child.
		void LoadMenu(FLoad& Load, const pugi::xml_node& Node, const std::string& Outer)
		{
			const std::string Id = Node.attribute("id").value();
			const FModelClass* Model = ModelOf(Load, "ir.ui.menu", "<menuitem id=\"" + Id + "\">");
			FVals Values = Load.Sdk.Vals();
			std::string Name = Node.attribute("name").value();
			if (const pugi::xml_attribute Action = Node.attribute("action"))
			{
				const st_id ActionId = RefId(Load, Action.value());
				const std::string ActionModel = Load.Known[FullId(Load.App, Action.value())].first;
				Values.Set("action", ActionModel + "," + std::to_string(ActionId));
				if (Name.empty())
				{ // an entry without a name takes its action's
					Name = std::string(Load.Sdk[ActionModel].Browse({ActionId}).Get("name").AsStr());
				}
			}
			if (!Name.empty())
			{
				Values.Set("name", Name);
			}
			const std::string Parent = Node.attribute("parent") ? std::string(Node.attribute("parent").value()) : Outer;
			if (!Parent.empty())
			{
				Values.Set("parent_id", FValue::Ref(RefId(Load, Parent)));
			}
			if (const pugi::xml_attribute Sequence = Node.attribute("sequence"))
			{
				Values.Set("sequence", TextValue(Load, Model, FieldOf(Load, Model, "sequence"), Sequence.value()));
			}
			if (const pugi::xml_attribute Icon = Node.attribute("web_icon"))
			{
				Values.Set("web_icon", FValue(Load.Sdk.Hold(Icon.value())));
			}
			if (const pugi::xml_attribute Active = Node.attribute("active"))
			{
				Values.Set("active", TextValue(Load, Model, FieldOf(Load, Model, "active"), Active.value()));
			}
			// groups="base.group_system,sale.group_sale_manager": the roles the entry is for. Written
			// each time, so an entry whose file no longer names any is for everyone again.
			std::vector<st_id> Roles;
			for (const std::string& Role : Split(Node.attribute("groups").value(), ','))
			{
				Roles.push_back(RefId(Load, Role));
			}
			Values.Set("group_ids", FValue::Ids(Roles));
			Apply(Load, Model, Id, Values);
			for (const pugi::xml_node& Child : Node.children("menuitem"))
			{
				LoadMenu(Load, Child, Id);
			}
		}

		void LoadNodes(FLoad& Load, const pugi::xml_node& Parent)
		{
			for (const pugi::xml_node& Node : Parent.children())
			{
				if (Node.type() != pugi::node_element)
				{
					continue;
				}
				const std::string_view Tag = Node.name();
				if (Tag == "data")
				{ // noupdate="1" is read past: records load again on every upgrade
					LoadNodes(Load, Node);
				}
				else if (Tag == "record")
				{
					LoadRecord(Load, Node);
				}
				else if (Tag == "menuitem")
				{
					LoadMenu(Load, Node, std::string());
				}
				else if (Tag == "function")
				{
					const std::string Method = Node.attribute("name").value();
					ModelOf(Load, Node.attribute("model").value(), "<function name=\"" + Method + "\">");
					Load.Sdk[Node.attribute("model").value()].CallDynamic(Method);
				}
				else if (Tag == "delete")
				{
					const std::string Full = FullId(Load.App, Node.attribute("id").value());
					const FRecordset Row = DataRow(Load, Full);
					if (!Row.IsEmpty())
					{
						const std::string ModelName(Row.Get("model").AsStr());
						if (Load.Env->Reg->Get(MakePermanentName(ModelName)))
						{
							const FRecordset Record = Load.Sdk[ModelName].Browse({static_cast<st_id>(Row.Get("res_id").AsInt())}).Exists();
							if (!Record.IsEmpty())
							{
								Base::Unlink(Record);
							}
						}
						Base::Unlink(Row);
						Load.Known.erase(Full);
					}
				}
				else
				{
					Load.Fail("<" + std::string(Tag) + "> is not something a data file can hold (record, menuitem, function, delete, data)");
				}
			}
		}

		void LoadXml(FLoad& Load, std::string_view Bytes)
		{
			pugi::xml_document Document;
			const pugi::xml_parse_result Parsed = Document.load_buffer(Bytes.data(), Bytes.size());
			if (!Parsed)
			{
				const size_t Line = 1 + static_cast<size_t>(std::count(Bytes.begin(), Bytes.begin() + std::min<ptrdiff_t>(Parsed.offset, static_cast<ptrdiff_t>(Bytes.size())), '\n'));
				Load.Fail(std::string("it is not well-formed XML: ") + Parsed.description() + " (line " + std::to_string(Line) + ")");
			}
			const pugi::xml_node Root = Document.document_element();
			const std::string_view Tag = Root.name();
			if (Tag != "odoo" && Tag != "openerp" && Tag != "strata")
			{
				Load.Fail("a data file starts with <odoo>, not <" + std::string(Tag) + ">");
			}
			const FXmlShape Shape = XmlShape(Document);
			if (!Shape.Repeated.empty())
			{
				Load.Fail("it is not well-formed XML: " + Shape.Repeated);
			}
			if (Shape.Depth > DeepestXml)
			{ // <data> and <menuitem> are read by calling the reader again per level
				Load.Fail("its elements are nested more than " + std::to_string(DeepestXml) + " deep");
			}
			LoadNodes(Load, Root);
		}

		// ---- CSV --------------------------------------------------------------------------

		// A CSV file is named after its model ("data/res.partner.tag.csv"). Its first
		// line names the fields; the column "id" gives each record its external id, and
		// a column "field/id" (or "field:id") names other records by theirs. An empty
		// cell leaves the field alone.
		void LoadCsv(FLoad& Load, std::string_view Bytes)
		{
			std::string ModelName = Load.File.substr(Load.File.find_last_of("/\\") + 1);
			ModelName.resize(ModelName.size() - 4);
			const FModelClass* Model = ModelOf(Load, ModelName, "a CSV file is named after its model");
			const std::vector<std::vector<std::string>> Rows = ParseCsv(Bytes);
			const std::string FileName = Load.File;
			for (size_t RowIndex = 1; RowIndex < Rows.size(); ++RowIndex)
			{
				Load.File = FileName + " line " + std::to_string(RowIndex + 1); // good enough to find it: a cell with a line break in it counts as one
				FVals Values = Load.Sdk.Vals();
				std::string Id;
				for (size_t Column = 0; Column < Rows[0].size() && Column < Rows[RowIndex].size(); ++Column)
				{
					std::string Name(Trimmed(Rows[0][Column]));
					const std::string& Cell = Rows[RowIndex][Column];
					if (Name == "id")
					{
						Id = std::string(Trimmed(Cell));
						continue;
					}
					const bool bById = Name.size() > 3 && (Name.compare(Name.size() - 3, 3, "/id") == 0 || Name.compare(Name.size() - 3, 3, ":id") == 0);
					if (bById)
					{
						Name.resize(Name.size() - 3);
					}
					const FField& Field = FieldOf(Load, Model, Name);
					if (Trimmed(Cell).empty())
					{
						continue;
					}
					if (!bById)
					{
						Values.Set(Name, TextValue(Load, Model, Field, Cell));
					}
					else if (IsMany(Field.Type))
					{
						std::vector<st_id> Ids;
						for (size_t At = 0; At <= Cell.size();)
						{
							const size_t End = std::min(Cell.find(',', At), Cell.size());
							const std::string_view One = Trimmed(std::string_view(Cell).substr(At, End - At));
							if (!One.empty())
							{
								Ids.push_back(RefId(Load, One));
							}
							At = End + 1;
						}
						st_command* Command = Kept<st_command>(Load, 1);
						*Command = st_command{};
						Command->op = ST_CMD_SET;
						st_id* Held = Kept<st_id>(Load, Ids.size());
						std::copy(Ids.begin(), Ids.end(), Held);
						Command->ids = Held;
						Command->n = static_cast<uint32_t>(Ids.size());
						Values.Set(Name, CommandsValue(Command, 1));
					}
					else
					{
						const st_id Target = RefId(Load, Trimmed(Cell));
						Values.Set(Name, Field.Type == ST_F_MANY2ONE ? FValue::Ref(Target) : FValue(static_cast<int64_t>(Target)));
					}
				}
				Apply(Load, Model, Id, Values);
			}
			Load.File = FileName;
		}

		bool IsCsv(const FAppDef::FFile& File)
		{
			return File.Name.size() > 4 && File.Name.compare(File.Name.size() - 4, 4, ".csv") == 0;
		}

		// One file: CSV when its name ends in .csv, XML otherwise.
		void LoadFile(FLoad& Load, const FAppDef::FFile& File)
		{
			Load.File = File.Name;
			try
			{
				if (IsCsv(File))
				{
					LoadCsv(Load, File.Bytes);
				}
				else
				{
					LoadXml(Load, File.Bytes);
				}
			}
			catch (const FError& Problem)
			{ // what a model refused (a required field, a rule, a view that does not fit) is said with the file it came from
				const std::string Why = Problem.what();
				if (Why.rfind("app '", 0) == 0)
				{
					throw;
				}
				Load.Fail(Why);
			}
			Load.File.clear();
		}

		void LoadAppData(FLoad& Load, const FAppDef& App)
		{
			for (const FAppDef::FFile& File : App.Data)
			{
				LoadFile(Load, File);
			}
		}

		std::string JsonText(const std::string& Text)
		{
			std::string Out = "\"";
			for (const char Ch : Text)
			{
				if (Ch == '"' || Ch == '\\')
				{
					Out += '\\';
					Out += Ch;
				}
				else if (static_cast<unsigned char>(Ch) < 0x20)
				{
					char Code[8];
					std::snprintf(Code, sizeof(Code), "\\u%04x", static_cast<unsigned>(Ch));
					Out += Code;
				}
				else
				{
					Out += Ch;
				}
			}
			return Out + "\"";
		}

		std::string PyJson(const FPy& Py)
		{
			std::string Out;
			char Number[40];
			switch (Py.Kind)
			{
				case FPy::None:
					return "null";
				case FPy::Bool:
					return Py.Number ? "true" : "false";
				case FPy::Int:
					return std::to_string(Py.Number);
				case FPy::Float:
					std::snprintf(Number, sizeof(Number), "%.17g", Py.Real);
					return Number;
				case FPy::Str:
					return JsonText(Py.Text);
				case FPy::List:
					for (const FPy& Item : Py.Items)
					{
						Out += (Out.empty() ? "" : ",") + PyJson(Item);
					}
					return "[" + Out + "]";
				case FPy::Dict:
					for (size_t Index = 0; Index + 1 < Py.Items.size(); Index += 2)
					{
						if (Py.Items[Index].Kind != FPy::Str)
						{
							throw FError("a key is not a text");
						}
						Out += (Out.empty() ? "" : ",") + JsonText(Py.Items[Index].Text) + ":" + PyJson(Py.Items[Index + 1]);
					}
					return "{" + Out + "}";
				case FPy::Call:
					break;
			}
			throw FError("not a plain value");
		}

		// The records an app's files gave before and give no more go away, newest
		// first, with their ids. One that something still needs stays. When the app
		// itself is leaving (`bLeaving`), records of models that left with it stay too:
		// the tables are kept, and installing the app again finds them.
		void DropUnseen(FLoad& Load, bool bLeaving)
		{
			const FRecordset Rows = Base::Search(Load.Sdk["ir.model.data"], FDomain{{"module", ST_EQ, Load.App}}.OrderBy("id", true));
			for (uint32_t Index = 0; Index < Rows.Num(); ++Index)
			{
				const FRecordset Row = Rows[Index];
				if (Load.Seen.count(Load.App + "." + std::string(Row.Get("name").AsStr())) || Row.Get("noupdate").AsBool())
				{
					continue; // still in the files, or made by code and not by a file
				}
				const std::string ModelName(Row.Get("model").AsStr());
				const FModelClass* Model = Load.Env->Reg->Get(MakePermanentName(ModelName));
				if (!Model || Model->bAbstract)
				{
					if (bLeaving)
					{
						continue;
					}
				}
				else
				{
					const FRecordset Record = Load.Sdk[ModelName].Browse({static_cast<st_id>(Row.Get("res_id").AsInt())}).Exists();
					bool bKept = false;
					if (!Record.IsEmpty())
					{
						try
						{
							Load.Sdk.Atomic([&]
							{ Base::Unlink(Record); });
						}
						catch (const std::exception&)
						{
							bKept = true;
						}
					}
					if (bKept)
					{
						continue;
					}
				}
				Base::Unlink(Row);
			}
		}

		// Odoo's _reflect_models: the ir.model row of every model this app declares or
		// adds to, in line with its class, and the external id <app>.model_<name> that
		// data files name it by (sale.model_sale_order). The id is given as code gives
		// one, so the files' own clean-up never takes it.
		void ReflectModels(FLoad& Load)
		{
			const FRecordset Rows = Load.Sdk["ir.model"];
			for (const auto& Up : Load.Env->Reg->Models)
			{
				const FModelClass* Model = Up.get();
				const bool bTouched = std::any_of(Model->Defs.begin(), Model->Defs.end(), [&](const FModelDef* Def)
				{ return Def->Name == Model->Name && Def->App && Def->App->Name == Load.App; });
				if (!bTouched)
				{
					continue;
				}
				const FVals Values = Load.Sdk.Vals({{"model", Model->NameS}, {"name", Model->Description.empty() ? Model->NameS : Model->Description}, {"transient", Model->bTransient}});
				FRecordset Row = Base::Search(Rows, FDomain{{"model", ST_EQ, Model->NameS}});
				if (Row.IsEmpty())
				{
					Row = Base::Create(Rows, Values);
				}
				else
				{
					Base::Write(Row, Values);
				}
				std::string Id = Load.App + ".model_" + Model->NameS;
				std::replace(Id.begin() + static_cast<std::ptrdiff_t>(Load.App.size()) + 1, Id.end(), '.', '_');
				FIrModelData::Assign(Load.Sdk, Id, Row);
			}
		}

		// A rule switch an app's code gives (RuleOn): the rule's external id (a key of the app's
		// own rules made "<app>.<key>"), the role's, and the mode (st_rule_mode).
		struct FSwitch
		{
			std::string Rule, Role;
			uint32_t Mode = 0;
			auto operator<=>(const FSwitch&) const = default;
		};
		std::vector<FSwitch> SwitchesOf(const FAppDef& App)
		{
			std::vector<FSwitch> Out;
			for (const FModelDef& Def : App.Models)
			{
				for (const FRuleSwitchDef& Switch : Def.RuleSwitches)
				{
					Out.push_back({Switch.Rule.find('.') == std::string::npos ? App.Name + "." + Switch.Rule : Switch.Rule, Switch.Role, Switch.Mode});
				}
			}
			return Out;
		}
		const char* SwitchField(uint32_t Mode)
		{
			return Mode == ST_RULE_ALLOW ? "rule_groups" : "forbid_rule_ids";
		}

		// The record rules the app's code declares, as ir.rule rows under their external ids
		// "<app>.<key>", given as code gives one and in line with the code on every install and
		// upgrade. Then the switches its code gives: a rule switched on for a role as allow
		// (rule_groups) or forbid (forbid_rule_ids). Run after the app's data files, which make
		// its roles. A rule under the app's name that its code does not declare (one an Odoo
		// database brought) is left as it is: an undeclared rule fails closed, and removing one
		// could widen access.
		void ReflectRules(FLoad& Load, const FAppDef& App)
		{
			const FRecordset Rules = Load.Sdk["ir.rule"];
			for (const FModelDef& Def : App.Models)
			{
				for (const FRecordRuleDef& Rule : Def.RecordRules)
				{
					const std::string Id = Load.App + "." + NameToText(Rule.Key);
					const FRecordset Model = Base::Search(Load.Sdk["ir.model"], FDomain{{"model", ST_EQ, NameToText(Def.Name)}});
					const std::string Domain = DomainText(Rule.Domain);
					const FVals Values = Load.Sdk.Vals({{"name", Rule.Sentence},
					                                    {"model_id", FValue::Ref(Model.Id())},
					                                    {"domain_force", Domain},
					                                    {"global", (Rule.Flags & ST_RULE_GLOBAL) != 0},
					                                    {"perm_read", (Rule.Perms & ST_PERM_READ) != 0},
					                                    {"perm_write", (Rule.Perms & ST_PERM_WRITE) != 0},
					                                    {"perm_create", (Rule.Perms & ST_PERM_CREATE) != 0},
					                                    {"perm_unlink", (Rule.Perms & ST_PERM_UNLINK) != 0}});
					const FRecordset Row = Load.Sdk.Ref(Id, false);
					if (Row.IsEmpty())
					{
						FIrModelData::Assign(Load.Sdk, Id, Base::Create(Rules, Values));
					}
					else
					{
						Base::Write(Row, Values);
					}
				}
			}
			for (const FSwitch& Switch : SwitchesOf(App))
			{
				const std::string Where = "the record rule '" + Switch.Rule + "' is switched on for the role '" + Switch.Role + "'";
				const FRecordset Rule = Load.Sdk.Ref(Switch.Rule, false);
				if (Rule.IsEmpty() || Rule.Model() != "ir.rule")
				{
					Load.Fail(Where + ", but no installed app declares that rule");
				}
				const FRecordset Role = Load.Sdk.Ref(Switch.Role, false);
				if (Role.IsEmpty() || Role.Model() != "res.groups")
				{
					Load.Fail(Where + ", which is not a role of an installed app");
				}
				if (Switch.Mode != ST_RULE_ALLOW && Switch.Mode != ST_RULE_FORBID)
				{
					Load.Fail(Where + " in an unknown way (allow or forbid)");
				}
				Base::Write(Role, Load.Sdk.Vals({{SwitchField(Switch.Mode), FValue::Link(Rule)}}));
			}
		}

		// The app is leaving: every rule under its name goes, with the switches on them, and so do
		// the switches its code gave on rules of apps that stay, unless an app that stays gives the
		// same one. (An administrator's switch is the same link and goes with it.)
		void DropRules(FLoad& Load, const FAppDef& App)
		{
			const FRecordset Ids = Base::Search(Load.Sdk["ir.model.data"], FDomain{{"module", ST_EQ, Load.App}, {"model", ST_EQ, "ir.rule"}});
			for (uint32_t Index = 0; Index < Ids.Num(); ++Index)
			{
				Base::Unlink(Load.Sdk["ir.rule"].Browse({static_cast<st_id>(Ids[Index].Get("res_id").AsInt())}).Exists());
				Base::Unlink(Ids[Index]);
			}
			std::set<FSwitch> Staying;
			for (const FAppDef* Other : Load.Env->Reg->Apps)
			{
				if (Other != &App)
				{
					for (FSwitch& Switch : SwitchesOf(*Other))
					{
						Staying.insert(std::move(Switch));
					}
				}
			}
			for (const FSwitch& Switch : SwitchesOf(App))
			{
				const FRecordset Rule = Load.Sdk.Ref(Switch.Rule, false), Role = Load.Sdk.Ref(Switch.Role, false);
				if (!Staying.count(Switch) && !Rule.IsEmpty() && Rule.Model() == "ir.rule" && !Role.IsEmpty() && Role.Model() == "res.groups" &&
				    (Switch.Mode == ST_RULE_ALLOW || Switch.Mode == ST_RULE_FORBID))
				{
					Base::Write(Role, Load.Sdk.Vals({{SwitchField(Switch.Mode), FValue::Unlink(Rule)}}));
				}
			}
		}

	} // namespace

	std::vector<std::vector<std::string>> ParseCsv(std::string_view Bytes, char Separator, bool bEmptyLines, size_t Most)
	{
		if (Bytes.starts_with("\xEF\xBB\xBF"))
		{
			Bytes.remove_prefix(3);
		}
		std::vector<std::vector<std::string>> Rows;
		std::vector<std::string> Row;
		std::string Cell;
		bool bQuoted = false, bAny = false;
		size_t Count = 0; // values and lines so far
		const auto EndRow = [&]
		{
			Row.push_back(std::exchange(Cell, {}));
			if (bAny)
			{
				Rows.push_back(std::move(Row));
			}
			else if (bEmptyLines)
			{
				Rows.emplace_back();
			}
			Row.clear();
			bAny = false;
		};
		for (size_t At = 0; At < Bytes.size() && Count <= Most; ++At)
		{
			const char Ch = Bytes[At];
			Count += !bQuoted && (Ch == Separator || Ch == '\n') ? 1 : 0; // untested: room made ahead, and where to stop in a file far too long
			if (bQuoted)
			{
				if (Bytes.substr(At).starts_with("\"\""))
				{
					Cell += '"';
					++At;
				}
				else if (Ch == '"')
				{
					bQuoted = false;
				}
				else
				{
					Cell += Ch;
				}
			}
			else if (Ch == '"' && Cell.empty())
			{ // elsewhere it is a character like any other: 5" pipe
				bQuoted = bAny = true;
			}
			else if (Ch == Separator)
			{
				Row.push_back(std::exchange(Cell, {}));
				bAny = true;
			}
			else if (Ch == '\n')
			{
				EndRow();
			}
			else if (Ch != '\r')
			{
				Cell += Ch;
				bAny = true;
			}
		}
		if (bAny)
		{
			EndRow();
		}
		return Rows;
	}

	bool IsUtf8(std::string_view Text)
	{
		static constexpr uint32_t Least[] = {0, 0, 0x80, 0x800, 0x10000}; // the smallest code each length may hold
		for (size_t At = 0; At < Text.size();)
		{
			const unsigned char Lead = static_cast<unsigned char>(Text[At]);
			const size_t Size = Lead < 0x80 ? 1u : (Lead >> 5) == 0x6 ? 2u
			                                   : (Lead >> 4) == 0xE   ? 3u
			                                   : (Lead >> 3) == 0x1E  ? 4u
			                                                          : 0u;
			if (Size == 0 || At + Size > Text.size())
			{
				return false;
			}
			uint32_t Code = Size == 1 ? Lead : Lead & (0x7Fu >> Size);
			for (size_t Index = 1; Index < Size; ++Index)
			{
				const unsigned char Next = static_cast<unsigned char>(Text[At + Index]);
				if ((Next & 0xC0) != 0x80)
				{
					return false;
				}
				Code = (Code << 6) | (Next & 0x3Fu);
			}
			if (Code < Least[Size] || Code > 0x10FFFF || (Code >= 0xD800 && Code <= 0xDFFF))
			{
				return false;
			}
			At += Size;
		}
		return true;
	}

	bool PythonToJson(std::string_view Source, std::string& Json)
	{
		FLoad Nobody{nullptr, Strata::FEnv(nullptr), std::string(), std::string(), {}, {}, {}};
		try
		{
			Json = PyJson(FPyReader(Nobody, Source).Whole());
			return IsUtf8(Json); // JSON is UTF-8: a text in another encoding is not a plain value a client could read
		}
		catch (const FError&)
		{
			return false; // it names things only a client knows (uid, today), or is not Python
		}
	}

	void LoadDataFile(FEnv& Env, const std::string& App, const std::string& File, std::string_view Bytes)
	{
		FLoad Load{&Env, Strata::FEnv(&Env.Abi), App, std::string(), {}, {}, {}};
		LoadFile(Load, {File, Bytes});
	}

	void AddTexts(FRuntime& Runtime, const std::string& Lang, std::string_view Po)
	{
		std::unique_lock Lock(Runtime.TextMu);
		auto& Table = Runtime.Texts[Lang];
		for (FPoEntry& Entry : ParsePo(Po))
		{
			if (!Entry.Context.empty() && !Entry.Text.empty())
			{
				Table[Entry.Context] = {std::move(Entry.Source), std::move(Entry.Text)};
			}
		}
	}

	const std::string* TextFor(std::string_view Lang, std::string_view Namespace, std::string_view Key, std::string_view Source)
	{
		FRuntime& Runtime = Rt();
		std::string Name(Namespace);
		Name += ',';
		Name += Key;
		std::shared_lock Lock(Runtime.TextMu);
		for (std::string Try(Lang); !Try.empty();)
		{
			const auto Table = Runtime.Texts.find(Try);
			if (Table != Runtime.Texts.end())
			{
				const auto Found = Table->second.find(Name);
				if (Found != Table->second.end() && Found->second.first == Source)
				{
					return &Found->second.second; // tables only grow: the text stays where it is
				}
			}
			const size_t Cut = Try.rfind('_');
			Try.resize(Cut == std::string::npos ? 0 : Cut); // fr_BE falls back to fr
		}
		return nullptr;
	}

	// Whether one of the app's definitions is part of a model, its own or that of a model it takes fields from.
	static bool HasPart(const FModelClass& Model, const std::string& App)
	{
		return std::any_of(Model.Mro.begin(), Model.Mro.end(), [&](const FNode& Node)
		{ return Node.Def ? Node.Def->App && Node.Def->App->Name == App : Node.Cls && Node.Cls != &Model && HasPart(*Node.Cls, App); });
	}

	// The stored computed fields of the models an app has a part in, where the records that are there need them worked
	// out: none has a value, or (`Before`, the classes until now) the field is new or had another rule. That
	// happens when they are read or the transaction ends, so after the app's migration steps, which still find the old values.
	static void FillComputed(FEnv& Env, const std::string& App, const FRegistry* Before)
	{
		for (const auto& Model : Env.Reg->Models)
		{
			if (Model->bAbstract || !HasPart(*Model, App))
			{
				continue;
			}
			const FModelClass* Old = Before ? Before->Get(Model->Name) : nullptr;
			for (const uint32_t Slot : Model->ComputedSlots)
			{
				const FField& Field = Model->Fields[Slot];
				if (!Field.Stored())
				{
					continue;
				}
				const int At = Old ? Old->Find(Field.Name) : -1;
				const FField* const Was = At >= 0 ? &Old->Fields[static_cast<size_t>(At)] : nullptr;
				bool bFill = Before && !(Was && Was->Computed() && Was->Stored() && Was->ComputeName == Field.ComputeName && Was->Depends == Field.Depends);
				if (!bFill && !IsMany(Field.Type))
				{
					FStoreTerm Valued;
					Valued.Column = Field.Column;
					Valued.Op = ST_NE;
					bFill = !Env.Store().Count(Model->Table, {Valued}, 1); // access: none, whether any record has a value
				}
				if (bFill)
				{
					// access: none, an upgrade settles a changed stored field for every record
					const std::vector<st_id> Ids = Env.Store().Search(Model->Table, {}, {});
					if (!Ids.empty())
					{
						Env.Todo[{Model->Abi.index, Slot}].insert(Ids.begin(), Ids.end());
					}
				}
			}
		}
	}

	namespace
	{
		// What ir.module.module says of the apps: the row of each, its state and its version.
		struct FAppRows
		{
			FRecordset Modules;
			std::unordered_map<std::string, st_id> Rows;
			std::unordered_map<std::string, std::pair<std::string, std::string>> Stored; // name: (state, version)
		};

		FAppRows AppRows(const Strata::FEnv& Sdk)
		{
			FAppRows Out{Sdk["ir.module.module"], {}, {}};
			const FRecordset All = Base::Search(Out.Modules, FDomain());
			for (uint32_t Index = 0; Index < All.Num(); ++Index)
			{
				const FRecordset Row = All[Index];
				const std::string Name(Row.Get("name").AsStr());
				Out.Rows[Name] = Row.Id();
				Out.Stored[Name] = {std::string(Row.Get("state").AsStr()), std::string(Row.Get("latest_version").AsStr())};
			}
			return Out;
		}

		// The app's own steps from the version the database has, `From`, up to the app's, the oldest first.
		void RunSteps(FEnv& Env, const FAppDef& App, const std::string& From)
		{
			std::vector<FAppDef::FMigration> Steps = App.Migrations;
			std::stable_sort(Steps.begin(), Steps.end(), [](const FAppDef::FMigration& Left, const FAppDef::FMigration& Right)
			{ return CompareVersions(Left.Version, Right.Version) < 0; }); // untested (< as <=): only two steps of one version could show it
			for (const FAppDef::FMigration& Step : Steps)
			{
				if (CompareVersions(Step.Version, From) <= 0 || CompareVersions(Step.Version, App.Version) > 0)
				{
					continue;
				}
				RunOwn(Env, Step.Fn, "app '" + App.Name + "', the step to version " + Step.Version);
			}
		}

		// The administrator gets the roles an upgrade brought (the owner, 2026-12-12), but none that
		// could take something away from them: a role that forbids or removes, one for sharing, or
		// one built on such a role.
		void GiveNewRoles(const FLoad& Load)
		{
			for (const st_id Role : Load.NewRoles)
			{
				if (RoleOnlyAdds(Load.Sdk, Role))
				{
					Base::Write(Load.Sdk.Ref("base.user_admin", false), Load.Sdk.Vals({{"group_ids", FValue::Ids(&Role, 1, ST_IDS_ADD)}}));
				}
			}
		}

		// One app of the database brought in line with its code: the steps of an upgrade, its models,
		// data files, rules and settings, and its row. Nothing, when it is installed in this version
		// and nobody asked for it.
		void SyncApp(FEnv& Env, const Strata::FEnv& Sdk, const FAppDef& App, const FAppRows& Apps, const FSync& What)
		{
			const auto Had = Apps.Stored.find(App.Name);
			const bool bNew = Had == Apps.Stored.end() || Had->second.first != "installed"; // untested (without "Had == Apps.Stored.end()"): the row that is not there would be read
			const bool bOlder = !bNew && CompareVersions(Had->second.second, App.Version) < 0;
			// A database without users (a new one, or one made before there were users) gets the
			// system user with base. Until it exists, what is made names no one as its maker.
			const bool bNoUsers = App.Name == "base" && NeedsBaseUsers(Sdk); // untested (without "App.Name == "base""): by the time another app is set up, base has made the users
			// untested (without "!bNoUsers"): only a database from before there were users is set up already and has none
			if (!bNew && !bOlder && !What.Upgrade.count(App.Name) && !What.Fresh.count(App.Name) && !bNoUsers)
			{
				return;
			}
			if (bNoUsers)
			{
				Env.SetWho(FPrincipal{0, true});
			}
			if (bOlder)
			{
				RunSteps(Env, App, Had->second.second);
			}
			FillComputed(Env, App.Name, What.Before);
			FLoad Load{&Env, Sdk, App.Name, std::string(), {}, {}, {}};
			ReflectModels(Load);
			LoadAppData(Load, App);
			ReflectRules(Load, App);
			SyncSettings(Env, App);
			if (!bNew)
			{
				DropUnseen(Load, false);
				GiveNewRoles(Load);
			}
			else if (App.Name == "base")
			{
				BaseFirstInstall(Sdk);
			}
			if (bNoUsers)
			{
				BaseUsers(Env); // the uid is 1 again from here
			}
			const FVals Values = Sdk.Vals({{"name", App.Name}, {"shortdesc", App.Summary}, {"summary", App.Summary}, {"state", "installed"}, {"latest_version", App.Version}});
			if (Had == Apps.Stored.end())
			{
				Base::Create(Apps.Modules, Values);
			}
			else
			{
				Base::Write(Apps.Modules.Browse({Apps.Rows.at(App.Name)}), Values);
			}
			// Its own row says whether it was ever set up to the end: an app listed as installed whose
			// setting-up was cut short (the server stopped half way) is set up as a new one.
			if (What.Fresh.count(App.Name) || bNew)
			{
				RunHooks(Env, App, ST_HOOK_INSTALL);
			}
		}

		// Apps that are mounted but not installed are listed too, so a client can offer them.
		void ListOthers(const FDatabase& Database, const Strata::FEnv& Sdk, const FAppRows& Apps, const std::set<std::string>& Installed)
		{
			for (const FAppDef& App : Rt().Apps)
			{
				if (!Rt().IsMounted(App) || Installed.count(App.Name) || Database.Off.count(App.Name)) // switched off: still installed
				{
					continue;
				}
				const auto Had = Apps.Stored.find(App.Name);
				if (Had == Apps.Stored.end())
				{
					Base::Create(Apps.Modules, Sdk.Vals({{"name", App.Name}, {"shortdesc", App.Summary}, {"summary", App.Summary}, {"state", "uninstalled"}}));
				}
				else if (Had->second.first == "installed")
				{
					Base::Write(Apps.Modules.Browse({Apps.Rows.at(App.Name)}), Sdk.Vals({{"state", "uninstalled"}}));
				}
			}
		}
	} // namespace

	void SyncApps(FDatabase& Database, const std::vector<FAppDef*>& Order, const FSync& What)
	{
		FEnv Env(&Database);
		const Strata::FEnv Sdk(&Env.Abi);
		try
		{
			const FAppRows Apps = AppRows(Sdk);
			std::set<std::string> Installed;
			for (const FAppDef* App : Order)
			{
				Installed.insert(App->Name);
				SyncApp(Env, Sdk, *App, Apps, What);
			}
			for (size_t At = 0; What.bReady && At < Order.size(); ++At)
			{
				RunHooks(Env, *Order[At], ST_HOOK_READY);
			}
			ListOthers(Database, Sdk, Apps, Installed);
			Env.Commit();
		}
		catch (...)
		{
			try
			{
				Env.Rollback();
			}
			catch (...)
			{
			}
			throw;
		}
	}

	const char* FromText(uint32_t Type, const std::string& Text, FVal& Out)
	{
		Out = FVal{};
		char* End = nullptr;
		const auto Read = [&](const char* Kind)
		{ return Text.empty() || *End ? Kind : nullptr; };
		switch (Type)
		{
			case ST_F_BOOL:
				Out.Type = ST_BOOL;
				Out.IntValue = Text == "1" || Text == "true" || Text == "True";
				return Out.IntValue || Text.empty() || Text == "0" || Text == "false" || Text == "False" ? nullptr : "true or false";
			case ST_F_INT:
			case ST_F_MANY2ONE:
				Out.Type = Type == ST_F_INT ? ST_INT : ST_REF;
				Out.IntValue = std::strtoll(Text.c_str(), &End, 10);
				return Read("a whole number");
			case ST_F_FLOAT:
			case ST_F_MONETARY:
				Out.Type = ST_FLOAT;
				Out.FloatValue = std::strtod(Text.c_str(), &End);
				return Read("a number");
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

	std::vector<std::string> DataIds(const FAppDef& App)
	{
		std::vector<std::string> Out;
		// <record>, <menuitem> (inside another, too) and <delete>, inside <odoo> or <data>.
		const std::function<void(const pugi::xml_node&)> Walk = [&](const pugi::xml_node& Parent)
		{
			for (const pugi::xml_node& Node : Parent.children())
			{
				const std::string_view Tag = Node.name(), Id = Node.attribute("id").value();
				if ((Tag == "record" || Tag == "menuitem" || Tag == "delete") && !Id.empty())
				{
					Out.push_back(FullId(App.Name, Id));
				}
				if (Tag == "data" || Tag == "menuitem")
				{
					Walk(Node);
				}
			}
		};
		for (const FAppDef::FFile& File : App.Data)
		{
			if (IsCsv(File))
			{
				const std::vector<std::vector<std::string>> Rows = ParseCsv(File.Bytes);
				for (size_t Column = 0; !Rows.empty() && Column < Rows[0].size(); ++Column)
				{
					for (size_t Row = 1; Trimmed(Rows[0][Column]) == "id" && Row < Rows.size(); ++Row)
					{
						if (Column < Rows[Row].size() && !Trimmed(Rows[Row][Column]).empty())
						{
							Out.push_back(FullId(App.Name, Trimmed(Rows[Row][Column])));
						}
					}
				}
				continue;
			}
			pugi::xml_document Document;
			if (Document.load_buffer(File.Bytes.data(), File.Bytes.size()))
			{
				Walk(Document.document_element());
			}
		}
		return Out;
	}

	void DropAppRecords(FEnv& Env, const FAppDef& App)
	{
		const Strata::FEnv Sdk(&Env.Abi);
		FLoad Load{&Env, Sdk, App.Name, std::string(), {}, {}, {}};
		DropRules(Load, App);
		DropSettings(Env, App.Name);
		DropUnseen(Load, true);
		const FRecordset Row = Base::Search(Sdk["ir.module.module"], FDomain{{"name", ST_EQ, App.Name}});
		if (!Row.IsEmpty())
		{
			Base::Write(Row, Sdk.Vals({{"state", "uninstalled"}}));
		}
	}

	void DropLeftovers(FDatabase& Database)
	{
		FEnv Env(&Database);
		const Strata::FEnv Sdk(&Env.Abi);
		const FRecordset Rows = Base::Search(Sdk["ir.module.module"], FDomain{{"state", ST_EQ, "installed"}});
		for (uint32_t Index = 0; Index < Rows.Num(); ++Index)
		{
			const std::string Name(Rows[Index].Get("name").AsStr());
			if (Database.Installed.count(Name) || Database.Off.count(Name))
			{
				continue;
			}
			// Its library may be gone as well: what goes under its name needs the name alone.
			const auto Mounted = Rt().ByName.find(Name);
			FAppDef Gone;
			Gone.Name = Name; // untested: used only when the library has gone too, and a test's apps are always there
			DropAppRecords(Env, Mounted == Rt().ByName.end() ? Gone : *Mounted->second);
		}
		Env.Commit();
	}

} // namespace Strata::Core
