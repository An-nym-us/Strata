// Walks every screen of the web client in a real browser, as each kind of user. Run by `check.mjs --all`.
//
//   node tools/screens.mjs <folder with strata and apps/>   [--show <folder>: a picture of every screen]
//
// It starts a server of its own (in memory, the shipped apps, users it makes) and a Chrome or Edge
// without a window, on a profile folder of its own. Where to go comes from the server: every menu
// each user is sent, so a new screen is walked the day its menu exists. On each: every way it can be
// shown is tried (list, board, calendar, Gantt, chart, pivot) with each scale or shape it offers; in the
// list every filter and grouping is tried, the first record and a new one open, every tab is shown. A script
// error, an answer of the server that is a refusal, or a screen that says something went wrong, fails it.
// Besides that, what a person does most is done once by hand, as it were: log in, choose a password,
// make a contact, save it, change it, find it again after a reload.
import { spawn } from 'node:child_process'
import { randomBytes } from 'node:crypto'
import { existsSync, mkdirSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs'
import { createServer } from 'node:net'
import { tmpdir } from 'node:os'
import { join } from 'node:path'
import { fileURLToPath } from 'node:url'

const root = join(fileURLToPath(import.meta.url), '..', '..')
const built = process.argv[2]
const pictures = process.argv.includes('--show') ? process.argv[process.argv.indexOf('--show') + 1] : ''
const browsers = [
  process.env.STRATA_BROWSER,
  ...['ProgramFiles', 'ProgramFiles(x86)', 'LOCALAPPDATA'].flatMap((folder) => (process.env[folder] ? [join(process.env[folder], 'Google/Chrome/Application/chrome.exe'), join(process.env[folder], 'Microsoft/Edge/Application/msedge.exe')] : [])),
  '/usr/bin/google-chrome',
  '/usr/bin/chromium',
]
const browser = browsers.find((path) => path && existsSync(path))
if (!browser) {
  console.log('skipped: no Chrome or Edge was found (set STRATA_BROWSER)')
  process.exit(0)
}

const problems = []
let visited = 0
const running = []
const wait = (ms) => new Promise((done) => setTimeout(done, ms))
async function until(what, ask, most = 15000) {
  const began = Date.now()
  for (;;) {
    const got = await ask()
    if (got) {
      return got
    }
    if (Date.now() - began > most) {
      throw new Error(`waited ${most / 1000} s for ${what}`)
    }
    await wait(25)
  }
}
const freePort = () =>
  new Promise((done) => {
    const server = createServer().listen(0, '127.0.0.1', () => {
      const { port } = server.address()
      server.close(() => done(port))
    })
  })

// ---- the server, and the users who walk ----
const port = await freePort()
const site = `http://127.0.0.1:${port}`
const secret = () => randomBytes(12).toString('hex') // made for this run, kept nowhere
const server = spawn(join(built, process.platform === 'win32' ? 'strata.exe' : 'strata'), ['serve', join(built, 'apps'), '--install', 'contacts,sale,loyalty,project_demo', '--client', join(root, 'client', 'dist'), '--port', String(port)], { cwd: built, stdio: 'ignore' })
running.push(server)

// A request as a program makes it, with the session cookie in `who`.
async function ask(who, path, body) {
  const answer = await fetch(`${site}/api${path}`, { method: body ? 'POST' : 'GET', headers: { 'Content-Type': 'application/json', Cookie: who.cookie || '' }, body: body && JSON.stringify(body) })
  const cookies = answer.headers.getSetCookie().map((one) => one.split(';')[0]).filter((one) => one.startsWith('session_id='))
  if (cookies.length) {
    who.cookie = cookies[0]
  }
  const data = await answer.json()
  if (!answer.ok) {
    throw new Error(`${path}: ${answer.status} ${JSON.stringify(data)}`)
  }
  return data
}

// ---- the browser, over its debugging protocol ----
const profile = mkdtempSync(join(tmpdir(), 'strata-screens-'))
async function openBrowser() {
  running.push(spawn(browser, ['--headless=new', '--remote-debugging-port=0', `--user-data-dir=${profile}`, '--no-first-run', '--no-default-browser-check', '--disable-extensions', '--disable-background-networking', '--disable-sync', '--disable-component-update', '--window-size=1400,900', 'about:blank'], { stdio: 'ignore' }))
  const told = await until('the browser', () => {
    const file = join(profile, 'DevToolsActivePort')
    const lines = existsSync(file) ? readFileSync(file, 'utf8').split('\n') : []
    return lines.length > 1 && lines
  })
  const socket = new WebSocket(`ws://127.0.0.1:${told[0]}${told[1].trim()}`)
  await new Promise((done, fail) => {
    socket.onopen = done
    socket.onerror = () => fail(new Error('the browser does not answer'))
  })
  const open = new Map()
  const listeners = []
  let next = 1
  socket.onmessage = ({ data }) => {
    const said = JSON.parse(data)
    if (said.id) {
      const { done, fail } = open.get(said.id)
      open.delete(said.id)
      said.error ? fail(new Error(said.error.message)) : done(said.result)
    } else {
      listeners.forEach((listen) => listen(said))
    }
  }
  const send = (method, params = {}, sessionId) =>
    new Promise((done, fail) => {
      open.set(next, { done, fail })
      socket.send(JSON.stringify({ id: next, method, params, sessionId }))
      next += 1
    })
  return { send, listen: (listener) => listeners.push(listener) }
}

// A page with cookies of its own, for one user. What goes wrong on it lands in `problems`.
async function newPage(chrome, name) {
  const { browserContextId } = await chrome.send('Target.createBrowserContext')
  const { targetId } = await chrome.send('Target.createTarget', { url: 'about:blank', browserContextId })
  const { sessionId } = await chrome.send('Target.attachToTarget', { targetId, flatten: true })
  const send = (method, params) => chrome.send(method, params, sessionId)
  const page = { name, where: 'the first screen', expected: () => false }
  const wrong = (text) => problems.push(`${name}, ${page.where}: ${text}`.slice(0, 400))
  chrome.listen(({ method, params, sessionId: from }) => {
    if (from !== sessionId) {
      return
    }
    if (method === 'Runtime.exceptionThrown') {
      wrong(`a script stopped: ${params.exceptionDetails.exception?.description || params.exceptionDetails.text}`)
    } else if (method === 'Runtime.consoleAPICalled' && /^(error|warning|assert)$/.test(params.type)) {
      wrong(`the console says: ${params.args.map((one) => one.value ?? one.description).join(' ')}`)
    } else if (method === 'Network.responseReceived' && params.response.status >= 400 && !page.expected(params.response)) {
      wrong(`${params.response.url.replace(site, '')} answered ${params.response.status}`)
    }
  })
  await send('Runtime.enable')
  await send('Network.enable')
  await send('Page.enable')
  const run = async (expression) => {
    const { result, exceptionDetails } = await send('Runtime.evaluate', { expression, awaitPromise: true, returnByValue: true })
    if (exceptionDetails) {
      throw new Error(`${exceptionDetails.exception?.description || exceptionDetails.text} in ${expression.slice(0, 120)}`)
    }
    return result.value
  }
  // Until the screen is drawn and no answer is awaited, twice in a row: one answer can ask for the next.
  const settle = async () => {
    const still = () => run(`!!document.querySelector('#app')?.children.length && !document.querySelector('.bar-progress') && ![...document.querySelectorAll('.empty')].some((one) => /^Loading/.test(one.textContent.trim()))`)
    await until(`${page.where} to be drawn`, async () => (await still()) && (await wait(40), await still()))
  }
  const count = (selector) => run(`document.querySelectorAll(${JSON.stringify(selector)}).length`)
  const click = async (selector, at = 0) => {
    await run(`document.querySelectorAll(${JSON.stringify(selector)})[${at}].click()`)
    await settle()
  }
  const type = (selector, text) =>
    run(`(() => { const field = document.querySelector(${JSON.stringify(selector)}); field.focus(); field.value = ${JSON.stringify(text)}; field.dispatchEvent(new Event('input', { bubbles: true })); field.dispatchEvent(new Event('change', { bubbles: true })) })()`)
  // What a screen says when something went wrong.
  const look = async (needs) => {
    visited += 1
    const said = await run(`[...document.querySelectorAll('.message.error, .page > .empty .empty-title, .form-page .empty-title, .entry-problem')].map((one) => one.textContent.trim()).join(' | ')`)
    if (said) {
      wrong(`the screen says "${said}"`)
    }
    if (needs && !(await count(needs))) {
      wrong(`there is no ${needs} on it`)
    }
    if (pictures) {
      const { data } = await send('Page.captureScreenshot', { format: 'png' })
      writeFileSync(join(pictures, `${String(visited).padStart(3, '0')} ${`${name} ${page.where}`.replace(/[^\w ]+/g, '-')}.png`), Buffer.from(data, 'base64'))
    }
  }
  const go = async (hash) => {
    await run(`location.hash = ${JSON.stringify(hash)}`)
    await wait(30)
    await settle()
  }
  const reload = async () => {
    await send('Page.reload')
    await wait(200)
    await settle()
  }
  return Object.assign(page, { send, run, settle, count, click, type, look, go, reload, wrong })
}

// Logs in on the screen itself.
async function logIn(page, login, password) {
  page.expected = (answer) => answer.status === 401 && answer.url.endsWith('/api/session') // nobody is logged in yet
  await page.send('Page.navigate', { url: `${site}/` })
  await until('the login screen', () => page.count('input[name=login]'))
  page.expected = () => false
  await page.type('input[name=login]', login)
  await page.type('input[name=password]', password)
  await page.click('.entry-go')
}

// Every action the user's menus open, with the names on the way there.
const actionsOf = (menus, way = []) =>
  menus.flatMap((menu) => [...(menu.action ? [{ id: menu.action.id ?? menu.action, way: [...way, menu.name].join(' / ') }] : []), ...actionsOf(menu.children, [...way, menu.name])])

// A settings screen: each app's page of it.
async function settingsPage(page) {
  const { where } = page
  await page.look('.setting')
  for (let at = 0; at < (await page.count('.settings-app')); at += 1) {
    page.where = `${where}, page ${at + 1}`
    await page.click('.settings-app', at)
    await page.look('.setting')
  }
}

// Every way an action can be shown, and in each the buttons that change how: a calendar's scales, a chart's shapes.
const SHEET = '.sheet-table, .board, .chart-sheet, .time-sheet'
async function eachView(page) {
  const { where } = page
  const views = '.cp-right .kinds .kind'
  for (let at = 0; at < (await page.count(views)); at += 1) {
    const named = await page.run(`document.querySelectorAll('${views}')[${at}].title`)
    page.where = `${where}, as ${named}`
    await page.click(views, at)
    await page.look(SHEET)
    const inside = '.time-bar .kind.word, .chart-bar .kind'
    for (let one = 0; one < (await page.count(inside)); one += 1) {
      page.where = `${where}, as ${named}, button ${one + 1}`
      await page.click(inside, one)
      await page.look(SHEET)
    }
  }
}

async function walk(page, menus) {
  page.where = 'home'
  await page.go('/')
  await page.look(menus.length ? '.home-app' : '.empty')
  page.where = 'my account'
  await page.go('/account')
  await page.look()
  page.where = 'preferences'
  await page.go('/preferences')
  await settingsPage(page)
  for (const action of new Map(actionsOf(menus).map((one) => [one.id, one])).values()) {
    page.where = action.way
    await page.go(`/a/${action.id}`)
    if (await page.count('.settings-page')) {
      await settingsPage(page)
      continue
    }
    await page.look(SHEET)
    await eachView(page)
    page.where = action.way
    await page.go(`/a/${action.id}?v=list`)
    await page.look('.sheet-table')
    // Each filter and grouping on, looked at, and off again.
    if (await page.count('.search-toggle')) {
      await page.click('.search-toggle')
      for (let at = 0; at < (await page.count('.sp-item')); at += 1) {
        page.where = `${action.way}, choice ${at + 1} of its search`
        await page.click('.sp-item', at)
        await page.look('.sheet-table')
        if (await page.count('.group-row')) {
          await page.click('.group-row')
          await page.look()
        }
        if (!(await page.count('.search-panel'))) {
          await page.click('.search-toggle')
        }
        await page.click('.sp-item', at)
      }
      await page.click('.search-backdrop')
    }
    for (const [what, button] of [
      ['a record', '.record-row'],
      ['a new record', '.list-page .cp-left .btn.primary'],
    ]) {
      page.where = action.way
      await page.go(`/a/${action.id}?v=list`)
      if (!(await page.count(button))) {
        continue
      }
      page.where = `${action.way}, ${what}`
      await page.click(button)
      await page.look('.form-body')
      for (let at = 0; at < (await page.count('.tabs .tab')); at += 1) {
        page.where = `${action.way}, ${what}, tab ${at + 1}`
        await page.click('.tabs .tab', at)
        await page.look('.tab-page')
      }
    }
  }
}

// What a person does most, and what must not be lost: a contact is made, changed and found again.
async function makeContact(page, menus) {
  const action = actionsOf(menus).find((one) => /contacts/i.test(one.way))
  page.where = 'making a contact'
  const named = `Screen walk ${page.name}`
  const name = '.form-body input[type=text].f-input'
  await page.go(`/a/${action.id}`)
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
  await page.go(`/a/${action.id}`)
  if (!(await page.run(`document.querySelector('.sheet-table').textContent.includes(${JSON.stringify(`${named}, changed`)})`))) {
    page.wrong('the contact is not in the list')
  }
}

// Several companies and branches are switched on by hand, on the Settings screen; a company with a
// branch is made, and the picker in the bar is used. Whoever walks after this sees what that shows.
async function turnOnCompanies(page, menus, boss) {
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

let failure = ''
try {
  if (pictures) {
    mkdirSync(pictures, { recursive: true })
  }
  await until('the server', () => fetch(`${site}/api/session`).then(() => true, () => false), 30000)
  const chrome = await openBrowser()

  // The administrator's first login, on the screens made for it.
  const admin = await newPage(chrome, 'admin')
  const own = secret()
  await logIn(admin, 'admin', 'admin')
  admin.where = 'choosing the first password'
  await until('the password screen', () => admin.count('input[name=new]'))
  await admin.look('input[name=again]')
  if (await admin.count('input[name=old]')) {
    problems.push('the first login asks for the password that was typed a moment ago')
  }
  if (!(await admin.count('input[name=new]:focus'))) {
    problems.push('the new password cannot be typed at once: the cursor is not in its field')
  }
  await admin.type('input[name=new]', own)
  await admin.type('input[name=again]', own)
  await admin.click('.entry-go')
  await until('home', () => admin.count('.home'))

  // One user per kind: each role that is shipped alone, and one with none beyond being an employee.
  const boss = {}
  await ask(boss, '/session/login', { login: 'admin', password: own })
  const roles = (await ask(boss, '/models/res.groups/search', { fields: ['full_name'] })).records
  const employee = roles.find((role) => role.full_name === 'Internal User').id // a role such as Export only adds to this one
  const people = [{ name: 'admin', page: admin, who: boss }]
  for (const role of roles) {
    const login = role.full_name.toLowerCase().replace(/[^a-z]+/g, '.')
    const first = secret()
    const chosen = secret()
    const { id } = await ask(boss, '/models/res.users/create', { values: { name: role.full_name, login, group_ids: [...new Set([employee, role.id])] } })
    await ask(boss, '/session/password/give', { id, new: first, password: own })
    const who = {}
    await ask(who, '/session/login', { login, password: first })
    await ask(who, '/session/password', { new: chosen })
    const page = await newPage(chrome, role.full_name)
    await logIn(page, login, chosen)
    people.push({ name: role.full_name, page, who })
  }
  for (const { page, who } of people) {
    const { menus } = { menus: await ask(who, '/menus') }
    if (page === admin) {
      await makeContact(page, menus)
    } else {
      await page.reload() // what was switched on since they logged in
    }
    await walk(page, menus)
    if (page === admin) {
      await turnOnCompanies(page, menus, boss)
      await walk(page, menus) // again, with all that the switches show
    }
  }
  if (visited < 40) {
    problems.push(`only ${visited} screens were seen: the walk does not get around`)
  }
  console.log(`${people.length} users, ${visited} screens, ${problems.length} failed`)
} catch (stopped) {
  failure = stopped.stack || String(stopped)
} finally {
  running.reverse().forEach((child) => child.kill())
  await wait(500)
  try {
    rmSync(profile, { recursive: true, force: true, maxRetries: 10, retryDelay: 200 })
  } catch {
    // the browser still holds a file: the system's temporary folder is cleared by the system
  }
}
new Set(problems).forEach((one) => console.log(`  FAIL ${one}`))
if (failure) {
  console.log(`  FAIL the walk stopped: ${failure}`)
}
process.exit(problems.length || failure ? 1 : 0)
