<script>
// A small bug that opens the menu of a screen's debug facts. The screen gives the entries and decides what a key opens;
// the menu groups them by part, reports the key picked and asks nothing of the server.
import { computed, nextTick, onBeforeUnmount, ref, watch } from 'vue'

import { groupEntries, nextMenuItem } from './debug-menu.js'
import { t } from '../shared/texts.js'

export default {
  name: 'BugMenu',
  props: { entries: { type: Array, default: () => [] } },
  emits: ['pick'],
  setup(props, { emit }) {
    const root = ref(null)
    const button = ref(null)
    const open = ref(false)
    const groups = computed(() => groupEntries(props.entries))

    const menuItems = () => (root.value ? [...root.value.querySelectorAll('[role="menuitem"]')] : [])

    const close = (refocus) => {
      if (!open.value) {
        return
      }
      open.value = false
      window.removeEventListener('pointerdown', away, true)
      if (refocus) {
        nextTick(() => button.value && button.value.focus())
      }
    }

    const away = (event) => {
      if (root.value && !root.value.contains(event.target)) {
        close(false)
      }
    }

    const show = (step) => {
      open.value = true
      window.addEventListener('pointerdown', away, true)
      nextTick(() => {
        const items = menuItems()
        const at = nextMenuItem(-1, step, items.length)
        if (at >= 0) {
          items[at].focus()
        }
      })
    }

    const move = (step) => {
      const items = menuItems()
      const at = nextMenuItem(items.indexOf(document.activeElement), step, items.length)
      if (at >= 0) {
        items[at].focus()
      }
    }

    const toggle = () => {
      if (open.value) {
        close(true)
      } else {
        show(1)
      }
    }

    const pick = (entry) => {
      close(true)
      emit('pick', entry.key)
    }

    const pressKey = (event) => {
      if (event.key === 'Escape') {
        if (open.value) {
          event.preventDefault()
          event.stopPropagation()
          close(true)
        }
        return
      }
      const step = event.key === 'ArrowDown' ? 1 : event.key === 'ArrowUp' ? -1 : 0
      if (!step) {
        return
      }
      event.preventDefault()
      if (open.value) {
        move(step)
      } else {
        show(step)
      }
    }

    watch(
      () => groups.value.length,
      (length) => {
        if (!length) {
          close(false)
        }
      },
    )
    onBeforeUnmount(() => window.removeEventListener('pointerdown', away, true))
    return { t, root, button, open, groups, toggle, pick, pressKey }
  },
}
</script>

<template>
  <span v-if="groups.length" ref="root" class="field-menu bug-menu" @keydown="pressKey">
    <button ref="button" class="btn icon" :class="{ on: open }" type="button" aria-haspopup="true" :aria-expanded="open" :title="t('Bug menu')" :aria-label="t('Bug menu')" @click="toggle">
      <svg viewBox="0 0 24 24" aria-hidden="true" focusable="false">
        <ellipse cx="12" cy="13.5" rx="4" ry="5.5"></ellipse>
        <circle cx="12" cy="6.5" r="2.5"></circle>
        <path d="M10.3 4.9 8.4 2.6M13.7 4.9l1.9-2.3M8 11.2 4.6 9.4M8.1 14.2H4M8.1 17.6l-3 2.1M16 11.2l3.4-1.8M15.9 14.2H20M15.9 17.6l3 2.1"></path>
      </svg>
    </button>
    <transition name="drop">
      <span v-if="open" class="field-list bug-list" role="menu" :aria-label="t('Bug menu')">
        <template v-for="group in groups" :key="group.part">
          <span v-if="group.part" class="sp-title bug-part">{{ group.part }}</span>
          <button v-for="entry in group.entries" :key="entry.key" class="sp-item bug-entry" type="button" role="menuitem" @click="pick(entry)">
            <span class="bug-label">{{ entry.label }}</span>
            <span v-if="entry.hint" class="bug-hint">{{ entry.hint }}</span>
          </button>
        </template>
      </span>
    </transition>
  </span>
</template>

<style>
.bug-menu svg { width: 18px; height: 18px; fill: none; stroke: currentColor; stroke-width: 1.7; stroke-linecap: round; stroke-linejoin: round; vertical-align: middle; }
.bug-menu .btn.on { border-color: var(--accent); color: var(--accent); }
.bug-menu .bug-list { width: 310px; max-height: 420px; overflow-y: auto; gap: 2px; }
.bug-menu .bug-part { padding: 6px 8px 2px; }
.bug-menu .bug-entry { display: flex; flex-direction: column; align-items: flex-start; gap: 2px; padding-left: 8px; }
.bug-menu .bug-label { color: var(--ink); }
.bug-menu .bug-hint { color: var(--ink-soft); font-size: 12px; }
@media (prefers-reduced-motion: reduce) { .bug-menu .bug-list { animation: none; } }
</style>
