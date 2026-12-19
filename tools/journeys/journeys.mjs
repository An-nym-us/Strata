// What a person does most, done once in a real browser the way a person does it, and what must not be lost
// on the way. Called by tools/journeys/screens.mjs, which starts the server and the browser and gives each journey:
// page (go, click, type, press, look, ...), menus, boss (whom to ask the server as), ask, until and wait.

import { addFiles, addPicture, choose, importInBackground, ownPicture } from './file-journeys.mjs'
import { answerTicket } from './helpdesk-journeys.mjs'
import { followOthers } from './live-journeys.mjs'
import { emailWithCustomer } from './mail-journeys.mjs'
import { pickListRows } from './picking-journeys.mjs'
import { printDocuments } from './print-journeys.mjs'
import { seeUnits } from './stock-journeys.mjs'
import { makeWebsitePage } from './website-journeys.mjs'

// Every action the user's menus open, with the names on the way there.
export const actionsOf = (menus, way = []) =>
  menus.flatMap((menu) => [...(menu.action ? [{ id: menu.action.id ?? menu.action, way: [...way, menu.name].join(' / ') }] : []), ...actionsOf(menu.children, [...way, menu.name])])

// What a person does most, and what must not be lost: a contact is made, changed and found again.
async function makeContact({ page, menus, until }) {
  const action = actionsOf(menus).find((one) => /contacts/i.test(one.way))
  page.where = 'making a contact'
  const named = `Screen walk ${page.name}`
  const name = '.form-body input[type=text].f-input'
  await page.go(`/a/${action.id}?v=list`)
  await page.click('.list-page .cp-left .btn.primary')
  await page.type(name, named)
  await until('Save', () => page.count('.form-page .cp-left .btn.primary'))
  await page.click('.form-page .cp-left .btn.primary')
  await page.look('.saved-tick')
  await page.type(name, `${named}, changed`)
  await until('Save', () => page.run(`[...document.querySelectorAll('.unsaved')].length`))
  await page.click('.form-page .cp-left .btn.primary')
  await page.reload()
  const kept = await page.run(`document.querySelector(${JSON.stringify(name)}).value`)
  if (kept !== `${named}, changed`) {
    page.wrong(`"${named}, changed" was saved, and after a reload the form says "${kept}"`)
  }
  await page.go(`/a/${action.id}?v=list`)
  if (!(await page.run(`document.querySelector('.sheet-table').textContent.includes(${JSON.stringify(`${named}, changed`)})`))) {
    page.wrong('the contact is not in the list')
  }
}

// A list typed in where it stands: two new rows one after the other, one of them changed, one change dropped.
async function typeInList({ page, menus, until }) {
  const action = actionsOf(menus).find((one) => /contact tags/i.test(one.way))
  const box = '.row-editing input[type=text]'
  const names = async () => (await page.run(`[...document.querySelectorAll('.record-row td:nth-child(2)')].map((one) => one.textContent.trim())`)).filter((one) => one.startsWith('Walk'))
  const expect = async (what, wanted) => {
    page.where = `typing in a list: ${what}`
    await page.look()
    const got = await names()
    if (got.join() !== wanted.join()) {
      page.wrong(`the list shows ${got.join(', ') || 'none'} and not ${wanted.join(', ')}`)
    }
  }
  page.where = 'typing in a list'
  await page.go(`/a/${action.id}`)
  await page.click('.list-page .cp-left .btn.primary')
  for (const one of ['Walk one', 'Walk two']) {
    await until('a new row', () => page.run(`document.querySelector('${box}')?.value === ''`))
    await page.type(box, one)
    await page.press('Enter')
  }
  await page.press('Escape')
  await expect('new rows', ['Walk one', 'Walk two'])
  const row = (named) => page.run(`[...document.querySelectorAll('.record-row')].find((one) => one.textContent.includes('${named}')).querySelector('td:nth-child(2)').click()`)
  await row('Walk one')
  await until('the row', () => page.count(`${box}:focus`))
  await page.type(box, 'Walk 1')
  await row('Walk two') // pressing another row saves this one
  await until('the other row', () => page.run(`document.querySelector('${box}')?.value === 'Walk two'`))
  await page.type(box, 'Walk dropped')
  await page.press('Escape')
  await expect('a change, and one dropped', ['Walk 1', 'Walk two'])
  await page.reload()
  await expect('after a reload', ['Walk 1', 'Walk two'])
}

