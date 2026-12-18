<script>
// One element of a form view, and through itself everything inside it:
// <form> <header> <sheet> <group> <notebook> <page> <field> <button>
// <separator> <label> <chatter>, and plain HTML an app wrote into its view.
import { computed, inject } from 'vue'

import { holds } from '../views/pyexpr.js'
import { labelFieldOf, labelOf } from './labels.js'

const HTML = new Set(['div', 'span', 'p', 'h1', 'h2', 'h3', 'h4', 'b', 'i', 'u', 'strong', 'em', 'small', 'ul', 'ol', 'li', 'hr', 'br'])
// <widget name="..."/>: a part of a form that is no field, by the component that draws it.
const WIDGETS = { user_access: 'user-access' }

export default {
  name: 'FormNode',
  props: { node: Object, inGroup: Boolean },
  setup(props) {
    const form = inject('form')
    const node = props.node
    const attrs = node.attrs || {}
    const hidden = computed(() => Boolean(node.tag) && holds(attrs.invisible, form.values))
    const field = computed(() => (node.tag === 'field' ? form.fields[attrs.name] : null))
    const required = computed(
      () => Boolean(field.value) && !field.value.readonly && !holds(attrs.readonly, form.values) && (field.value.required || holds(attrs.required, form.values)),
    )
    // A group of groups lays them side by side; a group of fields is a column of label and value.
    const outer = node.tag === 'group' && node.children.some((child) => child.tag === 'group')
    const wide = computed(() => !props.inGroup || attrs.nolabel === '1' || (field.value && field.value.type === 'one2many'))
    const pages = computed(() => (node.tag === 'notebook' ? node.children.filter((child) => child.tag === 'page' && !holds(child.attrs.invisible, form.values)) : []))
    const tabKey = node.tag === 'notebook' ? node.children.map((child) => (child.attrs && (child.attrs.name || child.attrs.string)) || '').join('|') : ''
    const page = computed(() => pages.value.find((candidate) => pageKey(candidate) === form.tabs[tabKey]) || pages.value[0] || null)
    const pageKey = (candidate) => candidate.attrs.name || candidate.attrs.string
    const showPage = (candidate) => (form.tabs[tabKey] = pageKey(candidate))
    const labelFor = computed(() => (node.tag === 'label' ? labelOf(node, form.fields) : null))
    const labelTarget = computed(() => (node.tag === 'label' ? labelFieldOf(node, form.fields, form.arch) : { field: null, attrs: {} }))
    const style = (attrs.class || '').includes('btn-primary') || (attrs.class || '').includes('oe_highlight') ? 'primary' : ''
    return { form, attrs, hidden, field, required, outer, wide, pages, page, pageKey, showPage, labelFor, labelTarget, style, HTML, WIDGETS }
  },
}
</script>

<template>
<template v-if="!node.tag">{{ node.text }}</template>
<template v-else-if="hidden"></template>
<chatter-panel v-else-if="node.tag === 'chatter'"></chatter-panel>
<div v-else-if="node.tag === 'form'" class="f-form" :class="{ 'with-chatter': node.children.some((child) => child.tag === 'chatter') }">
  <form-node v-for="(child, at) in node.children" :key="at" :node="child"></form-node>
</div>
<div v-else-if="node.tag === 'header'" class="f-header">
  <form-node v-for="(child, at) in node.children" :key="at" :node="child"></form-node>
</div>
<div v-else-if="node.tag === 'sheet'" class="f-sheet">
  <form-node v-for="(child, at) in node.children" :key="at" :node="child"></form-node>
</div>
<div v-else-if="node.tag === 'group' && outer" class="g-outer">
  <div v-if="attrs.string" class="g-title">{{ attrs.string }}</div>
  <form-node v-for="(child, at) in node.children" :key="at" :node="child" :in-group="child.tag !== 'group'"></form-node>
</div>
<div v-else-if="node.tag === 'group'" class="g-leaf">
  <div v-if="attrs.string" class="g-title">{{ attrs.string }}</div>
  <form-node v-for="(child, at) in node.children" :key="at" :node="child" in-group></form-node>
</div>
<div v-else-if="node.tag === 'notebook'" class="f-notebook">
  <div class="tabs" role="tablist">
    <button v-for="candidate in pages" :key="pageKey(candidate)" class="tab" :class="{ on: candidate === page }" role="tab" @click="showPage(candidate)">{{ candidate.attrs.string || candidate.attrs.name }}</button>
  </div>
  <div v-if="page" :key="pageKey(page)" class="tab-page">
    <form-node v-for="(child, at) in page.children" :key="pageKey(page) + at" :node="child"></form-node>
  </div>
</div>
<template v-else-if="node.tag === 'field'">
  <template v-if="!field"></template>
  <div v-else-if="wide" class="f-wide"><field-widget :node="node"></field-widget></div>
  <template v-else>
    <field-card tag="label" class="f-label" :class="{ required }" :field="field" :attrs="attrs" :model="form.model" :help="field.help || ''">{{ attrs.string || field.label }}</field-card>
    <div class="f-value"><field-widget :node="node"></field-widget></div>
  </template>
</template>
<button v-else-if="node.tag === 'button'" class="btn" :class="style" :disabled="form.busy || !['object', 'action'].includes(attrs.type)" :title="attrs.help || null" @click="form.press(node)">{{ attrs.string || attrs.name }}</button>
<div v-else-if="node.tag === 'separator'" class="f-separator">{{ attrs.string }}</div>
<component v-else-if="node.tag === 'widget' && WIDGETS[attrs.name]" :is="WIDGETS[attrs.name]"></component>
<field-card v-else-if="node.tag === 'label' && labelTarget.field" tag="label" class="f-label" :class="{ required: labelFor.required }" :field="labelTarget.field" :attrs="labelTarget.attrs" :model="form.model" :help="labelFor.help || ''">{{ labelFor.text }}</field-card>
<label v-else-if="node.tag === 'label'" class="f-label" :class="{ required: labelFor.required }" :title="labelFor.help">{{ labelFor.text }}</label>
<component v-else-if="HTML.has(node.tag)" :is="node.tag" :class="attrs.class || null">
  <form-node v-for="(child, at) in node.children" :key="at" :node="child"></form-node>
</component>
<template v-else>
  <form-node v-for="(child, at) in node.children || []" :key="at" :node="child" :in-group="inGroup"></form-node>
</template>
</template>
