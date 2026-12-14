<script>
// One field of a record, to read or to type in, by the field's type. It works
// with whatever form it is inside: the record's form, or a line of a list in it.
import { computed, inject } from 'vue'

import { digitsOf, formatValue, isNumber, precisionOf } from '../format.js'
import { fromBox, toBox } from '../moments.js'
import { holds, written } from '../pyexpr.js'
import { t } from '../texts.js'

// Widgets drawn alike in a form, a list and on a card.
const DRAWN = ['priority', 'state_selection', 'project_task_state_selection', 'color_picker', 'kanban_color_picker']

export default {
  name: 'FieldWidget',
  props: { node: Object },
  setup(props) {
    const form = inject('form')
    const attrs = props.node.attrs
    const name = attrs.name
    const field = computed(() => form.fields[name])
    const value = computed(() => form.values[name])
    const readonly = computed(() => form.locked || field.value.readonly || holds(attrs.readonly, form.values))
    const required = computed(() => field.value.required || holds(attrs.required, form.values))
    const shown = computed(() => {
      const text = formatValue(value.value, field.value, precisionOf(attrs))
      return field.value.type === 'boolean' ? t(text) : text
    })
    const set = (next, bDone = true) => {
      form.setValue(name, next)
      if (bDone) {
        form.commit(name)
      }
    }
    const setNumber = (event) => set(event.target.value === '' ? null : Number(event.target.value), false)
    const done = () => form.commit(name)
    // The server keeps a moment in UTC; the browser's control shows and takes it on the person's clock, to the second.
    const moment = computed(() => (value.value ? toBox(value.value) : ''))
    const setMoment = (event) => set(fromBox(event.target.value))
    const showNumber = (number) => formatValue(number, field.value)
    const within = () => written(attrs.domain, form.values, [])
    return { DRAWN, within, form, attrs, field, value, readonly, required, shown, showNumber, set, setNumber, setMoment, done, moment, isNumber, digitsOf }
  },
}
</script>

<template>
<span v-if="!field" class="muted">{{ attrs.name }}</span>
<stage-bar v-else-if="attrs.widget === 'statusbar' && (field.selection || field.type === 'many2one')" :field="field" :attrs="attrs" :value="value" :readonly="readonly"></stage-bar>
<field-value v-else-if="DRAWN.includes(attrs.widget)" :field="field" :attrs="attrs" :value="value" :may="!readonly" @change="set"></field-value>
<x2many-list v-else-if="field.type === 'one2many'" :node="node" :field="field" :readonly="readonly"></x2many-list>
<roles-picker v-else-if="field.type === 'many2many' && attrs.widget === 'roles'" :field="field" :model-value="value || []" :readonly="readonly" @update:model-value="set"></roles-picker>
<role-rights v-else-if="field.type === 'json' && attrs.widget === 'role_rights'" :value="value"></role-rights>
<many2many-tags v-else-if="field.type === 'many2many'" :field="field" :model-value="value || []" :readonly="readonly" :placeholder="attrs.placeholder" :within="within" @update:model-value="set"></many2many-tags>
<many2one v-else-if="field.type === 'many2one'" :field="field" :model-value="value" :readonly="readonly" :required="required" :placeholder="attrs.placeholder" :within="within" @update:model-value="set"></many2one>
<reference-field v-else-if="field.type === 'reference'" :field="field" :model-value="value" :readonly="readonly" :required="required" :placeholder="attrs.placeholder" @update:model-value="set"></reference-field>
<input v-else-if="field.type === 'boolean'" type="checkbox" class="f-check" :checked="!!value" :disabled="readonly" @change="set($event.target.checked)">
<count-up v-else-if="readonly && isNumber(field) && typeof value === 'number'" class="f-read num" :value="value" :show="showNumber" :digits="digitsOf(field)" :arrive="!form.inLine" :place="form.inLine ? '' : form.model + '/' + form.id + '/' + attrs.name"></count-up>
<span v-else-if="readonly" class="f-read" :class="{ num: isNumber(field) }">{{ shown }}</span>
<select v-else-if="field.type === 'selection'" class="f-input" :value="value == null ? '' : value" @change="set($event.target.value || null)">
  <option v-if="!required || value == null" value=""></option>
  <option v-for="choice in field.selection" :key="choice.value" :value="choice.value">{{ choice.label }}</option>
</select>
<textarea v-else-if="field.type === 'text' || field.type === 'html'" class="f-input" rows="3" :value="value == null ? '' : value" :placeholder="attrs.placeholder" @input="set($event.target.value, false)" @change="done"></textarea>
<input v-else-if="isNumber(field)" type="number" class="f-input num" :step="field.type === 'integer' ? 1 : 'any'" :value="value == null ? '' : value" :placeholder="attrs.placeholder" @input="setNumber" @change="done">
<input v-else-if="field.type === 'date'" type="date" class="f-input" :value="value || ''" @change="set($event.target.value || null)">
<input v-else-if="field.type === 'datetime'" type="datetime-local" step="1" class="f-input" :value="moment" @change="setMoment">
<span v-else-if="field.type === 'binary' || field.type === 'json'" class="muted">{{ value == null ? '' : '(' + field.type + ')' }}</span>
<input v-else type="text" class="f-input" :value="value == null ? '' : value" :placeholder="attrs.placeholder" :maxlength="field.size || null" @input="set($event.target.value, false)" @change="done">
</template>
