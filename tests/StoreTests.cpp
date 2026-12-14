// The storage by itself, below models and rights: rows that wait to be sent together, and links, rules
// and ids around them. Each test asks the same of both storages.
#include "Harness.h"

#ifdef STRATA_HAVE_POSTGRES
#	include "PostgresQuery.h"
#endif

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
				Store->EnsureTable(Table, {{"name", ST_F_CHAR, false, -1, {}}, {"other_id", ST_F_MANY2ONE, false, -1, {}}, {"size", ST_F_INT, false, -1, {}}});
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
} // namespace

static const FArea GArea("storage", {}, []
{
	Run("storage: rows that wait go out in an order that keeps every link, each to its own table", [&]
	{
		FStoreWorld World;
		World.Store->Begin();
		World.Store->BeginBatch();
		const st_id A = World.Add(World.Left, "a");
		const st_id B = World.Add(World.Right, "b");
		const st_id C = World.Add(World.Left, "c", B); // links to what came after the first of its table
		const st_id D = World.Add(World.Right, "d", C);
		// Of the same table and other columns; and one that says nothing at all.
		const st_id E = World.Store->Insert(World.Left, {{"size", FVal::OfInt(7)}}, World.Sure);
		const st_id F = World.Store->Insert(World.Left, {}, World.Sure);
		World.Store->EndBatch(true);
		World.Store->Commit();
		World.Store->Begin();
		CHECK_EQ(World.Rows(World.Left), (FStrings{"a", "c>" + std::to_string(B), "", ""}));
		CHECK_EQ(World.Rows(World.Right), (FStrings{"b", "d>" + std::to_string(C)}));
		CHECK(A < C && C < E && E < F && B < D);
		CHECK_EQ(World.Store->Read(World.Left, {E}, {"size"})[0][0].IntValue, 7);
		World.Store->Commit();
	});

	Run("storage: a row that waits is changed where it waits, with those that are stored already beside it", [&]
	{
		FStoreWorld World;
		World.Store->Begin();
		const st_id Stored = World.Add(World.Left, "stored");
		World.Store->Commit();
		World.Store->Begin();
		const auto Set = [&](const char* Table, const std::vector<std::string>& Columns, const std::vector<st_id>& Ids, const std::vector<std::vector<FVal>>& Rows)
		{ World.Store->UpdateRows(Table, Columns, Ids, Rows); };
		const st_id Waits = World.Add(World.Left, "waits"), Later = World.Add(World.Right, "later");
		Set(World.Left, {"name"}, {Stored, Waits}, {{FVal::OfStr("stored, changed")}, {FVal::OfStr("waits, changed")}});
		Set(World.Left, {"name"}, {Stored}, {{FVal::OfStr("stored, twice")}});                        // others of its table still wait
		Set(World.Left, {"other_id", "size"}, {Waits}, {{FStoreWorld::Link(Later), FVal::OfInt(3)}}); // linked to a row that goes out after it
		Set(World.Right, {"other_id"}, {Later}, {{FStoreWorld::Link(Waits)}});
		CHECK_EQ(World.Rows(World.Left), (FStrings{"stored, twice", "waits, changed>" + std::to_string(Later)}));
		CHECK_EQ(World.Rows(World.Right), (FStrings{"later>" + std::to_string(Waits)}));

		// What was sent is changed in the database, while rows of another table wait in the same place.
		World.Add(World.Right, "waits now");
		Set(World.Left, {"name"}, {Waits}, {{FVal::OfStr("sent")}});
		World.Store->Commit();
		World.Store->Begin();
		CHECK_EQ(World.Rows(World.Left), (FStrings{"stored, twice", "sent>" + std::to_string(Later)}));
		CHECK_EQ(World.Rows(World.Right), (FStrings{"later>" + std::to_string(Waits), "waits now"}));
		World.Store->Commit();
	});

	Run("storage: a row that waits is linked to one that goes out after it, to one before it and to one that is stored already", [&]
	{
		FStoreWorld World;
		World.Store->Begin();
		const st_id First = World.Add(World.Left, "first"), Second = World.Add(World.Right, "second");
		World.Store->UpdateRows(World.Left, {"other_id"}, {First}, {{FStoreWorld::Link(Second)}});
		const st_id Third = World.Add(World.Left, "third"), Fourth = World.Add(World.Right, "fourth"), Fifth = World.Add(World.Left, "fifth");
		World.Store->UpdateRows(World.Right, {"other_id"}, {Fourth}, {{FStoreWorld::Link(Third)}});
		World.Store->UpdateRows(World.Left, {"other_id"}, {Fifth}, {{FStoreWorld::Link(Second)}});
		World.Store->Commit();
		World.Store->Begin();
		CHECK_EQ(World.Rows(World.Left), (FStrings{"first>" + std::to_string(Second), "third", "fifth>" + std::to_string(Second)}));
		CHECK_EQ(World.Rows(World.Right), (FStrings{"second", "fourth>" + std::to_string(Third)}));
		World.Store->Commit();
	});

	Run("storage: a column takes the values of the one it was called before, the latest name first", [&]
	{
		FStoreWorld World;
		World.Store->Begin();
		const st_id A = World.Store->Insert(World.Left, {{"name", FVal::OfStr("late")}, {"size", FVal::OfInt(4)}}, {});
		World.Store->Commit();
		const auto Named = [](const char* Name, uint32_t Type, std::vector<std::string> Formerly)
		{ return FColumnSpec{Name, Type, false, -1, std::move(Formerly)}; };
		World.Store->EnsureTable(World.Left, {Named("older", ST_F_CHAR, {})});
		World.Store->Begin();
		World.Store->Update(World.Left, {A}, {{"older", FVal::OfStr("early")}});
		World.Store->Commit();
		const std::vector<FMovedColumn> Moved = World.Store->EnsureTable(World.Left, {Named("title", ST_F_CHAR, {"name", "older"}), Named("other", ST_F_CHAR, {"never"})});
		CHECK(Moved.size() == 1 && Moved[0].From == "name" && Moved[0].To == "title" && Moved[0].Table == World.Left);
		World.Store->Begin();
		CHECK_EQ(World.Store->Read(World.Left, {A}, {"title"})[0][0].StringValue, std::string("late"));
		World.Store->Commit();
		if (OnPostgres())
		{
			CHECK_ERROR("a renamed field keeps its type", World.Store->EnsureTable(World.Left, {Named("length", ST_F_CHAR, {"size"})}));
		}
	});

	Run("storage: what waits goes with the transaction, the savepoint or the batch it was made in", [&]
	{
		FStoreWorld World;
		const FRelSpec Pairs{"left_right_rel", "left_id", "right_id"};
		World.Store->EnsureRelation(Pairs);
		World.Store->Begin();
		World.Add(World.Left, "undone");
		World.Store->Rollback();
		World.Store->Begin();
		const st_id Kept = World.Add(World.Left, "kept"), Other = World.Add(World.Right, "other");
		World.Store->Savepoint("here");
		World.Add(World.Left, "taken back");
		World.Store->RelAdd(Pairs, Kept, {Other}, true);
		World.Store->RollbackTo("here");
		World.Store->Release("here");
		World.Store->Commit();
		World.Store->Begin();
		CHECK_EQ(World.Rows(World.Left), FStrings{"kept"});
		CHECK(World.Store->RelRead(Pairs, {Kept}).empty());
		if (OnPostgres())
		{ // a batch that is given up drops what still waits; in memory nothing waits, and the savepoint around it does that
			World.Store->BeginBatch();
			const st_id Dropped = World.Add(World.Left, "dropped");
			World.Store->RelAdd(Pairs, Kept, {Other});
			World.Store->EndBatch(false);
			World.Add(World.Right, "after");
			World.Store->UpdateRows(World.Left, {"name"}, {Dropped}, {{FVal::OfStr("not there")}});
			CHECK_EQ(World.Rows(World.Left), FStrings{"kept"});
			CHECK(World.Store->RelRead(Pairs, {Kept}).empty());
			CHECK_ERROR("ending a savepoint", World.Store->Release("nowhere"));
			World.Store->Rollback();
			World.Store->Begin();
		}
		World.Store->Commit();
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
			Core::FEnv Other(Mine->OwningDatabase);
			const Strata::FEnv Theirs(&Other.Abi);
			Core::WorkInTransactionOf(*Mine, Other, [&]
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
		FStoreWorld World;
		const FRelSpec Pairs{"left_right_rel", "left_id", "right_id"}, Others{"left_friend_rel", "left_id", "right_id"}, Back{"left_right_rel", "right_id", "left_id"};
		World.Store->EnsureRelation(Pairs);
		World.Store->EnsureRelation(Others);
		World.Store->Begin();
		World.Store->BeginBatch();
		const st_id A = World.Add(World.Left, "a"), B = World.Add(World.Right, "b"), C = World.Add(World.Right, "c");
		World.Store->RelAdd(Pairs, A, {B}, true);
		World.Store->RelAdd(Others, A, {C}, true);
		World.Store->RelAdd(Back, C, {A}, true); // the same table, from the other side
		World.Store->RelAdd(Pairs, A, {B});      // a link there is already
		World.Store->EndBatch(true);
		CHECK(World.Store->RelRead(Pairs, {A}) == (FIdPairs{{A, B}, {A, C}}));
		CHECK(World.Store->RelRead(Others, {A}) == (FIdPairs{{A, C}}));
		CHECK(World.Store->RelRead(Back, {C}) == (FIdPairs{{C, A}}));
		World.Store->Commit();
	});

#ifdef STRATA_HAVE_POSTGRES
	Run("storage: the statements a connection keeps prepared come to an end, however many different ones are asked", [&]
	{
		FPreparedStatements Kept;
		CHECK(!Kept.Find("SELECT 1") && !Kept.IsFull());
		for (size_t Index = 0; Index < FPreparedStatements::Most; ++Index)
		{
			CHECK(!Kept.IsFull());
			const std::string Name = Kept.NextName();
			CHECK_EQ(Kept.Add("SELECT " + std::to_string(Index)), Name);
		}
		CHECK(Kept.IsFull() && *Kept.Find("SELECT 0") != *Kept.Find("SELECT 1"));
		Kept.Clear();
		CHECK(!Kept.IsFull() && !Kept.Find("SELECT 0"));
		Kept.Add(std::string(FPreparedStatements::MostText - 1, 'x')); // a few very long ones are as many
		CHECK(!Kept.IsFull());
		Kept.Add("y");
		CHECK(Kept.IsFull());
		Kept.Clear();
		CHECK(!Kept.IsFull());
	});
#endif

	Run("storage: a search is answered the same after hundreds of different ones", [&]
	{
		FStoreWorld World;
		World.Store->Begin();
		const st_id A = World.Add(World.Left, "a"), B = World.Add(World.Left, "b");
		int Wrong = 0;
		for (uint32_t Limit = 1; Limit <= 1100; ++Limit)
		{
			FStorePage Page;
			Page.Limit = Limit;
			Wrong += World.Store->Search(World.Left, {}, Page) != (Limit == 1 ? std::vector<st_id>{A} : std::vector<st_id>{A, B});
		}
		CHECK_EQ(Wrong, 0);
		World.Store->Commit();
	});

	Run("storage: ids rise in the order rows are made, waiting or not, and over two connections", [&]
	{
		FStoreWorld World;
		const std::unique_ptr<IStore> Second = World.Store->Connect();
		const auto Make = [&](IStore& By, bool bSure)
		{ return By.Insert(World.Left, FStoreWorld::Row("row"), bSure ? World.Sure : IStore::FInsertHint{}); };
		std::vector<st_id> Made;
		for (const bool bKeep : {true, false})
		{ // ids taken ahead are not kept for the next transaction, however this one ends
			World.Store->Begin();
			Made.push_back(Make(*World.Store, false)); // nothing was taken ahead yet
			Made.push_back(Make(*World.Store, true));
			Made.push_back(Make(*World.Store, false));
			Made.push_back(Make(*World.Store, true));
			bKeep ? World.Store->Commit() : World.Store->Rollback();
			Second->Begin();
			Made.push_back(Make(*Second, true));
			Second->Commit();
		}
		World.Store->Begin();
		Made.push_back(Make(*World.Store, true));
		World.Store->Commit();
		CHECK(std::adjacent_find(Made.begin(), Made.end(), std::greater_equal<>()) == Made.end());
	});

	Run("storage: a transaction that makes one row uses up a few ids, however many such there were before it", [&]
	{
		FStoreWorld World;
		std::vector<st_id> Made;
		for (int Count = 0; Count < 12; ++Count)
		{
			World.Store->Begin();
			Made.push_back(World.Add(World.Left, "row"));
			World.Store->Commit();
		}
		CHECK(Made.back() > Made.front() && Made.back() - Made.front() < 200);
	});

	Run("storage: a rule is kept whichever way a row comes, says what it says now, and goes when it is no longer asked for", [&]
	{
		FStoreWorld World;
		FStoreTerm Big;
		Big.Column = "size";
		Big.OperatorCode = ST_GT;
		Big.Value = FVal::OfInt(10);
		FStoreTerm Small = Big;
		Small.OperatorCode = ST_LT;
		const auto Put = [&](int64_t Size)
		{
			World.Store->Begin();
			std::string Said;
			try
			{
				World.Store->Insert(World.Left, {{"size", FVal::OfInt(Size)}, {"name", FVal::OfStr("n" + std::to_string(Size))}});
				World.Store->Commit();
			}
			catch (const std::exception& Wrong)
			{
				Said = Wrong.what();
				World.Store->Rollback();
			}
			return Said;
		};
		World.Store->EnsureConstraints(World.Left, {{"t_size", {}, {Big}}, {"t_name", {"name"}, {}}});
		CHECK_EQ(Put(20), std::string());
		CHECK(Has(Put(5), "\"t_size\""));
		CHECK(Has(Put(20), "\"t_name\""));
		World.Store->EnsureConstraints(World.Left, {{"t_name", {"name"}, {}}});
		World.Store->Begin();
		World.Store->Remove(World.Left, World.Store->Search(World.Left, {}, {}));
		World.Store->Commit();
		CHECK_EQ(Put(5), std::string());
		World.Store->EnsureConstraints(World.Left, {{"t_size", {}, {Small}}, {"t_name", {"name"}, {}}});
		CHECK(Has(Put(20), "\"t_size\""));
		World.Store->EnsureConstraints(World.Left, {{"t_size", {}, {Small}}, {"t_name", {"size"}, {}}}); // the same names, the second says something else
		CHECK_EQ(Put(6), std::string());
		CHECK(Has(Put(6), "\"t_name\""));

		// Many rows at once are refused as one is, few and many.
		for (const int Count : {2, 300})
		{
			World.Store->Begin();
			CHECK_ERROR("\"t_name\"", [&]
			{
				World.Store->BeginBatch();
				for (int At = 0; At < Count; ++At)
				{
					World.Store->Insert(World.Left, {{"size", FVal::OfInt(8)}}, World.Sure);
				}
				World.Store->EndBatch(true);
			}());
			World.Store->Rollback();
		}

		// A rule may list the values there can be, and those there cannot.
		FStoreTerm Listed, Spared;
		Listed.Column = Spared.Column = "size";
		Listed.OperatorCode = ST_IN;
		Listed.Ids = {5, 6, 7, 8};
		Spared.OperatorCode = ST_NOT_IN;
		Spared.Ids = {8};
		World.Store->EnsureConstraints(World.Left, {{"t_listed", {}, {Listed, Spared}}});
		CHECK_EQ(Put(7), std::string());
		CHECK(Has(Put(8), "\"t_listed\""));
		CHECK(Has(Put(9), "\"t_listed\""));

		if (OnPostgres())
		{ // a rule somebody else made stays, though nobody here asks for it, until one of ours has its name
			RunByHand(World.Where, "ALTER TABLE left_row ADD CONSTRAINT by_hand CHECK (size <> 4)");
			World.Store->EnsureConstraints(World.Left, {});
			CHECK_EQ(Put(8), std::string());
			CHECK(Has(Put(4), "\"by_hand\""));
			World.Store->EnsureConstraints(World.Left, {{"by_hand", {}, {Small}}});
			CHECK_EQ(Put(4), std::string());
			CHECK(Has(Put(20), "\"by_hand\""));
			// One that says the same already is left alone: making it again would wait for whoever works on the table, for good.
			const std::unique_ptr<IStore> Other = World.Store->Connect();
			Other->Begin();
			Other->Insert(World.Left, FStoreWorld::Row("being made"));
			World.Store->EnsureConstraints(World.Left, {{"by_hand", {}, {Small}}});
			Other->Commit();
		}
	});

	Run("storage: rows that wait in a transaction something went wrong in are refused with the database's reason, few and many", [&]
	{
		if (!OnPostgres())
		{
			return Skip("in memory no row waits, and nothing that goes wrong ends a transaction");
		}
		FStoreWorld World;
		World.Store->Begin();
		World.Add(World.Left, "stored");
		World.Store->Commit();
		for (const int Count : {2, 300})
		{ // the many go another way (COPY), whose own complaint that it never began would hide the reason
			World.Store->Begin();
			World.Store->BeginBatch();
			for (int At = 0; At < Count; ++At)
			{
				World.Add(World.Left, "waits");
			}
			CHECK_ERROR("ending a savepoint", World.Store->Release("nowhere"));
			std::string Said;
			try
			{
				World.Store->EndBatch(true);
			}
			catch (const Strata::FError& Wrong)
			{
				Said = Wrong.what();
			}
			CHECK(Has(Said, "inserting records") && !Has(Said, "COPY"));
			World.Store->Rollback();
		}
		World.Store->Begin();
		CHECK_EQ(World.Rows(World.Left), FStrings{"stored"});
		World.Store->Commit();
	});

	Run("storage: every committed change of a watched table is noted, whoever makes it; of another column, or taken back, it is not", [&]
	{
		FStoreWorld World;
		World.Store->EnsureWatched({{World.Left, {"name"}}, {World.Right, {}}});
		if (!OnPostgres())
		{ // in memory there is nobody else to hear of
			CHECK(World.Store->ChangesNoted().empty());
			return;
		}
		const std::unique_ptr<IStore> Other = World.Store->Connect();
		const std::unique_ptr<IStore> Third = World.Store->Connect();
		// What a transaction that begins now is told.
		const auto Told = [&]
		{
			Third->Begin();
			const std::string Text = Third->ChangesNoted();
			Third->Commit();
			return Text;
		};
		std::string Last = Told();
		// Whether what the other connection does is heard of on a third.
		const auto Noted = [&](const std::function<void()>& Change)
		{
			Other->Begin();
			Change();
			CHECK_EQ(Told(), Last); // not before it is committed
			Other->Commit();
			const std::string Now = Told();
			const bool bHeard = Now != Last;
			Last = Now;
			return bHeard;
		};
		st_id A = 0, B = 0;
		CHECK(Noted([&]
		{ A = Other->Insert(World.Left, FStoreWorld::Row("a")); }));
		CHECK(Noted([&]
		{ B = Other->Insert(World.Right, FStoreWorld::Row("b")); }));
		CHECK(Noted([&]
		{ Other->Update(World.Left, {A}, {{"name", FVal::OfStr("c")}}); }));
		CHECK(!Noted([&]
		{ Other->Update(World.Left, {A}, {{"size", FVal::OfInt(3)}}); }));
		CHECK(Noted([&]
		{ Other->Update(World.Right, {B}, {{"size", FVal::OfInt(3)}}); }));
		// Two at once: both are heard of, each as it is committed, and neither waits for the other.
		World.Store->Begin();
		World.Store->Update(World.Left, {A}, {{"name", FVal::OfStr("d")}});
		CHECK(Noted([&]
		{ Other->Update(World.Right, {B}, {{"name", FVal::OfStr("e")}}); }));
		World.Store->Commit();
		CHECK(Told() != Last);
		Last = Told();
		CHECK(Noted([&]
		{ Other->Remove(World.Left, {A}); }));
		// What is watched may change: the same again leaves it, other columns take the place of the ones before.
		Other->Begin();
		Other->Insert(World.Right, FStoreWorld::Row("being made"));
		Other->Insert(World.Left, FStoreWorld::Row("being made")); // having either noted anew would wait for this to end, for good
		World.Store->EnsureWatched({{World.Left, {"name"}}, {World.Right, {}}});
		Other->Commit();
		Last = Told();
		World.Store->EnsureWatched({{World.Left, {"size"}}});
		CHECK(Noted([&]
		{ A = Other->Insert(World.Left, FStoreWorld::Row("f")); }));
		CHECK(!Noted([&]
		{ Other->Update(World.Left, {A}, {{"name", FVal::OfStr("g")}}); }));
		CHECK(Noted([&]
		{ Other->Update(World.Left, {A}, {{"size", FVal::OfInt(4)}}); }));
	});

	Run("storage: one row that is not sure is refused where it is made, and a link between tables can be let go of", [&]
	{
		FStoreWorld World;
		if (!OnPostgres())
		{ // in memory the framework alone looks after links
			World.Store->DropReference(World.Left, "other_id");
			CHECK_EQ(World.Store->Count(World.Left, {}), 0);
			return;
		}
		World.Store->Begin();
		CHECK_ERROR("left_row_other_id_fkey", World.Store->Insert(World.Left, FStoreWorld::Row("lost", 987654)));
		World.Store->Rollback();
		World.Store->DropReference(World.Left, "other_id");
		World.Store->DropReference(World.Left, "other_id"); // there is none any more
		World.Store->Begin();
		World.Store->Insert(World.Left, FStoreWorld::Row("lost", 987654));
		World.Store->Commit();
		World.Store->Begin();
		CHECK_EQ(World.Rows(World.Left), FStrings{"lost>987654"});
		World.Store->Commit();
	});
});
