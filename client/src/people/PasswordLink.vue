<script>
// Choosing a password with a link from an invitation or a letter for who forgot theirs (#/password/<key>). The link works once,
// for a day; after it every login of the person has ended, and they log in with the new password, and their second step if any.
import { ref } from 'vue'
import { useRoute, useRouter } from 'vue-router'

import { api, session } from '../server/api.js'
import { logOut } from '../shared/store.js'
import { problemText, t } from '../shared/texts.js'
import { FEWEST_EVER } from './passwords.js'

export default {
  name: 'PasswordLink',
  setup() {
    const route = useRoute()
    const router = useRouter()
    const fresh = ref('')
    const again = ref('')
    const problem = ref('')
    const busy = ref(false)
    const gone = ref(false) // used already, or too old
    const login = ref('') // set: the password was chosen
    const submit = async () => {
      if (fresh.value !== again.value) {
        problem.value = t('The two new passwords are not the same.')
        return
      }
      busy.value = true
      problem.value = ''
      try {
        login.value = (await api.chooseWithLink(String(route.params.key), fresh.value)).login
      } catch (failure) {
        gone.value = failure.code === 'link_gone'
        problem.value = problemText(failure)
      } finally {
        busy.value = false
      }
    }
    // A login this browser had is over once a password was chosen; and whoever opened somebody else's link logs in anew.
    const toLogin = async () => {
      if (session.user) {
        await logOut().catch(() => (session.user = null))
      }
      await router.replace({ name: 'home' })
    }
    return { fresh, again, problem, busy, gone, login, submit, toLogin, FEWEST_EVER }
  },
}
</script>

<template>
<form class="entry" @submit.prevent="submit">
  <h1 class="entry-brand"><span class="brand-mark"></span>Strata</h1>
  <template v-if="login">
    <h2 class="entry-ask">{{ t('Your password is set') }}</h2>
    <p class="entry-hint">{{ t('Log in as {0} with it.', login) }}</p>
    <button class="btn primary entry-go" type="button" v-focus @click="toLogin">{{ t('Log in') }}</button>
  </template>
  <template v-else-if="gone">
    <h2 class="entry-ask">{{ t('This link works no more') }}</h2>
    <p class="entry-hint">{{ t('It was used already, or it is more than a day old. Ask for a new one on the login page, or from the person who manages users.') }}</p>
    <button class="btn primary entry-go" type="button" v-focus @click="toLogin">{{ t('To the login page') }}</button>
  </template>
  <template v-else>
    <h2 class="entry-ask">{{ t('Choose a password') }}</h2>
    <label class="entry-field">
      <span>{{ t('New password') }}</span>
      <input v-model="fresh" class="f-input" name="new" type="password" autocomplete="new-password" :minlength="FEWEST_EVER" v-focus required>
      <small class="muted">{{ t('{0} characters or more; your company may ask for more.', FEWEST_EVER) }}</small>
    </label>
    <label class="entry-field">
      <span>{{ t('New password, again') }}</span>
      <input v-model="again" class="f-input" name="again" type="password" autocomplete="new-password" required>
    </label>
    <p v-if="problem" class="entry-problem" role="alert">{{ problem }}</p>
    <button class="btn primary entry-go" type="submit" :disabled="busy">{{ busy ? t('Checking...') : t('Choose a password') }}</button>
  </template>
</form>
</template>
