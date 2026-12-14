<script>
// On a user's form (`<widget name="user_access"/>`), for whoever manages users: change the user's
// password (typed, or made up by the server and shown once), see or take away their API keys,
// switch their two-factor login off, take away their passkeys, stop their AI agents, and end their logins.
// On their own form the person gets the screen everyone changes their own password on.
// The server asks for the giver's own password and decides who may do any of it.
import { computed, inject, onMounted, reactive } from 'vue'

import { api, session } from '../api.js'
import { attempt, notify, sure } from '../store.js'
import { problemText, t } from '../texts.js'
import AgentList from './AgentList.vue'
import KeyList from './KeyList.vue'
import LoginList from './LoginList.vue'
import PasskeyList from './PasskeyList.vue'
import ShownOnce from './ShownOnce.vue'
import TwoFactor from './TwoFactor.vue'

export default {
  name: 'UserAccess',
  components: { AgentList, KeyList, LoginList, PasskeyList, ShownOnce, TwoFactor },
  setup() {
    const form = inject('form')
    const self = computed(() => Boolean(session.user) && session.user.uid === form.id)
    const changeOwn = () => (session.changing = true)
    const give = reactive({ make: true, fresh: '', own: '', busy: false, problem: '', made: '', done: false })
    const data = reactive({ keys: [], logins: [] })
    const loadKeys = () =>
      attempt(async () => {
        data.keys = await api.keysOf(form.id)
        data.logins = await api.loginsOf(form.id)
      })
    const endLogin = async (login) => {
      await attempt(async () => {
        await api.endLogin(login.id)
        notify(login.ended ? t('Trusted no longer') : t('Logged out there'), 'ok')
      })
      await loadKeys()
    }
    const submit = async () => {
      give.problem = ''
      give.made = ''
      give.done = false
      if (!give.make && give.fresh.length < 8) {
        give.problem = t('8 characters or more.')
        return
      }
      give.busy = true
      try {
        const got = await api.givePassword(form.id, give.own, give.make ? null : give.fresh)
        give.made = got.password || ''
        give.done = true
        give.fresh = ''
        give.own = ''
      } catch (failure) {
        give.problem = problemText(failure)
      } finally {
        give.busy = false
      }
    }
    const revoke = async (key) => {
      if (!(await sure(t('Revoke the key "{0}"? Whatever uses it stops working.', key.name), t('Revoke'), true))) {
        return
      }
      await attempt(async () => {
        await api.revokeKey(key.id)
        notify(t('Key revoked'), 'ok')
      })
      await loadKeys()
    }
    onMounted(() => (form.id ? loadKeys() : null))
    return { form, self, changeOwn, give, data, submit, revoke, endLogin }
  },
}
</script>

<template>
<p v-if="!form.id" class="muted">{{ t('Save the user first.') }}</p>
<div v-else class="access">
  <div v-if="self" class="access-part">
    <div class="f-separator">{{ t('Change password') }}</div>
    <button class="btn primary" type="button" @click="changeOwn">{{ t('Change password') }}</button>
  </div>
  <form v-else class="access-part" @submit.prevent="submit">
    <div class="f-separator">{{ t('Change password') }}</div>
    <p class="muted">{{ t('They choose their own at the next login.') }}</p>
    <label class="access-choice"><input v-model="give.make" type="radio" :value="true" name="give-how"> {{ t('Make one up') }}</label>
    <label class="access-choice"><input v-model="give.make" type="radio" :value="false" name="give-how"> {{ t('Type one') }}</label>
    <div class="g-leaf access-fields">
      <template v-if="!give.make">
        <label class="f-label" for="give-fresh">{{ t('New password') }}</label>
        <div class="f-value"><input id="give-fresh" v-model="give.fresh" class="f-input" type="password" autocomplete="new-password" @input="give.problem = ''"></div>
      </template>
      <label class="f-label required" for="give-own">{{ t('Your own password') }}</label>
      <div class="f-value"><input id="give-own" v-model="give.own" class="f-input" type="password" autocomplete="current-password" required @input="give.problem = ''"></div>
    </div>
    <p v-if="give.problem" class="entry-problem" role="alert">{{ give.problem }}</p>
    <button class="btn primary" type="submit" :disabled="give.busy">{{ t('Change password') }}</button>
    <span v-if="give.done && !give.made" class="saved-tick" role="status">✓ {{ t('Password changed') }}</span>
    <shown-once v-if="give.made" :text="give.made" :hint="t('Pass this on now. It is shown this once.')"></shown-once>
  </form>
  <div class="access-part">
    <div class="f-separator">{{ t('Two-factor login') }}</div>
    <two-factor :user="self ? 0 : form.id"></two-factor>
  </div>
  <div class="access-part">
    <div class="f-separator">{{ t('Passkeys') }}</div>
    <passkey-list :user="self ? 0 : form.id"></passkey-list>
  </div>
  <div class="access-part">
    <div class="f-separator">{{ t('AI agents') }}</div>
    <agent-list :user="self ? 0 : form.id"></agent-list>
  </div>
  <div class="access-part">
    <div class="f-separator">{{ t('API keys of this user') }}</div>
    <key-list :keys="data.keys" @revoke="revoke"></key-list>
  </div>
  <div class="access-part">
    <div class="f-separator">{{ t('Where this user is logged in') }}</div>
    <login-list :logins="data.logins" @end="endLogin"></login-list>
  </div>
</div>
</template>
