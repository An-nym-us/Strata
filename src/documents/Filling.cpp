// Fills a layout with a record's values (Print.h: Fill): its words before they are drawn, in the language of the work.
#include "documents/CompanyPaper.h"
#include "documents/Print.h"
#include "access/Access.h"

#include "Strata/BaseModels.h"
#include <base/models/ir_wording.h>
#include "basics/PythonText.h"
#include "records/Environment.h"

#include <pugixml.hpp>

#include <map>

namespace Strata::Documents
{

	namespace
	{
		using Core::ClassOf;

		const Core::FField* FieldOf(const Core::FModelClass* Model, std::string_view Name)
		{
			return Model->FieldNamed(Core::FindPermanentName(Name));
		}

		// Whether whoever prints may see every field a dotted path goes through. One that is not there is let through: the
		// search then says the layout is wrong.
		bool SeesPath(const FRecordset& Record, std::string_view Path)
		{
			const Core::FModelClass* Model = ClassOf(Record);
			for (std::string_view Rest = Path; Model;)
			{
				const size_t DotAt = std::min(Rest.find('.'), Rest.size());
				const Core::FField* const Field = FieldOf(Model, Rest.substr(0, DotAt));
				if (!Field)
				{
					return true;
				}
				if (!Record.Env().IsSudo() && !Core::FieldShown(Core::Owner(Record.Env().Raw()), Model, *Field))
				{
					return false;
				}
				if (DotAt == Rest.size())
				{
					return true;
				}
				Model = Field->LinkedModel;
				Rest.remove_prefix(DotAt + 1);
			}
			return true;
		}

		// A value of a condition, as the search takes it. The texts stay where `Said` has them.
		FValue ValueSaid(const Core::FPythonValue& Said)
		{
			using FPythonValue = Core::FPythonValue;
			return Said.Kind == FPythonValue::Str ? FValue(std::string_view(Said.Text)) : Said.Kind == FPythonValue::Int               ? FValue(Said.Number)
			                                                                          : Said.Kind == FPythonValue::Float               ? FValue(Said.Real)
			                                                                          : Said.Kind == FPythonValue::Bool && Said.Number ? FValue(true)
			                                                                                                                           : FValue();
		}

		// Whether a record meets the conditions an element has, all of them: [('state', '=', 'draft')]. Asked as the reader: a
		// condition on what they may not see is not met, or whether an element is printed would tell its value (S23).
		bool Meets(const FRecordset& Record, const pugi::xml_node& Node)
		{
			const pugi::xml_attribute Written = Node.attribute("domain");
			if (!Written)
			{
				return true;
			}
			const Core::FPythonValue Said = Core::ReadPython(Written.value());
			FDomain Domain{{"id", ST_EQ, static_cast<int64_t>(Record.Id())}};
			for (const Core::FPythonValue& One : Said.Items)
			{
				const std::string Way = One.Items.size() == 3 ? One.Items[1].Text : std::string();
				static const std::map<std::string, st_op> Ways{{"=", ST_EQ}, {"!=", ST_NE}, {">", ST_GT}, {"<", ST_LT}, {">=", ST_GE}, {"<=", ST_LE}};
				const auto Found = Ways.find(Way);
				if (Found == Ways.end())
				{
					throw FError(std::string("a document's domain is a list of conditions like ('state', '=', 'draft'), which '") + Written.value() + "' is not");
				}
				if (!SeesPath(Record, One.Items[0].Text))
				{
					return false;
				}
				Domain = Domain && FDomain{{One.Items[0].Text, Found->second, ValueSaid(One.Items[2])}};
			}
			return Base::SearchCount(Record, Domain.WithArchived()) > 0;
		}

		// Reads the elements of a layout one after the other and writes down what a record says in each.
		// review: every value a layout names is read as the user; only conditions, the company and the currency are read as the system
		class FFilling
		{
		public:
			explicit FFilling(const FRecordset& InRecord)
				: Record(InRecord), Currency(CurrencyOf())
			{
			}

			FDocument Read(const pugi::xml_node& Root)
			{
				const Core::FField* const Address = FieldOf(ClassOf(Record), Root.attribute("address").value());
				if (Address && Address->Type == ST_F_MANY2ONE && Shown(*Address)) // a link the user may not see is not followed
				{
					Out.Addressee = AddresseeOf(Record.Related(Core::NameToText(Address->Name)).Seen(), CompanyOf(Record).Related("country_id").Id());
				}
				for (const pugi::xml_node& Node : Root.children())
				{
					if (Meets(Record, Node)) // text and comments have no conditions, and no tag ReadPart knows
					{
						ReadPart(Node);
					}
				}
				Out.Title = Out.Title.empty() ? Root.attribute("string").value() : Out.Title;
				return std::move(Out);
			}

		private:
			const FRecordset Record;
			const FRecordset Currency;
			FDocument Out;

			FRecordset CurrencyOf() const
			{
				const bool bOwn = FieldOf(ClassOf(Record), "currency_id") != nullptr;
				const FRecordset Own = bOwn ? Record.Sudo().Related("currency_id") : CompanyOf(Record).Related("currency_id");
				return Own.IsEmpty() ? CompanyOf(Record).Related("currency_id") : Own;
			}

			bool Shown(const Core::FField& Field) const
			{
				return Record.Env().IsSudo() || Core::FieldShown(Core::Owner(Record.Env().Raw()), ClassOf(Record), Field);
			}

