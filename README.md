# Strata

Odoo-style runtime model composition in C++. Apps declare models, fields and
methods; the server builds its model classes from the apps that are installed.
Apps are separate libraries that the host mounts at run time. A running server
has exactly one database, with one set of installed apps.

## Layout

| Path | What it is |
| --- | --- |
| `include/Strata/Abi.h` | The whole binary contract between host and app, in plain C |
| `include/Strata/Sdk.h` | Header-only C++ layer app authors write against |
| `include/Strata/Model.h` | Models declared as classes, the way Odoo declares them |
| `include/Strata/Base.h` | Methods every model has: create, write, unlink, search, search_count, display_name |
| `include/Strata/Host.h` | What a program embedding the runtime uses |
| `include/Strata/Server.h` | The remote interface: JSON over HTTP, and JSON-RPC 2.0 |
| `src/` | The host runtime: registry, records, loader, storage, server |
| `third_party/` | cpp-httplib 0.70.0 and nlohmann/json 3.12.0, one header each, used by the server only |
| `apps/` | Sample apps: `contacts`, `sale`, `loyalty` |
| `tests/`, `bench/` | Test suite and benchmark |
| `cmake/StrataApp.cmake` | `strata_add_app()` for building an app |
| `.clang-tidy`, `.clang-format` | The code style, as rules the tools check and apply |

## Build and test

```
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
build/strata_tests
build/strata_bench
python bench/compare_python.py   # the same measurements in Python, for comparison
```

Needs CMake 3.20+ and a C++20 compiler. Targets are Windows and Linux; so far
it has been built and tested on Windows only.

## Write an app

```
build/strata new todo            # creates apps/todo
```

An app is a folder with `app.json` (name, version, dependencies), a five-line
`CMakeLists.txt` and one or more `.cpp` files. A model is a class, declared the
way Odoo declares one:

```cpp
#include <contacts/Contacts.h>   // the contacts app's classes: FResPartner
using namespace Strata;

// class ResPartner(models.Model):
//     _inherit = 'res.partner'
struct FSalePartner : TExtend<FSalePartner, FResPartner>
{
	FFloat CreditLimit = Float("credit_limit").Default(100.0);
	FChar  Email       = Char("email").Required();   // declared again: only what is named here changes

	STRATA_METHOD("greeting", Greeting)              // contacts defines it; this overrides it
	std::string Greeting_Implementation(FSuper Super)
	{
		return Super() + " <" + Email + ">";         // Super(): the version this one replaces
	}
};

// class SaleOrder(models.Model):
//     _name = 'sale.order'
struct FSaleOrder : TModel<FSaleOrder>
{
	static constexpr auto _name = "sale.order";
	static constexpr auto _description = "Sales order";
	static constexpr auto _order = "name";

	FChar                     Name        = Char("name").Required();
	TMany2one<FSalePartner>   PartnerId   = Many2one("partner_id", "res.partner").Required().OnDelete(Restrict);
	FFloat                    Amount      = Float("amount").Default(0.0);
	FSelection                State       = Selection("state", {{"draft", "Draft"}, {"sale", "Confirmed"}}).Default("draft");
	TOne2many<FSaleOrderLine> LineIds     = One2many("line_ids", "sale.order.line", "order_id");
	FFloat                    TotalAmount = Float("total_amount").Compute("_compute_total").Depends({"line_ids.price"}).Store();

	STRATA_METHOD("_compute_total", ComputeTotal)
	void ComputeTotal_Implementation()
	{
		for (FSaleOrder& Order : *this)
		{
			Order.TotalAmount = Order.LineIds.Sum(&FSaleOrderLine::Price);
		}
	}

	STRATA_METHOD("action_confirm", Confirm)
	bool Confirm_Implementation()
	{
		for (FSaleOrder& Order : *this)
		{
			if (Order.Amount > Order.PartnerId->CreditLimit)
			{
				throw FError("order " + Order.Name + " is over the customer's credit limit");
			}
		}
		return Write({{"state", "sale"}});
	}
};

STRATA_APP()
{
	App.Register<FSalePartner, FSaleOrder>();
}
```

