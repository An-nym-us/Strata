// What a calendar and a Gantt chart share on screen: the time shown and how closely, kept in the
// address; the records in it, or only their numbers where they are too many to draw; their colours;
// and moving one, which saves at once and can be taken back.
import { computed, onBeforeUnmount, onMounted, provide, reactive } from 'vue'

import { api } from '../server/api.js'
import { and, inGroup } from '../shared/domain.js'
import { sameValue, toServer } from '../shared/format.js'
import { formatNumber } from '../server/moments.js'
import { useSearch } from '../search/search.js'
import { attempt, offerUndo, sure, tintOf } from '../shared/store.js'
import { t } from '../shared/texts.js'
import { inWindow, MOST, nowFace, placeFrom, placeText, SCALES, spanText, stepped, timeParts, timesOf, tintFor, valuesAt, windowOf } from './timeline.js'
import { offered } from '../views/views.js'
import { formatGroup } from '../shared/words.js'

const COLOURS = ['many2one', 'selection']

// `props` are the view's, `arch` its XML, `first` the day weeks begin with. `points`: a record with
// only one of its two times is shown as well. `grouped()` gives what the numbers are counted by, when there
// are too many records: { by: 'day', rows: a field's name or '' }. `widen(window)` gives the time to read.
export function useTimes(props, arch, { first, scales, points, grouped, widen = (window) => window, reads = () => [] }) {
  const { fields } = props.screens
  const model = props.action.res_model
  const parts = timeParts(arch, fields)
  const may = offered(arch, props.screens.may)
  const search = useSearch(props, () => load(), { busy: () => Boolean(data.open || data.making) })
  const offers = scales.filter((scale) => !parts.scales.length || parts.scales.includes(scale))
  const data = reactive({ events: [], count: 0, over: null, loose: 0, ready: false, now: nowFace(), open: null, off: [], making: null })

  const scale = computed(() => (offers.includes(search.view.scale) ? search.view.scale : offers.includes(parts.scale) ? parts.scale : offers[0]))
  const place = computed(() => placeFrom(search.view.at) ?? nowFace())
  const window = computed(() => windowOf(scale.value, place.value, first))

  // ---- the records ------------------------------------------------------------------------

  const tint = computed(() => (Object.hasOwn(fields, search.view.tint) ? search.view.tint : search.view.tint === '-' ? '' : parts.tint))
  const names = computed(() => [...new Set([...parts.names, ...(tint.value ? [tint.value] : []), ...reads()])].filter((name) => Object.hasOwn(fields, name)))
  const eventOf = (record) => {
    const times = timesOf(record, parts, points)
    return times && { id: record.id, record, ...times }
  }
  let asked = 0
  async function load() {
    const mine = ++asked
    search.live.begin()
    const { ask } = search.live
    const domain = and(search.domain(), inWindow(parts, widen(window.value), points))
    await attempt(async () => {
      const body = { domain, fields: names.value, limit: MOST + 1, order: `${parts.start}, id` }
      const loose = parts.stop && !points ? ask(model, 'count', { domain: and(search.domain(), ['|', [parts.start, '=', false], [parts.stop, '=', false]]) }) : { count: 0 }
      const [got, without] = await Promise.all([ask(model, 'search', body), loose])
      let over = null
      let count = got.records.length
      if (count > MOST) {
        const { by, rows } = grouped()
        const [counted, numbers] = await Promise.all([ask(model, 'count', { domain }), ask(model, 'read_group', { domain, groupby: [...(rows ? [rows] : []), `${parts.start}:${by}`], aggregates: ['__count'] })])
        count = counted.count
        over = { by, rows, groups: numbers.groups }
      }
      if (mine === asked) {
        Object.assign(data, { events: over ? [] : got.records.map(eventOf).filter(Boolean), over, count, loose: without.count, ready: true })
      }
    })
  }
  const goTo = (face, closer = scale.value) => {
    search.view.at = placeText(face)
    search.view.scale = closer
    data.open = null
    data.making = null
    search.keep(closer === scale.value ? 'replace' : 'push')
    load()
  }
  const step = (count) => goTo(stepped(scale.value, scale.value === 'month' || scale.value === 'quarter' ? window.value.start : place.value, count))
  const today = () => goTo(nowFace())
  const look = (to) => to !== scale.value && goTo(place.value, to)
  // Closer (1) or wider (-1) around a moment.
  const zoom = (by, face = place.value) => {
    const next = offers[offers.indexOf(scale.value) + by]
    return next && goTo(face, next)
  }
  const keep = (key, text) => {
    search.view[key] = text
    search.keep()
    load()
  }

  // ---- colours ------------------------------------------------------------------------------

  const colours = Object.values(fields).filter((field) => COLOURS.includes(field.type) && field.sortable !== false && !['create_uid', 'write_uid'].includes(field.name))
  const tintOfEvent = (event) => (tint.value ? tintFor(event.record[tint.value], fields[tint.value], tintOf) : 0)
  // What each colour on screen stands for; pressing one puts its records out.
  const legend = computed(() => {
    const field = tint.value && fields[tint.value]
    if (!field || !COLOURS.includes(field.type)) {
      return []
    }
    const seen = new Map()
    for (const { record } of data.events) {
      const value = record[tint.value]
      const key = value && value.id ? value.id : value || ''
      if (!seen.has(key)) {
        seen.set(key, { key, label: formatGroup(value && value.id ? [value.id, value.name] : value, field) || t('None'), tint: tintFor(value, field, tintOf) })
      }
    }
    return [...seen.values()].sort((one, other) => (one.key === '') - (other.key === '') || one.label.localeCompare(other.label))
  })
  const keyOf = (event) => {
    const value = event.record[tint.value]
    return value && value.id ? value.id : value || ''
  }
  const shown = computed(() => (data.off.length ? data.events.filter((event) => !data.off.includes(keyOf(event))) : data.events))
  const putOut = (key) => (data.off = data.off.includes(key) ? data.off.filter((one) => one !== key) : [...data.off, key])

  // ---- moving and making -----------------------------------------------------------------------

  const movable = may.write && !fields[parts.start].readonly && (!parts.stop || !fields[parts.stop].readonly)
  // Puts new values on records, reads back what else that changed, and gives what takes it back.
  async function put(changes) {
    const ids = changes.map((one) => one.id)
    const before = new Map(data.events.filter((event) => ids.includes(event.id)).map((event) => [event.id, event.record]))
    const done = await attempt(() => api.model(model, 'write', { each: changes.map(({ id, values }) => ({ id, values })) }).then(() => true))
    await load()
    if (!done) {
      return null
    }
    return async () => {
      const now = new Map(data.events.map((event) => [event.id, event.record]))
      const each = changes.map(({ id, values, back }) => {
        const was = before.get(id)
        const is = now.get(id)
        // What the move changed besides (a state, a stage) goes back with it.
        const also = was && is ? names.value.filter((name) => !fields[name].readonly && !sameValue(was[name], is[name], fields[name])) : []
        const own = was ? Object.keys(values).filter((name) => Object.hasOwn(was, name)) : []
        return { id, values: { ...Object.fromEntries([...also, ...own].map((name) => [name, toServer(was[name], fields[name])])), ...back } }
      })
      await api.model(model, 'write', { each })
      await load()
    }
  }
  // One record to other times, and, by `values`, to another row. `after(undo)` says it; without it the usual words do.
  async function move(event, times, values = {}, after = null) {
    const back = await put([{ id: event.id, values: { ...valuesAt(parts, times, event.record), ...values } }])
    if (back) {
      const say = () => offerUndo(t('Moved to {0}', spanText(times)), back)
      await (after ? after(back, say) : say())
    }
  }

  const quick = parts.quick && Object.hasOwn(fields, 'name') && fields.name.type === 'char' && !fields.name.readonly
  const startMaking = (times, at, values = {}) => {
    const all = { ...valuesAt(parts, times), ...values }
    if (!quick) {
      return search.openNew(all)
    }
    data.open = null
    data.making = { times, values: all, at, name: '' }
    return undefined
  }
  const makeWhole = () => search.openNew({ ...data.making.values, ...(data.making.name ? { name: data.making.name } : {}) })
  async function make() {
    const { values, name } = data.making
    if (!name.trim()) {
      return
    }
    const context = Object.fromEntries(Object.entries(props.action.context).filter(([key]) => key.startsWith('default_')))
    const made = await attempt(() => api.model(model, 'create', { values: { ...values, name: name.trim() }, context }))
    if (made) {
      data.making = null
      await load()
    }
  }
  async function remove(event) {
    if ((await sure(t('Delete this record? This cannot be undone.'), t('Delete'), true)) && (await attempt(() => api.model(model, 'unlink', { ids: [event.id] }).then(() => true)))) {
      data.open = null
      await load()
    }
  }

  // ---- the card of a pressed record ---------------------------------------------------------------

  const openCard = (event, press) => {
    data.making = null
    data.open = data.open && data.open.event.id === event.id ? null : { event, at: { x: press.clientX, y: press.clientY } }
  }
  // A star or a state changed on the card: saved at once.
  const change = async (record, name, value) => {
    const back = await put([{ id: record.id, values: { [name]: toServer(value, fields[name]) } }])
    const event = data.events.find((one) => one.id === record.id)
    if (data.open && event) {
      data.open = { ...data.open, event }
    }
    return back
  }
  provide('board', { fields, may, names: props.action.names, change, press: () => null })

  // ---- the keys, and the clock ------------------------------------------------------------------------

  const key = (press) => {
    if (press.target.closest('input, textarea, select') || press.ctrlKey || press.metaKey || press.altKey) {
      return
    }
    const does = { ArrowLeft: () => step(-1), ArrowRight: () => step(1), t: today, '+': () => zoom(1), '-': () => zoom(-1), Escape: () => Object.assign(data, { open: null, making: null }) }[press.key]
    if (does) {
      does()
    }
  }
  let clock = 0
  onMounted(() => {
    globalThis.addEventListener('keydown', key)
    clock = setInterval(() => (data.now = nowFace()), 20000)
    load()
  })
  onBeforeUnmount(() => {
    globalThis.removeEventListener('keydown', key)
    clearInterval(clock)
  })

  const tooMany = computed(() => (data.over ? t('{0} records: too many to draw one by one, so their numbers are shown. Look closer or search.', formatNumber(data.count)) : ''))
  // The records behind a number: those of one part of the time, and of a row.
  const openPart = (value, label, more = []) => search.openWithin(and(inGroup(parts.start, value, data.over.by, fields[parts.start].type), more), label)
  const openLoose = () => search.openWithin(['|', [parts.start, '=', false], [parts.stop, '=', false]], t('Without dates'))
  return { search, model, fields, parts, may, data, scale, scales: offers.filter((one) => SCALES.includes(one)), place, window, first, load, goTo, step, today, look, zoom, keep, tint, colours, tintOfEvent, legend, shown, putOut, movable, put, move, startMaking, make, makeWhole, remove, openCard, change, tooMany, openPart, openLoose }
}
