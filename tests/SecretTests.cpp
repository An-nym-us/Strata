// Can anything be found out about what a person may not see? Thousands of questions are made up at random and asked as
// somebody with few rights; then every value of every record hidden from them is changed, more hidden records are made,
// and the same questions are asked again. An answer that is not the same to the letter gives something away: a
// record, a count, an order, a refusal in other words.
//   STRATA_SECRET_QUESTIONS=<number>, STRATA_SECRET_SEED=<number>: more of them, and others
#include "EveryWorld.h"

#include <random>

using namespace Strata;
using namespace Everything;

namespace
{
	struct FQuestion
	{
		std::string Model, Action;
		FJsonDoc Body;
	};

	// Makes up questions about the models there are: mostly about what the person is told of, some about the rest.
	class FAsker
	{
	public:
		FAsker(std::vector<FModelFacts> InModels, const FWhoAsks& One, uint64_t Seed)
			: Models(std::move(InModels)), Dice(Seed)
		{
			for (FModelFacts& Model : Models)
			{
				const FRemote Said = On(One.Who, Model.Name, "fields_get");
				std::set<std::string> Names;
				for (const FJsonDoc& Field : Said.Status == 200 ? Said.Body["fields"] : FJsonDoc::array())
				{
					Names.insert(Field["name"].get<std::string>());
				}
				if (Names.empty())
				{
					continue;
				}
				Told.push_back(Model);
				std::erase_if(Told.back().Fields, [&](const FModelFacts::FFieldFacts& Field)
				{ return !Names.count(Field.Name); });
			}
		}

		FQuestion Next()
		{
			bAllowed = !Told.empty() && Chance(90);
			const FModelFacts& Model = OneOf(bAllowed ? Told : Models);
			FJsonDoc Body = FJsonDoc::object();
			if (Chance(30))
			{
				Body["context"] = {{"active_test", false}};
			}
			if (Chance(75))
			{
				Body["domain"] = Domain(Model);
			}
			switch (Upto(8))
			{
				case 0:
					Body["limit"] = Upto(5);
					return {Model.Name, "count", Body};
				case 1:
				case 2:
					return {Model.Name, "read_group", Grouped(Model, Body)};
				case 3:
					Body["name"] = Word();
					return {Model.Name, "name_search", Body};
				case 4:
					Body = {{"ids", Ids()}, {"fields", Paths(Model, 1)}};
					return {Model.Name, "read", Body};
				case 5:
					Body["fields"] = Paths(Model, 3);
					Body["format"] = "csv";
					return {Model.Name, "export", Body};
				case 6:
					return {Model.Name, "onchange", Filled(Model)};
				default:
					return {Model.Name, "search", Listed(Model, Body)};
			}
		}

	private:
		std::vector<FModelFacts> Models, Told; // all there are; and what the person is told of them
		std::mt19937_64 Dice;
		bool bAllowed = true; // this question names only what the person is told of

