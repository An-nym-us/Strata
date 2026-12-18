// Numbers given out one after another, for the names of orders and invoices.
#pragma once

#include <Strata/Model.h>

namespace Strata
{

	namespace Detail
	{
		// One part of a moment as a sequence writes it: "month" gives "07".
		inline std::string SequencePart(std::string_view Name, const FDatetimeValue& Moment)
		{
			const FDateValue Day{Moment.Micros / MicrosPerDay};
			const int64_t Seconds = (Moment.Micros - Day.Days * MicrosPerDay) / 1000000;
			const auto Digits = [](int64_t Number, int Width)
			{
				char Buffer[24];
				std::snprintf(Buffer, sizeof(Buffer), "%0*lld", Width, static_cast<long long>(Number));
				return std::string(Buffer);
			};
			if (Name == "year")
			{
				return std::to_string(Day.Year());
			}
			if (Name == "y")
			{
				return Digits(Day.Year() % 100, 2);
			}
			if (Name == "month")
			{
				return Digits(Day.Month(), 2);
			}
			if (Name == "day")
			{
				return Digits(Day.Day(), 2);
			}
			if (Name == "doy")
			{
				return Digits(Day.Days - FDateValue::Of(Day.Year(), 1, 1).Days + 1, 3);
			}
			if (Name == "h24")
			{
				return Digits(Seconds / 3600, 2);
			}
			if (Name == "min")
			{
				return Digits(Seconds / 60 % 60, 2);
			}
			if (Name == "sec")
			{
				return Digits(Seconds % 60, 2);
			}
			throw FError("a sequence has '%(" + std::string(Name) + ")s' in its prefix or suffix; it can be year, y, month, day, doy, h24, min or sec");
		}

		// A sequence's prefix or suffix, with %(year)s and its like filled in.
		inline std::string SequenceText(std::string_view Pattern)
		{
			if (Pattern.find("%(") == std::string_view::npos)
			{
				return std::string(Pattern);
			}
			const FDatetimeValue Moment = Now();
			std::string Out;
			for (size_t At = 0; At < Pattern.size();)
			{
				const size_t Close = Pattern.compare(At, 2, "%(") == 0 ? Pattern.find(")s", At) : std::string_view::npos;
				if (Close == std::string_view::npos)
				{
					Out += Pattern[At++];
					continue;
				}
				Out += SequencePart(Pattern.substr(At + 2, Close - At - 2), Moment);
				At = Close + 2;
			}
			return Out;
		}
	} // namespace Detail

	// class IrSequence(models.Model):
	//     _name = 'ir.sequence'
	//
	// Numbers given out one after another, for order and invoice names:
	//   Order.Name = FIrSequence::Next(Env(), "sale.order");        // "S00042"
	struct FIrSequence : TModel<FIrSequence>
	{
		static constexpr auto _name = "ir.sequence";
		static constexpr auto _description = "Sequence";
		static constexpr auto _order = "name";

		FChar Name = Char("name").Required();
		FChar Code = Char("code").String("Sequence Code").Index();
		FSelection Implementation = Selection("implementation", {{"standard", "Standard"}, {"no_gap", "No gap"}}).Default("standard").Required().Help("Both give every number once and in order. Strata keeps the sequence's row locked until the transaction ends, so neither leaves gaps.");
		FBoolean Active = Boolean("active").Default(true);
		FChar Prefix = Char("prefix").Help("Text before the number. May hold %(year)s, %(y)s, %(month)s, %(day)s, %(doy)s, %(h24)s, %(min)s, %(sec)s.");
		FChar Suffix = Char("suffix").Help("Text after the number.");
		FInteger NumberNext = Integer("number_next").String("Next Number").Default(1).Required();
		FInteger NumberIncrement = Integer("number_increment").String("Step").Default(1).Required();
		FInteger Padding = Integer("padding").String("Sequence Size").Default(0).Required().Help("The number is filled with zeros on the left up to this many digits.");
		FMany2one CompanyId = Many2one("company_id", "res.company").String("Company");
		// Not Odoo's, which has no most: a padding of millions would ask for that much memory at every number.
		FConstraint PaddingInBounds = Check("padding_in_bounds", FDomain{{"padding", ST_GE, 0}, {"padding", ST_LE, 32}}, "A sequence is filled with 0 to 32 digits.");

		// Not Odoo's, where every employee reads every sequence: a person reads those of no company
		// and of the companies they work in; the Settings role, which keeps them, reads them all
		// (the owner, 2026-12-12; problem 167).
		FRecordRule CompanyRule = Rule("ir_sequence_rule_company", FLocText("Base", "RuleSequenceCompany", "Sequences of every company, and of the companies the user works in"),
		                               FDomain{{"company_id", ST_EQ, FValue()}} || FDomain{{"company_id", ST_PARENT_OF, UserCompanies}})
		                              .OnFor({"base.group_user"});
		FRecordRule SystemRule = Rule("ir_sequence_rule_system", FLocText("Base", "RuleSequenceAll", "Every sequence"), FDomain()).OnFor({"base.group_system"});

		// The next name of this sequence: takes the number and moves the sequence on.
		STRATA_METHOD("next_by_id", NextById)
		std::string NextById_Implementation()
		{
			const FRecordset Self(*this);
			Self.EnsureOne();
			// As Odoo: whoever may read a sequence may take its next number; the counting itself is the system's.
			Self.CheckAccess(EPerm::Read);
			const int64_t Step = NumberIncrement;
			std::string Number = std::to_string(Self.Sudo().Increment("number_next", Step ? Step : 1));
			const int64_t Width = Padding;
			if (static_cast<int64_t>(Number.size()) < Width)
			{
				Number.insert(0, static_cast<size_t>(Width) - Number.size(), '0');
			}
			return Detail::SequenceText(std::string(Prefix)) + Number + Detail::SequenceText(std::string(Suffix));
		}

		// The next name of the sequence with this code: the one of the company the
		// work is being done for, or else one shared by all. Empty when there is none.
		STRATA_METHOD("next_by_code", NextByCode)
		std::string NextByCode_Implementation(std::string_view SequenceCode)
		{
			const FRecordset Sequences = Env()["ir.sequence"];
			const FRecordset Company = Env().Company();
			FRecordset Found;
			if (!Company.IsEmpty())
			{
				Found = Base::Search(Sequences, FDomain{{"code", ST_EQ, SequenceCode}, {"company_id", ST_EQ, FValue::Ref(Company.Id())}}.Limit(1));
			}
			if (Found.IsEmpty())
			{
				Found = Base::Search(Sequences, FDomain{{"code", ST_EQ, SequenceCode}, {"company_id", ST_EQ, FValue()}}.Limit(1));
			}
			return Found.IsEmpty() ? std::string() : Cast<FIrSequence>(Found).NextById();
		}

		// self.env['ir.sequence'].next_by_code(code), in one call.
		static std::string Next(const FEnv& Env, std::string_view SequenceCode)
		{
			return Cast<FIrSequence>(Env["ir.sequence"]).NextByCode(SequenceCode);
		}
	};

} // namespace Strata