| Odoo | Strata |
| --- | --- |
| `class SaleOrder(models.Model):` | `struct FSaleOrder : TModel<FSaleOrder>` |
| `_name`, `_description`, `_order`, `_rec_name`, `_table` | the same names: `static constexpr auto _name = "sale.order";` |
| `_inherit = 'res.partner'` | `struct FSalePartner : TExtend<FSalePartner, FResPartner>` with the other app's class, or `static constexpr auto _inherit = "res.partner";` without it |
| `_inherits = {'res.partner': 'partner_id'}` | `static constexpr std::pair _inherits{"res.partner", "partner_id"};` |
| `name = fields.Char(required=True)` | `FChar Name = Char("name").Required();` |
| `string=`, `help=`, `default=`, `readonly=`, `ondelete=`, `compute=`, `store=`, `related=`, `selection_add=` | `.String()`, `.Help()`, `.Default()`, `.Readonly()`, `.OnDelete()`, `.Compute()`, `.Store()`, `.Related()`, `.SelectionAdd()` |
| `@api.depends('line_ids.price')` | `.Depends({"line_ids.price"})` on the field |
| `def action_confirm(self):` | `STRATA_METHOD("action_confirm", Confirm)` above `bool Confirm_Implementation()` |
| `super().greeting()` | take `FSuper Super` as the first parameter, then `Super()` |
| `for order in self:` | `for (FSaleOrder& Order : *this)` |
| `order.amount`, `order.amount = 5` | `Order.Amount`, `Order.Amount = 5.0` |
| `order.partner_id.credit_limit` | `Order.PartnerId->CreditLimit` |
| `for line in order.line_ids:` | `for (FSaleOrderLine& Line : Order.LineIds)` |
| `sum(order.line_ids.mapped('price'))` | `Order.LineIds.Sum(&FSaleOrderLine::Price)` or `.Sum("price")` |
| `self.write({...})`, `self.search([...])`, `self.create({...})` | `Write({...})`, `Search(FDomain{...})`, `Create({...})` |
| `self.env['sale.order']` | `Cast<FSaleOrder>(Env()["sale.order"])` |

Things worth knowing:

- `Order.Confirm()` runs the newest override first, as a method call does in
  Odoo; the body you write is `Confirm_Implementation`, the way Unreal splits
  native events.
- Text is plain `std::string`, in parameters and results. Text fields join
  with `+` and compare with `==`.
- `Super()` becomes whatever the method returns: `return Super(Vals);`,
  `std::string Text = Super();`. Give a number a name before doing sums with
  it: `int64_t Before = Super(Count);`.
- A link written as `TMany2one<FOther>` or `TOne2many<FOther>` knows the class
  on the other side; plain `FMany2one` and `FOne2many` give records without one.
- A model class holds field members and methods, nothing else, and has no
  constructor. One object per thread is reused for every call, so calling a
  method through a class costs about 5 ns; a field read in a `for` loop about
  6 ns per record.
- An app that publishes its classes in a header (as `apps/contacts/Contacts.h`
  does) lets others build on them. Apps are still compiled separately and
  agree only on model, field and method names.

Underneath, a class is a list of calls to a plainer interface, which is there
to use directly and can be mixed with classes, also on one model:

```cpp
App.Extend("res.partner")
	.Field("credit_limit", Float().Default(100.0))
	.Method(Contacts::Greeting, [](TCall<std::string_view()>& Self)
	{
		return Self.Env().Hold(std::string(Self.Super()) + "!");
	});
```

Folders under `apps/` are built with the tree. An app also builds on its own,
with any compiler, and needs only the headers:

```
cmake -S apps/todo -B build-todo -DSTRATA_ROOT=<this folder>
```

Drop the resulting library in the folder the host mounts. The host looks for
one symbol, `strata_app_entry`, checks the interface version (now 5) and data
layout, and lets the app register its models. A library built for another
interface version is refused with a message saying so; rebuild it.

