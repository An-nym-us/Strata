<script>
// One card of a board: the view's "card" template over a record, its colour along the edge, and
// its ⋮ menu with what the view's "menu" template offers.
import { staggerOf } from '../motion.js'

export default {
  name: 'KanbanCard',
  props: { record: Object, parts: Object, at: Number, menu: Boolean, hasMenu: Boolean, mayDelete: Boolean },
  emits: ['open', 'menu', 'remove'],
  setup: () => ({ staggerOf }),
}
</script>

<template>
<article class="card" :class="parts.color ? 'tint-' + ((record[parts.color] || 0) % 12) : null" :data-id="record.id" :style="{ '--i': staggerOf(at % 40) }" tabindex="0" @click="$emit('open')" @keyup.enter.self="$emit('open')">
  <kanban-node :node="parts.card" :record="record"></kanban-node>
  <button v-if="hasMenu" class="card-more" type="button" :title="t('More')" :aria-label="t('More')" @click.stop="$emit('menu')">⋮</button>
  <div v-if="menu" class="card-menu" @click.stop>
    <kanban-node v-if="parts.menu" :node="parts.menu" :record="record"></kanban-node>
    <button v-if="mayDelete" class="k-link danger" type="button" @click="$emit('remove')">{{ t('Delete') }}</button>
  </div>
</article>
</template>
