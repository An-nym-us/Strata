<script>
// A record's value as a list's cell or a board's card shows it, by the field's type and the view's
// widget: tags in their colours, faces of the people, stars, "in 3 days", a state's round mark.
// Stars, states and colours can be changed right there when allowed (`may`, field and view
// readonly say no): `change` says the new value.
import { computed, onBeforeUnmount, ref } from 'vue'

import { dueOf } from '../chatter/chatter.js'
import { addressOf, look } from '../files/files.js'
import { formatValue, hoursText, precisionOf } from '../shared/format.js'
import { markOf } from '../shared/states.js'
import { nameOf, tintOf } from '../shared/store.js'
import { t } from '../shared/texts.js'
import { remaining } from '../shared/words.js'
import { holds } from '../views/pyexpr.js'

const FACES = 3 // people shown before "+2"
export const TINTS = 12

export default {
  name: 'FieldValue',
  props: { field: Object, attrs: { type: Object, default: () => ({}) }, value: null, record: Object, may: Boolean },
  emits: ['change'],
  setup(props, { emit }) {
    const widget = computed(() => (props.field.file ? props.field.file : props.attrs.widget) || (props.field.type === 'many2many' ? 'many2many_tags' : ''))
    const canChange = computed(() => props.may && !props.field.readonly && !holds(props.attrs.readonly, props.record || {}))
    const files = computed(() => [props.value || []].flat()) // of a field that holds files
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
      const shown = props.attrs.widget === 'float_time' ? hoursText(props.value) : formatValue(props.value, props.field, precisionOf(props.attrs))
      return props.field.type === 'boolean' ? t(shown) : props.field.type === 'html' ? shown.replace(/<[^>]*>/g, ' ').replace(/\s+/g, ' ').trim() : shown
    })
    const set = (value) => {
      open.value = false
      if (canChange.value && value !== props.value) {
        emit('change', value)
      }
    }
    // A star pressed again goes one down, as in Odoo.
    const star = (at) => canChange.value && set(level.value === at + 1 ? props.field.selection[at].value : levels.value[at].value)
    const away = (event) => root.value && !root.value.contains(event.target) && shut()
    const shut = () => {
      open.value = false
      window.removeEventListener('pointerdown', away, true)
    }
    const toggle = () => {
      if (!canChange.value) {
        return
      }
      open.value = !open.value
      window[open.value ? 'addEventListener' : 'removeEventListener']('pointerdown', away, true)
    }
    onBeforeUnmount(shut)
    return { addressOf, look, files, widget, canChange, open, root, ids, label, people, levels, level, days, due, choiceOf, text, set, star, toggle, markOf, tintOf, FACES, TINTS }
  },
}
</script>

<template>
<img v-if="widget === 'image' && files.length" class="fv-picture" :class="attrs.widget" :src="addressOf(files[0], 'small')" :alt="field.label" loading="lazy" draggable="false">
<face-mark v-else-if="attrs.widget === 'avatar'" class="fv-picture avatar" :name="(record && (record.name || record.display_name)) || ''"></face-mark>
<span v-else-if="field.file" class="fv-files"><button v-if="files.length && widget !== 'image'" type="button" :title="text" @click.stop="look(files)"><file-thumb :file="files[0]"></file-thumb>{{ files.length > 1 ? files.length : files[0].name }}</button></span>
<span v-else-if="widget === 'many2many_tags'" class="fv-tags"><span v-for="id in ids" :key="id" class="tag" :class="'tint-' + (tintOf(field, id) % TINTS)">{{ label(id) }}</span></span>
<span v-else-if="widget === 'many2many_avatar_user' || widget === 'many2one_avatar_user'" class="faces">
  <face-mark v-for="one in people" :key="one.id" :name="one.name" :model="field.pictured ? field.model : ''" :id="one.id"></face-mark>
  <span v-if="ids.length > FACES" class="face more">+{{ ids.length - FACES }}</span>
</span>
<span v-else-if="widget === 'job_progress'"><job-mark :progress="value" words></job-mark></span>
<span v-else-if="widget === 'priority'" class="stars" :class="{ may: canChange }" @click.stop>
  <button v-for="(one, at) in levels" :key="one.value" class="star" :class="{ on: at < level }" type="button" :disabled="!canChange" :title="one.label" :aria-label="one.label" @click.stop="star(at)">{{ at < level ? '★' : '☆' }}</button>
</span>
<span v-else-if="widget === 'remaining_days'" class="days" :class="{ late: days.late, soon: days.soon }" :title="text">{{ days.text }}</span>
<span v-else-if="widget === 'next_activity'" class="next-act"><span v-if="value" class="next-act-due" :class="due.tone" :title="t('Next activity: {0}', text)"><activity-icon icon="clock"></activity-icon>{{ due.text }}</span></span>
<span v-else-if="field.type === 'selection' && (widget === 'state_selection' || widget === 'project_task_state_selection')" ref="root" class="state" @click.stop>
  <button class="state-mark" :class="markOf(value).tone" type="button" :disabled="!canChange" :title="choiceOf.label" :aria-label="choiceOf.label" @click.stop="toggle">{{ markOf(value).mark }}</button>
  <span v-if="open" class="state-list">
    <button v-for="one in field.selection" :key="one.value" class="state-item" :class="{ on: one.value === value }" type="button" @click.stop="set(one.value)"><span class="state-mark" :class="markOf(one.value).tone">{{ markOf(one.value).mark }}</span>{{ one.label }}</button>
  </span>
</span>
<span v-else-if="widget === 'kanban_color_picker' || widget === 'color_picker'" class="swatches" @click.stop>
  <button v-for="at in TINTS" :key="at" class="swatch" :class="['tint-' + (at - 1), { on: (value || 0) % TINTS === at - 1 }]" type="button" :disabled="!canChange" :aria-label="t('Colour {0}', at - 1)" @click.stop="set(at - 1)"></button>
</span>
<template v-else>{{ text }}</template>
</template>
