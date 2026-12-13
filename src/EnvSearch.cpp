// The base model's search: a domain turned into what the storage is asked.
#include "Core.h"

#include "EnvParts.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <optional>
#include <random>

namespace Strata::Core
{

	namespace
	{

		std::vector<st_id> IdList(const std::string& Where, const st_value& Value)
		{
			std::vector<st_id> Ids;
			if (Value.type == ST_IDS)
			{
				Ids.assign(Value.u.ids, Value.u.ids + Value.len);
			}
			else if (Value.type == ST_INT || Value.type == ST_REF)
			{
				Ids.push_back(Value.u.i);
			}
			else if (Value.type != ST_NULL)
			{
				throw FError("searching on " + Where + " takes a record id or a list of them");
			}
			return Ids;
		}

		// The environment a search is being prepared for; none while a rule is.
		thread_local FEnv* GSearching = nullptr;

		// The given records with all those below them (child_of) or above them
		// (parent_of) in the tree that the model's "parent_id" makes.
		std::vector<st_id> TreeIds(FModelClass* Tree, uint32_t Op, const std::string& Where, const st_value& Value)
		{
			static const st_name ParentName = MakePermanentName("parent_id");
			FEnv* Env = GSearching;
			if (!Env)
			{
				throw FError("child_of and parent_of cannot be used in a rule");
			}
			const int Parent = Tree->Find(ParentName);
			if (Parent < 0 || Tree->Fields[static_cast<size_t>(Parent)].Type != ST_F_MANY2ONE || Tree->Fields[static_cast<size_t>(Parent)].Co != Tree || !Tree->Fields[static_cast<size_t>(Parent)].Stored() || Tree->Fields[static_cast<size_t>(Parent)].bInherited)
			{
				throw FError("model '" + Tree->NameS + "' has no 'parent_id' that makes a tree of its records, so child_of and parent_of cannot be used on it");
			}
			std::vector<st_id> All = IdList(Where, Value);
			std::unordered_set<st_id> Seen(All.begin(), All.end());
			std::vector<st_id> Frontier = All;
			FCache* Cache = Env->Cache(Tree);
			while (!Frontier.empty())
			{
				std::vector<st_id> Next;
				if (Op == ST_CHILD_OF)
				{
					FStoreTerm Below;
					Below.Column = Tree->Fields[static_cast<size_t>(Parent)].Column;
					Below.Op = ST_IN;
					Below.Ids = Frontier;
					// access: none, the whole tree is walked; the search the ids go into is narrowed by the rules
					Next = Env->Store().Search(Tree->Table, {Below}, FStorePage{});
				}
				else
				{
					for (st_id Id : Frontier)
					{
						st_value Above{};
						if (!CellGet(Env, Cache, Cache->Row(Id), static_cast<uint32_t>(Parent), &Above))
						{
							Env->Abi.error = 0; // no such record: it has nothing above it
							continue;
						}
						if (Above.type == ST_REF)
						{
							Next.push_back(Above.u.i);
						}
					}
				}
				Frontier.clear();
				for (st_id Id : Next)
				{
					if (Seen.insert(Id).second)
					{
						Frontier.push_back(Id);
						All.push_back(Id);
					}
				}
			}
			return All;
		}

		// The order and slice a search asks for. Without an order the model's own
		// applies; records that tie always come in id order, so pages never overlap.
		FStorePage SearchPage(FModelClass* Model, const st_domain& Domain)
		{
			FStorePage Page;
			Page.Limit = Domain.limit;
			Page.Offset = Domain.offset;
			if (Domain.norder)
			{
				for (uint32_t Index = 0; Index < Domain.norder; ++Index)
				{
					Page.Order.push_back({OrderColumn(Model, Domain.order[Index].field), Domain.order[Index].desc != 0});
				}
			}
			else
			{
				Page.Order = Model->Order;
			}
			for (const FStoreOrder& Key : Page.Order)
			{
				if (Key.Column == "id")
				{
					return Page;
				}
			}
			Page.Order.push_back({"id", false});
			return Page;
		}

	} // namespace

