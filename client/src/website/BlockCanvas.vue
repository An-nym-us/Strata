<script>
// Draws the page's block tree in the editor: each block's preview, its labelled move, delete and
// drag controls, and each slot's own local drag list. Sortable only reorders that local list of
// ids; the drop is checked by the reorder adapter in the page editor and then becomes an ordinary
// tree command, so the DOM list is never the document. BlockCanvas renders itself for children.
import { VueDraggable } from 'vue-draggable-plus'
import { computed, reactive, watch } from 'vue'

import { richDocSummary } from '../studio/richtext.js'
import { t } from '../shared/texts.js'
import { assetImageUrl, blockLabel, previewClasses, WEBSITE_BLOCKS } from './blocks.js'

export default {
  name: 'BlockCanvas',
  components: { VueDraggable },
  props: {
    block: { type: Object, required: true },
    index: { type: Map, required: true },
    selectedId: { type: String, default: '' },
    busy: { type: Boolean, default: false },
    syncToken: { type: Number, default: 0 },
    siteId: { type: Number, default: 0 },
    assetMap: { type: Map, default: () => new Map() },
    atTop: { type: Boolean, default: false },
    atBottom: { type: Boolean, default: false },
  },
  emits: ['select', 'move', 'remove', 'drag-start', 'drag-add', 'drag-end'],
  setup(props, { emit }) {
    const definition = computed(() => WEBSITE_BLOCKS[props.block.type] || { slots: [] })
    const label = computed(() => blockLabel(props.block.type))
    const isRoot = computed(() => props.block.type === 'site.page')
    const slots = computed(() => definition.value.slots || [])
    const isSelected = computed(() => props.selectedId === props.block.id)
    const classes = computed(() => previewClasses(props.block))
    const dragGroup = { name: 'website-blocks' }
    // The local, shallow lists Sortable is allowed to change. They hold ids only and are rebuilt
    // from the tree whenever its slots change, or when the editor asks for a resync after a drop.
    const local = reactive({})
    const idsOf = (slotName) => {
      const children = props.block.slots && props.block.slots[slotName]
      return Array.isArray(children) ? children.map((child) => child.id) : []
    }
    const sync = () => {
      for (const slotName of slots.value) {
        const ids = idsOf(slotName)
        const present = local[slotName]
        if (!present || present.length !== ids.length || present.some((entry, at) => entry.id !== ids[at])) {
          local[slotName] = ids.map((id) => ({ id }))
        }
      }
    }
    watch(() => slots.value.map((slotName) => idsOf(slotName).join(',')).join('|'), sync, { immediate: true })
    watch(() => props.syncToken, sync)
    const slotIds = (slotName) => (local[slotName] || []).map((entry) => entry.id)

    // The source block is the DOM item Sortable started on (its data-block-id), or its old position.
    const startDrag = (slotName, event) => {
      if (props.busy) {
        return
      }
      const itemId = (event && event.item && event.item.dataset && event.item.dataset.blockId) || slotIds(slotName)[(event && event.oldIndex) || 0] || ''
      emit('drag-start', { blockId: itemId, parentId: props.block.id, slot: slotName, ids: slotIds(slotName) })
    }
    const addedTo = (slotName) => {
      emit('drag-add', { parentId: props.block.id, slot: slotName, ids: slotIds(slotName) })
    }
    const endDrag = (slotName) => {
      emit('drag-end', { parentId: props.block.id, slot: slotName, ids: slotIds(slotName) })
    }

    const image = computed(() => (props.block.type === 'site.image' && props.block.props ? props.block.props.asset : null))
    const imageSrc = computed(() => {
      const asset = image.value
      if (!asset || !asset.attachment_id) {
        return ''
      }
      const known = props.assetMap.get(asset.attachment_id)
      return (known && known.url) || assetImageUrl(props.siteId, asset.attachment_id)
    })
    const imageAlt = computed(() => {
      const asset = image.value
      if (!asset || asset.decorative) {
        return ''
      }
      return asset.alt || t('Image')
    })
    const headingTag = computed(() => {
      const level = props.block.props ? props.block.props.level : 2
      return ['h2', 'h3', 'h4'].includes(`h${level}`) ? `h${level}` : 'h2'
    })
    const summary = computed(() => (props.block.type === 'site.rich_text' && props.block.props ? richDocSummary(props.block.props.content) : ''))
    return {
      definition, label, isRoot, slots, isSelected, classes, local, slotIds,
      startDrag, addedTo, endDrag, image, imageSrc, imageAlt, headingTag, summary,
      assetImageUrl, dragGroup, t,
    }
  },
}
</script>