// From a list into a record, on to the next one and back; and from a line of a record into that record.
async function goAround({ page, menus, until }) {
  const action = actionsOf(menus).find((one) => /all tasks/i.test(one.way))
  page.where = 'going from one task to the next'
  await page.go(`/a/${action.id}?v=list`)
  await page.click('.record-row')
  const title = () => page.run(`document.querySelector('.crumb-here').textContent`)
  const place = () => page.run(`document.querySelector('.form-page .pager-text')?.textContent.replace(/\\D+/g, '/') || ''`)
  const [first, all] = [await title(), (await place()).split('/')[1]]
  await page.click('.form-page .pager .btn', 1)
  await until('the next task', async () => (await place()) === `2/${all}`)
  await page.look('.form-body')
  await page.click('.form-page .pager .btn', 0)
  await until('the first task again', async () => (await place()) === `1/${all}` && (await title()) === first)
  await page.click('.form-page .pager .btn', 0)
  await until('the last task', async () => (await place()) === `${all}/${all}`)

  page.where = 'opening a sub-task from its line'
  const tab = await page.run(`[...document.querySelectorAll('.tabs .tab')].findIndex((one) => /sub-tasks/i.test(one.textContent))`)
  await page.click('.tabs .tab', tab)
  await page.click('.lines .btn.link')
  await page.type('.lines input[type=text]', 'Walked into')
  await page.click('.form-page .cp-left .btn.primary')
  await page.look('.saved-tick')
  await until('the line', () => page.count('.lines .rel-open'))
  await page.click('.lines .rel-open')
  await until('the sub-task', async () => (await title()) === 'Walked into')
  await page.look('.form-body')
}

// A certificate given on the Settings screen that is none: the server says why, a line each, and keeps nothing.
export async function wrongCertificate({ page, menus, until }) {
  page.where = 'a certificate on the Settings screen'
  await page.go(`/a/${actionsOf(menus).find((one) => /General Settings/.test(one.way)).id}`)
  await until('the place for it', () => page.count('.certificate-setting .btn'))
  await page.run(`document.querySelector('.certificate-setting').scrollIntoView()`)
  await page.click('.certificate-setting .btn')
  await until('the form', () => page.count('.certificate-setting input[type=file]'))
  await choose(page, '.certificate-setting input[type=file]', 'erp.crt', `new Blob(['not a certificate'])`)
  page.expected = ({ status, url }) => status === 422 && url.endsWith('/api/certificate') // the refusal this walk is about
  await page.click('.certificate-setting .btn.primary')
  await until('what is wrong with it', async () => /neither a certificate/.test(await page.run(`document.querySelector('.setting-problems')?.textContent || ''`)))
  page.expected = () => false
  await page.look('.certificate-setting')
}

// Several companies and branches are switched on by hand, on the Settings screen; a company with a
// branch is made, and the picker in the bar is used. Whoever walks after this sees what that shows.
export async function turnOnCompanies({ page, menus, boss, ask, until }) {
  page.where = 'the switches for companies'
  await page.go(`/a/${actionsOf(menus).find((one) => /General Settings/.test(one.way)).id}`)
  for (const named of ['Multi-company', 'Branches']) {
    const at = await page.run(`[...document.querySelectorAll('.setting')].filter((one) => one.offsetParent).findIndex((one) => one.querySelector('.setting-label')?.textContent.trim().startsWith('${named}'))`)
    if (at < 0) {
      page.wrong(`there is no switch "${named}"`)
      return
    }
    await page.run(`[...document.querySelectorAll('.setting')].filter((one) => one.offsetParent)[${at}].querySelector('input[type=checkbox]').click()`)
    await page.settle()
  }
  await page.click('.settings-page .cp-left .btn.primary')
  await page.look('.saved-tick')
  const own = (await ask(boss, '/session')).company_id
  const { records } = await ask(boss, '/models/res.company/search', { fields: ['currency_id'] })
  const parent = (await ask(boss, '/models/res.company/create', { values: { name: 'Walked', currency_id: records[0].currency_id[0] ?? records[0].currency_id } })).id
  const branch = (await ask(boss, '/models/res.company/create', { values: { name: 'Walked North', parent_id: parent } })).id
  await page.reload()
  page.where = 'the company picker'
  await page.look('.company-row')
  const ticks = `[...document.querySelectorAll('.company-row input')].filter((one) => one.checked).length`
  const before = await page.run(ticks)
  const row = await page.run(`[...document.querySelectorAll('.company-row')].findIndex((one) => one.textContent.includes('Walked'))`)
  await page.run(`document.querySelectorAll('.company-row')[${row}].querySelector('input').click()`)
  await until('the picker', async () => (await page.run(ticks)) !== before)
  await page.settle()
  const working = (await page.run(`fetch('/api/session').then((answer) => answer.json())`)).allowed_company_ids
  if (![own, parent, branch].every((id) => working.includes(id))) {
    page.wrong(`ticking a company did not take its branch along: ${working}`)
  }
}


