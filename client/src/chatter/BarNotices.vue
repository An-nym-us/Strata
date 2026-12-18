<script>
// The bell and the clock in the top bar: what others wrote to the person, and what they have to do.
// The inbox itself is read when the bell's list opens; the numbers are looked at once a minute.
import { computed, onBeforeUnmount, onMounted, ref } from 'vue'
import { useRouter } from 'vue-router'

import { api } from '../server/api.js'
import { cutNames, dueOf } from './chatter.js'
import { inbox, keepLooking, look, recordRoute } from './inbox.js'
import { useLive } from '../server/live.js'
import { formatMoment } from '../server/moments.js'
import { attempt } from '../shared/store.js'
import { t } from '../shared/texts.js'

export default {
  name: 'BarNotices',
  setup() {
    const router = useRouter()
    const looking = keepLooking()
    const entries = ref(null)
    const unread = ref(true) // only what is unread, or everything
    const more = ref(false)
    // Something new for the person, or read elsewhere: the bell and the open list say it at once.
    const { ask, begin } = useLive(async () => {
      await follow()
      look()
      return entries.value && read()
    }, { atOnce: true })
    const follow = () => {
      begin()
      return ask('mail.notification', 'call/inbox', { ids: [], args: [true, 0] }, true).catch(() => null)
    }
    onMounted(() => {
      looking.start()
      return follow()
    })
    onBeforeUnmount(looking.stop)
    const due = computed(() => inbox.late + inbox.today)
    const short = (count) => (count > 99 ? '99+' : count)
    let asked = 0
    const read = (older = false) =>
      attempt(async () => {
        const turn = ++asked
        const got = JSON.parse(await api.call('mail.notification', [], 'inbox', [unread.value, older ? entries.value.at(-1).id : 0], true))
        if (turn === asked) { // not overtaken by a later question
          more.value = got.more
          entries.value = older ? [...entries.value, ...got.entries] : got.entries
        }
      })
    const only = (on) => {
      unread.value = on
      return read()
    }
    const why = (entry) => ({ mention: t('named you'), comment: t('wrote'), assigned: t('gave this to you'), undelivered: t('Your email did not arrive'), notice: t('has a notice about the server') })[entry.reason]
    // Away from the list first: it stays open while something in it has the focus.
    const leave = () => document.activeElement && document.activeElement.blur()
    const go = async (entry) => {
      leave()
      if (!entry.read) {
        await attempt(() => api.call('mail.notification', [entry.id], 'mark_read', []))
        look()
      }
      await router.push(recordRoute(entry.model, entry.res_id))
    }
    const open = (activity) => {
      leave()
      return router.push(recordRoute(activity.model, activity.res_id))
    }
    const clear = async () => {
      await attempt(() => api.call('mail.notification', [], 'mark_all_read', []))
      await Promise.all([read(), look()])
    }
    return { inbox, entries, unread, more, due, short, read, only, why, go, open, clear, look, dueOf, cutNames, formatMoment }
  },
}
</script>

<template>
<div class="bar-drop bar-notice" @mouseenter="look()" @focusin.once="look()">
  <button class="bar-link bar-icon" type="button" :title="t('What you have to do')" :aria-label="t('What you have to do')"><activity-icon icon="clock"></activity-icon><span v-if="due" :key="due" class="bar-count" :class="{ late: inbox.late }">{{ short(due) }}</span></button>
  <div class="bar-drop-list notice-list">
    <div class="notice-title"><b>{{ t('What you have to do') }}</b></div>
    <div class="notice-sums"><span class="late"><b>{{ inbox.late }}</b>{{ t('Late') }}</span><span class="today"><b>{{ inbox.today }}</b>{{ t('Today') }}</span><span class="planned"><b>{{ inbox.planned }}</b>{{ t('Later') }}</span></div>
    <div class="notice-scroll">
      <button v-for="one in inbox.activities" :key="one.model + one.id" class="notice" type="button" @click="open(one)"><span class="act-badge" :class="dueOf(one.date).tone"><activity-icon :icon="one.icon"></activity-icon></span><span class="notice-text"><b>{{ one.record }}</b><span>{{ one.summary || one.type }}</span></span><span class="notice-when" :class="dueOf(one.date).tone">{{ dueOf(one.date).text }}</span></button>
      <p v-if="!inbox.activities.length" class="muted notice-none">{{ t('Nothing planned for you.') }}</p>
    </div>
  </div>
</div>
<div class="bar-drop bar-notice" @mouseenter="read()" @focusin.once="read()">
  <button class="bar-link bar-icon" type="button" :title="t('Inbox')" :aria-label="t('Inbox')"><activity-icon icon="bell"></activity-icon><span v-if="inbox.unread" :key="inbox.unread" class="bar-count">{{ short(inbox.unread) }}</span></button>
  <div class="bar-drop-list notice-list">
    <div class="notice-title"><b>{{ t('Inbox') }}</b>
      <span class="notice-tabs"><button class="tab" :class="{ on: unread }" type="button" @click="only(true)">{{ t('Unread') }}</button><button class="tab" :class="{ on: !unread }" type="button" @click="only(false)">{{ t('All') }}</button></span>
      <button v-if="inbox.unread" class="act-tool" type="button" @click="clear">{{ t('Mark all read') }}</button>
    </div>
    <div class="notice-scroll">
      <button v-for="entry in entries || []" :key="entry.id" class="notice" :class="{ unread: !entry.read }" type="button" @click="go(entry)"><face-mark :name="entry.author"></face-mark><span class="notice-text"><span><b v-if="entry.reason !== 'undelivered'">{{ entry.author || t('The system') }}</b> <span :class="entry.reason">{{ why(entry) }}</span></span><b>{{ entry.record }}</b><span v-if="entry.body" class="notice-body"><template v-for="(part, at) in cutNames(entry.body, entry.mentions)" :key="at"><span v-if="part.name" class="msg-name">{{ part.name }}</span><template v-else>{{ part.text }}</template></template></span><time class="muted">{{ formatMoment(entry.date) }}</time></span></button>
      <p v-if="entries && !entries.length" class="muted notice-none">{{ unread ? t('All read.') : t('Nothing here yet.') }}</p>
      <button v-if="more" class="btn quiet" type="button" @click="read(true)">{{ t('Show older') }}</button>
    </div>
  </div>
</div>
</template>
