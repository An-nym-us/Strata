// Writes OPEN.md: everything in ROADMAP.md that is not done, in one list. Every status list given to the
// owner is read from that file, not remembered (the file store was once left off one).
//
//   node tools/open.mjs          writes OPEN.md
//   node tools/open.mjs --check  fails when OPEN.md is behind, a problem has no state, or a problem cannot be read
//
// Open work is a tick box in ROADMAP.md (`- [ ]`) under its heading. A problem under "Problems seen" says its state at the
// end of a line: `State: Open`, `State: Fixed` or `State: Kept` (as it is, on purpose). Nothing else counts as the state:
// words such as "fixed" in the prose were once read as it, and were wrong. Fixed ones are taken out (git has them), so how
// many problems there ever were is the last number used, which the section says.
// A comment in the code that starts `// review:` is listed too: a hard part a stronger model is to go through.
import { readFileSync, writeFileSync } from 'node:fs'
import { join } from 'node:path'
import { isCpp, isScript, projectFiles, read, root } from './lib.mjs'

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

// The problems, each with the state its own words give. A numbered line starts one whether its title is bold or not;
// one with no positive number or no title is named and stops the run before OPEN.md can silently leave it out.
const from = text.indexOf('\n## Problems seen')
const to = text.indexOf('\n## ', from + 1)
const malformed = []
const problems = text
  .slice(from, to)
  .split(/\n(?=\d+\.(?:\s|$))/)
  .slice(1)
  .map((entry) => {
    const first = entry.split('\n')[0]
    const number = Number(/^(\d+)\./.exec(entry)[1])
    const plainTitle = first.replace(/^\d+\.\s*/, '').replace(/\s*State: (?:Open|Fixed|Kept)\.?\s*$/, '')
    const title = (/^\d+\. \*\*(.*?)\*\*/s.exec(entry) || [null, plainTitle])[1].replace(/\s+/g, ' ')
    const state = (/(?:^|\s)State: (Open|Fixed|Kept)\.?$/m.exec(entry) || [null, 'unsaid'])[1]
    if (!(number > 0)) {
      malformed.push(`ROADMAP.md: problem ${number} under "Problems seen" is not a positive number`)
    }
    if (!title.trim()) {
      malformed.push(`ROADMAP.md: problem ${number} under "Problems seen" has no title`)
    }
    return { number, title, state }
  })
if (malformed.length) {
  console.log(malformed.join('\n'))
  process.exit(1)
}
const lastNumber = Number((/Last number used: (\d+)/.exec(text) || [null, 0])[1])
const everSeen = Math.max(lastNumber, ...problems.map((one) => one.number))

const out = ['# What is open', '', 'Written by `node tools/open.mjs` from ROADMAP.md. Do not edit: change ROADMAP.md and run it again.', '']
const count = [...work.values()].reduce((sum, items) => sum + items.length, 0)
out.push(`## Work not done: ${count} items`, '')
for (const [name, items] of work) {
  out.push(`### ${name}`, '', ...items.map((item) => `- ${item}`), '')
}
const open = problems.filter((one) => one.state === 'Open')
const unsaid = problems.filter((one) => one.state === 'unsaid')
out.push(`## Problems open: ${open.length} of ${everSeen}`, '', ...open.map((one) => `- ${one.number}. ${one.title}`), '')
const marked = projectFiles()
  .filter((file) => (isCpp(file) || isScript(file)) && file !== 'tools/open.mjs')
  .flatMap((file) =>
    read(file)
      .split('\n')
      .map((line) => /\/\/ review: (.*)$/.exec(line.trimEnd()))
      .filter(Boolean)
      .map((found) => `- ${file}: ${found[1]}`),
  )
out.push(`## Parts of the code marked for a stronger model to go through: ${marked.length}`, '', ...marked, '')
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
  if (everSeen > lastNumber) {
    said.push(`ROADMAP.md: the last problem is ${everSeen}; write "Last number used: ${everSeen}" under "Problems seen"`)
  }
  console.log(said.join('\n'))
  process.exit(said.length ? 1 : 0)
}
writeFileSync(join(root, 'OPEN.md'), made)
console.log(`OPEN.md: ${count} items of work, ${open.length} problems open of ${everSeen}`)
