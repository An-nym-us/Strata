// What every view of an action shares: the search box, the filters, the grouping, and which view
// is open. All of it lives in the address, so the browser's back, a breadcrumb and a copied
// address find the records as they were left, in whichever view.
import { computed, inject, provide, reactive, watch } from 'vue'
import { useRoute, useRouter } from 'vue-router'

import { and, dated, or, textSearch } from './domain.js'
import { state } from './store.js'
import { listOf, listQuery, listState, newWith, openedFor, routeOf, sameQuery, trailOf, withRecord } from './trail.js'
import { searchParts } from './views.js'

const NOTHING = '-' // in the address: the person took the filters away that the action starts with

// Called once by a view's component, with its props ({ action, screens, trail, kind }) and what
// reads its records again (`load`). What it gives is also what <control-panel> inside it draws.
export function useSearch(props, load) {
  const route = useRoute()
  const router = useRouter()
  const { action, screens } = props
  const fields = screens.fields
  const parts = searchParts(screens.search, fields, action.names)
  if (parts.textFields.length === 0 && fields.name && fields.name.type === 'char' && fields.name.searchable) {
    parts.textFields.push('name')
  }
  // What the action starts with: {'search_default_mine': 1} in its context, as in Odoo.
  const starts = Object.entries(action.context || {}).filter(([key, value]) => key.startsWith('search_default_') && value).map(([key]) => key.slice(15))
  const startFilters = parts.filters.filter((filter) => starts.includes(filter.name)).map((filter) => filter.name)
  const startGroup = (parts.groups.find((group) => starts.includes(group.name)) || { name: '' }).name
  const read = (query) => {
    const said = listState(query)
    const untouched = !said.filters.length && !said.text && !said.group
    if (untouched) {
      return { ...said, filters: [...startFilters], group: startGroup }
    }
    return { ...said, filters: said.filters.filter((name) => name !== NOTHING) }
  }
  const view = reactive(read(route.query))
  const written = (shown = view) => {
    const bare = !shown.filters.length && !shown.text && !shown.group && (startFilters.length || startGroup)
    return listQuery(route.query, bare ? { ...shown, filters: [NOTHING] } : shown)
  }
  // Puts it in the address as a step of its own, so that back leads through each search, filter
  // and page ('replace' when the address held something that is not there).
  const keep = (how = 'push') => {
    const query = written()
    return sameQuery(query, route.query) ? null : router[how](routeOf(withRecord(props.trail, ''), query))
  }
  const typed = reactive({ text: view.text, panel: false })

  // The part of a chart or a pivot table that was opened. An address that was typed wrong says nothing.
  const within = computed(() => {
    try {
      const said = JSON.parse(view.within || '[]')
      return Array.isArray(said) ? said : []
    } catch {
      return []
    }
  })
  const activeFilters = computed(() => parts.filters.filter((filter) => view.filters.includes(filter.name)))
  const domain = () => {
    const sets = new Map()
    for (const filter of activeFilters.value) {
      sets.set(filter.set, [...(sets.get(filter.set) || []), filter.domain])
    }
    const chosen = [...sets.values()].map((domains) => or(...domains))
    return dated(and(action.domain || [], ...chosen, textSearch(view.text, parts.textFields), within.value), fields)
  }
  const grouping = computed(() => parts.groups.find((group) => group.name === view.group) || null)
  const changed = () => {
    view.offset = 0
    keep()
    load()
  }
  const toggleFilter = (name) => {
    const at = view.filters.indexOf(name)
    if (at < 0) {
      view.filters.push(name)
    } else {
      view.filters.splice(at, 1)
    }
    changed()
  }
  const groupBy = (name) => {
    view.group = name
    changed()
  }
  const submit = () => {
    if (view.text !== typed.text) {
      view.text = typed.text
      changed()
    }
  }
  // The other views of the action, opened on the same records.
  const switchTo = (kind) => {
    if (kind === props.kind) {
      return
    }
    view.kind = kind
    view.offset = 0
    keep()
  }
  // A list of the records behind a bar or a cell: these conditions are added to what is asked for already.
  const openWithin = (domain, name) => {
    const behind = { within: JSON.stringify(and(within.value, domain)), withinName: [view.withinName, name].filter(Boolean).join(' / ') }
    return router.push(routeOf(withRecord(props.trail, ''), written({ ...view, ...behind, kind: 'list', group: '', offset: 0 })))
  }
  const leaveWithin = () => {
    view.within = ''
    view.withinName = ''
    changed()
  }
  // `around`: the ids of the records the view shows, in its order, for the form's "previous" and "next".
  const open = (record, around = []) => {
    state.around = { list: listOf(props.trail), ids: around }
    return router.push(routeOf(withRecord(props.trail, record), written()))
  }
  // A new record that starts with these values: the day pressed on a calendar, the column of a board.
  const openNew = (values) => router.push(newWith(props.trail, values, written()))
  const openAction = (id, target) => router.push(openedFor(props.trail, id, target, written()))

  // The address changed under the view (the menu clicked again, back to an earlier search): show what it says now.
  watch(
    () => route.fullPath,
    () => {
      const now = trailOf(route)
      const said = read(route.query)
      if (now && !now.record && now.action === props.trail.action && (said.kind || action.kinds[0]) === props.kind && JSON.stringify(said) !== JSON.stringify(view)) {
        Object.assign(view, said)
        typed.text = view.text
        load()
      }
    },
  )
  const search = { action, screens, fields, parts, view, typed, reload: load, kinds: action.kinds, kind: props.kind, keep, domain, grouping, activeFilters, toggleFilter, groupBy, submit, switchTo, open, openNew, openAction, openWithin, leaveWithin }
  provide('search', search)
  return search
}

// For <control-panel>: the search of the view it stands in.
export const theSearch = () => inject('search')
