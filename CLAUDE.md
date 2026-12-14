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
- **A name says what the thing does or holds**, to somebody who has not read the code: `MakePermanentName`, not
  `Intern`; `RequestedCompanies`, not `Co`. Whole words, no jargon and no private abbreviations, two to four of
  them. Code that is touched has its unclear names changed with it. A rename is a line in `tools/renamed.txt`, then
  `node tools/rename.mjs`; the check "names" refuses the old name from then on, and new ones of one or two letters.
- **What nothing uses is deleted**, not kept for later: the check "unused" names it.
- A function is 60 lines at the most, from its declaration to its closing brace (test cases apart). The
  ones that were longer when the rule came are listed in `tools/long-functions.txt`; a function that is
  touched is split until it fits, and `node tools/check.mjs --shorter` then takes it off the list.
- A file is 1500 lines at the most (tests apart); the ones that were longer when the rule came are in
  `tools/long-files.txt` and may only shrink. Split a file by subject; what its parts share goes in a
  header of their own (`src/EnvParts.h`, `src/ServerParts.h`), not into `Core.h`.
- **`PLAN.md` is the whole project on one page** and what the owner looks at (the board, `node tools/board.mjs`). One
  thing is under way at a time. A new wish is written into it first; it interrupts the work only when the owner says so.
  It is brought up to date, and the board published again, each time a step ends.
- **What is not done is in `OPEN.md`**, written by `node tools/open.mjs` from ROADMAP.md. Open work is a tick
  box under its heading; a problem ends with `State: Open`, `Fixed` or `Kept`. Any list of what is done, open or
  next that is given to the owner is read from OPEN.md, never from memory. Run the tool after changing ROADMAP.md.

## Tests: only those that notice something

Nobody has to remember which tests a change needs: the checks refuse the change until they are right.

- **A changed line of C++ no test watches fails** (`tools/noticed.mjs`): it breaks each changed line on purpose
  and some test must fail. Write a test of the behaviour, at its edges (none, one too many, the wrong user,
  the wrong company), not of the line. Where a break changes nothing a test could see, simplify the code, or
  write the reason beside it: `// untested: <why>`, or for one kind of break `// untested (always so): <why>`.
- **A new path, model, field or user role is tested by being there** (`tests/EveryModelTests.cpp`,
  `tools/screens.mjs`): do not write by hand what those walks already ask of everything.
- **Who may do what and what is stored are files** (`tests/snapshots/`). A change to either fails until it was
  read and accepted with `tools\test.ps1 -Accept`; the quick check prints the changed lines. Say them to the owner.
- A test that notices no break (`node tools/noticed.mjs --whole --tests`) is removed, not kept for its name.
- Each test runs in a process of its own, in memory and on PostgreSQL, so none may lean on another.

## After writing: the project checks itself

```
node tools/index.mjs                   rewrite the index
node tools/check.mjs                   the quick checks, a few seconds: run after every change
tools\test.ps1 -Quick [-Match <words>]  build and run the tests on both storages, one or two minutes
node tools/check.mjs --all --cross     also builds everything and runs every test: run before every commit
```

The quick checks: the index is current, no file names the computer it was written on, the documents agree
with the code and have not lost a section, every app's files are listed and translated, host code reads
storage directly only where a comment starting `// access:` says which access check covers it, the server's files
never make the system's environment (a request is always a user's), no block of code
is written twice, the C++ is formatted, no function is longer than 60 lines but the listed old ones, the client's unit tests pass. `--all` adds the client build, the
C++ build and tests (in memory, on PostgreSQL when `STRATA_PG_ROOT` and `STRATA_TEST_POSTGRES` are set),
that some test notices every changed line of C++ being broken, every screen of the client opened in a real browser as
each kind of user, that the translation files hold the texts the code has now, the whole suite again under the address and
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
