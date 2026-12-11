// The trail of screens a person is on, kept in the address: so the browser's back and forward
// walk it, the breadcrumbs show it, and a copied address opens the same screen.
//   #/a/6                        the list of window action 6
//   #/a/6/12                     record 12 in it ("new" for a record being made)
//   #/a/6/12/m/res.partner/7     a record reached from it through a link, and so on deeper
// What the list shows is in the query, beside the app's menu (m), and stays there under the
// records opened from it, so that every way back finds the list as it was left:
//   ?m=9&q=ada&f=people,companies&g=kind&o=name%20desc&p=80

const NUMBER = /^\d+$/

// The trail an address holds: { action, record: '' | 'new' | id, links: [{ model, id }] }, or
// null for a screen that is no action's (home, the account). What does not read as a trail is
// left off at the first part that does not, so a mistyped address still opens what it can.
export function trailOf(route) {
  if (!route || route.name !== 'action') {
    return null
  }
  const parts = [].concat((route.params && route.params.trail) || []).filter(Boolean)
  const trail = { action: Number(route.params.action), record: '', links: [] }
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
  return 1 + (trail.record ? 1 + trail.links.length : 0)
}

// The trail cut back to its first `depth` screens: where a breadcrumb leads.
export function cutTo(trail, depth) {
  return { action: trail.action, record: depth >= 2 ? trail.record : '', links: trail.links.slice(0, Math.max(0, depth - 2)) }
}

// The trail with another record of the action in place of what is open ('new' for one being made).
export function withRecord(trail, record) {
  return { action: trail.action, record, links: [] }
}

// The trail one step deeper: a record reached through a link from the one on screen.
export function withLink(trail, model, id) {
  return { action: trail.action, record: trail.record, links: [...trail.links, { model, id }] }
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
  return {
    text: text(query.q),
    filters: text(query.f).split(',').filter(Boolean),
    group: text(query.g),
    order: text(query.o),
    offset: Number.isInteger(offset) && offset > 0 ? offset : 0,
  }
}

// The query with what a list is showing put in place of what it held of that; the rest of
// the query (the menu) stays, and nothing empty is written.
export function listQuery(query, shown) {
  const out = {}
  for (const [key, value] of Object.entries(query || {})) {
    if (!['q', 'f', 'g', 'o', 'p'].includes(key)) {
      out[key] = value
    }
  }
  const put = (key, value) => (value ? (out[key] = String(value)) : null)
  put('q', shown.text)
  put('f', (shown.filters || []).join(','))
  put('g', shown.group)
  put('o', shown.order)
  put('p', shown.offset > 0 ? shown.offset : '')
  return out
}

// Whether two queries say the same, whatever order their parts are in.
export function sameQuery(one, other) {
  const keys = Object.keys(one || {})
  return keys.length === Object.keys(other || {}).length && keys.every((key) => String(one[key]) === String((other || {})[key]))
}
