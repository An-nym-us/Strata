<script>
// A record's value as a list's cell or a board's card shows it, by the field's type and the view's
// widget: tags in their colours, faces of the people, stars, "in 3 days", a state's round mark.
// Stars, states and colours can be changed right there (`may`): `change` says the new value.
import { computed, onBeforeUnmount, ref } from 'vue'

import { dueOf } from '../chatter.js'
import { formatValue, precisionOf } from '../format.js'
import { markOf } from '../states.js'
import { nameOf, tintOf } from '../store.js'
import { t } from '../texts.js'
import { remaining } from '../words.js'

const FACES = 3 // people shown before "+2"
export const TINTS = 12

export default {
  name: 'FieldValue',
  props: { field: Object, attrs: { type: Object, default: () => ({}) }, value: null, record: Object, may: Boolean },
  emits: ['change'],
  setup(props, { emit }) {
    const widget = computed(() => props.attrs.widget || (props.field.type === 'many2many' ? 'many2many_tags' : ''))
    const open = ref(false)
    const root = ref(null)
    const ids = computed(() => (Array.isArray(props.value) ? props.value : props.value ? [props.value.id || props.value] : []))
    const label = (id) => (props.value && props.value.id === id && props.value.name) || nameOf(props.field.model, id)
    const people = computed(() => ids.value.slice(0, FACES).map((id) => ({ id, name: label(id) })))
    const levels = computed(() => (props.field.selection || []).slice(1))
    const level = computed(() => (props.field.selection || []).findIndex((choice) => choice.value === props.value))
    const days = computed(() => remaining(props.value))
    const due = computed(() => dueOf(props.value))
    const choiceOf = computed(() => (props.field.selection || []).find((choice) => choice.value === props.value) || { label: '' })
    const text = computed(() => {
      const shown = formatValue(props.value, props.field, precisionOf(props.attrs))
      return props.field.type === 'boolean' ? t(shown) : props.field.type === 'html' ? shown.replace(/<[^>]*>/g, ' ').replace(/\s+/g, ' ').trim() : shown
    })
    const set = (value) => {
      open.value = false
      if (value !== props.value) {
        emit('change', value)
      }
    }
    // A star pressed again goes one down, as in Odoo.
    const star = (at) => props.may && set(level.value === at + 1 ? props.field.selection[at].value : levels.value[at].value)
    const away = (event) => root.value && !root.value.contains(event.target) && shut()
    const shut = () => {
      open.value = false
      window.removeEventListener('pointerdown', away, true)
    }
    const toggle = () => {
      open.value = !open.value && props.may
      window[open.value ? 'addEventListener' : 'removeEventListener']('pointerdown', away, true)
    }
    onBeforeUnmount(shut)
    return { widget, open, root, ids, label, people, levels, level, days, due, choiceOf, text, set, star, toggle, markOf, tintOf, FACES, TINTS }
  },
}
</script>

<template>
<span v-if="widget === 'many2many_tags'" class="fv-tags"><span v-for="id in ids" :key="id" class="tag" :class="'tint-' + (tintOf(field, id) % TINTS)">{{ label(id) }}</span></span>
<span v-else-if="widget === 'many2many_avatar_user' || widget === 'many2one_avatar_user'" class="faces">
  <face-mark v-for="one in people" :key="one.id" :name="one.name"></face-mark>
  <span v-if="ids.length > FACES" class="face more">+{{ ids.length - FACES }}</span>
</span>
<span v-else-if="widget === 'priority'" class="stars" :class="{ may }" @click.stop>
  <button v-for="(one, at) in levels" :key="one.value" class="star" :class="{ on: at < level }" type="button" :disabled="!may" :title="one.label" :aria-label="one.label" @click.stop="star(at)">{{ at < level ? '★' : '☆' }}</button>
</span>
<span v-else-if="widget === 'remaining_days'" class="days" :class="{ late: days.late, soon: days.soon }" :title="text">{{ days.text }}</span>
<span v-else-if="widget === 'next_activity'" class="next-act"><span v-if="value" class="next-act-due" :class="due.tone" :title="t('Next activity: {0}', text)"><activity-icon icon="clock"></activity-icon>{{ due.text }}</span></span>
<span v-else-if="field.type === 'selection' && (widget === 'state_selection' || widget === 'project_task_state_selection')" ref="root" class="state" @click.stop>
  <button class="state-mark" :class="markOf(value).tone" type="button" :disabled="!may" :title="choiceOf.label" :aria-label="choiceOf.label" @click.stop="toggle">{{ markOf(value).mark }}</button>
  <span v-if="open" class="state-list">
    <button v-for="one in field.selection" :key="one.value" class="state-item" :class="{ on: one.value === value }" type="button" @click.stop="set(one.value)"><span class="state-mark" :class="markOf(one.value).tone">{{ markOf(one.value).mark }}</span>{{ one.label }}</button>
  </span>
</span>
<span v-else-if="widget === 'kanban_color_picker' || widget === 'color_picker'" class="swatches" @click.stop>
  <button v-for="at in TINTS" :key="at" class="swatch" :class="['tint-' + (at - 1), { on: (value || 0) % TINTS === at - 1 }]" type="button" :disabled="!may" :aria-label="t('Colour {0}', at - 1)" @click.stop="set(at - 1)"></button>
</span>
<template v-else>{{ text }}</template>
</template>
