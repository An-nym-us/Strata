// Writes OPEN.md: everything in ROADMAP.md that is not done, in one list. Every status list given to the
// owner is read from that file, not remembered (ROADMAP.md, problem 175: the file store was left off one).
//
//   node tools/open.mjs          writes OPEN.md
//   node tools/open.mjs --check  fails when OPEN.md is behind, or a problem has no state
//
// Open work is a tick box in ROADMAP.md (`- [ ]`) under its heading. A problem under "Problems seen" ends with a
// line of its own that says its state: `State: Open`, `State: Fixed` or `State: Kept` (as it is, on purpose).
// Only that line counts: words such as "fixed" in the prose were once read as the state, and were wrong.
import { readFileSync, writeFileSync } from 'node:fs'
import { join } from 'node:path'
import { root } from './lib.mjs'

const text = readFileSync(join(root, 'ROADMAP.md'), 'utf8').replace(/\r\n/g, '\n')
const lines = text.split('\n')

// The tick boxes that are not ticked, under the heading they stand under; an item's further lines belong to it.
const work = new Map()
let heading = ''
for (let at = 0; at < lines.length; at += 1) {
  const head = /^#{2,3} (.*)$/.exec(lines[at])
  if (head) {
    heading = head[1]
  }
  const box = /^\s*- \[ \] (.*)$/.exec(lines[at])
  if (box) {
    let said = box[1]
    while (at + 1 < lines.length && /^\s{4,}\S/.test(lines[at + 1]) && !/^\s*- \[/.test(lines[at + 1])) {
      at += 1
      said += ` ${lines[at].trim()}`
    }
    work.set(heading, [...(work.get(heading) || []), said])
  }
}

// The problems, each with the state its own words give.
const from = text.indexOf('\n## Problems seen')
const to = text.indexOf('\n## ', from + 1)
const problems = text
  .slice(from, to)
  .split(/\n(?=\d+\. \*\*)/)
  .slice(1)
  .map((entry) => {
    const number = Number(/^(\d+)\./.exec(entry)[1])
    const title = (/^\d+\. \*\*(.*?)\*\*/s.exec(entry) || [null, entry.split('\n')[0]])[1].replace(/\s+/g, ' ')
    const state = (/^\s*State: (Open|Fixed|Kept)\b/m.exec(entry) || [null, 'unsaid'])[1]
    return { number, title, state }
  })

const out = ['# What is open', '', 'Written by `node tools/open.mjs` from ROADMAP.md. Do not edit: change ROADMAP.md and run it again.', '']
const count = [...work.values()].reduce((sum, items) => sum + items.length, 0)
out.push(`## Work not done: ${count} items`, '')
for (const [name, items] of work) {
  out.push(`### ${name}`, '', ...items.map((item) => `- ${item}`), '')
}
const open = problems.filter((one) => one.state === 'Open')
const unsaid = problems.filter((one) => one.state === 'unsaid')
out.push(`## Problems open: ${open.length} of ${problems.length}`, '', ...open.map((one) => `- ${one.number}. ${one.title}`), '')
const made = out.join('\n')

if (process.argv.includes('--check')) {
  const said = []
  let have = ''
  try {
    have = readFileSync(join(root, 'OPEN.md'), 'utf8').replace(/\r\n/g, '\n')
  } catch {
    have = ''
  }
  if (have !== made) {
    said.push('OPEN.md is behind ROADMAP.md: run node tools/open.mjs')
  }
  for (const one of unsaid) {
    said.push(`problem ${one.number} does not say its state: end it with a line State: Open, State: Fixed or State: Kept`)
  }
  console.log(said.join('\n'))
  process.exit(said.length ? 1 : 0)
}
writeFileSync(join(root, 'OPEN.md'), made)
console.log(`OPEN.md: ${count} items of work, ${open.length} problems open of ${problems.length}`)
