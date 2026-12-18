<script>
// Switching two-factor login on, in three steps: the password again, the picture the phone scans and the code it
// then shows, and the ten backup codes. `done` comes after the person says they have them.
import { computed, reactive } from 'vue'

import { api, session } from '../server/api.js'
import { phoneAddress, qrPath } from './qr.js'
import { problemText } from '../shared/texts.js'
import ShownOnce from '../shared/ShownOnce.vue'

export default {
  name: 'TwoFactorSetUp',
  components: { ShownOnce },
  emits: ['done'],
  setup() {
    const data = reactive({ password: '', secret: '', code: '', codes: [], busy: false, problem: '' })
    const ask = async (work) => {
      data.busy = true
      data.problem = ''
      try {
        await work()
      } catch (failure) {
        data.problem = problemText(failure)
        if (failure.code === 'begin_again') {
          data.secret = ''
        }
      } finally {
        data.busy = false
      }
    }
    const begin = () =>
      ask(async () => {
        data.secret = (await api.beginTwoFactor(data.password)).secret
        data.password = ''
      })
    const confirm = () =>
      ask(async () => {
        try {
          data.codes = (await api.confirmTwoFactor(data.code)).codes
        } finally {
          data.code = ''
        }
      })
    const picture = computed(() => (data.secret ? qrPath(phoneAddress(session.user.login, data.secret)) : ''))
    const inFours = computed(() => data.secret.replace(/(.{4})(?=.)/g, '$1 '))
    return { data, begin, confirm, picture, inFours }
  },
}
</script>

<template>
<div v-if="data.codes.length" class="two-step">
  <p>{{ t('Two-factor login is on.') }}</p>
  <shown-once class="two-codes" :text="data.codes.join('\n')" :hint="t('Save these 10 backup codes somewhere safe, on paper for example. If you lose your phone, each one lets you in once. You will not see them again.')"></shown-once>
  <button class="btn primary entry-go" type="button" @click="$emit('done')">{{ t('I have saved them') }}</button>
</div>
<form v-else-if="data.secret" class="two-step" @submit.prevent="confirm">
  <p class="muted">{{ t('Open an authenticator app on your phone, such as Google Authenticator or Microsoft Authenticator. Scan this picture with it, then type the 6 numbers it shows for Strata.') }}</p>
  <svg class="two-picture" viewBox="-4 -4 49 49" role="img" :aria-label="t('A picture for your phone to scan')"><rect x="-4" y="-4" width="49" height="49" fill="#fff"/><path :d="picture" fill="#000"/></svg>
  <p class="muted">{{ t('If you cannot scan it, type this into the app:') }} <code class="two-key">{{ inFours }}</code></p>
  <label class="entry-field">
    <span>{{ t('6-digit code') }}</span>
    <input v-model="data.code" class="f-input" name="code" inputmode="numeric" autocomplete="one-time-code" v-focus required>
  </label>
  <p v-if="data.problem" class="entry-problem" role="alert">{{ data.problem }}</p>
  <button class="btn primary entry-go" type="submit" :disabled="data.busy">{{ t('Switch on') }}</button>
</form>
<form v-else class="two-step" @submit.prevent="begin">
  <label class="entry-field">
    <span>{{ t('Your password') }}</span>
    <input v-model="data.password" class="f-input" name="two-password" type="password" autocomplete="current-password" required>
  </label>
  <p v-if="data.problem" class="entry-problem" role="alert">{{ data.problem }}</p>
  <button class="btn primary entry-go" type="submit" :disabled="data.busy">{{ t('Set it up') }}</button>
</form>
</template>
