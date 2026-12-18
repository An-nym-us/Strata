<script>
// A model's records as bars along a line of time, drawn from its gantt view, in rows by any field
// (people, projects, stages). A bar is dragged to another time or another row, or longer by its
// ends; arrows show what waits for what, are drawn from a bar's dot to another bar, and a move that
// breaks one says so and offers to move what waits as well. From a year down to single minutes.
import { computed, onBeforeUnmount, onMounted, reactive, ref, watch } from 'vue'

import { api } from '../server/api.js'
import { useDebugScreen } from '../debug/debug-screen.js'
import { dragFrom } from '../shared/drag.js'
import { formatNumber } from '../server/moments.js'
import { attempt, nameOf, offerUndo } from '../shared/store.js'
import { t } from '../shared/texts.js'
import { DAY, dayOf, divisions, faceFrom, firstWeekday, ganttRows, HOUR, pushedBy, SCALES, SNAPS, snapped, spanText, timesOf, valuesAt } from './timeline.js'
import { useTimes } from './times.js'
import { formatGroup } from '../shared/words.js'

const SIZES = { lane: 40, pad: 5, least: 6 } // a lane's height with its space, the space above and under a row's, the narrowest bar
const PARTS = { year: 'month', quarter: 'week', month: 'day', week: 'day', day: 'hour', hour: 'hour' } // what the numbers are counted by
const ROWS = ['many2one', 'many2many', 'selection', 'boolean']
const ROUNDS = 60 // how many steps of "waits for" are followed

