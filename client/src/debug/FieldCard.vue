<script>
// The debug card of one field, around a form label or a list column header: pointing at it or
// focusing it shows the field's facts when debug mode is on, and leaving it or Escape hides them.
import { nextTick, onBeforeUnmount, ref, watch } from 'vue'

import { debugMode } from './debug-mode.js'
import { placeFieldCard } from './field-card.js'
import FieldFacts from './FieldFacts.vue'

let cardCount = 0

export default {
  name: 'FieldCard',
  components: { FieldFacts },
  props: {
    field: { type: Object, required: true },
    attrs: { type: Object, default: () => ({}) },
    model: { type: String, default: '' },
    tag: { type: String, default: 'span' },
    help: { type: String, default: '' },
  },
  setup(props) {
    const open = ref(false)
    const trigger = ref(null)
    const card = ref(null)
    const place = ref({ left: -10000, top: 0 })
    cardCount += 1
    const id = `field-card-${cardCount}`

    // Escape, scrolling and resizing are noticed wherever they happen while the card is open.
    function listen() {
      if (typeof window !== 'undefined' && typeof window.addEventListener === 'function') {
        window.addEventListener('keydown', pressKey, true)
        window.addEventListener('scroll', closeCard, true)
        window.addEventListener('resize', closeCard)
      }
    }
    function unlisten() {
      if (typeof window !== 'undefined' && typeof window.removeEventListener === 'function') {
        window.removeEventListener('keydown', pressKey, true)
        window.removeEventListener('scroll', closeCard, true)
        window.removeEventListener('resize', closeCard)
      }
    }
    function closeCard() {
      if (!open.value) {
        return
      }
      open.value = false
      unlisten()
    }
    function pressKey(event) {
      if (!open.value || event.key !== 'Escape') {
        return
      }
      event.preventDefault()
      event.stopPropagation()
      closeCard()
    }
    // The card is shown off screen for one tick, measured, then put beside its trigger.
    function measureCard() {
      const anchor = trigger.value
      const box = card.value
      if (!anchor || !box || typeof window === 'undefined') {
        return
      }
      place.value = placeFieldCard(
        anchor.getBoundingClientRect(),
        { width: box.offsetWidth, height: box.offsetHeight },
        { width: window.innerWidth, height: window.innerHeight },
      )
    }
    async function showCard() {
      if (!debugMode.on || open.value) {
        return
      }
      open.value = true
      listen()
      await nextTick()
      if (open.value) {
        measureCard()
      }
    }
    const enterCard = () => showCard()
    const focusCard = () => showCard()
    const leaveCard = () => closeCard()
    const blurCard = () => closeCard()
    watch(
      () => debugMode.on,
      (on) => {
        if (!on) {
          closeCard()
        }
      },
    )
    onBeforeUnmount(closeCard)
    return { open, trigger, card, place, id, debugMode, enterCard, leaveCard, focusCard, blurCard, pressKey }
  },
}
</script>

<template>
<component :is="tag" ref="trigger" class="field-card-anchor" :tabindex="debugMode.on ? 0 : null" :title="debugMode.on ? null : help || null"
  :aria-describedby="open && debugMode.on ? id : null" @mouseenter="enterCard" @mouseleave="leaveCard" @focusin="focusCard" @focusout="blurCard">
  <slot></slot>
  <Teleport to="body">
    <div v-if="open && debugMode.on" :id="id" ref="card" class="field-card" role="tooltip" :style="place">
      <field-facts :field="field" :attrs="attrs" :model="model"></field-facts>
    </div>
  </Teleport>
</component>
</template>

<style>
.field-card-anchor:focus-visible {
  outline: 2px solid var(--accent);
  outline-offset: 2px;
}
.field-card {
  position: fixed;
  z-index: 65;
  display: block;
  width: max-content;
  max-width: min(360px, calc(100vw - 24px));
  max-height: min(70vh, 520px);
  overflow-y: auto;
  border-radius: var(--radius);
  box-shadow: 0 12px 30px color-mix(in srgb, var(--bar) 45%, transparent);
}
</style>
