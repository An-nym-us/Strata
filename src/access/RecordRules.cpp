// The record rules: which of a model's records a user may read, change, create or delete, as conditions for the store,
// and the check of records against them. A record that belongs to another (FModelClass::Through) goes by that one's rules.
#include "access/Access.h"
#include "access/AccessParts.h"
#include "basics/Texts.h"

#include <Strata/BaseModels.h>

#include <algorithm>
#include <iterator>

namespace Strata::Core
{
	std::string RuleSentence(FEnv* Env, st_id Rule)
	{
		const Strata::FEnv SystemEnv(&Env->SudoAbi);
		const FRecordset Row = SystemEnv["ir.rule"].Browse({Rule}).Exists();
		std::string Stored = Row.IsEmpty() ? std::string() : std::string(Row.Get("name").AsStr());
		const FRecordset Id = Base::Search(SystemEnv["ir.model.data"], FDomain{{"model", ST_EQ, "ir.rule"}, {"res_id", ST_EQ, static_cast<int64_t>(Rule)}});
		if (Id.IsEmpty() || GLang.empty())
		{
			return Stored;
		}
		const std::string App(Id[0].Get("module").AsStr()), Key(Id[0].Get("name").AsStr());
		for (const FAppDef* Definition : Env->ModelRegistry->AllApps())
		{
			if (Definition->Name != App)
			{
				continue;
			}
			for (const FModelDef& Model : Definition->Models)
			{
				for (const FRecordRuleDef& Declared : Model.RecordRules)
				{
					const size_t Comma = Declared.TextKey.find(',');
					if (NameToText(Declared.Key) != Key || Comma == std::string::npos)
					{
						continue;
					}
					const std::string* Text = TextFor(GLang, Declared.TextKey.substr(0, Comma), Declared.TextKey.substr(Comma + 1), Declared.Sentence);
					return Text ? *Text : Stored;
				}
			}
		}
		return Stored;
	}

	uint32_t ThroughPerm(uint32_t Perm)
	{
		return (Perm & ST_PERM_READ ? ST_PERM_READ : 0u) | (Perm & ~static_cast<uint32_t>(ST_PERM_READ) ? ST_PERM_WRITE : 0u);
	}

	namespace
	{
		// Where each record of `Model` is about one field of the record it belongs to
		// (FModelClass::AboutField): the fields of that record this user may not see.
		std::vector<std::string> UnseenFields(FEnv* Env, const FModelClass* Model)
		{
			std::vector<std::string> Out;
			const FField* Link = Model->AboutField && !Env->bAsSystem ? Model->ThroughLink() : nullptr;
			for (size_t Slot = 0; Link && Slot < Link->LinkedModel->Fields.size(); ++Slot)
			{
				if (!FieldShown(Env, Link->LinkedModel, Link->LinkedModel->Fields[Slot]))
				{
					Out.push_back(NameToText(Link->LinkedModel->Fields[Slot].Name));
				}
			}
			return Out;
		}
	} // namespace

	bool HasRecordRules(FEnv* Env, const FModelClass* Model, uint32_t Perm)
	{
		if (const FField* Link = Model->ThroughLink())
		{
			// untested (always so): the rules would then be asked for where there are none, which only takes longer
			return HasRecordRules(Env, Link->LinkedModel, ThroughPerm(Perm)) || !UnseenFields(Env, Model).empty() || (!Env->bAsSystem && !NotOnTheirWayOut(Env, Link->LinkedModel).empty());
		}
		if (Env->bAsSystem)
		{
			return false;
		}
		const std::shared_ptr<const FAccessPlan> HeldPlan = PlanOf(Env); // held: a later lookup may replace the one kept
		const FAccessPlan& Plan = *HeldPlan;
		// Records on their way out count as kept from the user, so that the checks that end early without rules see them
		// too: a record loaded before it was marked is not read after (S15).
		// review: one gate for who reaches a record; asking it costs a copy of what is being deleted, kept by the environment
		// untested: only a record loaded in the instant before another server marks it reaches these checks
		return Plan.Everywhere->IsNarrowed(Model, Perm) || DiffersByCompany(Plan, Model, Perm) || !NotOnTheirWayOut(Env, Model).empty();
	}

