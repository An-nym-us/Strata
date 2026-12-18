<script>
// One element of a board's card, and through itself everything inside it: fields drawn by their
// widgets, plain HTML, and a condition (invisible="..."), which is Python over the
// record's values. No text of a record is ever read as HTML.
import { computed, inject } from 'vue'

import { holds } from '../views/pyexpr.js'

const HTML = new Set(['div', 'span', 'p', 'h1', 'h2', 'h3', 'h4', 'b', 'i', 'u', 'strong', 'em', 'small', 'ul', 'ol', 'li', 'hr', 'br', 'footer', 'aside', 'main', 'header'])

export default {
  name: 'KanbanNode',
  props: { node: Object, record: Object },
  setup(props) {
    const board = inject('board')
    const attrs = props.node.attrs || {}
    const values = computed(() => ({ ...props.record, context: board.names.context, uid: board.names.uid }))
    const hidden = computed(() => Boolean(props.node.tag) && holds(attrs.invisible, values.value))
    const field = props.node.tag === 'field' ? board.fields[attrs.name] : null
    const empty = computed(() => {
      const value = props.record[attrs.name]
      return value === null || value === undefined || value === '' || (Array.isArray(value) && !value.length)
    })
    return { board, attrs, hidden, field, empty, HTML }
  },
}
</script>

<template>
<template v-if="!node.tag">{{ node.text }}</template>
<template v-else-if="hidden"></template>
<template v-else-if="node.tag === 'field'">
  <span v-if="field && (!empty || (attrs.widget && (!field.file || attrs.widget === 'avatar')))" class="k-field" :class="[attrs.class || null, { cover: attrs.widget === 'attachment_image' }]"><field-value :field="field" :attrs="attrs" :value="record[attrs.name]" :record="record" :may="board.may.write && !field.readonly" @change="board.change(record, attrs.name, $event)"></field-value></span>
</template>
<button v-else-if="node.tag === 'a' || node.tag === 'button'" class="k-link" type="button" @click.stop="board.press(record, attrs)"><template v-if="attrs.string">{{ attrs.string }}</template><kanban-node v-for="(child, at) in node.children" :key="at" :node="child" :record="record"></kanban-node></button>
<component v-else-if="HTML.has(node.tag)" :is="node.tag" :class="attrs.class || null"><kanban-node v-for="(child, at) in node.children" :key="at" :node="child" :record="record"></kanban-node></component>
<template v-else><kanban-node v-for="(child, at) in node.children || []" :key="at" :node="child" :record="record"></kanban-node></template>
</template>
