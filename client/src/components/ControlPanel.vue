<script>
// The line above every view of an action: its buttons (slot "left"), the search box with its
// filters and grouping, what the view counts (slot "right"), the buttons that switch views, and
// the gear: import and export everywhere, and what the view adds for the records picked in it.
import { computed, ref } from 'vue'

import { session } from '../api.js'
import { theSearch } from '../search.js'
import { t } from '../texts.js'
import { listColumns, offered } from '../views.js'

export default {
  name: 'ControlPanel',
  // picked: the records ticked in the view; acts: [{ label, run }] for them
  props: { crumbs: { type: Array, default: () => [] }, title: String, picked: { type: Array, default: () => [] }, acts: { type: Array, default: () => [] } },
  setup(props) {
    const search = theSearch()
    const names = { list: t('List'), kanban: t('Board'), graph: t('Chart'), pivot: t('Pivot'), calendar: t('Calendar'), gantt: t('Gantt'), activity: t('Activities') }
    const kinds = computed(() => search.kinds.map((kind) => ({ kind, label: names[kind] || kind })))
    const { list, may } = search.screens
    const dialog = ref('') // 'import' or 'export' while it is open
    const what = ref(null) // what is exported: the records picked, or all that the search finds
    const start = list ? listColumns(list, search.fields).map((column) => column.name) : []
    const exportThem = (ids) => {
      what.value = ids ? { ids } : { domain: search.domain(), order: search.view.order || undefined }
      dialog.value = 'export'
    }
    const gear = computed(() => [
      {
        title: props.picked.length ? t('The {0} picked', props.picked.length) : '',
        items: props.picked.length ? [...(session.user.may_export ? [{ label: t('Export'), run: () => exportThem([...props.picked]) }] : []), ...props.acts] : [],
      },
      {
        title: props.picked.length ? t('All of them') : '',
        items: [...(offered(list, may).create ? [{ label: t('Import records'), run: () => (dialog.value = 'import') }] : []), ...(session.user.may_export ? [{ label: t('Export all'), run: () => exportThem(null) }] : [])],
      },
    ])
    const showThem = (ids) => {
      dialog.value = ''
      search.openWithin([['id', 'in', ids]], t('Imported'))
    }
    return { ...search, theKinds: kinds, dialog, what, start, gear, showThem }
  },
}
</script>

<template>
<div class="cp">
  <div class="cp-left">
    <slot name="left"></slot>
    <h1 class="title crumbs"><template v-for="(crumb, at) in crumbs" :key="at"><router-link class="crumb" :to="crumb.to">{{ crumb.label }}</router-link><span class="crumb-sep">/</span></template><span class="crumb-here">{{ title || action.name }}</span></h1>
    <slot name="after"></slot>
  </div>
  <div class="cp-search">
    <div class="searchbox">
      <span v-for="filter in activeFilters" :key="filter.name" class="facet">{{ filter.label }}<button class="tag-x" type="button" :aria-label="t('Delete')" @click="toggleFilter(filter.name)">×</button></span>
      <span v-if="grouping" class="facet group">{{ grouping.label }}<button class="tag-x" type="button" :aria-label="t('Delete')" @click="groupBy('')">×</button></span>
      <span v-if="view.within" class="facet within">{{ view.withinName }}<button class="tag-x" type="button" :aria-label="t('Delete')" @click="leaveWithin">×</button></span>
      <input v-if="parts.textFields.length" class="search" type="search" :placeholder="t('Search...')" v-model="typed.text" @keyup.enter="submit" @search="submit">
      <span v-else class="search"></span>
      <button v-if="parts.filters.length || parts.groups.length" class="search-toggle" type="button" :aria-expanded="typed.panel" :aria-label="t('Filters')" @click="typed.panel = !typed.panel">▾</button>
    </div>
    <template v-if="typed.panel">
      <div class="search-backdrop" @click="typed.panel = false"></div>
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
    <slot name="right"></slot>
    <div v-if="theKinds.length > 1" class="kinds" role="group">
      <button v-for="one in theKinds" :key="one.kind" class="kind" :class="{ on: one.kind === kind }" type="button" :title="one.label" :aria-label="one.label" :aria-pressed="one.kind === kind" @click="switchTo(one.kind)"><view-icon :kind="one.kind"></view-icon></button>
    </div>
    <gear-menu :parts="gear"></gear-menu>
  </div>
  <import-dialog v-if="dialog === 'import'" :model="action.res_model" :name="title || action.name" @close="dialog = ''" @saved="reload" @show="showThem"></import-dialog>
  <export-dialog v-if="dialog === 'export'" :model="action.res_model" :what="what" :count="what.ids ? what.ids.length : null" :start="start" @close="dialog = ''"></export-dialog>
</div>
</template>
