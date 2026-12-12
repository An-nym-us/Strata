<script>
// A user chooses a new password: because the server asks for it before anything
// else (the first login, or a password someone else gave), or from the user menu. Only from the
// menu is the current one asked again: at a first login it was typed a moment ago.
import { computed, ref } from 'vue'

import { session } from '../api.js'
import { changePassword, logOut, notify } from '../store.js'
import { problemText, t } from '../texts.js'

export default {
  name: 'Password',
  setup() {
    const old = ref('')
    const fresh = ref('')
    const again = ref('')
    const problem = ref('')
    const busy = ref(false)
    const asked = computed(() => Boolean(session.user && session.user.must_change_password))
    const submit = async () => {
      if (fresh.value !== again.value) {
        problem.value = t('The two new passwords are not the same.')
        return
      }
      busy.value = true
      problem.value = ''
      try {
        await changePassword(old.value, fresh.value)
        notify(t('Password changed'), 'ok')
      } catch (failure) {
        problem.value = problemText(failure)
      } finally {
        busy.value = false
      }
    }
    const leave = async () => {
      if (asked.value) {
        await logOut()
      } else {
        session.changing = false
      }
    }
    // The fewest characters the server takes, as its settings have it.
    const least = computed(() => (session.user && session.user.settings && session.user.settings.password_minlength) || 8)
    return { old, fresh, again, problem, busy, asked, least, submit, leave }
  },
}
</script>

<template>
<form class="entry" @submit.prevent="submit">
  <h1 class="entry-title">{{ t('Choose a new password') }}</h1>
  <p v-if="asked" class="entry-hint">{{ t('Before anything else, choose a password of your own.') }}</p>
  <label v-if="!asked" class="entry-field">
    <span>{{ t('Current password') }}</span>
    <input v-model="old" class="f-input" name="old" type="password" autocomplete="current-password" v-focus required>
  </label>
  <label class="entry-field">
    <span>{{ t('New password') }}</span>
    <input v-model="fresh" class="f-input" name="new" type="password" autocomplete="new-password" :minlength="least" v-focus="asked" required>
    <small class="muted">{{ t('{0} characters or more.', least) }}</small>
  </label>
  <label class="entry-field">
    <span>{{ t('New password, again') }}</span>
    <input v-model="again" class="f-input" name="again" type="password" autocomplete="new-password" required>
  </label>
  <p v-if="problem" class="entry-problem" role="alert">{{ problem }}</p>
  <button class="btn primary entry-go" type="submit" :disabled="busy">{{ busy ? t('Checking...') : t('Change password') }}</button>
  <button class="btn link entry-leave" type="button" @click="leave">{{ asked ? t('Log out') : t('Discard') }}</button>
</form>
</template>
