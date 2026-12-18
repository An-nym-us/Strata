// What every view of an action shares: the search box, the filters, the grouping, and which view
// is open. All of it lives in the address, so the browser's back, a breadcrumb and a copied
// address find the records as they were left, in whichever view.
import { computed, inject, provide, reactive, watch } from 'vue'
import { useRoute, useRouter } from 'vue-router'

import { and, dated, or, textSearch } from '../shared/domain.js'
import { useLive } from '../server/live.js'
import { state } from '../shared/store.js'
import { listOf, listQuery, listState, newWith, openedFor, routeOf, sameAddress, sameQuery, trailOf, withRecord } from '../shared/trail.js'
import { searchParts } from '../views/views.js'
import { customGrouping } from './conditions.js'

const NOTHING = '-' // in the address: the person took the filters away that the action starts with

// Called once by a view's component, with its props ({ action, screens, trail, kind }) and what
// reads its records again (`load`; `load(true)`: quietly, where the screen stands). It asks with `live.ask` and follows what others
// save by that alone; `following` are useLive's options (live.js). What it gives is also what <control-panel> inside it draws.
export function useSearch(props, load, following) {
  const live = useLive(load, following)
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
  // Not once the person has gone on to a record or another action: a view that is still there a moment longer, or a
  // timer of it, never takes them back. Nor while the address has changed and the router has not taken it in yet: a
  // replace then cancels where they were going (the scroll timer of a list did, in the screen walk).
  const keep = (how = 'push') => {
    const now = trailOf(route)
    const going = !sameAddress(window.location.hash.slice(1), router.currentRoute.value.fullPath)
    if (!now || now.record || now.action !== props.trail.action || going) {
      return null
    }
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
  // The custom filters added (conditions.js): [{ domain, words }]. An address that was typed wrong says nothing.
  const customFilters = computed(() => {
    try {
      const said = JSON.parse(view.custom || '[]')
      return Array.isArray(said) ? said.filter((one) => one && Array.isArray(one.domain) && typeof one.words === 'string') : []
    } catch {
      return []
    }
  })
  const addCustom = (filter) => useSaved({ domain: filter.domain, name: filter.words })
  const dropCustom = (at) => {
    const left = customFilters.value.filter((_, index) => index !== at)
    view.custom = left.length ? JSON.stringify(left) : ''
    changed()
  }
  // What the person searches for: the filters, the custom ones and the words typed; not the action's own conditions.
  const searchedFor = () => {
    const sets = new Map()
    for (const filter of activeFilters.value) {
      sets.set(filter.set, [...(sets.get(filter.set) || []), filter.domain])
    }
    const chosen = [...sets.values()].map((domains) => or(...domains))
    return and(...chosen, ...customFilters.value.map((one) => one.domain), textSearch(view.text, parts.textFields))
  }
  const domain = () => dated(and(action.domain || [], searchedFor(), within.value), fields)
  // A search kept under a name (saved.js): its conditions as a custom filter, with its grouping.
  const useSaved = (saved) => {
    view.custom = JSON.stringify([...customFilters.value, { domain: saved.domain, words: saved.name }])
    view.group = saved.group || view.group
    changed()
  }
  // A grouping of the view, or one the person chose from the fields ('field:partner_id'): a date by its month.
  const grouping = computed(() => parts.groups.find((group) => group.name === view.group) || customGrouping(view.group, fields))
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

  // The address changed under the view (the menu clicked again, back to an earlier search): show what it says now. Not when
  // it leads to another action: this view is still there while that one's comes, nor when it says what the view would write
  // itself (the place a list was scrolled to, written by keep).
  const shownAction = props.trail.action
  watch(
    () => route.fullPath,
    () => {
      const now = trailOf(route)
      const said = read(route.query)
      if (now && !now.record && now.action === shownAction && (said.kind || action.kinds[0]) === props.kind && !sameQuery(written(), route.query)) {
        Object.assign(view, said)
        typed.text = view.text
        load()
      }
    },
  )
  const search = { live, action, screens, fields, parts, view, typed, reload: () => load(), kinds: action.kinds, kind: props.kind, keep, domain, searchedFor, grouping, activeFilters, customFilters, addCustom, useSaved, dropCustom, toggleFilter, groupBy, submit, switchTo, open, openNew, openAction, openWithin, leaveWithin }
  provide('search', search)
  return search
}

// For <control-panel>: the search of the view it stands in.
export const theSearch = () => inject('search')
