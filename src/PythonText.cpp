// Reads the small part of Python that data files and views use (PythonText.h), and writes plain values of it as JSON.
#include "PythonText.h"

#include "Core.h"

#include <cctype>
#include <cerrno>
#include <charconv>
#include <cmath>
#include <cstdlib>

namespace Strata::Core
{
	namespace
	{
		class FPyReader
		{
			const std::function<int64_t(std::string_view)>& RecordId;
			std::string_view SourceText;
			size_t At = 0;

			[[noreturn]] void RefuseText(const std::string& Why) const
			{
				throw FError("eval=\"" + std::string(SourceText) + "\": " + Why +
				             ". An eval can hold True, False, None, numbers, quoted texts, ref('id'), lists, and Command.create, update, delete, unlink, link, clear or set");
			}
			void Skip()
			{
				while (At < SourceText.size() && std::isspace(static_cast<unsigned char>(SourceText[At])))
				{
					++At;
				}
			}
			bool SkipCharacterIf(char Character)
			{
				Skip();
				if (At < SourceText.size() && SourceText[At] == Character)
				{
					++At;
					return true;
				}
				return false;
			}
			std::vector<FPythonValue> Sequence(char Close)
			{
				std::vector<FPythonValue> Items;
				while (!SkipCharacterIf(Close))
				{
					Items.push_back(Value());
					if (!SkipCharacterIf(','))
					{
						if (!SkipCharacterIf(Close))
						{
							RefuseText(std::string("',' or '") + Close + "' is missing");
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
			// Goes past the digits at `End`, with a '_' between two of them as Python allows; says how many there were.
			size_t SkipDigits(size_t& End) const
			{
				const auto IsDigit = [this](size_t Place)
				{ return Place < SourceText.size() && std::isdigit(static_cast<unsigned char>(SourceText[Place])); };
				size_t Count = 0;
				while (IsDigit(End) || (Count && End < SourceText.size() && SourceText[End] == '_' && IsDigit(End + 1)))
				{
					Count += IsDigit(End) ? 1 : 0;
					++End;
				}
				return Count;
			}
			// A number as Python writes one: 12, -1.5, 1e5, 1_000. 007 is none.
			FPythonValue Number()
			{
				const auto Is = [this](size_t Place, std::string_view Any)
				{ return Place < SourceText.size() && Any.find(SourceText[Place]) != std::string_view::npos; };
				size_t End = At + (Is(At, "+-") ? 1 : 0);
				const size_t Whole = End, WholeDigits = SkipDigits(End);
				const bool bPoint = Is(End, ".");
				End += bPoint ? 1 : 0;
				bool bNumber = (bPoint ? SkipDigits(End) : 0) + WholeDigits > 0;
				const bool bPower = bNumber && Is(End, "eE");
				if (bPower)
				{
					End += Is(End + 1, "+-") ? 2 : 1;
					bNumber = SkipDigits(End) > 0;
				}
				std::string Written(SourceText.substr(At, End - At));
				std::erase(Written, '_');
				FPythonValue Out;
				Out.Kind = bPoint || bPower ? FPythonValue::Float : FPythonValue::Int;
				Out.Real = std::strtod(Written.c_str(), nullptr);
				const bool bTooBig = !std::isfinite(Out.Real);
				errno = 0;
				Out.Number = Out.Kind == FPythonValue::Int ? std::strtoll(Written.c_str(), nullptr, 10) : 0;
				bNumber = bNumber && !(Out.Number && SourceText[Whole] == '0');
				if (!bNumber || (End < SourceText.size() && (std::isalnum(static_cast<unsigned char>(SourceText[End])) || Is(End, "._"))))
				{
					RefuseText("'" + std::string(SourceText.substr(At, End + 1 - At)) + "' is not a number");
				}
				if (bTooBig || errno == ERANGE)
				{ // a number held as "inf" or cut to the largest there is would not be the one written
					RefuseText("the number " + Written + " is too big");
				}
				At = End;
				return Out;
			}
			// {key: value, ...}, from its opening brace on.
			FPythonValue Dictionary()
			{
				FPythonValue Out;
				++At;
				Out.Kind = FPythonValue::Dict;
				while (!SkipCharacterIf('}'))
				{
					Out.Items.push_back(Value());
					if (!SkipCharacterIf(':'))
					{
						RefuseText("':' is missing after a key");
					}
					Out.Items.push_back(Value());
					if (!SkipCharacterIf(','))
					{
						if (!SkipCharacterIf('}'))
						{
							RefuseText("',' or '}' is missing");
						}
						break;
					}
				}
				return Out;
			}
			// A text in quotes, from the first quote to the one that closes it.
			FPythonValue QuotedText(char Quote)
			{
				FPythonValue Out;
				Out.Kind = FPythonValue::Str;
				for (++At; At < SourceText.size() && SourceText[At] != Quote; ++At)
				{
					if (SourceText[At] == '\\' && At + 1 < SourceText.size())
					{
						const char Next = SourceText[++At];
						Out.Text += Next == 'n' ? '\n' : Next == 't' ? '\t'
						                                             : Next;
					}
					else
					{
						Out.Text += SourceText[At];
					}
				}
				if (At >= SourceText.size())
				{
					RefuseText("a text is not closed");
				}
				++At;
				return Out;
			}
			// A name: True, False, None, or a call with what it is given.
			FPythonValue Word()
			{
				FPythonValue Out;
				size_t End = At;
				while (End < SourceText.size() && (std::isalnum(static_cast<unsigned char>(SourceText[End])) || SourceText[End] == '_' || SourceText[End] == '.'))
				{
					++End;
				}
				const std::string Name(SourceText.substr(At, End - At));
				At = End;
				if (Name == "True" || Name == "False")
				{
					Out.Kind = FPythonValue::Bool;
					Out.Number = Name == "True";
					return Out;
				}
				if (Name == "None")
				{
					return Out;
				}
				if (!SkipCharacterIf('('))
				{
					RefuseText("'" + Name + "' is not known");
				}
				Out.Kind = FPythonValue::Call;
				Out.Text = Name;
				Out.Items = Sequence(')');
				if (Name == "ref")
				{
					if (!RecordId)
					{
						RefuseText("ref() is for data files");
					}
					if (Out.Items.size() != 1 || Out.Items[0].Kind != FPythonValue::Str)
					{
						RefuseText("ref takes one external id in quotes");
					}
					FPythonValue Id;
					Id.Kind = FPythonValue::Int;
					Id.Number = RecordId(Out.Items[0].Text);
					return Id;
				}
				return Out;
			}
			FPythonValue Value()
			{
				const FDeeper Deeper(Depth);
				if (Depth > 64)
				{
					RefuseText("it is nested more than 64 deep");
				}
				Skip();
				if (At >= SourceText.size())
				{
					RefuseText("it ends too soon");
				}
				const char Character = SourceText[At];
				FPythonValue Out;
				if (Character == '[' || Character == '(')
				{
					++At;
					Out.Kind = FPythonValue::List;
					Out.Items = Sequence(Character == '[' ? ']' : ')');
					return Out;
				}
				if (Character == '{')
				{
					return Dictionary();
				}
				if (Character == '\'' || Character == '"')
				{
					return QuotedText(Character);
				}
				if (std::isdigit(static_cast<unsigned char>(Character)) || Character == '-' || Character == '+' || Character == '.')
				{
					return Number();
				}
				if (std::isalpha(static_cast<unsigned char>(Character)) || Character == '_')
				{
					return Word();
				}
				RefuseText(std::string("'") + Character + "' is not expected there");
			}

		public:
			FPyReader(std::string_view Source, const std::function<int64_t(std::string_view)>& InRecordId)
				: RecordId(InRecordId), SourceText(Source)
			{
			}
			FPythonValue ReadWholeText()
			{
				FPythonValue Out = Value();
				Skip();
				if (At != SourceText.size())
				{
					RefuseText("there is more after the value");
				}
				return Out;
			}
		};

		std::string JsonText(const std::string& Text)
		{
			std::string Out = "\"";
			for (const char Character : Text)
			{
				if (Character == '"' || Character == '\\')
				{
					Out += '\\';
					Out += Character;
				}
				else if (static_cast<unsigned char>(Character) < 0x20)
				{
					char Code[8];
					std::snprintf(Code, sizeof(Code), "\\u%04x", static_cast<unsigned>(Character));
					Out += Code;
				}
				else
				{
					Out += Character;
				}
			}
			return Out + "\"";
		}

		std::string PyJson(const FPythonValue& Python)
		{
			std::string Out;
			char Number[40];
			switch (Python.Kind)
			{
				case FPythonValue::None:
					return "null";
				case FPythonValue::Bool:
					return Python.Number ? "true" : "false";
				case FPythonValue::Int:
					return std::to_string(Python.Number);
				case FPythonValue::Float:
					return std::string(Number, std::to_chars(Number, Number + sizeof(Number), Python.Real).ptr);
				case FPythonValue::Str:
					return JsonText(Python.Text);
				case FPythonValue::List:
					for (const FPythonValue& Item : Python.Items)
					{
						Out += (Out.empty() ? "" : ",") + PyJson(Item);
					}
					return "[" + Out + "]";
				case FPythonValue::Dict:
					for (size_t Index = 0; Index + 1 < Python.Items.size(); Index += 2)
					{
						if (Python.Items[Index].Kind != FPythonValue::Str)
						{
							throw FError("a key is not a text");
						}
						Out += (Out.empty() ? "" : ",") + JsonText(Python.Items[Index].Text) + ":" + PyJson(Python.Items[Index + 1]);
					}
					return "{" + Out + "}";
				case FPythonValue::Call:
					break;
			}
			throw FError("not a plain value");
		}
	} // namespace

	FPythonValue ReadPython(std::string_view Source, const std::function<int64_t(std::string_view)>& RecordId)
	{
		return FPyReader(Source, RecordId).ReadWholeText();
	}

	bool PythonToJson(std::string_view Source, std::string& Json)
	{
		try
		{
			Json = PyJson(ReadPython(Source));
			return IsUtf8(Json); // JSON is UTF-8: a text in another encoding is not a plain value a client could read
		}
		catch (const FError&)
		{
			return false; // it names things only a client knows (uid, today), or is not Python
		}
	}

	namespace
	{

		// A text as Python writes it, in quotes.
		std::string Quoted(const std::string& Text)
		{
			std::string Out = "'";
			for (const char Character : Text)
			{
				Out += Character == '\\' || Character == '\'' ? std::string("\\") + Character : (Character == '\n' ? std::string("\\n") : std::string(1, Character));
			}
			return Out + "'";
		}

		// What a condition compares with, as Python writes it.
		std::string ComparedWith(const FConstraintDef::FCondition& Condition)
		{
			const FVal& Given = Condition.Value;
			switch (Given.Type)
			{
				case ST_NULL:
				case ST_IDS:
				{
					if (Given.Type == ST_NULL && Condition.Ids.empty() && Condition.OperatorCode != ST_IN && Condition.OperatorCode != ST_NOT_IN)
					{
						return "False";
					}
					std::string List = "[";
					for (const st_id Id : Condition.Ids)
					{
						List += (List.size() > 1 ? ", " : "") + std::to_string(Id);
					}
					return List + "]";
				}
				case ST_BOOL:
					return Given.IntValue ? "True" : "False";
				case ST_ENVREF:
				{
					static const char* const Names[] = {"user.id", "user.partner_id.id", "company_id", "company_ids"};
					return Given.IntValue >= ST_ENVREF_USER && Given.IntValue <= ST_ENVREF_COMPANIES ? Names[Given.IntValue - 1] : "None";
				}
				case ST_STR:
				case ST_DATE:
				case ST_DATETIME:
					return Quoted(Given.Text());
				default:
					return Given.Text();
			}
		}

	} // namespace

	// A rule's conditions, written as Odoo's domain_force text.
	std::string DomainText(const std::vector<FConstraintDef::FCondition>& Conditions)
	{
		std::string Out = "[";
		for (const FConstraintDef::FCondition& Condition : Conditions)
		{
			Out += Out.size() > 1 ? ", " : "";
			switch (Condition.OperatorCode)
			{
				case ST_AND:
					Out += "'&'";
					continue;
				case ST_OR:
					Out += "'|'";
					continue;
				case ST_NOT:
					Out += "'!'";
					continue;
				case ST_TRUE:
				case ST_WITH_ARCHIVED:
					Out += "(1, '=', 1)";
					continue;
				default:
					break;
			}
			const char* OperatorCode = "?";
			for (const auto& [Name, Known] : OpNames)
			{
				if (static_cast<uint32_t>(Known) == Condition.OperatorCode)
				{
					OperatorCode = Name;
					break;
				}
			}
			Out += "(" + Quoted(NameToText(Condition.Field)) + ", '" + OperatorCode + "', " + ComparedWith(Condition) + ")";
		}
		return Out + "]";
	}

} // namespace Strata::Core
