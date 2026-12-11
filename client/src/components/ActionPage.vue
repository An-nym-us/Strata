<script>
// A window action on screen, by the trail in the address: its list, one of its records in its
// form, or a record reached from there through a link (drawn from that model's own form).
// It also makes the breadcrumbs: one for each screen of the trail before the one shown.
import { computed, shallowRef, watch } from 'vue'
import { useRoute } from 'vue-router'

import { session } from '../api.js'
import { loadAction, loadActionViews, loadViews, nameOf } from '../store.js'
import { cutTo, routeOf, shownOf, trailOf } from '../trail.js'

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
          const action = await loadAction(now.action)
          const screens = await loadActionViews(action)
          const on = shownOf(now)
          let shown = null
          if (on) {
            // The action's own record uses the action's views; a linked one its model's form.
            shown = on.model ? { model: on.model, id: on.id, own: false, screens: await loadViews(on.model, [[false, 'form']]) } : { model: action.res_model, id: on.id, own: true, screens }
          }
          if (route.path === path && session.lang === lang) {
            loaded.value = { path, lang, action, screens, shown }
          }
        } catch (failure) {
          loaded.value = null
          problem.value = failure.message
        }
      },
      { immediate: true },
    )

    // The screens before the one shown, each with where it leads: the action's list, then the
    // records the trail went through, by their names.
    const crumbs = computed(() => {
      const now = trail.value
      if (!loaded.value || !now || !now.record) {
        return []
      }
      const out = [{ label: loaded.value.action.name, to: routeOf(cutTo(now, 1), route.query) }]
      if (now.links.length) {
        out.push({ label: nameOf(loaded.value.action.res_model, now.record), to: routeOf(cutTo(now, 2), route.query) })
        now.links.slice(0, -1).forEach((link, at) => out.push({ label: nameOf(link.model, link.id), to: routeOf(cutTo(now, 3 + at), route.query) }))
      }
      return out
    })
    return { loaded, problem, trail, crumbs, route, session }
  },
}
</script>

<template>
<div v-if="problem" class="empty"><p class="empty-title">{{ problem }}</p></div>
<div v-else-if="!loaded" class="empty">{{ t('Loading...') }}</div>
<form-view v-else-if="loaded.shown" :key="'f' + loaded.path + loaded.lang" :model="loaded.shown.model" :screens="loaded.shown.screens"
  :record-id="loaded.shown.id" :action="loaded.shown.own ? loaded.action : null" :trail="trail" :crumbs="crumbs"></form-view>
<list-view v-else :key="'l' + loaded.action.id + loaded.lang" :action="loaded.action" :screens="loaded.screens" :trail="trail"></list-view>
</template>
