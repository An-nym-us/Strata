// The trail of screens a person is on, kept in the address: so the browser's back and forward
// walk it, the breadcrumbs show it, and a copied address opens the same screen.
//   #/a/6                        the list of window action 6
//   #/a/6/12                     record 12 in it ("new" for a record being made)
//   #/a/6/12/m/res.partner/7     a record reached from it through a link, and so on deeper
//   #/a/sale.order/12            record 12 of a model no menu entry lists, and so on as above
//   #/a/6/12/t/9/44              record 44 of action 9, which was opened for record 12 of action 6
//                                (its active_id), so a project's board stands under that project
// What the list shows is in the query, beside the app's menu (m), and stays there under the
// records opened from it, so that every way back finds the list as it was left:
//   ?m=9&q=ada&f=people,companies&g=kind&o=name%20desc&p=80&v=kanban
// and for a chart or a pivot table how it is drawn (c, r), and which part of it was opened (d, dn).
// `b` keeps what the screens above an action opened from a record were showing.

const NUMBER = /^\d+$/

// The trail an address holds: { action, record: '' | 'new' | id, links: [{ model, id }], from: the
// trail this action was opened from or null }, or null for a screen that is no action's (home,
// the account). What does not read as a trail is left off at the first part that does not, so a
// mistyped address still opens what it can.
export function trailOf(route) {
  if (!route || route.name !== 'action') {
    return null
  }
  let parts = [].concat((route.params && route.params.trail) || []).filter(Boolean)
  let trail = { ...segmentOf(route.params.action, parts), from: null }
  for (let next = parts.indexOf('t'); next > 0 && activeOf(trail) && NUMBER.test(parts[next + 1] || ''); next = parts.indexOf('t')) {
    const action = parts[next + 1]
    parts = parts.slice(next + 2)
    trail = { ...segmentOf(action, parts), from: trail }
  }
  return trail
}

// The record a trail stands on, which an action opened from it is for: Odoo's active_id. 0 without one.
export function activeOf(trail) {
  const on = trail && typeof trail.record === 'number' ? (trail.links.length ? trail.links[trail.links.length - 1].id : trail.record) : 0
  return on || 0
}

// One action's part of an address: its number, then its record and links, up to where another action begins.
function segmentOf(action, parts) {
  const trail = { action: NUMBER.test(action) ? Number(action) : action, record: '', links: [] }
  if (parts.length) {
    trail.record = parts[0] === 'new' ? 'new' : NUMBER.test(parts[0]) ? Number(parts[0]) : ''
  }
  for (let at = 1; typeof trail.record === 'number' && parts[at] === 'm' && parts[at + 1] && NUMBER.test(parts[at + 2] || ''); at += 3) {
    trail.links.push({ model: parts[at + 1], id: Number(parts[at + 2]) })
  }
  return trail
}

// The address of a trail, for the router; `query` goes with it as it is.
export function routeOf(trail, query = {}) {
  if (trail.from) {
    const above = routeOf(trail.from)
    const own = routeOf({ ...trail, from: null })
    above.params.trail.push('t', own.params.action, ...own.params.trail)
    return { ...above, query }
  }
  const parts = []
  if (trail.record) {
    parts.push(String(trail.record))
    for (const link of trail.links) {
      parts.push('m', link.model, String(link.id))
    }
  }
  return { name: 'action', params: { action: String(trail.action), trail: parts }, query }
}

// How many screens deep a trail is: the list 1, the action's record 2, each linked record one more.
export function depthOfTrail(trail) {
  return (trail.from ? depthOfTrail(trail.from) : 0) + 1 + (trail.record ? 1 + trail.links.length : 0)
}

// The trail cut back to its first `depth` screens: where a breadcrumb leads.
export function cutTo(trail, depth) {
  const above = trail.from ? depthOfTrail(trail.from) : 0
  if (depth <= above) {
    return cutTo(trail.from, depth)
  }
  return { action: trail.action, record: depth - above >= 2 ? trail.record : '', links: trail.links.slice(0, Math.max(0, depth - above - 2)), from: trail.from || null }
}

// Where a screen above is found again: the trail cut back to `depth`, with what it was showing.
export function wayBack(trail, depth, query) {
  let at = trail
  let { n, ...shown } = query // what a new record was to start with is not the list's
  while (at.from && depth <= depthOfTrail(at.from)) {
    at = at.from
    shown = Object.fromEntries(new URLSearchParams(typeof shown.b === 'string' ? shown.b : ''))
  }
  return routeOf(cutTo(at, depth), { ...(query.m ? { m: query.m } : {}), ...shown })
}

