// Measures what the runtime composition costs against plain C++.
#include <Strata/Base.h>
#include <Strata/Host.h>
#include <Strata/Model.h>
#include <Strata/Sdk.h>

#include <Crypto.h>
#include <chrono>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

using namespace Strata;

namespace BenchKeys
{
	inline TMethod<int64_t(int64_t)> Bump{"bench_bump"};
	inline TField<double> Amount{"amount"};
} // namespace BenchKeys

// The same three levels, with the model declared as classes.
struct FBenchThing : TModel<FBenchThing>
{
	static constexpr auto _name = "bench.thing";

	FChar Name = Char("name");
	FFloat Amount = Float("amount").Default(0.0);

	STRATA_METHOD("bench_bump_class", Bump)
	int64_t Bump_Implementation(int64_t Value)
	{
		return Value + 1;
	}
};
struct FBenchThingTwo : TModel<FBenchThingTwo>
{
	static constexpr auto _inherit = "bench.thing";

	STRATA_METHOD("bench_bump_class", Bump)
	int64_t Bump_Implementation(FSuper Super, int64_t Value)
	{
		const int64_t Before = Super(Value);
		return Before + 1;
	}
};
struct FBenchThingThree : TModel<FBenchThingThree>
{
	static constexpr auto _inherit = "bench.thing";

	STRATA_METHOD("bench_bump_class", Bump)
	int64_t Bump_Implementation(FSuper Super, int64_t Value)
	{
		const int64_t Before = Super(Value);
		return Before + 1;
	}
};

STRATA_STATIC_APP(BenchOne, "bench1", "1.0", "")
{
	App.Register<FBenchThing>();
	App.Model("bench.item").Field("name", Char()).Field("amount", Float().Default(0.0)).Method(BenchKeys::Bump, [](TCall<int64_t(int64_t)>&, int64_t Value)
	{
		return Value + 1;
	});
}
STRATA_STATIC_APP(BenchTwo, "bench2", "1.0", "bench1")
{
	App.Register<FBenchThingTwo>();
	App.Extend("bench.item").Method(BenchKeys::Bump, [](TCall<int64_t(int64_t)>& Self, int64_t Value)
	{ return Self.Super(Value) + 1; });
}
STRATA_STATIC_APP(BenchThree, "bench3", "1.0", "bench2")
{
	App.Register<FBenchThingThree>();
	App.Extend("bench.item").Method(BenchKeys::Bump, [](TCall<int64_t(int64_t)>& Self, int64_t Value)
	{ return Self.Super(Value) + 1; });
}

// The plain C++ equivalent: a virtual method, and three levels that call their base.
struct FV0
{
	virtual ~FV0() = default;
	virtual int64_t Bump(int64_t Value)
	{
		return Value + 1;
	}
};
struct FV1 : FV0
{
	int64_t Bump(int64_t Value) override
	{
		return FV0::Bump(Value) + 1;
	}
};
struct FV2 : FV1
{
	int64_t Bump(int64_t Value) override
	{
		return FV1::Bump(Value) + 1;
	}
};

#if defined(_MSC_VER)
#	define NOINLINE __declspec(noinline)
#else
#	define NOINLINE __attribute__((noinline))
#endif
NOINLINE static std::unique_ptr<FV0> MakeVirtual(int Levels)
{
	if (Levels == 3)
	{
		return std::make_unique<FV2>();
	}
	return std::make_unique<FV0>();
}

template <class F>
static double NsPer(uint64_t Count, F&& Body)
{
	double Best = 1e300;
	for (int Round = 0; Round < 5; ++Round)
	{
		auto T0 = std::chrono::steady_clock::now();
		Body(Count);
		auto T1 = std::chrono::steady_clock::now();
		double Ns = std::chrono::duration<double, std::nano>(T1 - T0).count() / static_cast<double>(Count);
		if (Ns < Best)
		{
			Best = Ns;
		}
	}
	return Best;
}

static volatile int64_t GSink;
static volatile double GFsink;

