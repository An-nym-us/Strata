// Does a test notice when a changed line is broken? Run by `check.mjs --all` before every commit.
//
//   node tools/noticed.mjs                   the lines changed since the last commit
//   node tools/noticed.mjs --since <commit>  the lines changed since then
//   node tools/noticed.mjs --whole           every line (hours); --files <pattern> only those files
//   --tests                                  with --whole: also the tests that notice no break at all
//   --keep <file>                            also writes what was found there, as JSON
//
// Every way to break those lines (tools/breaks.mjs) is built in at once, in a copy of the project
// beside the build folder, each switched on by a number while a test runs. A first run of every test
// records which breaks it passes by; each break then only needs those tests. A break no test notices
// fails the check, and there are two ways past it: a test that does notice, or, where breaking the
// line changes nothing a test could see, the reason in a comment on the line or the one above:
//   // untested: <why>
import { execFileSync, spawnSync } from 'node:child_process'
import { existsSync, mkdirSync, readdirSync, readFileSync, rmSync, writeFileSync } from 'node:fs'
import { dirname, join } from 'node:path'

import { breaksOf, withBreaks } from './breaks.mjs'
import { projectFiles, read, root } from './lib.mjs'
import { inParallel, listTests, runTest, width } from './tests.mjs'

const option = (name) => (process.argv.includes(name) ? process.argv[process.argv.indexOf(name) + 1] : undefined)
const whole = process.argv.includes('--whole')
const only = option('--files') && new RegExp(option('--files'))
const build = process.env.STRATA_BUILD_DIR || join(root, 'build')
const copy = `${build}-noticed-source`
const out = `${build}-noticed`
const notes = join(out, 'reached')
// The code that ships. Apps' declarations (fields, rules, rights) are watched by the snapshots and by
// the checks made from the lists (tests/SnapshotTests.cpp, tests/EveryModelTests.cpp).
const ours = (file) => /^(src|include\/Strata|apps)\/.*\.(h|cpp)$/.test(file)
// The command line and the printing around it are tried by hand and by the demo, not by strata_tests.
const apart = { 'src/Cli.cpp': 'the command line: strata_tests does not link it' }

const say = (text) => console.log(text)
const stop = (text) => {
  say(`error: ${text}`)
  process.exit(2)
}

// The lines of `file` that are new or changed since `since`: a Set, or null for all of them.
function changedLines(file, since) {
  const known = spawnSync('git', ['cat-file', '-e', `${since}:${file}`], { cwd: root })
  if (known.status !== 0) {
    return null // a new file
  }
  const lines = new Set()
  for (const found of execFileSync('git', ['diff', '-U0', '-w', since, '--', file], { cwd: root, encoding: 'utf8' }).matchAll(/^@@ -\S+ \+(\d+)(?:,(\d+))? @@/gm)) {
    for (let at = 0; at < Number(found[2] ?? 1); at += 1) {
      lines.add(Number(found[1]) + at)
    }
  }
  return lines
}

// The breaks to try, and how many were set aside by a written reason.
function chosenBreaks() {
  const since = option('--since') || 'HEAD'
  const breaks = []
  let excused = 0
  for (const file of projectFiles().filter((one) => ours(one) && !apart[one] && (!only || only.test(one)))) {
    const lines = whole ? null : changedLines(file, since)
    if (lines && !lines.size) {
      continue
    }
    const text = read(file)
    const said = text.split('\n')
    const reason = (line) => /\/\/ untested: \S/.test(said[line - 1] || '') || /^\s*\/\/ untested: \S/.test(said[line - 2] || '')
    for (const one of breaksOf(text)) {
      if (lines && !lines.has(one.line)) {
        continue
      }
      if (reason(one.line)) {
        excused += 1
      } else {
        breaks.push({ ...one, file, id: breaks.length })
      }
    }
  }
  return { breaks, excused }
}

