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
const row = (step, at) => `<li class="${step.state}" style="--at:${at};--part:${Math.round(100 * part(step))}%"><span class="hole"><i></i></span><div class="rock"><p><b>${safe(step.text)}</b><span>${step.state === 'done' ? 'Done' : step.of > 1 ? `${step.done} of ${step.of}` : step.state === 'now' ? 'Working' : ''}</span></p><div class="bar" role="img" aria-label="${Math.round(100 * part(step))} percent"><i></i></div></div></li>`
const now = new Date()
const when = `${now.toLocaleDateString('en-US', { weekday: 'long' })} ${now.toLocaleTimeString('en-US', { hour: 'numeric', minute: '2-digit' })}`
const sparks = Array.from({ length: 9 }, (_, at) => `<i style="--s:${at}"></i>`).join('')
const page = `<!DOCTYPE html>
<html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width, initial-scale=1">
<title>Strata project board</title>
<meta name="claude:search" content="A live progress board for a software project, drawn as a drill digging down through layers of rock. Each layer is one step with its own progress bar; the drill turns at the step under way, and what comes later lies below. Also a roadmap, status page, tracker or to-do overview.">
<link rel="stylesheet" href="https://fonts.googleapis.com/css2?family=Outfit:wght@500;600&family=Inter:wght@400;500;600&display=swap">
<style>
:root{color-scheme:dark;--bg:#0b1116;--ink:#eaf3f1;--soft:#9cb3af;--teal:#2dd4bf;--sun:#ffb547;--line:#22303a}
*{box-sizing:border-box;min-width:0}
body{margin:0;background:var(--bg);color:var(--ink);font:16px/1.45 Inter,system-ui,sans-serif;overflow-x:clip}
h1,h2,.big{font-family:Outfit,Inter,sans-serif;margin:0;font-weight:600}
.in{max-width:860px;margin:auto;padding-inline:max(4vw,16px)}
.sky{background:linear-gradient(#123a3d,#0f2228);padding-block:26px 34px;position:relative;overflow:hidden}
.sky .in{display:grid;grid-template-columns:minmax(0,1fr) auto;gap:8px 26px;align-items:center}
.sky p{margin:0;color:#b6cfcb}h1{font-size:19px}
.big{font-size:clamp(28px,5.6vw,42px);line-height:1.1;margin:14px 0 8px}
.ring{--deg:calc(var(--whole)*3.6deg);width:138px;height:138px;border-radius:50%;background:conic-gradient(var(--teal) var(--deg),#ffffff1c 0);display:grid;place-items:center}
.ring div{width:108px;height:108px;border-radius:50%;background:#10282d;display:grid;place-content:center;text-align:center}
.ring b{font:600 34px/1 Outfit,sans-serif}.ring span{font-size:13px;color:#b6cfcb}
ol{list-style:none;margin:0;padding:0}
li{--rock:color-mix(in oklab,#1f3a3c,#0a0f14 calc(var(--at)*7%));display:grid;grid-template-columns:64px minmax(0,1fr);background:var(--rock);border-top:1px solid #00000059}
.hole{position:relative;background:#05080b}
li.done .hole{background:linear-gradient(90deg,#0c5c54,#1aa392 45%,#0c5c54)}
li.now .hole{background:linear-gradient(#1aa392,#05080b 46%)}
li.todo .hole{background:repeating-linear-gradient(90deg,transparent 0 30px,#ffffff14 30px 32px,transparent 32px)}
.rock{padding:13px 16px 15px 18px}
.rock p{margin:0 0 8px;display:flex;justify-content:space-between;gap:14px;align-items:baseline}
.rock b{font-weight:500}.rock span{color:var(--soft);font-size:14px;white-space:nowrap}
li.done b{color:#b9d3ce}li.now{background:#14393a}li.now b{font:600 20px/1.2 Outfit,sans-serif}li.now span{color:var(--sun);font-weight:600}
.bar{height:8px;border-radius:4px;background:#ffffff17;overflow:hidden}
.bar i{display:block;height:100%;width:var(--part);border-radius:4px;background:var(--teal);transform-origin:left;position:relative;overflow:hidden}
li.now .bar{height:14px;border-radius:7px}li.now .bar i{background:var(--sun);border-radius:7px;min-width:10px}
li.now .rock{padding-block:20px 24px}
.drill{position:absolute;left:50%;top:0;width:34px;margin-left:-17px;height:calc(100% - 6px)}
.drill svg{display:block;width:34px;height:78px;position:absolute;bottom:0}
.sparks{position:absolute;left:50%;bottom:4px}
.sparks i{position:absolute;width:4px;height:4px;border-radius:50%;background:var(--sun);opacity:0}
.later{padding-block:30px 60px}.later h2{font-size:22px;margin-bottom:14px}
.later section{display:grid;grid-template-columns:minmax(0,230px) minmax(0,1fr);gap:4px 22px;padding:12px 0;border-top:1px solid var(--line)}
.later b{font-weight:600}.later p{margin:0;color:var(--soft)}
.you{background:var(--sun);color:#221400;padding-block:13px}.you p{margin:0;font-weight:500}
@media(max-width:560px){.later section{grid-template-columns:minmax(0,1fr)}.ring{width:104px;height:104px}.ring div{width:82px;height:82px}.ring b{font-size:26px}li{grid-template-columns:46px minmax(0,1fr)}}
@media(prefers-reduced-motion:no-preference){
.bar i{animation:fill 1.1s cubic-bezier(.2,.7,.2,1) both;animation-delay:calc(var(--at)*60ms)}
li.now .bar i::after{content:"";position:absolute;inset:0;background:linear-gradient(90deg,transparent,#fff8,transparent);animation:sweep 2.2s linear infinite}
.drill svg{animation:bob .9s ease-in-out infinite alternate}.drill .turn{animation:turn .5s linear infinite}
li.done .hole i{position:absolute;left:50%;width:5px;height:5px;margin-left:-2px;border-radius:50%;background:#d9fff8;animation:rise 3.2s linear infinite;animation-delay:calc(var(--at)*-.45s)}
.sparks i{animation:spark 1.1s ease-out infinite;animation-delay:calc(var(--s)*-.13s);--x:calc((var(--s) - 4)*7px)}
.ring{animation:glow 3s ease-in-out infinite alternate}}
@keyframes fill{from{transform:scaleX(0)}}@keyframes sweep{from{transform:translateX(-100%)}to{transform:translateX(100%)}}
@keyframes bob{to{transform:translateY(5px)}}@keyframes turn{to{transform:translateY(-12px)}}
@keyframes rise{from{top:100%;opacity:0}20%,80%{opacity:.8}to{top:0;opacity:0}}
@keyframes spark{from{transform:none;opacity:1}to{transform:translate(var(--x),-34px);opacity:0}}
@keyframes glow{to{box-shadow:0 0 34px #2dd4bf55}}
</style></head><body>
<div class="sky"><div class="in"><div><h1>Strata, phase one</h1><p class="big">${safe(doing.text)}</p><p>${finished} of ${current.steps.length} steps finished. Updated ${when}.</p></div>
<div class="ring" style="--whole:${whole}"><div><b>${whole}%</b><span>phase one</span></div></div></div></div>
${waiting.length ? `<div class="you"><div class="in"><p>Needs you: ${waiting.map(safe).join('; ')}</p></div></div>` : ''}
<ol class="in">${current.steps.map(row).join('')}</ol>
<div class="in later"><h2>Further down</h2>${later.map((one) => `<section><b>${safe(one.name)}</b><p>${one.steps.map((step) => safe(step.text)).join(', ')}</p></section>`).join('')}</div>
<template id="rig"><div class="drill"><svg viewBox="0 0 34 78" aria-hidden="true"><defs><clipPath id="cone"><path d="M4 22h26L17 76z"/></clipPath></defs><rect x="12" width="10" height="16" fill="#7c93a0"/><rect x="2" y="13" width="30" height="10" rx="3" fill="#ffb547"/><g clip-path="url(#cone)"><rect y="20" width="34" height="60" fill="#c9d6dc"/><g class="turn" stroke="#5f7683" stroke-width="5">${[0, 12, 24, 36, 48, 60, 72].map((y) => `<path d="M-2 ${y + 26}l38-10"/>`).join('')}</g></g></svg><span class="sparks">${sparks}</span></div></template>
<script>{const at=document.querySelector('li.now .hole');at.replaceChildren(document.getElementById('rig').content.cloneNode(true))}</script>
</body></html>
`
const file = process.argv[2]
if (!file) {
  console.log('usage: node tools/board.mjs <file.html> | --check')
  process.exit(1)
}
writeFileSync(file, page)
console.log(`${basename(file)}: now "${doing.text}", ${whole}% of "${current.name}"`)
