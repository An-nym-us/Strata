# The same work as bench/BigTable.cpp (strata_bigtable), done with Odoo's ORM the way an Odoo
# developer would write it for speed (batched create, search_fetch, _read_group).
# Run through Odoo's shell, which provides `env`:
#     odoo-bin shell -d <database> --no-http < bench_odoo.py
# The number of rows comes from the environment variable BIG_ROWS (default 1000000).
import datetime
import os
import time

import psutil

ROWS = int(os.environ.get("BIG_ROWS", "1000000"))
JOURNALS = ["SALE", "PURCH", "BANK", "CASH", "MISC", "PAY", "TAX", "STOCK"]
START = datetime.date(2020, 1, 1)
Entries = env["big.entry"]


def values_of(index):
    return {
        "name": "ENT/%d" % index,
        "journal": JOURNALS[index % 8],
        "account": index % 500,
        "debit": (index % 1000) + 0.25 if index % 2 else 0.0,
        "credit": 0.0 if index % 2 else (index % 1000) + 0.75,
        "day": START + datetime.timedelta(days=index % 2000),
    }


def peak_memory():
    info = psutil.Process().memory_info()
    return getattr(info, "peak_wset", info.rss) / (1024.0 * 1024.0)


def report(what, took, rows=0):
    if rows:
        print("  %-58s %9.2f s  %12.0f rows/s" % (what, took, rows / took), flush=True)
    else:
        print("  %-58s %9.2f ms" % (what, took * 1000.0), flush=True)


def batches(domain, size):
    """Every record the search finds, `size` at a time, each batch let go before the next."""
    last = 0
    while True:
        batch = Entries.search_fetch(domain + [("id", ">", last)], ["debit", "credit"], order="id", limit=size)
        if not batch:
            return
        last = batch[-1].id
        yield batch
        env.flush_all()
        env.invalidate_all()


print("big.entry with %d rows, in PostgreSQL (database %s), Odoo %s" % (ROWS, env.cr.dbname, __import__("odoo").release.version))

singles = min(20000, ROWS // 10)
began = time.perf_counter()
for index in range(singles):
    Entries.create(values_of(index))
env.cr.commit()
report("create, one at a time", time.perf_counter() - began, singles)
env.invalidate_all()

began = time.perf_counter()
done = singles
while done < ROWS:
    count = min(10000, ROWS - done)
    Entries.create([values_of(done + index) for index in range(count)])
    env.cr.commit()
    env.invalidate_all()
    done += count
report("create, 10,000 to a call (create with a list)", time.perf_counter() - began, ROWS - singles)
after_load = peak_memory()

began = time.perf_counter()
total = Entries.search_count([])
report("count every row", time.perf_counter() - began)
began = time.perf_counter()
in_journal = Entries.search_count([("journal", "=", "BANK"), ("day", ">=", "2023-01-01")])
report("count rows of one journal since a day (indexed)", time.perf_counter() - began)
began = time.perf_counter()
page = Entries.search([("account", "=", 42)], order="id desc", limit=80)
page_sum = 0.0
for entry in page:
    page_sum += entry.debit + entry.credit
report("a page of 80 rows of one account, newest first, read", time.perf_counter() - began)
began = time.perf_counter()
one = Entries.search([("name", "=", "ENT/%d" % (ROWS // 2))])
report("find one row by its name (not indexed)", time.perf_counter() - began)

began = time.perf_counter()
per_journal = Entries._read_group([], ["journal"], ["debit:sum", "credit:sum", "__count"])
report("totals per journal over every row (_read_group)", time.perf_counter() - began)
began = time.perf_counter()
per_month = Entries._read_group([("journal", "=", "SALE")], ["day:month"], ["credit:sum"])
report("one journal's total per month (_read_group)", time.perf_counter() - began)

env.cr.commit()
env.invalidate_all()
began = time.perf_counter()
balance = 0.0
walked = 0
for batch in batches([], 50000):
    for entry in batch:
        balance += entry.debit - entry.credit
    walked += len(batch)
report("read two fields of every row in a loop (search_fetch)", time.perf_counter() - began, walked)
after_walk = peak_memory()

began = time.perf_counter()
bank = Entries.search([("journal", "=", "BANK")])
changed = len(bank)
bank.write({"reconciled": True})
env.cr.commit()
report("search and set one field on an eighth of the rows", time.perf_counter() - began, changed)
env.invalidate_all()

began = time.perf_counter()
touched = 0
for batch in batches([("journal", "=", "CASH")], 20000):
    for entry in batch:
        entry.credit = entry.credit + 1.0
    touched += len(batch)
env.cr.commit()
report("change one field row by row on an eighth of the rows", time.perf_counter() - began, touched)
env.invalidate_all()

began = time.perf_counter()
removed = 0
while True:
    batch = Entries.search([("journal", "=", "MISC")], order="id", limit=50000)
    if not batch:
        break
    removed += len(batch)
    batch.unlink()
    env.cr.commit()
    env.invalidate_all()
report("delete an eighth of the rows, 50,000 at a time", time.perf_counter() - began, removed)

print("  rows %d, in BANK since 2023: %d, page %d rows (%.2f), by name %d, journals %d, months %d, balance %.2f"
      % (total, in_journal, len(page), page_sum, len(one), len(per_journal), len(per_month), balance))
print("  most memory held: %.0f MB after loading, %.0f MB after reading every row" % (after_load, after_walk))
