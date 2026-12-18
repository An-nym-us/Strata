<script>
// The records as a table of totals, drawn from the model's pivot view: groups down the side and
// across the top, opened one level at a time, with a total of each number where they cross. A
// press on a number opens the records behind it. What the table is made of is kept in the address;
// what is opened and how it is sorted is found again when one comes back.
import { computed, onBeforeUnmount, onMounted, reactive } from 'vue'

import { api, session } from '../server/api.js'
import { useDebugScreen } from '../debug/debug-screen.js'
import { and } from '../shared/domain.js'
import { pivotRows, saveFile } from '../shared/exchange.js'
import { keepBoard, keptBoard } from '../boards/kanban.js'
import { dimensionFrom } from './measures.js'
import { staggerOf } from '../shared/motion.js'
import { cellKey, columnsOf, pivotFrom, pivotText, readPivot, rowsOf, shadesOf } from './pivot.js'
import { attempt } from '../shared/store.js'
import { t } from '../shared/texts.js'
import { useTotals } from './totals.js'

export default {
  name: 'PivotView',
  props: { action: Object, screens: Object, trail: Object, kind: String, crumbs: Array },
  setup(props) {
    const pivot = computed(() => pivotFrom(search.view.table, parts, fields, measures, grouping()))
    const { search, fields, parts, measures, dimensions, grouping, data, load, linked } = useTotals(props, props.screens.pivot, (ask, domain) => {
      const wanted = pivot.value
      return readPivot(ask, domain, wanted, opened).then((read) => ({ ...read, pivot: wanted }))
    })
    useDebugScreen({
      model: props.action.res_model,
      viewType: props.kind || 'pivot',
      viewId: props.screens.ids?.[props.kind || 'pivot'] || 0,
      actionId: Number(props.action.id) || 0,
      fields,
    })
    let opened = new Map() // what the person opened (true) and closed (false), by the group's key
    const look = reactive({ sort: null, shaded: true })
    const place = () => `pivot/${props.action.id}/${props.action.active}/${pivotText(pivot.value)}`

    function change(part) {
      look.sort = null // the columns or measures may be other ones now: a key that is gone would sort by nothing
      search.view.table = pivotText({ ...pivot.value, ...part })
      search.view.group = '' // what the search panel grouped by is a row of the table now
      search.keep()
      return load()
    }
    const add = (side, text) => change({ [side]: [...pivot.value[side], dimensionFrom(text, fields)] })
    const drop = (side, at) => {
      opened = new Map()
      return change({ [side]: pivot.value[side].filter((_, index) => index !== at) })
    }
    const swap = () => change({ rows: pivot.value.cols, cols: pivot.value.rows })
    const tick = (name) => {
      const has = pivot.value.measures.some((one) => one.name === name)
      const next = has ? pivot.value.measures.filter((one) => one.name !== name) : [...pivot.value.measures, measures.find((one) => one.name === name)]
      return next.length ? change({ measures: next }) : undefined
    }
    const free = computed(() => dimensions.filter((one) => ![...pivot.value.rows, ...pivot.value.cols].some((used) => used.name === one.name)))

    const toggle = (node) => {
      opened.set(node.key, !node.open)
      return load()
    }
    // Under the last level there is nothing yet: a field to go on by is chosen there. Only that
    // group opens; the others of its level stay closed.
    function goOn(side, node, text) {
      const level = (one) => (one.depth === node.depth ? [one] : one.children.flatMap(level))
      level(side === 'rows' ? data.read.row : data.read.column).forEach((one) => opened.set(one.key, one.key === node.key))
      return add(side, text)
    }
    const isLast = (side, node) => node.depth >= data.read.pivot[side].length

    const rows = computed(() => (data.read ? rowsOf(data.read.row, data.read.cells, look.sort) : []))
    const heads = computed(() => (data.read ? columnsOf(data.read.column) : { columns: [], lines: [], depth: 0 }))
    const shown = computed(() => (data.read ? data.read.pivot.measures : []))
    const shade = computed(() => (data.read && look.shaded ? shadesOf(rows.value, heads.value.columns, data.read.cells, shown.value) : () => 0))
    // The numbers of one row, left to right: one for each measure in each column.
    const numbersOf = (row) =>
      heads.value.columns.flatMap((column) =>
        shown.value.map((measure, index) => ({
          key: `${column.key}/${measure.name}`,
          column,
          measure,
          value: (data.read.cells.get(cellKey(row, column)) || [])[index],
          whole: !column.depth && heads.value.depth > 0,
          shade: `${Math.round(100 * shade.value(row, column, index))}%`,
        })),
      )
    const sortBy = (column, measure) => {
      const same = look.sort && look.sort.column === column.key && look.sort.measure === measure
      look.sort = !same ? { column: column.key, measure, desc: true } : look.sort.desc ? { ...look.sort, desc: false } : null
    }
    const sortMark = (column, measure) => (look.sort && look.sort.column === column.key && look.sort.measure === measure ? (look.sort.desc ? ' ▼' : ' ▲') : '')
    const openCell = (row, column) => search.openWithin(and(row.domain, column.domain), [...row.names, ...column.names].join(' / '))
    // The table as it stands, as an Excel file: offered to who may export.
    const download = () =>
      attempt(async () => {
        const valueOf = (row, column, index) => (data.read.cells.get(cellKey(row, column)) || [])[index] ?? null
        saveFile(await api.sheets('write', { name: props.action.name, format: 'xlsx', rows: pivotRows(rows.value, heads.value.columns, shown.value, valueOf) }))
      })
    onMounted(() => {
      const kept = keptBoard(place())
      if (kept) {
        opened = new Map(kept.opened)
        look.sort = kept.sort
      }
      load()
    })
    onBeforeUnmount(() => keepBoard(place(), { opened: [...opened], sort: look.sort }))
    const sides = [['rows', t('Rows')], ['cols', t('Columns')]]
    return { data, look, pivot, measures, free, rows, heads, shown, numbersOf, sortBy, sortMark, openCell, isLast, toggle, goOn, add, drop, swap, tick, linked, sides, staggerOf, download, session }
  },
}
</script>

