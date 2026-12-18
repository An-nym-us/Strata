<script>
import { computed, inject, provide, reactive } from 'vue'

import { isNumber } from '../shared/format.js'

// One line: its cells are fields like any others, working on the line's values.
export default {
  name: 'X2manyRow',
  props: { line: Object, columns: Array, fields: Object, model: String, editable: Boolean, removable: Boolean },
  emits: ['remove'],
  setup(props) {
    const parent = inject('form')
    provide(
      'form',
      reactive({
        model: props.model,
        fields: props.fields,
        values: props.line.values,
        parent,
        locked: computed(() => !props.editable),
        inLine: true, // a line's numbers do not count up from zero when it is drawn
        busy: computed(() => parent.busy),
        lines: {},
        lineFields: {},
        tabs: {},
        setValue(name, value) {
          props.line.values[name] = value
          parent.touched += 1
        },
        commit() {},
        press() {},
      }),
    )
    // A saved line opens in its own form, one screen deeper: a press anywhere on one that is only read, an arrow on one typed in.
    const opens = computed(() => Boolean(props.line.id && parent.openLink))
    const open = () => parent.openLink(props.model, props.line.id)
    const press = () => opens.value && !props.editable && open()
    return { isNumber, opens, open, press }
  },
}
</script>

<template>
<tr :class="{ 'record-row': opens && !editable }" @click="press">
  <td v-for="column in columns" :key="column.name" :class="{ num: isNumber(column.field) }"><field-widget :node="column.node"></field-widget></td>
  <td v-if="editable" class="line-x"><button v-if="opens" class="rel-open inline" type="button" :title="t('Open')" :aria-label="t('Open')" @click="open">→</button><button v-if="removable" class="tag-x" type="button" aria-label="Remove line" @click="$emit('remove')">×</button></td>
</tr>
</template>
