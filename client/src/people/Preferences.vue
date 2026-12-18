<script>
// "Preferences", for everyone: the person's own settings (colours, how dates and numbers read,
// their time zone), drawn like the Settings screen from res.users.settings' view.
import { shallowRef, watch } from 'vue'

import { session } from '../server/api.js'
import { loadViews } from '../shared/store.js'

export default {
  name: 'Preferences',
  setup() {
    const screens = shallowRef(null)
    const problem = shallowRef('')
    watch(
      () => session.lang,
      async () => {
        try {
          screens.value = await loadViews('res.users.settings', [[false, 'form']])
        } catch (failure) {
          problem.value = failure.message
        }
      },
      { immediate: true },
    )
    return { screens, problem, session }
  },
}
</script>

<template>
<div v-if="problem" class="empty"><p class="empty-title">{{ problem }}</p></div>
<div v-else-if="!screens" class="empty">{{ t('Cooking...') }}</div>
<settings-view v-else :key="session.lang" model="res.users.settings" :screens="screens" :title="t('Preferences')"></settings-view>
</template>
