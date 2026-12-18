<script>
// The line above every view of an action: its buttons (slot "left"), the search box with its
// filters and grouping, what the view counts (slot "right"), the buttons that switch views, and
// the gear: import and export everywhere, and what the view adds for the records picked in it.
import { computed, ref, watch } from 'vue'

import { session } from '../server/api.js'
import { printing } from '../documents/printing.js'
import { groupableFields } from './conditions.js'
import { forgetSearch, keepSearch, savedFor } from './saved.js'
import { theSearch } from './search.js'
import { attempt, sure } from '../shared/store.js'
import { t } from '../shared/texts.js'
import { listColumns, offered } from '../views/views.js'

export default {
  name: 'ControlPanel',
  // picked: the records ticked in the view; acts: [{ label, run }] for them
  props: { crumbs: { type: Array, default: () => [] }, title: String, picked: { type: Array, default: () => [] }, acts: { type: Array, default: () => [] } },
  setup(props) {
    const search = theSearch()
    const names = { list: t('List'), kanban: t('Board'), graph: t('Chart'), pivot: t('Pivot'), calendar: t('Calendar'), gantt: t('Gantt'), activity: t('Activities') }
    const kinds = computed(() => search.kinds.map((kind) => ({ kind, label: names[kind] || kind })))
    const { list, may, documents, printers } = search.screens
    const dialog = ref('') // 'import', 'export' or 'custom' while it is open
    const toGroupBy = computed(() => groupableFields(search.fields))
    const addFilter = (filter) => {
      dialog.value = ''
      search.typed.panel = false
      search.addCustom(filter)
    }
    const what = ref(null) // what is exported: the records picked, or all that the search finds
    const start = list ? listColumns(list, search.fields).map((column) => column.name) : []
    const exportThem = (ids) => {
      what.value = ids ? { ids } : { domain: search.domain(), order: search.view.order || undefined }
      dialog.value = 'export'
    }
    const gear = computed(() => [
      ...(props.picked.length ? [printing(search.action.res_model, documents, [...props.picked], printers)] : []),
      {
        title: props.picked.length ? t('The {0} picked', props.picked.length) : '',
        items: props.picked.length ? [...(session.user.may_export ? [{ label: t('Export'), run: () => exportThem([...props.picked]) }] : []), ...props.acts] : [],
      },
      {
        title: props.picked.length ? t('All of them') : '',
        items: [...(offered(list, may).create && session.user.may_import ? [{ label: t('Import records'), run: () => (dialog.value = 'import') }] : []), ...(session.user.may_export ? [{ label: t('Export all'), run: () => exportThem(null) }] : [])],
      },
    ])
    const showThem = (ids) => {
      dialog.value = ''
      search.openWithin([['id', 'in', ids]], t('Imported'))
    }
    // The searches kept under a name, asked for when the panel opens; `naming` is the name being typed for this one.
    const saved = ref(null)
    const naming = ref(null)
    const model = search.action.res_model
    const loadSaved = async () => (saved.value = await savedFor(model))
    const sharing = ref(null) // the kept search whose sharing is open
    watch(
      () => search.typed.panel,
      (open) => {
        naming.value = null
        if (open) {
          loadSaved()
        }
      },
    )
    const useSaved = (one) => {
      search.typed.panel = false
      search.useSaved(one)
    }
    const keepIt = async () => {
      const name = (naming.value || '').trim()
      if (name && (await attempt(() => keepSearch(model, name, search.searchedFor(), search.view.group))) !== undefined) {
        naming.value = null
        loadSaved()
      }
    }
    const forgetIt = async (one) => {
      if ((await sure(t('Delete the saved search {0}?', one.name), t('Delete'), true)) && (await attempt(() => forgetSearch(one.id))) !== undefined) {
        loadSaved()
      }
    }
    return { ...search, theKinds: kinds, dialog, what, start, gear, showThem, toGroupBy, addFilter, saved, naming, useSaved, keepIt, forgetIt, sharing }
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
      <span v-for="(filter, at) in customFilters" :key="'u' + at" class="facet custom" :title="filter.words">{{ filter.words }}<button class="tag-x" type="button" :aria-label="t('Delete')" @click="dropCustom(at)">×</button></span>
      <span v-if="grouping" class="facet group">{{ grouping.label }}<button class="tag-x" type="button" :aria-label="t('Delete')" @click="groupBy('')">×</button></span>
      <span v-if="view.within" class="facet within">{{ view.withinName }}<button class="tag-x" type="button" :aria-label="t('Delete')" @click="leaveWithin">×</button></span>
      <input v-if="parts.textFields.length" class="search" type="search" :placeholder="t('Search...')" v-model="typed.text" @keyup.enter="submit" @search="submit">
      <span v-else class="search"></span>
      <button class="search-toggle" type="button" :aria-expanded="typed.panel" :aria-label="t('Filters')" @click="typed.panel = !typed.panel">▾</button>
    </div>
    <template v-if="typed.panel">
      <div class="search-backdrop" @click="typed.panel = false"></div>
      <div class="search-panel">
        <div class="sp-col">
          <div class="sp-title">{{ t('Filters') }}</div>
          <button v-for="filter in parts.filters" :key="filter.name" class="sp-item" :class="{ on: view.filters.includes(filter.name) }" type="button" @click="toggleFilter(filter.name)">{{ filter.label }}</button>
          <button class="sp-item sp-add" type="button" @click="typed.panel = false; dialog = 'custom'">{{ t('Add Custom Filter') }}</button>
        </div>
        <div v-if="saved" class="sp-col">
          <div class="sp-title">{{ t('Saved') }}</div>
          <div v-for="one in saved" :key="one.id" class="sp-saved"><button class="sp-item" type="button" @click="useSaved(one)">{{ one.name }}</button><template v-if="one.own"><button class="sp-share" type="button" :title="t('Share')" :aria-label="t('Share')" @click="typed.panel = false; sharing = one">⇪</button><button class="tag-x" type="button" :aria-label="t('Delete')" @click="forgetIt(one)">×</button></template></div>
          <form v-if="naming !== null" class="sp-name" @submit.prevent="keepIt"><input v-model="naming" class="f-input" :aria-label="t('Name')" :placeholder="t('Name')" v-focus><button class="btn primary" type="submit" :disabled="!naming.trim()">{{ t('Save') }}</button></form>
          <button v-else class="sp-item sp-add sp-save" type="button" @click="naming = ''">{{ t('Save current search') }}</button>
        </div>
        <div v-if="parts.groups.length || toGroupBy.length" class="sp-col">
          <div class="sp-title">{{ t('Group By') }}</div>
          <button v-for="group in parts.groups" :key="group.name" class="sp-item" :class="{ on: view.group === group.name }" type="button" @click="groupBy(view.group === group.name ? '' : group.name)">{{ group.label }}</button>
          <select v-if="toGroupBy.length" class="f-input sp-custom-group" :value="view.group.startsWith('field:') ? view.group : ''" :aria-label="t('Add Custom Group')" @change="groupBy($event.target.value)">
            <option value="">{{ t('Add Custom Group') }}</option>
            <option v-for="field in toGroupBy" :key="field.name" :value="'field:' + field.name">{{ field.label }}</option>
          </select>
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
  <transition name="news"><button v-if="live.state.waiting !== null" class="btn primary news" type="button" @click="live.show()">↑ {{ live.state.waiting ? t('{0} new', live.state.waiting) : t('Show what changed') }}</button></transition>
  <import-dialog v-if="dialog === 'import'" :model="action.res_model" :name="title || action.name" @close="dialog = ''" @saved="reload" @show="showThem"></import-dialog>
  <share-search v-if="sharing" :saved="sharing" @close="sharing = null"></share-search>
  <custom-filter v-if="dialog === 'custom'" :model="action.res_model" @close="dialog = ''" @add="addFilter"></custom-filter>
  <export-dialog v-if="dialog === 'export'" :model="action.res_model" :name="title || action.name" :what="what" :count="what.ids ? what.ids.length : null" :start="start" @close="dialog = ''"></export-dialog>
</div>
</template>