		int Upto(size_t Most)
		{
			return static_cast<int>(Dice() % Most);
		}
		bool Chance(int Percent)
		{
			return Upto(100) < Percent;
		}
		template <class FOne>
		const FOne& OneOf(const std::vector<FOne>& Some)
		{
			return Some[Dice() % Some.size()];
		}
		// Pieces of what the hidden records hold, before and after, and of what anybody sees.
		std::string Word()
		{
			return OneOf(std::vector<std::string>{"hid", "hid 1", "hid 2", "zqx", "South", "O-", "e", "every", "sal", "777", "", "%", "_"});
		}
		FJsonDoc Ids()
		{
			FJsonDoc Out = FJsonDoc::array();
			for (int Left = Upto(5) + 1; Left; --Left)
			{
				Out.push_back(Upto(40) + 1);
			}
			return Out;
		}
		FJsonDoc Value()
		{
			switch (Upto(7))
			{
				case 0:
					return false;
				case 1:
					return Upto(40) + 1;
				case 2:
					return Upto(2000) / 2.0;
				case 3:
					return OneOf(std::vector<std::string>{"2026-12-13", "2031-01-01", "2040-06-15", "2026-01-01 00:00:00"});
				default:
					return Word();
			}
		}
		const FModelFacts* Find(const std::string& Name) const
		{
			const std::vector<FModelFacts>& Known = bAllowed ? Told : Models;
			const auto Found = std::find_if(Known.begin(), Known.end(), [&](const FModelFacts& One)
			{ return One.Name == Name; });
			return Found == Known.end() ? nullptr : &*Found;
		}
		// A field, or one reached through the links of up to `Deep` records.
		std::string Path(const FModelFacts& Model, int Deep)
		{
			std::string Out;
			const FModelFacts* At = &Model;
			for (; Deep > 0; --Deep)
			{
				const FModelFacts::FFieldFacts& Field = OneOf(At->Fields);
				Out += (Out.empty() ? "" : ".") + Field.Name;
				At = Field.Comodel.empty() ? nullptr : Find(Field.Comodel);
				if (!At || At->Fields.empty() || Chance(35))
				{
					break;
				}
			}
			return Out;
		}
		FJsonDoc Paths(const FModelFacts& Model, int Deep)
		{
			FJsonDoc Out = FJsonDoc::array();
			for (int Left = Upto(3) + 1; Left; --Left)
			{
				Out.push_back(Path(Model, Deep));
			}
			return Out;
		}
		FJsonDoc Domain(const FModelFacts& Model)
		{
			static const std::vector<std::string> Signs{"=", "!=", "<", "<=", ">", ">=", "like", "ilike", "not ilike", "=like", "=ilike", "in", "not in", "child_of", "parent_of"};
			FJsonDoc Out = FJsonDoc::array();
			const int Leaves = Upto(3) + 1;
			for (int Left = Leaves - 1; Left > 0; --Left)
			{
				Out.push_back(Chance(50) ? "|" : "&");
			}
			for (int Left = Leaves; Left > 0; --Left)
			{
				if (Chance(20))
				{
					Out.push_back("!");
				}
				const std::string Sign = OneOf(Signs);
				const bool bList = Sign == "in" || Sign == "not in" || Sign == "child_of";
				Out.push_back(FJsonDoc::array({Path(Model, 3), Sign, bList ? Ids() : Value()}));
			}
			return Out;
		}
		FJsonDoc Grouped(const FModelFacts& Model, FJsonDoc Body)
		{
			FJsonDoc By = FJsonDoc::array(), Totals = FJsonDoc::array({"__count"});
			for (int Left = Upto(3); Left; --Left)
			{
				const FModelFacts::FFieldFacts& Field = OneOf(Model.Fields);
				By.push_back(Field.Name + (Field.Type == ST_F_DATE || Field.Type == ST_F_DATETIME ? ":month" : ""));
			}
			for (int Left = Upto(3); Left; --Left)
			{
				Totals.push_back(OneOf(Model.Fields).Name + ":" + OneOf(std::vector<std::string>{"sum", "avg", "min", "max", "count", "count_distinct"}));
			}
			Body["groupby"] = By;
			Body["aggregates"] = Totals;
			return Body;
		}
		FJsonDoc Listed(const FModelFacts& Model, FJsonDoc Body)
		{
			Body["limit"] = OneOf(std::vector<int>{1, 3, 80, 1000});
			if (Chance(40))
			{
				Body["offset"] = Upto(4);
			}
			if (Chance(60))
			{
				Body["order"] = OneOf(Model.Fields).Name + (Chance(50) ? " desc" : "");
			}
			if (Chance(50))
			{
				Body["fields"] = Paths(Model, 1);
			}
			return Body;
		}
		// A form being filled in, which may point at anything.
		FJsonDoc Filled(const FModelFacts& Model)
		{
			const std::string Changed = OneOf(Model.Fields).Name;
			FJsonDoc Values = FJsonDoc::object();
			for (int Left = Upto(3); Left; --Left)
			{
				const FModelFacts::FFieldFacts& Field = OneOf(Model.Fields);
				Values[Field.Name] = Field.bMany ? Lines(Field) : Value();
			}
			const auto Which = std::find_if(Model.Fields.begin(), Model.Fields.end(), [&](const FModelFacts::FFieldFacts& One)
			{ return One.Name == Changed; });
			Values[Changed] = Which->bMany ? Lines(*Which) : Chance(70) ? FJsonDoc(Upto(40) + 1)
			                                                            : Value();
			FJsonDoc Out{{"values", Values}, {"field", Changed}};
			if (Chance(60))
			{
				Out["id"] = Upto(40) + 1;
			}
			return Out;
		}
		// What is done in a form to the records of a list, whichever they are.
		FJsonDoc Lines(const FModelFacts::FFieldFacts& List)
		{
			const FModelFacts* Linked = Find(List.Comodel);
			FJsonDoc Out = FJsonDoc::array();
			for (int Left = Upto(2) + 1; Left; --Left)
			{
				const int Command = Upto(5), Id = Upto(40) + 1;
				FJsonDoc Line = FJsonDoc::array({Command, Command ? Id : 0});
				if (Command <= 1)
				{
					Line.push_back(FJsonDoc::object());
					if (Linked && !Linked->Fields.empty())
					{
						Line.back()[OneOf(Linked->Fields).Name] = Chance(60) ? FJsonDoc(Upto(40) + 1) : Value();
					}
				}
				Out.push_back(Line);
			}
			return Out;
		}
	};

