<script>
// Who a comment goes to by email besides the followers: the people the server names for the record, with the reason why
// each is offered, other contacts, and addresses typed in. Nobody is chosen for the writer who was not part of the
// conversation before. `letter` is the text being written, kept by the chatter: { to, subject, ... }.
import { computed } from 'vue'

import { api } from '../server/api.js'
import { addressIn, sameReceiver } from './chatter.js'
import { printedFile } from '../documents/printing.js'
import { attempt, notify } from '../shared/store.js'
import { t } from '../shared/texts.js'
import { useMatches } from '../shared/matches.js'

export default {
  name: 'ChatterReceivers',
  props: { record: Object, letter: Object, offers: Object, about: String },
  setup(props) {
    const offered = computed(() => [...props.offers.people, ...props.letter.to.filter((one) => !props.offers.people.some((other) => sameReceiver(one, other)))])
    const chosen = (one) => props.letter.to.some((other) => sameReceiver(one, other))
    const turn = (one) => {
      if (!one.id || one.email || chosen(one)) {
        props.letter.to = chosen(one) ? props.letter.to.filter((other) => !sameReceiver(one, other)) : [...props.letter.to, one]
      } else {
        notify(t('{0} has no email address. Add one to the contact first.', one.name))
      }
    }
    const add = (one) => {
      if (!chosen(one)) {
        props.letter.to = [...props.letter.to, one]
      }
      matches.state.typed = ''
      matches.state.open = false
    }
    const matches = useMatches(() => 'res.partner', () => props.letter.to.map((one) => one.id).filter(Boolean), () => [['email', '!=', false]])
    const typing = (event) => {
      matches.state.typed = event.target.value
      if (props.offers.contacts) {
        matches.state.open = Boolean(matches.state.typed.trim())
        matches.ask()
      }
    }
    const pick = ([id, name]) => add({ id, name, email: '', reason: 'added' })
    // An address typed whole is taken as it is, whatever contacts are still offered for it.
    const enter = (event) => {
      const address = addressIn(matches.state.typed)
      if (address) {
        event.preventDefault()
        event.stopPropagation()
        add({ id: 0, name: address, email: address, reason: 'added' })
      } else {
        matches.enter(event, pick)
      }
    }
    const leave = () => {
      const address = addressIn(matches.state.typed)
      return address ? add({ id: 0, name: address, email: address, reason: 'added' }) : matches.hide()
    }
    const why = (one) => ({ customer: t('The customer of this record'), 'took part': t('Took part in this conversation'), added: t('Added by you') })[one.reason]
    // A ready-made text takes the place of nothing that was written: it stands below that.
    const useText = (id) =>
      attempt(async () => {
        const made = JSON.parse(await api.call(props.record.model, [props.record.id], 'message_text', [Number(id), props.letter.to.map((one) => one.id).filter(Boolean)]))
        props.letter.text = [props.letter.text.trim(), made.text].filter(Boolean).join('\n\n')
        props.letter.subject = props.letter.subject || made.subject
      })
    // The record's own document beside the text, as the customer would get it printed.
    const attach = (one) => attempt(async () => props.letter.files.push(await printedFile(props.record.model, props.record.id, one.id)))
    const texts = computed(() => (props.offers.texts || []).map((one) => ({ name: String(one.id), label: one.name })))
    const words = computed(() => (props.offers.contacts ? t('Contact or address') : t('Address')))
    return { attach, texts, useText, offered, chosen, turn, matches: matches.state, typing, pick, enter, leave, escape: matches.escape, move: matches.move, why, words }
  },
}
</script>

<template>
<div class="receivers">
  <div class="receivers-row">
    <span class="receivers-title"><svg viewBox="0 0 16 16" aria-hidden="true"><path d="M1.5 3.5h13v9h-13zM1.5 4l6.500 5 6.500-5"/></svg>{{ t('By email to') }}</span>
    <button v-for="one in offered" :key="one.id || one.email" class="receiver" :class="{ on: chosen(one) }" type="button" :aria-pressed="chosen(one)" :title="[why(one), one.email].filter(Boolean).join(' · ')" @click="turn(one)"><span class="receiver-mark" aria-hidden="true"></span>{{ one.name }}</button>
    <span class="rel receiver-add">
      <input type="text" class="f-input" :value="matches.typed" :placeholder="'+ ' + words" :aria-label="words" @input="typing" @blur="leave" @keydown.enter="enter" @keydown.down.prevent="move(1)" @keydown.up.prevent="move(-1)" @keydown.esc="escape">
      <div v-if="matches.open && matches.found.length" class="rel-list">
        <div v-for="(pair, at) in matches.found" :key="pair[0]" class="rel-item" :class="{ on: at === matches.at }" @mousedown.prevent="pick(pair)">{{ pair[1] }}</div>
      </div>
    </span>
    <button v-for="one in record.documents" :key="one.id" class="btn quiet receivers-print" type="button" :title="t('Attach {0} as a PDF', one.name)" @click="attach(one)">+ {{ one.name }}</button>
    <field-menu v-if="texts.length" class="receivers-texts" :options="texts" @pick="useText">{{ t('Ready-made text') }} ▾</field-menu>
  </div>
  <transition name="unfold">
    <div v-if="letter.to.length && (letter.text.trim() || letter.files.length || letter.subject)" class="receivers-letter">
      <input v-model="letter.subject" type="text" class="f-input" :placeholder="t('Subject: {0}', about)" :aria-label="t('Subject')">
      <p class="muted receivers-from">{{ t('From {0}', offers.from) }}</p>
    </div>
  </transition>
</div>
</template>
