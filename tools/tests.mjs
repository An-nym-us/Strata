// Runs the C++ tests, each one alone in a process of its own, many at a time.
//
//   node tools/tests.mjs <strata_tests program>               every test
//   node tools/tests.mjs <program> --match "companies|access"  only tests whose name matches
//   node tools/tests.mjs <program> --accept                    write tests/snapshots as the product is now, and the texts of a new release (tests/released)
//   anything after "--" goes to the test program itself (-- --apps <folder>)
//
// A test alone in its process starts from a clean world: it cannot lean on what an earlier test
// left behind, and cannot hide a fault by leaving something itself. One that crashes or hangs takes
// nothing down with it. Prints what failed and "<n> checks, <m> failed", and fails when anything did.
import { spawn, spawnSync } from 'node:child_process'
import { mkdirSync, readFileSync, rmSync, writeFileSync } from 'node:fs'
import { cpus, tmpdir } from 'node:os'
import { dirname, join, resolve } from 'node:path'
import { fileURLToPath } from 'node:url'

export const limit = 900_000 // milliseconds one test may take (in the sanitizers' builds, many at a time, a minute's work takes ten)
// The most time a retry gets: three normal limits, so a break that hangs cannot stall the check for hours.
export const retryLimit = limit * 3

// How long the two retries of a test get after a first run of `ms` milliseconds: generously more than it took,
// since the computer may be busy, but never more than `retryLimit` and never measured from a run that used its
// whole limit (a test that hung says nothing of how long it needs).
export function retryTimeouts(ms, hung = false) {
  const base = hung ? limit : Math.min(ms, limit)
  return {
    retry: Math.min(base * 8 + 15_000, retryLimit),
    afterCrash: Math.min(base * 20 + 60_000, retryLimit),
  }
}

// The names of the program's tests, in their order: a test's place is the number `--only` takes. The program is started
// by its whole path, as it runs in its own folder: a path relative to here would be read from there.
export function listTests(program, args = []) {
  const run = spawnSync(resolve(program), ['--list', ...args], { cwd: dirname(program), encoding: 'utf8' })
  const lines = (run.stdout || '').split(/\r?\n/).filter(Boolean)
  if (run.status !== 0 || lines.length === 0) {
    throw new Error(`${program} does not say its tests: ${run.error?.message || run.stderr || `exit ${run.status}`}`)
  }
  return lines
}

// Every run of a test has a name, so that what it left in the database can be told from the others'.
let runs = 0

// A computer without memory left starts no program, or one that ends at once with one of these: that says nothing
// about the test, so it is started again when there may be some.
const NO_MEMORY = new Set([0xc0000017, 0xc000012d, 0xc0000142])
export async function runTest(...asked) {
  for (let tries = 0; ; tries += 1) {
    const result = await runOnce(...asked).catch((problem) => ({ problem }))
    if ((!result.problem && !NO_MEMORY.has(result.code)) || tries >= 40) {
      if (result.problem) {
        throw result.problem
      }
      return result
    }
    await new Promise((wait) => setTimeout(wait, 15_000))
  }
}

// Places for tests on this computer, shared by every run of them at once (a break test beside a full check, two checks of
// two copies): a test takes one before it starts, so all of them together never ask for more processors than there are, and
// none runs past its limit for what the others ask of the computer (325). A place is a file made only where none is; one
// whose run is gone (its process ended without giving it back) is taken over. Two runs that take over the same one at the
// same moment may both start a test: one too many for a while, which is only slower.
const placesFolder = join(tmpdir(), 'strata-test-places')
const isRunning = (pid) => {
  try {
    return !(pid > 0) || (process.kill(pid, 0), true) // a file just made may not say whose it is yet
  } catch {
    return false
  }
}
async function takePlace() {
  mkdirSync(placesFolder, { recursive: true })
  for (;;) {
    for (let at = 0; at < width(); at += 1) {
      const place = join(placesFolder, String(at))
      try {
        writeFileSync(place, String(process.pid), { flag: 'wx' })
        return place
      } catch {
        let owner = 0
        try {
          owner = Number(readFileSync(place, 'utf8'))
        } catch {}
        if (!isRunning(owner)) {
          rmSync(place, { force: true })
        }
      }
    }
    await new Promise((wait) => setTimeout(wait, 250))
  }
}

