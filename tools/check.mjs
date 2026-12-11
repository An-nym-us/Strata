// The project checks itself. One command, before every commit:
//
//   node tools/check.mjs          the quick checks (a few seconds)
//   node tools/check.mjs --all    also builds the C++ and runs every test
//   node tools/check.mjs --all --cross   and the sample apps built by the other compilers found
//
// Quick checks:
//   index      INDEX.md and INDEX-symbols.md match the code
//   private    no file names the computer or the person it was written on
//   docs       the README and the roadmap agree with the code, their links lead somewhere,
//              and the sections that must never be lost are there
//   comments   every source file opens by saying what it is for (that sentence is its index entry)
//   apps       every app's manifest names files that exist; translations are complete
//   repeats    no block of code is written twice
//   format     the C++ is formatted as .clang-format says
//   client     the web client's unit tests pass
// With --all:
//   build      the web client builds; the C++ builds and its tests pass, in memory and,
//              when STRATA_TEST_POSTGRES and STRATA_PG_ROOT are set, on PostgreSQL
//   texts      the translation files hold exactly the texts the code has now
//   fuzz       every reader of outside text gets random inputs for 30 seconds under AddressSanitizer
//              (tools/fuzz.ps1), starting from every input kept for it; a find fails the check
//
// It also prints the biggest files and longest functions: nothing fails on size,
// but that is where bloat shows first.
import { execFileSync, spawnSync } from 'node:child_process'
import { existsSync } from 'node:fs'
import { dirname, join } from 'node:path'

import { cppSymbols, fuzzInput, isCpp, isScript, projectFiles, purposeOf, read, root } from './lib.mjs'

const all = process.argv.includes('--all')
const files = projectFiles()
const results = []
const report = (name, problems, note = '') => {
  results.push({ name, ok: problems.length === 0, problems, note })
}

// ---- index ------------------------------------------------------------------------------
{
  const run = spawnSync(process.execPath, [join(root, 'tools/index.mjs'), '--check'], { encoding: 'utf8' })
  report('index', run.status === 0 ? [] : run.stdout.trim().split('\n'))
}

// ---- private ----------------------------------------------------------------------------
{
  // Written in pieces so that this file does not find itself.
  const slash = '[\\\\/]'
  const patterns = [new RegExp(`[A-Za-z]:${slash}Users${slash}`), new RegExp(`${slash}home${slash}[a-z]`), new RegExp(`App${'Data'}${slash}`), new RegExp(`${slash}Users${slash}[A-Za-z]`)]
  const problems = []
  for (const file of files) {
    read(file)
      .split('\n')
      .forEach((line, at) => {
        if (patterns.some((pattern) => pattern.test(line))) {
          problems.push(`${file}:${at + 1} names a folder of the computer it was written on`)
        }
      })
  }
  report('private', problems)
}