	FStoreTerm Together(FStoreTerm::EGroup How, std::vector<FStoreTerm> Parts)
	{
		FStoreTerm Out;
		Out.Group = How;
		Out.Parts = std::move(Parts);
		return Out;
	}

	FStoreTerm Never()
	{
		return Together(FStoreTerm::Any, {}); // one of no conditions never holds
	}

	std::vector<FStoreTerm> StoreTermsOf(FModelClass* Model, const std::vector<FConstraintDef::FCondition>& Conditions, FEnv* RuleFor)
	{
		const std::vector<st_term> Terms = TermsOf(Conditions);
		const st_domain Domain{Terms.data(), static_cast<uint32_t>(Terms.size()), 0, 0, 0, nullptr};
		return RuleFor ? RuleStoreTerms(RuleFor, Model, Domain) : StoreTerms(Model, Domain);
	}

	namespace
	{
		// One rule as conditions for the store, with the user put in where the rule has a stand-in.
		// A rule no installed app declares chooses no record: its conditions cannot be read back.
		std::vector<FStoreTerm> RuleAsConditions(FEnv* Env, const FAccessPlan& Plan, FModelClass* Model, const FRights::FRule& Rule)
		{
			if (!Rule.Definition)
			{
				return {Never()};
			}
			std::vector<FConstraintDef::FCondition> Shaped = Rule.Definition->Domain;
			for (FConstraintDef::FCondition& Condition : Shaped)
			{
				if (Condition.Value.Type != ST_ENVREF)
				{
					continue;
				}
				const int64_t Which = Condition.Value.IntValue;
				Condition.Value = FVal{};
				Condition.Value.Type = ST_REF;
				if (Which == ST_ENVREF_COMPANIES)
				{
					Condition.Ids = WorkingIn(Env, Plan);
					if (Condition.OperatorCode == ST_PARENT_OF)
					{
						Condition.Ids = WithParents(Env, Condition.Ids);
						Condition.OperatorCode = ST_IN;
					}
					continue;
				}
				Condition.Value.IntValue = Which == ST_ENVREF_USER ? Env->Who.Uid : (Which == ST_ENVREF_PARTNER ? Plan.Partner : UserCompany(Env, Plan));
				if (Condition.Value.IntValue <= 0)
				{ // comparing with nothing would choose other records than the rule means
					throw FAccessError("the record rule '" + Rule.Definition->Sentence + "' needs your " + (Which == ST_ENVREF_PARTNER ? "contact" : "company") + ", and your user has none");
				}
			}
			return StoreTermsOf(Model, Shaped, Env);
		}

		// The rules for a model whose records each belong to one of another model, through `Mine`.
		std::vector<FStoreTerm> ThroughTerms(FEnv* Env, const FModelClass* Model, const FField& Mine, uint32_t Perm)
		{
			std::vector<FStoreTerm> Out;
			std::vector<FStoreTerm> OfThatOne = ReachTerms(Env, Mine.LinkedModel, ThroughPerm(Perm));
			if (!OfThatOne.empty()) // untested (always so): the condition then holds for every record, and only takes longer
			{                       // "the record it belongs to is in reach"
				FStoreTerm Term;
				Term.Link = std::make_shared<FStoreLink>();
				Term.Link->Kind = FStoreLink::Parent; // untested: it is so from the start
				Term.Link->Table = Mine.LinkedModel->Table;
				Term.Link->Column = Mine.Column;
				Term.Link->Terms = std::move(OfThatOne);
				Out.push_back(std::move(Term));
			}
			// speed: the fields are gone through at every search of such records; the answer could be kept with the user's plan.
			for (const std::string& Unseen : UnseenFields(Env, Model))
			{ // "and it is about no field this user may not see" (one about no field at all passes)
				FStoreTerm Term;
				Term.Column = Model->Fields[static_cast<size_t>(Model->Find(Model->AboutField))].Column;
				Term.OperatorCode = ST_NE;
				Term.Value = FVal::OfStr(Unseen);
				Out.push_back(std::move(Term));
			}
			return Out;
		}
	} // namespace

