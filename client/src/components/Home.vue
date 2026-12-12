<script>
// Where a session starts: every app the server sent a menu of (those that are
// this user's), as a grid of icons over the whole screen. Typing narrows the
// grid; Enter opens the first.
import { computed, ref } from 'vue'
import { useRouter } from 'vue-router'

import { session } from '../api.js'
import { colorOf } from '../appicon.js'
import { staggerOf } from '../motion.js'
import { menuRoute, state } from '../store.js'
import { t } from '../texts.js'

export default {
  name: 'Home',
  setup() {
    const router = useRouter()
    const typed = ref('')
    const all = computed(() =>
      [
        ...state.menus.map((menu) => ({ menu, to: menuRoute(menu, menu.id), color: colorOf(menu.name) })).filter((app) => app.to),
        // For who administers the database: which apps there are (Apps.vue).
        ...(session.user && session.user.is_admin ? [{ menu: { id: 'apps', name: t('Apps') }, to: { name: 'apps' }, color: colorOf('Apps') }] : []),
      ],
    )
    const apps = computed(() => {
      const wanted = typed.value.trim().toLowerCase()
      return wanted ? all.value.filter((app) => app.menu.name.toLowerCase().includes(wanted)) : all.value
    })
    const openFirst = () => {
      if (apps.value.length) {
        router.push(apps.value[0].to)
      }
    }
    return { all, apps, typed, openFirst, staggerOf }
  },
}
</script>

<template>
<div v-if="all.length" class="home">
  <input class="home-search" type="search" v-model="typed" :placeholder="t('Search...')" :aria-label="t('Search...')" v-focus @keyup.enter="openFirst">
  <div class="home-grid">
    <router-link v-for="(app, at) in apps" :key="app.menu.id" class="home-app" :style="{ '--i': staggerOf(at, 45) }" :to="app.to">
      <span class="home-icon" :style="{ background: app.color }">{{ app.menu.name.slice(0, 1) }}</span>
      <span class="home-name">{{ app.menu.name }}</span>
    </router-link>
  </div>
  <p v-if="!apps.length" class="home-none">{{ t('No records match.') }}</p>
</div>
<div v-else class="empty">
  <p class="empty-title">{{ t('There is nothing here for you yet.') }}</p>
</div>
</template>
