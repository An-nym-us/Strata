<script>
// The Settings screen, laid out as Odoo's: the apps down the left, each app's settings in
// blocks, a box that searches all of them, and Save and Discard on top. It draws a settings
// model's form view (<app>, <block>, <setting>): the company's (res.config.settings) or the
// person's own (res.users.settings). Values are the current company's, or the person's.
import { computed, h, onMounted, provide, reactive, ref } from 'vue'
import { onBeforeRouteLeave, onBeforeRouteUpdate, useRoute, useRouter } from 'vue-router'

import { api, session } from '../api.js'
import { colorOf } from '../appicon.js'
import { sameValue, toServer } from '../format.js'
import { staggerOf } from '../motion.js'
import { holds } from '../pyexpr.js'
import { marked, matchingSettings, settingsPages } from '../settings.js'
import { attempt, flashSaved, settingsChanged, state } from '../store.js'
import { t } from '../texts.js'
import { routeOf, withLink } from '../trail.js'

// What the server sends in place of a secret that has a value, and takes back as "leave it".
const KEPT = '********'

// A text with what was typed in the search box marked in it.
const MarkedText = (props) => marked(props.text, props.typed).map((part) => (part.hit ? h('mark', { class: 'hit' }, part.text) : part.text))
MarkedText.props = ['text', 'typed']

export default {
  name: 'SettingsView',
  components: { MarkedText },
  // trail: the window action's, when the screen is one (the company link opens under it)
  props: { model: String, screens: Object, title: String, trail: Object },
  setup(props) {
    const route = useRoute()
    const router = useRouter()
    const fields = props.screens.fields
    const pages = settingsPages(props.screens.form, fields)
    const names = [...new Set(pages.flatMap((page) => page.blocks.flatMap((block) => block.settings.flatMap((setting) => setting.fields))))]
    const typed = ref('')
    const chosen = ref('')
    const version = ref(0)
    const company = ref(null) // the company being worked in: { id, name, currency }
    const asking = ref(null) // the question on leaving with changes: its answer goes to this function
    let original = {}

    // What the fields inside work with: the same as a record's form gives them.
    const form = reactive({
      model: props.model,
      fields,
      values: {},
      id: 0,
      locked: !props.screens.may.write,
      busy: true,
      touched: 0,
      lines: {},
      lineFields: {},
      tabs: {},
      setValue(name, value) {
        form.values[name] = value
        form.touched += 1
      },
      commit: () => {},
      press: () => {},
      settle: () => {},
      openLink: () => {},
    })
    provide('form', form)

    const changed = () => names.filter((name) => !sameValue(form.values[name], original[name], fields[name]))
    const dirty = computed(() => {
      void form.touched
      return changed().length > 0
    })
    const shown = computed(() => {
      if (typed.value.trim()) {
        return matchingSettings(pages, typed.value)
      }
      const page = pages.find((candidate) => candidate.name === (props.trail ? route.query.app : chosen.value)) || pages[0]
      return page ? [page] : []
    })
    const choose = (page) => {
      typed.value = ''
      if (props.trail) {
        router.replace({ ...route, query: { ...route.query, app: page.name } })
      } else {
        chosen.value = page.name
      }
    }

    async function load() {
      form.busy = true
      await attempt(async () => {
        const values = (await api.model(props.model, 'default_get', {})).values || {}
        // A linked record comes as its id: the field shows it by name.
        for (const name of names.filter((key) => fields[key].type === 'many2one' && typeof values[key] === 'number')) {
          const found = (await api.model(fields[name].model, 'name_search', { name: '', domain: [['id', '=', values[name]]], limit: 1 })).result
          values[name] = { id: values[name], name: found.length ? found[0][1] : `#${values[name]}` }
        }
        for (const name of names) {
          if (values[name] === undefined) {
            values[name] = null
          }
        }
        original = JSON.parse(JSON.stringify(values))
        for (const key of Object.keys(form.values)) {
          delete form.values[key]
        }
        Object.assign(form.values, values)
        form.touched = 0
        version.value += 1
      })
      form.busy = false
    }

    async function save() {
      form.busy = true
      let saved = false
      await attempt(async () => {
        const values = {}
        for (const name of changed()) {
          values[name] = toServer(form.values[name], fields[name])
        }
        await api.model(props.model, 'call/set_values', { args: [values] })
        saved = true
        flashSaved()
        await settingsChanged() // who the person is to the server, the menus and every view may read differently now
        await load()
      })
      form.busy = false
      return saved
    }
    const discard = () => load()

    // Leaving with changes: Save, Stay here or Discard, as Odoo's settings ask.
    // Choosing another app's page stays on the screen (the address keeps its path) and asks nothing.
    const mayLeave = async (to, from) => {
      if (!dirty.value || to.path === from.path) {
        return true
      }
      const answer = await new Promise((resolve) => (asking.value = resolve))
      asking.value = null
      return answer === 'save' ? save() : answer === 'discard'
    }
    onBeforeRouteLeave(mayLeave)
    onBeforeRouteUpdate(mayLeave)

    // The company whose settings these are, for the Companies block and the mark on each setting kept per company.
    async function loadCompany() {
      const user = session.user
      const id = user && (user.allowed_company_ids || [])[0]
      const named = id && (user.companies || []).find((candidate) => candidate.id === id)
      if (!named) {
        return
      }
      company.value = { id, name: named.name, currency: '' }
      try {
        const got = await api.model('res.company', 'read', { ids: [id], fields: ['currency_id'] })
        const currency = got.records.length ? got.records[0].currency_id : null
        company.value = { id, name: named.name, currency: currency && typeof currency === 'object' ? currency.name : '' }
      } catch {
        // who may not read the company sees its name alone
      }
    }
    const openCompany = () => router.push(routeOf(withLink({ action: props.trail.action, record: 1, links: [] }, 'res.company', company.value.id), route.query))

    const isCheck = (setting) => setting.fields.length === 1 && fields[setting.fields[0]].type === 'boolean' && setting.nodes.length === 1
    const perCompany = (setting) => Boolean(session.user && session.user.multi_company) && setting.fields.some((name) => fields[name].level === 'company')
    const isSecret = (node) => node.tag === 'field' && fields[node.attrs.name] && fields[node.attrs.name].secret
    const typeSecret = (name, event) => form.setValue(name, event.target.value === '' ? (original[name] === KEPT ? KEPT : null) : event.target.value)

    onMounted(() => Promise.all([load(), props.model === 'res.config.settings' ? loadCompany() : null]))

    return { pages, shown, typed, chosen, choose, form, fields, dirty, version, state, session, company, asking, route, save, discard, openCompany, isCheck, perCompany, isSecret, typeSecret, colorOf, staggerOf, holds, KEPT }
  },
}
</script>