// The text of the box under this label on the form.
const boxOf = (label) => `[...document.querySelectorAll('.f-label')].find((one) => one.textContent.trim() === '${label}').nextElementSibling`

// A field that links to any of several kinds of record: the kind is picked, then the record; saved, read again,
// told in the chatter by its name, and the arrow opens it.
async function linkAnyRecord({ page, menus, until }) {
  page.where = 'linking a task to a contact'
  await page.go(`/a/${actionsOf(menus).find((one) => /all tasks/i.test(one.way)).id}?v=list`)
  await page.click('.record-row')
  await page.run(`(() => { const kind = ${boxOf('About')}.querySelector('select'); kind.value = 'res.partner'; kind.dispatchEvent(new Event('change', { bubbles: true })) })()`)
  await until('the box for the record', () => page.run(`Boolean(${boxOf('About')}.querySelector('.rel input'))`))
  const before = await page.run(`${boxOf('About')}.querySelector('.rel input').value`)
  await page.run(`${boxOf('About')}.querySelector('.rel input').focus()`)
  await until('contacts to pick from', () => page.run(`${boxOf('About')}.querySelectorAll('.rel-item').length`))
  const other = `[...${boxOf('About')}.querySelectorAll('.rel-item')].find((one) => one.textContent !== ${JSON.stringify(before)})`
  const picked = await page.run(`${other}.textContent`)
  await page.run(`${other}.dispatchEvent(new MouseEvent('mousedown', { bubbles: true, cancelable: true }))`)
  await until('Save', () => page.count('.unsaved'))
  await page.click('.form-page .cp-left .btn.primary')
  await page.look('.saved-tick')
  await page.reload()
  const shown = await page.run(`${boxOf('About')}.querySelector('.rel input').value`)
  if (shown !== picked) {
    page.wrong(`"${picked}" was picked, and after a reload the field says "${shown}"`)
  }
  await until('the change in the chatter', () => page.run(`[...document.querySelectorAll('.msg-change')].some((one) => one.textContent.includes('About') && one.querySelector('.msg-now').textContent === ${JSON.stringify(picked)})`))
  await page.run(`${boxOf('About')}.querySelector('.rel-open').click()`)
  await until('the contact', () => page.run(`document.querySelector('.crumb-here').textContent === ${JSON.stringify(picked)}`))
  await page.look('.form-body')
}

// A comment is written, changed and taken back.
async function writeComment({ page, menus, until }) {
  page.where = 'writing a comment'
  await page.go(`/a/${actionsOf(menus).find((one) => /all tasks/i.test(one.way)).id}?v=list`)
  await page.click('.record-row', 1)
  const said = () => page.run(`[...document.querySelectorAll('.msg-text')].map((one) => one.textContent.trim())`)
  await page.type('.chatter-top textarea', 'Walked <b>past</b>')
  await until('Send', () => page.count('.chatter-top .writer-foot .btn.primary:not([disabled])'))
  await page.click('.chatter-top .writer-foot .btn.primary')
  await until('the comment, as it was typed', async () => (await said()).includes('Walked <b>past</b>'))
  await page.click('.msg .msg-tools button')
  await page.type('.msg textarea', 'Walked on')
  await page.click('.msg .writer-foot .btn.primary')
  await page.reload()
  await until('the changed comment', async () => (await said()).includes('Walked on') && !(await said()).includes('Walked <b>past</b>'))
  await page.look('.msg')
  await page.click('.msg .msg-tools button', 1)
  if (await page.count('.dialog .btn.danger, .dialog .btn.primary')) {
    await page.click('.dialog .btn.danger, .dialog .btn.primary')
  }
  await until('the comment to be gone', async () => !(await said()).includes('Walked on'))
}

