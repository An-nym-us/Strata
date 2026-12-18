// Values written out on the server as a person reads them: numbers, money, days and choices in several languages, through
// links, and with the rights of whoever asks (apps/base/models/ir_wording.cpp).
#include "worlds/LoginWorld.h"

#include <base/models/ir_wording.h>

using namespace Strata;

namespace
{
	struct FWorded : TModel<FWorded>
	{
		static constexpr auto _name = "tword.thing";
		static constexpr auto _description = "Thing";

		FChar Name = Char("name");
		FInteger Count = Integer("count");
		FFloat Weight = Float("weight");
		FFloat Length = Float("length").Digits(2);
		FFloat Whole = Float("whole").Digits(0);
		FMany2one CurrencyId = Many2one("currency_id", "res.currency");
		FMonetary Price = Monetary("price");
		FDate Day = Date("day");
		FDatetime Moment = Datetime("moment");
		FBoolean Ready = Boolean("ready");
		FSelection Size = Selection("size", {{"s", "Small"}, {"l", "Large"}});
		FChar Inside = Char("inside").Groups("base.group_system");
		FMany2one ParentId = Many2one("parent_id", "tword.thing");
		FMany2many FriendIds = Many2many("friend_ids", "tword.thing");
		FJson Data = Json("data");
		FOne2many ChildIds = One2many("child_ids", "tword.thing", "parent_id");
		FBinary File = Binary("file");
	};
	// No-break spaces, narrow or not, as plain ones: which of them a language uses changes with ICU's editions.
	std::string Plain(std::string_view Text)
	{
		std::string Out(Text);
		for (const char* Space : {"\xC2\xA0", "\xE2\x80\xAF"})
		{
			for (size_t At = 0; (At = Out.find(Space, At)) != std::string::npos;)
			{
				Out.replace(At, std::string_view(Space).size(), " ");
			}
		}
		return Out;
	}
} // namespace
STRATA_STATIC_APP(AppTword, "tword", "1.0", "base")
{
	App.Register<FWorded>();
	App.Data("security/ir.model.access.csv", "id,name,model_id:id,group_id:id,perm_read,perm_write,perm_create,perm_unlink\nthing,Things,model_tword_thing,base.group_user,1,0,0,0\n");
}

