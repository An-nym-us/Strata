// Runs the C++ tests, each one alone in a process of its own, many at a time.
//
//   node tools/tests.mjs <strata_tests program>               every test
//   node tools/tests.mjs <program> --match "companies|access"  only tests whose name matches
//   node tools/tests.mjs <program> --accept                    write tests/snapshots as the product is now
//   anything after "--" goes to the test program itself (-- --apps <folder>)
//
// A test alone in its process starts from a clean world: it cannot lean on what an earlier test
// left behind, and cannot hide a fault by leaving something itself. One that crashes or hangs takes
// nothing down with it. Prints what failed and "<n> checks, <m> failed", and fails when anything did.
import { spawn, spawnSync } from 'node:child_process'
import { mkdirSync, rmSync } from 'node:fs'
import { cpus, tmpdir } from 'node:os'
import { dirname, join } from 'node:path'
import { fileURLToPath } from 'node:url'

const limit = 900_000 // milliseconds one test may take (in the sanitizers' builds, many at a time, a minute's work takes ten)

// The names of the program's tests, in their order: a test's place is the number `--only` takes.
export function listTests(program, args = []) {
  const run = spawnSync(program, ['--list', ...args], { cwd: dirname(program), encoding: 'utf8' })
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

// Runs test number `at`; gives { at, checks, failed, crashed, out, ms }. One that did not come to its end could not
// drop its tables: that is done for it, or the database swells until every test is slow. It gets a folder of its own for
// what it puts into files, which is gone with it however it ended.
function runOnce(program, at, args = [], env = process.env, most = limit) {
  return new Promise((done) => {
    const began = Date.now()
    let out = ''
    const name = `${began}x${process.pid}x${(runs += 1)}`
    const folder = join(tmpdir(), `strata-test-${name}`)
    mkdirSync(folder)
    const end = (result) => {
      rmSync(folder, { recursive: true, force: true, maxRetries: 5 })
      done(result)
    }
    const child = spawn(program, ['--only', String(at), ...args], { cwd: dirname(program), env: { ...env, STRATA_TEST_RUN: name, TMP: folder, TEMP: folder, TMPDIR: folder } })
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
        spawn(program, ['--clean', name], { cwd: dirname(program), env, stdio: 'ignore' }).on('error', () => end(result)).on('close', () => end(result))
      }
    })
  })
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

// How many tests go at once: a test waits more than it works (password hashing apart).
export const width = () => Number(process.env.STRATA_TEST_JOBS) || Math.max(2, cpus().length - 2)

async function main() {
  const split = process.argv.indexOf('--')
  const own = split < 0 ? process.argv.slice(2) : process.argv.slice(2, split)
  const passed = split < 0 ? [] : process.argv.slice(split + 1)
  const program = own[0]
  const accept = own.includes('--accept')
  const env = { ...process.env, STRATA_ACCEPT: accept ? '1' : '' } // only said here: no setting left behind accepts anything
  const match = accept ? /^snapshot: / : own.includes('--match') ? new RegExp(own[own.indexOf('--match') + 1], 'i') : null
  if (!program) {
    console.log('usage: node tools/tests.mjs <strata_tests program> [--match <pattern>] [--accept] [-- <arguments for it>]')
    process.exit(2)
  }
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
      console.log(result.out.split(/\r?\n/).filter(Boolean).slice(-14).join('\n'))
    } else if (result.failed) {
      console.log(result.out.split(/\r?\n/).filter((line) => /FAIL/.test(line)).join('\n'))
    } else if (result.checks === 0 && !/^\s*skip /m.test(result.out)) {
      failed += 1
      console.log(`  FAIL ${chosen[index].name}: it checks nothing`)
    }
  })
  if (own.includes('--slow')) {
    results.map((result, index) => ({ ms: result.ms, name: chosen[index].name })).sort((a, b) => b.ms - a.ms).slice(0, 12).forEach((test) => console.log(`  ${test.ms} ms  ${test.name}`))
  }
  if (chosen.some((test, index) => test.name.startsWith('snapshot: ') && results[index].failed)) {
    console.log('  a change that is meant is accepted with: tools\\test.ps1 -Accept')
  }
  console.log(`${chosen.length} tests, ${checks} checks, ${failed} failed`)
  process.exit(failed ? 1 : 0)
}

if (process.argv[1] === fileURLToPath(import.meta.url)) {
  await main()
}