// A card of a board is dragged into the next column with the mouse, and stays there.
async function dragCard({ page, menus, until, wait }) {
  page.where = 'dragging a card'
  await page.go(`/a/${actionsOf(menus).find((one) => /all tasks/i.test(one.way)).id}?v=kanban&g=stage_id`)
  await until('a board with columns', () => page.run(`document.querySelectorAll('.column-cards').length > 1 && Boolean(document.querySelector('.column-cards .card'))`))
  const [from, to, name, wanted] = await page.run(`(() => {
    const columns = [...document.querySelectorAll('.column-cards')]
    const full = columns.findIndex((one) => one.querySelector('.card'))
    const middle = (one) => { const box = one.getBoundingClientRect(); return [box.x + box.width / 2, box.y + 12] }
    return [middle(columns[full].querySelector('.card')), middle(columns[full ? full - 1 : 1]), columns[full].querySelector('.card-name').textContent, columns[full ? full - 1 : 1].dataset.key]
  })()`)
  const mouse = (type, [x, y]) => page.send('Input.dispatchMouseEvent', { type, x, y, button: 'left', buttons: type === 'mouseReleased' ? 0 : 1, clickCount: 1 })
  await mouse('mousePressed', from)
  for (let step = 1; step <= 8; step += 1) {
    await mouse('mouseMoved', [from[0] + ((to[0] - from[0]) * step) / 8, from[1] + ((to[1] - from[1]) * step) / 8 + 2])
    await wait(30)
  }
  await mouse('mouseReleased', to)
  await wait(400)
  await page.settle()
  const columnOf = () => page.run(`[...document.querySelectorAll('.column-cards')].find((one) => [...one.querySelectorAll('.card-name')].some((card) => card.textContent === ${JSON.stringify(name)}))?.dataset.key`)
  const there = await columnOf()
  await page.reload()
  await until('the board', () => page.count('.column-cards .card'))
  const after = await columnOf()
  if (there !== wanted || after !== wanted) {
    page.wrong(`"${name}" was dropped in column ${wanted}, stood in ${there} and after a reload in ${after}`)
  }
}

// Words typed in the search box narrow the list, and leave it whole again when they go.
async function searchList({ page, menus, until }) {
  page.where = 'searching a list'
  await page.go(`/a/${actionsOf(menus).find((one) => /all tasks/i.test(one.way)).id}?v=list`)
  const rows = () => page.count('.record-row')
  const all = await rows()
  const word = 'Walked into' // the sub-task made on the way here
  const find = async (text) => {
    await page.type('.searchbox .search', text)
    await page.run(`document.querySelector('.searchbox .search').focus()`)
    await page.press('Enter')
  }
  await find(word)
  await until('fewer records', async () => (await rows()) > 0 && (await rows()) < all)
  if (!(await page.run(`[...document.querySelectorAll('.record-row')].every((one) => one.textContent.includes(${JSON.stringify(word)}))`))) {
    page.wrong(`a search for "${word}" shows records without it`)
  }
  await find('no task is called this')
  await until('nothing found', async () => (await rows()) === 0)
  await page.look()
  await find('')
  await until('all of them again', async () => (await rows()) === all)
}