static void Tests()
{
	Run("wording: a value reads as people write it in the language of the work", []
	{
		const FLoginWorld World(false, {"sale", "tword"});
		AsSystem([](FEnv& Env)
		{
			const FRecordset Euro = [&Env]
			{
				const FContextScope All = Env.WithContext({{"active_test", false}});
				return Base::Search(Env["res.currency"], FDomain{{"name", ST_EQ, "EUR"}});
			}();
			const FRecordset Parent = Base::Create(Env["tword.thing"], Env.Vals({{"name", "Top"}}));
			const FRecordset Thing = Base::Create(Env["tword.thing"], Env.Vals({{"name", "One"}, {"count", 12345}, {"weight", 0.125}, {"length", 1234.565}, {"currency_id", FValue::Ref(Euro.Id())}, {"price", 1234.5}, {"day", FDateValue::Of(2026, 12, 13)}, {"moment", FDatetimeValue::Of(2026, 12, 13, 23, 5)}, {"ready", true}, {"size", "l"}, {"parent_id", FValue::Ref(Parent.Id())}, {"friend_ids", FValue::Ids({Parent.Id()})}, {"data", "{}"}}));
			const auto In = [&](const char* Lang, const char* Path, const char* Zone = "")
			{
				const FContextScope Scope = Env.WithContext({{"lang", Lang}, {"tz", Zone}});
				return Plain(Base::Worded(Env["tword.thing"].Browse({Thing.Id()}), Path));
			};
			CHECK_EQ(In("", "name"), "One");
			CHECK_EQ(In("", "count"), "12,345");
			CHECK_EQ(In("fr", "count"), "12 345");
			CHECK_EQ(In("de_DE", "count"), "12.345");
			CHECK_EQ(In("", "weight"), "0.125");
			CHECK_EQ(In("de_DE", "weight"), "0,125");
			CHECK_EQ(In("", "length"), "1,234.57");
			CHECK_EQ(In("", "price"), "\xE2\x82\xAC"
			                          "1,234.50");
			CHECK_EQ(In("fr_FR", "price"), "1 234,50 \xE2\x82\xAC");
			CHECK_EQ(In("", "day"), "Dec 13, 2026");
			CHECK_EQ(In("de", "day"), "13.12.2026");
			CHECK_EQ(In("", "moment"), "Dec 13, 2026, 11:05 PM UTC");
			CHECK_EQ(In("", "moment", "America/Chicago"), "Dec 13, 2026, 5:05 PM");
			CHECK_EQ(In("", "ready"), "Yes");
			CHECK_EQ(In("", "size"), "Large");
			CHECK_EQ(In("", "parent_id"), "Top");
			CHECK_EQ(In("", "parent_id.name"), "Top");
			CHECK_EQ(In("", "parent_id.parent_id.name"), "");
			CHECK_EQ(In("", "parent_id.size"), "");
			CHECK_EQ(In("", "friend_ids"), "Top");
			CHECK_EQ(In("", "data"), "");
			CHECK_EQ(Base::Worded(Env["tword.thing"].Browse({Parent.Id()}), "child_ids"), "One");
			const FRecordset Exact = Base::Create(Env["tword.thing"], Env.Vals({{"weight", 1.2345678}, {"length", 0.125}}));
			CHECK_EQ(Base::Worded(Exact, "weight"), "1.2345678");                                               // every digit the number has, where the field says none
			CHECK_EQ(Base::Worded(Exact, "length"), "0.13");                                                    // a half goes up
			CHECK_EQ(Base::Worded(Base::Create(Env["tword.thing"], Env.Vals({{"whole", 1.5}})), "whole"), "2"); // a field of no decimals still rounds
			CHECK_EQ(Base::Worded(Base::Create(Env["tword.thing"], Env.Vals({{"weight", 0.1234567}})), "weight"), "0.1234567");
			CHECK_EQ(Base::Worded(Base::Create(Env["tword.thing"], Env.Vals({{"weight", 0.0000025}})), "weight"), "0.0000025"); // every digit, however small
			const FRecordset Big = Base::Create(Env["tword.thing"], Env.Vals({{"count", int64_t{9007199254740993}}}));
			CHECK_EQ(Base::Worded(Big, "count"), "9,007,199,254,740,993"); // 2^53 + 1, not through a double
			CHECK_EQ(Plain(Base::WordedMoney(Euro, -2)), "-\xE2\x82\xAC"
			                                             "2.00");
		});
	});

	Run("wording: nothing is written out that whoever asks may not see", []
	{
		const FLoginWorld World(false, {"sale", "tword"});
		st_id Id = 0;
		AsSystem([&](FEnv& Env)
		{
			Id = Base::Create(Env["tword.thing"], Env.Vals({{"name", "One"}, {"inside", "secret"}, {"currency_id", FValue::Ref(Env.Ref("base.USD").Id())}})).Id();
			Env.Commit();
		});
		const auto As = [&](st_id User, const char* Path)
		{
			const Host::FEnvPtr Handle = Host::NewEnvAs(User);
			try
			{
				return std::string(Base::Worded(FEnv(Handle.get())["tword.thing"].Browse({Id}), Path));
			}
			catch (const FError& Problem)
			{
				return "refused: " + std::string(Problem.what());
			}
		};
		CHECK_EQ(As(World.Eva, "name"), "One");
		CHECK_EQ(As(World.Eva, "inside"), "");
		CHECK_EQ(As(World.Nia, "name"), "");
		CHECK_EQ(As(World.Eva, "parent_id.name"), ""); // nothing there
		{                                              // what an app reads as the system it may write out
			const Host::FEnvPtr Handle = Host::NewEnvAs(World.Eva);
			CHECK_EQ(Base::Worded(FEnv(Handle.get()).Sudo()["tword.thing"].Browse({Id}), "inside"), "secret");
		}
		for (const char* Wrong : {"", "no_such", "name.x", "friend_ids.name", "parent_id.", "parent_id.no_such"})
		{
			CHECK(As(World.Eva, Wrong).starts_with("refused"));
		}
		AsSystem([](FEnv& Env)
		{
			for (const char* Right : {"name", "parent_id", "parent_id.name", "parent_id.parent_id.price", "friend_ids", "inside", "currency_id.decimal_places"})
			{
				CHECK(Base::LeadsToField(Env, "tword.thing", Right));
			}
			for (const char* Wrong : {"", "no_such", "name.x", "friend_ids.name", "parent_id.", "parent_id.no_such", "data", "parent_id.data", "no_such.name", "file", "currency_id.count"})
			{
				CHECK(!Base::LeadsToField(Env, "tword.thing", Wrong));
			}
		});
	});
}

static const FArea GArea("wording", {&AppTword}, []
{ Tests(); });