	// What steers the program for everybody is no secret's hiding place: changing it changes what everybody may do.
	bool Steers(const std::string& Model)
	{
		return Model.starts_with("ir.") || Model.starts_with("res.groups") || Model.starts_with("res.users") || Model.ends_with(".subtype");
	}

	struct FSecretWorld : FWalledWorld
	{
		std::vector<FModelFacts> Models = EveryModel();
		int Nth = 10; // tells records made at different times apart

		// The records this person may not read.
		std::map<std::string, std::vector<st_id>> HiddenFrom(const FWhoAsks& One)
		{
			std::map<std::string, std::vector<st_id>> Out;
			AsSystem([&](FEnv& Env)
			{
				for (const FModelFacts& Model : Models)
				{
					for (const st_id Id : Steers(Model.Name) ? std::vector<st_id>() : Base::Search(Env[Model.Name], FDomain().WithArchived()).Ids())
					{
						if (On(One.Who, Model.Name, "read", {{"ids", {Id}}, {"fields", FJsonDoc::array()}}).Status != 200)
						{
							Out[Model.Name].push_back(Id);
						}
					}
				}
			});
			return Out;
		}

		// Another value for a column, or none when it is not one to change.
		static std::optional<FValue> AnotherValue(const Core::FField& Field, st_id Id, int Round)
		{
			static std::deque<std::string> Texts;
			const bool bColumn = !Field.Column.empty() && Field.Stored() && !Field.bInherited && Core::NameToText(Field.Name) != "res_model";
			switch (bColumn ? Field.Type : ST_F_MANY2MANY)
			{
				case ST_F_CHAR:
				case ST_F_TEXT:
					return FValue(std::string_view(Texts.emplace_back("hid " + std::to_string(Round) + " " + std::to_string((Id * 7919) % 97))));
				case ST_F_INT:
					return FValue(int64_t(Round) * 1000 + (Id * 31) % 17);
				case ST_F_FLOAT:
				case ST_F_MONETARY:
					return FValue(Round * 400.0 + static_cast<double>((Id * 31) % 17));
				case ST_F_DATE:
					return FValue(FDateValue{20000 + Round * 900 + Id});
				default:
					return std::nullopt;
			}
		}

		// Gives every hidden record other values, past every check and nothing else with them; says how many took one.
		int Change(const std::map<std::string, std::vector<st_id>>& Hidden, int Round)
		{
			int Changed = 0;
			for (const auto& [Name, Ids] : Hidden)
			{
				AsSystem([&](FEnv& Env)
				{
					Core::FEnv* Host = Core::Owner(Env.Raw());
					const Core::FModelClass* Model = Host->ModelRegistry->Get(Core::MakePermanentName(Name));
					for (const Core::FField& Field : Model->Fields)
					{
						for (const st_id Id : Ids)
						{
							const std::optional<FValue> Value = AnotherValue(Field, Id, Round);
							if (!Value)
							{
								break;
							}
							try
							{
								Host->Store().Update(Model->Table, {Id}, {{Field.Column, Core::FVal::From(Value->Raw)}});
								Env.Commit();
								++Changed;
							}
							catch (const std::exception&)
							{
								Env.Rollback(); // a rule of the table's own: it keeps what it has
							}
						}
					}
				});
			}
			return Changed;
		}

