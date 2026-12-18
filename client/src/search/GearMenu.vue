<script>
// The gear at the right end of the line above a view or a record: what can be done there besides
// the buttons in sight. `parts`: [{ title, items: [{ label, run, disabled }] }]; parts without items are not drawn.
// `more`: the same menu as a phone's one overflow button (⋯) rather than a gear.
import { computed, onBeforeUnmount, ref } from 'vue'

export default {
  name: 'GearMenu',
  props: { parts: Array, more: Boolean },
  setup(props) {
    const root = ref(null)
    const open = ref(false)
    const shown = computed(() => props.parts.filter((part) => part.items.length))
    const away = (event) => root.value && !root.value.contains(event.target) && toggle(false)
    const toggle = (to = !open.value) => {
      open.value = to
      window[to ? 'addEventListener' : 'removeEventListener']('pointerdown', away, true)
    }
    const pick = (item) => {
      toggle(false)
      item.run()
    }
    onBeforeUnmount(() => window.removeEventListener('pointerdown', away, true))
    return { root, open, shown, toggle, pick }
  },
}
</script>

<template>
<span v-if="shown.length" ref="root" class="field-menu gear" @keyup.esc="toggle(false)">
  <button class="btn icon" :class="{ on: open }" type="button" aria-haspopup="true" :aria-expanded="open" :title="more ? t('More actions') : t('Actions')" :aria-label="more ? t('More actions') : t('Actions')" @click="toggle()"><span v-if="more" class="more-mark" aria-hidden="true">⋯</span><svg v-else viewBox="0 0 24 24" aria-hidden="true"><path d="M12 8.5a3.5 3.5 0 1 0 0 7 3.5 3.5 0 0 0 0-7zm8.4 5.1.1-1.6-.1-1.6 1.7-1.3-1.8-3.1-2 .8a8 8 0 0 0-2.7-1.6L15.300 3h-3.600l-.3 2.200a8 8 0 0 0-2.700 1.600l-2-.8-1.800 3.100 1.700 1.300-.1 1.600.1 1.600-1.700 1.300 1.800 3.100 2-.8a8 8 0 0 0 2.700 1.600l.3 2.200h3.600l.3-2.200a8 8 0 0 0 2.700-1.600l2 .8 1.800-3.100z"></path></svg></button>
  <transition name="drop">
    <span v-if="open" class="field-list gear-list" role="menu">
      <template v-for="part in shown" :key="part.title">
        <span v-if="part.title" class="sp-title">{{ part.title }}</span>
        <button v-for="item in part.items" :key="item.label" class="sp-item" type="button" role="menuitem" :disabled="item.disabled" @click="pick(item)">{{ item.label }}</button>
      </template>
    </span>
  </transition>
</span>
</template>