## Use it from a host program

```cpp
std::vector<std::string> Errors;
Host::MountDir("build/apps", Errors);
std::string Err;
Host::Open("postgres:host=localhost dbname=mydb user=me", Err);   // leave out to keep records in memory
Host::Install({"sale"}, Err);                                      // pulls in what sale depends on

FEnvPtr Handle = Host::NewEnv();
FEnv Env(Handle.get());
FRecordset Ada = Base::Create(Env["res.partner"], Env.Vals({{"name", "Ada"}, {"email", "ada@example.com"}}));
std::string_view Text = Contacts::Greeting(Ada);
Env.Commit();
```

`strata list <folder>` and `strata describe <folder> <app>...` show mounted apps
and the composed models, fields and method chains.

## Transactions and threads

Everything done through an environment is one transaction. Nobody else sees
it until `Env.Commit()`; `Env.Rollback()`, or closing the environment without
committing, throws it away. `Env.Atomic([&] { ... })` makes one step
all-or-nothing inside a transaction: if the step throws, what it changed is
undone and the rest stays.

Each environment takes a connection from a pool for as long as its transaction
lasts. Any number of threads may open environments at once; one environment is
used by one thread at a time. Services with database or process scope are
shared between threads and guard their own data. Installing or removing apps
while environments are open is allowed; they keep the model classes they were
opened with.

## Relations between models

```cpp
App.Model("sale.order")
	.Field("partner_id", Many2one("res.partner").Required().OnDelete(Restrict))
	.Field("line_ids", One2many("sale.order.line", "order_id"));   // lines whose order_id points here
App.Model("res.partner").Field("tag_ids", Many2many("res.partner.tag")); // links kept in a relation table
```

Read them as records with a `TField<FRecordset>` key or `Record.Related("line_ids")`.
Write them through `write` like any field: `FValue::Ids(...)` replaces the list,
`FValue::Link(...)` adds, `FValue::Unlink(...)` removes. A one-to-many is changed by
writing the children's link field, so their own `write` overrides run. Declaring
a many-to-many back from the other model shows the same links from that side.

`OnDelete` says what happens to records that point at a record being deleted:

| Rule | Effect | Default for |
| --- | --- | --- |
| `SetNull` | the link is cleared | an optional link |
| `Restrict` | the delete is refused, with a message naming what still refers to it | a required link |
| `Cascade` | the pointing records are deleted too, through their own `unlink` | a delegation link |

A delete that reaches other records is all-or-nothing. On PostgreSQL each rule
is also a foreign key, so the database guards the links itself.

## Searching

A condition names a field, `id`, or a path through links:

```cpp
Base::Search(Orders, FDomain{{"line_ids.price", ST_GT, 100.0}});            // has a line over 100
Base::Search(Lines, FDomain{{"order_id.partner_id.name", ST_EQ, "Fay"}});
Base::Search(Partners, FDomain{{"tag_ids", ST_IN, FValue::Ids(Tags)}});     // has one of these tags
Base::Search(Orders, FDomain{{"line_ids", ST_EQ, FValue()}});               // has no lines
```

Conditions side by side must all hold. Either-or and not:

```cpp
const FDomain Cheap{{"amount", ST_LT, 15.0}}, Dear{{"amount", ST_GT, 25.0}};
Base::Search(Orders, Cheap || Dear);                    // FDomain::Any({Cheap, Dear})
Base::Search(Orders, FDomain{{"state", ST_EQ, "sale"}} && !Dear);
// or as Odoo writes a domain, with "or" before the two conditions it joins:
FDomain().Operator(ST_OR).Where("amount", ST_LT, 15.0).Where("amount", ST_GT, 25.0);
```

Order, pages and counts:

```cpp
Base::Search(Orders, FDomain(Mine).OrderBy("amount desc, name").Offset(40).Limit(20));
Base::SearchCount(Orders, Mine);                        // counted by the database, nothing is fetched
```

