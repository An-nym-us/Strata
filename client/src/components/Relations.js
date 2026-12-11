// Fields that point at other records: one (many2one) or several shown as tags
// (many2many). Records are found by typing: a few matches are asked for, never
// the whole table.
import { computed, reactive } from 'vue'

import { api } from '../api.js'
import { nameOf, rememberName } from '../store.js'

const MATCHES = 8

// The list of matches under a box someone types in.
function useMatches(model, exclude) {
  const state = reactive({ open: false, typed: '', found: [], at: 0 })
  let timer = null
  let asked = 0
  const ask = () => {
    clearTimeout(timer)
    timer = setTimeout(async () => {
      const mine = ++asked
      try {
        const ids = exclude()
        const got = await api.model(model(), 'name_search', { name: state.typed, limit: MATCHES, domain: ids.length ? [['id', 'not in', ids]] : [] })
        if (mine === asked) {
          state.found = got.result
          state.at = 0
        }
      } catch {
        state.found = []
      }
    }, 150)
  }
  const show = () => {
    state.open = true
    ask()
  }
  const hide = () => setTimeout(() => (state.open = false), 150) // after a click on a match has landed
  const move = (by) => (state.at = Math.max(0, Math.min(state.found.length - 1, state.at + by)))
  return { state, ask, show, hide, move }
}

export const Many2one = {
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
  template: `
    <span v-if="readonly" class="f-read">{{ name }}</span>
    <div v-else class="rel">
      <input type="text" class="f-input" :value="matches.open ? matches.typed : name" :placeholder="matches.open && name ? name : placeholder"
        @focus="focus" @input="typing" @blur="hide" @keydown.down.prevent="move(1)" @keydown.up.prevent="move(-1)" @keydown.enter.prevent="enter" @keydown.esc="matches.open = false">
      <button v-if="modelValue && !required" class="rel-clear" type="button" aria-label="Clear" @click="clear">×</button>
      <div v-if="matches.open && matches.found.length" class="rel-list">
        <div v-for="(pair, at) in matches.found" :key="pair[0]" class="rel-item" :class="{ on: at === matches.at }" @mousedown.prevent="pick(pair)">{{ pair[1] }}</div>
      </div>
    </div>
  `,
}

export const Many2manyTags = {
  props: { field: Object, modelValue: Array, readonly: Boolean },
  emits: ['update:modelValue'],
  setup(props, { emit }) {
    const matches = useMatches(() => props.field.model, () => props.modelValue || [])
    const add = (pair) => {
      rememberName(props.field.model, pair[0], pair[1])
      emit('update:modelValue', [...(props.modelValue || []), pair[0]])
      matches.state.typed = ''
      matches.ask()
    }
    const remove = (id) => emit('update:modelValue', (props.modelValue || []).filter((other) => other !== id))
    const typing = (event) => {
      matches.state.typed = event.target.value
      matches.state.open = true
      matches.ask()
    }
    const enter = () => {
      if (matches.state.open && matches.state.found[matches.state.at]) {
        add(matches.state.found[matches.state.at])
      }
    }
    const label = (id) => nameOf(props.field.model, id)
    return { matches: matches.state, show: matches.show, hide: matches.hide, move: matches.move, add, remove, typing, enter, label }
  },
  template: `
    <div class="tags">
      <span v-for="id in modelValue || []" :key="id" class="tag">{{ label(id) }}<button v-if="!readonly" class="tag-x" type="button" aria-label="Remove" @click="remove(id)">×</button></span>
      <div v-if="!readonly" class="rel tags-add">
        <input type="text" class="f-input" :value="matches.typed" :placeholder="t('Search to add...')"
          @focus="show" @input="typing" @blur="hide" @keydown.down.prevent="move(1)" @keydown.up.prevent="move(-1)" @keydown.enter.prevent="enter" @keydown.esc="matches.open = false">
        <div v-if="matches.open && matches.found.length" class="rel-list">
          <div v-for="(pair, at) in matches.found" :key="pair[0]" class="rel-item" :class="{ on: at === matches.at }" @mousedown.prevent="add(pair)">{{ pair[1] }}</div>
        </div>
      </div>
    </div>
  `,
}
