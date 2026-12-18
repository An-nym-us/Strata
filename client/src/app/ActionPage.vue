<script>
// A window action on screen, by the trail in the address: its records in one of the views it
// offers (a list, a board, a chart ...), one of them in its form, or a record reached from there through a link (drawn from that model's own form).
// It also makes the breadcrumbs: one for each screen of the trail before the one shown.
import { computed, shallowRef, watch } from 'vue'
import { useRoute } from 'vue-router'

import { session } from '../server/api.js'
import { bindAction, loadAction, loadActionViews, loadViews, nameOf } from '../shared/store.js'
import { activeOf, depthOfTrail, shownOf, trailOf, wayBack } from '../shared/trail.js'

export default {
  name: 'ActionPage',
  setup() {
    const route = useRoute()
    // What is on screen, and the language its views were read in: a screen is drawn anew only
    // once the views in a newly chosen language have arrived.
    const loaded = shallowRef(null) // { path, lang, action, screens, shown: null | { model, id, screens, own } }
    const problem = shallowRef('')
    const trail = computed(() => trailOf(route))

    watch(
      () => [route.path, session.lang],
      async ([path, lang]) => {
        const now = trailOf(route)
        if (!now) {
          return
        }
        problem.value = ''
        try {
          const action = bindAction(await loadAction(now.action), activeOf(now.from))
          // The actions of the screens above, for their names in the breadcrumbs.
          const above = []
          for (let at = now.from; at; at = at.from) {
            above.unshift({ trail: at, action: await loadAction(at.action) })
          }
          const screens = await loadActionViews(action)
          const on = shownOf(now)
          let shown = null
          if (on && !(configures(screens) && on.model === '')) {
            // The action's own record uses the action's views; a linked one its model's form.
            shown = on.model ? { model: on.model, id: on.id, own: false, screens: await loadViews(on.model, [[false, 'form']]) } : { model: action.res_model, id: on.id, own: true, screens }
          }
          if (route.path === path && session.lang === lang) {
            loaded.value = { path, lang, action, screens, shown, above }
          }
        } catch (failure) {
          loaded.value = null
          problem.value = failure.message
        }
      },
      { immediate: true },
    )

    // A settings model's action has no list and no records: its form is the Settings screen.
    const configures = (screens) => Boolean(screens.form && String(screens.form.attrs.class || '').split(' ').includes('oe_form_configuration'))
    const isSettings = computed(() => Boolean(loaded.value) && configures(loaded.value.screens))

    // The screens before the one shown, each with where it leads: the action's list, then the
    // records the trail went through, by their names.
    const crumbs = computed(() => {
      const now = trail.value
      if (!loaded.value || !now) {
        return []
      }
      const out = []
      let depth = 0
      // `label` null: a screen no one opens by itself (the record the settings stand on).
      const add = (label) => {
        depth += 1
        if (label !== null && depth < depthOfTrail(now)) {
          out.push({ label, to: wayBack(now, depth, route.query) })
        }
      }
      const walk = (segment, action) => {
        add(action.name)
        if (segment.record && segment.record !== 'new') {
          add(isSettings.value && !segment.above ? null : nameOf(action.res_model, segment.record))
          segment.links.forEach((link) => add(nameOf(link.model, link.id)))
        }
      }
      loaded.value.above.forEach((one) => walk({ ...one.trail, above: true }, one.action))
      walk({ ...now, from: null }, loaded.value.action)
      return out
    })
    const VIEWS = { list: 'list-view', kanban: 'kanban-view', calendar: 'calendar-view', gantt: 'gantt-view', graph: 'graph-view', pivot: 'pivot-view', activity: 'activity-view' }
    const kind = computed(() => {
      const kinds = loaded.value ? loaded.value.action.kinds : []
      const behind = route.query.v === 'list' && route.query.d // what a bar of a chart stands for
      return kinds.includes(route.query.v) || behind ? route.query.v : kinds[0] || 'list'
    })
    return { loaded, problem, trail, crumbs, isSettings, route, session, kind, VIEWS }
  },
}
</script>

<template>
<div v-if="problem" class="empty"><p class="empty-title">{{ problem }}</p></div>
<div v-else-if="!loaded" class="empty">{{ t('Cooking...') }}</div>
<form-view v-else-if="loaded.shown" :key="'f' + loaded.path + loaded.lang" :model="loaded.shown.model" :screens="loaded.shown.screens"
  :record-id="loaded.shown.id" :action="loaded.shown.own ? loaded.action : null" :trail="trail" :crumbs="crumbs"></form-view>
<settings-view v-else-if="isSettings" :key="'s' + loaded.action.id + loaded.lang" :model="loaded.action.res_model" :screens="loaded.screens" :title="loaded.action.name" :trail="trail"></settings-view>
<component v-else :is="VIEWS[kind]" :key="kind + loaded.action.id + '/' + loaded.action.active + loaded.lang" :kind="kind" :action="loaded.action" :screens="loaded.screens" :trail="trail" :crumbs="crumbs"></component>
</template>
