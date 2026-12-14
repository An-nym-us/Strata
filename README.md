# Strata

Odoo-style runtime model composition in C++. Apps declare models, fields and
methods; the server builds its model classes from the apps that are installed.
Apps are separate libraries that the host mounts at run time. A running server
has exactly one database, with one set of installed apps.

## Layout

The map of the source is [INDEX.md](INDEX.md): every folder, file and model, and what each is for.
[INDEX-symbols.md](INDEX-symbols.md) lists every function, type, method key and test with the comment
above it. Both are written by `node tools/index.mjs` from the code, so they cannot drift from it.

`third_party/` holds what was not written here: cpp-httplib 0.70.0 and nlohmann/json 3.12.0 (one header
each, used by the server only), pugixml 1.15 (views and data files) and miniz 3.0.2 (the zip inside an Excel workbook).

## Build and test

```
node tools/check.mjs                   # the quick checks: index, documents, repeats, format, client tests
node tools/check.mjs --all --cross     # also builds everything and runs every test (Windows)
tools\test.ps1 -Analyze                 # the static analyzers alone: cl /analyze, then clang-cl and clang-tidy
```

In Visual Studio (2022 or newer): put a PostgreSQL for Windows (its `bin`, `include` and `lib` folders) in
`local/pgsql`, build the client once (`npm run build` in `client/`), then *File > Open > Folder* on this folder.
[CMakePresets.json](CMakePresets.json) gives two builds, `debug` and `release`. Choose "Strata server" in the list beside
the green arrow ([launch.vs.json](launch.vs.json)) and press F5: http://127.0.0.1:8700, records in memory. `main` is at the
end of `src/Cli.cpp`; a request arrives in `Server::Handle` (`src/Server.cpp`), a good place for a first breakpoint.

By hand:

```
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
node tools/tests.mjs build/strata_tests   # every test in a process of its own, many at a time
build/strata_bench
python bench/compare_python.py   # the same measurements in Python, for comparison
# bench/odoo: the million-row run done by a real Odoo 19, see "Beside Odoo 19"
# strata_ops and bench/odoo/bench_ops.py: work on loaded records, beside Odoo 19
```

Every build has every warning on and stops at the first one: `/Wall` with cl, `-Weverything` with clang-cl.
The few left out are named in `cmake/StrataApp.cmake` and [.clang-tidy](.clang-tidy), each with its reason.

[CLAUDE.md](CLAUDE.md) holds the working rules: look it up in the index before writing, comment what
you write, run the check after.

Needs CMake 3.20+ and a C++20 compiler. Targets are Windows and Linux; so far
it has been built and tested on Windows only.

Passwords and tokens need OpenSSL 3.2 or newer (its libcrypto only). CMake takes the first of:
`-DOPENSSL_ROOT_DIR=<folder>` or the environment variable `OPENSSL_ROOT_DIR`; `-DPostgreSQL_ROOT=<folder>`
(the PostgreSQL package for Windows carries one); the environment variable `STRATA_PG_ROOT`; the
system's OpenSSL on Linux (`cmake/StrataOpenSSL.cmake`; a variable set but empty does not count). With
none of them it stops, saying so; the search runs again at every configure, so naming another OpenSSL
takes effect in a folder built before. `tools/test.ps1` prints the one each build used. The server checks
its Argon2id against RFC 9106's published value at start and does not start when it differs, and at most
four password checks run at once, each of 64 MiB at most (a kept password asking for more is refused).
## Sanitizers and protections

One CMake function, `strata_target_flags()` in [cmake/StrataApp.cmake](cmake/StrataApp.cmake), gives the
host, every app and the tests the same switches, so an app built on its own is built like one built
with the host. Three settings, given with `-D` when a build folder is made:

| Setting | Default | What it does |
| --- | --- | --- |
| `STRATA_PROTECT` | `all` | the protections below, or `none`, or a list of their names |
| `STRATA_SANITIZE` | empty | `address` (cl, clang-cl), `address;undefined` (clang-cl), and on Linux `thread` |
| `STRATA_WARNINGS_AS_ERRORS` | `ON` in the host's build, `OFF` for an app built on its own | a compiler warning stops the build (for apps not decided yet: ROADMAP.md, "Night 1: blocked") |

The protections, on Windows (Linux equivalents are written, and proven with the Linux build). A name
left out is switched off, also where the compiler would have it on by itself, so `none` is really none:

