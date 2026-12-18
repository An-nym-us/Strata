// Texts for emails, written once and used again: each belongs to one kind of record, may name fields of it, which are filled
// in from the record it is used on, and may be there in several languages, of which a letter takes the customer's.
#pragma once
#include "MailOut.h"

#include <base/models/ir_wording.h>

#include <functional>
#include <string>

#define LOCTEXT_NAMESPACE "Mail"

namespace Mail
{

	// A text with each field it names, written {{partner_id.name}}, replaced by what `Say` gives for it.
	inline std::string WithFields(std::string_view Text, const std::function<std::string(std::string_view Path)>& Say)
	{
		std::string Out;
		for (size_t Open = Text.find("{{"); Open != std::string_view::npos; Open = Text.find("{{"))
		{
			const size_t Close = Text.find("}}", Open);
			if (Close == std::string_view::npos)
			{
				break;
			}
			Out += Text.substr(0, Open);
			Out += Say(Trimmed(Text.substr(Open + 2, Close - Open - 2)));
			Text.remove_prefix(Close + 2);
		}
		return Out + std::string(Text);
	}

	// The same filled in from a record, with the rights of its environment. Three dots stand where nothing is, or nothing the
	// writer may see: they read the letter before it goes out.
	inline std::string Filled(std::string_view Text, const Strata::FRecordset& Record)
	{
		return WithFields(Text, [&Record](std::string_view Path)
		{
			const bool bThere = Strata::Base::LeadsToField(Record.Env(), Record.Env().Hold(Record.Model()), Path); // not, once the app that had it is gone
			const std::string Value(bThere ? Strata::Base::Worded(Record, Path) : std::string_view());
			return Value.empty() ? std::string("\xE2\x80\xA6") : Value;
		});
	}

	// Refuses a text that names what is not a field of the model.
	inline void CheckFields(const Strata::FEnv& Env, std::string_view Model, std::string_view Text)
	{
		WithFields(Text, [&](std::string_view Path)
		{
			if (!Strata::Base::LeadsToField(Env, Model, Path))
			{
				throw Strata::FError(Strata::FLocText::Format(LOCTEXT("NoField", "The text names a field there is not: {0}. Choose fields from the list."), Path));
			}
			return std::string();
		});
	}

} // namespace Mail

struct FMailTemplate : Strata::TModel<FMailTemplate>
{
	static constexpr auto _name = "mail.template";
	static constexpr auto _description = "Email Text";
	static constexpr auto _order = "name, id";

	Strata::FChar Name = Char("name").Required().Help("What it is called where somebody picks it.");
	Strata::FSelection RecordKind = Selection("model", {}).ModelsWith("mail.thread").String("Used on").Required();
	Strata::FChar Subject = Char("subject").Help("Empty: the name of the record.");
	Strata::FText Body = Text("body").String("Text").Required();
	Strata::FBoolean Active = Boolean("active").Default(true);
	Strata::FOne2many OtherIds = One2many("other_ids", "mail.template.other", "template_id").String("In other languages");
	Strata::FText Example = Text("example").Compute("_compute_example").Depends({"model", "subject", "body"}).Help("As it reads on the latest record there is.");

	STRATA_METHOD("_compute_example", ComputeExample)
	void ComputeExample_Implementation()
	{
		for (FMailTemplate& Template : *this)
		{
			const std::string Model(Template.Get("model").AsStr());
			const bool bSeen = Mail::HasModel(Env(), Model) && Mail::MayReadSome(Env().Sudo(false)[Model]);
			const Strata::FRecordset Latest = bSeen ? Strata::Base::Search(Env().Sudo(false)[Model], Strata::FDomain{}.OrderBy("id desc").Limit(1)) : Env()["mail.template"].Browse(nullptr, 0);
			const std::string Title = Latest.IsEmpty() ? std::string() : Mail::Filled(Template.Get("subject").AsStr(), Latest);
			Template.Set("example", Latest.IsEmpty() ? Strata::FValue() : Env().Hold((Title.empty() ? std::string(Strata::Base::DisplayName(Latest)) : Title) + "\n\n" + Mail::Filled(Template.Get("body").AsStr(), Latest)));
		}
	}
	STRATA_CONSTRAINS("_check_fields", CheckFieldsNamed, "model", "subject", "body")
	void CheckFieldsNamed_Implementation()
	{
		for (const FMailTemplate& Template : *this)
		{
			Mail::CheckFields(Env(), Template.Get("model").AsStr(), Template.Get("subject").AsStr());
			Mail::CheckFields(Env(), Template.Get("model").AsStr(), Template.Get("body").AsStr());
		}
	}

	// The subject and the text in a language ("fr_BE"): its own, else that of the language without its country, else the first.
	std::pair<std::string, std::string> In(std::string_view Lang) const
	{
		std::pair<std::string, std::string> Out{Get("subject").AsStr(), Get("body").AsStr()};
		// "fr" comes before "fr_BE": the last that fits is the nearest.
		for (const Strata::FRecordset Other : Strata::Base::Search(Env()["mail.template.other"], Strata::FDomain{{"template_id", ST_EQ, Strata::FValue::Ref(Id())}}.OrderBy("lang")))
		{
			const std::string Its(Other.Get("lang").AsStr());
			const bool bFits = Lang == Its || (Lang.starts_with(Its) && Lang[Its.size()] == '_');
			if (bFits)
			{
				Out.first = Other.Get("subject").IsNull() ? Get("subject").AsStr() : Other.Get("subject").AsStr();
				Out.second = Other.Get("body").AsStr();
			}
		}
		return Out;
	}
};

struct FMailTemplateOther : Strata::TModel<FMailTemplateOther>
{
	static constexpr auto _name = "mail.template.other";
	static constexpr auto _description = "Email Text in another Language";
	static constexpr auto _order = "lang";
	static constexpr auto _rec_name = "lang";

	Strata::FMany2one TemplateId = Many2one("template_id", "mail.template").Required().OnDelete(Strata::Cascade);
	Strata::FSelection RecordKind = Selection("model", {}).Related("template_id.model").String("Used on");
	Strata::FChar Lang = Char("lang").String("Language").Required();
	Strata::FChar Subject = Char("subject").Help("Empty: as in the first language.");
	Strata::FText Body = Text("body").String("Text").Required();

	Strata::FConstraint OneEach = Unique("template_lang_unique", {"template_id", "lang"}, "This text is there in that language already.");

	STRATA_CONSTRAINS("_check_fields", CheckFieldsNamed, "subject", "body")
	void CheckFieldsNamed_Implementation()
	{
		for (const FMailTemplateOther& Other : *this)
		{
			const std::string Model(Other.Related("template_id").Get("model").AsStr());
			Mail::CheckFields(Env(), Model, Other.Get("subject").AsStr());
			Mail::CheckFields(Env(), Model, Other.Get("body").AsStr());
		}
	}
};

#undef LOCTEXT_NAMESPACE