	// Turns one search condition on `Model` into what the store understands. `Path` is a
	// field name, "id", or a walk through relational fields ("line_ids.price").
	FStoreTerm SearchTerm(FModelClass* Model, std::string_view Path, uint32_t Op, const st_value& Value)
	{
		const size_t Dot = Path.find('.');
		const std::string Head(Path.substr(0, Dot));
		const std::string_view Rest = Dot == std::string_view::npos ? std::string_view() : Path.substr(Dot + 1);
		const std::string Where = "'" + Model->NameS + "." + Head + "'";
		const bool bLists = Op == ST_IN || Op == ST_NOT_IN;
		FStoreTerm Term;
		Term.Op = Op;

		if (Head == "id")
		{
			if (!Rest.empty())
			{
				throw FError("'id' is a record's own number, not a link to other records");
			}
			Term.Column = "id";
			if (Op == ST_CHILD_OF || Op == ST_PARENT_OF)
			{
				Term.Op = ST_IN;
				Term.Ids = TreeIds(Model, Op, Where, Value);
				return Term;
			}
			if (bLists)
			{
				Term.Ids = IdList(Where, Value);
			}
			else
			{
				if (Value.type != ST_INT && Value.type != ST_REF && Value.type != ST_NULL)
				{
					throw FError("searching on 'id' takes a record id");
				}
				Term.Value = FVal::From(Value);
				if (Term.Value.Type == ST_REF)
				{
					Term.Value.Type = ST_INT;
				}
			}
			return Term;
		}
		const int Fi = Model->Find(FindPermanentName(Head));
		if (Fi < 0)
		{
			throw FError(NoSuchField(Model, Head));
		}
		const FField& Field = Model->Fields[static_cast<size_t>(Fi)];
		if (GSearching)
		{ // a search by a field kept from the user would tell what it holds, a guess at a time
			RequireShown(GSearching, Model, Field);
		}

		if (Field.bInherited)
		{ // kept on the delegated parent record: the condition applies there
			FModelClass* Pm = Model->Reg->Get(Field.ParentModel);
			Term.Link = std::make_shared<FStoreLink>();
			Term.Link->Kind = FStoreLink::Parent;
			Term.Link->Table = Pm->Table;
			Term.Link->Column = Model->Fields[static_cast<size_t>(Model->Find(Field.ViaLink))].Column;
			Term.Link->Terms.push_back(SearchTerm(Pm, Path, Op, Value));
			return Term;
		}

		if (Field.Computed() && !Field.Stored())
		{
			throw FError("searching on " + Where + " is not supported: it is not stored (declare it with .stored() to search on it)");
		}
		if (Rest.empty() && (Op == ST_CHILD_OF || Op == ST_PARENT_OF))
		{
			if (Field.Type != ST_F_MANY2ONE || !Field.Co || !Field.Stored())
			{
				throw FError(Where + " is not a stored link to one record, so child_of and parent_of cannot be used on it");
			}
			Term.Column = Field.Column;
			Term.Op = ST_IN;
			Term.Ids = TreeIds(Field.Co, Op, Where, Value);
			return Term;
		}
		const bool bRelational = Field.Type == ST_F_MANY2ONE || IsMany(Field.Type);
		if (!Rest.empty() && !bRelational)
		{
			throw FError(Where + " does not refer to other records, so '" + std::string(Path) + "' cannot be searched");
		}
		if (bRelational && (!Rest.empty() || IsMany(Field.Type)))
		{
			if (!Field.Co)
			{
				throw FError(Where + " refers to model '" + NameToText(Field.Comodel) + "', which is not installed");
			}
			auto Link = std::make_shared<FStoreLink>();
			Link->Table = Field.Co->Table;
			if (Field.Type == ST_F_MANY2ONE)
			{
				Link->Kind = FStoreLink::Parent;
				Link->Column = Field.Column;
			}
			else if (Field.Type == ST_F_ONE2MANY)
			{
				Link->Kind = FStoreLink::Children;
				Link->Column = Field.Co->Fields[static_cast<size_t>(Field.Co->Find(Field.Inverse))].Column;
			}
			else
			{
				Link->Kind = FStoreLink::Related;
				Link->Rel = Field.RelTable;
				Link->RelMine = Field.RelCol1;
				Link->RelOther = Field.RelCol2;
			}
			if (!Rest.empty())
			{ // "some linked record meets the rest of the path"
				Link->Terms.push_back(SearchTerm(Field.Co, Rest, Op, Value));
			}
			else
			{ // the list itself: compared with record ids, or with null or False for "has none"
				if (Op != ST_EQ && Op != ST_NE && !bLists)
				{
					throw FError(Where + " lists records; search it with =, !=, in or not in");
				}
				const bool bNegative = Op == ST_NE || Op == ST_NOT_IN;
				if (Value.type == ST_NULL || (Value.type == ST_BOOL && !Value.u.i))
				{
					Link->bNegate = !bNegative;
				}
				else
				{
					Link->bNegate = bNegative;
					FStoreTerm In;
					In.Column = "id";
					In.Op = ST_IN;
					In.Ids = IdList(Where, Value);
					Link->Terms.push_back(std::move(In));
				}
			}
			if (FEnv* Env = GSearching; Env && !Env->bSu)
			{ // a user cannot find out about linked records they may not read: those do not count
				RequireRight(Env, Field.Co, ST_PERM_READ);
				for (FStoreTerm& Rule : RuleTerms(Env, Field.Co, ST_PERM_READ))
				{
					Link->Terms.push_back(std::move(Rule));
				}
			}
			Term.Link = std::move(Link);
			return Term;
		}

		if (!Field.Stored())
		{
			throw FError("searching on " + Where + " is not supported: it is not stored" +
			             (Field.Computed() ? " (declare it with .stored() to search on it)" : ""));
		}
		Term.Column = Field.Column;
		if (bLists)
		{
			if (Field.Type != ST_F_INT && Field.Type != ST_F_MANY2ONE)
			{
				throw FError("'in' on " + Where + " is not supported: it works on whole numbers and links");
			}
			Term.Ids = IdList(Where, Value);
		}
		else
		{
			// False stands for "has none", as Odoo writes it, where it is no value of the field's own.
			const bool bOwn = Field.Type == ST_F_BOOL || Field.Type == ST_F_INT || Field.Type == ST_F_FLOAT || Field.Type == ST_F_MONETARY;
			const bool bNone = !bOwn && Value.type == ST_BOOL && !Value.u.i;
			Term.Value = bNone ? FVal{} : Checked(Model, Field, Value);
		}
		return Term;
	}

