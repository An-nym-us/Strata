# Working on Strata

Three rules keep this project from growing by repetition. They apply to every change.

## Before writing: look it up

1. Read [INDEX.md](INDEX.md): the map of every folder, file and model.
2. Search [INDEX-symbols.md](INDEX-symbols.md) for what you need, by name or by a word from what it does
   (`Grep "split|pieces" INDEX-symbols.md`). It lists every function, type, method key and test with the
   comment above it. Do not read it top to bottom, and do not read whole source files to find something.
3. Open only the file the index names, at that name. Reuse what is there.
4. Write something new only when nothing listed does the job. A helper two files need is written once:
   in `src/Core.h` for the host, in `include/Strata/Sdk.h` for apps, in a module under `client/src/` for the client.

## While writing: the comment is the index entry

- Every file opens with a comment saying what it is for. Every function and type that is not obvious
  from its name has a comment above it saying what it does. The index is made from these and nothing else.
- C++ is in Unreal Engine style and formatted by `.clang-format`; the index reads the code line by line
  and depends on that formatting.

## After writing: the project checks itself

```
node tools/index.mjs                   rewrite the index
node tools/check.mjs                   the quick checks, a few seconds: run after every change
node tools/check.mjs --all --cross     also builds everything and runs every test: run before every commit
```

The quick checks: the index is current, no file names the computer it was written on, the documents agree
with the code and have not lost a section, every app's files are listed and translated, host code reads
storage directly only where a comment starting `// access:` says which access check covers it, the server's files
never make the system's environment (a request is always a user's), no block of code
is written twice, the C++ is formatted, the client's unit tests pass. `--all` adds the client build, the
C++ build and tests (in memory, on PostgreSQL when `STRATA_PG_ROOT` and `STRATA_TEST_POSTGRES` are set),
that the translation files hold the texts the code has now, the whole suite again under the address and
undefined-behaviour sanitizers, the protections read back from the built files, and 30 seconds of fuzzing
per reader of outside text (tools/fuzz.ps1, Windows). `--cross` adds the sample apps built by the other
compilers found. An input that made a fuzzer find something is kept in tests/fuzz/finds/ and replayed by
every test run.

A check that fails is fixed at its cause. A repeat is merged, not reworded to get past the check.
The index files are never edited by hand.

## What the checks do not prove

They do not prove the code is safe. The sanitizers only see what the tests run and the fuzzers only what
their targets read, and see "Security" in [ROADMAP.md](ROADMAP.md): fuzzing of requests and static analysis
are still to do. Every request to the server is a logged-in user's and is checked in the core, but connections
are not encrypted yet, so the server answers this computer only.
