// The frame around every screen: the bar with the current app's menu, the
// language, and the message bar.
import { computed, onMounted, ref } from 'vue'
import { useRoute } from 'vue-router'

import { session } from '../api.js'
import { menuRoute, setLanguage, setTheme, start, state } from '../store.js'

export const App = {
  setup() {
    const route = useRoute()
    const problem = ref('')
    const root = computed(() => state.menus.find((menu) => String(menu.id) === String(route.query.m)) || null)
    const isCurrent = (menu) => {
      const target = menuRoute(menu, root.value.id)
      return Boolean(target) && String(target.params.action) === String(route.params.action)
    }
    onMounted(async () => {
      try {
        await start()
      } catch (failure) {
        problem.value = failure.message
      }
    })
    const chooseLanguage = async (event) => {
      try {
        await setLanguage(event.target.value)
      } catch (failure) {
        problem.value = failure.message
      }
    }
    const onHome = computed(() => route.name === 'home')
    const switchTheme = () => setTheme(session.theme === 'dark' ? 'light' : 'dark')
    return { state, session, root, problem, onHome, isCurrent, chooseLanguage, switchTheme, menuRoute }
  },
  template: `
    <div class="shell" :class="{ 'on-home': onHome }">
      <header class="bar">
        <router-link class="bar-apps" :to="{ name: 'home' }" :title="t('Apps')" :aria-label="t('Apps')">
          <svg viewBox="0 0 18 18" width="18" height="18" aria-hidden="true"><g fill="currentColor">
            <rect x="1" y="1" width="4" height="4" rx="1"/><rect x="7" y="1" width="4" height="4" rx="1"/><rect x="13" y="1" width="4" height="4" rx="1"/>
            <rect x="1" y="7" width="4" height="4" rx="1"/><rect x="7" y="7" width="4" height="4" rx="1"/><rect x="13" y="7" width="4" height="4" rx="1"/>
            <rect x="1" y="13" width="4" height="4" rx="1"/><rect x="7" y="13" width="4" height="4" rx="1"/><rect x="13" y="13" width="4" height="4" rx="1"/>
          </g></svg>
        </router-link>
        <span v-if="!root" class="brand"><span class="brand-mark"></span>Strata</span>
        <nav v-if="root" class="bar-menu">
          <span class="bar-app">{{ root.name }}</span>
          <template v-for="menu in root.children" :key="menu.id">
            <div v-if="menu.children.length" class="bar-drop">
              <span class="bar-link">{{ menu.name }} ▾</span>
              <div class="bar-drop-list">
                <template v-for="child in menu.children" :key="child.id">
                  <router-link v-if="menuRoute(child, root.id)" class="bar-drop-item" :to="menuRoute(child, root.id)">{{ child.name }}</router-link>
                </template>
              </div>
            </div>
            <router-link v-else-if="menuRoute(menu, root.id)" class="bar-link" :class="{ on: isCurrent(menu) }" :to="menuRoute(menu, root.id)">{{ menu.name }}</router-link>
          </template>
        </nav>
        <span class="bar-space"></span>
        <button class="bar-theme" type="button" :title="session.theme === 'dark' ? t('Switch to light') : t('Switch to dark')" :aria-label="session.theme === 'dark' ? t('Switch to light') : t('Switch to dark')" @click="switchTheme">{{ session.theme === 'dark' ? '☀' : '☾' }}</button>
        <label v-if="state.languages.length" class="bar-lang">
          <span class="sr">{{ t('Language') }}</span>
          <select :value="session.lang" @change="chooseLanguage">
            <option value="">en</option>
            <option v-for="lang in state.languages" :key="lang" :value="lang">{{ lang }}</option>
          </select>
        </label>
      </header>
      <div v-if="state.message" class="message" :class="state.message.kind" role="status" @click="state.message = null">{{ state.message.text }}</div>
      <main class="page">
        <div v-if="problem" class="empty"><p class="empty-title">{{ problem }}</p></div>
        <div v-else-if="!state.ready" class="empty">{{ t('Loading...') }}</div>
        <router-view v-else></router-view>
      </main>
    </div>
  `,
}
