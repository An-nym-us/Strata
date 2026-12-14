// How long the things take that a person does with a list of millions: the requests the screen sends
// (client/src/components/ListView.vue), answered by a server that runs. bench/odoo/bench_lists.py is the same in Odoo.
//
//   node bench/lists/lists.mjs <http://127.0.0.1:port> [rounds]
//
// The server serves the app in this folder (biglist) on PostgreSQL, with big_entry filled. The password of admin comes
// from STRATA_BENCH_PASSWORD; on a new database it is set to that.
const [site, rounds = '5'] = process.argv.slice(2)
const password = process.env.STRATA_BENCH_PASSWORD
if (!site || !password) {
  console.log('node bench/lists/lists.mjs <http://127.0.0.1:port> [rounds], with STRATA_BENCH_PASSWORD set')
  process.exit(1)
}

let cookie = ''
async function ask(path, body) {
  const answer = await fetch(`${site}/api${path}`, { method: 'POST', headers: { 'Content-Type': 'application/json', ...(cookie ? { Cookie: cookie } : {}) }, body: JSON.stringify(body) })
  const got = await answer.json()
  if (!answer.ok) {
    throw new Error(`${path}: ${answer.status} ${JSON.stringify(got)}`)
  }
  cookie = answer.headers.getSetCookie().map((one) => one.split(';')[0]).join('; ') || cookie
  return got
}
try {
  await ask('/session/login', { login: 'admin', password })
} catch {
  await ask('/session/login', { login: 'admin', password: 'admin' })
  await ask('/session/password', { new: password })
}

const fields = ['name', 'journal', 'account', 'day', 'debit', 'credit', 'reconciled']
const model = (action, body) => ask(`/models/big.entry/${action}`, body)
const page = (domain, more = {}) => model('search', { domain, fields, limit: 80, ...more })
const count = (domain) => model('count', { domain, limit: 10001 })
const groups = (by) => model('read_group', { domain: [], groupby: [by], aggregates: ['__count', 'debit:sum', 'credit:sum'] })
const like = (text) => ['|', ['name', 'ilike', text], ['journal', 'ilike', text]]
const { ids } = await model('search', { domain: [], limit: 100000 })
const steps = {
  'open the list: the first 80': () => page([]),
  '... and how many there are, to 10,000': () => count([]),
  '... and the totals of all, under the columns': () => model('read_group', { domain: [], groupby: [], aggregates: ['debit:sum', 'credit:sum'] }),
  'scroll: the ids of the first 100,000, once': () => model('search', { domain: [], limit: 100000 }),
  'scroll: 80 more where one looks': () => page([['id', 'in', ids.slice(50000, 50080)]], { active_test: false }),
  'the page at 5,000,000': () => page([], { offset: 5000000 }),
  'sort by a column with an index (day)': () => page([], { order: 'day desc' }),
  'sort by a column without one (debit)': () => page([], { order: 'debit desc' }),
  'search a word many have ("bank")': () => page(like('bank')),
  '... and how many, to 10,000': () => count(like('bank')),
  'search a word few have ("777777")': () => page(like('777777')),
  '... and how many': () => count(like('777777')),
  'a filter on a column with an index': () => page([['account', '=', 77]]),
  'group by journal, with totals': () => groups('journal'),
  'group by month, with totals': () => groups('day:month'),
  'count every one': () => model('count', { domain: [] }),
}
console.log(`big.entry over HTTP, the middle of ${rounds}`)
for (const [name, step] of Object.entries(steps)) {
  const took = []
  for (let round = 0; round < Number(rounds); round += 1) {
    const began = performance.now()
    await step()
    took.push(performance.now() - began)
  }
  took.sort((one, other) => one - other)
  console.log(`  ${name.padEnd(52)} ${took[Math.floor(took.length / 2)].toFixed(1).padStart(9)} ms`)
}
