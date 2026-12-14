# The same things as bench/lists/lists.mjs, asked of Odoo's own methods for its list screen (web_search_read and
# read_group), without the way over HTTP. Run through Odoo's shell, on a database whose big_entry is filled:
#     odoo-bin shell -d <database> --no-http < bench_lists.py
import os
import time

Entries = env["big.entry"].with_user(env.ref("base.user_admin"))
ROUNDS = int(os.environ.get("BIG_ROUNDS", "5"))
FIELDS = {name: {} for name in ("name", "journal", "account", "day", "debit", "credit", "reconciled")}
TOTALS = ["__count", "debit:sum", "credit:sum"]


def page(domain, **more):
    return Entries.web_search_read(domain, FIELDS, limit=80, count_limit=10001, **more)


def like(text):
    return ["|", ("name", "ilike", text), ("journal", "ilike", text)]


STEPS = [
    ("open the list: the first 80, and the count to 10,000", lambda: page([])),
    ("the totals of all", lambda: Entries._read_group([], [], TOTALS)),
    ("the page at 5,000,000", lambda: page([], offset=5000000)),
    ("sort by a column with an index (day)", lambda: page([], order="day desc")),
    ("sort by a column without one (debit)", lambda: page([], order="debit desc")),
    ('search a word many have ("bank"), and the count', lambda: page(like("bank"))),
    ('search a word few have ("777777"), and the count', lambda: page(like("777777"))),
    ("a filter on a column with an index, and the count", lambda: page([("account", "=", 77)])),
    ("group by journal, with totals", lambda: Entries.web_read_group([], ["journal"], TOTALS)),
    ("group by month, with totals", lambda: Entries.web_read_group([], ["day:month"], TOTALS)),
    ("count every one", lambda: Entries.search_count([])),
]
print("big.entry, Odoo %s, the middle of %d" % (__import__("odoo").release.version, ROUNDS))
for name, step in STEPS:
    took = []
    for _ in range(ROUNDS):
        env.invalidate_all()
        began = time.perf_counter()
        step()
        took.append((time.perf_counter() - began) * 1000)
    print("  %-52s %9.1f ms" % (name, sorted(took)[ROUNDS // 2]), flush=True)
