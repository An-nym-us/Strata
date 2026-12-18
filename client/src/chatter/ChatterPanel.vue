<script>
// The chatter of the record in a form (<chatter/> in its view): write a comment or a note, plan an
// activity, follow the record, and below it what was said and changed, day by day, the newest first.
// The form is drawn anew after each save, so what was read and typed is kept outside it: the
// messages with the form (`form.chat`), a text not sent yet with the session (`state.drafts`).
import { computed, inject, onBeforeUnmount, onMounted, reactive, ref, watch } from 'vue'

import { api, session } from '../server/api.js'
import { activityKinds, changesOf, clockOf, cutNames, daysOf, emailsOf, gathered, letterFor, newLetter, PAGE } from './chatter.js'
import { idsOf } from '../shared/format.js'
import { look } from './inbox.js'
import { useLive } from '../server/live.js'
import { formatMoment } from '../server/moments.js'
import { attempt, nameOf, offerUndo, state, sure } from '../shared/store.js'
import { t } from '../shared/texts.js'

const READ = ['kind', 'body', 'author_id', 'mentions', 'tracking', 'edited_on', 'create_date', 'activity', 'attachment_ids', 'emails', 'from_name', 'email_from', 'earlier']

export default {
  name: 'ChatterPanel',
  setup() {
    const form = inject('form')
    const { model, fields } = form
    const talks = Boolean(fields.message_ids)
    const plans = Boolean(fields.activity_ids)
    const chat = (form.chat = form.chat || reactive({ ready: false, messages: [], more: false, activities: [], followers: [], files: [], made: null }))
    const key = `${model},${form.id || 0}`
    state.drafts[key] = state.drafts[key] || newLetter()
    const letter = computed(() => state.drafts[key] || newLetter()) // what is being written; gone once somebody else logs in
    const offers = ref({ from: '', subject: '', people: [], contacts: false }) // whom it could go to by email
    const attaching = ref(letter.value.files.length > 0)
    const writing = ref('comment') // the open tab: 'comment' | 'note' | 'plan'
    const editing = ref(null) // the message being changed: { id, text, people }
    const busy = ref(false)
    const icons = ref({})
    const mine = computed(() => chat.followers.includes(session.user.uid))
    const shown = computed(() => Math.max(PAGE, chat.messages.length))

    const { ask, begin, state: live } = useLive(() => load({ quiet: true }), { atOnce: true, busy: () => Boolean(editing.value) })
    // Everything again, or with `older` the next page of messages below those there are. Only the
    // newest question is answered: what an earlier one finds is dropped, and a second press on
    // "Show older" waits for the first.
    let asked = 0
    let paging = false
    async function load({ older = false, quiet = false } = {}) {
      if (paging) {
        return
      }
      paging = older
      const turn = ++asked
      try {
        await fetched({ older, quiet }, () => turn === asked)
      } finally {
        paging = paging && !older
      }
    }
    async function fetched({ older, quiet }, newest) {
      if (!older) {
        begin()
      }
      const [messages, activities, about] = await Promise.all([
        talks && ask(`${model}.message`, 'search', { domain: [['res_id', '=', form.id]], fields: READ, limit: older ? PAGE : shown.value, offset: older ? chat.messages.length : 0 }, quiet),
        plans && !older && ask(`${model}.activity`, 'search', { domain: [['res_id', '=', form.id]], fields: ['activity_type_id', 'summary', 'note', 'date_deadline', 'user_id'] }, quiet),
        !older && ask(model, 'read', { ids: [form.id], fields: ['create_uid', 'create_date', ...(talks ? ['message_follower_ids', 'attachment_ids'] : [])] }, quiet),
      ])
      if (!newest()) {
        return
      }
      if (talks) {
        chat.messages = older ? [...chat.messages, ...messages.records] : messages.records
        chat.more = messages.more
      }
      if (!older) {
        chat.activities = activities ? activities.records : []
        chat.made = about.records[0] || null
        chat.followers = (chat.made && chat.made.message_follower_ids) || []
        chat.files = (chat.made && chat.made.attachment_ids) || []
      }
      chat.ready = true
    }
    const reload = () => attempt(() => load())
    onMounted(async () => {
      if (plans) {
        attempt(async () => (icons.value = Object.fromEntries((await activityKinds()).map((kind) => [kind.id, kind.icon]))))
      }
      if (form.id) {
        await reload()
        if (talks) {
          attempt(askReceivers)
        }
      }
    })

    // Asks the server, and shows what the record's chatter is then; the top bar looks again as well.
    const run = async (method, args = [], answer = []) => {
      busy.value = true
      const done = await attempt(async () => {
        answer.push(await api.call(model, [form.id], method, args))
        await load()
        return true
      })
      busy.value = false
      look()
      return Boolean(done)
    }
    // Whom the record's messages can go to by email. Those who took part before are chosen, until the writer has said.
    const askReceivers = async () => {
      offers.value = JSON.parse(await api.call(model, [form.id], 'message_recipients', []))
      if (!letter.value.asked) {
        Object.assign(letter.value, { asked: true, to: offers.value.from ? offers.value.people.filter((one) => one.ticked) : [] })
      }
    }
    // Sends what is written. While no email has gone out yet it can be taken back, and is then there to be changed.
    const post = async () => {
      const sent = { ...letter.value }
      const answer = []
      if (!(await run('message_send', [JSON.stringify(letterFor(sent, writing.value))], answer))) {
        return
      }
      const { id, emails, undo } = JSON.parse(answer[0])
      const to = writing.value === 'comment' ? sent.to : []
      state.drafts[key] = { ...newLetter(), text: letter.value.text === sent.text ? '' : letter.value.text } // what was typed meanwhile stays
      attaching.value = false
      if (emails) {
        const back = async () => {
          if (await run('message_undo', [id])) {
            state.drafts[key] = sent
            attaching.value = sent.files.length > 0
          }
        }
        offerUndo(t('On its way to {0}', to.map((one) => one.name).join(', ')), back, null, undo - 1)
        setTimeout(() => onScreen && load({ quiet: true }).catch(() => {}), (undo + 3) * 1000)
      }
      attempt(askReceivers)
    }
    const retry = (message) => run('message_retry', [message.id]).then((done) => done && setTimeout(() => onScreen && load({ quiet: true }).catch(() => {}), 3000))
    let onScreen = true
    onBeforeUnmount(() => (onScreen = false))
    const keep = async (text, people) => (await run('message_update', [editing.value.id, text, people])) && (editing.value = null)
    const drop = async (message) => (await sure(t('Delete this message? This cannot be undone.'), t('Delete'), true)) && run('message_delete', [message.id])
    const follow = () => run(mine.value ? 'message_unsubscribe' : 'message_subscribe')
    const planned = async () => {
      writing.value = 'comment'
      await changed()
    }
    const changed = async () => {
      await reload()
      look()
    }
    // The record's files are kept as they are added and taken off, one by one: others add to them too.
    const changeFiles = async (files) => {
      const [now, before] = [idsOf(files), idsOf(chat.files)]
      const gone = chat.files.filter((one) => !now.includes(one.id))
      if (gone.length && !(await sure(t('Delete {0}? This cannot be undone.', gone.map((one) => one.name).join(', ')), t('Delete'), true))) {
        return
      }
      const commands = [...now.filter((id) => !before.includes(id)).map((id) => [4, id]), ...gone.map((one) => [3, one.id])]
      await attempt(() => api.model(model, 'write', { ids: [form.id], values: { attachment_ids: commands } }))
      await reload()
    }
    // A change of nothing this person may see is none to them.
    const days = computed(() => daysOf(gathered(chat.messages).filter((one) => one.kind !== 'change' || changesOf(one.tracking, fields).length)))
    const own = (message) => ['comment', 'note'].includes(message.kind) && message.author_id && message.author_id.id === session.user.uid
    const edit = (message) => (editing.value = { id: message.id, text: message.body, people: [...(message.mentions || [])] })
    const whose = (message) => message.from_name || message.email_from || (message.author_id ? message.author_id.name : t('The system'))
    const names = computed(() => chat.followers.map((id) => ({ id, name: nameOf('res.users', id) })))
    return { form, fields, chat, talks, plans, letter, offers, attaching, retry, emailsOf, writing, editing, busy, icons, mine, days, names, load, post, keep, drop, follow, planned, changed, changeFiles, own, edit, whose, clockOf, cutNames, changesOf, formatMoment, attempt }
  },
}
</script>