// The address of an action opened for the record `id` of the trail on screen.
export function openedFor(trail, id, action, query) {
  const from = trail.record ? trail : withRecord(trail, id)
  const { m, ...shown } = query
  return routeOf({ action: Number(action), record: '', links: [], from }, { ...(m ? { m } : {}), b: new URLSearchParams(shown).toString() })
}

// The trail with another record of the action in place of what is open ('new' for one being made).
export function withRecord(trail, record) {
  return { action: trail.action, record, links: [], from: trail.from || null }
}

// The list a trail stands in, as one text: what tells the records opened from it from those of another.
export function listOf(trail) {
  const { params } = routeOf(withRecord(trail, ''))
  return [params.action, ...params.trail].join('/')
}

// The trail one step deeper: a record reached through a link from the one on screen.
export function withLink(trail, model, id) {
  return { action: trail.action, record: trail.record, links: [...trail.links, { model, id }], from: trail.from || null }
}

// The address of a new record that starts with these values ({ stage_id: 3 }); and what such an address says.
export const newWith = (trail, values, query) => routeOf(withRecord(trail, 'new'), { ...query, n: JSON.stringify(values) })
export function startsWith(query) {
  try {
    const said = JSON.parse(query.n || '{}')
    return said && typeof said === 'object' && !Array.isArray(said) ? said : {}
  } catch {
    return {}
  }
}

// The record on screen: { model, id } with model '' for the action's own, or null on the list.
export function shownOf(trail) {
  if (trail.links.length) {
    return trail.links[trail.links.length - 1]
  }
  return trail.record ? { model: '', id: trail.record === 'new' ? 0 : trail.record } : null
}

// What a list is showing, read from the address's query.
export function listState(query = {}) {
  const text = (value) => (typeof value === 'string' ? value : '')
  const offset = Number(text(query.p))
  const top = Number(text(query.a))
  return {
    text: text(query.q),
    filters: text(query.f).split(',').filter(Boolean),
    group: text(query.g),
    order: text(query.o),
    kind: text(query.v),
    chart: text(query.c), // how the chart is drawn (chart.js), and how the pivot table stands (pivot.js)
    table: text(query.r),
    at: text(query.t), // what a calendar or a Gantt chart shows: when, how much of it, what colours it, what its rows are
    scale: text(query.z),
    tint: text(query.k),
    rows: text(query.y),
    within: text(query.d), // the records behind a bar or a cell: conditions as JSON, and what they are called
    withinName: text(query.dn),
    custom: text(query.u), // custom filters: a JSON list of { domain, words } (conditions.js)
    offset: Number.isInteger(offset) && offset > 0 ? offset : 0,
    top: Number.isInteger(top) && top > 0 ? top : 0, // the record on top at `offset`: coming back finds it without counting to it
    end: text(query.e) === '1', // the list was taken to its end: coming back asks for the last records again
  }
}

// The query with what a list is showing put in place of what it held of that; the rest of
// the query (the menu) stays, and nothing empty is written.
export function listQuery(query, shown) {
  const out = {}
  for (const [key, value] of Object.entries(query || {})) {
    if (!['q', 'f', 'g', 'o', 'p', 'a', 'e', 'v', 'c', 'r', 't', 'z', 'k', 'y', 'n', 'd', 'dn', 'u'].includes(key)) {
      out[key] = value
    }
  }
  const put = (key, value) => (value ? (out[key] = String(value)) : null)
  put('q', shown.text)
  put('f', (shown.filters || []).join(','))
  put('g', shown.group)
  put('o', shown.order)
  put('v', shown.kind)
  put('c', shown.chart)
  put('r', shown.table)
  put('t', shown.at)
  put('z', shown.scale)
  put('k', shown.tint)
  put('y', shown.rows)
  put('d', shown.within)
  put('dn', shown.within ? shown.withinName : '')
  put('u', shown.custom)
  put('p', shown.offset > 0 ? shown.offset : '')
  put('a', shown.offset > 0 ? shown.top : '')
  put('e', shown.end && shown.offset > 0 ? '1' : '')
  return out
}

// Whether two queries say the same, whatever order their parts are in.
export function sameQuery(one, other) {
  const keys = Object.keys(one || {})
  return keys.length === Object.keys(other || {}).length && keys.every((key) => String(one[key]) === String((other || {})[key]))
}

// Whether two addresses are the same place, whoever escaped their signs; one that was typed wrong ("%") is compared as it is.
export function sameAddress(one, other) {
  const plain = (address) => {
    try {
      return decodeURI(address)
    } catch {
      return address
    }
  }
  return plain(one) === plain(other)
}
