// The storage by itself, below models and rights: rows that wait to be sent together, and links, rules
// and ids around them. Each test asks the same of both storages.
#include "Harness.h"

using namespace Strata;
using namespace Strata::Core;

namespace
{
	// A storage of its own with two tables alike, "left_row" and "right_row": a name, and a link to the other.
	struct FStoreWorld
	{
		std::string Where = Storage("store");
		std::unique_ptr<IStore> Store = MakeStore(Where);
		static constexpr const char* Left = "left_row";
		static constexpr const char* Right = "right_row";
		IStore::FInsertHint Sure; // nothing can refuse the row: it may wait

		FStoreWorld()
		{
			for (const char* Table : {Left, Right})
			{
				Store->EnsureTable(Table, {{"name", ST_F_CHAR, false}, {"other_id", ST_F_MANY2ONE, false}, {"size", ST_F_INT, false}});
			}
			Store->EnsureReference(Left, "other_id", Right, ST_OD_RESTRICT);
			Store->EnsureReference(Right, "other_id", Left, ST_OD_RESTRICT);
			Sure.bCertain = true;
		}
		static FRow Row(const std::string& Name, st_id Other = 0)
		{
			return {{"name", FVal::OfStr(Name)}, {"other_id", Link(Other)}};
		}
		static FVal Link(st_id Id)
		{
			FVal Out;
			if (Id)
			{
				Out = FVal::OfInt(Id);
				Out.Type = ST_REF;
			}
			return Out;
		}
		st_id Add(const char* Table, const std::string& Name, st_id Other = 0)
		{
			IStore::FInsertHint Hint = Sure;
			if (Other)
			{
				Hint.Links = {Table == std::string(Left) ? Right : Left};
			}
			return Store->Insert(Table, Row(Name, Other), Hint);
		}
		// The rows of a table in the order of their ids, each as "name" or "name>the other's id".
		static FStrings Rows(IStore& From, const char* Table)
		{
			FStrings Out;
			const std::vector<st_id> Ids = From.Search(Table, {}, {});
			for (const std::vector<FVal>& Line : From.Read(Table, Ids, {"name", "other_id"}))
			{
				Out.push_back(Line[0].StringValue + (Line[1].IsNull() ? "" : ">" + std::to_string(Line[1].IntValue)));
			}
			return Out;
		}
		FStrings Rows(const char* Table) const
		{
			return Rows(*Store, Table);
		}
	};
	bool OnPostgres()
	{
		return !GPostgres.empty();
	}
} // namespace