Without `OrderBy` a model's own `_order` applies, and without that records
come by id. Records that tie always come by id, so pages never overlap.
Records can be ordered by any stored field of the model except links.

Fields kept on a delegated parent are searched like the model's own. On
PostgreSQL the whole search, with its order and page, is one statement, and
every link column has an index.

## Computed and related fields

```cpp
inline TMethod<void()> ComputeTotal{"sale_compute_total"};

FModelBuilder Order = App.Model("sale.order");
Order.Field("total_amount", Float().Compute(ComputeTotal).Depends({"line_ids.price"}).Stored())
	.Field("partner_email", Related("partner_id.email"));

Order.Method(ComputeTotal, [](TCall<void()>& Self)
{
	for (FRecordset Each : Self)
	{
		Each.Set(TotalAmount, Each.Get(LineIds).Sum(Price));
	}
});
```

The compute method is an ordinary method: another app can override it and call
`Super`. The value is worked out again when anything named in `Depends`
changes, including lines being added, removed or moved. Without `.Stored()`
it is worked out when read. With it, the value is a column that can be
searched; out-of-date values are settled a batch at a time, when read and
before a search or a commit. A stored computed field added by a newly
installed app is filled in for the records that already exist.

## Remote calls

```
build/strata serve build/apps --install sale --db "postgres:dbname=mydb"
```

starts a server on `http://127.0.0.1:8700/api`. Every request runs in its own
environment and transaction: it is committed if the request succeeds and
thrown away if it fails. Set `STRATA_DATABASE` instead of `--db` to keep the
storage settings off the command line; without either, records are kept in
memory.

| Request | Body | Answer |
| --- | --- | --- |
| `GET /api`, `/api/apps`, `/api/models` | | the server, its apps, its models |
| `GET /api/models/<model>` | | fields (type, label, choices, ...) and methods (arguments, result) |
| `POST /api/models/<model>/search` | `{"domain": [["name", "like", "A%"]], "order": "name desc", "offset": 0, "limit": 100, "fields": ["name"]}` | `{"ids": [...], "more": false, "records": [...]}` |
| `POST /api/models/<model>/count` | `{"domain": [...]}` | `{"count": 42}` |
| `POST /api/models/<model>/read` | `{"ids": [1, 2], "fields": ["name"]}` | `{"records": [{"id": 1, "name": "Ada"}]}` |
| `POST /api/models/<model>/create` | `{"values": {"name": "Ada"}}` | `{"id": 1}` |
| `POST /api/models/<model>/write` | `{"ids": [1], "values": {"name": "Ada L."}}` | `{"ok": true}` |
| `POST /api/models/<model>/unlink` | `{"ids": [1]}` | `{"ok": true}` |
| `POST /api/models/<model>/call/<method>` | `{"ids": [1], "args": [...]}` | `{"result": ...}` |