export default {
  name: 'GanttView',
  props: { action: Object, screens: Object, trail: Object, kind: String, crumbs: Array },
  setup(props) {
    const first = firstWeekday()
    const rowsBy = computed(() => {
      const chosen = times.search.view.rows
      const searched = times.search.grouping.value && times.search.grouping.value.field
      const name = chosen === '-' ? '' : chosen || searched || times.parts.rows
      return Object.hasOwn(props.screens.fields, name) && ROWS.includes(props.screens.fields[name].type) ? name : ''
    })
    const times = useTimes(props, props.screens.gantt, { first, scales: SCALES, points: false, grouped: () => ({ by: PARTS[times.scale.value], rows: rowsBy.value }), reads: () => (rowsBy.value ? [rowsBy.value] : []) })
    const { data, fields, parts, may, model, window, scale, shown, movable } = times
    useDebugScreen({
      model,
      viewType: props.kind || 'gantt',
      viewId: props.screens.ids?.[props.kind || 'gantt'] || 0,
      actionId: Number(props.action.id) || 0,
      fields,
    })
    const rowField = computed(() => (rowsBy.value ? fields[rowsBy.value] : null))
    const choices = Object.values(fields).filter((field) => ROWS.includes(field.type) && field.sortable !== false && field.model !== model && ![parts.before, parts.after].includes(field.name))

    // ---- where everything stands ---------------------------------------------------------------

    const track = ref(null)
    const width = ref(900)
    const watcher = new ResizeObserver(() => (width.value = track.value ? track.value.clientWidth : width.value))
    watch(track, (element, before) => {
      if (before) {
        watcher.unobserve(before)
      }
      if (element) {
        watcher.observe(element)
        width.value = element.clientWidth
      }
    })
    const none = { key: '', label: t('None'), value: null }
    // The rows an event stands in: one for each person it is assigned to, or its own without a grouping.
    const groupsOf = (event) => {
      if (!rowField.value) {
        return [{ key: String(event.id), label: event.record.name || `#${event.id}`, value: undefined }]
      }
      const value = event.record[rowsBy.value]
      if (Array.isArray(value)) {
        return value.length ? value.map((id) => ({ key: String(id), label: nameOf(rowField.value.model, id), value: id })) : [none]
      }
      if (value === null || value === undefined || value === '' || (value === false && rowField.value.type !== 'boolean')) {
        return [none]
      }
      return value.id ? [{ key: String(value.id), label: value.name || `#${value.id}`, value: value.id }] : [{ key: String(value), label: formatGroup(value, rowField.value), value }]
    }
    const placeOf = (key) => (rowField.value && rowField.value.selection ? rowField.value.selection.findIndex((choice) => choice.value === key) : -1)
    const rows = computed(() => {
      if (data.over) {
        return []
      }
      const placed = ganttRows(shown.value, window.value, width.value, groupsOf, SIZES)
      if (!rowField.value) {
        return placed
      }
      const sorted = [...placed].sort((one, other) => (one.key === '') - (other.key === '') || placeOf(one.key) - placeOf(other.key) || one.label.localeCompare(other.label))
      let top = 0
      return sorted.map((row) => {
        const here = { ...row, top }
        top += row.height
        return here
      })
    })
    const tall = computed(() => rows.value.reduce((sum, row) => sum + row.height, 0))
    const parting = computed(() => divisions(scale.value, window.value, first))
    const share = (part) => `${((part.stop - part.start) / (window.value.stop - window.value.start)) * 100}%`
    const at = (face) => ((face - window.value.start) / (window.value.stop - window.value.start)) * width.value
    const nowAt = computed(() => (data.now >= window.value.start && data.now < window.value.stop ? at(data.now) : null))

    // ---- too many to draw: how many each row has in each part of the time -------------------------

    const crowd = computed(() => {
      if (!data.over) {
        return []
      }
      const { rows: name, groups, by } = data.over
      const found = new Map()
      let peak = 1
      for (const group of groups) {
        const [key, value, count] = name ? group : [null, ...group]
        const start = value && faceFrom(value)
        const text = Array.isArray(key) ? String(key[0]) : String(key ?? '')
        if (!found.has(text)) {
          found.set(text, { key: text, label: name ? formatGroup(key, fields[name]) || t('None') : t('Total'), value: Array.isArray(key) ? key[0] : key, cells: [] })
        }
        const length = { month: 30 * DAY, week: 7 * DAY, day: DAY, hour: HOUR }[by]
        if (start !== null && start < window.value.stop && start + length > window.value.start) {
          found.get(text).cells.push({ value, count, left: at(Math.max(start, window.value.start)), width: (at(start + length) - at(start)) - 2 })
          peak = Math.max(peak, count)
        }
      }
      return [...found.values()].map((row) => ({ ...row, cells: row.cells.map((cell) => ({ ...cell, part: cell.count / peak })) }))
    })
    const openCell = (row, cell) => times.openPart(cell.value, row.label, data.over.rows ? [[data.over.rows, '=', row.value ?? false]] : [])

    // ---- arrows ----------------------------------------------------------------------------------------

    const bars = computed(() => {
      const found = new Map() // each record's bars: one for each row it is in
      for (const row of rows.value) {
        for (const bar of row.bars) {
          const here = { ...bar, y: row.top + SIZES.pad + bar.lane * SIZES.lane + (SIZES.lane - 4) / 2 }
          found.set(bar.event.id, [...(found.get(bar.event.id) || []), here])
        }
      }
      return found
    })
    const arrows = computed(() => {
      const out = []
      if (!parts.before) {
        return out
      }
      for (const [id, ones] of bars.value) {
        for (const from of ones[0].event.record[parts.before] || []) {
          const firsts = bars.value.get(from)
          if (firsts) {
            const [one, other] = [firsts[0], ones[0]]
            const [x1, x2] = [one.left + one.width, other.left]
            const bend = Math.max(18, Math.abs(x2 - x1) / 3)
            out.push({ key: `${from}-${id}`, from, to: id, broken: other.event.start < one.event.stop, path: `M${x1} ${one.y}C${x1 + bend} ${one.y} ${x2 - bend} ${other.y} ${x2 - 5} ${other.y}` })
          }
        }
      }
      return out
    })
    const mayLink = Boolean(parts.before) && may.write && !fields[parts.before].readonly
    const line = ref(null) // the arrow being drawn: { path }
    const barUnder = (x, y) => {
      const element = document.elementsFromPoint(x, y).map((one) => one.closest('.gantt-bar')).find(Boolean)
      return element ? Number(element.dataset.id) : 0
    }
    // From a bar's dot at its end to what waits for it, or from the dot at its start to what it waits for.
    function drawLink(press, bar, y, atEnd) {
      const box = track.value.getBoundingClientRect()
      const x1 = atEnd ? bar.left + bar.width : bar.left
      dragFrom(press, {
        start: () => (data.open = null),
        move: (x, to) => (line.value = { path: `M${x1} ${y}L${x - box.left} ${to - box.top}` }),
        cancel: () => (line.value = null),
        drop: async (x, to) => {
          line.value = null
          const other = barUnder(x, to)
          if (other && other !== bar.event.id) {
            await link(atEnd ? bar.event.id : other, atEnd ? other : bar.event.id, 'add')
          }
        },
      })
    }
    async function link(from, to, how) {
      const write = (what) => api.model(model, 'write', { ids: [to], values: { [parts.before]: { [what]: [from] } } })
      const done = await attempt(() => write(how).then(() => true))
      await times.load()
      if (!done) {
        return
      }
      const undo = async () => {
        await write(how === 'add' ? 'remove' : 'add')
        await times.load()
      }
      const said = how === 'add' ? t('{0} now waits for {1}', nameHere(to), nameHere(from)) : t('{0} no longer waits for {1}', nameHere(to), nameHere(from))
      await warn(from, () => offerUndo(said, undo), undo, said)
    }
    const nameHere = (id) => (data.events.find((event) => event.id === id) || { record: {} }).record.name || `#${id}`

    // Reads what waits for a record, and what waits for that: also what is not on screen.
    async function waiting(id) {
      const nodes = new Map()
      const take = (record) => {
        const span = timesOf(record, parts, false)
        nodes.set(record.id, { start: span ? span.start : null, stop: span ? span.stop : null, whole: span && span.whole, next: record[parts.after] || [], before: record[parts.before] || [], name: record.name })
      }
      // asked once: to work out a move that was just made
      const read = async (ids) => (await api.model(model, 'search', { domain: [['id', 'in', ids]], fields: ['name', parts.start, parts.stop, parts.before, parts.after].filter((name) => Object.hasOwn(fields, name)), limit: 0 })).records.forEach(take)
      let next = [id]
      for (let round = 0; next.length && round < ROUNDS; round += 1) {
        await read(next)
        next = [...new Set(next.flatMap((one) => (nodes.has(one) ? nodes.get(one).next : [])))].filter((one) => !nodes.has(one))
      }
      const own = nodes.get(id)
      const missing = own ? own.before.filter((one) => !nodes.has(one)) : []
      if (missing.length) {
        await read(missing)
      }
      return nodes
    }
    // After a move: says which links no longer hold, and offers to put them right.
    async function warn(id, say, undo, said) {
      if (!parts.before || !parts.after) {
        return say()
      }
      const nodes = await waiting(id)
      const own = nodes.get(id)
      if (!own || own.start === null) {
        return say()
      }
      const late = own.before.map((one) => nodes.get(one)).filter((node) => node && node.stop !== null && node.stop > own.start).sort((one, other) => other.stop - one.stop)[0]
      const save = (moves) => async () => {
        const back = await times.put(moves.map(({ id: one, start, stop }) => ({ id: one, values: valuesAt(parts, { start, stop, whole: nodes.get(one).whole }), back: valuesAt(parts, nodes.get(one)) })))
        if (back) {
          offerUndo(t('{0} moved', formatNumber(moves.length)), async () => {
            await back()
            await undo()
          })
        }
      }
      if (late) {
        const start = late.stop
        own.stop += start - own.start
        own.start = start
        const moves = [{ id, start: own.start, stop: own.stop }, ...pushedBy(nodes, id)]
        return offerUndo(t('{0} It now begins before {1} ends.', `${said}.`, late.name), undo, { label: t('Put it after'), run: save(moves) })
      }
      const moves = pushedBy(nodes, id)
      return moves.length ? offerUndo(t('{0} Waiting for it, but now beginning too early: {1}.', `${said}.`, formatNumber(moves.length)), undo, { label: t('Move them along'), run: save(moves) }) : say()
    }

    // ---- moving, stretching, making --------------------------------------------------------------------

    const drag = reactive({ id: 0, bar: null, row: null })
    const faceAt = (x) => window.value.start + ((x - track.value.getBoundingClientRect().left) / width.value) * (window.value.stop - window.value.start)
    const rowAt = (y) => {
      const down = y - track.value.getBoundingClientRect().top
      return rows.value.find((row) => down >= row.top && down < row.top + row.height) || null
    }
    const snapOf = (event) => (event.whole ? DAY : SNAPS[scale.value])
    const mayRow = computed(() => Boolean(rowField.value) && may.write && !rowField.value.readonly)
    // What a record is given when it goes from one row to another: in a list of people, one in place of the other.
    const rowValues = (event, from, to) => {
      if (!mayRow.value || !to || from.key === to.key) {
        return {}
      }
      if (rowField.value.type !== 'many2many') {
        return { [rowsBy.value]: to.value }
      }
      const rest = event.record[rowsBy.value].filter((id) => id !== from.value)
      return { [rowsBy.value]: to.value && !rest.includes(to.value) ? [...rest, to.value] : rest }
    }
    function slide(press, bar, row, shape, across) {
      const event = bar.event
      const from = faceAt(press.clientX)
      let to = { start: event.start, stop: event.stop, whole: event.whole }
      const draw = (over) => {
        const left = at(to.start)
        Object.assign(drag, { id: event.id, row: over, bar: { left, width: Math.max(at(to.stop) - left, SIZES.least), top: over.top + SIZES.pad + (over === row ? bar.lane * SIZES.lane : 0), text: spanText(to), tint: times.tintOfEvent(event), name: event.record.name } })
      }
      const rest = () => Object.assign(drag, { id: 0, bar: null, row: null })
      dragFrom(press, {
        start: () => {
          data.open = null
          draw(row)
        },
        move: (x, y) => {
          to = { ...shape(event, snapped(faceAt(x) - from, snapOf(event))), whole: event.whole }
          draw((across && mayRow.value && rowAt(y)) || (across && drag.row) || row)
        },
        scrollers: () => [track.value.closest('.gantt-scroll')],
        cancel: rest,
        drop: async () => {
          const values = rowValues(event, row, drag.row)
          if (to.start !== event.start || to.stop !== event.stop || Object.keys(values).length) {
            const said = t('Moved to {0}', spanText(to))
            await times.move(event, to, values, (back, say) => warn(event.id, say, back, said))
          }
          rest()
        },
      })
    }
    const pick = (press, bar, row) => movable && slide(press, bar, row, (event, by) => ({ start: event.start + by, stop: event.stop + by }), true)
    const stretch = (press, bar, row, end) => slide(press, bar, row, (event, by) => (end ? { start: event.start, stop: Math.max(event.stop + by, event.start + snapOf(event)) } : { start: Math.min(event.start + by, event.stop - snapOf(event)), stop: event.stop }), false)

    const days = parts.type === 'date'
    const fresh = (row) => (rowField.value && row.value !== null && row.value !== undefined ? { [rowsBy.value]: rowField.value.type === 'many2many' ? [row.value] : row.value } : {})
    const mark = (press, row) => {
      if (!may.create) {
        return
      }
      const snap = days ? DAY : SNAPS[scale.value]
      const from = Math.floor(faceAt(press.clientX) / snap) * snap
      let to = { start: from, stop: from + snap, whole: days }
      const rest = () => Object.assign(drag, { id: 0, bar: null, row: null })
      dragFrom(press, {
        start: () => (data.open = null),
        move: (x) => {
          const face = faceAt(x)
          to = face >= from ? { start: from, stop: Math.max(Math.ceil(face / snap) * snap, from + snap), whole: days } : { start: Math.floor(face / snap) * snap, stop: from + snap, whole: days }
          drag.bar = { left: at(to.start), width: at(to.stop) - at(to.start), top: row.top + SIZES.pad, text: spanText(to), tint: 0, name: '' }
        },
        scrollers: () => [track.value.closest('.gantt-scroll')],
        cancel: rest,
        drop: (x, y) => {
          rest()
          times.startMaking(to, { x, y }, fresh(row))
        },
      })
    }
    // A press on an empty part: a new record of one part's length there.
    const press = (event, row) => {
      if (!may.create || data.making) {
        return
      }
      const part = parting.value.cells.find((cell) => faceAt(event.clientX) < cell.stop)
      if (part) {
        const start = days ? dayOf(part.start) : part.start
        times.startMaking({ start, stop: days ? Math.max(part.stop, start + DAY) : part.stop, whole: days }, { x: event.clientX, y: event.clientY }, fresh(row))
      }
    }
    // Ctrl and the wheel look closer at what is under the pointer; the wheel sideways goes on in time.
    let rested = 0
    const wheel = (event) => {
      const sideways = Math.abs(event.deltaX) > Math.abs(event.deltaY) || event.shiftKey
      if (!event.ctrlKey && !sideways) {
        return
      }
      event.preventDefault()
      if (Date.now() < rested) {
        return
      }
      rested = Date.now() + 350
      if (event.ctrlKey) {
        times.zoom(event.deltaY < 0 ? 1 : -1, faceAt(event.clientX))
      } else {
        times.step((event.deltaX || event.deltaY) > 0 ? 1 : -1)
      }
    }
    const openHead = (part) => {
      const next = { year: 'quarter', quarter: 'month', month: 'week', week: 'day', day: 'day', hour: 'hour' }[scale.value]
      return next !== scale.value && times.scales.includes(next) ? times.goTo(part.start, next) : null
    }
    const openDivision = (part) => {
      const next = { year: 'month', quarter: 'week', month: 'day', week: 'day', day: 'hour', hour: 'hour' }[scale.value]
      return next !== scale.value && times.scales.includes(next) ? times.goTo(part.start, next) : null
    }
    onMounted(() => document.documentElement.classList.add('no-swipe'))
    onBeforeUnmount(() => {
      document.documentElement.classList.remove('no-swipe')
      watcher.disconnect()
    })

    const done = (event) => (parts.progress ? Math.min(100, Math.max(0, Number(event.record[parts.progress]) || 0)) : 0)
    // What a bar says under its name: not what its row says already.
    const second = computed(() => parts.fields.filter((node) => !['name', rowsBy.value].includes(node.attrs.name)).slice(0, 3))
    const isEmpty = computed(() => data.ready && !data.over && !data.events.length)
    const startNew = () => times.search.open('new')
    const keepRows = (name) => times.keep('rows', name || '-')
    return {
      times, data, parts, may, fields, track, rows, tall, parting, share, nowAt, crowd, openCell, arrows, mayLink, line, drawLink, link, drag, pick, stretch, mark, press, wheel, openHead, openDivision, done, second, isEmpty, startNew, keepRows,
      choices, rowField, rowsBy, movable, tintOfEvent: times.tintOfEvent, openCard: times.openCard, SIZES, spanText, formatNumber, scale, nameHere,
    }
  },
}
</script>

