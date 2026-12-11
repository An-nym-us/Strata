<script>
// The screen before every other: a login and a password. The server keeps the
// session in a cookie scripts cannot read, so nothing is stored here.
import { ref } from 'vue'

import { logIn } from '../store.js'
import { problemText } from '../texts.js'

export default {
  name: 'Login',
  setup() {
    const login = ref('')
    const password = ref('')
    const problem = ref('')
    const busy = ref(false)
    const submit = async () => {
      busy.value = true
      problem.value = ''
      try {
        await logIn(login.value, password.value)
      } catch (failure) {
        problem.value = problemText(failure)
        password.value = ''
      } finally {
        busy.value = false
      }
    }
    return { login, password, problem, busy, submit }
  },
}
</script>

<template>
<form class="entry" @submit.prevent="submit">
  <h1 class="entry-brand"><span class="brand-mark"></span>Strata</h1>
  <label class="entry-field">
    <span>{{ t('Login') }}</span>
    <input v-model="login" class="f-input" name="login" autocomplete="username" autocapitalize="none" spellcheck="false" required autofocus>
  </label>
  <label class="entry-field">
    <span>{{ t('Password') }}</span>
    <input v-model="password" class="f-input" name="password" type="password" autocomplete="current-password" required>
  </label>
  <p v-if="problem" class="entry-problem" role="alert">{{ problem }}</p>
  <button class="btn primary entry-go" type="submit" :disabled="busy">{{ busy ? t('Checking...') : t('Log in') }}</button>
</form>
</template>
