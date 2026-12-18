// Runs clang-tidy over every C++ file of a build folder that has a compile_commands.json, many at
// once, with the checks of .clang-tidy. Run by `tools/test.ps1 -Analyze`.
//
//   node tools/tidy.mjs <clang-tidy> <build folder>
//
// Each finding is printed once, however many files include the header it is in; any finding fails.
// Left out: third_party (not ours), the files the build writes, and tests/fixtures/Probe.cpp, whose
// functions do on purpose what an analyzer must find.
import { execFile } from 'node:child_process'
import { readFileSync } from 'node:fs'
import { relative } from 'node:path'

import { root } from './lib.mjs'
import { inParallel, width } from './tests.mjs'

const [tidy, build] = process.argv.slice(2)
const files = [...new Set(JSON.parse(readFileSync(`${build}/compile_commands.json`, 'utf8')).map((entry) => entry.file))].filter((file) => !/third_party|_files\.cpp$|Probe\.cpp$|Noto[A-Za-z]+-[A-Za-z]+\.cpp$/.test(file))

const look = (file) =>
  new Promise((done) => {
    execFile(tidy, ['-p', build, '--quiet', '--extra-arg=-w', file], { cwd: root, encoding: 'utf8', maxBuffer: 1 << 28 }, (error, out, err) => done(error && !/(warning|error): /.test(out) ? `${file}: error: clang-tidy stopped: ${err.trim().split('\n').pop()}` : out))
  })
// Shown first to find something: an analyzer that is not working finds nothing either.
if (!(await look('tests/fixtures/Probe.cpp')).includes('clang-analyzer-cplusplus.NewDelete')) {
  console.log('static analysis (clang-tidy): error: it did not find the mistake made on purpose in tests/fixtures/Probe.cpp')
  process.exit(1)
}
const told = await inParallel(files.map((file) => () => look(file)), width())
const found = new Set()
for (const line of told.join('\n').split(/\r?\n/)) {
  if (/(warning|error): /.test(line) && !/third_party/.test(line)) {
    const [, path, rest] = /^(.*?)([:(]\d+.*)$/.exec(line) ?? [, '', line]
    found.add(path ? relative(root, path).replace(/\\/g, '/') + rest : rest)
  }
}
found.forEach((line) => console.log(`  ${line.replace(/(warning|error): /, 'FAIL ')}`))
console.log(`static analysis (clang-tidy): ${files.length} files, ${found.size} findings`)
process.exit(found.size ? 1 : 0)