	// The conditions of a search, as the store understands them: all must hold.
	// An "and", "or" or "not" stands before the conditions it applies to, so the
	// list is read from its end: what each one applies to is then already known.
	std::vector<FStoreTerm> SearchTerms(FEnv* Env, FModelClass* Model, const st_domain& Domain)
	{
		if (Model->bAbstract)
		{
			throw FError("model '" + Model->NameS + "' is abstract and cannot be searched");
		}
		const bool bChecked = Env && !Env->bSu; // a user's search: the right to read, and the record rules
		if (bChecked)
		{
			RequireRight(Env, Model, ST_PERM_READ);
		}
		struct FSearchingFor
		{
			FEnv* Before = GSearching;
			explicit FSearchingFor(FEnv* Env)
			{
				GSearching = Env;
			}
			~FSearchingFor()
			{
				GSearching = Before;
			}
		} SearchingFor(Env);
		struct FEntry
		{
			FStoreTerm Term;
			int Depth = 1;
		};
		std::vector<FEntry> Stack;
		static const st_name ActiveName = MakePermanentName("active"), ActiveTest = MakePermanentName("active_test");
		// Set once the conditions name "active" themselves or ask for archived records; the context can ask too.
		bool bArchivedToo = Model->ActiveSlot < 0 || !Env;
		if (const FVal* Test = Env ? Env->Ctx(ActiveTest) : nullptr; Test && Test->Type == ST_BOOL && !Test->IntValue)
		{
			bArchivedToo = true;
		}
		const auto Pop = [&Stack]()
		{
			if (Stack.empty())
			{
				throw FError("the search conditions are incomplete: an \"and\", \"or\" or \"not\" has nothing after it to apply to");
			}
			FEntry Top = std::move(Stack.back());
			Stack.pop_back();
			return Top;
		};
		for (uint32_t Index = Domain.n; Index-- > 0;)
		{
			const st_term& Term = Domain.terms[Index];
			FEntry Entry;
			if (Term.op == ST_AND || Term.op == ST_OR)
			{
				const FStoreTerm::EGroup Group = Term.op == ST_AND ? FStoreTerm::All : FStoreTerm::Any;
				FEntry First = Pop(), Second = Pop();
				// "a or (b or c)" is one list of three: long lists stay flat however they were written.
				if (Second.Term.Group == Group && (First.Term.Group != Group || Second.Term.Parts.size() > First.Term.Parts.size()))
				{
					std::swap(First, Second);
				}
				if (First.Term.Group == Group)
				{
					Entry = std::move(First);
				}
				else
				{
					Entry.Term.Group = Group;
					Entry.Depth = First.Depth + 1;
					Entry.Term.Parts.push_back(std::move(First.Term));
				}
				if (Second.Term.Group == Group)
				{
					Entry.Depth = std::max(Entry.Depth, Second.Depth);
					for (FStoreTerm& Part : Second.Term.Parts)
					{
						Entry.Term.Parts.push_back(std::move(Part));
					}
				}
				else
				{
					Entry.Depth = std::max(Entry.Depth, Second.Depth + 1);
					Entry.Term.Parts.push_back(std::move(Second.Term));
				}
			}
			else if (Term.op == ST_NOT)
			{
				FEntry Part = Pop();
				Entry.Term.Group = FStoreTerm::Not;
				Entry.Depth = Part.Depth + 1;
				Entry.Term.Parts.push_back(std::move(Part.Term));
			}
			else if (Term.op == ST_TRUE || Term.op == ST_WITH_ARCHIVED)
			{
				Entry.Term.Group = FStoreTerm::All; // every one of no conditions holds
				bArchivedToo = bArchivedToo || Term.op == ST_WITH_ARCHIVED;
			}
			else
			{
				bArchivedToo = bArchivedToo || Term.field == ActiveName;
				Entry.Term = SearchTerm(Model, NameToText(Term.field), Term.op, Term.value);
			}
			if (Entry.Depth > 64)
			{
				throw FError("the search conditions are nested too deeply");
			}
			Stack.push_back(std::move(Entry));
		}
		std::vector<FStoreTerm> Terms;
		for (auto It = Stack.rbegin(); It != Stack.rend(); ++It)
		{
			Terms.push_back(std::move(It->Term));
		}
		if (!bArchivedToo)
		{ // archived records stay out of sight
			FStoreTerm Active;
			Active.Column = Model->Fields[static_cast<size_t>(Model->ActiveSlot)].Column;
			Active.Op = ST_EQ;
			Active.Value.Type = ST_BOOL;
			Active.Value.IntValue = 1;
			Terms.push_back(std::move(Active));
		}
		if (Env && !Model->OffRecords.empty())
		{ // a switched-off app's records stay out of sight, archived or not
			FStoreTerm Off;
			Off.Column = "id";
			Off.Op = ST_NOT_IN;
			Off.Ids = Model->OffRecords;
			Terms.push_back(std::move(Off));
		}
		if (bChecked)
		{
			// speed: the rules are turned into store conditions again at every search; per
			// environment they change only with the user's access or the context's company.
			for (FStoreTerm& Rule : RuleTerms(Env, Model, ST_PERM_READ))
			{
				Terms.push_back(std::move(Rule));
			}
		}
		return Terms;
	}

