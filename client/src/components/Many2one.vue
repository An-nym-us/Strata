<script>
// A many2one field: the record's name, and a box that finds another record by typing.
import { computed } from 'vue'

import { nameOf, rememberName } from '../store.js'
import { useMatches } from './matches.js'

export default {
  name: 'Many2one',
  props: { field: Object, modelValue: [Object, Number], readonly: Boolean, required: Boolean, placeholder: String },
  emits: ['update:modelValue'],
  setup(props, { emit }) {
    const matches = useMatches(() => props.field.model, () => [])
    const name = computed(() => {
      const value = props.modelValue
      if (!value) {
        return ''
      }
      return typeof value === 'object' ? value.name || nameOf(props.field.model, value.id) : nameOf(props.field.model, value)
    })
    const pick = (pair) => {
      rememberName(props.field.model, pair[0], pair[1])
      emit('update:modelValue', { id: pair[0], name: pair[1] })
      matches.state.open = false
      matches.state.typed = ''
    }
    const clear = () => emit('update:modelValue', null)
    const typing = (event) => {
      matches.state.typed = event.target.value
      matches.state.open = true
      matches.ask()
    }
    const focus = () => {
      matches.state.typed = ''
      matches.show()
    }
    const enter = () => {
      if (matches.state.open && matches.state.found[matches.state.at]) {
        pick(matches.state.found[matches.state.at])
      }
    }
    return { name, matches: matches.state, hide: matches.hide, move: matches.move, pick, clear, typing, focus, enter }
  },
}
</script>

<template>
<span v-if="readonly" class="f-read">{{ name }}</span>
<div v-else class="rel">
  <input type="text" class="f-input" :value="matches.open ? matches.typed : name" :placeholder="matches.open && name ? name : placeholder"
    @focus="focus" @input="typing" @blur="hide" @keydown.down.prevent="move(1)" @keydown.up.prevent="move(-1)" @keydown.enter.prevent="enter" @keydown.esc="matches.open = false">
  <button v-if="modelValue && !required" class="rel-clear" type="button" aria-label="Clear" @click="clear">×</button>
  <div v-if="matches.open && matches.found.length" class="rel-list">
    <div v-for="(pair, at) in matches.found" :key="pair[0]" class="rel-item" :class="{ on: at === matches.at }" @mousedown.prevent="pick(pair)">{{ pair[1] }}</div>
  </div>
</div>
</template>