// What every file of the copy starts with: which break is on, and, in the first run, which were passed by.
const header = `// Put in front of every file by tools/noticed.mjs.
#pragma once
#if _MSVC_LANG >= 202002L // CMake also tries the compiler out on files of its own, with an older standard
#include <cstdio>
#include <cstdlib>
#include <string>
#include <type_traits>
#include <vector>
struct FStrataBreaks
{
	int On = -1;
	std::string Folder;
	std::vector<char> Passed;
	static std::string Setting(const char* Name)
	{
		char* Value = nullptr;
		size_t Size = 0;
		std::string Out;
		if (_dupenv_s(&Value, &Size, Name) == 0 && Value)
		{
			Out = Value;
		}
		std::free(Value);
		return Out;
	}
	FStrataBreaks()
	{
		const std::string Number = Setting("STRATA_BREAK");
		On = Number.empty() ? -1 : std::atoi(Number.c_str());
		Folder = Setting("STRATA_BREAKS_PASSED");
		Passed.resize(Folder.empty() ? 0 : 100000);
	}
	~FStrataBreaks()
	{
		FILE* File = nullptr;
		if (Folder.empty() || fopen_s(&File, (Folder + "." + std::to_string(reinterpret_cast<size_t>(this))).c_str(), "w") != 0 || !File)
		{
			return;
		}
		for (size_t Id = 0; Id < Passed.size(); ++Id)
		{
			if (Passed[Id])
			{
				std::fprintf(File, "%zu\\n", Id);
			}
		}
		std::fclose(File);
	}
};
inline FStrataBreaks GStrataBreaks;
inline bool StrataBreakNow(int Id)
{
	if (!GStrataBreaks.Passed.empty())
	{
		GStrataBreaks.Passed[Id] = 1;
	}
	return Id == GStrataBreaks.On;
}
constexpr bool StrataBreak(int Id)
{
	return std::is_constant_evaluated() ? false : StrataBreakNow(Id);
}
#endif
`

const writeIfNew = (path, text) => {
  if (!existsSync(path) || readFileSync(path, 'utf8') !== text) {
    mkdirSync(dirname(path), { recursive: true })
    writeFileSync(path, text)
  }
}