	st_rs STRATA_CALL BaseSearch(st_call* Call, st_domain Domain) noexcept
	{
		const FEntry Env = Enter(Call->env);
		try
		{
			FCache* Cache = C(Call->self.cache);
			FModelClass* Model = Cache->Cls;
			const std::vector<FStoreTerm> Terms = SearchTerms(Env, Model, Domain);
			for (uint32_t Index = 0; Index < Domain.norder; ++Index)
			{ // the order of the answer would tell it too
				if (const int Fi = Model->Find(Domain.order[Index].field); Fi >= 0)
				{
					RequireShown(Env, Model, Model->Fields[static_cast<size_t>(Fi)], " to order by");
				}
			}
			const FStorePage Page = SearchPage(Model, Domain);
			Flush(Env); // stored computed values that are out of date are settled first
			// access: SearchTerms added the record rules
			std::vector<st_id> Ids = Env->Store().Search(Model->Table, Terms, Page);
			Env->CheckMemory(Ids.size() * (Cache->Cells.size() * (sizeof(st_cell) + 1) + 64));
			const st_rs Found = Browse(Env, Cache, Ids.data(), static_cast<uint32_t>(Ids.size()));
			MarkSeen(Env, Cache, Found);
			return Found;
		}
		catch (const std::exception& Exception)
		{
			Env->Fail(Exception);
		}
		return st_rs{};
	}

	int64_t STRATA_CALL BaseSearchCount(st_call* Call, st_domain Domain) noexcept
	{
		const FEntry Env = Enter(Call->env);
		try
		{
			FModelClass* Model = C(Call->self.cache)->Cls;
			const std::vector<FStoreTerm> Terms = SearchTerms(Env, Model, Domain);
			Flush(Env);
			// access: SearchTerms added the record rules
			return Env->Store().Count(Model->Table, Terms, Domain.limit);
		}
		catch (const std::exception& Exception)
		{
			Env->Fail(Exception);
		}
		return 0;
	}

	st_str STRATA_CALL BaseDisplayName(st_call* Call) noexcept
	{
		const FEntry Env = Enter(Call->env);
		try
		{
			if (Call->self.n == 0)
			{
				return st_str{"", 0};
			}
			FCache* Cache = C(Call->self.cache);
			FModelClass* Model = Cache->Cls;
			if (Model->RecName)
			{
				st_value Value{};
				if (!CellGet(Env, Cache, Call->self.rows[0], static_cast<uint32_t>(Model->Find(Model->RecName)), &Value))
				{
					return st_str{"", 0};
				}
				if (Value.type == ST_STR)
				{
					return st_str{Value.u.s, Value.len};
				}
			}
			const st_blob* Blob = Env->Blob(Model->NameS + "," + std::to_string(Cache->Ids[Call->self.rows[0]]));
			return st_str{Blob->data, Blob->len};
		}
		catch (const std::exception& Exception)
		{
			Env->Fail(Exception);
		}
		return st_str{"", 0};
	}

} // namespace Strata::Core
