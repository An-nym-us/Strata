<script>
// A model's records as a table, drawn from its list view: grouping, sorting, and as many lines as there
// are to scroll through. However many records there are, only those in sight are asked for and drawn
// (longlist.js, scrolling.js).
import { computed, onBeforeUnmount, onMounted, reactive, ref } from 'vue'

import { api, session } from '../api.js'
import { useCount } from '../counting.js'
import { and, inGroup } from '../domain.js'
import { defaultsOf } from '../editing.js'
import { digitsOf, formatValue, isMany, isNumber } from '../format.js'
import { CHUNK, MOST, lengthOf, lineCount, linesBetween, missingAmong, newStretch, putRecord, recordsHeld, stretchReader } from '../longlist.js'
import { formatNumber } from '../moments.js'
import { staggerOf } from '../motion.js'
import { useRowEditing } from '../rowediting.js'
import { useScrolling } from '../scrolling.js'
import { useSearch } from '../search.js'
import { attempt, notify, offerUndo, sure } from '../store.js'
import { t } from '../texts.js'
import { columnNames, listColumns, offered, rowNames } from '../views.js'
import { formatGroup } from '../words.js'

export default {
  name: 'ListView',
  props: { action: Object, screens: Object, trail: Object, kind: String, crumbs: Array },
  setup(props) {
    const fields = props.screens.fields
    const model = props.action.res_model
    const columns = listColumns(props.screens.list, fields)
    const search = useSearch(props, () => load())
    const { view, domain, grouping, keep, open } = search
    const { counted, after: countAfter, show, all: countAll } = useCount(model)
    // `parts`: the table cut where its groups begin, or the one part that has no group (longlist.js).
    const data = reactive({ parts: [], sums: {}, loading: true })
    const whole = computed(() => (data.parts.length && !data.parts[0].group ? data.parts[0].stretch : null)) // the records, when nothing is grouped
    const selected = reactive(new Set())
    const may = offered(props.screens.list, props.screens.may) // what the user may do here and the list offers: no button for the rest

    const summed = columns.filter((column) => column.sum && isNumber(column.field))
    const sumsOf = (where, groupby) => api.model(model, 'read_group', { domain: where, groupby, aggregates: [...(groupby.length ? ['__count'] : []), ...summed.map((column) => `${column.name}:sum`)] })

    // A list that is typed in where it stands: "bottom" or "top" is where a new row goes.
    const place = may.write || may.create ? (props.screens.list && props.screens.list.attrs.editable) || '' : ''
    const names = place ? rowNames(props.screens.list, fields) : columnNames(columns)
    const { readIds, need } = stretchReader(model, names)
    const opened = () => data.parts.filter((part) => part.stretch).map((part) => part.stretch)
    const everyRecord = () => opened().flatMap((stretch) => [...recordsHeld(stretch), undefined])
    const everyId = () => opened().flatMap((stretch) => stretch.ids || recordsHeld(stretch).filter((one) => one && !one.gone).map((one) => one.id))
    const editing = useRowEditing({
      model,
      fields,
      names,
      defaults: defaultsOf(props.action),
      records: everyRecord,
      added: (record) => {
        putRecord(whole.value, record, place === 'top')
        counted.count += 1
      },
      saved: () => (summed.length && !grouping.value ? attempt(async () => putSums((await sumsOf(domain(), [])).groups[0])) : undefined),
    })
    const press = async (record, at) => {
      if (place && may.write) {
        return editing.edit(record, at)
      }
      await noteSpot() // coming back finds the list where it stands now
      return open(record.id, everyId())
    }
    const startNew = async () => {
      if (!place || grouping.value) {
        return open('new')
      }
      await goTo(place === 'top' ? 0 : lineCount(data.parts))
      return editing.add()
    }
    const putSums = (row = []) => (data.sums = Object.fromEntries(summed.map((column, at) => [column.name, row[at]])))

    // Looking through millions takes a while, and a person may ask for something else meanwhile: what `asking`
    // brings is shown only when it was the last thing asked for.
    let latest = 0

    // The records around the place in view; the others follow when one scrolls to them, and how many there are is
    // said when it is known. False when there are none so far down.
    async function loadFrom(where, asking) {
      const base = view.offset - (view.offset % MOST)
      const start = Math.max(base, view.offset - CHUNK / 4)
      const order = view.order || undefined
      const found = await api.model(model, 'search', { domain: where, fields: names, limit: CHUNK, offset: start, order })
      if (asking !== latest) {
        return true
      }
      if (found.records.length === 0 && view.offset > 0) {
        return false
      }
      const stretch = newStretch({ domain: where, order, base, total: start + found.records.length, at: start - base, records: found.records })
      data.parts = [{ group: null, stretch }]
      attempt(() => countAfter(where, start, found)).then((counts) => {
        if (counts && !stretch.ids) {
          stretch.total = counted.count
        }
      })
      return true
    }

    async function load() {
      if (!(await editing.leave())) {
        return
      }
      latest += 1
      const asking = latest
      data.loading = true
      selected.clear()
      await attempt(async () => {
        const where = domain()
        if (summed.length) { // not waited for: the totals of millions take longer than the records in sight
          putSums()
          attempt(() => sumsOf(where, [])).then((totals) => totals && asking === latest && putSums(totals.groups[0]))
        }
        if (grouping.value) {
          const got = await sumsOf(where, [grouping.value.field + (grouping.value.by ? `:${grouping.value.by}` : '')])
          if (asking !== latest) {
            return
          }
          data.parts = got.groups.map((row) => ({
            group: {
              value: Array.isArray(row[0]) ? row[0][0] : row[0],
              label: formatGroup(row[0], fields[grouping.value.field], grouping.value.by) || t('None'),
              count: row[1],
              sums: Object.fromEntries(summed.map((column, at) => [column.name, row[2 + at]])),
            },
            stretch: null,
          }))
          show({ count: data.parts.reduce((sum, part) => sum + part.group.count, 0), more: false })
        } else if (!(await loadFrom(where, asking))) {
          view.offset = 0 // the place that was shown no longer exists
          keep('replace')
          await load()
        }
      })
      if (asking !== latest) {
        return // the later one says what comes next
      }
      data.loading = false
      await goTo(whole.value ? view.offset - whole.value.base : 0)
      fill()
    }

    async function toggleGroup(part) {
      if (!(await editing.leave())) {
        return
      }
      if (part.stretch) {
        part.stretch = null
        return
      }
      const where = and(domain(), inGroup(grouping.value.field, part.group.value, grouping.value.by, fields[grouping.value.field].type))
      await attempt(async () => {
        const found = await api.model(model, 'search', { domain: where, fields: names, limit: CHUNK, order: view.order || undefined })
        part.stretch = newStretch({ domain: where, order: view.order || undefined, total: Math.max(part.group.count, found.records.length), records: found.records })
      })
      fill()
    }

    // What is drawn, and reading what of it is not here yet.
    const { frame, place: spot, long, widths, narrowest, tell, drawn, style, look, goTo, above, below } = useScrolling({ count: () => lineCount(data.parts), rested: () => fill() })
    const rows = computed(() => linesBetween(data.parts, drawn.value.from, drawn.value.to))
    let noting = 0 // until the place in view is put in the address
    const noteSpot = () => {
      clearTimeout(noting)
      if (whole.value && long.value) {
        view.offset = whole.value.base + spot.first
      }
      return editing.row.value ? null : keep('replace')
    }
    async function fill() {
      if (data.loading) {
        return
      }
      const stretch = whole.value
      if (stretch && long.value) {
        clearTimeout(noting)
        noting = setTimeout(noteSpot, 400)
      }
      const missing = missingAmong(rows.value)
      if (missing.length === 0) {
        return
      }
      const read = await attempt(() => Promise.all(missing.map((one) => need(one.stretch, one.from, one.to))).then(() => true))
      if (read && stretch && stretch === whole.value) {
        told(stretch)
      }
    }
    // How many there are, once their ids were asked for.
    const told = (stretch) => {
      if (stretch.ids && (counted.more || !stretch.more)) {
        show({ count: stretch.total, more: stretch.more })
      }
    }
    const countThem = async () => {
      await attempt(countAll)
      if (whole.value) {
        whole.value.total = Math.max(counted.count, whole.value.total)
      }
    }
    onBeforeUnmount(() => clearTimeout(noting))

    const sortable = (column) => column.field.sortable && !isMany(column.field)
    const sortBy = (column) => {
      if (!sortable(column)) {
        return
      }
      view.order = view.order === column.name ? `${column.name} desc` : view.order === `${column.name} desc` ? '' : column.name
      view.offset = 0
      keep()
      load()
    }
    const sortMark = (column) => (view.order === column.name ? ' ▲' : view.order === `${column.name} desc` ? ' ▼' : '')
    // What of the list is in sight, and the arrows: a screen further, and past the last line one can scroll to.
    const shown = computed(() => {
      const length = whole.value ? lengthOf(whole.value) : 0
      const base = whole.value ? whole.value.base : 0
      return long.value ? { first: base + spot.first, last: Math.min(base + spot.first + spot.seen, base + length) } : { first: base, last: base + length }
    })
    const turn = (by) => {
      const to = Math.max(0, shown.value.first + by * (long.value ? spot.seen : CHUNK))
      const { base } = whole.value
      if (to >= base && to < base + lengthOf(whole.value)) {
        goTo(to - base)
        return
      }
      view.offset = to
      keep()
      load()
    }
    const toggle = (id) => (selected.has(id) ? selected.delete(id) : selected.add(id))
    const picked = computed(() => [...selected])
    const allPicked = computed(() => Boolean(whole.value) && selected.size > 0 && selected.size >= lengthOf(whole.value))
    const toggleAll = async () => {
      if (allPicked.value) {
        selected.clear()
        return
      }
      const stretch = whole.value
      const ids = await attempt(() => readIds(stretch))
      if (ids && stretch === whole.value) {
        ids.forEach((id) => selected.add(id))
        told(stretch)
      }
    }
    const removeSelected = async () => {
      if (!(await sure(t('Delete {0} record(s)? This cannot be undone.', formatNumber(selected.size)), t('Delete'), true))) {
        return
      }
      await attempt(() => api.model(model, 'unlink', { ids: [...selected] }))
      load()
    }
    // What the gear offers for the records picked: the view's own buttons (the <header> of the list,
    // as in Odoo: methods of the model, run on all of them), one value for many, archive, duplicate.
    const changing = ref(null) // the records whose value is being changed together
    const header = props.screens.list && props.screens.list.children.find((node) => node.tag === 'header')
    const own = (header ? header.children : []).filter((node) => node.tag === 'button' && node.attrs.type === 'object')
    const run = async (work) => {
      const done = await attempt(() => work([...selected]).then(() => true))
      return done ? load() : undefined
    }
    const pressOwn = async (node) => (node.attrs.confirm && !(await sure(node.attrs.confirm, node.attrs.string || t('Go on'))) ? undefined : run((ids) => api.model(model, `call/${encodeURIComponent(node.attrs.name)}`, { ids })))
    const put = (active) =>
      run(async (ids) => {
        const given = (value) => api.model(model, 'write', { ids, values: { active: value } })
        await given(active)
        offerUndo(t(active ? '{0} record(s) brought back' : '{0} record(s) archived', ids.length), () => given(!active).then(load))
      })
    const duplicate = () => run((ids) => api.model(model, 'copy', { ids }).then((made) => notify(t('{0} record(s) duplicated', made.ids.length), 'ok')))
    const archivable = Boolean(fields.active) && fields.active.type === 'boolean' && may.write
    const acts = computed(() => [
      ...own.map((node) => ({ label: node.attrs.string || node.attrs.name, run: () => pressOwn(node) })),
      ...(may.write ? [{ label: t('Change a field'), run: () => (changing.value = [...selected]) }] : []),
      ...(may.create ? [{ label: t('Duplicate'), run: duplicate }] : []),
      ...(archivable ? [{ label: t('Archive'), run: () => put(false) }, { label: t('Unarchive'), run: () => put(true) }] : []),
    ])
    const picks = computed(() => may.unlink || session.user.may_export || acts.value.length > 0) // whether there is anything to pick records for
    // A value changed from the table itself (its stars, its state): saved at once.
    const change = async (record, column, value) => {
      const before = record[column.name]
      record[column.name] = value
      const done = await attempt(() => api.model(model, 'write', { ids: [record.id], values: { [column.name]: value } }).then(() => true))
      if (!done) {
        record[column.name] = before
      }
    }
    const columnOf = (event) => Math.max(0, (event.target.closest('td') || { cellIndex: 1 }).cellIndex - 1)
    const number = (value, column) => (value === null || value === undefined ? '' : formatValue(value, column.field))

    onMounted(() => load())
    return {
      columns, view, data, counted, countThem, selected, picked, allPicked, may, staggerOf, digitsOf, rows, grouping, whole, shown, isNumber, formatNumber,
      frame, long, widths, narrowest, tell, style, look, above, below, lineCount, MOST,
      sortable, sortBy, sortMark, turn, press, startNew, editing, typing: editing.row, place, toggle, toggleAll, removeSelected, toggleGroup, change, number, columnOf, changing, acts, picks, load, fields,
    }
  },
  computed: {
    // An action's help is a little HTML; only its words are shown.
    helpText() {
      return String(this.action.help || '').replace(/<[^>]*>/g, ' ').replace(/\s+/g, ' ').trim()
    },
  },
}
</script>