// A custom filter built from the fields the person may see: a rule, a rule about the records a field leads to, and a
// grouping chosen from the fields; each comes off again.
async function customFilter({ page, menus, until }) {
  page.where = 'a custom filter'
  await page.go(`/a/${actionsOf(menus).find((one) => /all tasks/i.test(one.way)).id}?v=list`)
  const rows = () => page.count('.record-row')
  await until('the tasks', async () => (await rows()) > 0)
  const all = await rows()
  const word = 'Walked into' // the sub-task made on the way here
  const choose = (selector, value) => page.run(`(() => { const one = [...document.querySelectorAll(${JSON.stringify(selector)})].pop(); one.value = ${JSON.stringify(value)}; one.dispatchEvent(new Event('change', { bubbles: true })) })()`)
  const openRules = async () => {
    await page.click('.search-toggle')
    await page.click('.sp-add:not(.sp-save)')
    await until('the rules', async () => (await page.count('.dialog .rule-field')) === 1)
  }
  await openRules()
  await choose('.dialog .rule-field', 'name')
  await page.type('.dialog .rule-value', word)
  await page.look('.dialog')
  await page.click('.dialog-foot .btn.primary')
  await until('the tasks that meet the rule', async () => (await rows()) > 0 && (await rows()) < all && (await page.count('.facet.custom')) === 1)
  if (!(await page.run(`[...document.querySelectorAll('.record-row')].every((one) => one.textContent.includes(${JSON.stringify(word)}))`))) {
    page.wrong(`a custom filter on "${word}" shows tasks without it`)
  }
  // Kept under a name, used again once it is gone from the search, and deleted.
  const name = 'Walked tasks'
  const savedOnes = () => page.run(`[...document.querySelectorAll('.sp-saved .sp-item')].map((one) => one.textContent)`)
  await page.click('.search-toggle')
  await page.click('.sp-save')
  await page.type('.sp-name .f-input', name)
  await page.click('.sp-name .btn.primary')
  await until('the search kept', async () => (await savedOnes()).includes(name))
  await page.look('.search-panel')
  // Whom it is shared with: people and a company to choose from; the server decides who may have it.
  await page.click('.sp-share')
  await until('the sharing of it', async () => (await page.count('.share-search .tags')) === 1 && (await page.count('.share-company option')) > 1)
  await page.look('.dialog')
  await page.click('.dialog-foot .btn.quiet')
  await until('the sharing closed', async () => !(await page.count('.share-search')))
  await page.click('.search-toggle')
  await until('the searches kept again', async () => (await savedOnes()).includes(name))
  await page.click('.search-backdrop')
  await page.click('.facet.custom .tag-x')
  await until('all of them again', async () => (await rows()) === all && (await page.count('.facet.custom')) === 0)
  await page.click('.search-toggle')
  await until('the searches kept', async () => (await savedOnes()).includes(name))
  await page.run(`[...document.querySelectorAll('.sp-saved .sp-item')].find((one) => one.textContent === ${JSON.stringify(name)}).click()`)
  await until('the kept search used', async () => (await page.count('.facet.custom')) === 1 && (await rows()) > 0 && (await rows()) < all)
  await page.click('.search-toggle')
  await until('the searches kept once more', async () => (await savedOnes()).includes(name))
  await page.run(`[...document.querySelectorAll('.sp-saved')].find((one) => one.querySelector('.sp-item').textContent === ${JSON.stringify(name)}).querySelector('.tag-x').click()`)
  await page.click('.dialog-foot .btn.danger')
  await until('the kept search gone', async () => !(await savedOnes()).includes(name))
  await page.click('.search-backdrop')
  await page.click('.facet.custom .tag-x')
  await until('all of them again', async () => (await rows()) === all && (await page.count('.facet.custom')) === 0)
  // The rules of the records a field leads to: tasks whose project has a name, none of them refused for it.
  await openRules()
  await choose('.dialog .rule-field', 'project_id')
  await choose('.dialog .rule-op', String(2)) // matches
  await until('the rules of the project', async () => (await page.count('.dialog .rule-group.inner .rule-field')) === 1)
  await choose('.dialog .rule-group.inner .rule-op', String(4)) // is set
  await page.click('.dialog-foot .btn.primary')
  await until('the tasks with a project', async () => (await page.count('.facet.custom')) === 1 && (await rows()) > 0 && !(await page.count('.dialog')))
  await page.click('.facet.custom .tag-x')
  await until('all of them once more', async () => (await rows()) === all)
  await page.click('.search-toggle')
  await choose('.sp-custom-group', 'field:project_id')
  await until('the tasks by project', async () => (await page.count('.group-row')) > 0 && (await page.count('.facet.group')) === 1)
  await page.look()
  await page.click('.facet.group .tag-x')
  await until('the tasks as a list again', async () => (await page.count('.group-row')) === 0)
}

