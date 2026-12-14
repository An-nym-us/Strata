// Draws PLAN.md as the project board: one page that shows what is done, what is under way and what comes next.
//
//   node tools/board.mjs <file.html> [words]   writes the page; the words say what runs at this moment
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
    const parts = /^(.*) \{(\d+)\/(\d+)\}$/.exec(step[2])
    stage.steps.push({ state: marks[step[1]], text: parts ? parts[1] : step[2], done: parts ? Number(parts[2]) : step[1] === 'x' ? 1 : 0, of: parts ? Number(parts[3]) : 1 })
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
const part = (step) => (step.state === 'done' ? 1 : Math.min(0.99, step.done / step.of)) // a step is whole only when it is ticked
const whole = Math.round((100 * current.steps.reduce((sum, step) => sum + part(step), 0)) / current.steps.length)
const finished = current.steps.filter((step) => step.state === 'done').length
const later = stages.slice(stages.indexOf(current) + 1)
const percent = (step) => Math.round(100 * part(step))
const bar = (filled, label) => `<div class="bar" role="img" aria-label="${label}"><i style="--part:${filled}%"></i></div>`
const counted = (step) => (step.state === 'done' ? 'Done' : step.of > 1 ? `${step.done} of ${step.of}` : 'To do')
const row = (step) => `<li><p><b>${safe(step.text)}</b><span>${counted(step)}</span></p>${bar(percent(step), `${percent(step)} percent`)}</li>`
const built = (one) => one.steps.filter((step) => step.state === 'done').length
const stageRow = (one) => `<li><p><b>${safe(one.name)}</b><span>${built(one) ? `${built(one)} of ${one.steps.length} built` : `${one.steps.length} steps`}</span></p>${bar(Math.round((100 * built(one)) / one.steps.length), `${built(one)} of ${one.steps.length}`)}<small>${one.steps.map((step) => (step.state === 'done' ? `<em>${safe(step.text)}</em>` : safe(step.text))).join(' · ')}</small></li>`
const layers = (state) => current.steps.filter((step) => step.state === state).map(row).join('')
const now = new Date()
const when = `${now.toLocaleDateString('en-US', { weekday: 'long' })} ${now.toLocaleTimeString('en-US', { hour: 'numeric', minute: '2-digit' })}`
const many = (count, part) => Array.from({ length: count }, (_, at) => part(at)).join('')
const drill = `<svg class="drill" viewBox="0 0 60 150" aria-hidden="true"><defs><clipPath id="cone"><path d="M8 52h44L30 148z"/></clipPath></defs><rect x="22" width="16" height="36" fill="#7c93a0"/><rect x="4" y="32" width="52" height="20" rx="5" fill="#ffb547"/><g clip-path="url(#cone)"><rect y="50" width="60" height="100" fill="#d5e0e5"/><g class="turn" stroke="#5f7683" stroke-width="9">${many(8, (at) => `<path d="M-4 ${54 + 20 * at}l68-18"/>`)}</g></g></svg>`
const page = `<!DOCTYPE html>
<html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width, initial-scale=1">
<title>Strata project board</title>
<meta name="claude:search" content="A progress board for a software project, drawn as a drill digging down through rock. Finished steps are the layers above the drill, the step under way is where it turns, and what comes later lies below, each with its own progress bar. Also a roadmap, status page, tracker or to-do overview.">
<link rel="stylesheet" href="https://fonts.googleapis.com/css2?family=Outfit:wght@500;600&family=Inter:wght@400;500;600&display=swap">
<style>
:root{color-scheme:dark;--ink:#eef6f4;--soft:#a9bfbb;--teal:#2dd4bf;--sun:#ffb547}
*{box-sizing:border-box;min-width:0}
body{margin:0;background:#0a0f14;color:var(--ink);font:16px/1.45 Inter,system-ui,sans-serif;overflow-x:clip}
h1,h2,.ring b{font-family:Outfit,Inter,sans-serif;font-weight:600;margin:0}p{margin:0}
ol{list-style:none;margin:0;padding:0}
.in{max-width:900px;margin:auto;padding-inline:16px}
header{background:linear-gradient(#17494a,#12353a);padding-block:22px}
header .in{display:flex;justify-content:space-between;align-items:center;gap:20px}
h1{font-size:clamp(26px,5vw,38px);line-height:1.08;margin-bottom:6px}header p{color:#c3dad6}
.ring{flex:none;width:112px;height:112px;border-radius:50%;background:conic-gradient(var(--teal) calc(var(--whole)*1%),#ffffff24 0);display:grid;place-items:center}
.ring div{width:88px;height:88px;border-radius:50%;background:#12353a;display:grid;place-content:center;text-align:center}
.ring b{font-size:29px;line-height:1}.ring span{font-size:13px;color:#c3dad6}
.layer .in{display:grid;grid-template-columns:72px minmax(0,1fr);gap:0 18px}
.shaft{position:relative;overflow:hidden;background:linear-gradient(90deg,#0c5c54,#1da795 45%,#0c5c54)}
.dug{background:linear-gradient(#1d3d40,#16302f)}.now{background:#1b4a46}.next{background:linear-gradient(#132528,#0f1a1f)}.deep{background:#0a0f14}
.now .shaft{background:linear-gradient(#1da795,#04070a 34%)}
.next .shaft{background:repeating-linear-gradient(#ffffff3d 0 8px,transparent 8px 18px) center/2px 100% no-repeat}
li{padding-block:9px}li p{display:flex;justify-content:space-between;gap:14px;align-items:baseline}
li b{font-weight:500}li span{flex:none;color:var(--soft);font-size:14px}
.dug ol{padding-block:8px}.dug li{padding-block:5px}.dug b{font-size:15px;color:#cfe3df}.dug .bar{height:4px;margin-top:4px}
.next ol,.deep ol{padding-block:10px}
.bar{height:8px;margin-top:7px;border-radius:9px;background:#ffffff1f;overflow:hidden}
.bar i{display:block;position:relative;overflow:hidden;width:var(--part);height:100%;border-radius:9px;background:var(--teal);transform-origin:left}
.now .text{align-self:center;padding-block:24px}.now h2{font-size:24px;line-height:1.15}.now .bar{height:16px;margin-block:14px 10px}.now .bar i{background:var(--sun)}.now p{color:#cfe3df}
.drill{position:absolute;left:8px;bottom:12px;width:56px;height:140px}
.now .shaft{min-height:176px}
.bit i{position:absolute;left:34px;bottom:12px;width:5px;height:5px;border-radius:50%;background:var(--sun);opacity:0}
.up{position:absolute;left:33px;width:6px;height:6px;border-radius:50%;background:#dcfff9;opacity:.75;top:calc(var(--s)*16.6%)}
.deep h2{font-size:21px;padding-top:26px}.deep .in{display:block}.deep li{padding-block:12px;border-bottom:1px solid #22303a}.deep small{display:block;margin-top:8px;font-size:14px;color:var(--soft)}em{font-style:normal;color:var(--teal)}
.you{background:var(--sun);color:#221400;padding-block:12px;font-weight:500}
@media(max-width:520px){.layer .in{grid-template-columns:56px minmax(0,1fr);gap:0 12px}.drill{left:0}.bit i{left:26px}.up{left:25px}.ring{width:92px;height:92px}.ring div{width:72px;height:72px}.ring b{font-size:24px}}
@media(prefers-reduced-motion:no-preference){
.bar i{animation:fill 1s cubic-bezier(.2,.7,.2,1) both}
.now .bar i::after{content:"";position:absolute;inset:0;background:linear-gradient(90deg,transparent,#fff9,transparent);animation:sweep 2s linear infinite}
.drill{animation:bob .45s ease-in-out infinite alternate}.turn{animation:turn .6s linear infinite}
.bit i{animation:spark 1.1s ease-out infinite;animation-delay:calc(var(--s)*-.12s);--x:calc((var(--s) - 4)*8px)}
.up{top:100%;animation:rise 6s linear infinite;animation-delay:calc(var(--s)*-1s)}}
@keyframes fill{from{transform:scaleX(0)}}@keyframes sweep{from{transform:translateX(-100%)}to{transform:translateX(100%)}}
@keyframes bob{to{transform:translateY(6px)}}@keyframes turn{to{transform:translateY(-20px)}}
@keyframes rise{to{top:-8px}}
@keyframes spark{from{transform:none;opacity:1}to{transform:translate(var(--x),-52px);opacity:0}}
</style></head><body>
<header><div class="in"><div><h1>Strata: ${finished} of ${current.steps.length} steps done</h1><p>Phase one. Updated ${when}.</p></div><div class="ring" style="--whole:${whole}"><div><b>${whole}%</b><span>phase one</span></div></div></div></header>
${waiting.length ? `<div class="you"><p class="in">Needs you: ${waiting.map(safe).join('; ')}</p></div>` : ''}
<section class="layer dug"><div class="in"><div class="shaft">${many(6, (at) => `<i class="up" style="--s:${at}"></i>`)}</div><ol>${layers('done')}</ol></div></section>
<section class="layer now"><div class="in"><div class="shaft">${drill}<div class="bit">${many(9, (at) => `<i style="--s:${at}"></i>`)}</div></div><div class="text"><h2>${safe(doing.text)}</h2>${bar(percent(doing), `${percent(doing)} percent`)}<p>${counted(doing)}${process.argv[3] ? `. ${safe(process.argv[3])}` : ''}</p></div></div></section>
<section class="layer next"><div class="in"><div class="shaft"></div><ol>${layers('todo')}</ol></div></section>
<section class="layer deep"><div class="in"><h2>Further down</h2><ol>${later.map(stageRow).join('')}</ol></div></section>
</body></html>
`
const file = process.argv[2]
if (!file) {
  console.log('usage: node tools/board.mjs <file.html> [words] | --check')
  process.exit(1)
}
writeFileSync(file, page)
console.log(`${basename(file)}: now "${doing.text}", ${whole}% of "${current.name}"`)