	std::vector<FStoreTerm> TermsOfRights(FEnv* Env, const FAccessPlan& Plan, FModelClass* Model, uint32_t Perm, const FRights& Rights)
	{
		FStoreTerm Allowing, Forbidding;
		Allowing.Group = Forbidding.Group = FStoreTerm::Any;
		for (const FRights::FRule& Rule : Rights.RulesOf(Model))
		{
			if ((Rule.Perms & Perm) && Rule.How != FRights::FRule::Global)
			{
				(Rule.How == FRights::FRule::Allow ? Allowing : Forbidding).Parts.push_back(Together(FStoreTerm::All, RuleAsConditions(Env, Plan, Model, Rule)));
			}
		}
		std::vector<FStoreTerm> Out;
		if (!Allowing.Parts.empty())
		{ // Odoo's: with any rule switched on for the user's roles, a record must meet one of them
			Out.push_back(std::move(Allowing));
		}
		// untested (always so): "not one of none" holds for every record
		if (!Forbidding.Parts.empty())
		{
			FStoreTerm None;
			None.Group = FStoreTerm::Not;
			None.Parts.push_back(std::move(Forbidding));
			Out.push_back(std::move(None));
		}
		return Out;
	}

	// Every global rule, one of the rules switched on for the user's roles (if any is), and none of those forbidden to them.
	// Empty under sudo and where no rule covers the operation. Rules inside are compiled with rules off.
	static std::vector<FStoreTerm> RuleTerms(FEnv* Env, FModelClass* Model, uint32_t Perm)
	{
		std::vector<FStoreTerm> Out;
		if (!HasRecordRules(Env, Model, Perm)) // untested (never so): what follows then finds no rule, and only takes longer
		{
			return Out;
		}
		const std::shared_ptr<const FAccessPlan> HeldPlan = PlanOf(Env); // held: a later lookup may replace the one kept
		const FAccessPlan& Plan = *HeldPlan;
		for (const FRights::FRule& Rule : Plan.Everywhere->RulesOf(Model))
		{
			if ((Rule.Perms & Perm) && Rule.How == FRights::FRule::Global)
			{
				Out.push_back(Together(FStoreTerm::All, RuleAsConditions(Env, Plan, Model, Rule)));
			}
		}
		std::vector<FStoreTerm> OfRoles = DiffersByCompany(Plan, Model, Perm) ? TermsByCompany(Env, Plan, Model, Perm) : TermsOfRights(Env, Plan, Model, Perm, *Plan.Everywhere);
		Out.insert(Out.end(), std::make_move_iterator(OfRoles.begin()), std::make_move_iterator(OfRoles.end()));
		return Out;
	}

	std::vector<FStoreTerm> ReachTerms(FEnv* Env, FModelClass* Model, uint32_t Perm)
	{
		const FField* Mine = Model->ThroughLink();
		std::vector<FStoreTerm> Terms = Mine ? ThroughTerms(Env, Model, *Mine, Perm) : RuleTerms(Env, Model, Perm);
		std::ranges::move(NotOnTheirWayOut(Env, Model), std::back_inserter(Terms));
		return Terms;
	}