static const FArea GArea("storage", {}, []
{
	Run("storage: rows that wait go out in an order that keeps every link, each to its own table", [&]
	{
		FStoreWorld W;
		W.Store->Begin();
		W.Store->BeginBatch();
		const st_id A = W.Add(W.Left, "a");
		const st_id B = W.Add(W.Right, "b");
		const st_id C = W.Add(W.Left, "c", B); // links to what came after the first of its table
		const st_id D = W.Add(W.Right, "d", C);
		// Of the same table and other columns; and one that says nothing at all.
		const st_id E = W.Store->Insert(W.Left, {{"size", FVal::OfInt(7)}}, W.Sure);
		const st_id F = W.Store->Insert(W.Left, {}, W.Sure);
		W.Store->EndBatch(true);
		W.Store->Commit();
		W.Store->Begin();
		CHECK_EQ(W.Rows(W.Left), (FStrings{"a", "c>" + std::to_string(B), "", ""}));
		CHECK_EQ(W.Rows(W.Right), (FStrings{"b", "d>" + std::to_string(C)}));
		CHECK(A < C && C < E && E < F && B < D);
		CHECK_EQ(W.Store->Read(W.Left, {E}, {"size"})[0][0].IntValue, 7);
		W.Store->Commit();
	});

	Run("storage: a row that waits is changed where it waits, with those that are stored already beside it", [&]
	{
		FStoreWorld W;
		W.Store->Begin();
		const st_id Stored = W.Add(W.Left, "stored");
		W.Store->Commit();
		W.Store->Begin();
		const auto Set = [&](const char* Table, const std::vector<std::string>& Columns, const std::vector<st_id>& Ids, const std::vector<std::vector<FVal>>& Rows)
		{ W.Store->UpdateRows(Table, Columns, Ids, Rows); };
		const st_id Waits = W.Add(W.Left, "waits"), Later = W.Add(W.Right, "later");
		Set(W.Left, {"name"}, {Stored, Waits}, {{FVal::OfStr("stored, changed")}, {FVal::OfStr("waits, changed")}});
		Set(W.Left, {"name"}, {Stored}, {{FVal::OfStr("stored, twice")}});                        // others of its table still wait
		Set(W.Left, {"other_id", "size"}, {Waits}, {{FStoreWorld::Link(Later), FVal::OfInt(3)}}); // linked to a row that goes out after it
		Set(W.Right, {"other_id"}, {Later}, {{FStoreWorld::Link(Waits)}});
		CHECK_EQ(W.Rows(W.Left), (FStrings{"stored, twice", "waits, changed>" + std::to_string(Later)}));
		CHECK_EQ(W.Rows(W.Right), (FStrings{"later>" + std::to_string(Waits)}));

		// What was sent is changed in the database, while rows of another table wait in the same place.
		W.Add(W.Right, "waits now");
		Set(W.Left, {"name"}, {Waits}, {{FVal::OfStr("sent")}});
		W.Store->Commit();
		W.Store->Begin();
		CHECK_EQ(W.Rows(W.Left), (FStrings{"stored, twice", "sent>" + std::to_string(Later)}));
		CHECK_EQ(W.Rows(W.Right), (FStrings{"later>" + std::to_string(Waits), "waits now"}));
		W.Store->Commit();
	});

	Run("storage: what waits goes with the transaction, the savepoint or the batch it was made in", [&]
	{
		FStoreWorld W;
		const FRelSpec Pairs{"left_right_rel", "left_id", "right_id"};
		W.Store->EnsureRelation(Pairs);
		W.Store->Begin();
		W.Add(W.Left, "undone");
		W.Store->Rollback();
		W.Store->Begin();
		const st_id Kept = W.Add(W.Left, "kept"), Other = W.Add(W.Right, "other");
		W.Store->Savepoint("here");
		W.Add(W.Left, "taken back");
		W.Store->RelAdd(Pairs, Kept, {Other}, true);
		W.Store->RollbackTo("here");
		W.Store->Release("here");
		W.Store->Commit();
		W.Store->Begin();
		CHECK_EQ(W.Rows(W.Left), FStrings{"kept"});
		CHECK(W.Store->RelRead(Pairs, {Kept}).empty());
		if (OnPostgres())
		{ // a batch that is given up drops what still waits; in memory nothing waits, and the savepoint around it does that
			W.Store->BeginBatch();
			const st_id Dropped = W.Add(W.Left, "dropped");
			W.Store->RelAdd(Pairs, Kept, {Other});
			W.Store->EndBatch(false);
			W.Add(W.Right, "after");
			W.Store->UpdateRows(W.Left, {"name"}, {Dropped}, {{FVal::OfStr("not there")}});
			CHECK_EQ(W.Rows(W.Left), FStrings{"kept"});
			CHECK(W.Store->RelRead(Pairs, {Kept}).empty());
			CHECK_ERROR("ending a savepoint", W.Store->Release("nowhere"));
			W.Store->Rollback();
			W.Store->Begin();
		}
		W.Store->Commit();
	});

	Run("transactions: an environment lent another's works inside it, on what waited there, and what it did is read afterwards", [&]
	{
		Begin({});
		auto Handle = Host::NewEnv();
		Strata::FEnv Env(Handle.get());
		Core::FEnv* Mine = Core::Owner(Env.Raw());
		// A role's full name is worked out from its name and stored: until then it waits where the name was written.
		const FRecordset One = Base::Create(Env["res.groups"], Env.Vals({{"name", "first"}}));
		Base::Write(One, Env.Vals({{"name", "second"}})); // waits in this environment
		{
			Core::FEnv Other(Mine->Db);
			const Strata::FEnv Theirs(&Other.Abi);
			Core::Lend(*Mine, Other, [&]
			{
				const FRecordset Found = Base::Search(Theirs["res.groups"], FDomain{{"full_name", ST_EQ, "second"}});
				CHECK(Found.Num() == 1 && Found.Id() == One.Id());
				Base::Write(Found, Theirs.Vals({{"name", "third"}})); // waits in the other one
			});
		}
		CHECK_EQ(std::string(One.Get("name").AsStr()), std::string("third"));
		CHECK_EQ(Base::Search(Env["res.groups"], FDomain{{"full_name", ST_EQ, "third"}}).Num(), 1u);
		Env.Rollback();
		CHECK(One.Exists().IsEmpty()); // one transaction: the lender's
	});

	Run("storage: links that wait go into their own tables, each way round", [&]
	{
		FStoreWorld W;
		const FRelSpec Pairs{"left_right_rel", "left_id", "right_id"}, Others{"left_friend_rel", "left_id", "right_id"}, Back{"left_right_rel", "right_id", "left_id"};
		W.Store->EnsureRelation(Pairs);
		W.Store->EnsureRelation(Others);
		W.Store->Begin();
		W.Store->BeginBatch();
		const st_id A = W.Add(W.Left, "a"), B = W.Add(W.Right, "b"), C = W.Add(W.Right, "c");
		W.Store->RelAdd(Pairs, A, {B}, true);
		W.Store->RelAdd(Others, A, {C}, true);
		W.Store->RelAdd(Back, C, {A}, true); // the same table, from the other side
		W.Store->RelAdd(Pairs, A, {B});      // a link there is already
		W.Store->EndBatch(true);
		CHECK(W.Store->RelRead(Pairs, {A}) == (FIdPairs{{A, B}, {A, C}}));
		CHECK(W.Store->RelRead(Others, {A}) == (FIdPairs{{A, C}}));
		CHECK(W.Store->RelRead(Back, {C}) == (FIdPairs{{C, A}}));
		W.Store->Commit();
	});

	Run("storage: ids rise in the order rows are made, waiting or not, and over two connections", [&]
	{
		FStoreWorld W;
		const std::unique_ptr<IStore> Second = W.Store->Connect();
		const auto Make = [&](IStore& By, bool bSure)
		{ return By.Insert(W.Left, FStoreWorld::Row("row"), bSure ? W.Sure : IStore::FInsertHint{}); };
		std::vector<st_id> Made;
		for (const bool bKeep : {true, false})
		{ // ids taken ahead are not kept for the next transaction, however this one ends
			W.Store->Begin();
			Made.push_back(Make(*W.Store, false)); // nothing was taken ahead yet
			Made.push_back(Make(*W.Store, true));
			Made.push_back(Make(*W.Store, false));
			Made.push_back(Make(*W.Store, true));
			bKeep ? W.Store->Commit() : W.Store->Rollback();
			Second->Begin();
			Made.push_back(Make(*Second, true));
			Second->Commit();
		}
		W.Store->Begin();
		Made.push_back(Make(*W.Store, true));
		W.Store->Commit();
		CHECK(std::adjacent_find(Made.begin(), Made.end(), std::greater_equal<>()) == Made.end());
	});

	Run("storage: a rule is kept whichever way a row comes, says what it says now, and goes when it is no longer asked for", [&]
	{
		FStoreWorld W;
		FStoreTerm Big;
		Big.Column = "size";
		Big.Op = ST_GT;
		Big.Value = FVal::OfInt(10);
		FStoreTerm Small = Big;
		Small.Op = ST_LT;
		const auto Put = [&](int64_t Size)
		{
			W.Store->Begin();
			std::string Said;
			try
			{
				W.Store->Insert(W.Left, {{"size", FVal::OfInt(Size)}, {"name", FVal::OfStr("n" + std::to_string(Size))}});
				W.Store->Commit();
			}
			catch (const std::exception& Wrong)
			{
				Said = Wrong.what();
				W.Store->Rollback();
			}
			return Said;
		};
		W.Store->EnsureConstraints(W.Left, {{"t_size", {}, {Big}}, {"t_name", {"name"}, {}}});
		CHECK_EQ(Put(20), std::string());
		CHECK(Has(Put(5), "\"t_size\""));
		CHECK(Has(Put(20), "\"t_name\""));
		W.Store->EnsureConstraints(W.Left, {{"t_name", {"name"}, {}}});
		W.Store->Begin();
		W.Store->Remove(W.Left, W.Store->Search(W.Left, {}, {}));
		W.Store->Commit();
		CHECK_EQ(Put(5), std::string());
		W.Store->EnsureConstraints(W.Left, {{"t_size", {}, {Small}}, {"t_name", {"name"}, {}}});
		CHECK(Has(Put(20), "\"t_size\""));
		W.Store->EnsureConstraints(W.Left, {{"t_size", {}, {Small}}, {"t_name", {"size"}, {}}}); // the same names, the second says something else
		CHECK_EQ(Put(6), std::string());
		CHECK(Has(Put(6), "\"t_name\""));

		// Many rows at once are refused as one is, few and many.
		for (const int Count : {2, 300})
		{
			W.Store->Begin();
			CHECK_ERROR("\"t_name\"", [&]
			{
				W.Store->BeginBatch();
				for (int At = 0; At < Count; ++At)
				{
					W.Store->Insert(W.Left, {{"size", FVal::OfInt(8)}}, W.Sure);
				}
				W.Store->EndBatch(true);
			}());
			W.Store->Rollback();
		}
	});

	Run("storage: one row that is not sure is refused where it is made, and a link between tables can be let go of", [&]
	{
		FStoreWorld W;
		if (!OnPostgres())
		{ // in memory the framework alone looks after links
			W.Store->DropReference(W.Left, "other_id");
			CHECK_EQ(W.Store->Count(W.Left, {}), 0);
			return;
		}
		W.Store->Begin();
		CHECK_ERROR("left_row_other_id_fkey", W.Store->Insert(W.Left, FStoreWorld::Row("lost", 987654)));
		W.Store->Rollback();
		W.Store->DropReference(W.Left, "other_id");
		W.Store->DropReference(W.Left, "other_id"); // there is none any more
		W.Store->Begin();
		W.Store->Insert(W.Left, FStoreWorld::Row("lost", 987654));
		W.Store->Commit();
		W.Store->Begin();
		CHECK_EQ(W.Rows(W.Left), FStrings{"lost>987654"});
		W.Store->Commit();
	});
});
