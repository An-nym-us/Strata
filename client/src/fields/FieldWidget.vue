<script>
// One field of a record, to read or to type in, by the field's type. It works
// with whatever form it is inside: the record's form, or a line of a list in it.
import { computed, inject } from 'vue'

import { digitsOf, formatValue, hoursFrom, hoursText, isNumber, precisionOf } from '../shared/format.js'
import { fromBox, toBox } from '../server/moments.js'
import { session } from '../server/api.js'
import { languageName } from './letter-text.js'
import { holds, written } from '../views/pyexpr.js'
import { state } from '../shared/store.js'
import { t } from '../shared/texts.js'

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
      const text = attrs.widget === 'float_time' ? hoursText(value.value) : formatValue(value.value, field.value, precisionOf(attrs))
      return field.value.type === 'boolean' ? t(text) : text
    })
    const set = (next, bDone = true) => {
      form.setValue(name, next)
      if (bDone) {
        form.commit(name)
      }
    }
    const setNumber = (event) => set(event.target.value === '' ? null : Number(event.target.value), false)
    // What is typed as a time and is none leaves the hours as they were.
    const setHours = (event) => {
      const hours = hoursFrom(event.target.value)
      set(hours === null && event.target.value.trim() ? value.value : hours)
      event.target.value = hoursText(value.value)
    }
    const done = () => form.commit(name)
    // The server keeps a moment in UTC; the browser's control shows and takes it on the person's clock, to the second.
    const moment = computed(() => (value.value ? toBox(value.value) : ''))
    const setMoment = (event) => set(fromBox(event.target.value))
    const showNumber = (number) => formatValue(number, field.value)
    // Beside a password stands whether one is kept, in the field its options name: it never comes to the screen itself.
    const kept = computed(() => form.values[(/'kept':\s*'(\w+)'/.exec(attrs.options || '') || [])[1]])
    const within = () => written(attrs.domain, form.values, [])
    // The model a text for emails is used on, where the person may see such records: chosen beside the text, or in the form its line is in.
    const textOf = computed(() => {
      const place = [form, form.parent].find((one) => one && one.fields.model && one.values.model)
      return place && place.fields.model.selection.some((choice) => choice.value === place.values.model) ? place.values.model : ''
    })
    return { languageName, session, state, textOf, DRAWN, within, kept, form, attrs, field, value, readonly, required, shown, showNumber, set, setNumber, setHours, hoursText, setMoment, done, moment, isNumber, digitsOf }
  },
}
</script>

