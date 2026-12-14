<script>
// The screen before every other: a login and a password, and then the code of who has two-factor
// login; or a passkey instead of all of it. The server keeps the session in a cookie scripts cannot read, so nothing is stored here.
import { ref } from 'vue'

import { answerQuestion, passkeysWork } from '../passkeys.js'
import { logIn, logInByPasskey } from '../store.js'
import { problemText, t } from '../texts.js'

export default {
  name: 'Login',
  setup() {
    const login = ref('')
    const password = ref('')
    const code = ref('')
    const trust = ref(false)
    const second = ref(false) // the password was right, and the code is asked for
    const backup = ref(false) // a backup code is typed, for want of the phone
    const problem = ref('')
    const busy = ref(false)
    // From the phone's code to a backup code, and back.
    const swap = () => {
      backup.value = !backup.value
      code.value = ''
      problem.value = ''
    }
    const back = () => {
      second.value = false
      backup.value = false
      password.value = ''
    }
    const byPasskey = async () => {
      busy.value = true
      problem.value = ''
      try {
        await logInByPasskey(await answerQuestion())
      } catch (failure) {
        problem.value = problemText(failure)
      } finally {
        busy.value = false
      }
    }
    const submit = async () => {
      busy.value = true
      problem.value = ''
      try {
        await logIn(login.value, password.value, second.value ? { code: code.value, trust: trust.value } : {})
      } catch (failure) {
        if (failure.code === 'code_required') {
          second.value = true
          return
        }
        problem.value = failure.code === 'wrong_code' && backup.value ? t('That backup code is wrong, or it was used already.') : problemText(failure)
        code.value = ''
        if (!['wrong_code', 'code_locked', 'busy'].includes(failure.code)) {
          back()
        }
      } finally {
        busy.value = false
      }
    }
    return { login, password, code, trust, second, backup, problem, busy, submit, back, swap, byPasskey, works: passkeysWork() }
  },
}
</script>

<template>
<form class="entry" @submit.prevent="submit">
  <h1 class="entry-brand"><span class="brand-mark"></span>Strata</h1>
  <template v-if="second">
    <h2 class="entry-ask">{{ backup ? t('Enter a backup code') : t('Enter the code from your phone') }}</h2>
    <p class="entry-hint">{{ backup ? t('These are the 10 codes you saved when you switched this on. Each one works once. If you have none left, ask the person who manages users to switch the phone code off for you.') : t('Open the app you set up for logging in, such as Google Authenticator. Find Strata in it and type the 6 numbers you see.') }}</p>
    <label :key="backup" class="entry-field">
      <span>{{ backup ? t('Backup code') : t('6-digit code') }}</span>
      <input v-model="code" class="f-input" name="code" :inputmode="backup ? 'text' : 'numeric'" :autocomplete="backup ? 'off' : 'one-time-code'" autocapitalize="none" spellcheck="false" v-focus required>
    </label>
    <label class="entry-check"><input v-model="trust" type="checkbox" name="trust"> {{ t('This is my own computer: do not ask me here again for 90 days') }}</label>
  </template>
  <template v-else>
  <label class="entry-field">
    <span>{{ t('Login') }}</span>
    <input v-model="login" class="f-input" name="login" autocomplete="username" autocapitalize="none" spellcheck="false" v-focus required>
  </label>
  <label class="entry-field">
    <span>{{ t('Password') }}</span>
    <input v-model="password" class="f-input" name="password" type="password" autocomplete="current-password" required>
  </label>
  </template>
  <p v-if="problem" class="entry-problem" role="alert">{{ problem }}</p>
  <button class="btn primary entry-go" type="submit" :disabled="busy">{{ busy ? t('Checking...') : t('Log in') }}</button>
  <button v-if="works && !second" class="btn entry-go" type="button" :disabled="busy" @click="byPasskey">{{ t('Log in with a passkey') }}</button>
  <button v-if="second" class="btn link entry-leave" type="button" name="swap" @click="swap">{{ backup ? t('Use my phone instead') : t('I do not have my phone') }}</button>
  <button v-if="second" class="btn link entry-leave" type="button" @click="back">{{ t('Back to the password') }}</button>
</form>
</template>