<template>
<div class="chart-page">
  <control-panel :crumbs="crumbs"><template #right><span class="pager"><span class="pager-text"><record-count :count="data.count" :action="action"></record-count></span></span></template></control-panel>
  <div class="chart-bar">
    <field-menu :options="measures" :chosen="pivot.measures.map((one) => one.name)" several @pick="tick"><span class="muted">{{ t('Measures') }}</span> {{ pivot.measures.map((one) => one.label).join(', ') }} ▾</field-menu>
    <span v-for="[side, label] in sides" :key="side" class="pivot-side">
      <span class="muted">{{ label }}</span>
      <span v-for="(one, at) in pivot[side]" :key="one.text" class="facet group">{{ one.label }}<button class="tag-x" type="button" :aria-label="t('Remove')" @click="drop(side, at)">×</button></span>
      <field-menu v-if="free.length" :options="free" :title="t('Add')" quiet @pick="(text) => add(side, text)">+</field-menu>
    </span>
    <span class="chart-tools">
      <button class="btn" type="button" :disabled="!pivot.rows.length && !pivot.cols.length" :title="t('Rows become columns')" @click="swap">⇄ {{ t('Swap') }}</button>
      <button class="btn" :class="{ on: look.shaded }" type="button" :aria-pressed="look.shaded" @click="look.shaded = !look.shaded">{{ t('Shades') }}</button>
      <button v-if="session.user.may_export" class="btn" type="button" :disabled="!data.count" @click="download">{{ t('Download') }}</button>
    </span>
  </div>
  <div v-if="!data.read" class="empty">{{ t('Cooking...') }}</div>
  <div v-else class="chart-sheet">
    <div v-if="!data.count" class="empty">{{ t('No records match.') }}</div>
    <div v-else class="pivot-scroll">
      <table class="pivot">
        <thead>
          <tr>
            <th class="pivot-name" :rowspan="heads.depth + 2"></th>
            <th :colspan="heads.columns.length * shown.length" class="pivot-head"><pivot-open :node="data.read.column" :last="isLast('cols', data.read.column)" :free="free" @toggle="toggle(data.read.column)" @pick="(text) => goOn('cols', data.read.column, text)"></pivot-open>{{ t('Total') }}</th>
          </tr>
          <tr v-for="(line, at) in heads.lines" :key="at">
            <th v-for="head in line" :key="head.node.key" :colspan="head.span * shown.length" :rowspan="head.down" class="pivot-head"><pivot-open :node="head.node" :last="isLast('cols', head.node)" :free="free" @toggle="toggle(head.node)" @pick="(text) => goOn('cols', head.node, text)"></pivot-open>{{ head.node.label }}</th>
            <th v-if="at === 0" :colspan="shown.length" :rowspan="heads.depth" class="pivot-head whole">{{ t('Total') }}</th>
          </tr>
          <tr>
            <template v-for="column in heads.columns" :key="column.key"><th v-for="(measure, index) in shown" :key="measure.name" class="num" :class="{ whole: !column.depth && heads.depth }"><button class="cell-link" type="button" :title="t('Sort')" @click="sortBy(column, index)">{{ measure.label }}{{ sortMark(column, index) }}</button></th></template>
          </tr>
        </thead>
        <transition-group tag="tbody" name="pivot-row">
          <tr v-for="(row, at) in rows" :key="row.key" :class="{ whole: !row.depth }" :style="{ '--i': staggerOf(at, 14, 20) }">
            <th class="pivot-name" :style="{ '--deep': row.depth }"><pivot-open :node="row" :last="isLast('rows', row)" :free="free" @toggle="toggle(row)" @pick="(text) => goOn('rows', row, text)"></pivot-open>{{ row.label }}</th>
            <td v-for="cell in numbersOf(row)" :key="cell.key" class="num" :class="{ whole: cell.whole }" :style="{ '--shade': cell.shade }"><total-cell :measure="cell.measure" :value="cell.value" :opens="linked" @open="openCell(row, cell.column)"></total-cell></td>
          </tr>
        </transition-group>
      </table>
    </div>
    <p v-if="data.read.cut" class="muted chart-note">{{ t('Only the first {0} rows and {1} columns of a level are shown.', data.read.most.rows, data.read.most.columns) }}</p>
  </div>
</div>
</template>
