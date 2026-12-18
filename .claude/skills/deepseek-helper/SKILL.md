---
name: deepseek-helper
description: Hand work to the owner's DeepSeek harness through its MCP tools (mcp__deepseek__*) and take back what it made. Use when planning any step of Strata, and whenever a piece of work is code from a pattern already in the tree, tests, stubs, documentation, mechanical changes over many files, or research, so that Claude's own time goes to the hard and critical parts.
---

# Working with DeepSeek

The owner (2026-12-16): Claude is expensive; DeepSeek, on the owner's computer, does work of about Sonnet's level. Every plan
says which parts DeepSeek does and which Claude does. The bridge is specified in `DeepSeek-bridge-for-Claude.md` beside the
project; its tools are `mcp__deepseek__*` once the owner has added it (`claude mcp add deepseek -- deepseek-bridge --project <folder>`).
Without those tools, say so and do the work here.

## Who does what

| DeepSeek | Claude |
| --- | --- |
| code that follows a pattern already in the tree | security, access, logins, cryptography, the building of SQL |
| tests for behaviour already decided; the screens walk | design, and anything the owner decides |
| stubs, documentation, comments, `.pot` texts | concurrency, transactions, storage formats, upgrades |
| mechanical changes over many files, renames | review of everything DeepSeek made |
| research and first drafts (`ask`) | merging, the board, PLAN.md, what the owner is told |

When unsure, Claude does it. Parts marked `// review:` stay Claude's or Fable's.

The owner, 2026-12-16: DeepSeek gets **only simple, easy tasks that are not critical to the project's infrastructure** (not
storage, SQL, schema names, access, records, transactions, the server, logins, the build or the test tools). If one ever is,
everything it returns is reviewed and reasoned through by Claude, not only read. Its test runs use a PostgreSQL of their own,
on a port of their own, never the one Claude's runs use.

## A task

1. Write the brief (template in the bridge document, section 5): goal, files to start from (found in the index), what done is,
   the tests by name, the edges, what not to touch, what is already decided.
2. `start_task` from the branch being worked on, with `paths` set narrowly, `builds: true` when it compiles, and
   `checks: ["node tools/check.mjs"]`.
3. Go on with Claude's own part. Wait with `wait_for_tasks` (never ask again and again in a loop).
4. When it ends: read `task_result`, then the diff itself (`git diff <base>..<branch>`), line by line, as a second reader.
   Answer an `asking` task with `send_to_task`.
5. Take it only when it is right: merge the branch, run `tools\test.ps1 -Quick` or `bash ../hd.sh` on both storages, and
   `node tools/noticed.mjs` on the changed lines. Fix small things here; send larger ones back with `send_to_task`.
6. Never take a change that weakens a test or a check, touches what the brief kept out, or that Claude does not understand.
7. `remove_task` once merged. Commits keep DeepSeek's co-author line; a pull request names DeepSeek as a helper beside Claude,
   with the model.

## Load

Up to three DeepSeek tasks may build at once (the bridge's `max_builds`, the owner 2026-12-16), each in its own build folder.
Count Claude's own builds and the main project's full check with them: start fewer while those run.
