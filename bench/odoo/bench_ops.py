# The same work as bench/Ops.cpp (strata_ops), done with Odoo: what the code of an app costs
# on records already loaded. Run through Odoo's shell, which provides `env`:
#     odoo-bin shell -d <database> --no-http < bench_ops.py
# The number of records comes from the environment variable OPS_ROWS (default 100000).
import os
import time

ROWS = int(os.environ.get("OPS_ROWS", "100000"))
Entries = env["ops.entry"]


def ns_per(count, body):
    """The quickest of five runs of the body, in nanoseconds for each of its `count` steps."""
    best = float("inf")
    for _ in range(5):
        began = time.perf_counter_ns()
        body()
        best = min(best, (time.perf_counter_ns() - began) / count)
    return best


def report(what, ns):
    print("  %-66s %12.1f ns" % (what, ns), flush=True)


print("ops.entry with %d records, in PostgreSQL (database %s), Odoo %s; each line is the quickest of five" % (ROWS, env.cr.dbname, __import__("odoo").release.version))
Entries.search([]).unlink()
env.cr.commit()
done = 0
while done < ROWS:
    count = min(10000, ROWS - done)
    Entries.create([
        {"name": "ENT/%d" % number, "account": number % 500, "debit": (number * 7919) % 1000 + 0.25, "credit": number % 300 + 0.75}
        for number in range(done, done + count)
    ])
    env.cr.commit()
    env.invalidate_all()
    done += count

found = Entries.search([], order="id")
n = len(found)
# Everything the steps below read is brought into memory first: they time the work, not the fetching.
found.fetch(["debit", "credit", "account", "balance"])
loaded = 0.0
for entry in found:
    loaded += entry.debit + entry.credit + entry.account + entry.balance

one = found[0]
CALLS = 500000
sink = {}


def call_once():
    value = 0
    for _ in range(CALLS):
        value = one.once(value)
    sink["value"] = value


def call_bump():
    value = 0
    for _ in range(CALLS):
        value = one.bump(value)
    sink["value"] = value


def read_loop():
    total = 0.0
    for entry in found:
        total += entry.debit
    sink["sum"] = total


def rule_loop():
    total = 0.0
    for entry in found:
        total += entry.weight()
    sink["sum"] = total


def keep():
    sink["kept"] = len(found.filtered(lambda entry: entry.debit > 500.0))


def order():
    sink["first"] = found.sorted(key=lambda entry: entry.debit)[0].id


def total():
    sink["total"] = sum(found.mapped("debit"))


report("call a method on a record", ns_per(CALLS, call_once))
report("call a method three apps define, each calling the one before", ns_per(CALLS, call_bump))
report("read one field of each record in a loop, per record", ns_per(n, read_loop))
report("run a rule on each record (a method reading 3 fields), per record", ns_per(n, rule_loop))
report("filtered: keep the records a test says yes to, per record", ns_per(n, keep))
report("sorted: put the records in the order of a field, per record", ns_per(n, order))
report("total of one field over the records, per record", ns_per(n, total))

began = time.perf_counter_ns()
found.write({"credit": 1.0})
env.cr.commit()
report("one write to every record, computed field follows, saved; per record", (time.perf_counter_ns() - began) / n)

some = min(20000, n)
part = Entries.search([], order="id", limit=some)
part.fetch(["debit", "credit", "balance"])
began = time.perf_counter_ns()
for entry in part:
    entry.debit = entry.debit + 1.0
env.cr.commit()
report("change each record in a loop, computed field follows, saved; per record", (time.perf_counter_ns() - began) / some)

env.invalidate_all()
balance = sum(Entries.search([], order="id").mapped("balance"))
print("  loaded %.2f, kept %d, first %d, total %.2f, balance after the changes %.2f" % (loaded, sink["kept"], sink["first"], sink["total"], balance))
