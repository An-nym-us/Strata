<script>
// Edits the selected block's own props: heading level, text and tone; a rich-text document through
// the Tiptap editor; an image chosen or uploaded from the site's assets; section and card looks;
// and, for the root block, the page width (the page title and name live above the canvas).
import { computed } from 'vue'

import RichTextEditor from '../studio/RichTextEditor.vue'
import { t } from '../shared/texts.js'
import ImagePicker from './ImagePicker.vue'
import { blockLabel, propLabel, WEBSITE_BLOCKS } from './blocks.js'

export default {
  name: 'BlockInspector',
  components: { ImagePicker, RichTextEditor },
  props: {
    block: { type: Object, default: null },
    assets: { type: Array, default: () => [] },
    siteId: { type: Number, default: 0 },
    busy: { type: Boolean, default: false },
  },
  emits: ['change', 'linked'],
  setup(props, { emit }) {
    const definition = computed(() => (props.block && WEBSITE_BLOCKS[props.block.type]) || null)
    const isRoot = computed(() => Boolean(props.block && props.block.type === 'site.page'))
    const isImage = computed(() => Boolean(props.block && props.block.type === 'site.image'))
    const fieldNames = computed(() => {
      if (!definition.value) {
        return []
      }
      return Object.keys(definition.value.props || {}).filter((name) => !(isRoot.value && name === 'title'))
    })
    const heading = computed(() => (isRoot.value ? t('Page settings') : t('Edit {0}', blockLabel(props.block.type))))
    const assetOf = computed(() => (isImage.value ? props.block.props.asset : null))
    const specOf = (name) => (definition.value && definition.value.props[name]) || {}
    const choiceText = (value) => t(String(value).charAt(0).toUpperCase() + String(value).slice(1))
    const integerChoices = (spec) => {
      const choices = []
      for (let value = spec.min; value <= spec.max; value += 1) {
        choices.push(value)
      }
      return choices
    }
    const change = (changes) => {
      if (props.block) {
        emit('change', props.block.id, changes)
      }
    }
    const setText = (name, event) => change({ [name]: event.target.value })
    const setEnum = (name, event) => change({ [name]: event.target.value })
    const setInteger = (name, event) => change({ [name]: Number(event.target.value) })
    const setBoolean = (name, event) => change({ [name]: event.target.checked })
    const setRich = (content) => change({ content })
    const pickImage = (asset) => {
      const current = assetOf.value || { attachment_id: 0, alt: '', decorative: false }
      const alt = current.decorative ? '' : (current.alt || asset.alt || asset.name || t('Image'))
      change({ asset: { ...current, attachment_id: asset.attachment_id, alt } })
    }
    const imageLinked = (asset) => emit('linked', asset)
    const setAlt = (event) => {
      const current = assetOf.value
      if (current) {
        change({ asset: { ...current, alt: event.target.value } })
      }
    }
    const setDecorative = (event) => {
      const current = assetOf.value
      if (!current) {
        return
      }
      const decorative = event.target.checked
      const known = props.assets.find((asset) => asset.attachment_id === current.attachment_id)
      const alt = decorative ? '' : (current.alt || (known && (known.alt || known.name)) || t('Image'))
      change({ asset: { ...current, decorative, alt } })
    }
    return {
      definition, isRoot, isImage, fieldNames, heading, assetOf, specOf, choiceText, integerChoices,
      setText, setEnum, setInteger, setBoolean, setRich, pickImage, imageLinked, setAlt, setDecorative,
      propLabel, t,
    }
  },
}
</script>

<template>
<!-- review: opus: inspector writes only closed block props; image choices are attachment ids, never paths or outside URLs. -->
<div v-if="block && definition" class="wb-inspector" :data-inspector-type="block.type">
  <h2 class="wb-inspector-title">{{ heading }}</h2>
  <p v-if="isRoot" class="wb-hint">{{ t('The page title, name and URL path are edited above the block tree.') }}</p>
  <template v-for="name in fieldNames" :key="name">
    <fieldset v-if="specOf(name).kind === 'asset'" class="wb-field wb-field-image">
      <legend>{{ t(propLabel(name)) }}</legend>
      <ImagePicker :site-id="siteId" :assets="assets" :model-value="assetOf" :disabled="busy" @pick="pickImage" @linked="imageLinked"></ImagePicker>
      <label class="wb-field">
        <span>{{ t('Alternative text') }}</span>
        <input class="f-input" type="text" :value="assetOf && assetOf.alt" maxlength="300" :disabled="busy || (assetOf && assetOf.decorative)" :aria-label="t('Alternative text')" @input="setAlt">
      </label>
      <label class="wb-check">
        <input type="checkbox" :checked="assetOf && assetOf.decorative" :disabled="busy" @change="setDecorative">
        <span>{{ t('Decorative (no description needed)') }}</span>
      </label>
      <p class="wb-hint">{{ t('Describe the image for screen readers, or mark it decorative and leave the text empty.') }}</p>
    </fieldset>
    <div v-else-if="specOf(name).kind === 'rich'" class="wb-field wb-field-rich">
      <span class="wb-field-label">{{ t(propLabel(name)) }}</span>
      <RichTextEditor :key="block.id" :model-value="block.props.content" :label="t('Rich text')" :disabled="busy" @update:model-value="setRich"></RichTextEditor>
    </div>
    <label v-else-if="specOf(name).kind === 'boolean'" class="wb-check">
      <input type="checkbox" :checked="block.props[name]" :disabled="busy" @change="setBoolean(name, $event)">
      <span>{{ t(propLabel(name)) }}</span>
    </label>
    <label v-else-if="specOf(name).kind === 'enum'" class="wb-field">
      <span>{{ t(propLabel(name)) }}</span>
      <select class="f-input" :value="block.props[name]" :disabled="busy" :aria-label="t(propLabel(name))" @change="setEnum(name, $event)">
        <option v-for="value in specOf(name).values" :key="value" :value="value">{{ choiceText(value) }}</option>
      </select>
    </label>
    <label v-else-if="specOf(name).kind === 'integer'" class="wb-field">
      <span>{{ t(propLabel(name)) }}</span>
      <select class="f-input" :value="block.props[name]" :disabled="busy" :aria-label="t(propLabel(name))" @change="setInteger(name, $event)">
        <option v-for="value in integerChoices(specOf(name))" :key="value" :value="value">{{ value }}</option>
      </select>
    </label>
    <label v-else-if="specOf(name).kind === 'text'" class="wb-field">
      <span>{{ t(propLabel(name)) }}</span>
      <input class="f-input" type="text" :value="block.props[name]" :maxlength="specOf(name).max" :disabled="busy" :aria-label="t(propLabel(name))" @input="setText(name, $event)">
    </label>
  </template>
</div>
<p v-else class="wb-inspector-empty">{{ t('Select a block in the page to edit it.') }}</p>
</template>
