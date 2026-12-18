<script>
// The row of a list that is being typed in (rowediting.js): its cells are fields like those of a
// form, working on the row's values. A field that is only read stays drawn as the list draws it.
import { computed, onMounted, provide, reactive, ref } from 'vue'

import { isNumber } from '../shared/format.js'

const REACHED = 'input:not([disabled]), select:not([disabled]), textarea:not([disabled])'

export default {
  name: 'RowEditor',
  props: { editing: Object, columns: Array, fields: Object, model: String },
  setup(props) {
    const { row, set, react, next, discard } = props.editing
    const now = row.value
    const root = ref(null)
    provide(
      'form',
      reactive({
        model: props.model,
        fields: props.fields,
        values: now.values,
        id: now.id,
        locked: computed(() => now.busy),
        inLine: true,
        lines: {},
        lineFields: {},
        tabs: {},
        setValue: set,
        commit: react,
        settle: react,
        press() {},
      }),
    )
    const drawnOnly = (column) => column.field.readonly || column.field.type === 'one2many'
    const boxes = () => [...root.value.querySelectorAll(REACHED)]
    // The column the caret is in, for the row that follows.
    const columnOf = (element) => Math.max(0, [...root.value.children].indexOf(element.closest('td')) - 1)
    const enter = (event) => {
      if (event.target.tagName === 'TEXTAREA' && !event.ctrlKey) {
        return
      }
      event.preventDefault()
      const at = columnOf(event.target)
      event.target.blur() // the box says what was typed in it, and the model answers, before the row is saved
      next(at)
    }
    // Tab off the last box goes on to the next row, as Enter does.
    const tab = (event) => {
      if (event.target === boxes().pop()) {
        event.preventDefault()
        event.target.blur()
        next(0)
      }
    }
    onMounted(() => {
      const cell = root.value.children[now.at + 1]
      const box = (cell && cell.querySelector(REACHED)) || boxes()[0]
      if (box) {
        box.focus()
      }
    })
    return { now, root, drawnOnly, enter, tab, discard, isNumber }
  },
}
</script>

<template>
<tr ref="root" class="row-editing" :class="{ busy: now.busy }" @keydown.enter="enter" @keydown.tab.exact="tab" @keydown.esc="discard">
  <td class="check" aria-hidden="true">✎</td>
  <td v-for="column in columns" :key="column.name" :class="{ num: isNumber(column.field) }">
    <field-value v-if="drawnOnly(column)" :field="column.field" :attrs="column.node.attrs" :value="now.values[column.name]" :record="now.values"></field-value>
    <field-widget v-else :node="column.node"></field-widget>
  </td>
</tr>
</template>
