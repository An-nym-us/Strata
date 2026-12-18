<script>
// A button that opens a list of fields to choose from: what a chart or a pivot table is measured
// or grouped by. A date opens into its parts (year, month ...). With many fields one can type.
import { computed, onBeforeUnmount, ref } from 'vue'

import { partName } from './measures.js'
import { t } from '../shared/texts.js'

const MANY = 10 // more than this and there is a box to type in

export default {
  name: 'FieldMenu',
  // options: [{ name, label, parts: [] }], a part being one of a date's or { name, label }, '' for the option itself; chosen: their texts ("date:month"); several: stays open, for ticking more than one.
  props: { options: Array, chosen: { type: Array, default: () => [] }, none: String, title: String, several: Boolean, quiet: Boolean },
  emits: ['pick'],
  setup(props, { emit }) {
    const root = ref(null)
    const open = ref(false)
    const typed = ref('')
    const part = ref('') // the date whose parts are open
    const away = (event) => {
      if (root.value && !root.value.contains(event.target)) {
        toggle(false)
      }
    }
    const toggle = (to = !open.value) => {
      open.value = to
      typed.value = ''
      part.value = ''
      window[to ? 'addEventListener' : 'removeEventListener']('pointerdown', away, true)
    }
    onBeforeUnmount(() => window.removeEventListener('pointerdown', away, true))
    const shown = computed(() => props.options.filter((option) => option.label.toLowerCase().includes(typed.value.trim().toLowerCase())))
    const isOn = (option) => props.chosen.some((text) => text === option.name || text.startsWith(`${option.name}:`))
    const choose = (text) => {
      emit('pick', text)
      if (!props.several) {
        toggle(false)
      }
    }
    const partsOf = (option) => option.parts || []
    const press = (option) => {
      if (partsOf(option).length) {
        part.value = part.value === option.name ? '' : option.name
      } else {
        choose(option.name)
      }
    }
    const searching = computed(() => props.options.length > MANY)
    return { root, open, typed, part, toggle, shown, isOn, choose, partsOf, press, partName, searching }
  },
}
</script>

<template>
<span ref="root" class="field-menu" @keyup.esc="toggle(false)">
  <button :class="quiet ? 'pivot-open' : 'btn'" type="button" aria-haspopup="true" :aria-expanded="open" :title="title" :aria-label="title" @click="toggle()"><slot></slot></button>
  <transition name="drop">
    <span v-if="open" class="field-list" role="menu">
      <input v-if="searching" v-model="typed" v-focus class="f-input" type="search" :placeholder="t('Search...')" :aria-label="t('Search...')">
      <span class="field-scroll">
        <button v-if="none && !typed" class="sp-item" type="button" role="menuitem" @click="choose('')">{{ none }}</button>
        <template v-for="option in shown" :key="option.name">
          <button class="sp-item" :class="{ on: isOn(option) }" type="button" role="menuitem" :aria-expanded="partsOf(option).length ? part === option.name : undefined" @click="press(option)">{{ option.label }}<span v-if="partsOf(option).length" class="field-more" :class="{ open: part === option.name }">›</span></button>
          <span v-if="part === option.name" class="field-parts">
            <button v-for="by in option.parts" :key="by.name || by" class="chip" :class="{ on: chosen.includes(option.name + ':' + by) }" type="button" role="menuitem" @click="choose(option.name + ':' + (by.name || by))">{{ by.label || partName(by) || option.label }}</button>
          </span>
        </template>
      </span>
    </span>
  </transition>
</span>
</template>
