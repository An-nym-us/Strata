# What each interface added

For whoever builds apps. An app runs with the interface it was built for and every later one
([README.md](README.md), "What stays as it is"), so nothing here ever takes something away.

## 16 (2026-12-16)

Conditions on the records a field leads to, as Odoo's `any` and `not any`: `ST_ANY` and `ST_NOT_ANY` apply to the next
condition, which names the fields of those records (`FDomain::SomeLinked("order_line", {{"price_subtotal", ST_GT, 100.0}})`,
`FDomain::NoLinked(...)`). All of it holds for one and the same record; those the user may not read do not count.

A model may keep its tree as Odoo's `_parent_store` does: `static constexpr bool _parent_store = true;` (or
`ParentStore()` when declaring by builder) gives it a `parent_path` the host writes, and `child_of` and `parent_of` read it in
one search instead of a level at a time. A user is never sent it and cannot search by it.

## 15 (2026-12-14)

The first interface that is kept: libraries built for it go on working. It holds everything apps can do today:
models, fields, methods, rules, data files, texts, services, events, settings, and the records themselves.