<template>
<span v-if="!field" class="muted">{{ attrs.name }}</span>
<stage-bar v-else-if="attrs.widget === 'statusbar' && (field.selection || field.type === 'many2one')" :field="field" :attrs="attrs" :value="value" :readonly="readonly"></stage-bar>
<document-look v-else-if="attrs.widget === 'document_look'" :field="field" :model-value="value" :readonly="readonly" @update:model-value="set"></document-look>
<span v-else-if="attrs.widget === 'color' && !readonly" class="f-color"><input type="color" :value="value || '#000000'" :aria-label="field.label" @input="set($event.target.value, false)" @change="done"><span class="muted">{{ value }}</span></span>
<picture-field v-else-if="field.file === 'image'" :class="attrs.class || null" :model-value="value" :readonly="readonly" :round="attrs.widget === 'avatar'" :label="field.label" @update:model-value="set"></picture-field>
<span v-else-if="attrs.widget === 'job_progress'" class="f-read"><job-mark :progress="value" words></job-mark></span>
<letter-text v-else-if="attrs.widget === 'letter_text'" :model-value="value || ''" :model="textOf" :single="field.type === 'char'" :readonly="readonly" :placeholder="attrs.placeholder" :label="field.label" @update:model-value="set($event || null, false)" @done="done"></letter-text>
<div v-else-if="attrs.widget === 'letter_example'" class="letter-example"><template v-if="value"><b>{{ value.split('\n\n')[0] }}</b>{{ value.split('\n\n').slice(1).join('\n\n') }}</template><span v-else class="muted">{{ t('There is no record to show it on yet.') }}</span></div>
<span v-else-if="attrs.widget === 'language' && !readonly" class="f-language"><input type="text" class="f-input" :value="value || ''" placeholder="fr" maxlength="12" list="languages" @input="set($event.target.value.trim() || null, false)" @change="done"><span class="muted">{{ value ? languageName(value, session.lang) || t('There is no such language.') : '' }}</span><datalist id="languages"><option v-for="one in state.languages" :key="one" :value="one">{{ languageName(one, session.lang) }}</option></datalist></span>
<files-field v-else-if="field.file" :model-value="field.file === 'files' ? value || [] : value ? [value] : []" :several="field.file === 'files'" :readonly="readonly" :hint="attrs.placeholder" @update:model-value="set(field.file === 'files' ? $event : $event[0] || null)"></files-field>
<field-value v-else-if="DRAWN.includes(attrs.widget)" :field="field" :attrs="attrs" :value="value" :may="!readonly" @change="set"></field-value>
<x2many-list v-else-if="field.type === 'one2many'" :node="node" :field="field" :readonly="readonly"></x2many-list>
<roles-picker v-else-if="field.type === 'many2many' && attrs.widget === 'roles'" :field="field" :model-value="value || []" :readonly="readonly" @update:model-value="set"></roles-picker>
<role-rights v-else-if="field.type === 'json' && attrs.widget === 'role_rights'" :value="value"></role-rights>
<many2many-tags v-else-if="field.type === 'many2many'" :field="field" :model-value="value || []" :readonly="readonly" :placeholder="attrs.placeholder" :within="within" @update:model-value="set"></many2many-tags>
<many2one v-else-if="field.type === 'many2one'" :field="field" :model-value="value" :readonly="readonly" :required="required" :placeholder="attrs.placeholder" :within="within" @update:model-value="set"></many2one>
<reference-field v-else-if="field.type === 'reference'" :field="field" :model-value="value" :readonly="readonly" :required="required" :placeholder="attrs.placeholder" @update:model-value="set"></reference-field>
<input v-else-if="field.type === 'boolean'" type="checkbox" class="f-check" :checked="!!value" :disabled="readonly" @change="set($event.target.checked)">
<count-up v-else-if="readonly && isNumber(field) && attrs.widget !== 'float_time' && typeof value === 'number'" class="f-read num" :value="value" :show="showNumber" :digits="digitsOf(field)" :arrive="!form.inLine" :place="form.inLine ? '' : form.model + '/' + form.id + '/' + attrs.name"></count-up>
<span v-else-if="readonly" class="f-read" :class="{ num: isNumber(field) }">{{ shown }}</span>
<select v-else-if="field.type === 'selection'" class="f-input" :value="value == null ? '' : value" @change="set($event.target.value || null)">
  <option v-if="!required || value == null" value=""></option>
  <option v-for="choice in field.selection" :key="choice.value" :value="choice.value">{{ choice.label }}</option>
</select>
<textarea v-else-if="field.type === 'text' || field.type === 'html'" class="f-input" rows="3" :value="value == null ? '' : value" :placeholder="attrs.placeholder" @input="set($event.target.value, false)" @change="done"></textarea>
<input v-else-if="attrs.widget === 'float_time'" type="text" class="f-input num" :value="hoursText(value)" placeholder="0:00" @change="setHours">
<input v-else-if="isNumber(field)" type="number" class="f-input num" :step="field.type === 'integer' ? 1 : 'any'" :value="value == null ? '' : value" :placeholder="attrs.placeholder" @input="setNumber" @change="done">
<input v-else-if="field.type === 'date'" type="date" class="f-input" :value="value || ''" @change="set($event.target.value || null)">
<input v-else-if="field.type === 'datetime'" type="datetime-local" step="1" class="f-input" :value="moment" @change="setMoment">
<span v-else-if="field.type === 'binary' || field.type === 'json'" class="muted">{{ value == null ? '' : '(' + field.type + ')' }}</span>
<input v-else-if="attrs.widget === 'password'" type="password" class="f-input" autocomplete="new-password" :value="value || ''" :placeholder="kept ? t('Kept, and never shown. Type to replace it.') : ''" @input="set($event.target.value, false)" @change="done">
<input v-else type="text" class="f-input" :value="value == null ? '' : value" :placeholder="attrs.placeholder" :maxlength="field.size || null" @input="set($event.target.value, false)" @change="done">
</template>