			// What a <field> shows of a record, in words; nothing where the user may not see it, or where the app that
			// had the field is gone.
			std::string ValueOf(const pugi::xml_node& Node, const FRecordset& Of) const
			{
				const char* const Name = Node.attribute("name").value();
				if (!Base::LeadsToField(Of.Env(), Of.Env().Hold(Of.Model()), Name))
				{
					return {};
				}
				const std::string Words(Base::Worded(Of, Name));
				const std::string_view Widget = Words.empty() ? "" : Node.attribute("widget").value(); // what is empty or hidden stays so
				return Widget == "monetary" ? std::string(Base::WordedMoney(Currency, Of.Get(Name).AsFloat())) : Widget == "date" ? std::string(Base::WordedDay(Of.Env(), Of.Get(Name).AsDatetime()))
				                                                                                                                  : Words;
			}

			static std::string LabelOf(const pugi::xml_node& Node, const Core::FModelClass* Model)
			{
				const pugi::xml_attribute Own = Node.attribute("string");
				const std::string Name = Node.attribute("name").value();
				const Core::FField* const Field = FieldOf(Model, Name);
				return Own ? Own.value() : Field ? Core::DeclaredText(Model, "field." + Name, Field->Label)
				                                 : Name;
			}

			// `Home`: the country whose name is left out, as in letters within it.
			static std::vector<std::string> AddresseeOf(const FRecordset& Contact, int64_t Home)
			{
				if (Contact.IsEmpty())
				{
					return {};
				}
				std::vector<std::string> Out{std::string(Base::DisplayName(Contact))};
				std::string Address(Base::AddressOf(Contact, Home));
				const FRecordset Above = Contact.Related("parent_id").Seen();
				if (!Above.IsEmpty())
				{ // somebody at a company is written to there, unless they have an address of their own
					Out.emplace_back(Base::DisplayName(Above));
					Address = Address.empty() ? std::string(Base::AddressOf(Above, Home)) : Address;
				}
				const std::vector<std::string> Rest = LinesIn(Address);
				Out.insert(Out.end(), Rest.begin(), Rest.end());
				return Out;
			}

			void ReadPart(const pugi::xml_node& Node)
			{
				const std::string_view Tag = Node.name();
				if (Tag == "title")
				{
					Out.Title = Node.attribute("string").value();
					for (const pugi::xml_node& Field : Node.children("field"))
					{
						const std::string Value = ValueOf(Field, Record);
						Out.Title += (Out.Title.empty() || Value.empty() ? "" : " ") + Value;
					}
				}
				else if (Tag == "group")
				{
					ReadGroup(Node);
				}
				else if (Tag == "field" && Node.child("list"))
				{
					ReadTable(Node);
				}
				else if (Tag == "field" || Tag == "p")
				{
					FPart Part;
					Part.Text = Tag == "p" ? std::string(Node.child_value()) : ValueOf(Node, Record);
					Part.Heading = Tag == "p" || Node.attribute("nolabel").as_bool() ? std::string() : LabelOf(Node, ClassOf(Record));
					Keep(std::move(Part), !Part.Text.empty());
				}
			}

			void Keep(FPart&& Part, bool bSaysSomething)
			{
				if (bSaysSomething)
				{
					Out.Parts.push_back(std::move(Part));
				}
			}

			void ReadGroup(const pugi::xml_node& Node)
			{
				FPart Part;
				Part.Kind = std::string_view(Node.attribute("class").value()) == "totals" ? FPart::EKind::Totals : FPart::EKind::Facts;
				for (const pugi::xml_node& Field : Node.children("field"))
				{
					const std::string Value = Meets(Record, Field) ? ValueOf(Field, Record) : std::string();
					if (!Value.empty())
					{
						Part.Facts.push_back({LabelOf(Field, ClassOf(Record)), Value});
					}
				}
				const bool bAny = !Part.Facts.empty();
				Keep(std::move(Part), bAny);
			}

			void ReadTable(const pugi::xml_node& Node)
			{
				FPart Part;
				Part.Kind = FPart::EKind::Table;
				const Core::FField* const Link = FieldOf(ClassOf(Record), Node.attribute("name").value());
				if (!Link || !Core::IsMany(Link->Type) || !Shown(*Link))
				{
					return; // its app is gone, or the user may not see it
				}
				const FRecordset Rows = Record.Related(Core::NameToText(Link->Name)).Seen();
				constexpr uint32_t MostRows = 10000; // some 250 pages: what is read for a table is held until it is drawn (O9)
				if (Rows.Num() > MostRows)
				{
					throw FError("a table of more than " + std::to_string(MostRows) + " lines is not printed, and '" + Core::NameToText(Link->Name) + "' has " + std::to_string(Rows.Num()));
				}
				std::vector<pugi::xml_node> Fields;
				for (const pugi::xml_node& Field : Node.child("list").children("field"))
				{
					if (const Core::FField* const Column = FieldOf(ClassOf(Rows), Field.attribute("name").value()))
					{ // one whose app is gone is left out
						Fields.push_back(Field);
						Part.Columns.push_back({LabelOf(Field, ClassOf(Rows)), Column->Type == ST_F_INT || Column->Type == ST_F_FLOAT || Column->Type == ST_F_MONETARY});
					}
				}
				for (const FRecordset Row : Rows)
				{
					std::vector<std::string>& Cells = Part.Rows.emplace_back();
					for (const pugi::xml_node& Field : Fields)
					{
						Cells.push_back(ValueOf(Field, Row));
					}
				}
				Keep(std::move(Part), !Rows.IsEmpty());
			}
		};

	} // namespace

	FDocument Fill(const FRecordset& Record, const std::string& Layout)
	{
		pugi::xml_document Document;
		// fuzzed: Layout
		Document.load_buffer(Layout.data(), Layout.size());
		return FFilling(Record).Read(Document.document_element());
	}

} // namespace Strata::Documents
