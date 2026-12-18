<script>
// One card of a board: the view's "card" template over a record, its colour along the edge, and
// its ⋮ menu with what the view's "menu" template offers and, where cards may move, Move to….
import { ref, watch } from 'vue'

import { staggerOf } from '../shared/motion.js'

export default {
  name: 'KanbanCard',
  props: { record: Object, parts: Object, at: Number, menu: Boolean, hasMenu: Boolean, mayDelete: Boolean, moves: { type: Array, default: () => [] } },
  emits: ['open', 'menu', 'remove', 'move'],
  setup(props) {
    const moving = ref(false)
    watch(
      () => props.menu,
      (open) => {
        if (!open) {
          moving.value = false
        }
      },
    )
    return { staggerOf, moving }
  },
}
</script>

<template>
<article class="card" :class="parts.color ? 'tint-' + ((record[parts.color] || 0) % 12) : null" :data-id="record.id" :style="{ '--i': staggerOf(at % 40) }" tabindex="0" @click="$emit('open')" @keyup.enter.self="$emit('open')">
  <kanban-node :node="parts.card" :record="record"></kanban-node>
  <button v-if="hasMenu" class="card-more" type="button" :title="t('More')" :aria-label="t('More')" @click.stop="$emit('menu')">⋮</button>
  <div v-if="menu" class="card-menu" @click.stop>
    <kanban-node v-if="parts.menu" :node="parts.menu" :record="record"></kanban-node>
    <button v-if="mayDelete" class="k-link danger" type="button" @click="$emit('remove')">{{ t('Delete') }}</button>
    <template v-if="moves.length">
      <button class="k-link" type="button" :aria-expanded="moving" @click="moving = !moving">{{ t('Move to…') }}</button>
      <div v-if="moving" class="card-move-list">
        <button v-for="other in moves" :key="other.key" class="k-link" type="button" @click="$emit('move', other)">{{ other.label || t('None') }}</button>
      </div>
    </template>
  </div>
</article>
</template>
