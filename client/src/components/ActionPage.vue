<script>
// A window action on screen: its list, or one record in its form.
import { computed, shallowRef, watch } from 'vue'
import { useRoute } from 'vue-router'

import { session } from '../api.js'
import { loadAction, loadActionViews } from '../store.js'

export default {
  name: 'ActionPage',
  setup() {
    const route = useRoute()
    const loaded = shallowRef(null) // { action, screens }
    const problem = shallowRef('')
    const record = computed(() => route.params.record || '')

    watch(
      () => [route.params.action, session.lang],
      async ([actionId]) => {
        if (!actionId) {
          return
        }
        loaded.value = null
        problem.value = ''
        try {
          const action = await loadAction(Number(actionId))
          const screens = await loadActionViews(action)
          if (String(route.params.action) === String(actionId)) {
            loaded.value = { action, screens }
          }
        } catch (failure) {
          problem.value = failure.message
        }
      },
      { immediate: true },
    )
    return { loaded, problem, record, session }
  },
}
</script>

<template>
<div v-if="problem" class="empty"><p class="empty-title">{{ problem }}</p></div>
<div v-else-if="!loaded" class="empty">{{ t('Loading...') }}</div>
<form-view v-else-if="record" :key="'f' + loaded.action.id + '/' + record + session.lang"
  :action="loaded.action" :screens="loaded.screens" :record-id="record === 'new' ? 0 : Number(record)"></form-view>
<list-view v-else :key="'l' + loaded.action.id + session.lang" :action="loaded.action" :screens="loaded.screens"></list-view>
</template>
