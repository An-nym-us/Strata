// Draws PLAN.md as the project board: one page that shows what is done, what is under way and what comes next.
//
//   node tools/board.mjs <file.html>   writes the page
//   node tools/board.mjs --check       fails when not exactly one thing is under way, or something open is on no stage
import { writeFileSync } from 'node:fs'
import { basename } from 'node:path'

import { read } from './lib.mjs'

const marks = { x: 'done', '>': 'now', ' ': 'todo' }
const stages = []
const waiting = []
let stage = null
for (const line of read('PLAN.md').split('\n')) {
  const heading = /^## (.*)$/.exec(line)
  const step = /^- \[([x> ])\] (.*)$/.exec(line)
  const covers = /^covers: (.*)$/.exec(line)
  if (heading) {
    stage = { name: heading[1], covers: [], steps: [] }
    if (heading[1] !== 'Waiting for the owner') {
      stages.push(stage)
    }
  } else if (covers) {
    stage.covers = covers[1].split(', ')
  } else if (step) {
    stage.steps.push({ state: marks[step[1]], text: step[2] })
  } else if (stage && /^- /.test(line)) {
    waiting.push(line.slice(2))
  }
}
const open = read('OPEN.md')
const problems = Number(/^## Problems open: (\d+)/m.exec(open)[1])
const work = Number(/^## Work not done: (\d+)/m.exec(open)[1])

if (process.argv.includes('--check')) {
  const said = []
  const now = stages.flatMap((one) => one.steps).filter((step) => step.state === 'now')
  if (now.length !== 1) {
    said.push(`PLAN.md has ${now.length} things under way ([>]); it is one at a time`)
  }
  const headings = [...open.matchAll(/^#{2,3} (.*)$/gm)].map((found) => found[1]).filter((name) => !name.startsWith('Work not done'))
  for (const name of headings) {
    if (!stages.some((one) => one.covers.some((begins) => name.startsWith(begins)))) {
      said.push(`nothing in PLAN.md covers "${name}" of OPEN.md: give it a stage`)
    }
  }
  console.log(said.join('\n'))
  process.exit(said.length ? 1 : 0)
}

const safe = (text) => text.replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;')
const current = stages.find((one) => one.steps.some((step) => step.state === 'now'))
const doing = current.steps.find((step) => step.state === 'now')
const next = current.steps.filter((step) => step.state === 'todo').slice(0, 1)[0]
const done = current.steps.filter((step) => step.state === 'done').length
const layer = (one, index) => {
  const finished = one.steps.every((step) => step.state === 'done')
  const kind = one === current ? 'now' : finished ? 'done' : 'todo'
  const says = one === current ? `${done} of ${one.steps.length} done` : finished ? 'Finished' : `${one.steps.length} to do`
  return `<section class="layer ${kind}" style="--depth:${index}"><div class="in"><header><h2>${safe(one.name)}</h2><span>${says}</span></header>
<ul>${one.steps.map((step) => `<li class="${step.state}">${safe(step.text)}</li>`).join('')}</ul></div></section>`
}
const day = new Date().toLocaleDateString('en-US', { weekday: 'long', month: 'long', day: 'numeric' })
const page = `<!DOCTYPE html>
<html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width, initial-scale=1">
<title>Strata project board</title>
<meta name="claude:search" content="A one-page project board for a software project. It shows the one job under way, what comes after it, and every stage of the plan as layers of ground, from what is built down to what comes later. Also a roadmap, status page or to-do overview.">
<link rel="stylesheet" href="https://fonts.googleapis.com/css2?family=Outfit:wght@500;600&family=Inter:wght@400;500;600&display=swap">
<style>
:root{color-scheme:dark light;--bg:light-dark(#f3f7f6,#0d1318);--ink:light-dark(#10211f,#e8f1ef);--soft:light-dark(#48605c,#9db3af);--teal:light-dark(#0b7f70,#2dd4bf);--sun:light-dark(#b45309,#ffb547);--rock:light-dark(#dfe9e6,#16202a);--deep:light-dark(#b9cbc6,#070b0f)}
:root:not([data-theme]){color-scheme:dark}
:root[data-theme=light]{color-scheme:light}:root[data-theme=dark]{color-scheme:dark}
*{box-sizing:border-box;min-width:0}
body{margin:0;background:var(--bg);color:var(--ink);font:17px/1.5 Inter,system-ui,sans-serif;overflow-x:clip}
.in{max-width:1080px;margin:auto;padding-inline:max(5vw,18px)}
h1,h2,.doing{font-family:Outfit,Inter,sans-serif;margin:0}
.top{padding-block:clamp(26px,4vw,48px)}
.top p{margin:0;color:var(--soft)}
h1{font-size:20px;font-weight:600}
.doing{font-size:clamp(34px,6.4vw,52px);line-height:1.06;font-weight:600;margin:22px 0 14px;max-width:17ch}
.bar{height:14px;border-radius:7px;background:var(--rock);overflow:hidden;margin:20px 0 8px}
.bar i{display:block;height:100%;background:var(--teal)}
.facts{display:flex;flex-wrap:wrap;gap:10px 34px;margin-top:22px}
.facts b{font-family:Outfit,sans-serif;font-size:30px;line-height:1.1;display:block}
.facts div{color:var(--soft);font-size:15px}.facts b{color:var(--ink)}
.you{background:var(--sun);color:light-dark(#fff,#221400);padding-block:16px}
.you p{margin:0;font-weight:600}.you ul{margin:4px 0 0;padding-left:20px}
.layer{--mix:calc(var(--depth)*13%);background:color-mix(in oklab,var(--rock),var(--deep) var(--mix));padding-block:26px 40px;margin-top:-16px;clip-path:polygon(0 16px,12% 5px,27% 14px,44% 2px,61% 13px,78% 4px,91% 15px,100% 6px,100% 100%,0 100%)}
.layer header{display:flex;flex-wrap:wrap;justify-content:space-between;align-items:baseline;gap:2px 16px;margin:14px 0 12px}
h2{font-size:24px;font-weight:600;line-height:1.2}.layer header span{color:var(--soft);font-size:15px}
.layer ul{list-style:none;margin:0;padding:0;display:grid;grid-template-columns:repeat(auto-fit,minmax(min(100%,300px),1fr));gap:8px 28px}
.layer li{padding-left:30px;position:relative}
.layer li::before{content:"";position:absolute;left:2px;top:5px;width:15px;height:15px;border-radius:50%;border:2px solid var(--soft)}
.layer li.done{color:var(--soft)}.layer li.done::before{background:var(--teal);border-color:var(--teal)}
.layer li.now{font-weight:600}.layer li.now::before{border-color:var(--sun);background:var(--sun);box-shadow:0 0 0 4px color-mix(in oklab,var(--sun),transparent 72%)}
.layer.now{background:light-dark(#c9f0ea,#10393a)}
.layer.now header span{color:var(--teal);font-weight:600}
</style></head><body>
<div class="in top"><h1>Strata</h1><p>Updated ${day}</p>
<p style="margin-top:26px">Working on now</p><p class="doing" style="color:var(--ink);margin:4px 0 12px">${safe(doing.text)}</p>
${next ? `<p>Then: ${safe(next.text)}</p>` : ''}
<div class="bar" role="img" aria-label="${done} of ${current.steps.length} steps done"><i style="width:${Math.round((100 * done) / current.steps.length)}%"></i></div>
<p>${safe(current.name)}: ${done} of ${current.steps.length} steps done</p>
<div class="facts"><div><b>${problems}</b>known problems open</div><div><b>${work}</b>things still to build</div><div><b>${stages.filter((one) => one.steps.some((step) => step.state !== 'done')).length}</b>stages to go</div></div></div>
${waiting.length ? `<div class="you"><div class="in"><p>Needs you</p><ul>${waiting.map((one) => `<li>${safe(one)}</li>`).join('')}</ul></div></div>` : ''}
${stages.map(layer).join('\n')}
</body></html>
`
const file = process.argv[2]
if (!file) {
  console.log('usage: node tools/board.mjs <file.html> | --check')
  process.exit(1)
}
writeFileSync(file, page)
console.log(`${basename(file)}: now "${doing.text}", ${done} of ${current.steps.length} in "${current.name}"`)
