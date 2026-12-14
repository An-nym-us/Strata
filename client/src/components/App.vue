<script>
// The frame around every screen: the bar with the current app's menu, the
// language, who is logged in, and the message bar. Before anyone is logged in,
// or while the server wants a new password or two-factor login set up, its place is taken by those screens.
import { computed, onMounted, ref } from 'vue'
import { useRoute, useRouter } from 'vue-router'

import { session } from '../api.js'
import { answer, attempt, begin, chooseTheme, logOut, menuRoute, setLanguage, state } from '../store.js'
import BarNotices from './BarNotices.vue'
import CompanyPicker from './CompanyPicker.vue'
import Login from './Login.vue'
import Password from './Password.vue'
import TwoFactorFirst from './TwoFactorFirst.vue'

export default {
  name: 'App',
  components: { BarNotices, CompanyPicker, Login, Password, TwoFactorFirst },
  setup() {
    const route = useRoute()
    const router = useRouter()
    const problem = ref('')
    const root = computed(() => state.menus.find((menu) => String(menu.id) === String(route.query.m)) || null)
    const isCurrent = (menu) => {
      const target = menuRoute(menu, root.value.id)
      return Boolean(target) && String(target.params.action) === String(route.params.action)
    }
    onMounted(async () => {
      try {
        await begin()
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
    const switchTheme = () => chooseTheme(session.theme === 'dark' ? 'light' : 'dark')
    const screen = computed(() => {
      if (session.asked && !session.user) {
        return 'login'
      }
      if (session.user && (session.user.must_change_password || session.changing)) {
        return 'password'
      }
      return session.user && session.user.must_set_up_two_factor ? 'twofactor' : 'shell'
    })
    // Whoever logs in next starts at the home screen, not where this user was.
    const leave = () =>
      attempt(async () => {
        await logOut()
        await router.push({ name: 'home' })
      })
    const account = () => router.push({ name: 'account' })
    const preferences = () => router.push({ name: 'preferences' })
    return { state, session, root, problem, onHome, screen, isCurrent, chooseLanguage, switchTheme, leave, account, preferences, menuRoute, answer }
  },
}
</script>

<template>
<div v-if="screen !== 'shell'" class="shell on-home entry-page">
  <Login v-if="screen === 'login'" />
  <Password v-else-if="screen === 'password'" />
  <TwoFactorFirst v-else />
</div>
<div v-else class="shell" :class="{ 'on-home': onHome }">
  <div v-if="session.pending" class="bar-progress" aria-hidden="true"></div>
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
    <bar-notices v-if="state.inbox && state.ready"></bar-notices>
    <company-picker v-if="session.user && session.user.multi_company && (session.user.companies || []).length > 1"></company-picker>
    <button class="bar-theme" type="button" :title="session.theme === 'dark' ? t('Switch to light') : t('Switch to dark')" :aria-label="session.theme === 'dark' ? t('Switch to light') : t('Switch to dark')" @click="switchTheme">{{ session.theme === 'dark' ? '☀' : '☾' }}</button>
    <label v-if="state.languages.length" class="bar-lang">
      <span class="sr">{{ t('Language') }}</span>
      <select :value="session.lang" @change="chooseLanguage">
        <option value="">en</option>
        <option v-for="lang in state.languages" :key="lang" :value="lang">{{ lang }}</option>
      </select>
    </label>
    <div v-if="session.user" class="bar-drop bar-user">
      <button class="bar-link" type="button">{{ session.user.name }} ▾</button>
      <div class="bar-drop-list">
        <button class="bar-drop-item" type="button" @click="preferences">{{ t('Preferences') }}</button>
        <button class="bar-drop-item" type="button" @click="account">{{ t('My account') }}</button>
        <button class="bar-drop-item" type="button" @click="session.changing = true">{{ t('Change password') }}</button>
        <button class="bar-drop-item" type="button" @click="leave">{{ t('Log out') }}</button>
      </div>
    </div>
  </header>
  <dialog-box v-if="state.question" :title="state.question.title" @close="state.question.reply(false)">
    <p>{{ state.question.text }}</p>
    <template #foot><span class="grow"></span><button class="btn quiet" type="button" @click="state.question.reply(false)">{{ t('Cancel') }}</button><button v-focus class="btn" :class="state.question.hard ? 'danger' : 'primary'" type="button" @click="state.question.reply(true)">{{ state.question.go }}</button></template>
  </dialog-box>
  <div v-if="state.message" class="message" :class="state.message.kind" role="status" @click="state.message = null">{{ state.message.text }}<button v-if="state.message.also" class="message-undo" type="button" @click.stop="answer('also')">{{ state.message.also.label }}</button><button v-if="state.message.undo" class="message-undo" type="button" @click.stop="answer('undo')">{{ t('Undo') }}</button></div>
  <main class="page" :data-slide="state.slide">
    <div v-if="problem" class="empty"><p class="empty-title">{{ problem }}</p></div>
    <div v-else-if="!state.ready" class="empty">{{ t('Cooking...') }}</div>
    <router-view v-else :key="state.epoch"></router-view>
  </main>
</div>
</template>