// Brings the copy up to date with these breaks built in. Only files that differ are written, so
// that a second build has little to do.
function writeCopy(breaks) {
  const listed = execFileSync('git', ['ls-files', '--cached', '--others', '--exclude-standard', '-z'], { cwd: root, encoding: 'utf8' }).split('\0')
  const wanted = new Set()
  for (const file of listed.filter((one) => one && !/^client\//.test(one) && existsSync(join(root, one)))) {
    wanted.add(file)
    const mine = breaks.filter((one) => one.file === file)
    const path = join(copy, file)
    if (mine.length) {
      writeIfNew(path, withBreaks(read(file), mine))
      continue
    }
    const bytes = readFileSync(join(root, file))
    if (!existsSync(path) || !readFileSync(path).equals(bytes)) {
      mkdirSync(dirname(path), { recursive: true })
      writeFileSync(path, bytes)
    }
  }
  for (const entry of readdirSync(copy, { recursive: true, withFileTypes: true })) {
    const path = join(entry.parentPath, entry.name)
    const file = path.slice(copy.length + 1).replaceAll('\\', '/')
    if (entry.isFile() && !wanted.has(file) && file !== 'StrataBreaks.h') {
      rmSync(path)
    }
  }
  writeIfNew(join(copy, 'StrataBreaks.h'), header)
}

// Builds the copy; the compiler's errors as [{ file, line }], or [] when it is built.
// With /O2, as the product is built: cl 19.51 writes a loop's old index back when it shrinks this copy with /O1.
function buildCopy() {
  const studio = join(root, 'tools', 'studio.ps1').replaceAll("'", "''")
  const pg = process.env.STRATA_PG_ROOT ? ` "-DPostgreSQL_ROOT=${process.env.STRATA_PG_ROOT.replaceAll('\\', '/')}"` : ''
  const script = `. '${studio}'; $env:STRATA_CMAKE_ARGS = '-DCMAKE_BUILD_TYPE=Release "-DCMAKE_CXX_FLAGS_RELEASE=/O2 /DNDEBUG" -DSTRATA_WARNINGS_AS_ERRORS=OFF -DCMAKE_CXX_COMPILER=cl${pg}'; & '${join(root, 'tools', 'build.bat')}' (Join-Path $latest 'VC\\Auxiliary\\Build\\vcvars64.bat') '${copy}' '${out}'; exit $LASTEXITCODE`
  const run = spawnSync('powershell', ['-NoProfile', '-ExecutionPolicy', 'Bypass', '-Command', script], {
    encoding: 'utf8',
    maxBuffer: 1 << 28,
    env: { ...process.env, CL: `/FI"${join(copy, 'StrataBreaks.h')}" /w`, STRATA_BUILD_ARGS: '-k 0' },
  })
  if (run.status === 0) {
    return []
  }
  const errors = []
  const said = `${run.stdout}\n${run.stderr}`
  for (const found of said.matchAll(/^(.+?)\((\d+)(?:,\d+)?\): (?:fatal )?(?:error|note)\b.*$/gm)) {
    const path = found[1].trim().replaceAll('\\', '/').toLowerCase()
    const folder = `${copy.replaceAll('\\', '/').toLowerCase()}/`
    const file = path.startsWith(folder) ? path.slice(folder.length) : path.replace(/^(\.\.\/)+[^/]*source\//, '')
    errors.push({ file, line: Number(found[2]), text: found[0] })
  }
  if (!errors.some((one) => /error/.test(one.text))) {
    stop(`the copy does not build:\n${said.split('\n').filter((line) => /error|FAILED|CMake/i.test(line)).slice(0, 12).join('\n')}`)
  }
  return errors
}

// Builds, leaving out the breaks that do not compile; what is left can be switched on.
function buildWith(breaks) {
  let left = breaks
  for (let round = 0; round < 12; round += 1) {
    writeCopy(left)
    const errors = buildCopy()
    if (!errors.length) {
      return left
    }
    const starts = new Map()
    const wrong = new Set()
    for (const one of left) {
      const text = starts.get(one.file) || read(one.file)
      starts.set(one.file, text)
      one.lines ??= [text.slice(0, one.at).split('\n').length, text.slice(0, one.to).split('\n').length]
    }
    for (const error of errors) {
      // The smallest piece around the line; the breaks of one piece stand or fall together.
      const around = left.filter((one) => one.file.toLowerCase() === error.file && one.lines[0] <= error.line && error.line <= one.lines[1])
      const least = Math.min(...around.map((one) => one.lines[1] - one.lines[0]))
      around.filter((one) => one.lines[1] - one.lines[0] === least).forEach((one) => wrong.add(one.id))
    }
    if (!wrong.size) {
      stop(`the copy does not build, and no break is to blame:\n${errors.slice(0, 8).map((one) => one.text).join('\n')}`)
    }
    say(`  ${wrong.size} of ${left.length} breaks do not compile and are left out`)
    left = left.filter((one) => !wrong.has(one.id))
  }
  return stop('the copy does not build after 12 tries')
}

const began = Date.now()
const minutes = () => `${((Date.now() - began) / 60000).toFixed(1)} min`
const { breaks: all, excused } = chosenBreaks()
const excuse = excused ? `, ${excused} set aside by a written reason` : ''
if (!all.length) {
  say(`noticed: nothing to break in the changed lines${excuse}`)
  process.exit(0)
}
say(`${all.length} ways to break ${new Set(all.map((one) => `${one.file}:${one.line}`)).size} lines${excuse}`)
mkdirSync(copy, { recursive: true })
const breaks = buildWith(all)
say(`built after ${minutes()}`)

// Every test once on each storage, noting the breaks it passes by.
const program = join(out, 'strata_tests.exe')
const paths = process.env.STRATA_PG_ROOT ? `${join(process.env.STRATA_PG_ROOT, 'bin')};${process.env.PATH}` : process.env.PATH
const stores = [{ name: 'in memory', env: { STRATA_TEST_POSTGRES: '' } }]
if (process.env.STRATA_PG_ROOT && process.env.STRATA_TEST_POSTGRES) {
  stores.push({ name: 'on PostgreSQL', env: { STRATA_TEST_POSTGRES: process.env.STRATA_TEST_POSTGRES } })
}
const base = { ...process.env, PATH: paths, STRATA_ACCEPT: '', STRATA_BREAK: '' }
process.env.PATH = paths
const names = listTests(program)
rmSync(notes, { recursive: true, force: true })
mkdirSync(notes, { recursive: true })
const tries = stores.flatMap((store, place) => names.map((name, at) => ({ store, place, name, at, breaks: new Set() })))
await inParallel(
  tries.map((one) => async () => {
    const result = await runTest(program, one.at, [], { ...base, ...one.store.env, STRATA_BREAKS_PASSED: join(notes, `${one.place}-${one.at}`) })
    one.ms = result.ms
    one.ok = result.failed === 0
  }),
  width(),
)
for (const file of readdirSync(notes)) {
  const [place, at] = file.split('.')[0].split('-').map(Number)
  const one = tries[place * names.length + at]
  readFileSync(join(notes, file), 'utf8').split('\n').filter(Boolean).forEach((id) => one.breaks.add(Number(id)))
}
const broken = tries.filter((one) => !one.ok)
if (broken.length) {
  stop(`${broken.length} tests fail with nothing broken: ${broken.slice(0, 5).map((one) => `${one.name} (${one.store.name})`).join('; ')}`)
}

// Each break: the tests that pass by it, the quickest first, in memory before PostgreSQL, until one fails.
let done = 0
await inParallel(
  breaks.map((one) => async () => {
    const all = tries.filter((test) => test.breaks.has(one.id))
    // Over the whole code PostgreSQL is asked only about what memory never reaches: it would double the hours.
    const reached = (whole && all.some((test) => !test.place) ? all.filter((test) => !test.place) : all).sort((a, b) => a.place - b.place || a.ms - b.ms)
    one.reached = new Set(reached.map((test) => test.name)).size
    one.noticed = []
    for (const test of reached) {
      const result = await runTest(program, test.at, [], { ...base, ...test.store.env, STRATA_BREAK: String(one.id) }, test.ms * 8 + 15000)
      if (result.failed) {
        one.noticed.push(test.name)
        break
      }
    }
    done += 1
    if (done % 500 === 0) {
      say(`  ${done} of ${breaks.length} tried, ${minutes()}`)
    }
  }),
  width(),
)

// A test that was never the first to notice: does it notice anything it passes by?
const idle = []
if (process.argv.includes('--tests')) {
  const useful = new Set(breaks.flatMap((one) => one.noticed))
  await inParallel(
    names.filter((name) => !useful.has(name)).map((name) => async () => {
      const own = tries.filter((test) => test.name === name)
      const passed = breaks.filter((one) => own.some((test) => test.breaks.has(one.id)))
      for (let at = 0; at < Math.min(300, passed.length); at += 1) {
        const one = passed[Math.floor((at * passed.length) / Math.min(300, passed.length))] // spread over all it passes by
        const test = own.find((each) => each.breaks.has(one.id))
        const result = await runTest(program, test.at, [], { ...base, ...test.store.env, STRATA_BREAK: String(one.id) }, test.ms * 8 + 15000)
        if (result.failed) {
          return
        }
      }
      idle.push(name)
    }),
    width(),
  )
  idle.forEach((name) => say(`  NOTICES NOTHING ${name}`))
}

const missed = breaks.filter((one) => !one.noticed.length)
for (const one of missed) {
  say(`  NOT NOTICED ${one.file}:${one.line} ${one.what}: ${one.text.slice(0, 120)} (${one.reached ? `${one.reached} tests pass by it` : 'no test comes here'})`)
}
if (option('--keep')) {
  writeFileSync(option('--keep'), JSON.stringify({ tests: names, idle, breaks: breaks.map(({ file, line, what, text, kind, reached, noticed }) => ({ file, line, what, text, kind, reached, noticed })) }, null, 1))
}
say(`noticed: ${breaks.length} breaks tried, ${missed.length} not noticed${excuse}, ${minutes()}`)
process.exit(missed.length ? 1 : 0)
