<script>
// The database manager as whoever runs the server opens it: it asks for the master password, shows what the server says there is
// and passes on what is to be done. The server checks the master password with every change; nothing is decided here.
import { computed, onBeforeUnmount, onMounted, provide, ref } from 'vue'

import DatabaseManager from './DatabaseManager.vue'
import PasswordField from './PasswordField.vue'
import { linkTo, openManager, withTheNewOne } from './manager.js'
import { sizeText } from '../files/files.js'
import { problemText, t } from '../shared/texts.js'

const LOOK_EVERY = 1500

export default {
  name: 'ManagerPage',
  components: { DatabaseManager, PasswordField },
  setup() {
    const manager = openManager()
    const inside = ref(false)
    const password = ref('')
    const waiting = ref(false)
    const problem = ref('')
    const databases = ref([])
    const work = ref(null) // what the server is doing, or did last
    const sending = ref(null) // a backup on its way there
    const asked = ref(false) // work that was begun in this window
    const refused = ref('') // why the open dialog's wish was not taken
    provide('databaseRefusal', refused)

    const busy = computed(() => sending.value || (work.value && work.value.going ? work.value : null))
    const shown = computed(() => withTheNewOne(databases.value, busy.value))
    const trouble = computed(() => problem.value || (!busy.value && work.value && asked.value ? work.value.problem : ''))
    const backup = computed(() => (!busy.value && work.value && work.value.backup) || null)

    const look = async () => {
      const got = await manager.list()
      const ended = work.value && work.value.going && got.work && !got.work.going
      databases.value = got.databases
      work.value = got.work
      problem.value = ''
      if (ended && asked.value && got.work.backup) {
        window.location.assign(got.work.backup.link) // a file to keep: the page stays
      }
    }
    // Asked for by the clock: a server that is away for a moment is asked again.
    const lookAgain = async () => {
      if (!inside.value || document.hidden) {
        return
      }
      try {
        await look()
      } catch (failure) {
        problem.value = problemText(failure)
        inside.value = failure.status !== 401
      }
    }
    let clock = 0
    onMounted(() => {
      clock = setInterval(lookAgain, LOOK_EVERY)
    })
    onBeforeUnmount(() => clearInterval(clock))

    const enter = async () => {
      waiting.value = true
      problem.value = ''
      try {
        await manager.enter(password.value)
        await look()
        inside.value = true
      } catch (failure) {
        problem.value = problemText(failure)
      } finally {
        password.value = ''
        waiting.value = false
      }
    }
    // Passes a wish on; whether the server took it.
    const change = async (what, body) => {
      refused.value = ''
      try {
        const answer = await manager.change(what, body)
        if (answer.work) {
          work.value = answer.work
          asked.value = true
        }
        return true
      } catch (failure) {
        refused.value = problemText(failure)
        return false
      }
    }
    const restore = async ({ file, masterPassword, ...rest }) => {
      refused.value = ''
      sending.value = { what: 'restore', name: rest.name, done: 0, of: file.size }
      try {
        const upload = await manager.send(file, (done, of) => Object.assign(sending.value, { done, of }))
        return await change('restore', { ...rest, upload, master: masterPassword })
      } catch (failure) {
        refused.value = problemText(failure)
        return false
      } finally {
        sending.value = null
      }
    }
    const wishes = {
      create: ({ masterPassword, ...rest }) => change('create', { ...rest, master: masterPassword }),
      duplicate: ({ masterPassword, ...rest }) => change('duplicate', { ...rest, master: masterPassword }),
      backup: ({ masterPassword, ...rest }) => change('backup', { ...rest, master: masterPassword }),
      remove: ({ masterPassword, ...rest }) => change('remove', { ...rest, master: masterPassword }),
      restore,
      'change-password': async ({ current, password: fresh }) => {
        const taken = await change('password', { password: fresh, master: current })
        inside.value = !taken // the new one is asked for at once
        return taken
      },
    }
    const act = (what, payload) => wishes[what](payload)
    const open = ({ database }) => {
      const found = databases.value.find((one) => one.name === database)
      window.open(linkTo(found.address, window.location), '_blank', 'noopener')
    }
    return { act, backup, busy, enter, inside, open, password, shown, sizeText, t, trouble, waiting }
  },
}
</script>

<template>
<database-manager v-if="inside" :databases="shown" :busy="busy" :problem="trouble" :act="act" @open="open">
  <p v-if="backup" class="databases-ready" role="status">
    <span>{{ t('The backup is ready: {0}', backup.name) }} <span class="muted">{{ sizeText(backup.size) }}</span></span>
    <a class="btn primary" :href="backup.link" download>{{ t('Download') }}</a>
  </p>
</database-manager>
<main v-else class="databases-page databases-entry">
  <form class="databases-gate" @submit.prevent="enter">
    <h1 class="title">{{ t('Databases') }}</h1>
    <p class="muted">{{ t('For whoever runs this server. The master password opens it, not the password of any person who logs in.') }}</p>
    <password-field v-model="password" :label="t('Master password')" name="master-password" focus required></password-field>
    <p v-if="trouble" class="database-problem" role="alert">{{ trouble }}</p>
    <button class="btn primary" type="submit" :disabled="waiting || !password">{{ t('Continue') }}</button>
  </form>
</main>
</template>