<template>
<div class="list-page">
  <control-panel :crumbs="crumbs" :picked="picked" :acts="acts">
    <template #left>
      <span v-if="typing" class="row-acts">
        <button class="btn primary" :disabled="typing.busy" @click="editing.leave()">{{ t('Save') }}</button>
        <button class="btn" :disabled="typing.busy" @click="editing.discard()">{{ t('Discard') }}</button>
      </span>
      <button v-else-if="may.create" class="btn primary" @click="startNew()">{{ t('New') }}</button>
    </template>
    <template #after><button v-if="may.unlink && selected.size" class="btn danger" @click="removeSelected">{{ t('Delete') }} ({{ formatNumber(selected.size) }})</button></template>
    <template #right>
      <span v-if="!grouping" class="pager">
        <span class="pager-text">{{ shown.last ? formatNumber(shown.first + 1) : 0 }}-{{ formatNumber(shown.last) }} / <record-count :count="counted.count" :more="counted.more" :action="action" @all="countThem"></record-count></span>
        <button class="btn icon" :disabled="shown.first === 0" @click="turn(-1)" aria-label="Previous page">‹</button>
        <button class="btn icon" :disabled="shown.last >= counted.count && !counted.more" @click="turn(1)" aria-label="Next page">›</button>
      </span>
      <span v-else class="pager"><span class="pager-text"><record-count :count="counted.count" :action="action"></record-count></span></span>
    </template>
  </control-panel>
  <div ref="frame" class="sheet-table" :class="{ typing, long }" :style="style" @scroll.passive="look" @pointerover="tell">
    <table class="grid" :aria-rowcount="lineCount(data.parts)" :style="long && widths ? { minWidth: `${narrowest}px` } : null">
      <colgroup v-if="long && widths"><col v-for="(width, at) in widths" :key="at" :style="width ? { width: `${width}px` } : null"></colgroup>
      <thead>
        <tr>
          <th class="check"><input v-if="picks && !grouping" type="checkbox" :checked="allPicked" @change="toggleAll" aria-label="Select all"></th>
          <th v-for="column in columns" :key="column.name" :class="{ num: isNumber(column.field), sortable: sortable(column) }" @click="sortBy(column)">{{ column.label }}{{ sortMark(column) }}</th>
        </tr>
      </thead>
      <tbody>
        <row-editor v-if="typing && !typing.record && place === 'top'" key="new" :editing="editing" :columns="columns" :fields="fields" :model="action.res_model"></row-editor>
        <tr v-if="above" class="unseen" aria-hidden="true"><td :colspan="columns.length + 1" :style="{ height: `${above}px` }"></td></tr>
        <template v-for="(row, at) in rows" :key="row.key">
          <tr v-if="row.kind === 'group'" class="group-row" :style="{ '--i': staggerOf(at) }" @click="toggleGroup(row.part)">
            <td class="check">{{ row.part.stretch ? '▾' : '▸' }}</td>
            <td v-for="(column, at) in columns" :key="column.name" :class="{ num: isNumber(column.field) && at > 0 }">
              <template v-if="at === 0">{{ row.part.group.label }} <span class="muted">({{ formatNumber(row.part.group.count) }})</span></template>
              <template v-else-if="column.name in row.part.group.sums">{{ number(row.part.group.sums[column.name], column) }}</template>
            </td>
          </tr>
          <tr v-else-if="row.kind === 'more'" class="more-row">
            <td></td><td :colspan="columns.length" class="muted">{{ t('the first {0} of {1}', formatNumber(MOST), formatNumber(row.part.stretch.total)) }}</td>
          </tr>
          <tr v-else-if="!row.record" class="coming-row" aria-hidden="true"><td class="check"></td><td v-for="column in columns" :key="column.name"><i></i></td></tr>
          <tr v-else-if="row.record.gone" class="gone-row"><td></td><td :colspan="columns.length" class="muted">{{ t('This record is no longer here.') }}</td></tr>
          <row-editor v-else-if="typing && typing.record && typing.id === row.record.id" :editing="editing" :columns="columns" :fields="fields" :model="action.res_model"></row-editor>
          <tr v-else class="record-row" :class="{ picked: selected.has(row.record.id) }" :style="{ '--i': staggerOf(at) }" @click="press(row.record, columnOf($event))">
            <td class="check" @click.stop><input v-if="picks" type="checkbox" :checked="selected.has(row.record.id)" @change="toggle(row.record.id)" aria-label="Select"></td>
            <td v-for="column in columns" :key="column.name" :class="{ num: isNumber(column.field) }">
              <field-value :field="column.field" :attrs="column.node.attrs" :value="row.record[column.name]" :record="row.record" :may="may.write" @change="change(row.record, column, $event)"></field-value>
            </td>
          </tr>
        </template>
        <tr v-if="below" class="unseen" aria-hidden="true"><td :colspan="columns.length + 1" :style="{ height: `${below}px` }"></td></tr>
        <row-editor v-if="typing && !typing.record && place !== 'top'" key="new" :editing="editing" :columns="columns" :fields="fields" :model="action.res_model"></row-editor>
      </tbody>
      <tfoot v-if="Object.keys(data.sums).length && counted.count">
        <tr>
          <td></td>
          <td v-for="column in columns" :key="column.name" :class="{ num: isNumber(column.field) }" :title="column.sum"><count-up v-if="typeof data.sums[column.name] === 'number'" :value="data.sums[column.name]" :show="(n) => number(n, column)" :digits="digitsOf(column.field)" arrive :place="'sum/' + action.id + '/' + column.name"></count-up></td>
        </tr>
      </tfoot>
    </table>
    <div v-if="!data.loading && !typing && counted.count === 0" class="empty in-table">
      <div v-if="action.help && !view.text && !view.filters.length" v-text="helpText"></div>
      <div v-else>{{ t('No records match.') }}</div>
    </div>
  </div>
  <change-many v-if="changing" :model="action.res_model" :fields="fields" :ids="changing" @close="changing = null" @done="load()"></change-many>
</div>
</template>
