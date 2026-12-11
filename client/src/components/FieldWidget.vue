<script>
// One field of a record, to read or to type in, by the field's type. It works
// with whatever form it is inside: the record's form, or a line of a list in it.
import { computed, inject } from 'vue'

import { digitsOf, formatValue, isNumber } from '../format.js'
import { holds } from '../pyexpr.js'
import { t } from '../texts.js'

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
      const text = formatValue(value.value, field.value)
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
    // The server writes a moment as "2026-03-01 20:00:00"; the browser's control wants a T in it.
    const moment = computed(() => (value.value ? String(value.value).slice(0, 16).replace(' ', 'T') : ''))
    const setMoment = (event) => set(event.target.value ? `${event.target.value.replace('T', ' ')}:00`.slice(0, 19) : null)
    const showNumber = (number) => formatValue(number, field.value)
    return { form, attrs, field, value, readonly, required, shown, showNumber, set, setNumber, setMoment, done, moment, isNumber, digitsOf }
  },
}
</script>

<template>
<span v-if="!field" class="muted">{{ attrs.name }}</span>
<div v-else-if="attrs.widget === 'statusbar' && field.selection" class="statusbar">
  <span v-for="choice in field.selection" :key="choice.value" class="status" :class="{ on: choice.value === value }">{{ choice.label }}</span>
</div>
<x2many-list v-else-if="field.type === 'one2many'" :node="node" :field="field" :readonly="readonly"></x2many-list>
<roles-picker v-else-if="field.type === 'many2many' && attrs.widget === 'roles'" :field="field" :model-value="value || []" :readonly="readonly" @update:model-value="set"></roles-picker>
<role-rights v-else-if="field.type === 'json' && attrs.widget === 'role_rights'" :value="value"></role-rights>
<many2many-tags v-else-if="field.type === 'many2many'" :field="field" :model-value="value || []" :readonly="readonly" :placeholder="attrs.placeholder" @update:model-value="set"></many2many-tags>
<many2one v-else-if="field.type === 'many2one'" :field="field" :model-value="value" :readonly="readonly" :required="required" :placeholder="attrs.placeholder" @update:model-value="set"></many2one>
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
<input v-else-if="field.type === 'datetime'" type="datetime-local" class="f-input" :value="moment" @change="setMoment">
<span v-else-if="field.type === 'binary' || field.type === 'json'" class="muted">{{ value == null ? '' : '(' + field.type + ')' }}</span>
<input v-else type="text" class="f-input" :value="value == null ? '' : value" :placeholder="attrs.placeholder" :maxlength="field.size || null" @input="set($event.target.value, false)" @change="done">
</template>