// A form that was changed is saved when one leaves it.
async function leaveChanged({ page, menus, until }) {
  page.where = 'leaving a changed form'
  const action = actionsOf(menus).find((one) => /contacts/i.test(one.way))
  const name = '.form-body input[type=text].f-input'
  await page.go(`/a/${action.id}?v=list`)
  await page.click('.record-row')
  const was = await page.run(`document.querySelector('${name}').value`)
  await page.type(name, `${was}, left`)
  await until('the change', () => page.count('.unsaved'))
  await page.click('.crumb')
  await until('the list with the change', () => page.run(`document.querySelector('.sheet-table')?.textContent.includes(${JSON.stringify(`${was}, left`)})`))
}

// A list of 12,000: only what is in sight is drawn, the end is reached by scrolling, a record opened from the
// middle leads back there, and all of them are picked and deleted at once.
async function longList({ page, menus, boss, ask, until }) {
  page.where = 'a list of 12,000'
  const all = 12000
  const named = (at) => `Long ${String(at).padStart(5, '0')}`
  for (let from = 0; from < all; from += 4000) {
    await ask(boss, '/models/res.partner/create', { values: Array.from({ length: 4000 }, (_, at) => ({ name: named(from + at) })) })
  }
  await page.go(`/a/${actionsOf(menus).find((one) => /contacts/i.test(one.way)).id}?v=list&q=Long`)
  const seen = () => page.run(`(() => { const frame = document.querySelector('.sheet-table'); const { top, bottom } = frame.getBoundingClientRect(); return [...document.querySelectorAll('.record-row')].filter((one) => one.getBoundingClientRect().top > top && one.getBoundingClientRect().bottom < bottom).map((one) => one.children[2].textContent.trim()) })()`)
  const scroll = (to) => page.run(`document.querySelector('.sheet-table').scrollTop = ${to}`)
  await until('the first of them', async () => (await seen())[1] === named(1))
  await page.look('.sheet-table.long')
  await scroll(5000 * 38)
  await until('the middle', async () => (await seen()).includes(named(5002)))
  // Rows scrolled to are simply there: the list came in once, when it was shown.
  if (await page.run(`[...document.querySelectorAll('.record-row')].some((one) => getComputedStyle(one).animationName !== 'none')`)) {
    page.wrong('rows scrolled to come in again, as if the list were shown anew')
  }
  await scroll(1e9)
  await until('the last of them', async () => (await scroll(1e9), (await seen()).includes(named(all - 1))))
  const drawn = await page.count('.sheet-table tbody tr')
  if (drawn > 120) {
    page.wrong(`${drawn} lines are drawn at once`)
  }
  await scroll(7000 * 38)
  await until('further up', async () => (await seen()).includes(named(7003)))
  await page.run(`[...document.querySelectorAll('.record-row')].find((one) => one.textContent.includes('${named(7003)}')).click()`)
  await until('the record', () => page.run(`document.querySelector('.form-page .pager-text')?.textContent.replace(/[^\\d/]/g, '') === '7004/${all}'`))
  await page.click('.crumb', (await page.count('.crumb')) - 1)
  await until('the place it was opened from', async () => (await seen()).includes(named(7003)))
  // Back at the top the address forgets the place; the list is not drawn anew for it (the rows came in once already).
  await page.run(`(() => { const screen = document.querySelector('.list-page'); window.screenCameIn = 0; screen.addEventListener('animationstart', (event) => { if (event.target === screen) { window.screenCameIn += 1 } }) })()`)
  await scroll(3000 * 38)
  await until('a place in the address', async () => (await seen()).includes(named(3002)) && (await page.run('location.hash')).includes('p=3'))
  await scroll(0)
  await until('the top, in the address too', async () => (await seen())[1] === named(1) && !(await page.run('location.hash')).includes('p='))
  if (!(await page.count('.sheet-table.scrolled'))) {
    page.wrong('the list was drawn anew when scrolled back to the top')
  }
  if (await page.run('window.screenCameIn')) {
    page.wrong('the screen came in again when the place in the address changed')
  }
  await page.click('thead input[type=checkbox]')
  await until('all of them picked', () => page.run(`document.querySelector('.cp .btn.danger')?.textContent.replace(/\\D/g, '') === '${all}'`))
  await page.click('.cp .btn.danger')
  await page.click('.dialog .btn.danger')
  // More than go at once: they are gone from the list there and then, and a window follows the job that removes them.
  await until('the window that follows the job', () => page.count('.dialog .job-mark.large'))
  await until('an empty list', async () => (await page.count('.record-row')) === 0 && (await page.count('.in-table')) === 1)
  await page.look('.dialog')
  await until('its end', () => page.count('.dialog .job-mark.done'))
  await page.click('.dialog-head .tag-x')
  await page.look('.sheet-table')
  const { records } = await ask(boss, '/models/ir.job/search_read', { domain: [['saves_as_it_goes', '=', true]], fields: ['name', 'progress'] })
  if (records.length !== 1 || records[0].progress.state !== 'done' || records[0].progress.done !== all) {
    page.wrong(`the job that removed them says ${JSON.stringify(records)}`)
  }
}

