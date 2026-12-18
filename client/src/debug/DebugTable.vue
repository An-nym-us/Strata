<script>
// A table of facts: text, code, yes/no and number columns, a search over all of them and a head that sorts up,
// down and back to the order given. It draws only the columns and rows it is given and asks the server nothing.
import { computed, ref } from 'vue'

import { rowsToDraw, shownRows } from './debug-tables.js'
import { t } from '../shared/texts.js'

export default {
  name: 'DebugTable',
  props: { columns: { type: Array, default: () => [] }, rows: { type: Array, default: () => [] } },
  setup(props) {
    const search = ref('')
    const sort = ref({ name: '', direction: '' })
    const showAll = ref(false)
    const shown = computed(() => shownRows(props.columns, props.rows, search.value, sort.value))
    const visible = computed(() => rowsToDraw(shown.value, showAll.value))
    const hidden = computed(() => shown.value.length > visible.value.length)

    const sortBy = (column) => {
      if (sort.value.name !== column.name || !sort.value.direction) {
        sort.value = { name: column.name, direction: 'up' }
      } else if (sort.value.direction === 'up') {
        sort.value = { name: column.name, direction: 'down' }
      } else {
        sort.value = { name: '', direction: '' }
      }
    }

    const sortMark = (column) => {
      if (sort.value.name !== column.name || !sort.value.direction) {
        return ''
      }
      return sort.value.direction === 'up' ? '▲' : '▼'
    }

    const sortState = (column) => {
      if (sort.value.name !== column.name || !sort.value.direction) {
        return 'none'
      }
      return sort.value.direction === 'up' ? 'ascending' : 'descending'
    }

    const typed = (event) => {
      search.value = event.target.value
    }

    const showEverything = () => {
      showAll.value = true
    }

    const cellText = (value) => (value === null || value === undefined ? '' : String(value))
    const yesText = (value) => (cellText(value) === '' ? '' : value ? t('Yes') : t('No'))
    return { t, search, sort, shown, hidden, visible, sortBy, sortMark, sortState, typed, showEverything, cellText, yesText }
  },
}
</script>

<template>
  <div class="debug-table">
    <input class="f-input debug-search" type="search" :value="search" :placeholder="t('Search...')" :aria-label="t('Search...')" @input="typed">
    <div class="sheet-table">
      <table class="grid debug-grid">
        <thead>
          <tr>
            <th v-for="column in columns" :key="column.name" :class="{ num: column.kind === 'number' }" :aria-sort="sortState(column)">
              <button class="debug-sort" type="button" :title="t('Sort by {0}', column.label)" @click="sortBy(column)">{{ column.label }}<span v-if="sortMark(column)" class="debug-mark" aria-hidden="true">{{ sortMark(column) }}</span></button>
            </th>
          </tr>
        </thead>
        <tbody>
          <tr v-for="(row, at) in visible" :key="at">
            <td v-for="column in columns" :key="column.name" :class="{ num: column.kind === 'number' }">
              <code v-if="column.kind === 'code'">{{ cellText(row[column.name]) }}</code>
              <span v-else-if="column.kind === 'yes'" class="debug-yes" :class="{ no: !row[column.name] }">{{ yesText(row[column.name]) }}</span>
              <template v-else>{{ cellText(row[column.name]) }}</template>
            </td>
          </tr>
        </tbody>
      </table>
    </div>
    <button v-if="hidden" class="btn quiet debug-more" type="button" @click="showEverything">{{ t('Show all {0}', shown.length) }}</button>
  </div>
</template>

<style>
.debug-table { display: flex; flex-direction: column; gap: 8px; }
.debug-search { max-width: 280px; }
.debug-table .debug-grid th { padding: 0; }
.debug-sort { display: flex; align-items: center; gap: 4px; width: 100%; padding: 9px 10px; border: 0; background: none; color: inherit; font: inherit; text-align: left; cursor: pointer; }
.debug-sort:hover { background: var(--hover); }
.debug-grid th.num .debug-sort { justify-content: flex-end; text-align: right; }
.debug-mark { color: var(--accent); font-size: 10px; }
.debug-grid code { font-family: ui-monospace, SFMono-Regular, Consolas, monospace; font-size: 12px; }
.debug-yes { color: var(--accent); font-weight: 600; }
.debug-yes.no { color: var(--ink-soft); font-weight: 400; }
.debug-more { align-self: flex-start; }
</style>
