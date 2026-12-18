<script>
// The compact card of one field's facts for debug mode: the rows field-facts.js works out from the field's
// description and the view's <field> attributes. It draws only what it is given and asks the server nothing.
import { computed } from 'vue'

import { fieldFacts } from './field-facts.js'

export default {
  name: 'FieldFacts',
  props: { field: { type: Object, required: true }, attrs: { type: Object, default: () => ({}) }, model: { type: String, default: '' } },
  setup(props) {
    const rows = computed(() => fieldFacts(props.field, props.attrs, props.model))
    return { rows }
  },
}
</script>

<template>
<dl v-if="rows.length" class="field-facts">
  <div v-for="row in rows" :key="row.key" class="field-facts-row">
    <dt>{{ row.label }}</dt>
    <dd>{{ row.value }}</dd>
  </div>
</dl>
</template>

<style>
.field-facts {
  display: grid;
  gap: 4px;
  margin: 0;
  padding: 10px 12px;
  border: 1px solid var(--line);
  border-radius: var(--radius);
  background: var(--paper);
  color: var(--ink);
  animation: field-facts-in 0.25s ease both;
}
.field-facts-row {
  display: grid;
  grid-template-columns: minmax(92px, auto) minmax(0, 1fr);
  gap: 10px;
  align-items: baseline;
}
.field-facts dt {
  color: var(--ink-soft);
  font-size: 12px;
}
.field-facts dd {
  margin: 0;
  min-width: 0;
  overflow-wrap: anywhere;
  font-family: ui-monospace, SFMono-Regular, Consolas, monospace;
  font-size: 12.5px;
}
@keyframes field-facts-in {
  from {
    opacity: 0;
    transform: translateY(4px);
  }
}
@media (prefers-reduced-motion: reduce) {
  .field-facts {
    animation: none;
  }
}
</style>
