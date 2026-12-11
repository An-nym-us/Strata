// Where a session starts: every installed app that has a menu, as a grid of
// icons over the whole screen. Typing narrows the grid; Enter opens the first.
import { computed, ref } from 'vue'
import { useRouter } from 'vue-router'

import { menuRoute, state } from '../store.js'

const COLORS = ['#0ea5a4', '#6366f1', '#f59e0b', '#ef4444', '#10b981', '#3b82f6', '#ec4899', '#8b5cf6', '#f97316', '#84cc16']

// An app keeps its colour from one visit to the next: it comes from its name.
const colorOf = (name) => COLORS[[...name].reduce((sum, letter) => sum + letter.codePointAt(0), 0) % COLORS.length]

export const Home = {
  setup() {
    const router = useRouter()
    const typed = ref('')
    const all = computed(() =>
      state.menus.map((menu) => ({ menu, to: menuRoute(menu, menu.id), color: colorOf(menu.name) })).filter((app) => app.to),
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
    return { all, apps, typed, openFirst }
  },
  template: `
    <div v-if="all.length" class="home">
      <input class="home-search" type="search" v-model="typed" :placeholder="t('Search...')" :aria-label="t('Search...')" autofocus @keyup.enter="openFirst">
      <div class="home-grid">
        <router-link v-for="app in apps" :key="app.menu.id" class="home-app" :to="app.to">
          <span class="home-icon" :style="{ background: app.color }">{{ app.menu.name.slice(0, 1) }}</span>
          <span class="home-name">{{ app.menu.name }}</span>
        </router-link>
      </div>
      <p v-if="!apps.length" class="home-none">{{ t('No records match.') }}</p>
    </div>
    <div v-else class="empty">
      <p class="empty-title">{{ t('No app with a menu is installed.') }}</p>
      <p>{{ t('Install one when starting the server:') }}</p>
      <pre>strata serve build/apps --install sale</pre>
    </div>
  `,
}
