<script>
// A model's records as a table, drawn from its list view: search, filters,
// grouping, sorting, and one page at a time. However many records the table
// holds, only the page on screen is asked for.
import { computed, onMounted, reactive, watch } from 'vue'
import { useRoute, useRouter } from 'vue-router'

import { api } from '../api.js'
import { and, or, textSearch } from '../domain.js'
import { digitsOf, formatValue, isMany, isNumber } from '../format.js'
import { staggerOf } from '../motion.js'
import { attempt, nameOf } from '../store.js'
import { t } from '../texts.js'
import { listQuery, listState, routeOf, sameQuery, trailOf, withRecord } from '../trail.js'
import { listColumns, offered, searchParts } from '../views.js'

const GROUP_PAGE = 80 // records shown when a group is opened

export default {
  name: 'ListView',
  props: { action: Object, screens: Object, trail: Object },
  setup(props) {
    const route = useRoute()
    const router = useRouter()
    const fields = props.screens.fields
    const model = props.action.res_model
    const columns = listColumns(props.screens.list, fields)
    const parts = searchParts(props.screens.search, fields)
    if (parts.textFields.length === 0 && fields.name && fields.name.type === 'char' && fields.name.searchable) {
      parts.textFields.push('name')
    }
    const limit = props.action.limit > 0 ? props.action.limit : 80

    // What the list is showing. It lives in the address, so that the browser's back, a
    // breadcrumb and a copied address all find the list as it was left.
    const view = reactive(listState(route.query))
    // Puts it there as a step of its own, so that back leads through each search, filter and
    // page the person went through ('replace' when the address held something that is not there).
    const keep = (how) => {
      const query = listQuery(route.query, view)
      return sameQuery(query, route.query) ? null : router[how](routeOf(withRecord(props.trail, ''), query))
    }
    const data = reactive({ records: [], count: 0, groups: [], sums: {}, loading: true, typed: view.text, panel: false })
    const selected = reactive(new Set())
    const may = offered(props.screens.list, props.screens.may) // what the user may do here and the list offers: no button for the rest

    const domain = () => {
      const chosen = parts.filters.filter((filter) => view.filters.includes(filter.name)).map((filter) => filter.domain)
      return and(props.action.domain || [], or(...chosen), textSearch(view.text, parts.textFields))
    }
    const summed = columns.filter((column) => column.sum && isNumber(column.field))
    const grouping = computed(() => parts.groups.find((group) => group.name === view.group) || null)

    async function load(how = 'push') {
      keep(how)
      data.loading = true
      selected.clear()
      await attempt(async () => {
        const where = domain()
        const names = columns.map((column) => column.name)
        const totals = summed.length ? api.model(model, 'read_group', { domain: where, groupby: [], aggregates: summed.map((column) => `${column.name}:sum`) }) : null
        if (grouping.value) {
          const got = await api.model(model, 'read_group', {
            domain: where,
            groupby: [grouping.value.field],
            aggregates: ['__count', ...summed.map((column) => `${column.name}:sum`)],
          })
          data.groups = got.groups.map((row, index) => ({
            key: index,
            value: Array.isArray(row[0]) ? row[0][0] : row[0],
            label: groupLabel(row[0]),
            count: row[1],
            sums: Object.fromEntries(summed.map((column, at) => [column.name, row[2 + at]])),
            open: false,
            records: [],
          }))
          data.count = data.groups.reduce((sum, group) => sum + group.count, 0)
          data.records = []
        } else {
          const [found, counted] = await Promise.all([
            api.model(model, 'search', { domain: where, fields: names, limit, offset: view.offset, order: view.order || undefined }),
            api.model(model, 'count', { domain: where }),
          ])
          data.records = found.records
          data.count = counted.count
          data.groups = []
          if (found.records.length === 0 && view.offset > 0) {
            view.offset = 0 // the page that was shown no longer exists
            return load('replace')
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

    function groupLabel(key) {
      if (key === null || key === false || key === '') {
        return t('None')
      }
      if (Array.isArray(key)) {
        return key[1] || `#${key[0]}`
      }
      return formatValue(key, fields[grouping.value.field])
    }

    async function toggleGroup(group) {
      group.open = !group.open
      if (group.open && group.records.length === 0) {
        await attempt(async () => {
          const inGroup = [[grouping.value.field, '=', group.value === null ? false : group.value]]
          const found = await api.model(model, 'search', {
            domain: and(domain(), inGroup),
            fields: columns.map((column) => column.name),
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

    const search = () => {
      view.text = data.typed
      view.offset = 0
      load()
    }
    const toggleFilter = (name) => {
      const at = view.filters.indexOf(name)
      if (at < 0) {
        view.filters.push(name)
      } else {
        view.filters.splice(at, 1)
      }
      view.offset = 0
      load()
    }
    const sortable = (column) => column.field.searchable && !isMany(column.field)
    const sortBy = (column) => {
      if (!sortable(column)) {
        return
      }
      view.order = view.order === column.name ? `${column.name} desc` : view.order === `${column.name} desc` ? '' : column.name
      view.offset = 0
      load()
    }
    const sortMark = (column) => (view.order === column.name ? ' ▲' : view.order === `${column.name} desc` ? ' ▼' : '')
    const turn = (by) => {
      view.offset = Math.max(0, view.offset + by * limit)
      load()
    }
    const groupBy = (name) => {
      view.group = name
      view.offset = 0
      load()
    }
    const activeFilters = computed(() => parts.filters.filter((filter) => view.filters.includes(filter.name)))
    const open = (record) => router.push(routeOf(withRecord(props.trail, record), listQuery(route.query, view)))
    // The address changed under the list (the menu clicked again, back to an earlier search): show what it says now.
    watch(
      () => route.fullPath,
      () => {
        const now = trailOf(route)
        const said = listState(route.query)
        if (now && !now.record && now.action === props.trail.action && JSON.stringify(said) !== JSON.stringify(view)) {
          Object.assign(view, said)
          data.typed = view.text
          load()
        }
      },
    )
    const toggle = (id) => (selected.has(id) ? selected.delete(id) : selected.add(id))
    const toggleAll = () => {
      const all = data.records.length > 0 && data.records.every((record) => selected.has(record.id))
      data.records.forEach((record) => (all ? selected.delete(record.id) : selected.add(record.id)))
    }
    const removeSelected = async () => {
      if (!window.confirm(t('Delete {0} record(s)? This cannot be undone.', selected.size))) {
        return
      }
      await attempt(() => api.model(model, 'unlink', { ids: [...selected] }))
      load()
    }
    const isTags = (column) => isMany(column.field) && column.widget === 'many2many_tags'
    const show = (record, column) => {
      const text = formatValue(record[column.name], column.field)
      return column.field.type === 'boolean' ? t(text) : text
    }
    const number = (value, column) => (value === null || value === undefined ? '' : formatValue(value, column.field))

    onMounted(() => load())
    return {
      columns, parts, view, data, selected, may, staggerOf, digitsOf, rows, grouping, limit, nameOf, isNumber,
      activeFilters, search, toggleFilter, sortable, sortBy, sortMark, turn, groupBy, open, toggle, toggleAll, removeSelected, toggleGroup, isTags, show, number,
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
  <div class="cp">
    <div class="cp-left">
      <button v-if="may.create" class="btn primary" @click="open('new')">{{ t('New') }}</button>
      <h1 class="title">{{ action.name }}</h1>
      <button v-if="may.unlink && selected.size" class="btn danger" @click="removeSelected">{{ t('Delete') }} ({{ selected.size }})</button>
    </div>
    <div class="cp-search">
      <div class="searchbox">
        <span v-for="filter in activeFilters" :key="filter.name" class="facet">{{ filter.label }}<button class="tag-x" type="button" :aria-label="t('Delete')" @click="toggleFilter(filter.name)">×</button></span>
        <span v-if="grouping" class="facet group">{{ grouping.label }}<button class="tag-x" type="button" :aria-label="t('Delete')" @click="groupBy('')">×</button></span>
        <input v-if="parts.textFields.length" class="search" type="search" :placeholder="t('Search...')" v-model="data.typed" @keyup.enter="search" @search="search">
        <span v-else class="search"></span>
        <button v-if="parts.filters.length || parts.groups.length" class="search-toggle" type="button" :aria-expanded="data.panel" :aria-label="t('Filters')" @click="data.panel = !data.panel">▾</button>
      </div>
      <template v-if="data.panel">
        <div class="search-backdrop" @click="data.panel = false"></div>
        <div class="search-panel">
          <div v-if="parts.filters.length" class="sp-col">
            <div class="sp-title">{{ t('Filters') }}</div>
            <button v-for="filter in parts.filters" :key="filter.name" class="sp-item" :class="{ on: view.filters.includes(filter.name) }" type="button" @click="toggleFilter(filter.name)">{{ filter.label }}</button>
          </div>
          <div v-if="parts.groups.length" class="sp-col">
            <div class="sp-title">{{ t('Group By') }}</div>
            <button v-for="group in parts.groups" :key="group.name" class="sp-item" :class="{ on: view.group === group.name }" type="button" @click="groupBy(view.group === group.name ? '' : group.name)">{{ group.label }}</button>
          </div>
        </div>
      </template>
    </div>
    <div class="cp-right">
      <span v-if="!grouping" class="pager">
        <span class="pager-text">{{ data.count ? view.offset + 1 : 0 }}-{{ view.offset + data.records.length }} / <count-up :value="data.count" :show="(n) => n.toLocaleString()" arrive :place="'count/' + action.id"></count-up></span>
        <button class="btn icon" :disabled="view.offset === 0" @click="turn(-1)" aria-label="Previous page">‹</button>
        <button class="btn icon" :disabled="view.offset + data.records.length >= data.count" @click="turn(1)" aria-label="Next page">›</button>
      </span>
      <span v-else class="pager"><span class="pager-text"><count-up :value="data.count" :show="(n) => n.toLocaleString()" arrive :place="'count/' + action.id"></count-up></span></span>
    </div>
  </div>
  <div class="sheet-table">
    <table class="grid">
      <thead>
        <tr>
          <th class="check"><input v-if="may.unlink && !grouping" type="checkbox" :checked="data.records.length > 0 && data.records.every((record) => selected.has(record.id))" @change="toggleAll" aria-label="Select all"></th>
          <th v-for="column in columns" :key="column.name" :class="{ num: isNumber(column.field), sortable: sortable(column) }" @click="sortBy(column)">{{ column.label }}{{ sortMark(column) }}</th>
        </tr>
      </thead>
      <tbody>
        <template v-for="(row, at) in rows" :key="row.key">
          <tr v-if="row.kind === 'group'" class="group-row" :style="{ '--i': staggerOf(at) }" @click="toggleGroup(row.group)">
            <td class="check">{{ row.group.open ? '▾' : '▸' }}</td>
            <td v-for="(column, at) in columns" :key="column.name" :class="{ num: isNumber(column.field) && at > 0 }">
              <template v-if="at === 0">{{ row.group.label }} <span class="muted">({{ row.group.count.toLocaleString() }})</span></template>
              <template v-else-if="column.name in row.group.sums">{{ number(row.group.sums[column.name], column) }}</template>
            </td>
          </tr>
          <tr v-else-if="row.kind === 'more'" class="more-row">
            <td></td><td :colspan="columns.length" class="muted">{{ t('the first {0} of {1}', row.group.records.length, row.group.count.toLocaleString()) }}</td>
          </tr>
          <tr v-else class="record-row" :class="{ picked: selected.has(row.record.id) }" :style="{ '--i': staggerOf(at) }" @click="open(row.record.id)">
            <td class="check" @click.stop><input v-if="may.unlink" type="checkbox" :checked="selected.has(row.record.id)" @change="toggle(row.record.id)" aria-label="Select"></td>
            <td v-for="column in columns" :key="column.name" :class="{ num: isNumber(column.field) }">
              <template v-if="isTags(column)"><span v-for="id in row.record[column.name] || []" :key="id" class="tag">{{ nameOf(column.field.model, id) }}</span></template>
              <template v-else>{{ show(row.record, column) }}</template>
            </td>
          </tr>
        </template>
      </tbody>
      <tfoot v-if="Object.keys(data.sums).length && data.count">
        <tr>
          <td></td>
          <td v-for="column in columns" :key="column.name" :class="{ num: isNumber(column.field) }" :title="column.sum"><count-up v-if="typeof data.sums[column.name] === 'number'" :value="data.sums[column.name]" :show="(n) => number(n, column)" :digits="digitsOf(column.field)" arrive :place="'sum/' + action.id + '/' + column.name"></count-up></td>
        </tr>
      </tfoot>
    </table>
    <div v-if="!data.loading && data.count === 0" class="empty in-table">
      <div v-if="action.help && !view.text && !view.filters.length" v-text="helpText"></div>
      <div v-else>{{ t('No records match.') }}</div>
    </div>
  </div>
</div>
</template>