	std::string OutOfReach(const FModelClass* Model, uint32_t Perm, const std::vector<st_id>& Ids)
	{
		if (Perm == ST_PERM_CREATE)
		{
			return "you may not create this " + Model->Description + " record: the record rules of your roles leave it out (" + Model->NameText + ")";
		}
		std::string List;
		for (size_t Index = 0; Index < Ids.size() && Index < 5; ++Index)
		{
			List += (Index ? ", " : "") + std::to_string(Ids[Index]);
		}
		const bool bOne = Ids.size() == 1;
		const char* What = Perm == ST_PERM_WRITE ? "change" : (Perm == ST_PERM_UNLINK ? "delete" : "read");
		return std::string(bOne ? "record " : "records ") + Model->NameText + "(" + List + (Ids.size() > 5 ? ", ..." : "") + ")" + (bOne ? " does" : " do") + " not exist, or you may not " + What +
		       (bOne ? " it" : " them");
	}

	namespace
	{
		// Throws an FAccessError unless every one of these records is there and meets the conditions.
		void RequireMeeting(FEnv* Env, FModelClass* Model, uint32_t Perm, const std::vector<st_id>& Ids, std::vector<FStoreTerm> Terms)
		{
			FStoreTerm Among;
			Among.Column = "id";
			Among.OperatorCode = ST_IN;
			Among.Ids = Ids;
			std::sort(Among.Ids.begin(), Among.Ids.end());
			Among.Ids.erase(std::unique(Among.Ids.begin(), Among.Ids.end()), Among.Ids.end());
			const std::vector<st_id> Wanted = Among.Ids;
			Terms.push_back(std::move(Among));
			Flush(Env); // a rule may read a stored computed value
			// access: this is the check: the rules, asked of storage for exactly these records
			std::vector<st_id> Found = Env->Store().Search(Model->Table, Terms, FStorePage{});
			if (Found.size() < Wanted.size())
			{
				std::sort(Found.begin(), Found.end());
				std::vector<st_id> Missing;
				std::set_difference(Wanted.begin(), Wanted.end(), Found.begin(), Found.end(), std::back_inserter(Missing));
				throw FAccessError(OutOfReach(Model, Perm, Missing));
			}
		}

		// The name of a company is its contact's, and a user's name and address are theirs: an AI agent, which may touch neither
		// companies nor users, does not change them by way of the contact either.
		void RequireNobodysContact(FEnv* Env, const FModelClass* Model, uint32_t Perm, const std::vector<st_id>& Ids)
		{
			if (Env->bAsSystem || !Env->Who.Agent || !(Perm & (ST_PERM_WRITE | ST_PERM_UNLINK)) || Model->NameText != "res.partner")
			{
				return;
			}
			const Strata::FEnv SystemEnv(&Env->SudoAbi);
			for (const char* Whose : {"res.company", "res.users"})
			{
				if (Base::SearchCount(SystemEnv[Whose], FDomain{{"partner_id", ST_IN, FValue::Ids(Ids)}}.WithArchived()) > 0)
				{
					throw FAccessError("the contact of a company or of a user is not changed by an AI agent");
				}
			}
		}
	} // namespace

	void RequireRows(FEnv* Env, FModelClass* Model, uint32_t Perm, const std::vector<st_id>& Ids)
	{
		RequireNobodysContact(Env, Model, Perm, Ids);
		// What the framework deletes with another record may be on its way out: the system is refused nothing.
		std::vector<FStoreTerm> Terms = Env->bAsSystem ? std::vector<FStoreTerm>() : ReachTerms(Env, Model, Perm);
		if (!Ids.empty() && !Terms.empty()) // untested (without "!Ids.empty()"): storage is then asked for none of no records
		{
			RequireMeeting(Env, Model, Perm, Ids, std::move(Terms));
		}
	}

	bool HasCompanyRights(FEnv* Env, const FModelClass* Model, uint32_t Perm)
	{
		return !Env->bAsSystem && !Model->ThroughLink() && DiffersByCompany(*PlanOf(Env), Model, Perm);
	}

	void RequireCompanyRights(FEnv* Env, FModelClass* Model, uint32_t Perm, const std::vector<st_id>& Ids)
	{
		RequireMeeting(Env, Model, Perm, Ids, TermsByCompany(Env, *PlanOf(Env), Model, Perm, false));
	}
} // namespace Strata::Core