<template>
<div class="settings-page">
  <div class="cp">
    <div class="cp-left">
      <!-- Always there, as in Odoo's settings: the two buttons never appear or move. -->
      <button class="btn primary" :disabled="form.busy || !dirty || form.locked" @click="save">{{ t('Save') }}</button>
      <button class="btn" :disabled="form.busy || !dirty" @click="discard">{{ t('Discard') }}</button>
      <h1 class="title">{{ title }}</h1>
      <span v-if="dirty" class="muted unsaved">{{ t('Unsaved changes') }}</span>
      <span v-if="state.saved && !dirty" class="saved-tick" role="status">✓ {{ t('Saved') }}</span>
    </div>
    <div class="cp-search">
      <div class="searchbox">
        <input class="search" type="search" v-model="typed" :placeholder="t('Search...')" :aria-label="t('Search...')">
      </div>
    </div>
    <div class="cp-right"></div>
  </div>
  <div v-if="!version" class="empty">{{ t('Loading...') }}</div>
  <div v-else class="settings" :class="{ busy: form.busy }">
    <nav v-if="pages.length > 1" class="settings-apps" :aria-label="title">
      <button v-for="(page, at) in pages" :key="page.name" type="button" class="settings-app" :class="{ on: !typed.trim() && shown[0] === page }" :style="{ '--i': staggerOf(at) }" @click="choose(page)">
        <span class="home-icon settings-icon" :style="{ background: colorOf(page.label) }">{{ page.label.slice(0, 1) }}</span>
        <span class="settings-app-name">{{ page.label }}</span>
      </button>
    </nav>
    <div class="settings-body">
      <div v-if="!shown.length" class="empty">
        <p class="empty-title">{{ t('No setting found') }}</p>
        <p class="muted">{{ t('Try another word, or clear the search.') }}</p>
      </div>
      <section v-for="page in shown" :key="page.name + '|' + (typed.trim() ? 'found' : 'page')" class="settings-section">
        <h2 v-if="typed.trim()" class="settings-found">
          <span class="home-icon settings-icon" :style="{ background: colorOf(page.label) }">{{ page.label.slice(0, 1) }}</span>{{ page.label }}
        </h2>
        <div v-for="(block, blockAt) in page.blocks" :key="block.title + blockAt" class="settings-block" :style="{ '--i': staggerOf(blockAt, 60) }">
          <h3 v-if="block.title" class="settings-block-title"><marked-text :text="block.title" :typed="typed"></marked-text></h3>
          <div class="settings-grid">
            <div v-for="setting in block.settings" v-show="!holds(setting.invisible, form.values)" :key="setting.key" class="setting" :class="{ check: isCheck(setting) }">
              <div v-if="isCheck(setting)" class="setting-left"><field-widget :node="setting.nodes[0]"></field-widget></div>
              <div class="setting-right">
                <div v-if="setting.label" class="setting-label">
                  <span><marked-text :text="setting.label" :typed="typed"></marked-text></span>
                  <span v-if="perCompany(setting)" class="setting-company" :title="company ? t('Kept for {0} alone', company.name) : null">{{ company ? company.name : '' }}</span>
                </div>
                <div v-if="setting.help" class="setting-help muted"><marked-text :text="setting.help" :typed="typed"></marked-text></div>
                <div v-if="!isCheck(setting)" class="setting-fields">
                  <template v-for="(node, at) in setting.nodes" :key="at">
                    <div v-if="node.tag === 'widget' && node.attrs.name === 'res_config_company'" class="setting-company-card">
                      <template v-if="company">
                        <span class="home-icon settings-icon" :style="{ background: colorOf(company.name) }">{{ company.name.slice(0, 1) }}</span>
                        <span class="setting-company-name">{{ company.name }}<small v-if="company.currency" class="muted"> · {{ company.currency }}</small></span>
                        <button v-if="trail" type="button" class="btn link" @click="openCompany">→ {{ t('Update Info') }}</button>
                      </template>
                    </div>
                    <template v-else-if="isSecret(node)">
                      <input type="password" class="f-input" autocomplete="off" :disabled="form.locked" :value="form.values[node.attrs.name] === KEPT || form.values[node.attrs.name] == null ? '' : form.values[node.attrs.name]"
                        :placeholder="form.values[node.attrs.name] === KEPT ? t('Kept, and never shown. Type to replace it.') : ''" @input="typeSecret(node.attrs.name, $event)">
                      <button v-if="form.values[node.attrs.name] != null && !form.locked" type="button" class="btn link" @click="form.setValue(node.attrs.name, null)">{{ t('Remove') }}</button>
                    </template>
                    <form-node v-else :node="node"></form-node>
                  </template>
                </div>
              </div>
            </div>
          </div>
        </div>
      </section>
    </div>
  </div>
  <div v-if="asking" class="modal-back" role="dialog" aria-modal="true" :aria-label="t('Unsaved changes')">
    <div class="modal">
      <h2 class="modal-title">{{ t('Unsaved changes') }}</h2>
      <p>{{ t('Would you like to save your changes?') }}</p>
      <div class="modal-buttons">
        <button class="btn primary" type="button" v-focus @click="asking('save')">{{ t('Save') }}</button>
        <button class="btn" type="button" @click="asking('stay')">{{ t('Stay Here') }}</button>
        <button class="btn" type="button" @click="asking('discard')">{{ t('Discard') }}</button>
      </div>
    </div>
  </div>
</div>
</template>
