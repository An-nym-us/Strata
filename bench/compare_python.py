"""The same measurements as bench.cpp, in Python.

Two flavours:
  * plain Python: ordinary classes, attributes and lists;
  * "Odoo-shaped": a small imitation of how Odoo's ORM does the same things:
    a recordset object holding ids, a field descriptor that reads a per-field
    cache dictionary, a new one-record recordset for every step of a loop, and
    method overrides chained with super() through classes built at run time.

The Odoo-shaped part is NOT Odoo. Real Odoo does more work on every access
(pending recomputations, access checks, context-dependent values), so real
Odoo is slower than the numbers printed here.
"""
import sys
import time


def ns_per(n, body):
    best = float("inf")
    for _ in range(5):
        t0 = time.perf_counter_ns()
        body(n)
        best = min(best, (time.perf_counter_ns() - t0) / n)
    return best


# ---- plain Python ------------------------------------------------------------

class V0:
    def bump(self, x):
        return x + 1


class V1(V0):
    def bump(self, x):
        return super().bump(x) + 1


class V2(V1):
    def bump(self, x):
        return super().bump(x) + 1


# ---- Odoo-shaped ---------------------------------------------------------------

class Cache:
    def __init__(self):
        self.data = {}  # field -> {record id: value}


class Env:
    def __init__(self):
        self.cache = Cache()


class Field:
    def __init__(self, name):
        self.name = name

    def __get__(self, record, owner):
        if record is None:
            return self
        ids = record._ids
        if len(ids) != 1:
            raise ValueError("expected singleton")
        return record.env.cache.data[self][ids[0]]


class BaseModel:
    __slots__ = ("env", "_ids")

    def __init__(self, env, ids):
        self.env = env
        self._ids = ids

    def browse(self, ids):
        return self.__class__(self.env, ids)

    def __iter__(self):
        for i in self._ids:
            yield self.__class__(self.env, (i,))

    def __len__(self):
        return len(self._ids)

    def mapped(self, name):
        field = type(self)._fields[name]
        values = self.env.cache.data[field]
        return [values[i] for i in self._ids]


class ItemDef(BaseModel):  # what the first app declares
    __slots__ = ()
    amount = Field("amount")
    _fields = {"amount": amount}

    def bump(self, x):
        return x + 1


class ItemExt1(BaseModel):  # what a second app adds
    __slots__ = ()

    def bump(self, x):
        return super().bump(x) + 1


class ItemExt2(BaseModel):  # and a third
    __slots__ = ()

    def bump(self, x):
        return super().bump(x) + 1


# The registry builds the real class at run time from the definitions, newest first.
Item1 = type("bench.item", (ItemDef,), {"__slots__": ()})
Item3 = type("bench.item", (ItemExt2, ItemExt1, ItemDef), {"__slots__": ()})


def main():
    print(f"Python {sys.version.split()[0]}")
    N = 2_000_000
    v1, v3 = V0(), V2()
    env = Env()
    r1, r3 = Item1(env, (1,)), Item3(env, (1,))

    def loop(obj):
        def body(n):
            x = 0
            for _ in range(n):
                x = obj.bump(x)
        return body

    def by_name(n):
        x = 0
        for _ in range(n):
            x = getattr(r1, "bump")(x)

    print(f"method calls (best of 5, {N} calls each)")
    print(f"  plain Python method call                 {ns_per(N, loop(v1)):8.1f} ns")
    print(f"  Odoo-shaped method, one implementation   {ns_per(N, loop(r1)):8.1f} ns")
    print(f"  plain Python, 3 levels calling super()   {ns_per(N, loop(v3)):8.1f} ns")
    print(f"  Odoo-shaped, 3 apps chained by super()   {ns_per(N, loop(r3)):8.1f} ns")
    print(f"  Odoo-shaped call by name (getattr)       {ns_per(N, by_name):8.1f} ns")

    R = 200_000
    plain = [float(i % 100) for i in range(R)]
    env.cache.data[ItemDef.amount] = {i + 1: plain[i] for i in range(R)}
    records = Item1(env, tuple(range(1, R + 1)))

    def read_each(n):
        s = 0.0
        for rec in records:  # a new one-record recordset per step, then a cache lookup
            s += rec.amount

    def sum_mapped(n):
        sum(records.mapped("amount"))

    def sum_plain(n):
        sum(plain)

    print(f"\nfield access over {R} records")
    print(f"  Odoo-shaped: read one field of one record {ns_per(R, read_each):8.1f} ns")
    print(f"  Odoo-shaped: sum(records.mapped(...)), per row {ns_per(R, sum_mapped):5.1f} ns")
    print(f"  plain Python: sum(list of floats), per row {ns_per(R, sum_plain):7.1f} ns")


if __name__ == "__main__":
    main()
