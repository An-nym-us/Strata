<script>
// A model's records as a table, drawn from its list view: grouping, sorting, and one page at a
// time. However many records the table holds, only the page on screen is asked for.
import { computed, onMounted, reactive, ref } from 'vue'

import { api, session } from '../api.js'
import { useCount } from '../counting.js'
import { and, inGroup } from '../domain.js'
import { digitsOf, formatValue, isMany, isNumber } from '../format.js'
import { formatNumber } from '../moments.js'
import { staggerOf } from '../motion.js'
import { useSearch } from '../search.js'
import { attempt, notify, offerUndo, sure } from '../store.js'
import { t } from '../texts.js'
import { columnNames, listColumns, offered } from '../views.js'
import { formatGroup } from '../words.js'

const GROUP_PAGE = 80 // records shown when a group is opened

export default {
  name: 'ListView',
  props: { action: Object, screens: Object, trail: Object, kind: String, crumbs: Array },
  setup(props) {
    const fields = props.screens.fields
    const model = props.action.res_model
    const columns = listColumns(props.screens.list, fields)
    const limit = props.action.limit > 0 ? props.action.limit : 80
    const search = useSearch(props, () => load())
    const { view, domain, grouping, keep, open } = search
    const { counted, read: count, show, all: countAll } = useCount(model)
    const data = reactive({ records: [], groups: [], sums: {}, loading: true })
    const selected = reactive(new Set())
    const may = offered(props.screens.list, props.screens.may) // what the user may do here and the list offers: no button for the rest

    const summed = columns.filter((column) => column.sum && isNumber(column.field))

    async function load() {
      data.loading = true
      selected.clear()
      await attempt(async () => {
        const where = domain()
        const names = columnNames(columns)
        const totals = summed.length ? api.model(model, 'read_group', { domain: where, groupby: [], aggregates: summed.map((column) => `${column.name}:sum`) }) : null
        if (grouping.value) {
          const got = await api.model(model, 'read_group', {
            domain: where,
            groupby: [grouping.value.field + (grouping.value.by ? `:${grouping.value.by}` : '')],
            aggregates: ['__count', ...summed.map((column) => `${column.name}:sum`)],
          })
          data.groups = got.groups.map((row, index) => ({
            key: index,
            value: Array.isArray(row[0]) ? row[0][0] : row[0],
            label: formatGroup(row[0], fields[grouping.value.field], grouping.value.by) || t('None'),
            count: row[1],
            sums: Object.fromEntries(summed.map((column, at) => [column.name, row[2 + at]])),
            open: false,
            records: [],
          }))
          show({ count: data.groups.reduce((sum, group) => sum + group.count, 0), more: false })
          data.records = []
        } else {
          const [found, number] = await Promise.all([
            api.model(model, 'search', { domain: where, fields: names, limit, offset: view.offset, order: view.order || undefined }),
            count(where, view.offset + limit),
          ])
          data.records = found.records
          show(number)
          data.groups = []
          if (found.records.length === 0 && view.offset > 0) {
            view.offset = 0 // the page that was shown no longer exists
            keep('replace')
            return load()
          }
        }
        data.sums = {}
        if (totals) {
          const row = (await totals).groups[0] || []
          summed.forEach((column, at) => (data.sums[column.name] = row[at]))
        }
        return undefined
      })
      data.loading = false
    }

    async function toggleGroup(group) {
      group.open = !group.open
      if (group.open && group.records.length === 0) {
        await attempt(async () => {
          const found = await api.model(model, 'search', {
            domain: and(domain(), inGroup(grouping.value.field, group.value, grouping.value.by, fields[grouping.value.field].type)),
            fields: columnNames(columns),
            limit: GROUP_PAGE,
            order: view.order || undefined,
          })
          group.records = found.records
        })
      }
    }

    // The table's rows in order: a group's line, then its records when it is open.
    const rows = computed(() => {
      if (!grouping.value) {
        return data.records.map((record) => ({ kind: 'record', key: `r${record.id}`, record }))
      }
      const out = []
      for (const group of data.groups) {
        out.push({ kind: 'group', key: `g${group.key}`, group })
        if (group.open) {
          for (const record of group.records) {
            out.push({ kind: 'record', key: `g${group.key}r${record.id}`, record })
          }
          if (group.count > group.records.length) {
            out.push({ kind: 'more', key: `g${group.key}m`, group })
          }
        }
      }
      return out
    })

    const sortable = (column) => column.field.searchable && !isMany(column.field)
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
    const turn = (by) => {
      view.offset = Math.max(0, view.offset + by * limit)
      keep()
      load()
    }
    const toggle = (id) => (selected.has(id) ? selected.delete(id) : selected.add(id))
    const toggleAll = () => {
      const all = data.records.length > 0 && data.records.every((record) => selected.has(record.id))
      data.records.forEach((record) => (all ? selected.delete(record.id) : selected.add(record.id)))
    }
    const removeSelected = async () => {
      if (!(await sure(t('Delete {0} record(s)? This cannot be undone.', selected.size), t('Delete'), true))) {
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
    const press = async (node) => (node.attrs.confirm && !(await sure(node.attrs.confirm, node.attrs.string || t('Go on'))) ? undefined : run((ids) => api.model(model, `call/${encodeURIComponent(node.attrs.name)}`, { ids })))
    const put = (active) =>
      run(async (ids) => {
        const given = (value) => api.model(model, 'write', { ids, values: { active: value } })
        await given(active)
        offerUndo(t(active ? '{0} record(s) brought back' : '{0} record(s) archived', ids.length), () => given(!active).then(load))
      })
    const duplicate = () => run((ids) => api.model(model, 'copy', { ids }).then((made) => notify(t('{0} record(s) duplicated', made.ids.length), 'ok')))
    const archivable = Boolean(fields.active) && fields.active.type === 'boolean' && may.write
    const acts = computed(() => [
      ...own.map((node) => ({ label: node.attrs.string || node.attrs.name, run: () => press(node) })),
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
    const number = (value, column) => (value === null || value === undefined ? '' : formatValue(value, column.field))

    onMounted(() => load())
    return {
      columns, view, data, counted, countAll, selected, may, staggerOf, digitsOf, rows, grouping, limit, isNumber, formatNumber,
      sortable, sortBy, sortMark, turn, open, toggle, toggleAll, removeSelected, toggleGroup, change, number, changing, acts, picks, load, fields,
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
  <control-panel :crumbs="crumbs" :picked="[...selected]" :acts="acts">
    <template #left><button v-if="may.create" class="btn primary" @click="open('new')">{{ t('New') }}</button></template>
    <template #after><button v-if="may.unlink && selected.size" class="btn danger" @click="removeSelected">{{ t('Delete') }} ({{ selected.size }})</button></template>
    <template #right>
      <span v-if="!grouping" class="pager">
        <span class="pager-text">{{ counted.count ? view.offset + 1 : 0 }}-{{ view.offset + data.records.length }} / <record-count :count="counted.count" :more="counted.more" :action="action" @all="countAll"></record-count></span>
        <button class="btn icon" :disabled="view.offset === 0" @click="turn(-1)" aria-label="Previous page">‹</button>
        <button class="btn icon" :disabled="view.offset + data.records.length >= counted.count && !counted.more" @click="turn(1)" aria-label="Next page">›</button>
      </span>
      <span v-else class="pager"><span class="pager-text"><record-count :count="counted.count" :action="action"></record-count></span></span>
    </template>
  </control-panel>
  <div class="sheet-table">
    <table class="grid">
      <thead>
        <tr>
          <th class="check"><input v-if="picks && !grouping" type="checkbox" :checked="data.records.length > 0 && data.records.every((record) => selected.has(record.id))" @change="toggleAll" aria-label="Select all"></th>
          <th v-for="column in columns" :key="column.name" :class="{ num: isNumber(column.field), sortable: sortable(column) }" @click="sortBy(column)">{{ column.label }}{{ sortMark(column) }}</th>
        </tr>
      </thead>
      <tbody>
        <template v-for="(row, at) in rows" :key="row.key">
          <tr v-if="row.kind === 'group'" class="group-row" :style="{ '--i': staggerOf(at) }" @click="toggleGroup(row.group)">
            <td class="check">{{ row.group.open ? '▾' : '▸' }}</td>
            <td v-for="(column, at) in columns" :key="column.name" :class="{ num: isNumber(column.field) && at > 0 }">
              <template v-if="at === 0">{{ row.group.label }} <span class="muted">({{ formatNumber(row.group.count) }})</span></template>
              <template v-else-if="column.name in row.group.sums">{{ number(row.group.sums[column.name], column) }}</template>
            </td>
          </tr>
          <tr v-else-if="row.kind === 'more'" class="more-row">
            <td></td><td :colspan="columns.length" class="muted">{{ t('the first {0} of {1}', row.group.records.length, formatNumber(row.group.count)) }}</td>
          </tr>
          <tr v-else class="record-row" :class="{ picked: selected.has(row.record.id) }" :style="{ '--i': staggerOf(at) }" @click="open(row.record.id)">
            <td class="check" @click.stop><input v-if="picks" type="checkbox" :checked="selected.has(row.record.id)" @change="toggle(row.record.id)" aria-label="Select"></td>
            <td v-for="column in columns" :key="column.name" :class="{ num: isNumber(column.field) }">
              <field-value :field="column.field" :attrs="column.node.attrs" :value="row.record[column.name]" :record="row.record" :may="may.write" @change="change(row.record, column, $event)"></field-value>
            </td>
          </tr>
        </template>
      </tbody>
      <tfoot v-if="Object.keys(data.sums).length && counted.count">
        <tr>
          <td></td>
          <td v-for="column in columns" :key="column.name" :class="{ num: isNumber(column.field) }" :title="column.sum"><count-up v-if="typeof data.sums[column.name] === 'number'" :value="data.sums[column.name]" :show="(n) => number(n, column)" :digits="digitsOf(column.field)" arrive :place="'sum/' + action.id + '/' + column.name"></count-up></td>
        </tr>
      </tfoot>
    </table>
    <div v-if="!data.loading && counted.count === 0" class="empty in-table">
      <div v-if="action.help && !view.text && !view.filters.length" v-text="helpText"></div>
      <div v-else>{{ t('No records match.') }}</div>
    </div>
  </div>
  <change-many v-if="changing" :model="action.res_model" :fields="fields" :ids="changing" @close="changing = null" @done="load()"></change-many>
</div>
</template>
