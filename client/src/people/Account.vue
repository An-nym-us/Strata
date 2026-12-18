<script>
// "My account", for everyone: choose a new password, switch two-factor login on or off, make passkeys, see where one is
// logged in and end it, the AI agents that work for the person, and their own API keys for scripts (make one, shown once; take one away). Making a key asks for the password again.
import { onMounted, reactive } from 'vue'

import { api, session } from '../server/api.js'
import { endOfDay } from '../server/moments.js'
import { attempt, forgetPictures, notify, startPasswordChange, sure } from '../shared/store.js'
import { problemText, t } from '../shared/texts.js'
import AgentList from '../agents/AgentList.vue'
import KeyList from './KeyList.vue'
import LoginList from './LoginList.vue'
import PasskeyList from './PasskeyList.vue'
import ShownOnce from '../shared/ShownOnce.vue'
import TwoFactor from './TwoFactor.vue'

export default {
  name: 'Account',
  components: { AgentList, KeyList, LoginList, PasskeyList, ShownOnce, TwoFactor },
  setup() {
    const data = reactive({ keys: [], logins: [], picture: null, pictured: false, name: '', until: '', password: '', busy: false, problem: '', made: '', madeId: 0 })
    const loadKeys = () =>
      attempt(async () => {
        data.keys = await api.keys()
      })
    const loadLogins = () =>
      attempt(async () => {
        data.logins = await api.logins()
      })
    // Ends one login, or without one every other than this.
    const endLogin = async (login) => {
      await attempt(async () => {
        await (login ? api.endLogin(login.id) : api.endOtherLogins())
        notify(login?.ended ? t('Trusted no longer') : t('Logged out there'), 'ok')
      })
      await loadLogins()
    }
    const make = async () => {
      data.problem = ''
      data.made = ''
      if (!data.name.trim()) {
        data.problem = t('Give the key a name first.')
        return
      }
      data.busy = true
      try {
        const got = await api.makeKey(data.name.trim(), data.password, data.until ? endOfDay(data.until) : '')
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
    const loadPicture = async () => {
      try {
        // asked once: only the person themselves changes it
        data.picture = (await api.model('res.users', 'read', { ids: [session.user.uid], fields: ['image_1920'] })).records[0].image_1920
        data.pictured = true
      } catch {
        data.pictured = false // somebody without any role sees no people, not even their own picture
      }
    }
    const changePicture = async (file) => {
      await attempt(() => api.call('res.users', [], 'change_own_picture', [file && file.id]))
      forgetPictures('res.users')
      await loadPicture()
    }
    onMounted(() => Promise.all([loadKeys(), loadLogins(), loadPicture()]))
    return { data, session, changePicture, make, revoke, endLogin, startPasswordChange }
  },
}
</script>

<template>
<div class="form-page account">
  <div class="cp"><div class="cp-left"><h1 class="title">{{ t('My account') }}</h1></div></div>
  <div class="form-body">
    <div class="f-sheet">
      <div class="f-separator">{{ session.user.name }}</div>
      <div class="own-picture"><picture-field v-if="data.pictured" round :model-value="data.picture" :label="session.user.name" @update:model-value="changePicture"></picture-field><p class="muted">{{ session.user.login }}</p></div>
      <button class="btn" type="button" @click="startPasswordChange">{{ t('Choose a new password') }}</button>
      <div class="f-separator account-gap">{{ t('Two-factor login') }}</div>
      <two-factor></two-factor>
      <div class="f-separator account-gap">{{ t('Passkeys') }}</div>
      <passkey-list></passkey-list>
      <div class="f-separator account-gap">{{ t('Where you are logged in') }}</div>
      <login-list :logins="data.logins" @end="endLogin"></login-list>
      <button v-if="data.logins.length > 1" class="btn" type="button" @click="endLogin(null)">{{ t('Log out everywhere else') }}</button>
      <div class="f-separator account-gap">{{ t('AI agents') }}</div>
      <agent-list></agent-list>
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