int main()
{
	std::string Err;
	for (st_entry_fn Entry : {&BenchOne, &BenchTwo, &BenchThree})
	{
		if (!Host::RegisterStatic(Entry, Err))
		{
			std::printf("register: %s\n", Err.c_str());
			return 1;
		}
	}
	if (!Host::Install({"bench1"}, Err))
	{
		std::printf("install: %s\n", Err.c_str());
		return 1;
	}
	auto E1 = Host::NewEnv(); // keeps the classes it was opened with: one implementation
	if (!Host::Install({"bench3"}, Err))
	{
		std::printf("install: %s\n", Err.c_str());
		return 1;
	}
	auto E3 = Host::NewEnv(); // three implementations chained by super
	FEnv Env1(E1.get()), Env3(E3.get());
	FRecordset R1 = Base::Create(Env1["bench.item"], Env1.Vals({{"name", "x"}}));
	FRecordset R3 = Base::Create(Env3["bench.item"], Env3.Vals({{"name", "x"}}));
	auto V1 = MakeVirtual(1);
	auto V3 = MakeVirtual(3);

	const uint64_t N = 20'000'000;
	std::printf("method calls (best of 5, %llu calls each)\n", static_cast<unsigned long long>(N));
	double Elapsed;
	Elapsed = NsPer(N, [&](uint64_t Count)
	{ int64_t Value = 0; for (uint64_t Index = 0; Index < Count; ++Index){ Value = V1->Bump(Value);
} GSink = Value; });
	std::printf("  C++ virtual call                         %7.2f ns\n", Elapsed);
	Elapsed = NsPer(N, [&](uint64_t Count)
	{ int64_t Value = 0; for (uint64_t Index = 0; Index < Count; ++Index){ Value = BenchKeys::Bump(R1, Value);
} GSink = Value; });
	std::printf("  Strata method, one implementation        %7.2f ns\n", Elapsed);
	Elapsed = NsPer(N, [&](uint64_t Count)
	{ int64_t Value = 0; for (uint64_t Index = 0; Index < Count; ++Index){ Value = V3->Bump(Value);
} GSink = Value; });
	std::printf("  C++ virtual, 3 levels calling the base   %7.2f ns\n", Elapsed);
	Elapsed = NsPer(N, [&](uint64_t Count)
	{ int64_t Value = 0; for (uint64_t Index = 0; Index < Count; ++Index){ Value = BenchKeys::Bump(R3, Value);
} GSink = Value; });
	std::printf("  Strata method, 3 apps chained by super   %7.2f ns\n", Elapsed);
	{
		FBenchThing Thing = Cast<FBenchThing>(Base::Create(Env3["bench.thing"], Env3.Vals({{"name", "x"}})));
		Elapsed = NsPer(N, [&](uint64_t Count)
		{
			int64_t Value = 0;
			for (uint64_t Index = 0; Index < Count; ++Index)
			{
				Value = Thing.Bump(Value);
			}
			GSink = Value;
		});
		std::printf("  the same, written as 3 model classes     %7.2f ns\n", Elapsed);
		FBenchThing Single = Cast<FBenchThing>(Base::Create(Env1["bench.thing"], Env1.Vals({{"name", "x"}})));
		Elapsed = NsPer(N, [&](uint64_t Count)
		{
			int64_t Value = 0;
			for (uint64_t Index = 0; Index < Count; ++Index)
			{
				Value = Single.Bump(Value);
			}
			GSink = Value;
		});
		std::printf("  model class method, one implementation   %7.2f ns\n", Elapsed);
	}
	Elapsed = NsPer(N / 10, [&](uint64_t Count)
	{
		int64_t Value = 0;
		for (uint64_t Index = 0; Index < Count; ++Index)
		{
			Value = R1.CallDynamic("bench_bump", {FValue(Value)}).AsInt();
		}
		GSink = Value;
	});
	std::printf("  Strata call by name (dynamic arguments)  %7.2f ns\n", Elapsed);

	const uint32_t R = 200'000;
	auto T0 = std::chrono::steady_clock::now();
	std::vector<st_id> Ids;
	std::vector<double> Plain;
	for (uint32_t Index = 0; Index < R; ++Index)
	{
		FVals Vals = Env1.Vals();
		Vals.Set(BenchKeys::Amount, static_cast<double>(Index % 100));
		Ids.push_back(Base::Create(Env1["bench.item"], Vals).Id());
		Plain.push_back(static_cast<double>(Index % 100));
	}
	double CreateNs = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - T0).count() / R;
	FRecordset All = Env1["bench.item"].Browse(Ids.data(), R);

	std::printf("\nfield access over %u records\n", R);
	std::printf("  create one record (in-memory store)      %7.1f ns\n", CreateNs);
	Elapsed = NsPer(R, [&](uint64_t Count)
	{ double Sum = 0; for (uint32_t Index = 0; Index < Count; ++Index){ Sum += All[Index].Get(BenchKeys::Amount);
} GFsink = Sum; });
	std::printf("  read one field of one record             %7.2f ns\n", Elapsed);
	{
		FBenchThing Things = Cast<FBenchThing>(Env1["bench.thing"]);
		for (uint32_t Index = 0; Index < R; ++Index)
		{
			Things.Create({{"amount", static_cast<double>(Index % 100)}});
		}
		FBenchThing Found = Things.Search(FDomain{});
		Elapsed = NsPer(R, [&](uint64_t)
		{
			double Sum = 0;
			for (FBenchThing& Thing : Found)
			{
				Sum += Thing.Amount;
			}
			GFsink = Sum;
		});
		std::printf("  the same, as  Thing.Amount  in a loop    %7.2f ns\n", Elapsed);
	}
	Elapsed = NsPer(R, [&](uint64_t)
	{ GFsink = All.Sum(BenchKeys::Amount); });
	std::printf("  sum a field over the recordset, per row  %7.2f ns\n", Elapsed);
	Elapsed = NsPer(R, [&](uint64_t Count)
	{ double Sum = 0; const double* Ptr = Plain.data(); for (uint32_t Index = 0; Index < Count; ++Index){ Sum += Ptr[Index];
} GFsink = Sum; });
	std::printf("  sum a plain std::vector<double>, per row %7.2f ns\n", Elapsed);

	// What a login costs the server: one password checked against its kept text.
	const std::string Kept = Core::Crypto::HashPassword("correct horse");
	bool bReplace = false;
	Elapsed = NsPer(20, [&](uint64_t Count)
	{
		for (uint64_t Index = 0; Index < Count; ++Index)
		{
			GSink = Core::Crypto::CheckPassword("correct horse", Kept, bReplace);
		}
	});
	std::printf("password check (Argon2id, 64 MiB, 2 passes) %7.1f ms\n", Elapsed / 1e6);
	return 0;
}