<template>
<!-- review: opus: draggable's bound array is local UI state only; every reorder must pass the adapter and a tree command. -->
<div class="wb-block" :class="{ 'is-selected': isSelected, 'is-root': isRoot }" :data-block-id="block.id" :data-block-type="block.type">
  <div class="wb-block-head">
    <button type="button" class="wb-block-pick" :data-sb-focus="block.id + ':select'" :aria-pressed="isSelected" :aria-label="t('Edit {0}', label)" :title="t('Edit {0}', label)" @click.stop="$emit('select', block.id)">{{ label }}</button>
    <span v-if="isRoot" class="wb-block-root">{{ t('Page body') }}</span>
    <span v-if="!isRoot" class="wb-block-space"></span>
    <template v-if="!isRoot">
      <span class="wb-tool wb-drag-handle" aria-hidden="true" :title="t('Drag to reorder or move to another slot. The Up and Down buttons do the same without dragging.')">⠿</span>
      <button type="button" class="wb-tool" :data-sb-focus="block.id + ':up'" :aria-label="t('Move up')" :title="t('Move {0} up', label)" :disabled="busy || atTop" @click.stop="$emit('move', { id: block.id, by: -1 })">↑ {{ t('Up') }}</button>
      <button type="button" class="wb-tool" :data-sb-focus="block.id + ':down'" :aria-label="t('Move down')" :title="t('Move {0} down', label)" :disabled="busy || atBottom" @click.stop="$emit('move', { id: block.id, by: 1 })">↓ {{ t('Down') }}</button>
      <button type="button" class="wb-tool wb-tool-danger" :data-sb-focus="block.id + ':delete'" :aria-label="t('Delete')" :title="t('Delete {0}', label)" :disabled="busy" @click.stop="$emit('remove', block.id)">{{ t('Delete') }}</button>
    </template>
  </div>

  <div v-if="isRoot || block.type === 'site.section' || block.type === 'site.card'" class="wb-container" :class="isRoot ? 'wb-page-body' : classes">
    <div v-for="slotName in slots" :key="slotName" class="wb-slot" :data-slot="slotName">
      <p v-if="!(local[slotName] && local[slotName].length)" class="wb-slot-empty">{{ t('Drop a block here, or add one from the panel.') }}</p>
      <div class="wb-slot-drag" @mousedown.stop @touchstart.stop @pointerdown.stop>
        <VueDraggable v-model="local[slotName]" class="wb-slot-list" :class="{ 'is-empty': !(local[slotName] && local[slotName].length) }" :group="dragGroup" draggable=".wb-block" handle=".wb-drag-handle" :animation="160" ghost-class="wb-ghost" chosen-class="wb-chosen" drag-class="wb-dragging" :disabled="busy" @start="startDrag(slotName, $event)" @add="addedTo(slotName)" @end="endDrag(slotName)">
          <template v-for="(entry, at) in local[slotName]" :key="entry.id">
            <block-canvas v-if="index.get(entry.id)" :block="index.get(entry.id)" :index="index" :selected-id="selectedId" :busy="busy" :sync-token="syncToken" :site-id="siteId" :asset-map="assetMap" :at-top="at === 0" :at-bottom="at === local[slotName].length - 1" @select="$emit('select', $event)" @move="$emit('move', $event)" @remove="$emit('remove', $event)" @drag-start="$emit('drag-start', $event)" @drag-add="$emit('drag-add', $event)" @drag-end="$emit('drag-end', $event)"></block-canvas>
          </template>
        </VueDraggable>
      </div>
    </div>
  </div>

  <component :is="headingTag" v-else-if="block.type === 'site.heading'" :class="classes" @click.stop="$emit('select', block.id)">{{ (block.props && block.props.text) || t('Empty heading') }}</component>
  <p v-else-if="block.type === 'site.rich_text'" :class="classes" @click.stop="$emit('select', block.id)">{{ summary || t('Empty rich text') }}</p>
  <div v-else-if="block.type === 'site.image'" class="wb-picture" :class="classes" @click.stop="$emit('select', block.id)">
    <img v-if="imageSrc" class="wb-picture-image" :src="imageSrc" :alt="imageAlt" loading="lazy">
    <p v-else class="wb-picture-empty">{{ t('Choose an image for this block in the panel.') }}</p>
  </div>
</div>
</template>