		// One more record of South's of every model that has some.
		void MakeMore()
		{
			const std::map<std::string, std::vector<st_id>> Before = Walled;
			++Nth;
			for (const FModelFacts& Model : Models)
			{
				if (Before.count(Model.Name))
				{
					AsSystem([&](FEnv& Env)
					{
						const st_id Id = MakeOne(Env, Model.Name, Nth, 0, South);
						Wall(Env, Model, Id);
						Env.Commit();
					});
				}
			}
		}
	};

	std::string AnswerTo(const FWhoAsks& One, const FQuestion& Question)
	{
		const FRemote Got = On(One.Who, Question.Model, Question.Action, Question.Body);
		return std::to_string(Got.Status) + " " + Got.Body.dump();
	}
	// A text from a little before where it begins to differ from another.
	std::string From(const std::string& One, const std::string& Another)
	{
		const size_t At = static_cast<size_t>(std::mismatch(One.begin(), One.end(), Another.begin(), Another.end()).first - One.begin());
		return One.substr(At > 60 ? At - 60 : 0, 120);
	}
	int NumberFrom(const char* Name, int Usual)
	{
		const std::string Said = Core::EnvironmentValue(Name);
		return Said.empty() ? Usual : std::stoi(Said);
	}
} // namespace

static const FArea GArea("secrets", {}, []
{
	Run("secrets: a form being filled in is never refused for what it is about to become, and tells of no record made only to answer it", []
	{
		FEveryWorld World;
		const Server::FHeaders Sal = LogIn("sal", SalPw), Eva = LogIn("eva", EvaPw);
		// An order that would be a colleague's: the form answers, saving it is refused.
		const FJsonDoc Order = {{"name", "O-new"}, {"partner_id", World.Partner}, {"user_id", World.Nia}};
		CHECK_EQ(On(Sal, "sale.order", "onchange", {{"values", Order}, {"field", "user_id"}}).Status, 200);
		CHECK_EQ(On(Sal, "sale.order", "create", {{"values", Order}}).Status, 403);
		// A user being typed in has no contact yet: none is named, and a contact that is there is.
		const auto Contact = [&](const FJsonDoc& Values)
		{ return On(Eva, "res.users", "onchange", {{"values", Values}, {"field", "name"}}).Body["value"]["partner_id"]; };
		CHECK(Contact({{"name", "Newcomer"}}).is_null());
		const FRemote There = On(Eva, "res.users", "onchange", {{"id", World.Nia}, {"values", {{"name", "Nia two"}}}, {"field", "name"}});
		CHECK(There.Status == 200 && There.Body["value"]["partner_id"].is_number_integer());
	});

	Run("secrets: whatever a person asks, the answer does not change with what they may not see", []
	{
		FSecretWorld World;
		const int Questions = NumberFrom("STRATA_SECRET_QUESTIONS", 1200);
		for (const FWhoAsks& One : World.People)
		{
			if (One.Name != "sal" && One.Name != "bob" && One.Name != "eva")
			{
				continue; // a salesperson of each company, and somebody who manages users; the others see everything, or nothing
			}
			const std::map<std::string, std::vector<st_id>> Hidden = World.HiddenFrom(One);
			Hold(Hidden.size() > 5 && World.Change(Hidden, 1) > 50, One.Name, "too little is hidden from them for the test to say anything");
			FAsker Asker(World.Models, One, static_cast<uint64_t>(NumberFrom("STRATA_SECRET_SEED", 20261213)));
			std::vector<std::pair<FQuestion, std::string>> Asked;
			int Answered = 0;
			for (int Left = Questions; Left; --Left)
			{
				FQuestion Question = Asker.Next();
				std::string Answer = AnswerTo(One, Question);
				Answered += Answer.starts_with("200");
				Hold(!Answer.starts_with("5"), One.Name + " " + Question.Model + "/" + Question.Action, Question.Body.dump() + " failed: " + Answer);
				Asked.emplace_back(std::move(Question), std::move(Answer));
			}
			Hold(Answered > Questions / 10, One.Name, "only " + std::to_string(Answered) + " questions were answered at all");
			World.Change(Hidden, 2);
			if (One.Name != "bob")
			{ // he works there
				World.MakeMore();
			}
			for (const auto& [Question, Answer] : Asked)
			{
				const std::string Now = AnswerTo(One, Question);
				Hold(Now == Answer, One.Name + " " + Question.Model + "/" + Question.Action, Question.Body.dump() + " was ... " + From(Answer, Now) + " and is ... " + From(Now, Answer));
			}
		}
	});
});