| Name | Windows switch | What it stops |
| --- | --- | --- |
| `guard` | `/guard:cf` | a call through a damaged pointer that does not land on a function's start (needs `aslr`: Windows checks nothing in a file loaded at a fixed address) |
| `ehcont` | `/guard:ehcont` | an exception that returns somewhere no `catch` ends (needs `guard`) |
| `cet` | `/CETCOMPAT` | a return to an address other than the caller (the processor's shadow stack) |
| `stack` | `/GS` | a function returning after a buffer on its stack was overrun |
| `sdl` | `/sdl` | unsafe C functions and uninitialised reads at compile time; with cl also a pointer used after `delete`, and `/GS` comes with it. clang-cl ignores `/sdl`, so it gets the compile-time refusals as errors and nothing for the pointer |
| `aslr` | `/DYNAMICBASE /HIGHENTROPYVA /NXCOMPAT` | code at a guessable address; data run as code |
| `stl` | `_MSVC_STL_HARDENING=1` | an index or size past the end of a standard container |

`node tools/check.mjs --all` proves them from the built files, not from the settings: `dumpbin` must
find the marks in every program and app library, every object file of every target (the static
libraries included) must record `/GS`, `/sdl` and the guards, and `strata_probe` breaks the stack,
shadow stack, container, call-guard and `/sdl` rules on purpose and must be stopped. Each of these
proofs is first tried on `strata_probe_bare`, built with no protection, where it must fail; otherwise it
would prove nothing. Making a build folder fails when the `sdl` switches let `strcpy` through.
`tools\test.ps1 -Sanitize` builds everything with the address sanitizer (cl, folder `<build>-asan`) and
with address and undefined behaviour (clang-cl, `<build>-asan-clang`), runs the whole suite under each,
checks each catches a planted bug, and prints the first lines of any report.

What each protection costs, measured with `strata_bench` (Release, cl 14.51, in-memory store so no
database time hides it; best of 6 runs, all builds interleaved, on a desktop where other builds were
running). Each column is one build against the build with none; `guard` is built with `aslr`, which
it needs, and `ehcont` with both. The last column is different: the `all` program itself, run once as
built and once with only its shadow-stack bit cleared in the file header, so the code is the same byte
for byte and the difference is the processor's shadow stack alone. Every line is shown:

| Line of `strata_bench` | none | `aslr` | `guard` | `ehcont` | `stack` | `sdl` | `stl` | `cet` | all | shadow stack, same code |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| C++ virtual call | 1.16 ns | -1% | +22% | +23% | 0% | +1% | -3% | +18% | +59% | +39% |
| Strata method, one implementation | 2.22 ns | 0% | +29% | +31% | +8% | +2% | -1% | +39% | +63% | +29% |
| C++ virtual, 3 levels calling the base | 1.16 ns | 0% | +22% | +21% | -2% | +1% | 0% | +20% | +62% | +33% |
| Strata method, 3 apps chained by super | 6.53 ns | 0% | +41% | +40% | 0% | +2% | -7% | +14% | +45% | +10% |
| the same, written as 3 model classes | 18.1 ns | -1% | +10% | +9% | +4% | +14% | -2% | +17% | +35% | +23% |
| model class method, one implementation | 4.26 ns | +1% | +20% | +19% | +22% | +27% | -3% | +28% | +78% | +53% |
| Strata call by name (dynamic arguments) | 35.3 ns | 0% | +8% | +6% | +6% | +6% | +8% | +28% | +50% | +33% |
| create one record (in-memory store) | 2.59 µs | 0% | +2% | +1% | +2% | 0% | +1% | +6% | +10% | +35% |
| read one field of one record | 2.86 ns | -1% | -10% | -10% | +21% | +1% | -10% | +12% | +13% | +14% |
| the same, as `Thing.Amount` in a loop | 3.79 ns | -1% | -1% | 0% | +42% | +20% | 0% | +34% | +66% | +44% |
| sum a field over the recordset, per row | 1.52 ns | 0% | -14% | -12% | -14% | -1% | +31% | -1% | +28% | +3% |
| sum a plain `std::vector<double>`, per row | 0.65 ns | 0% | 0% | -2% | -2% | 0% | -2% | 0% | -2% | 0% |
| password check (Argon2id, 64 MiB, 2 passes) | 83.3 ms | +17% | +11% | +17% | +14% | +15% | +14% | +15% | -1% | 0% |

How far to trust it: separate builds lay their code out differently, and on lines of a few nanoseconds
that alone moves a line by 10 to 20% either way. `sdl` includes `/GS`, yet `stack` reads +42% on the
`Thing.Amount` line and `sdl` +20%; `guard` makes "read one field" 10% faster. The password check is
OpenSSL's code, which these switches do not touch: its spread (up to 17%) is the machine's own noise.
Single cells under about 20% from the build columns are therefore not a cost; the patterns across lines
are. Calls through pointers cost about 20 to 40% with `guard`; a hot loop over checked indexes about 30%
with `stl`; `aslr` costs nothing. The last column has no layout noise: the shadow stack itself, which
this Windows 10 22H2 on a Zen 3 processor enforces (strata_probe's `return` rule is stopped), costs 10
to 50% on every line that calls and returns, and 35% on creating a record. All together cost 45 to 78%
on the call lines and 10% on creating a record.

These lines are the worst case: a call costs nanoseconds where a database round trip costs tens of
microseconds. The owner's rule keeps or drops a protection by what it costs alone on the million-row
benchmark: one that costs more than 5% is left off. Measured with `strata_bigtable` (see "Big tables"),
one million rows, PostgreSQL 19 with its default settings on the same desktop, Release, cl 14.51: one
build folder per column with `-DSTRATA_PROTECT=<names>`, 10 runs of each, all builds interleaved in a
rotated order, each run's schema dropped and a `CHECKPOINT` taken before the next. Another build was
compiling and running its tests on a second PostgreSQL meanwhile (machine load 16 to 100%, median 62%),
so single runs spread from 31 to 59 s; the interleaving spreads that noise over every build alike.
"Whole run" is the sum of the benchmark's twelve timed lines:

| Build | Whole run, median | Best | Median against none | Best against none | `CreateMany`, median | Read every row, median |
| --- | --- | --- | --- | --- | --- | --- |
| none | 34.9 s | 31.6 s | | | 25.3 s | 1.25 s |
| `aslr` | 34.7 s | 31.4 s | -0.5% | -0.6% | 0% | -3% |
| `guard` (with `aslr`) | 35.6 s | 32.5 s | +2.0% | +2.8% | 0% | +6% |
| `ehcont` (with `guard`, `aslr`) | 36.5 s | 32.7 s | +4.8% | +3.4% | +6% | +1% |
| `cet` | 34.3 s | 30.7 s | -1.7% | -2.8% | 0% | +2% |
| `stack` | 34.6 s | 30.6 s | -0.7% | -3.2% | 0% | +2% |
| `sdl` | 34.5 s | 30.8 s | -1.1% | -2.6% | -2% | 0% |
| `stl` | 34.4 s | 31.0 s | -1.2% | -2.0% | -1% | +6% |
| all | 35.5 s | 31.8 s | +1.7% | +0.7% | +2% | +6% |
| all, shadow-stack bit cleared | 34.9 s | 34.4 s | +0.1% | +8.8% | +1% | +5% |

No protection costs more than 5% alone, so all seven stay on (`STRATA_PROTECT` default `all`). The
closest, `ehcont`, is measured with the two it needs: over `guard` alone it adds +2.7% (median) and
+0.6% (best). The shadow stack, judged on the same code byte for byte (`all` against its twin with the
header bit cleared), adds +1.6% (median) on the whole run. Memory held stayed at 33-34 MB after loading
and 44-45 MB after reading every row in every build. The cost shows only where Strata's own code runs
long without waiting on PostgreSQL: reading every row in a loop is about 6% slower with all on.

## Write an app

```
build/strata new todo            # creates apps/todo
```

An app is a folder with `app.json` (name, version, dependencies: see [App dependencies](#app-dependencies)), a five-line
`CMakeLists.txt` and one or more `.cpp` files. A model is a class, declared the
way Odoo declares one:

```cpp
#include <contacts/Contacts.h>   // the contacts app's classes: FContactsPartner adds to base's FResPartner
using namespace Strata;

// class ResPartner(models.Model):
//     _inherit = 'res.partner'
struct FSalePartner : TExtend<FSalePartner, FContactsPartner>
{
	FFloat     CreditLimit = Float("credit_limit").Default(100.0);
	FSelection Kind        = Selection("kind").SelectionAdd({{"reseller", "Reseller"}}).Required(); // declared again: only what is named here changes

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
| `_inherit = 'res.partner'` | `struct FSalePartner : TExtend<FSalePartner, FContactsPartner>` with the other app's class, or `static constexpr auto _inherit = "res.partner";` without it |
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
one symbol, `strata_app_entry`, checks the interface version (now 15) and data
layout, and lets the app register its models. A library built for another
interface version is refused with a message saying so; rebuild it.

## Fields

| Odoo | Strata | Holds | PostgreSQL column |
| --- | --- | --- | --- |
| `fields.Char(size=8)` | `FChar Name = Char("name").Size(8);` | text | `text` |
| `fields.Text()` | `FText Notes = Text("notes");` | text | `text` |
| `fields.Html()` | `FHtml Body = Html("body");` | text | `text` |
| `fields.Integer()` | `FInteger Count = Integer("count");` | `int64_t` | `bigint` |
| `fields.Float(digits=(16, 2))` | `FFloat Price = Float("price").Digits(2);` | `double` | `numeric` (`double precision` without digits) |
| `fields.Monetary()` | `FMonetary Total = Monetary("total");` | `double`, kept to its currency's decimals | `numeric` |
| `fields.Boolean()` | `FBoolean Done = Boolean("done");` | `bool` | `boolean` |
| `fields.Date()` | `FDate Day = Date("day");` | `FDateValue` | `date` |
| `fields.Datetime()` | `FDatetime At = Datetime("at");` | `FDatetimeValue` (UTC) | `timestamp` |
| `fields.Selection([...])` | `FSelection State = Selection("state", {{"draft", "Draft"}});` | text | `text` |
| `fields.Binary()` | `FBinary Picture = Binary("picture");` | bytes | `bytea` |
| `fields.Json()` | `FJson Extra = Json("extra");` | JSON text | `jsonb` |
| `fields.Reference([('res.partner', 'Contact'), ('sale.order', 'Order')])` | `FReference AboutId = Reference("about_id", {{"res.partner", "Contact"}, {"sale.order", "Order"}});` | a record of any of these models; none once it is gone. `AboutId.Get().Model()` says which | `text`, as `res.partner,5` |
| `fields.Many2one('res.partner')` | `TMany2one<FResPartner> PartnerId = Many2one("partner_id", "res.partner");` | a record | `bigint` with a foreign key and an index |
| `fields.One2many('sale.order.line', 'order_id')` | `TOne2many<FSaleOrderLine> LineIds = One2many("line_ids", "sale.order.line", "order_id");` | records | none |
| `fields.Many2many('res.partner.tag')` | `TMany2many<FResPartnerTag> TagIds = Many2many("tag_ids", "res.partner.tag");` | records | a relation table |

What a field can be told, after its type: `.Required()`, `.Readonly()`,
`.String("Label")`, `.Help(...)`, `.Default(value)`,
`.DefaultFrom("_default_method")`, `.Index()`, `.Copy(false)`, `.Digits(2)`,
`.Size(8)`, `.OnDelete(Cascade)`, `.Domain("[('active', '=', True)]")`,
`.CurrencyField("currency_id")`, `.Compute("_compute_x")`,
`.Depends({"a", "line_ids.b"})`, `.DependsContext({"company_id"})`,
`.Store()`, `.Inverse("_inverse_x")`, `.Related("partner_id.email")`,
`.SelectionAdd({...})`.

Dates and times are small values with their own arithmetic:

```cpp
Order.DateOrder = Today();                              // FDateValue, in UTC
Order.ValidUntil = Order.DateOrder.Get() + 30;          // thirty days on
if (Order.ConfirmedAt.Get() < Now().AddDays(-7)) { ... }
FDateValue::Of(2026, 12, 31).ToString();                // "2026-12-31"
Orders.Search(FDomain{{"date_order", ST_GE, "2026-01-01"}});   // text is read as a date
```

Every model that holds records also has `create_date` and `write_date`, and
`create_uid` and `write_uid` (the user who did the work), kept by the base model
(`static constexpr bool _log_access = false;` turns that off). Values given for
them are ignored.
A model with an `active` field hides the records where it is off from every
search, unless the conditions name `active`, the search is made
`.WithArchived()`, or the context has `active_test` off. A list of links (many2many, one2many) leaves them out
the same way, in code and on every screen; a new list written in its place leaves the links to them as they are.

### Currencies, companies and context

`res.currency`, `res.currency.rate` and `res.company` are part of every
database, with Odoo's fields; their classes are in `<Strata/BaseModels.h>`.

```cpp
double Rounded = Order.CurrencyId->Round(12.345);               // 12.35 for a currency with cents
double InYen = Usd.Convert(10.0, Jpy, Company, Today(), true);  // at the rate of that company and day
FMonetary Total = Monetary("total");                            // rounded like its "currency_id" on every write
FMany2one CompanyId = Many2one("company_id", "res.company").DefaultFrom("_default_company");
```

What Odoo keeps in the context travels with the work here too, for a stretch
of code:

```cpp
FRecordset Company = Env().Company();                 // the company the work is done for
{
	auto Scope = Env().WithCompany(Branch);           // until Scope goes away
	auto Dated = Env().WithContext({{"date", "2026-02-15"}, {"active_test", false}});
	double Rate = Jpy.Rate;                           // the rate for Branch on that day
}
Env().Context("lang");                                // null when nothing set it
```

### Several companies

A user is given the companies they work in. In the web client they tick the ones to work
in now; the first ticked is the current company, where new records start. The server
keeps the choice with the session and applies it to every rule.

```mermaid
flowchart LR
    Give["Settings: a user's 'Works in',<br/>or a company's 'Users'"] --> Theirs["the user's companies"]
    Theirs --> Pick["picker in the bar:<br/>tick some, the first is current"]
    Pick --> Rules["record rules: UserCompanies = the ticked ones<br/>UserCompany = the current one"]
    Rules --> Sees["lists, links and totals show<br/>only those companies' records"]
```

| | |
| --- | --- |
| A record of one company | `Many2one("company_id", "res.company")`, as in Odoo (`sale.order`) |
| A record shared by chosen companies | `Many2many("company_ids", "res.company")`: none listed means every company (`res.partner`, where it takes the place of Odoo's `company_id`) |
| The rule | `FDomain{{"company_ids", ST_EQ, FValue()}} || FDomain{{"company_ids", ST_IN, UserCompanies}}`, global |
| A link that must stay inside the company | `.CheckCompany()` on the field (Odoo's `check_company=True`): the linked record must be shared with every company of this record, or with all. Otherwise the save is refused, naming the field and the linked record, never another company |
| Which companies a session works in | `POST /api/session/companies {"ids": [3, 1]}`; until then, the user's own company |
| For one request (and for an API key, which keeps no choice) | `"context": {"allowed_company_ids": [3, 1]}`, Odoo's key; a key without it works in all of its user's companies |
| In C++ | `Core::WorkIn(Env, Ids)`, `Core::WorkingIn(Env)`; `Env().Company()` is the current one |

A user learns of no company but theirs: `res.company` has Odoo's two rules (an internal
user reads the companies they are working in; Access Rights reads all, to give them
out), a list of linked records names only the ones its reader may read, and a list
written back replaces only what its writer could see, so links hidden from them stay.
Two things are left as in Odoo by the owner's choice (2026-12-11): a company's own
contact is in everyone's Contacts, and every internal user can see the other users, with
the name of each one's company.

Giving and taking away is done by whoever manages users, from either side: a user's
**Works in** (`res.users.company_ids`) or a company's **Users** (`res.company.user_ids`,
the same links). It holds at once, for sessions that are open too: a company taken away
is unticked, and the user's own company (`company_id`, **Starts in**) must be one of
theirs, so it cannot be taken away while it is their own: it is moved first.

### Users and roles

`res.users` (a user is a contact: `_inherits` res.partner), `res.groups` (a role),
`ir.model.access`, `ir.rule`, `res.users.apikeys` and `res.users.session` are base
models with Odoo 19's tables. User 1 (`base.user_root`, login `__system__`) is the
system itself: archived, without a password, it never logs in; it cannot be deleted or
made active, and only the system changes it, its contact (`base.partner_root`) and the
roles it holds, from either side of the link. `base.user_admin`
(id 2) starts with the password `admin` and `must_change_password` set. Base ships
the roles Internal User, Contact Creation (built on it), Access Rights (built on both:
a user and a company each come with a contact of their own, so whoever makes them must
be able to make that; not so in Odoo) and Settings (built on Access Rights), and says
what they may do with base's own models as Odoo's base does: an internal user reads
users, roles, contacts, currencies, sequences, menus, actions and the companies they
work in; Access Rights changes users, roles and companies; Contact Creation changes
contacts; Settings changes the rest. Views, settings, scheduled jobs, external
ids and the app list have no row, so they are the administrators' alone.

A role built on others (`implied_ids`) has what they have, and its own access rows
say what it changes: `mode` allow (Odoo's), remove (takes back an allow of a base,
for this role only) or forbid (holds for every role built on it). Record rules are
switched on per role the same three ways (`rule_groups`, `remove_rule_ids`,
`forbid_rule_ids`). A role is refused when saved if it is built on itself, allows and
removes one thing, or allows or removes what a base forbids; when a role gets a new
base, so is every role built on it. Roles, access rows, rules and external ids an app
ships change with the app only: anyone else may change who holds such a role, nothing
more, and cannot change what it is built on from the other side (`implied_by_ids`).
Outside the system, external ids are made only in modules no app can have (starting
with `__`, as Odoo's `__export__`; an app named so is not mounted), and `ir.model`,
`ir.module.module` and `ir.rule` are not written at all. What the context gives as a
default (`default_password`, `default_group_id`, `default_module`) is checked like a
value given. What a user may do and see is enforced (below), and so is who a request is for ("Logging in").

| Odoo | Strata |
| --- | --- |
| `records.sudo()`, `records.sudo(False)` | `Records.Sudo()`, `Records.Sudo(false)` |
| `self.env.su`, `self.env.uid`, `self.env.user` | `Records.IsSudo()`, `Env.Uid()`, `Env.User()` |
| `self.env.user.has_group('base.group_system')` | `Env.HasGroup("base.group_system")` |
| `records.check_access('write')` | `Records.CheckAccess(EPerm::Write)` |
| `<record model="ir.rule">` with `domain_force` | `FRecordRule Mine = Rule("order_personal_rule", LOCTEXT(...), FDomain{{"user_id", ST_EQ, Strata::UserId}}).OnFor({"sale.group_sale_salesman"});` |
| `user.id`, `user.partner_id.id`, `company_id`, `company_ids` in a rule | `Strata::UserId`, `UserPartner`, `UserCompany`, `UserCompanies` |
| `fields.Char(groups=...)` for a password | `FChar Password = Char("password").Secret();` |
| `fields.Float(groups="sale.group_sale_salesman")` | `FFloat Revenue = Float("revenue").Groups("sale.group_sale_salesman");` |
| `<page groups="...">`, `<field groups="...">` in a view | the same attribute |
| `<menuitem groups="base.group_system">` | the same attribute; the menu's `group_ids` |

`Sudo()` gives the same records, the same user and the same caches with rights and
rules not checked; what is reached from them (links, method calls, batches) carries
it, and nothing carries into the next request. The host decides who is working from
its own copy: what an app writes into its `st_env` (the uid, the flags) changes
nothing, and `create_uid` and `write_uid` always name the real user. A record rule is
declared next to the fields, `.Global()` for everyone, `.Perms(...)` for some
operations, `.OnFor({...})` or `.ForbidFor({...})` for roles; it becomes an `ir.rule`
row `<app>.<key>` with Odoo's `domain_force` text, put back at each upgrade and
removed with the app, together with the switches the app's code gave on other apps'
rules. Rules come from C++ only: a data file that makes an `ir.rule` fails the install.
A rule under an app's name that its code does not declare (one an Odoo database
brought) is left alone at an upgrade. An install fails if a rule names an unknown
field or role or uses a stand-in where it cannot. The stand-ins are refused everywhere
but a rule. A rule's sentence is translated under its `LOCTEXT` key.
`CheckAccess` checks the rights of the user's roles on the model
and throws `FAccessError` (Odoo's AccessError, answered with status 403); archived
access rows never count, whatever the context says;
a `Secret()` field (the password, API keys, session tokens, and what reads one
through a link) is never sent, described, written, searched by, sorted by or grouped by
from outside, for an administrator either; a user's own code may not search or sort by
one unless it works under `Sudo()`.

A role may be held in some companies only: **Roles that count in some companies only**, on the user's
Roles page (Odoo has nothing like it; the model is `res.groups.limit`, shown with "Multiple companies"
switched on). Somebody who is the sales manager in one company and may only look in another has both
roles, and a line that limits the manager's. Then:

| What | Is held to |
| --- | --- |
| a record of a company (its `company_id` or `company_ids`, or what the model's company rule looks at: an order line's `order_id.company_id`) | the roles that count in that company; of several companies, in each of them the person works for |
| a record of no company, or of a model that knows none | the roles that count in every company worked in |
| `HasGroup`, a field or a part of a screen kept for a role | the roles that count in every company worked in |
| a menu | the roles that count in one of them; its records are then held each to its own |

A role that has no line counts everywhere. A branch is a company of its own here: tick it too. A record
cannot be moved into a company where its writer may change none. Roles that manage users, and those
built on them, cannot be limited: they reach the whole database. A company that is deleted leaves its
lines: a line left without one counts nowhere. How long a login lasts goes by all roles held.

### What is not there for a user

A user is not to learn of what they cannot see. So what is kept from someone is not
refused in words that name it: it is answered exactly as what does not exist, and it is
left out of everything that lists.

| What | For whom it is not there | How it shows |
| --- | --- | --- |
| a model | whoever is allowed none of read, write, create and delete on it | every request that names it gets the 404 of a model that does not exist; it is not in `GET /api/models` |
| a menu entry | whoever holds none of the roles in its `groups=`; whoever may not read what its action opens; anyone, when it opens nothing and nothing is left under it | it is not in `GET /api/menus`, and neither is anything under it; the roles are not sent |
| a window action | whoever may not read the model it opens | the 404 of an action that does not exist |
| a field with `.Groups(...)` | whoever's roles do not pass the list (below) | not described, not sent, not in a screen; a request that names it (to read, write, search, sort, group or total by) gets the answer of a field that does not exist |
| a field that lists records (`order_ids`) | whoever may not read the model listed | the same |
| a `Secret()` field | everyone outside | the same |
| part of a screen with `groups=` | whoever's roles do not pass the list | taken out of the view, with any page or group it leaves empty; the attribute itself is never sent |
| New, Save, Delete, and adding or removing lines | whoever's roles do not allow it on the model | the server says what the user may do (`may`, with a model's screens and its description); the web client leaves the other buttons out and shows the record read-only. A record rule may still refuse one record: that is said when it is tried |
| the list of apps, and which app gave a field or a method | whoever does not administer the database (Settings) | `/api/apps` is answered as a path that leads nowhere; the names are left out of `GET /api` and of a model's description |

Someone who is allowed something on a model is told plainly what they may not do with
it ("you may not unlink Sales order records"): that gives nothing away. A test asks for
each kept thing and for a thing that does not exist and compares the two answers word
for word. All of it is decided on the server; a client is sent only what is the user's.

Unlike Odoo, an ordinary user reads none of the tables that say what exists and who may
use it (`ir.model`, `res.groups`, `ir.model.access`, `ir.rule`, `ir.ui.menu`,
`ir.actions.act_window`): whoever manages users reads roles, access rows, rules and the
list of models, and the server reads menus and actions for everyone and sends each their
own. Roles on a field are positive only (Odoo's `!group` is not read), and a field kept
from a user is still worked out and stored: code reads and writes every field.

### What a user may do and see

An environment made for a user (`Host::NewEnvAs(uid)`) is checked at every read,
search, create, write and delete, in the core, so no app can forget it. The system's
environment (`Host::NewEnv()`, user 1) and anything done through `Sudo()` are not
checked. Every request to the server gets the environment of the user who is logged in
("Logging in"); the server's own files cannot make the system's, and the self-check fails
if one tries.

**The model.** A user may do an operation on a model if a role they hold allows it, or a
row with no role does, or nobody is given anything on the model and the user is an
administrator (Settings); and no role they hold forbids it. A forbid wins over every
allow, an administrator's too. A user that is archived may do nothing.

**The records.** The record rules that hold for the user become one condition the store
applies: every global rule, and one of the rules switched on for the roles they hold
(if any is; Odoo's rule), and none of the rules forbidden to a role they hold. A rule's
own conditions are read with rules off, as in Odoo. A rule row no installed app
declares (one a database import left) chooses no record.

| Where | What is checked |
| --- | --- |
| search, count, read_group, name_search, `ForEachBatch` | the right to read; the rules are added to the search, so hidden records are in no result, count or sum |
| a search through a link (`order_ids.amount`) | the right to read the linked model, and its rules: a hidden linked record does not count |
| reading a value | the right to read; only rows the rules let through are loaded. Holding a record (browse) refuses nothing; reading a hidden one is refused with the same words as one that does not exist, and `Exists()` leaves both out |
| following a list (`partner.order_ids`) | the list shows the records the user may read |
| following a link to one record | gives the record's id; reading it is refused if it is hidden (`Sudo()` is how code shows its name) |
| create | the right to create; the new record must pass the create rules once stored, or it is taken back. A batch (`CreateMany`) is checked once at its end |
| write | the right to write, and the rules, before the change (Odoo's order). What the record is after the change is not checked: a salesperson can hand their order to a colleague, and no longer sees it then |
| delete | the right to delete, and the rules. What goes with the record (its lines), or lets go of it, is then the framework's work and not checked |
| `Increment` | the right to write, and the rules |

A stored computed value is the same for everyone, so it is worked out with everything in
reach (Odoo's `compute_sudo`), and so is a related field and the part of a record kept
on a delegated parent; other computed fields run as the user. A company the context
names (`WithCompany`, `company_id`) must be one of the user's, or whatever asks for it
is refused; without one the current company is used: the first one ticked, or the user's
own. `UserCompanies` in a rule is the companies ticked ("Several companies", above).

What `Sudo()` read stays in the request's cache, as in Odoo: the same request's code
may read that value again without sudo. Nothing carries into the next request.

A user's access is worked out once from the tables and shared by their requests. A
committed change to a user's roles or companies, a role, an access row or a rule makes
everyone's be worked out again, so it reaches requests already open; a change not yet
committed counts for the transaction that made it only.

The database is the truth, and what is kept in memory is a copy of it. PostgreSQL itself notes
every committed change of users, roles, rights, rules, companies and settings (table `strata_change`,
written by triggers), whoever makes it: this server, another one on the same database, or
somebody with a database program. Each transaction is told of them as it begins, in the same
message, and works a copy out again when it is no longer what the database says.

A list of roles on a field or on part of a screen is read as Odoo reads it. Names are
separated by commas; someone passes who holds one of them. A name with `!` before it
keeps the thing from that role's holders: `base.group_user,!sale.group_sale_manager`
is the staff but no sales administrator, and `!sale.group_sale_salesman` alone is
everyone who does not sell. Holding a role counts with the roles built on it: a sales
administrator holds the salesperson's role too, so `!sale.group_sale_salesman` keeps
the thing from them as well. A role no
installed app has is held by nobody: named plainly it lets nobody through, named with
`!` it keeps the thing from nobody. A menu's `groups=` is a plain list of roles (as
in Odoo, where `!` is not read there).

A role can stand under a heading (`privilege_id`, Odoo 19's `res.groups.privilege`:
"Sales", "Administration") and is then called by both, "Sales / Administrator"
(`full_name`, which is also what it is found and shown by); `sequence` orders the
levels under a heading from the lowest up. `access_summary` on a role is what it may
do, counted with the roles it is built on and less what is forbidden, as a JSON
document for the Settings screen: `models` (each with `read`, `write`, `create`,
`unlink` and `never`, the operations forbidden), `rules` (the record rules switched
on for it, by their sentences) and `rest` (true for an administrator, who also has
every model no role is given). It is worked out when read, from the same working-out
a user's access is built from, and nobody writes it.

The sample apps ship Odoo's sales roles (Own Documents Only, All Documents,
Administrator) with the rules "orders of the user's companies" (everyone), "orders
where the user is the salesperson, or nobody is" and "every order", and a rule
"confirmed orders" switched on for nobody, for an administrator to forbid to a role.
`node tools/check.mjs` fails if host code reads storage directly without a comment
saying which check covers it, and lists the models no access row names.

## Rules, copies, forms and lists

| Odoo | Strata |
| --- | --- |
| `_sql_constraints = [('name_uniq', 'unique(name)', 'Taken')]` | `FConstraint NameUnique = Unique("name_uniq", {"name"}, "Taken");` |
| `('qty_positive', 'CHECK(qty >= 0)', '...')` | `FConstraint QtyPositive = Check("qty_positive", FDomain{{"qty", ST_GE, 0}}, "...");` |
| `@api.constrains('date_start', 'date_end')` | `STRATA_CONSTRAINS("_check_dates", CheckDates, "date_start", "date_end")` |
| `@api.onchange('partner_id')` | `STRATA_ONCHANGE("_onchange_partner", OnchangePartner, "partner_id")` |
| `order.copy({'name': 'Again'})` | `Order.Copy({{"name", "Again"}})` |
| `Model.default_get(fields)` | `Base::DefaultGet(Orders)` |
| `Model.name_search('acme', limit=8)` | `Partners.NameSearch("acme", FDomain(), 8)` |
| `orders.filtered(lambda o: o.state == 'draft')` | `Orders.Filtered([](FSaleOrder& Order) { return Order.State == "draft"; })` |
| `orders.sorted(key=lambda o: o.amount_total, reverse=True)` | `Orders.Sorted([](FSaleOrder& Order) { return Order.AmountTotal.Get(); }, true)` |
| `orders.mapped('partner_id')` | `Orders.Mapped("partner_id")` |
| `a \| b`, `a & b`, `a - b` | `A \| B`, `A & B`, `A - B` |
| `records.exists()`, `record.ensure_one()` | `Records.Exists()`, `Record.EnsureOne()` |
| `Command.create({...})`, `Command.update(id, {...})`, `Command.delete(id)` | `FCommand::Create(Vals)`, `FCommand::Update(Id, Vals)`, `FCommand::Delete(Id)` |
| `_inherit = ['mail.thread', 'portal.mixin']` | `static constexpr auto _inherit = "mail.thread, portal.mixin";` |
| `class Wizard(models.TransientModel)` | `static constexpr bool _transient = true;` |

A rule declared with `Unique` or `Check` becomes a constraint in PostgreSQL,
so it holds whatever writes to the table; breaking it gives the rule's own
message. A method declared with `STRATA_CONSTRAINS` runs when a record is
created and when one of its fields is written, and throws to refuse.

Lines are created, changed and deleted in the same write as their record:

```cpp
Order.Write({{"line_ids", FCommand::List({
	FCommand::Create(Env.Vals({{"name", "Screws"}, {"qty", 10}})),
	FCommand::Update(Line.Id(), Env.Vals({{"qty", 2}})),
	FCommand::Delete(Old.Id())})}});
```

From outside, the same in Odoo's notation: `"line_ids": [[0, 0, {...}], [1, 7, {...}], [2, 9]]`.

`onchange` is what a form calls while it is being filled in: the values are
put on the record, the methods watching the changed field run, and what the
record then holds comes back. Nothing is saved, required fields may still be
empty, and computed fields (a total over the lines, say) are worked out as
they will be on save.

## Big tables

Three tools keep work on millions of rows fast and its memory flat:

```cpp
// Many records in one go: the rows travel together, as arrays.
Entries.CreateMany(Many);                                    // std::vector<FVals>

// Totals worked out by PostgreSQL; nothing is loaded.
auto PerJournal = Entries.ReadGroup(FDomain(), {"journal", "day:month"}, {"debit:sum", "__count"});

// Every record a search finds, a batch at a time. Each batch is let go when
// the function returns, and what it changes goes out a batch to a statement.
Entries.ForEachBatch(FDomain{{"journal", ST_EQ, "CASH"}}, 20000, [](FBigEntry& Batch)
{
	for (FBigEntry& Entry : Batch)
	{
		Entry.Credit = Entry.Credit + 1.0;
	}
});
```

From outside: `create` takes a list in `"values"`, and `read_group` takes
`"groupby"` and `"aggregates"`: by any stored field, a date by `:day`, `:week`, `:month`,
`:quarter` or `:year` (a moment by `:hour` too), or a many2many, where a record counts for each it is linked to.
`"order": "amount:sum desc"` with `"limit"` gives the largest groups, and `"context": {"tz": "America/Chicago"}`
says on whose clock a day begins. `Host::SetMemoryLimit(Megabytes)` (or the
environment variable `STRATA_MEMORY_MB`) stops work that would hold more than
that in one environment, with an error that says to go a batch at a time.

Measured with `strata_bigtable` on one million rows (seven fields, four
indexes), PostgreSQL 19 with its default settings on the same desktop machine,
Release build:

| What | Time | Rows a second |
| --- | --- | --- |
| create, one at a time | | 55,000 |
| create, 10,000 to a call (`CreateMany`) | | 54,000 |
| count every row | 91 ms | |
| count the rows of one journal since a day (indexed) | 58 ms | |
| a page of 80 rows of one account, newest first, read | 11 ms | |
| find one row by a field that is not indexed | 55 ms | |
| totals per journal over every row (`ReadGroup`) | 91 ms | |
| one journal's total per month (`ReadGroup`) | 73 ms | |
| read two fields of every row in a loop (`ForEachBatch`) | 1.2 s | 860,000 |
| search and set one field on an eighth of the rows | 2.3 s | 53,000 |
| change one field row by row on an eighth of the rows | 2.2 s | 58,000 |
| delete an eighth of the rows, 50,000 at a time | 0.5 s | 233,000 |

The process held 32 MB after loading the million rows and 42 MB after reading
every one of them. The two update lines are what PostgreSQL itself takes to
write a new version of 125,000 rows with four indexes; changing them one by one
in a loop costs no more than one statement for all of them.

### Beside Odoo 19

The same table (seven fields, four indexes), the same twelve steps and the same
PostgreSQL server and database settings, with Odoo 19.0 (Python 3.13) doing the work
through its ORM the way an Odoo developer writes it for speed: `create` with a
list, `search_fetch`, `_read_group` ([bench/odoo](bench/odoo/bench_odoo.py)). Both
work as the system user, so neither applies access rules. Odoo was measured on 2026-12-11,
Strata again on 2026-12-12 after the work on saving, two runs each; the figures are the mean
of the two.

| What | Odoo 19 | Strata | Strata is |
| --- | --- | --- | --- |
| create, one at a time | 2,500 a second | 55,000 a second | 22 times faster |
| create, 10,000 to a call | 13,800 a second | 54,300 a second | 3.9 times faster |
| read two fields of every row in a loop | 380,000 a second | 712,000 a second | 1.9 times faster |
| search and set one field on an eighth of the rows | 4.7 s | 2.4 s | 2.0 times faster |
| change one field row by row on an eighth of the rows | 7.7 s | 3.7 s (2.5 and 4.9) | 2.1 times faster |
| delete an eighth of the rows, 50,000 at a time | 2.3 s | 1.0 s (0.8 and 1.2) | 2.3 times faster |
| count rows of one journal since a day (indexed) | 85 ms | 72 ms | the same |
| a page of 80 rows of one account, newest first, read | 8.9 ms | 7.8 ms | the same |
| find one row by a field that is not indexed | 60 ms | 63 ms | the same |
| totals per journal over every row | 105 ms | 97 ms | the same |
| one journal's total per month | 67 ms | 68 ms | the same |
| the whole run | 97 s | 27 s | 3.6 times faster |
| most memory held | 143 MB | 77 MB | a little over half |

Where PostgreSQL does the work (counts, totals, a page, a search) there is nothing
to choose between them: both send one statement and wait. Where the framework does
the work, Strata is two to four times faster, and no more than that, because most of
those seconds are PostgreSQL writing rows and indexes: 18 of the 27 seconds are the
million rows going in. Records made one at a time are the exception: they wait in memory
and go to the database together, so a loop costs what one call with a list does.
"Count every row" is left out: straight after the load it measures PostgreSQL tidying up.

### Beside Odoo 19, on records already loaded

The table above times the database. This one times what an app's own code costs once the
records are in memory: 1,000,000 records of a model with a stored computed field and a method
that two more apps extend ([bench/Ops.cpp](bench/Ops.cpp), `strata_ops`), and the same model
and steps in Odoo 19.0 ([bench/odoo/bench_ops.py](bench/odoo/bench_ops.py)). Same PostgreSQL
server, both as the system user, measured on 2026-12-11, taking turns (Odoo twice, Strata
three times); each figure is the mean of the runs' quickest of five. Both sides end with the
same totals.

| What, for each call or record | Odoo 19 | Strata | Strata is |
| --- | --- | --- | --- |
| call a method on a record | 45 ns | 7.0 ns | 6.4 times faster |
| call a method three apps define, each calling the one before | 148 ns | 26 ns | 5.6 times faster |
| read one field of each record in a loop | 540 ns | 14.6 ns | 37 times faster |
| run a rule on each record (a method reading three fields) | 1,330 ns | 37 ns | 36 times faster |
| filtered: keep the records a test says yes to | 584 ns | 47 ns | 12 times faster |
| sorted: put the records in the order of a field | 1,400 ns | 142 ns | 9.9 times faster |
| total of one field over the records | 575 ns | 2.1 ns | 270 times faster |
| one write to every record, the computed field follows, saved | 31,300 ns | 17,600 ns | 1.8 times faster |
| change each of 20,000 records in a loop, the computed field follows, saved | 77,800 ns | 23,900 ns | 3.3 times faster |

Work on records in memory is 6 to 270 times faster. The two lines that end in a save are not:
their time is rows going to PostgreSQL, and there Strata does no better than in the table
above. Odoo keeps the changes of a loop back and sends them together; Strata sends each as
it is made. The last line leaves out one of Strata's three runs, which took 180,000 ns a
record while the database was busy with something else; the other two took 24,500 and 26,100.
With 100,000 records the figures are the same but for filtered and sorted, which are quicker
on the smaller set (28 and 100 ns).

### Long lists

A list shows as many records as there are: scroll, and the rows in sight are there. The table draws some thirty rows
however long it is. The first 80 records are asked for with the screen; how many there are, and the totals under the
columns, come when they are known and nothing waits for them. Scrolling further asks once for the ids of the first
100,000 in order, and then for 80 records at a time where one looks, by their ids; so the order stands still while one
scrolls, and is worked out once ([client/src/longlist.js](client/src/longlist.js),
[client/src/scrolling.js](client/src/scrolling.js)). The arrows go on to the next 100,000.

```mermaid
flowchart LR
    Open["open the list"] -->|"search, 80 records"| Rows["30 rows drawn"]
    Open -.->|"count to 10,000, totals: not waited for"| Foot["the figures"]
    Rows -->|"scroll, the first time"| Ids["100,000 ids, 0.2 s"]
    Ids -->|"stop anywhere"| Near["80 records by id, 7 ms"]
```

Measured on 10,000,000 records (`big_entry` as above, 1.6 GB, with an index for any part of the name and of the
journal), PostgreSQL 19 with its default settings, on a desktop busy with other work, the two taking turns, 2026-12-13.
Strata's times are whole requests over HTTP as a logged-in administrator ([bench/lists](bench/lists/lists.mjs)); Odoo's
are its own methods for the list screen called in its shell, without HTTP ([bench_lists.py](bench/odoo/bench_lists.py)).

| What | Odoo 19 | Strata |
| --- | --- | --- |
| open the list: the first 80, and the count to 10,000 | 4 ms | 7 ms and 5 ms |
| the ids of the first 100,000, in order | | 215 ms |
| 80 records in the middle, while scrolling | 3,300 to 5,200 ms (page at 5,000,000) | 7 ms |
| the page at 5,000,000, with the arrows | 3,300 to 5,200 ms | 1,220 ms |
| sort by a column with an index | 5 ms | 17 ms (ties in a fixed order, which Odoo leaves open) |
| sort by a column without one | 1,470 ms | 1,060 ms |
| a word many records have, and the count | 87 ms | 6 ms and 82 ms |
| a word few records have, and the count | 111 ms | 98 ms (11,000 ms without the index) |
| group by journal, with totals | 1,450 ms | 1,470 ms |
| group by month, with totals | 1,970 ms | 1,910 ms |

A field people type in the search box of a long table is declared with `TextIndex()` (Odoo: `index='trigram'`): the
database then finds any part of its text without going through the table. It uses PostgreSQL's own `pg_trgm`, which
comes with the server (on Linux in the package `postgresql-contrib`); without it everything works, only slower. Names
of contacts, orders, projects and tasks have it, and contacts' email. The search looks in all the fields it is asked
for, so one of them without an index makes the index of the others of no use.

## Data files, upgrades and translations

An app's folder holds more than code. The build packs all of it into the app's
library, so an app is still one file to hand around:

```
apps/sale/
  app.json             name, version, depends, and "data": ["data/sale_data.xml"]
  Sale.h  Sale.cpp     models
  data/sale_data.xml   records to load, in Odoo's format
  i18n/fr.po           the app's texts in French
```

```mermaid
flowchart LR
    Open[database opened,<br>or app installed] --> New{app new to<br>this database?}
    New -- yes --> Load[load its data files]
    New -- no --> Older{stored version<br>older than app.json?}
    Older -- no --> Done[nothing to do]
    Older -- yes --> Steps[run App.Migrate steps<br>between the two versions]
    Steps --> Load
    Load --> Drop[records no longer in<br>the files are removed]
    Drop --> Save[version stored in<br>ir.module.module]
```

### Data files

The XML is Odoo's. Each record has an id; loading the file again finds the
record through it and updates it, so nothing is made twice:

```xml
<odoo>
    <record id="seq_sale_order" model="ir.sequence">
        <field name="name">Sales Order</field>
        <field name="code">sale.order</field>
        <field name="prefix">S</field>
        <field name="padding">5</field>
        <field name="company_id" eval="False"/>
    </record>
    <record id="team_web" model="crm.team">
        <field name="name">Website</field>
        <field name="currency_id" ref="base.EUR"/>
        <field name="member_ids" eval="[(6, 0, [ref('user_ada'), ref('user_bob')])]"/>
    </record>
</odoo>
```

| In a file | What it does |
| --- | --- |
| `<field name="x">text</field>` | the value, read as the field's type (number, date, true/false, text) |
| `ref="app.id"` | another record, by its id (`id` alone: this app's) |
| `eval="..."` | `True`, `False`, `None`, numbers, texts, `ref('id')`, lists, and the commands `(0, 0, {...})`, `(4, id)`, `(6, 0, [ids])`, `Command.link(...)` |
| `<function model="m" name="method"/>` | calls a method of the model |
| `<delete id="app.id"/>` | removes a record an older version made |
| `data/res.partner.tag.csv` | a CSV file named after its model: a column per field, `id` for the record's id, `field/id` for links |

In code, `Env().Ref("base.USD")` is the record with that id (Odoo's `env.ref`).
A mistake in a file stops the install with the app, the file and the reason,
and nothing of the app is left behind.

Strata has no `noupdate`. A record that came from a file follows the file on
every upgrade. What people are meant to change afterwards is made in code (an
`App.OnInstall` hook), and `FIrModelData::Assign(Env, "app.id", Record)` gives
such a record an id that upgrades leave alone.

### Upgrades

Raise `"version"` in `app.json`. The next time a database that has the app is
opened, new fields get their columns, the steps between the two versions run,
oldest first, and the data files load again:

```cpp
STRATA_APP()
{
	App.Register<FSaleOrder>();
	App.Migrate("1.2", [](FEnv Env)
	{
		// runs once, on databases that had the app at a version before 1.2
		FRecordset Old = Base::Search(Env["sale.order"], FDomain{{"state", ST_EQ, "sent"}});
		Base::Write(Old, Env.Vals({{"state", "draft"}}));
	});
}
```

`strata serve ... --upgrade sale` (or `Host::Upgrade`) loads an app's data
files again without a version change.

### Sequences, scheduled jobs, system parameters

```cpp
Order.Name = FIrSequence::Next(Env(), "sale.order");     // "S00042"; each number is given once, with no gaps
Cast<FIrConfigParameter>(Env()["ir.config_parameter"]).SetParam("web.base.url", "https://example.com");
```

A scheduled job is a record of `ir.cron` that names a model and a method
(`<field name="model">sale.order</field><field name="method">_cron_remind</field>`),
how often, and when next. `strata serve` runs the jobs that are due every
minute, each in a transaction of its own; one that fails is undone and its
error is kept on its record.

### Settings

What an administrator or a person chooses is a field of one of two models, declared like any
other field. The values are rows of one table, `ir.setting`, so every setting of every app can
be listed and searched.

```cpp
// _inherit = 'res.config.settings': kept per company, or for the whole database
struct FSaleSettings : Strata::TExtend<FSaleSettings, Strata::FResConfigSettings>
{
    Strata::FFloat DefaultCredit = Float("default_credit").String("Default credit limit").Default(100.0);
    Strata::FChar ApiToken = Char("sale_api_token").Secret();                                 // kept, used, never sent back
    Strata::FChar ShopUrl = Char("sale_shop_url").ForDatabase().Replaces("sale.shop_url");    // takes over that system parameter's value
};
// _inherit = 'res.users.settings': each user's own
Env().Setting("default_credit").AsFloat();   // for the company the work is done for
Env().SetSetting("default_credit", 250.0);   // needs the right to change settings, unless under Sudo()
```

```mermaid
flowchart LR
    Ask["Env().Setting('default_credit')<br/>working in the branch Dallas"] --> Own{"a value kept<br/>for Dallas?"}
    Own -- yes --> Value["that value"]
    Own -- no --> Parent{"for its parent<br/>company?"}
    Parent -- yes --> Value
    Parent -- no --> Start["the row every company starts with<br/>(made at install from Default())"]
    Start --> Value
```

- **Whose a value is**: a field of `res.config.settings` is each company's, with `.ForDatabase()` one for the
  whole database; a field of `res.users.settings` is each user's. A company with no value of its own uses its
  parent company's, then the one every company starts with. A value emptied is that company's own "nothing".
- **Kept as**: a row of `ir.setting` per setting (`scope` "default"), made when the app is installed, and one per
  company ("company,3") or user ("user,5") that chose. A changed `Default()` in an update leaves stored values
  alone; rows of settings the app no longer declares, and values that no longer fit, go at the upgrade; an
  uninstall takes the app's rows along. Rows are written by Strata only.
- **Who**: `res.config.settings` is read and changed by the Settings role (`base.group_system`), for a company
  they work in; `res.users.settings` by every internal user, for themselves. `.Groups(...)` keeps a setting for
  some roles. Code reads any setting; changing one as a user needs the same rights.
- **Secrets**: `.Secret()` on a Char or Text. A screen is told only that there is a value (`********`); sending
  that back changes nothing. No route sends the value.
- **A setting never installs an app or gives a role.** A yes-or-no setting can stand for a role name in
  `groups="..."` with `.ImpliedGroup("base.group_multi_company")`: where a field, view part or menu asks for
  that role, the setting answers for everyone. Multi-company is such a switch, off in a new database: everyone
  then works in the company they start in, and no screen shows a company.
- `default_get` gives a screen the values in force and `set_values` keeps what it sends, all or none.
  A declaration that cannot be kept (a computed field, a secret with a default, a required one without) fails
  the install, naming it.

Base's own: multi-company, the shortest password (8 or more), the days a login lasts, and how dates, times and
numbers read (the company's; each person may choose their own under Preferences, with their time zone).
`ir.config_parameter` stays for keys no app declares.

### Branches

A branch is a company with a parent (`res.company.parent_id`), as in Odoo. The Settings role switches them on
(Settings, Branches); until then no screen speaks of them.

```mermaid
flowchart TD
    Beta["Beta<br/>contacts, rates, settings"] -- "what it shares" --> North["Beta North"]
    Beta -- "what it shares" --> South["Beta South"]
    North --> Dock["Beta Dock"]
    North -. "nothing" .-> South
    North -. "its orders stay its own" .-> Beta
```

- **What a branch has from above**: contacts and currency rates of every company above it, its parent's currency
  (always), and each setting it keeps no value of its own for. Never anything of a sibling or of a company below.
- **In a rule**: `{"company_ids", ST_PARENT_OF, UserCompanies}` is "of the companies worked in, or of one above them";
  `ST_IN` stays "of exactly those". A link marked `CheckCompany()` may go to a record of a company above.
- **The tree does not change**: where a company stands is said when it is made. Archiving a company archives its
  branches; a company with branches cannot be deleted.
- **Who**: a branch is given to a user like any company. Someone who has only the branch sees its parents' names in
  the picker, to know where it stands, and never learns of the other branches. Ticking a company ticks the
  branches of it the person has.

### Translations

Texts are done the way Unreal does them: the English in the code is the
source, and each language is one table.

```cpp
#define LOCTEXT_NAMESPACE "Sale"

throw FError(LOCTEXT("OverLimit", "The order is over the customer's credit limit"));
std::string Text = FLocText::Format(LOCTEXT("LineCount", "Order {0} has {1} lines"), Name, Count);
```

```
strata gather apps/sale build/apps
```

collects every `LOCTEXT` in the app's source, and the labels, help texts and
choices of its models, into `i18n/sale.pot`, and brings each `i18n/<language>.po`
in line with it: what is translated stays, new texts are added empty, and a
text whose English changed is asked for again. Until it is translated again
the English shows, never a translation of the old sentence.

The language is the context value `lang` (`"context": {"lang": "fr_BE"}` on a
request; `fr_BE` falls back to `fr`). Errors thrown with `LOCTEXT` and what
`fields_get` returns come back in it. A link whose records have a `color` says `"colored": true`.

The base app ships the common currencies under Odoo's ids (`base.USD`,
`base.EUR`, ...) and a first company (`base.main_company`).

## Views, actions and menus

Screens are Odoo's XML, kept in `ir.ui.view` and shipped as data files. A view
names its model; the kind of view is its outermost element.

```xml
<record id="view_order_form" model="ir.ui.view">
    <field name="name">sale.order.form</field>
    <field name="model">sale.order</field>
    <field name="arch" type="xml">
        <form string="Sales Order">
            <header>
                <button name="confirm" string="Confirm" type="object" invisible="state != 'draft'"/>
                <field name="state" widget="statusbar"/>
            </header>
            <sheet>
                <group name="order">
                    <field name="name" readonly="1"/>
                    <field name="partner_id"/>
                </group>
                <notebook>
                    <page string="Order Lines" name="lines">
                        <field name="line_ids">
                            <list editable="bottom"><field name="name"/><field name="price"/></list>
                        </field>
                    </page>
                </notebook>
            </sheet>
        </form>
    </field>
</record>

<record id="action_orders" model="ir.actions.act_window">
    <field name="name">Orders</field>
    <field name="res_model">sale.order</field>
    <field name="view_mode">list,form</field>
</record>

<menuitem id="menu_sale_root" name="Sales" sequence="20">
    <menuitem id="menu_orders" action="action_orders"/>
</menuitem>
```

Any app can change any other app's screen. A view with `inherit_id` holds
changes, each naming a place in the other view:

```xml
<record id="view_partner_form_sale" model="ir.ui.view">
    <field name="name">res.partner.form.sale</field>
    <field name="model">res.partner</field>
    <field name="inherit_id" ref="contacts.view_partner_form"/>
    <field name="arch" type="xml">
        <data>
            <xpath expr="//group[@name='contact']" position="inside">
                <field name="credit_limit"/>
            </xpath>
            <field name="kind" position="after">
                <field name="revenue"/>
            </field>
        </data>
    </field>
</record>
```

```mermaid
flowchart LR
    Base["contacts: view_partner_form"] --> Combine
    Sale["sale: adds credit_limit, an Orders page"] --> Combine
    Other["any other app's changes,<br>lowest priority number first"] --> Combine
    Combine["get_view: one XML,<br>every change applied"] --> Client["what the client draws"]
```

| `position` | What happens at the place named |
| --- | --- |
| `inside` (the default) | what the change holds is added at the end, inside |
| `after`, `before` | it is put next to it |
| `replace` | it takes its place (nothing inside: the element is removed) |
| `attributes` | `<attribute name="readonly">1</attribute>` sets one; `add=` and `remove=` change a list like `class` |
| `move` | on an element inside a change: the element it names is moved there instead of copied |

A view is checked when it is saved, which for a data file means at install:
well-formed XML, every change finds its place, every `<field>` is a field of
the model (inside a list of lines, of the lines' model). A mistake stops the
install with the view's name and the reason. Changing a view so that another
app's changes no longer fit is refused the same way. When an app is
uninstalled, its changes to other apps' screens go with it.

A model nobody wrote a view for still shows: `get_view` makes a plain list,
form and search from its fields.

| For a client | |
| --- | --- |
| `GET /api/menus` | the menu as a tree; each entry has its action's model and id |
| `GET /api/actions/<id>` | a window action: model, kinds of view, conditions and context as JSON |
| `POST /api/models/<model>/get_views` | `{"views": [[false, "list"], [false, "form"], [false, "search"]]}` gives each view's XML, combined, the model's fields, and `may`: which of create, write and unlink the user's roles allow, so that a client shows no button for the rest |

In C++, `Base::GetView(Env["sale.order"], 0, "form")` gives the same. Add
`"context": {"lang": "fr"}` (POST) for menus, action names, labels and the
texts in views in another language; `strata gather` collects all of them.
Conditions written the Odoo way (`domain="[('state', '=', 'draft')]"`) are kept
and, where they are plain values, also given as JSON in `domain-json`. Words
written between a view's tags are gathered and translated like its labels.

**Charts and pivot tables** are `<graph>` and `<pivot>` views, in Odoo's XML: `<field name="amount_total" type="measure"/>`
for what is added up, `type="row"` and `type="col"` in a pivot, other fields of a graph for what it groups by,
`interval="month"` on a date, `invisible="1"` to leave a field out of the choices. The database adds up, in one
question per level; the client never loads the records for it. A bar, a slice or a cell opens the records it counts.
A view that measures something that cannot be added up, or groups by something not stored, is refused when it is saved.

**Calendars and Gantt charts** are `<calendar>` and `<gantt>` views, with Odoo's attributes: `date_start`, `date_stop`
(or, in a calendar, `date_delay`, hours), `all_day`, `color` (a number, a choice or a link), `mode` or `default_scale`
(year, quarter, month, week, day, hour), `scales`, `quick_create="0"`, and in a Gantt chart `default_group_by`, `progress`
(a percentage), `dependency_field` and `dependency_inverted_field` (what a record waits for, and what waits for it: the
arrows). The fields inside are what a bar and its card show. With more than 1,000 records in sight their numbers are
shown instead, counted by the database.

**A board** is a kanban view: its card is written in `<card>` and the menu of a card in `<menu>` (there is no QWeb:
no layout holds code), with `default_group_by`, `highlight_color`, `quick_create`, `<progressbar>`. Two things on the server are for it:

| | |
| --- | --- |
| `GroupExpand("<method>")` on a many2one | groups with no records are shown as well: the method gives the records to show (a project's stages). `read_group` asks for them with `"expand": true` |
| `POST /api/models/<model>/resequence` | `{"ids": [...], "moved": {"id": 7, "values": {"stage_id": 3}}}`: puts those records in this order by the model's `sequence` (or another whole number `"field"`), and gives the one that was moved its new values (the column it was dropped in) in the same step. The list may be the top of a longer one: the last keeps its number, those above get lower ones where they must, and what was not sent stays below |

A button with `type="action"` and `name="%(app.action)d"` opens another screen from a record, with the
record's `active_id` in its conditions and defaults. In a search view, filters next to each other are
alternatives; a `<separator/>` starts a set that must hold as well, as in Odoo.

**The sample app Project** (`apps/project`) is made of these: projects, tasks with stages, tags, deadlines and
people, each project open to every project user or private to those invited. `apps/project_demo` fills it with
5 projects and about 200 tasks, and has a method that makes a million.

### The chatter: messages, changes and activities on a record

A model that takes the mixins of the app `mail` has a chatter. It is three lines: the parents, the
fields whose changes are told, and one tag in the form.

```cpp
struct FTask : Strata::TModel<FTask>
{
	static constexpr auto _name = "project.task";
	static constexpr auto _inherit = "mail.thread, mail.activity.mixin";

	Strata::FMany2one StageId = Many2one("stage_id", "project.task.type").Tracking();        // a change is told
	Strata::FMany2many UserIds = Many2many("user_ids", "res.users").Tracking().Assigns();    // and these people follow
};
```

```xml
<form> <sheet> ... </sheet> <chatter/> </form>
```

Odoo keeps the messages of all models in one table, `mail_message`, with the model's name and the record's
number in two plain columns. Here **each model has tables of its own, with a real link**:

```mermaid
flowchart LR
    T["project.task"] -->|message_ids| M["project.task.message<br>res_id &rarr; project.task"]
    T -->|activity_ids| A["project.task.activity<br>res_id &rarr; project.task"]
    T -->|message_follower_ids| F["project_task_follower_rel"]
    O["sale.order"] -->|message_ids| N["sale.order.message<br>res_id &rarr; sale.order"]
    M -.->|"who is told"| I["mail.notification<br>one's inbox"]
    N -.-> I
```

The database keeps the links true and takes the messages along when a record is deleted; a million messages on
tasks slow no order down; and who may read a message needs no rule of its own: whoever may read the record.

| What | Who may |
|---|---|
| read messages and activities, comment, write a note, follow | whoever may open the record |
| plan, change, tick off an activity | whoever may change the record |
| change or delete a comment or a note | the one who wrote it |
| be named with `@`, be given an activity | whoever may open the record; nobody else is offered |
| see the old and new value of a field kept for some roles | those roles |

Messages are written by the methods `message_post(body, "comment" or "note", [user ids])`, `message_update`,
`message_delete`, `message_subscribe` and `message_unsubscribe` only; a plain `create` on them is refused for
everybody, so nobody writes in another's name. A comment goes to the followers' inboxes, a note only to the people it
names. An inbox entry holds no text: it is read from the record when the person looks, and one who may not open
the record any more sees nothing of it. Nothing is sent by email. `tracking_disable` in the context keeps all of it
silent, for imports and made-up records.

**What the framework has for it**, for other apps with the same need:

| | |
|---|---|
| `One2many("message_ids", "mail.message", "res_id").OwnTable()` | on an abstract model: each model that takes it gets a model of the abstract line's shape of its own, named `<model>.<last word>`, whose rights are those of the record it belongs to |
| `_by_code = true` | the model is written by its methods under sudo alone, whatever the access rights say |
| `Relation("%_follower_rel", ...)` | `%` is the model's own table, so that each has its own relation table |
| `.Tracking()`, `.Assigns()`, `FieldsWith("tracking")` | marks on fields, and the fields with a mark that the user may see |
| `Records.AllowedFor(uid, EPerm::Read)` | those of the records another user may read |

A view of type `activity` shows what is planned as a table, a record a line and a kind of activity a column:
`<activity><field name="project_id"/></activity>`, and `activity` in the action's `view_mode`.

## The web client

`client/` is a Vue 3 application that draws the installed apps from what the
server sends: the menu, the window actions and the views. An app gets its
screens by shipping views; nothing is written in JavaScript per app.

```
cd client
npm install
npm run build
cd ..
build/strata serve build/apps --install sale --client client/dist
```

The Settings screen is laid out as Odoo's: the apps down the left, each app's settings in blocks, a box that
searches all of them, Save and Discard always in the same place, and a question (Save, Stay Here, Discard) on
leaving with changes. An app gets its page by adding an `<app>` with `<block>` and `<setting>` elements to
`base.res_config_settings_view_form`. "Preferences" in the user menu is the same screen for a person's own
settings. Moments are kept in UTC to the second and shown on the person's clock, in their formats; a view
says how exact with `precision="minute"` (second, minute, hour, day) or Odoo's
`options="{'show_seconds': False}"`. Leaving a record with changes saves it, as in Odoo.

Then open `http://127.0.0.1:8700/` and log in: the first time as `admin` with the password
`admin`, which the next screen has you replace. While working on the client itself, run
`strata serve build/apps --install sale` and, in `client/`, `npm run dev`:
the pages reload as you edit and `/api` goes to the server.

```mermaid
flowchart LR
    Login["Login, then a new password<br>if the server asks for one"] -->|/api/session| Home
    Home["Home: the apps"] -->|/api/menus| Menu["an app's menu"]
    Menu -->|/api/actions/id| Action["window action"]
    Action -->|get_views| Screens["list, form and search views + fields"]
    Screens --> List["List: search, filters, group by,<br>sort, scroll through all"]
    Screens --> Form["Form: fields by type, lines,<br>buttons, onchange"]
    List -->|search, count, read_group| Server[(Strata)]
    Form -->|read, create, write, call, onchange| Server
```

| Screen | What it does |
| --- | --- |
| Login | a login and a password; a wrong one says so, after the wait the server imposes. The session is a cookie the page's scripts cannot read; the client keeps nothing of it. When a session ends in the middle of work, this screen comes back and the work continues where it was |
| New password | shown before anything else when the server asks for it (the first login, a password someone else gave), and from the user menu in the bar, which also logs out |
| Home | every app the user has a menu of, as a grid of icons; type to narrow, Enter opens the first |
| Board (kanban) | the kanban view's cards in columns by any field or day. Cards load as a column is scrolled; a card dragged to another column or place is saved at once, with Undo in the message; a column whose records are stages can be renamed, folded, moved, added and deleted by whoever may change stages. Coming back to a board finds it where it was left |
| List | the list view's columns, and as many records as there are to scroll through (see "Long lists"); text search, filters and group-by from the search view; click a heading to sort; sums where the view says `sum=`; tick rows, or all of them with the box in the heading (to 100,000), to delete |
| Form | the form view: header buttons and status bar, groups, notebook pages; `invisible=`, `readonly=` and `required=` conditions are worked out as you type; Save and Discard appear once something changed |
| Fields | text, numbers, yes/no, choices, dates; a many2one looks records up as you type; a reference asks which kind of record first; a many2many shows as tags; a one2many shows as lines, typed in place when its list is `editable` |
| Breadcrumbs | above a record: the screens the person came through (the list, then each record a link was followed from), each a way back |
| Company picker | in the bar, for someone with more than one company: tick the companies to work in, click a name to work in that one alone |
| Settings | for whoever manages users (Access Rights): Users, Roles and Companies, below |
| My account | from the user menu, for everyone: a new password, where they are logged in (each login can be ended), and the person's own API keys (made with the password given again, shown once, taken away) |

**Settings** is base's own app, drawn from base's views like any other. A user's form
has their name and login, the companies they work in and the one they start in, their roles, and a page to give them a password
(typed, or made up by the server and shown once; they choose their own at the next
login), to see and take away their API keys, and to see and end their logins. Roles are chosen one line per app, as
in Odoo: "Sales: None / User: Own Documents Only / User: All Documents / Administrator",
so two levels of one app are never held together; a role under no heading is a tick
box, and a role that comes with a held one shows as held and says which role brings
it. A role's page is for looking and assigning (the owner's decision): it shows what
the role is for, what it is built on, who holds it (which can be changed there), and
what it may do, counted with the roles it is built on: a line per kind of record with
see, change, make and delete, then the rules that say which records it reaches. What
a role may do comes from the apps, so the list and the form offer no New and no
Delete. A form of a model with an `active` field has an Archive button, and the
user list a filter for the archived.

A view can leave out what its screen offers: `create="0"`, `edit="0"` and `delete="0"`
on a `<list>` or `<form>`, as in Odoo. That takes buttons away and never adds any: the
server decides what a user may do. `<widget name="..."/>` in a form places a part that
is no field; the client has `user_access` (a user's password and keys), and the field
widgets `roles` (on a many2many of roles) and `role_rights` (on a role's
`access_summary`).

**The address is where the person is.** `#/a/6` is the list of window action 6,
`#/a/6/12` record 12 in it, and `#/a/6/12/m/res.partner/7` the contact reached from that
record through a link: the arrow beside a many2one opens the record it points at (the
server says with the field, as `open`, whether the person may read such records; without
it there is no arrow), after saving what was typed, as Odoo does. What the list shows
(the search, the filters, the grouping, the order, the page) is in the address too, and
stays there under the records opened from it. So the browser's back and forward buttons
walk the screens one by one, a breadcrumb or the back button returns to the list exactly
as it was left, and a copied address opens the same screen. Each search, filter,
grouping, sort and page turned is a step of its own, so back leads through them in
turn. The open page of
a form's notebook is remembered while the client is open.

```mermaid
flowchart LR
    L["list<br>#/a/6?q=ada&p=80"] -->|click a row| R["record<br>#/a/6/12"]
    R -->|arrow beside a link| K["linked record<br>#/a/6/12/m/res.partner/7"]
    K -->|breadcrumb or back| R
    R -->|breadcrumb or back| L
    K -->|breadcrumb of the list| L
```

It is dark by default; the button in the bar switches to light. The language
box lists the languages the apps have texts for.

The client moves, and every movement is one of a small shared set, so a screen
gets them by being built from the same pieces and never by rules of its own:

| Movement | Where |
| --- | --- |
| a screen slides in from the right when going deeper (home, list, record), from the left when coming back | every screen |
| items appear one after another | the home grid's icons, a list's rows and groups |
| a number counts to its new value, on from what was last shown in the same place | a list's totals and count, a form's computed numbers |
| a tick fades in and out beside Save | a form |
| a button gives under the press; menus and the filter panel drop in; messages slide in | everywhere |
| a thin line runs under the top edge while the server is asked, unless it answers at once | everywhere |

`motion.js` says which way a screen comes in, how far apart items start and how
a count runs; the keyframes and timings are the "motion" part of `style.css`;
`CountUp.vue` is the counting number. Someone whose system asks for less motion
gets none.

A list never asks for more than the page on screen (80 records unless the
action says otherwise), a look-up asks for eight matches, and groups are
counted by the database, so it stays usable on tables with millions of rows.

Its own pieces live in `client/src`: `xml.js` reads a view, `pyexpr.js` works
out conditions such as `state != 'draft'`, `domain.js` joins search
conditions, `motion.js` holds how the client moves, `trail.js` reads and writes the address, `companies.js` works out what the company picker asks for, `roles.js` works out the lines a user's roles
are chosen on, and `components/` holds the screens as `.vue` files. `npm test`
runs their tests.

The pages are served with a content policy: the browser runs only the scripts
that came from the server and shows the pages in no other site's frame. Text
from records is always put on screen as text.

## App dependencies

```json
{
  "name": "loyalty",
  "version": "1.3",
  "depends": ["contacts 1.2"],
  "after": ["sale"]
}
```

`"contacts 1.2"` takes contacts 1.2 or newer, below 2.0; `"contacts"` takes any version. `"after"`
needs nothing: when sale is installed too, loyalty is set up after it (its overrides run first), and
when it is not, nothing happens. Apps are set up after what they depend on and what they name in
`"after"`; where that leaves a choice, the first by name goes next. Two apps that depend on each other,
directly or not, are refused with the circle named.

The build writes into each library the fingerprint of its headers and, for every app it depends on,
the version and fingerprint it was built against. When the apps meet:

```mermaid
flowchart TD
    Lib[an app's library] --> Abi{built for this<br>interface version?}
    Abi -- no --> Stale[stale: not mounted]
    Abi -- yes --> Major{built against the same major<br>version of each app it needs?}
    Major -- no --> Break[real break: refused]
    Major -- yes --> Same{same version and headers?}
    Same -- yes --> Runs[runs]
    Same -- no --> Warn[runs with a loud warning, until<br>the admin rebuilds it, runs it anyway<br>or switches it off]
```

Opening a database checks every installed app at once, and does not open while any of these holds:
its library is missing or stale, older than the version the database has, needs what is not there, or
breaks against what it was built on. An app that an installed one has come to need since its last version is
installed along, with a note. Switching an app off keeps out what it was built against, not its
library: a stale or older library keeps the database shut until the right one is mounted. An app whose
library is lost for good can be switched off too, and the database then opens without it, its records kept.
Every problem is listed, framed in `!` so nobody misses it:

```
strata apps check build/apps --db postgres:dbname=mydb                    # what is wrong, per app
strata apps check build/apps --db postgres:dbname=mydb --off sale         # kept out at start, records stay
strata apps check build/apps --db postgres:dbname=mydb --on sale          # back in, with what it needs
strata apps check build/apps --db postgres:dbname=mydb --run-anyway sale  # accept this mismatch, not the next
strata apps check build/apps --rebuild sale                               # cmake --build, then check again
strata apps check build/apps                                              # every mounted app, no database
```

The choices are kept in the database (`ir.config_parameter`, `strata.apps.<app>`). A switched-off app
stays installed: its tables and records are kept, and nothing of it runs or shows (what its data files
put in other apps' models, such as its menus and its changes to their screens, is left out of every
search until it is back); the apps that need it are switched off with it. A real break cannot be run
anyway. The check also lists every spot where only the apps' names decided the order: two apps that
override the same method or field, subscribe to the same event, give the same record in their data
files, or change the same screen at the same priority; `"after"` decides it instead.

### Apps while the server runs

```mermaid
flowchart LR
    File["a library put into the apps folder,<br>on the server's own disk"] -->|Look for new apps| Safe{built with the protections<br>the server has, for this interface?}
    Safe -- no --> Refused["refused, with the reason;<br>run anyway, for that one app,<br>when only protections are missing"]
    Safe -- yes --> Waits[not installed,<br>or a newer version that waits]
    Waits -->|Install, Upgrade| Alone["running requests finish (30 s at most),<br>new ones wait a moment"]
    Alone --> Runs[runs, for everybody]
    Alone -- it fails --> Before[as it was before, with the reason]
```

The Apps screen (home, for whoever holds Settings) lists every app in the folder with Install, Upgrade and
Uninstall. Nobody is logged out. A library is never taken from a browser. A newer version is a file of its own beside the
old one (`sale-1.3.dll` beside `sale.dll`), because a library in use cannot be overwritten; it runs from the moment
Upgrade is pressed, and the older file can go once the server has been started again. Uninstalling takes away the
app's screens, menus and what it added to other apps, and deletes its tables with all their records: the screen says how
many of what, and asks for the app's name to be typed. There is no way back but a backup. Other people's open pages show
the old menus until they are loaded again. (An app whose file is missing when the server starts is another matter: the
server does not start until an administrator switches the app off, and its records are kept.)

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
and the composed models, fields and method chains. `Host::CheckApps`, `Host::CheckMountedApps`,
`Host::ChooseForApp` and `Host::NameDecided` are what `strata apps check` uses.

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
App.Model("res.users").Field("group_ids", Many2many("res.groups").Relation("res_groups_users_rel", "uid", "gid")); // its table and columns named, as Odoo's relation, column1, column2
```

Read them as records with a `TField<FRecordset>` key or `Record.Related("line_ids")`.
Write them through `write` like any field: `FValue::Ids(...)` replaces the list,
`FValue::Link(...)` adds, `FValue::Unlink(...)` removes. A one-to-many is changed by
writing the children's link field, so their own `write` overrides run. Declaring
a many-to-many back from the other model shows the same links from that side.
Without `Relation()`, the table is Odoo's `<table>_<table>_rel`, sorted, with a
`<table>_id` column for each side; when columns are named, the other side names
the same two the other way round, and anything else is refused at install. A relation
table already in the database (kept from an app that left) is taken only with the same
two columns; under other names the install is refused, so its old links are never read as new ones.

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
Records can be ordered by any stored field of the model, and by those of the record it
delegates to. Ordering by a link puts records in the order of what they link to, as its
model sorts itself (orders by customer: by the customers' names); those without one come last.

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

A compute method can also give a list of records (a `One2many` or `Many2many`
with `.Compute(...)`; such a list is not stored). A computed field with
`.Inverse("_inverse_x")` can be set: the records take the value and the method
carries it over to the fields it is worked out from. A related field declared
with `.Readonly(false)` writes the value to the record it reads it from.
Only a computed field that can be set may be `.Required()` (as `res.company.name`, its
contact's name): an empty value given to it is refused; what it works out is not checked.

**A worked-out value a person may overwrite**: `.Stored().Readonly(false)` without an inverse. The form fills it in
while one types, the person may change it, and what was given stays until something it depends on changes. This is
what Odoo uses in place of most `onchange` methods.

```cpp
FFloat Price = Float("price").Compute("_compute_price").Depends({"product_id"}).Store().Readonly(false);
```

**`Depends` is checked.** A compute method that reads a field its `Depends` does not name stops with an error that
says which one, the first time it does so, in every build: its value would be wrong once that field changes. Its own
fields, who created or changed the record and when, and models no path of `Depends` touches are not asked about.

**A field's old name** still reads and writes it: `.RenamedFrom("old_name")`. The column is renamed when the app is
upgraded, and nothing in it is lost.

### When something changes

A method can be told when fields of its model changed, with what they held before. It runs once for all the records
that changed, at the latest before the next search or the commit, however the change was made: a write, an import, a
value worked out again. A field set and set back is not told of, and neither is a deleted record. For a new record
every value counts as a change from empty.

```cpp
STRATA_AFTER_CHANGE("_after_state", AfterState, "state")
void AfterState_Implementation()
{
	for (FSaleOrder& Order : *this)
	{
		if (Order.State == "sale" && Order.Before("state").AsStr() != "sale")
		{
			Order.ReserveStock();
		}
	}
}
```

What it changes itself is told of in turn; methods that keep setting each other off are stopped after 50 rounds.
Only values stored with the record can be followed, not lists.

## Remote calls

```
build/strata serve build/apps --install sale --db "postgres:dbname=mydb"   # one server for each database
```

starts a server on `http://127.0.0.1:8700/api`. Every request runs in its own
environment and transaction: it is committed if the request succeeds and
thrown away if it fails. Set `STRATA_DATABASE` instead of `--db` to keep the
storage settings off the command line; without either, records are kept in
memory.

| Request | Body | Answer |
| --- | --- | --- |
| `GET /api`, `/api/apps`, `/api/models` | | the server, its apps (administrators only), the models that are the user's |
| `POST /api/apps/<app>/what_goes` | `{}` | `{"records": [{"model", "description", "count"}]}`: what uninstalling it would delete (administrators only) |
| `POST /api/apps/look`, `/api/apps/<app>/install`, `upgrade`, `uninstall`, `run_anyway` | `{}`; for `uninstall`, `{"confirm": "<app>"}` | `{"apps": [...]}`, every app with its state, the version that waits and why one is refused (administrators only) |
| `GET /api/models/<model>` | | fields (type, label, choices, ...) and methods (arguments, result) |
| `POST /api/models/<model>/search` | `{"domain": [["name", "like", "A%"]], "order": "name desc", "offset": 0, "limit": 100, "fields": ["name"]}` | `{"ids": [...], "more": false, "records": [...]}` |
| `POST /api/models/<model>/count` | `{"domain": [...]}` | `{"count": 42}` |
| `POST /api/models/<model>/read` | `{"ids": [1, 2], "fields": ["name"]}` | `{"records": [{"id": 1, "name": "Ada"}]}` |
| `POST /api/models/<model>/create` | `{"values": {"name": "Ada"}}` | `{"id": 1}` |
| `POST /api/models/<model>/write` | `{"ids": [1], "values": {"name": "Ada L."}}` | `{"ok": true}` |
| | `{"each": [{"id": 1, "values": {...}}, {"id": 2, "values": {...}}]}`: each its own, all or none | `{"ok": true}` |
| `POST /api/models/<model>/unlink` | `{"ids": [1]}` | `{"ok": true}` |
| `POST /api/models/<model>/call/<method>` | `{"ids": [1], "args": [...]}` | `{"result": ...}` |
| `POST /api/models/<model>/export` | `{"domain": [...]` or `"ids": [...], "fields": ["name", "partner_id/city"], "format": "xlsx"}` (or `"csv"`) | `{"name", "data", "rows"}`, the file in base64. For holders of `base.group_allow_export`; only what they may read |
| `POST /api/models/<model>/import` | `{"fields": ["name", "partner_id/id"], "rows": [["Ada", "base.main_partner"]], "mode": "test"}`; `"save"` saves all or nothing, `"good"` the rows that can be | `{"created", "updated", "ids", "failed", "problems": [{"row", "column", "message"}]}` |
| `POST /api/sheets/read` | `{"data": "<base64>"}`, an Excel workbook or a CSV file | `{"sheets", "sheet", "separator", "rows"}` |
| `POST /api/sheets/write` | `{"name", "rows": [[...]], "format"}` | `{"name", "data"}`, rows a client has, as a file |

A request that cannot be carried out answers `{"error": {"message": "...", "name": "UserError"}}`
with status 400 (the request is wrong), 404 (no such model or method), 422 (a
model refused: a missing value, a delete rule, an app's own check) or 409
(the changes could not be saved). `name` is there when a model refused, and is the kind
an app's code throws and catches, by Odoo's names: `FUserError` (any refusal),
`FValidationError` (the values break a rule of the model), `FMissingError` (the record is
gone, status 404) and `FAccessError` (the user may not, status 403).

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

### Logging in

Every request is a user's. It carries the cookie that logging in gave, or an API key;
without one the answer is 401 (`"code": "login_required"`), for every route but the
ones a user logs in and out through.

| Route | What it does |
| --- | --- |
| `POST /api/session/login` `{"login", "password", "code"?, "trust"?}` | opens a session and sets its cookie. `"code"` and `"trust"` are for two-factor login (below). Anything wrong (no such login, wrong password, an archived user, a user with no password, the system user) is answered 401 "Wrong login or password", after the same work |
| `POST /api/session/logout` | ends the session |
| `GET /api/session` | who the request is for: uid, login, name, their companies by name (`companies`) and the ones being worked in (`allowed_company_ids`, the current one first), roles, `is_admin`, `must_change_password` |
| `POST /api/session/companies` `{"ids": [...]}` | the companies to work in from now on, the current one first; kept with the session. One that is not the user's is refused in the same words as one that does not exist |
| `POST /api/session/password` `{"old", "new"}` | a user changes their own password. Their other sessions end, and this one gets a new cookie. `"old"` is not wanted while `must_change_password` is set: they logged in with it a moment ago, and the session reaches nothing else |
| `POST /api/session/password/give` `{"id", "new"?, "password"}` | someone who manages users (Access Rights) gives a user a password, giving their own again. The user must choose a new one at their next login. With no `"new"` the server makes the password up (8 random bytes as 16 characters) and answers it this once as `"password"` |
| `GET /api/session/apikeys` | the user's own API keys, without the keys |
| `POST /api/session/apikeys` `{"name", "password", "expiration"?}` | makes a key and shows it this once |
| `GET /api/session/twofactor` | two-factor login: whether it is on (`on`), asked of the user by the settings (`required`), how many codes written down are left (`codes_left`), and what was lately done to the way they log in (`lately`): codes, passwords, passkeys, API keys and agents, and who did it |
| `POST /api/session/twofactor/begin` `{"password"}` | makes a secret for the user's phone and shows it this once |
| `POST /api/session/twofactor/confirm` `{"code"}` | switches it on with the first code the phone shows, and answers ten codes to write down. The user's other logins end |
| `POST /api/session/twofactor/codes` `{"password"}` | ten new codes; those from before no longer work |
| `POST /api/session/twofactor/off` `{"password", "id"?}` | switches it off: one's own, or for someone who manages users that of user `id`, giving their own password |
| `POST /api/session/twofactor/of` `{"id"}` | for someone who manages users: how it stands for user `id` |
| `GET /api/session/passkeys` | the user's passkeys: name, the server name each was made for, when made and last used |
| `POST /api/session/passkeys/begin` `{"password"}` | what the browser makes a passkey with: `challenge`, `host`, `user`, and the ids of those there are (`known`) |
| `POST /api/session/passkeys` `{"name", "client_data", "authenticator_data", "public_key"}` | keeps the one it made |
| `POST /api/session/passkeys/remove` `{"id", "password"}` | takes one away: one's own, or anyone's for someone who manages users |
| `POST /api/session/passkeys/of` `{"id"}` | for someone who manages users: the passkeys of user `id` |
| `POST /api/session/passkeys/question` | without being logged in: `challenge` and `host`, for `navigator.credentials.get` |
| `POST /api/session/passkeys/login` `{"id", "client_data", "authenticator_data", "signature"}` | logs in with the answer (bytes as URL-safe base64) |
| `GET /api/session/logins` | where the user is logged in: browser, system, address, when last used, which one this is, and until when its browser is asked for no code (`trusted`); then the browsers they logged out in that are still trusted (`ended`) |
| `POST /api/session/logins/end` `{"id"}` or `{"others": true}` | ends a login, or the trust in a browser: one's own, or anyone's for someone who manages users; or every other one of one's own. Not with an API key |
| `POST /api/session/logins/of` `{"id"}` | for someone who manages users: where user `id` is logged in |
| `GET /api/session/agents` | the user's AI agents (`agents`: name, what each may touch, until when, last used, when stopped) and the apps there are to tick (`apps`, each with what it `holds`) |
| `POST /api/session/agents` `{"name", "password", "apps": [{"app", "look", "change", "delete"}], "expiration"?}` | makes an agent and shows its key this once; at most 20 run at a time |
| `POST /api/session/agents/change` `{"id", "password", "apps"}` | gives one other ticks, which count from its next step on |
| `POST /api/session/agents/stop` `{"id"}` | stops one for good: one's own, or anyone's for someone who manages users. No password is asked |
| `POST /api/session/agents/did` `{"id", "before"?}` | what one of one's own agents did: its last 200 changes, and the last 200 lines of what it looked at or was refused. With `"before"`, the id of a change, the 200 changes before that one |
| `POST /api/session/agents/of` `{"id"}` | for someone who manages users: the agents of user `id`, without what they did |
| `POST /api/session/apikeys/revoke` `{"id"}` | takes a key away: one's own, or anyone's for someone who manages users |
| `POST /api/session/apikeys/of` `{"id"}` | for someone who manages users: the API keys of user `id`, without the keys |

**Sessions.** The cookie (`session_id`) is for `/api` only, hidden from scripts
(`HttpOnly`) and never sent for another site's page (`SameSite=Strict`). Its value is 32
random bytes; the database keeps only their SHA-256, so nothing read from the database
logs anyone in. Every login gives a new one, and a session id a browser already had is
never taken up. A session ends after `session_days` without use (Settings; 7 at first), at logout, when its user is
archived, and when their password changes. Sessions are records (`res.users.session`),
so on PostgreSQL they outlive a restart.

**The first login** is `admin` with the password `admin`. Until that password is
changed the session reaches nothing but `/api/session` (403,
`"code": "password_change_required"`). A password has 8 characters or more and is not
the login, `admin`, or the one before. An administrator who is locked out gets a new
one from the console: `strata passwd <apps-folder> <login> --db <storage>`. While it is the one every new
database begins with, it works only on the server's own computer (403, `"code": "first_password"`
elsewhere): everybody knows it. Behind a proxy on that same computer every visitor looks local, so change it
before the proxy lets anybody in.

**Two-factor login** is each person's to switch on, in "My account": they scan a picture with an authenticator
app (any that reads `otpauth://`, RFC 6238) and type the code it shows. From then on the right password alone
is answered 401 `"code": "code_required"`, and the login is sent again with `"code"`. A code is
good for its half minute and the ones beside it, and once. Ten codes to write down take the phone's place, each once;
the database keeps only their SHA-256. With `"trust": true` this browser is asked no code for 90 days. After five
wrong codes in a row the next has to wait a minute, then two, four, up to an hour (429, `"code_locked"`), except in a
browser the person logged in with before; whoever gets that far knows the password, so it is shown to the person
under "lately". A lost phone: a code written down, or whoever manages users switches it off, which is written
down with their name; for an administrator with nobody to ask, `strata passwd ... --two-factor-off` on the
console. The settings can require it of nobody, administrators (Access Rights and up, and whoever has a role that may change who may do what) or everyone: who has not set it
up then reaches nothing else (403, `"two_factor_required"`). API keys need no code: they were made by somebody
who had logged in. The secret the phone holds too has to be kept readable (as in Odoo): no screen or request ever
shows it again, but who can read the database can read it. Setting it up lapses after 10 minutes or five wrong codes.
Ending a login also ends the trust in the browser it was made in. Logging out does not (as in Odoo): the browser then stays in the
list "Where you are logged in", with its date and a button that ends the trust.

**Passkeys** (WebAuthn) stand beside the password; a person uses either. The private half of the key stays on their phone,
computer or security key, which signs a question of the server's after it knew the person by finger, face or PIN. So a
passkey asks for no code, and passes where the settings require two-factor login. The server keeps the public half alone, a
question is good once and for five minutes, and a passkey works only on the server name it was made for, which is what
makes a look-alike site useless. Browsers offer them on `http://localhost`, or over an encrypted connection whose certificate
they trust, reached by a name and not by a number such as `192.168.1.5`, and on the server's own port alone. While a user
has been given a password to change, their passkeys wait too. A new password does not take passkeys, API keys or AI agents away (as in
Odoo): whoever resets a password because somebody else had it looks through all three on the user's page. Those of an archived
user rest, and work again when the user is made active again. Taking a passkey away
ends the logins it opened.

**AI agents** connect over the Model Context Protocol at `POST /api/mcp`, each with a key of its own that its person makes in
"My account". `claude mcp add --transport http strata <address>/api/mcp --header "Authorization: Bearer <key>"` connects
Claude Code; where the server uses the certificate it made itself, the program has to be told to trust it (for Claude Code,
`NODE_EXTRA_CA_CERTS=<the certificate file>`).

| What | How it is held |
| --- | --- |
| what it may do | what its person may, and of that only what they ticked: for each app whether it may look at its records, change them (make them and press their buttons with it), delete them. Asked where every right is asked, so whatever an app's own code does for the agent as its person is held to it too; what that code does under `Sudo()` is the app's, as for a person |
| the database's own records | "Contacts, companies and currencies" is all there is to tick, and companies can only be looked at. Users, roles, keys, settings, apps and agents are never there for one, the administrator's either |
| the contact of a company or of a user | it may look at it (with "Contacts, companies and currencies") and never change or delete it: a company's name is its contact's |
| a link to a record that was not ticked | its name is shown, as on the person's own screen, and nothing more; the agent cannot make such a link, and fields that only repeat something of that record (a customer's email on an order) are not there for it. A number an app works out and keeps on a ticked record is part of that record, whatever it was worked out from |
| its key | opens `/api/mcp` and nothing else, and no other key or cookie opens that. The database keeps its SHA-256. It works until the date given, until it is stopped, and not while its person is archived or has a password to choose |
| stopping it | counts at once: a step that was under way is either saved by then, and on the list, or is not kept. An app's method cannot commit halfway for an agent |
| two-factor login | asked for its person's login and not of the agent, as with API keys: it was made by somebody who had logged in |
| what it did | each change is a line of its own, written down in the transaction that makes it: which tool, model, records and fields, never the values. What it looked at and what it was refused is one line a day for each tool and model, with how often, so that it cannot fill the list; nothing it sends but the names there are and record ids gets into it. Only its person reads the list on their page; whoever administers the database can read the table |

Its tools are `list_models`, `describe_model`, `search_records` (20 records unless it asks for up to 200), `read_records`,
`total_records`, `create_record`, `change_records`, `delete_records` and `call_method`; it is shown only those some tick
allows. A tool works in all the person's companies unless `companies` says which. One message a request, no streams: a `GET`
is answered 405. What a record says is told to the agent as data; no server can promise that a program does not take a text in
a record for an order, so tick what the work needs and no more.

**Wrong passwords** slow the next attempt on that login down: 1 second, then 2, 4, 8,
16, and 30 from there on. The right password is never refused, only answered after the
wait already running; a wait is fixed when its attempt arrives, so more wrong guesses
cannot keep the real user out, and there is no lock-out. A browser that logged in as the
user before (it holds a second cookie, `strata_device`, sent to the session routes only)
has a count of its own, so guesses from elsewhere do not delay the user at their own
desk. At most 4 attempts wait at once for known browsers and 4 for all others, two of one
person at the most; one more
is answered 503 with `Retry-After: 1`. A count is forgotten after 15 minutes without a
wrong guess. A password a logged-in user gives again (to change it, to make a key) is
slowed the same way under a count of that user's own. If the login it was asked from was ended while
it waited, or the person manages users no longer, nothing is done.

**API keys** are for scripts: `Authorization: Bearer <key>`. A key is 20 random bytes
written as 40 characters, kept as its SHA-256 and found by its first 8 characters. It
works as its user, with that user's roles and rules. It stops working when it is
revoked, past its date, its user is archived, or its user must choose a new password.
A key cannot change the password or make or revoke keys through these routes. One of
somebody who manages users can still do all they may to users and roles, and so lead to
more than itself: such a person does best with none, or with one that ends soon.

**What the server adds to the core's checks**, because it is where the outside comes in:

- Secret fields are left out of every answer and description, and a request that names
  one (to read, write, search, sort or group) is answered 403.
- A record a request links to (`"partner_id": 7`, a list of ids, the commands "put in"
  and "replace") must be one the user may read; if not, the answer is the one for a
  record that does not exist.
- Before records are sent they are checked once more against the user's rules, whatever
  read them: a method that looked something up under `Sudo()` does not hand it on.
- An onchange runs only for someone who could save the form, and on an existing record
  only if they may read and change it.
- The context may not say who the request is for (`uid`, `su`), and a `company_id` or
  `allowed_company_ids` in it must be the user's companies.
- The name of a linked record is shown also when the record itself is hidden from the
  user, as in Odoo. Views, menus and actions are read for every user who may read the
  model they belong to.

### Who may ask

Unless told otherwise the server only listens on this computer. `--address 0.0.0.0` lets other computers connect, and
their connections are always encrypted (HTTPS): there is no way to have them without.

```
strata serve apps --address 0.0.0.0                                      Strata's own certificate
strata serve apps --address 0.0.0.0 --name erp.example.com               the same, also for a name people use
strata serve apps --address 0.0.0.0 --certificate erp.crt --key erp.key  one that was bought or given out
strata serve apps --https                                                this computer only, encrypted as well
```

Strata makes its own certificate at the first start, for this computer's name and addresses, and keeps it in the data
folder of the user it runs as (`%LOCALAPPDATA%\Strata`, `~/.local/share/strata`); a new one is made 30 days before it
ends (after 397 days), or when a name is added. Nobody has vouched for it, so a browser asks once whether to trust it:
compare what it shows with the fingerprint `strata serve` prints. TLS 1.2 and 1.3 are spoken, older versions are refused.
The login's cookie is then marked `Secure`, and with a certificate of somebody else's the browser is told to ask for
this name encrypted only (`Strict-Transport-Security`).

An encrypted server answers under the names its certificate is for and no other, and to its own pages only. A body larger than 64 KB is
read from nobody who is not logged in. In every case the server refuses anything a web page of another site could make a
browser send (requests addressed to another name, from another origin, or not sent as
JSON). A request body is 32 MB at most and nested 64 deep at most. Pages served from this computer, such as a web client under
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
the tests, for example `host=127.0.0.1 dbname=strata_test user=postgres`.
Each run creates fresh schemas named `strata_test_<time>_...` in that database
and leaves them there, so use a throwaway database.

The tests are one file per area in `tests/`. Three kinds keep themselves up to date: those made from the lists of
paths, models, fields and users (`tests/EveryModelTests.cpp`), the snapshots of every right and every stored
column (`tests/snapshots/`, accepted with `tools\test.ps1 -Accept` after reading them), and the walk of every
screen in a browser (`node tools/screens.mjs <build folder>`). `node tools/noticed.mjs` breaks every changed line
of C++ on purpose and fails when no test notices; [CLAUDE.md](CLAUDE.md) has the rules.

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

`node tools/check.mjs` refuses names that say nothing (the check "names"), and
`clang-format -i <files>` applies the layout, from the rule file in this folder.

## Not built yet

- Reports; actions other than "open these records"
- Translated field values (a product name per language); number and date formats per language
- In the web client: ready-made export templates
- In the web client: making a role of one's own on screen (roles are looked at and assigned; what they may do comes from the apps)
- Files on records (the file store); email
- Measurements at 10 and 100 million rows
- `any` and `not any` with conditions of their own; warnings from onchange methods
- A limit on the number of pooled connections
- The Linux build (the code is written for it, but untested)
