<script>
// "My account", for everyone: choose a new password, and the person's own API keys for scripts
// (make one, shown once; take one away). Making a key asks for the password again.
import { onMounted, reactive } from 'vue'

import { api, session } from '../api.js'
import { attempt, notify, sure } from '../store.js'
import { problemText, t } from '../texts.js'
import KeyList from './KeyList.vue'
import ShownOnce from './ShownOnce.vue'

export default {
  name: 'Account',
  components: { KeyList, ShownOnce },
  setup() {
    const data = reactive({ keys: [], name: '', until: '', password: '', busy: false, problem: '', made: '', madeId: 0 })
    const loadKeys = () =>
      attempt(async () => {
        data.keys = await api.keys()
      })
    const make = async () => {
      data.problem = ''
      data.made = ''
      if (!data.name.trim()) {
        data.problem = t('Give the key a name first.')
        return
      }
      data.busy = true
      try {
        const got = await api.makeKey(data.name.trim(), data.password, data.until ? `${data.until} 00:00:00` : '')
        data.made = got.key
        data.madeId = got.id
        data.name = ''
        data.until = ''
        data.password = ''
        await loadKeys()
      } catch (failure) {
        data.problem = problemText(failure)
      } finally {
        data.busy = false
      }
    }
    const revoke = async (key) => {
      if (!(await sure(t('Revoke the key "{0}"? Whatever uses it stops working.', key.name), t('Revoke'), true))) {
        return
      }
      await attempt(async () => {
        await api.revokeKey(key.id)
        notify(t('Key revoked'), 'ok')
        if (key.id === data.madeId) {
          data.made = '' // the key just shown is gone: it is not left on screen to be copied
        }
      })
      await loadKeys()
    }
    onMounted(loadKeys)
    return { data, session, make, revoke }
  },
}
</script>

<template>
<div class="form-page account">
  <div class="cp"><div class="cp-left"><h1 class="title">{{ t('My account') }}</h1></div></div>
  <div class="form-body">
    <div class="f-sheet">
      <div class="f-separator">{{ session.user.name }}</div>
      <p class="muted">{{ session.user.login }}</p>
      <button class="btn" type="button" @click="session.changing = true">{{ t('Choose a new password') }}</button>
      <div class="f-separator account-gap">{{ t('Your API keys, for scripts') }}</div>
      <key-list :keys="data.keys" @revoke="revoke"></key-list>
      <form class="account-make" @submit.prevent="make">
        <div class="g-leaf">
          <label class="f-label required" for="key-name">{{ t('Name of a new key') }}</label>
          <div class="f-value"><input id="key-name" v-model="data.name" class="f-input" type="text" :placeholder="t('Nightly stock sync')" @input="data.problem = ''"></div>
          <label class="f-label" for="key-until">{{ t('Works until') }}</label>
          <div class="f-value"><input id="key-until" v-model="data.until" class="f-input" type="date"></div>
          <label class="f-label required" for="key-password">{{ t('Your password') }}</label>
          <div class="f-value"><input id="key-password" v-model="data.password" class="f-input" type="password" autocomplete="current-password" required @input="data.problem = ''"></div>
        </div>
        <p v-if="data.problem" class="entry-problem" role="alert">{{ data.problem }}</p>
        <button class="btn primary" type="submit" :disabled="data.busy">{{ t('Make a key') }}</button>
      </form>
      <shown-once v-if="data.made" :text="data.made" :hint="t('Copy the key now. It is shown this once.')"></shown-once>
    </div>
  </div>
</div>
</template>