// ---- docs -------------------------------------------------------------------------------
{
  const problems = []
  const readme = read('README.md')
  const roadmap = read('ROADMAP.md')
  const version = /#define STRATA_ABI_VERSION (\d+)u/.exec(read('include/Strata/Abi.h'))
  if (!version) {
    problems.push('include/Strata/Abi.h: STRATA_ABI_VERSION was not found')
  } else if (!new RegExp(`interface version[^\\n]{0,40}\\b${version[1]}\\b`, 'i').test(readme) && !new RegExp(`version ${version[1]}\\b`).test(readme)) {
    problems.push(`README.md does not say the interface version is ${version[1]}`)
  }
  // Sections that hold what the project's owner decided or asked for: an edit must never drop them.
  for (const heading of ['## Security', '## After phase 8', '## Decisions', '## Phase 9', '## Phase 10']) {
    if (!roadmap.split('\n').some((line) => line.startsWith(heading))) {
      problems.push(`ROADMAP.md has lost its "${heading}" section`)
    }
  }
  for (const file of files.filter((name) => name.endsWith('.md'))) {
    // Code is not prose: a lambda written [](...) is not a link.
    const text = read(file).replace(/```[\s\S]*?```/g, '').replace(/`[^`\n]*`/g, '')
    for (const link of text.matchAll(/\]\(([^)#\s]+)(#[^)]*)?\)/g)) {
      if (/^[a-z]+:/.test(link[1])) {
        continue
      }
      if (!existsSync(join(root, dirname(file), link[1]))) {
        problems.push(`${file} links to ${link[1]}, which does not exist`)
      }
    }
  }
  report('docs', problems)
}

// ---- comments ---------------------------------------------------------------------------
{
  const described = files.filter((file) => /\.(h|cpp|js|mjs|vue|css|py|ps1|bat|xml)$/.test(file) && !fuzzInput(file))
  report(
    'comments',
    described.filter((file) => !purposeOf(file, read(file))).map((file) => `${file} does not open with a comment saying what it is for`),
    `${described.length} files`,
  )
}

// ---- apps -------------------------------------------------------------------------------
{
  const problems = []
  let texts = 0
  for (const manifest of files.filter((file) => /^apps\/[^/]+\/app\.json$/.test(file))) {
    const folder = dirname(manifest)
    let app
    try {
      app = JSON.parse(read(manifest))
    } catch (failure) {
      problems.push(`${manifest} is not JSON: ${failure.message}`)
      continue
    }
    for (const data of app.data || []) {
      if (!existsSync(join(root, folder, data))) {
        problems.push(`${manifest} lists ${data}, which does not exist`)
      }
    }
    for (const listed of files.filter((file) => file.startsWith(`${folder}/`) && /\/(data|views)\/[^/]+\.(xml|csv)$/.test(file))) {
      if (!(app.data || []).includes(listed.slice(folder.length + 1))) {
        problems.push(`${listed} is not listed in ${manifest}, so it is never loaded`)
      }
    }
  }
  for (const po of files.filter((file) => file.endsWith('.po'))) {
    const entries = read(po).split('\n\n').filter((entry) => /msgctxt/.test(entry))
    texts += entries.length
    const empty = entries.filter((entry) => /msgstr ""\s*$/.test(entry)).length
    if (empty) {
      problems.push(`${po}: ${empty} text(s) are not translated`)
    }
  }
  report('apps', problems, `${texts} translated texts`)
}

// ---- repeats ----------------------------------------------------------------------------
// A block counts as written twice when WINDOW lines in a row that say something
// (not a lone brace, not a comment) are the same in two places.
const WINDOW = 8
{
  const where = new Map()
  const sources = files.filter((file) => (isCpp(file) || isScript(file)) && !file.startsWith('tests/') && !file.startsWith('client/tests/'))
  const perFile = new Map()
  for (const file of sources) {
    const kept = []
    read(file)
      .split('\n')
      .forEach((line, at) => {
        const said = line.replace(/\/\/.*$/, '').replace(/\s+/g, ' ').trim()
        if (said.length >= 10 && !/^(else|break;|continue;|return;|\}|\{|\}\);?|#include .*|import .*)$/.test(said)) {
          kept.push({ said, at: at + 1 })
        }
      })
    perFile.set(file, kept)
    for (let start = 0; start + WINDOW <= kept.length; start += 1) {
      const key = kept.slice(start, start + WINDOW).map((line) => line.said).join('\n')
      where.set(key, [...(where.get(key) || []), { file, start }])
    }
  }
  // Windows that follow each other are one block: keep the first window of each run.
  const blocks = []
  const seen = new Set()
  for (const places of where.values()) {
    if (places.length < 2) {
      continue
    }
    const [first, second] = places
    if (seen.has(`${first.file}:${first.start - 1}|${second.file}:${second.start - 1}`)) {
      seen.add(`${first.file}:${first.start}|${second.file}:${second.start}`)
      continue
    }
    seen.add(`${first.file}:${first.start}|${second.file}:${second.start}`)
    let length = WINDOW
    const one = perFile.get(first.file)
    const two = perFile.get(second.file)
    while (one[first.start + length] && two[second.start + length] && one[first.start + length].said === two[second.start + length].said && (first.file !== second.file || first.start + length < second.start)) {
      length += 1
    }
    blocks.push({ length, places: places.map((place) => `${place.file}:${perFile.get(place.file)[place.start].at}`) })
  }
  blocks.sort((left, right) => right.length - left.length)
  report(
    'repeats',
    blocks.map((block) => `${block.length} lines written ${block.places.length} times: ${block.places.join(', ')}`),
  )
}

// ---- format -----------------------------------------------------------------------------
{
  const candidates = [process.env.CLANG_FORMAT, 'clang-format']
  const vswhere = join(process.env['ProgramFiles(x86)'] || '', 'Microsoft Visual Studio', 'Installer', 'vswhere.exe')
  if (existsSync(vswhere)) {
    const found = spawnSync(vswhere, ['-latest', '-prerelease', '-property', 'installationPath'], { encoding: 'utf8' }).stdout.trim()
    candidates.push(join(found, 'VC', 'Tools', 'Llvm', 'x64', 'bin', 'clang-format.exe'))
  }
  const tool = candidates.find((candidate) => candidate && spawnSync(candidate, ['--version'], { encoding: 'utf8' }).status === 0)
  if (!tool) {
    report('format', [], 'skipped: clang-format was not found (set CLANG_FORMAT)')
  } else {
    const cpp = files.filter(isCpp)
    const run = spawnSync(tool, ['--dry-run', '--Werror', ...cpp], { cwd: root, encoding: 'utf8' })
    const bad = [...new Set((run.stderr || '').split('\n').map((line) => /^(.*?):\d+:\d+: error/.exec(line)).filter(Boolean).map((found) => found[1]))]
    report('format', bad.map((file) => `${file} is not formatted: run clang-format -i on it`), `${cpp.length} files`)
  }
}

// ---- client -----------------------------------------------------------------------------
const npm = (args) => spawnSync(process.platform === 'win32' ? 'npm.cmd' : 'npm', args, { cwd: join(root, 'client'), encoding: 'utf8', shell: process.platform === 'win32' })
{
  if (!existsSync(join(root, 'client', 'node_modules'))) {
    report('client', [], 'skipped: run "npm install" in client/ first')
  } else {
    const run = npm(['test'])
    const passed = /pass (\d+)/.exec(run.stdout || '')
    report('client', run.status === 0 ? [] : (run.stdout + run.stderr).split('\n').filter((line) => /not ok|✖|Error/.test(line)).slice(0, 10), passed ? `${passed[1]} tests` : '')
  }
}

// ---- build (with --all) -----------------------------------------------------------------
if (all) {
  const problems = []
  const notes = []
  if (existsSync(join(root, 'client', 'node_modules'))) {
    const built = npm(['run', 'build'])
    if (built.status !== 0) {
      problems.push('the web client does not build', ...(built.stdout + built.stderr).split('\n').filter((line) => /error/i.test(line)).slice(0, 5))
    }
  }
  if (process.platform === 'win32') {
    const run = spawnSync('powershell', ['-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', join(root, 'tools', 'test.ps1'), ...(process.argv.includes('--cross') ? ['-Cross'] : [])], { cwd: root, encoding: 'utf8' })
    const lines = (run.stdout || '').split('\n').map((line) => line.trim()).filter(Boolean)
    notes.push(...lines.filter((line) => /checks, \d+ failed|skipped/.test(line)))
    if (run.status !== 0) {
      problems.push(...lines.filter((line) => /FAIL|error|failed|no result/.test(line) && !/, 0 failed/.test(line)).slice(0, 20), 'tools/test.ps1 did not pass')
    }
  } else {
    notes.push('skipped: the C++ build script is for Windows so far')
  }
  report('build', problems, notes.join('; '))

  // `strata gather` rewrites an app's template and keeps its .po files in line with it:
  // when that changes a file, a text was added or changed and nobody gathered since.
  const built = process.env.STRATA_BUILD_DIR || join(root, 'build')
  const strata = join(built, process.platform === 'win32' ? 'strata.exe' : 'strata')
  const behind = []
  let gathered = 0
  if (existsSync(strata)) {
    for (const template of files.filter((file) => /^apps\/[^/]+\/i18n\/[^/]+\.pot$/.test(file))) {
      const folder = template.split('/').slice(0, 2).join('/')
      const mine = files.filter((file) => file.startsWith(`${folder}/i18n/`))
      const before = mine.map(read)
      const run = spawnSync(strata, ['gather', join(root, folder), join(built, 'apps')], { cwd: root, encoding: 'utf8' })
      gathered += 1
      if (run.status !== 0) {
        behind.push(`strata gather ${folder} failed: ${(run.stdout + run.stderr).trim().split('\n').pop()}`)
        continue
      }
      mine.forEach((file, at) => {
        if (read(file) !== before[at]) {
          behind.push(`${file} was behind the code and is rewritten now: fill in what is new, then check again`)
        }
      })
      const open = /(\d+) to translate/g
      for (const found of run.stdout.matchAll(open)) {
        if (found[1] !== '0') {
          behind.push(`${folder}: ${found[1]} text(s) to translate`)
        }
      }
    }
  }
  report('texts', behind, existsSync(strata) ? `${gathered} apps gathered` : 'skipped: nothing is built')

  // Each fuzz target starts from every input kept for it, so this also replays them under the sanitizer.
  if (process.platform === 'win32') {
    const run = spawnSync('powershell', ['-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', join(root, 'tools', 'fuzz.ps1'), '-Seconds', '30'], { cwd: root, encoding: 'utf8' })
    const lines = (run.stdout || '').split('\n').map((line) => line.trim()).filter(Boolean)
    report('fuzz', run.status === 0 ? [] : [...lines.filter((line) => /FIND|error|saved:|log:/.test(line)).slice(0, 20), 'tools/fuzz.ps1 found something'], lines.filter((line) => /^fuzz: /.test(line)).join('; '))
  } else {
    report('fuzz', [], 'skipped: the fuzz programs are built with cl so far')
  }
}

// ---- sizes: nothing fails here, it is where to look ---------------------------------------
const sizes = files
  .filter((file) => isCpp(file) || isScript(file) || file.endsWith('.css'))
  .map((file) => ({ file, lines: read(file).split('\n').length }))
  .sort((left, right) => right.lines - left.lines)
const longest = []
for (const file of files.filter(isCpp)) {
  const lines = read(file).split('\n')
  for (const symbol of cppSymbols(lines.join('\n'))) {
    if (symbol.kind !== 'function') {
      continue
    }
    // The function's opening brace follows its declaration; its end is the brace at the same depth.
    const open = symbol.line + 1
    const depth = lines[open].length - lines[open].trimStart().length
    const close = lines.findIndex((line, index) => index > open && /^\}/.test(line.trimStart()) && line.length - line.trimStart().length === depth)
    if (close > open) {
      longest.push({ name: `${file}: ${[...symbol.parents, symbol.name].join('::')}`, lines: close - open + 1 })
    }
  }
}
longest.sort((left, right) => right.lines - left.lines)

// ---- say it -----------------------------------------------------------------------------
console.log('')
for (const result of results) {
  console.log(`${result.ok ? 'ok  ' : 'FAIL'}  ${result.name.padEnd(8)} ${result.note}`)
  for (const problem of result.problems.slice(0, 25)) {
    console.log(`        ${problem}`)
  }
  if (result.problems.length > 25) {
    console.log(`        ... and ${result.problems.length - 25} more`)
  }
}
const total = sizes.reduce((sum, entry) => sum + entry.lines, 0)
console.log(`\nsize: ${total.toLocaleString('en')} lines of code in ${sizes.length} files (tests included)`)
console.log(`  biggest files:     ${sizes.slice(0, 5).map((entry) => `${entry.file} ${entry.lines}`).join(', ')}`)
console.log(`  longest functions: ${longest.slice(0, 5).map((entry) => `${entry.name} ${entry.lines}`).join(', ')}`)
const failed = results.filter((result) => !result.ok)
console.log(failed.length ? `\n${failed.length} check(s) failed: ${failed.map((result) => result.name).join(', ')}` : '\nall checks passed')
process.exit(failed.length ? 1 : 0)
