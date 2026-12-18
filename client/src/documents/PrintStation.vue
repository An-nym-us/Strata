<script>
// The Print Station: left open in a browser on the machine that prints, logged in with the account a printer names as its
// machine. Every few seconds it asks the server for what was sent to its printers, prints each document in the browser
// (silently where the browser was started with --kiosk-printing) and says so. The server decides who receives what.
import { computed, onBeforeUnmount, onMounted, ref } from 'vue'

import { api, session } from '../server/api.js'
import { addressOf } from '../files/files.js'
import { t } from '../shared/texts.js'

// How often the station asks; the senders see a printer as on while it asked in the last minute.
const askEvery = 3000

// Prints a PDF in a frame of its own; true once the browser has taken it, false when it refused (a browser that keeps a PDF
// frame from the page). A browser that shows no PDF in a frame at all is given a few seconds, so one document never holds up
// the next. review: Chrome and Edge let the page print a PDF frame made from its own bytes; other browsers are not tried.
function printPdf(bytes) {
  return new Promise((done) => {
    const frame = document.createElement('iframe')
    const address = URL.createObjectURL(new Blob([bytes], { type: 'application/pdf' }))
    let over = false
    const finish = (printed) => {
      if (!over) {
        over = true
        frame.remove()
        URL.revokeObjectURL(address)
        done(printed)
      }
    }
    frame.className = 'print-frame'
    frame.src = address
    frame.onload = () =>
      setTimeout(() => {
        try {
          frame.contentWindow.print()
          setTimeout(() => finish(true), 1000)
        } catch {
          finish(false)
        }
      }, 200)
    setTimeout(() => finish(false), 15000)
    document.body.appendChild(frame)
  })
}

export default {
  name: 'PrintStation',
  setup() {
    const printers = ref(null)
    const printed = ref([])
    const problem = ref('')
    const busy = ref(false)
    let timer = 0
    let stopped = false

    const names = computed(() => (printers.value || []).map((one) => one.name).join(', '))

    async function printOne(job) {
      const answer = await fetch(addressOf(job.document_id, 'content'), { credentials: 'same-origin' })
      if (!answer.ok) {
        throw new Error(t('The document {0} could not be fetched.', job.name))
      }
      if (!(await printPdf(await answer.arrayBuffer()))) {
        throw new Error(t('This browser did not print {0}; it is tried again. Use Chrome or Edge.', job.name))
      }
      await api.call('ir.printer.job', [job.id], 'mark_printed', [], true)
      printed.value = [{ id: job.id, name: job.name, at: new Date() }, ...printed.value].slice(0, 20)
    }

    async function ask() {
      if (stopped || busy.value || !printers.value?.length) {
        return
      }
      busy.value = true
      try {
        const ids = await api.call('ir.printer', printers.value.map((one) => one.id), 'take_jobs', [], true)
        if (ids.length) {
          // asked once: the jobs just taken, printed at once and never shown again
          const { records } = await api.model('ir.printer.job', 'read', { ids, fields: ['name', 'document_id'] }, true)
          for (const job of records.filter((one) => one.document_id)) {
            await printOne(job)
          }
        }
        problem.value = ''
      } catch (error) {
        problem.value = error.message || String(error)
      } finally {
        busy.value = false
        if (!stopped) {
          timer = setTimeout(ask, askEvery)
        }
      }
    }

    onMounted(async () => {
      const uid = session.user ? session.user.uid : 0
      // asked once: the printers of this machine; a printer named for it later is served once the page is opened again
      const { records } = await api.model('ir.printer', 'search', { domain: [['station_user_id', '=', uid]], fields: ['name'] }, true)
      printers.value = records
      ask()
    })
    onBeforeUnmount(() => {
      stopped = true
      clearTimeout(timer)
    })

    const timeOf = (at) => at.toLocaleTimeString()
    return { printers, printed, problem, busy, names, timeOf, t }
  },
}
</script>

<template>
<div class="print-station">
  <div class="cp"><div class="cp-left"><h1 class="title">{{ t('Print Station') }}</h1></div></div>
  <div v-if="!printers" class="empty">{{ t('Cooking...') }}</div>
  <div v-else-if="!printers.length" class="empty station-none">{{ t('No printer names this account as its machine. A settings administrator names it on the printer, in Settings, Printers.') }}</div>
  <template v-else>
    <section class="station-card" :class="{ problem: problem, busy }" aria-live="polite">
      <span class="station-pulse" aria-hidden="true"><span></span></span>
      <div class="station-words">
        <strong>{{ busy ? t('Printing...') : t('Waiting for documents') }}</strong>
        <span class="muted">{{ t('For {0}. Leave this page open; what is sent here prints at once.', names) }}</span>
        <span v-if="problem" class="station-problem">{{ problem }}</span>
      </div>
    </section>
    <transition-group tag="ul" name="sorted" class="station-printed">
      <li v-for="one in printed" :key="one.id"><span class="station-tick" aria-hidden="true">✓</span>{{ one.name }}<span class="muted">{{ timeOf(one.at) }}</span></li>
    </transition-group>
  </template>
</div>
</template>

<style>
.print-station { padding: 0 16px 24px; }
.station-card { display: flex; gap: 18px; align-items: center; max-width: 640px; margin: 12px auto; padding: 22px; border: 1px solid var(--line); border-radius: var(--radius); background: var(--sheet); }
.station-words { display: grid; gap: 4px; }
.station-problem { color: var(--danger); }
.station-pulse { position: relative; width: 22px; height: 22px; flex: none; }
.station-pulse span, .station-pulse::after { position: absolute; inset: 0; border-radius: 50%; background: var(--accent); content: ''; }
.station-pulse::after { animation: station-ring 2.4s ease-out infinite; }
.station-card.busy .station-pulse::after { animation-duration: 0.8s; }
.station-card.problem .station-pulse span, .station-card.problem .station-pulse::after { background: var(--danger); }
@keyframes station-ring { from { transform: scale(1); opacity: 0.6; } to { transform: scale(2.6); opacity: 0; } }
@media (prefers-reduced-motion: reduce) { .station-pulse::after { animation: none; } }
.station-printed { max-width: 640px; margin: 0 auto; padding: 0; list-style: none; display: grid; gap: 6px; }
.station-printed li { display: flex; gap: 10px; align-items: center; padding: 8px 12px; border-radius: 8px; background: var(--sheet); }
.station-printed .muted { margin-left: auto; }
.station-tick { color: var(--accent); }
.print-frame { position: fixed; right: 0; bottom: 0; width: 0; height: 0; border: 0; }
</style>