// In this order: each leaves behind what the ones after it may find.
// A server action bound to contacts: offered in the list's gear for the records picked, it changes them as the person.
async function runBoundAction({ page, contacts, boss, ask, until }) {
  page.where = 'a server action from the gear'
  const [model] = (await ask(boss, '/models/ir.model/search', { domain: [['model', '=', 'res.partner']], fields: ['model'] })).records
  await ask(boss, '/models/ir.actions.server/create', { values: { name: 'Move to Harbour City', model_id: model.id, binding_model_id: model.id, update_path: 'city', value: '"Harbour City"' } })
  const { id } = await ask(boss, '/models/res.partner/create', { values: { name: 'Walked to the harbour' } })
  await page.go(`/a/${contacts.id}?v=list&q=Walked%20to%20the%20harbour`)
  await page.reload() // the contacts' screens, and the actions bound to them, were kept from a walk before this one
  await until('the contact', async () => (await page.count('.record-row')) === 1)
  await page.click('.record-row .check input')
  await page.click('.gear .btn')
  const press = `[...document.querySelectorAll('.gear button, .gear .menu-item')].find((one) => one.textContent.trim() === 'Move to Harbour City')`
  await until('the action in the gear', () => page.run(`!!${press}`))
  await page.look()
  await page.run(`${press}.click()`)
  await until('the contact moved', async () => (await ask(boss, '/models/res.partner/read', { ids: [id], fields: ['city'] })).records[0].city === 'Harbour City')
}

// Which app changes what: the Sales card's "What it changes" shows the contact's fields and the screens of the contacts app.
async function seeAppChanges({ page, until }) {
  page.where = 'what an app changes'
  await page.go('/apps')
  const sales = `[...document.querySelectorAll('.app-card')].find((card) => card.querySelector('.app-names .muted')?.textContent.startsWith('sale '))`
  const button = `[...${sales}.querySelectorAll('button')].find((one) => one.textContent.trim() === 'Changes')`
  await until('the button on the Sales card', () => page.run(`!!(${sales}) && !!(${button})`))
  await page.run(`${button}.click()`)
  await until('the screens of the contacts app it changes', () => page.run(`[...document.querySelectorAll('.change-card b')].some((one) => one.textContent === 'contacts.view_partner_form')`))
  await until('the order in which greeting runs', () => page.run(`[...document.querySelectorAll('.change-method')].some((one) => /greeting/.test(one.textContent) && one.querySelectorAll('.change-order li').length >= 2)`))
  await until('the cards to have come in', () => page.run(`document.getAnimations().every((one) => one.playState !== 'running')`))
  await page.look('.dialog-body')
}

const withContacts = (journey) => Object.defineProperty((given) => journey({ ...given, contacts: actionsOf(given.menus).find((one) => /contacts/i.test(one.way)) }), 'name', { value: journey.name })
export const journeys = [makeContact, withContacts(addPicture), withContacts(addFiles), withContacts(importInBackground), withContacts(runBoundAction), ownPicture, wrongCertificate, typeInList, goAround, linkAnyRecord, writeComment, emailWithCustomer, answerTicket, printDocuments, dragCard, searchList, customFilter, leaveChanged, followOthers, longList, seeAppChanges, pickListRows, seeUnits, makeWebsitePage]

// What somebody with no more than the role for tasks does as well.
export const ordinaryJourneys = [ownPicture, goAround, linkAnyRecord, writeComment, dragCard, searchList, customFilter]