// Runs test number `at`; gives { at, checks, failed, crashed, out, ms }. One that did not come to its end could not
// drop its tables: that is done for it, or the database swells until every test is slow. It gets a folder of its own for
// what it puts into files, which is gone with it however it ended.
async function runOnce(program, at, args = [], env = process.env, most = limit) {
  const place = await takePlace() // its time runs from when it has one
  return new Promise((done) => {
    const began = Date.now()
    let out = ''
    const name = `${began}x${process.pid}x${(runs += 1)}`
    const folder = join(tmpdir(), `strata-test-${name}`)
    mkdirSync(folder)
    const end = (result) => {
      rmSync(folder, { recursive: true, force: true, maxRetries: 5 })
      rmSync(place, { force: true })
      done(result)
    }
    const child = spawn(resolve(program), ['--only', String(at), ...args], { cwd: dirname(program), env: { ...env, STRATA_TEST_RUN: name, TMP: folder, TEMP: folder, TMPDIR: folder } })
    const clock = setTimeout(() => child.kill(), most)
    child.stdout.on('data', (piece) => (out += piece))
    child.stderr.on('data', (piece) => (out += piece))
    child.on('error', (failure) => (out += failure.message))
    child.on('close', (code) => {
      clearTimeout(clock)
      const ms = Date.now() - began
      const sum = /(\d+) checks, (\d+) failed/.exec(out)
      const result = { at, checks: sum ? Number(sum[1]) : 0, failed: sum ? Number(sum[2]) : 1, crashed: !sum, hung: !sum && ms >= most, code, out, ms }
      if (sum || !env.STRATA_TEST_POSTGRES) {
        end(result)
      } else {
        // A program broken on purpose (noticed.mjs) can loop in its clean-up too: it has a minute, then is stopped.
        const cleaner = spawn(resolve(program), ['--clean', name], { cwd: dirname(program), env, stdio: 'ignore' })
        const limit = setTimeout(() => cleaner.kill(), 60000)
        cleaner.on('error', () => end(result)).on('close', () => (clearTimeout(limit), end(result)))
      }
    })
  })
}

// Whether a test run failed: a check failed, or it made no checks and did not say it was skipped.
export function testFailed(result) {
  return result.failed > 0 || (result.checks === 0 && !/^\s*skip /m.test(result.out))
}

// Runs `jobs` (functions giving a promise) with at most `width` at once; the results in their order.
export async function inParallel(jobs, width) {
  const results = new Array(jobs.length)
  let next = 0
  const worker = async () => {
    while (next < jobs.length) {
      const at = next
      next += 1
      results[at] = await jobs[at]()
    }
  }
  await Promise.all(Array.from({ length: Math.min(width, jobs.length) }, worker))
  return results
}

// PostgreSQL's own tables of tables grow with every test's schema and keep that room; the program writes them anew when they
// have grown (325). Once before a run of tests on PostgreSQL.
export function tidyCatalog(program, env = process.env) {
  if (env.STRATA_TEST_POSTGRES) {
    spawnSync(resolve(program), ['--tidy'], { cwd: dirname(program), env, stdio: 'ignore', timeout: 600_000 })
  }
}

// How many tests go at once: a test waits more than it works (password hashing apart).
export const width = () => Number(process.env.STRATA_TEST_JOBS) || Math.max(2, cpus().length - 2)

async function main() {
  const split = process.argv.indexOf('--')
  const own = split < 0 ? process.argv.slice(2) : process.argv.slice(2, split)
  const passed = split < 0 ? [] : process.argv.slice(split + 1)
  const program = own[0]
  const accept = own.includes('--accept')
  const env = { ...process.env, STRATA_ACCEPT: accept ? '1' : '' } // only said here: no setting left behind accepts anything
  const asked = own.includes('--match') ? own[own.indexOf('--match') + 1] : undefined
  if (own.includes('--match') && !asked) {
    console.error('--match needs the words of the tests to run')
    process.exit(1)
  }
  const match = accept ? /^(snapshot|released): / : asked ? new RegExp(asked, 'i') : null
  if (!program) {
    console.log('usage: node tools/tests.mjs <strata_tests program> [--match <pattern>] [--accept] [-- <arguments for it>]')
    process.exit(2)
  }
  tidyCatalog(program, env)
  const names = listTests(program, passed)
  const chosen = names.map((name, at) => ({ name, at })).filter((test) => !match || match.test(test.name))
  const results = await inParallel(
    chosen.map((test) => () => runTest(program, test.at, passed, env)),
    width(),
  )
  let checks = 0
  let failed = 0
  results.forEach((result, index) => {
    checks += result.checks
    failed += result.failed
    if (result.crashed) {
      console.log(`  FAIL ${chosen[index].name}: ${result.hung ? `did not finish in ${limit / 1000} seconds` : `crashed (exit ${result.code})`}`)
      const lines = result.out.split(/\r?\n/).filter(Boolean)
      // A sanitizer ends with its table of shadow bytes: what it found is said at its top and in its summary.
      const found = lines.filter((line) => /ERROR: \w+Sanitizer|^SUMMARY: \w+Sanitizer|runtime error:/.test(line))
      console.log((found.length ? found : lines.slice(-14)).join('\n'))
    } else if (testFailed(result)) {
      if (result.failed) {
        console.log(result.out.split(/\r?\n/).filter((line) => /FAIL/.test(line)).join('\n'))
      } else {
        failed += 1
        console.log(`  FAIL ${chosen[index].name}: it checks nothing`)
      }
    }
  })
  if (own.includes('--slow')) {
    results.map((result, index) => ({ ms: result.ms, name: chosen[index].name })).sort((a, b) => b.ms - a.ms).slice(0, 12).forEach((test) => console.log(`  ${test.ms} ms  ${test.name}`))
  }
  if (chosen.some((test, index) => test.name.startsWith('snapshot: ') && results[index].failed)) {
    console.log('  a change that is meant is accepted with: tools\\test.ps1 -Accept')
  }
  console.log(`${chosen.length} tests, ${checks} checks, ${failed} failed`)
  process.exit(failed || !chosen.length ? 1 : 0) // none chosen: a mistyped --match passes nothing
}

if (process.argv[1] === fileURLToPath(import.meta.url)) {
  await main()
}