<template>
<div class="board-page time-page">
  <control-panel :crumbs="crumbs">
    <template #left><button v-if="may.create" class="btn primary" type="button" @click="startNew">{{ t('New') }}</button></template>
    <template #right><span class="pager"><span class="pager-text"><record-count :count="data.count" :action="action"></record-count></span></span></template>
  </control-panel>
  <time-bar :times="times">
    <field-menu :options="choices" :chosen="rowsBy ? [rowsBy] : []" :none="t('None')" @pick="keepRows"><span class="muted">{{ t('Rows') }}</span> {{ rowField ? rowField.label : t('None') }} ▾</field-menu>
  </time-bar>
  <div v-if="!data.ready" class="empty">{{ t('Cooking...') }}</div>
  <div v-else class="time-sheet gantt-scroll" @wheel="wheel">
    <div class="gantt" :class="'by-' + scale">
      <div class="gantt-corner">{{ rowField ? rowField.label : '' }}</div>
      <div class="gantt-heads">
        <div class="gantt-line"><button v-for="part in parting.heads" :key="part.start" type="button" :style="{ width: share(part) }" @click="openHead(part)">{{ part.label }}</button></div>
        <div class="gantt-line cells"><button v-for="part in parting.cells" :key="part.start" type="button" :class="{ off: part.off, today: data.now >= part.start && data.now < part.stop }" :style="{ width: share(part) }" @click="openDivision(part)">{{ part.label }}</button></div>
      </div>
      <div class="gantt-names">
        <div v-for="row in rows" :key="row.key" class="gantt-name" :class="{ target: drag.row && drag.row.key === row.key }" :style="{ height: row.height + 'px' }" :title="row.label"><span>{{ row.label }}</span><span v-if="rowField" class="muted num">{{ formatNumber(row.bars.length) }}</span></div>
        <div v-for="row in crowd" :key="row.key" class="gantt-name" :style="{ height: SIZES.lane + 'px' }" :title="row.label"><span>{{ row.label }}</span></div>
      </div>
      <div ref="track" class="gantt-track" :style="{ minHeight: tall + 'px' }">
        <div class="gantt-grid" aria-hidden="true"><i v-for="part in parting.cells" :key="part.start" :class="{ off: part.off }" :style="{ width: share(part) }"></i></div>
        <div v-for="row in rows" :key="row.key" class="gantt-row" :class="{ target: drag.row && drag.row.key === row.key }" :style="{ height: row.height + 'px' }" @pointerdown="mark($event, row)" @click="press($event, row)">
          <button v-for="bar in row.bars" :key="bar.key" class="time-event gantt-bar" :class="['tint-' + tintOfEvent(bar.event), { begins: bar.begins, ends: bar.ends, lifted: drag.id === bar.event.id, grab: movable, on: data.open && data.open.event.id === bar.event.id }]" type="button" :data-id="bar.event.id"
            :style="{ left: bar.left + 'px', width: bar.width + 'px', top: SIZES.pad + bar.lane * SIZES.lane + 'px', height: SIZES.lane - 4 + 'px' }" :title="bar.event.record.name + '\n' + spanText(bar.event)" @pointerdown.stop="pick($event, bar, row)" @click.stop="openCard(bar.event, $event)">
            <span v-if="parts.progress" class="gantt-done" :style="{ width: done(bar.event) + '%' }"></span>
            <span class="gantt-text"><span class="what">{{ bar.event.record.name || '#' + bar.event.id }}</span>
              <span v-if="bar.width > 90 && second.length" class="more"><field-value v-for="node in second" :key="node.attrs.name" :field="fields[node.attrs.name]" :attrs="node.attrs" :value="bar.event.record[node.attrs.name]" :record="bar.event.record"></field-value></span></span>
            <i v-if="movable && bar.begins" class="stretch start" @pointerdown.stop="stretch($event, bar, row, false)"></i>
            <i v-if="movable && bar.ends" class="stretch" @pointerdown.stop="stretch($event, bar, row, true)"></i>
            <i v-if="mayLink && bar.begins" class="gantt-dot start" :title="t('Waits for...')" @pointerdown.stop="drawLink($event, bar, row.top + SIZES.pad + bar.lane * SIZES.lane + SIZES.lane / 2 - 2, false)"></i>
            <i v-if="mayLink && bar.ends" class="gantt-dot" :title="t('What waits for it...')" @pointerdown.stop="drawLink($event, bar, row.top + SIZES.pad + bar.lane * SIZES.lane + SIZES.lane / 2 - 2, true)"></i>
          </button>
        </div>
        <div v-for="row in crowd" :key="row.key" class="gantt-row" :style="{ height: SIZES.lane + 'px' }">
          <button v-for="cell in row.cells" :key="cell.value" class="cal-count cell" type="button" :style="{ left: cell.left + 'px', width: cell.width + 'px', '--part': cell.part }" @click="openCell(row, cell)">{{ cell.width > 26 ? formatNumber(cell.count) : '' }}</button>
        </div>
        <svg v-if="arrows.length || line" class="gantt-arrows" :height="tall">
          <defs><marker id="gantt-tip" viewBox="0 0 8 8" refX="5" refY="4" markerWidth="7" markerHeight="7" orient="auto"><path d="M0 0 8 4 0 8z" fill="context-stroke"/></marker></defs>
          <g v-for="arrow in arrows" :key="arrow.key" class="gantt-arrow" :class="{ broken: arrow.broken }">
            <path class="reach" :d="arrow.path" @click.stop="mayLink && link(arrow.from, arrow.to, 'remove')"><title>{{ nameHere(arrow.from) }} → {{ nameHere(arrow.to) }}{{ mayLink ? '\n' + t('Press to take the link away') : '' }}</title></path>
            <path :d="arrow.path" marker-end="url(#gantt-tip)"/>
          </g>
          <path v-if="line" class="gantt-line-new" :d="line.path" marker-end="url(#gantt-tip)"/>
        </svg>
        <div v-if="nowAt !== null" class="gantt-now" :style="{ left: nowAt + 'px' }"></div>
        <div v-if="drag.bar" class="gantt-ghost" :class="'tint-' + drag.bar.tint" :style="{ left: drag.bar.left + 'px', width: drag.bar.width + 'px', top: drag.bar.top + 'px', height: SIZES.lane - 4 + 'px' }"><span class="gantt-says">{{ drag.bar.text }}</span></div>
      </div>
    </div>
    <div v-if="isEmpty" class="empty">{{ t('Nothing in this time.') }}</div>
  </div>
  <record-popover :times="times"></record-popover>
</div>
</template>