<template>
<section class="chatter" :aria-label="t('Chatter')">
  <p v-if="!form.id" class="muted chatter-new">{{ t('Comments and activities start once the record is saved.') }}</p>
  <template v-else>
    <div class="chatter-tabs">
      <template v-if="talks">
        <button class="tab" :class="{ on: writing === 'comment' }" type="button" @click="writing = 'comment'">{{ t('Comment') }}</button>
        <button class="tab" :class="{ on: writing === 'note' }" type="button" :title="t('A note tells only the people it names.')" @click="writing = 'note'">{{ t('Note') }}</button>
      </template>
      <button v-if="plans && !form.locked" class="tab" :class="{ on: writing === 'plan' }" type="button" @click="writing = 'plan'">{{ t('Activity') }}</button>
      <div v-if="talks" class="chatter-follow">
        <div v-if="names.length" class="faces followers" :title="t('Followers')"><face-mark v-for="one in names.slice(0, 4)" :key="one.id" :name="one.name" model="res.users" :id="one.id"></face-mark><span v-if="names.length > 4" class="face more" :title="names.slice(4).map((one) => one.name).join(', ')">+{{ names.length - 4 }}</span></div>
        <button class="btn quiet follow" :class="{ on: mine }" type="button" :disabled="busy || !chat.ready" :aria-pressed="mine" :aria-label="t('Follow')" :title="mine ? t('You follow this record: press to stop') : t('Follow: comments on this record come to your inbox')" @click="follow"><activity-icon icon="eye"></activity-icon></button>
      </div>
    </div>
    <div :key="writing === 'plan' ? 'plan' : 'write'" class="chatter-top" :class="writing">
      <activity-plan v-if="writing === 'plan'" :model="form.model" :id="form.id" @done="planned" @cancel="writing = 'comment'"></activity-plan>
      <chatter-writer v-else-if="talks" v-model="letter.text" :model="form.model" :id="form.id" :people="letter.people" :busy="busy" attaches :filled="letter.files.length > 0"
        :hint="writing === 'note' ? t('Write a note for whoever opens this record...') : t('Write to the followers...')" :label="writing === 'note' ? t('Write note') : t('Send')" @send="post" @attach="attaching = !attaching">
        <files-field v-if="attaching || letter.files.length" v-model="letter.files" several></files-field>
        <chatter-receivers v-if="writing === 'comment' && offers.from" :record="form" :letter="letter" :offers="offers" :about="offers.subject"></chatter-receivers>
      </chatter-writer>
    </div>
    <div v-if="talks && chat.ready && (!form.locked || chat.files.length)" class="chatter-files">
      <h3 class="chatter-title">{{ t('Files') }}<span v-if="chat.files.length" class="chatter-count">{{ chat.files.length }}</span></h3>
      <files-field several :model-value="chat.files" :readonly="form.locked" @update:model-value="changeFiles"></files-field>
    </div>
    <div v-if="chat.activities.length" class="chatter-acts">
      <h3 class="chatter-title">{{ t('Planned activities') }}</h3>
      <transition-group name="act"><activity-card v-for="one in chat.activities" :key="one.id" :model="form.model" :id="form.id" :activity="one" :icon="icons[one.activity_type_id.id]" :may="!form.locked" @changed="changed"></activity-card></transition-group>
    </div>
    <div v-if="!chat.ready" class="chatter-wait" aria-hidden="true"><i></i><i></i><i></i></div>
    <div v-else class="chatter-days">
      <section v-for="day in days" :key="day.day">
        <h3 class="chatter-day"><span>{{ day.title }}</span></h3>
        <transition-group name="msg">
          <article v-for="message in day.messages" :key="message.id" class="msg" :class="message.kind">
            <face-mark :name="whose(message)" model="res.users" :id="message.author_id ? message.author_id.id : 0"></face-mark>
            <div class="msg-body">
              <div class="msg-head"><b>{{ whose(message) }}</b><span v-if="message.email_from" class="msg-kind email" :title="t('This came by email. Anybody can write any name into an email.')">{{ t('By email') }}</span><time :title="formatMoment(message.create_date)">{{ clockOf(message.create_date) }}</time><span v-if="message.kind === 'note'" class="msg-kind">{{ t('Note') }}</span><span v-if="message.edited_on" class="muted" :title="formatMoment(message.edited_on)">{{ t('edited') }}</span>
                <span v-if="own(message) && !(editing && editing.id === message.id)" class="msg-tools"><button type="button" @click="edit(message)">{{ t('Edit') }}</button><button type="button" @click="drop(message)">{{ t('Delete') }}</button></span>
              </div>
              <chatter-writer v-if="editing && editing.id === message.id" v-model="editing.text" :model="form.model" :id="form.id" :people="editing.people" :busy="busy" :hint="t('Write to the followers...')" :label="t('Save')" focused cancels @send="keep" @cancel="editing = null"></chatter-writer>
              <div v-else-if="message.kind === 'change'" class="msg-changes">
                <div v-for="one in changesOf(message.tracking, fields)" :key="one.name" class="msg-change"><span class="msg-field">{{ one.label }}</span><span class="msg-old">{{ one.old || t('None') }}</span><span class="msg-arrow" aria-hidden="true">→</span><span class="msg-now">{{ one.now || t('None') }}</span></div>
              </div>
              <div v-else-if="message.kind === 'done' && message.activity" class="msg-done"><activity-icon :icon="message.activity.icon"></activity-icon><span><b>{{ message.activity.type }}</b> {{ t('done') }}<template v-if="message.activity.summary">: {{ message.activity.summary }}</template></span><p v-if="message.activity.feedback">{{ message.activity.feedback }}</p></div>
              <p v-else class="msg-text"><template v-for="(part, at) in cutNames(message.body || '', message.mentions)" :key="at"><span v-if="part.name" class="msg-name">{{ part.name }}</span><template v-else>{{ part.text }}</template></template></p>
              <details v-if="message.earlier" class="msg-earlier"><summary>{{ t('Earlier letters') }}</summary><p class="msg-text">{{ message.earlier }}</p></details>
              <files-field v-if="(message.attachment_ids || []).length" class="msg-files" several readonly :model-value="message.attachment_ids"></files-field>
              <ul v-if="emailsOf(message).length" class="msg-emails">
                <li v-for="(one, at) in emailsOf(message)" :key="at" :class="one.tone"><span class="msg-email-mark" aria-hidden="true"></span><b>{{ one.name }}</b> {{ one.words }}</li>
                <li v-if="own(message) && emailsOf(message).some((one) => one.tone === 'failed')"><button class="btn link" type="button" :disabled="busy" @click="retry(message)">{{ t('Try again') }}</button></li>
              </ul>
            </div>
          </article>
        </transition-group>
      </section>
      <button v-if="chat.more" class="btn quiet chatter-more" type="button" @click="attempt(() => load({ older: true }))">{{ t('Show older') }}</button>
      <p v-else-if="chat.made && chat.made.create_date" class="muted chatter-made">{{ t('Created by {0} on {1}', chat.made.create_uid ? chat.made.create_uid.name : t('The system'), formatMoment(chat.made.create_date)) }}</p>
    </div>
  </template>
</section>
</template>