A request that cannot be carried out answers `{"error": {"message": "..."}}`
with status 400 (the request is wrong), 404 (no such model or method), 422 (a
model refused: a missing value, a delete rule, an app's own check) or 409
(the changes could not be saved).

- Searches return at most 100 records unless `limit` says otherwise (`0`: no
  limit), and `"more"` says whether there are more: ask for the next page with
  `offset`, or, when in id order, by adding `["id", ">", <last id>]` to the
  domain, which stays fast however deep the page is.
- A domain is written as in Odoo: conditions side by side must all hold, and
  `"|"` (or), `"&"` (and) and `"!"` (not) stand before what they apply to:
  `["|", ["amount", "<", 15], ["amount", ">", 25]]`.
- A many2one is read as `{"id": 3, "name": "Ada"}` and written as an id. A list
  of records is read as ids and written as a list (replace), `{"add": [...]}`
  or `{"remove": [...]}`.
- Values are checked against the field or argument they are for before they
  reach a model. Methods whose name starts with `_` cannot be called from
  outside.

### JSON-RPC 2.0, with batches

The same actions as JSON-RPC, one call or a list of calls per request:

```
POST /api/rpc
[{"jsonrpc": "2.0", "id": 1, "method": "res.partner.create", "params": {"values": {"name": "Ada"}}},
 {"jsonrpc": "2.0", "id": 2, "method": "sale.order.confirm", "params": {"ids": [7]}}]
```

`method` is `<model>.<action>` (search, count, read, create, write, unlink, or a method
of the model) and `params` is the body the plain route takes; `info`, `apps`,
`models` and `model` describe the server. The calls of a batch run in the order
given. On `/api/rpc` each call is its own transaction, so one can fail while
the others are kept. On `/api/rpc/atomic` the whole batch is one transaction:
if any call fails, nothing is kept. A large load is much faster that way, as
the database commits once.

### Who may ask

There are no logins yet, so the server only listens on this computer and
refuses anything a web page of another site could make a browser send
(requests addressed to another name, from another origin, or not sent as
JSON). Pages served from this computer, such as a web client under
development, may call it.

## Storage

Records live in memory unless the database is opened on PostgreSQL first:

```cpp
Host::Open("postgres:host=localhost dbname=mydb user=me", Err);
Host::Open("postgres[myschema]:host=localhost dbname=shared", Err);   // keep everything in one schema
```

The PostgreSQL backend (`src/StorePostgres.cpp`) uses libpq and is compiled
only when CMake finds it (`-DPostgreSQL_ROOT=<folder>` to point at one). At run
time `libpq` and the libraries it ships with must be findable, for example by
having PostgreSQL's `bin` folder on `PATH`. Tested against PostgreSQL 19.0.

The in-memory storage is for tests and experiments: it can roll back, but one
environment sees another's uncommitted changes.

To run the whole test suite with records in PostgreSQL, set
`STRATA_TEST_POSTGRES` to libpq connection settings before running
`strata_tests`, for example `host=127.0.0.1 dbname=strata_test user=postgres`.
Each run creates fresh schemas named `strata_test_<time>_...` in that database
and leaves them there, so use a throwaway database.

Each model gets a table (`res.partner` becomes `res_partner`) with a `bigserial`
id; installing an app adds its columns. The installed apps are kept in the
`strata_app` table and restored when the database is opened again.

## Code style

The C++ follows the Unreal Engine coding standard, so it reads like engine code:

| What | Written as | Examples |
| --- | --- | --- |
| Classes and structs | `F` prefix | `FRecordset`, `FEnv`, `FValue`, `FError` |
| Templates | `T` prefix | `TField<double>`, `TMethod<bool()>`, `TCall<...>` |
| Enums, interfaces | `E`, `I` prefix | `EKind`, `IStore` |
| Functions, variables, members, namespaces | PascalCase | `Base::Create`, `Self.Super()`, `Strata::Host` |
| Booleans | `b` prefix | `bRequired`, `bStored` |
| Layout | braces on their own line, tabs, braces around every block | |

Two spellings come from elsewhere on purpose: a model class's `_name`,
`_inherit`, `_description` and `_order` are written as Odoo writes them, and a
method's body is `Name_Implementation`, as in Unreal.

Standard C++ types stay as they are (`std::string`, `std::vector`), and so do
names that are data rather than code: model, field and method names
(`"res.partner"`, `"credit_limit"`), JSON keys, and the plain-C interface in
`Abi.h` that every compiler has to agree on. `begin()`/`end()` stay lowercase
because the language looks for them by that name.

`clang-tidy` checks the names and `clang-format -i <files>` applies the layout,
both from the rule files in this folder.

## Not built yet

- Views (screens described by apps, which other apps can extend)
- The web client (Vue)
- Logins and access rules
- For very large tables: creating many records in one statement, totals and
  grouping done by the database, reading a large result a batch at a time, and a
  bound on the memory one request can use
- Ordering a search by a link (by the linked record's own order, as Odoo does)
- A limit on the number of pooled connections
- The Linux build (the code is written for it, but untested)
- Computed fields that are lists of records, and writing through a related field
