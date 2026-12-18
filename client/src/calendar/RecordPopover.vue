<script>
// The small card beside a pressed bar: when the record is, what the view shows of it, and the ways
// on from there. The same place asks for the name of a new record after a press on an empty time.
import { computed, nextTick, onBeforeUnmount, onMounted, ref, watch } from 'vue'

import { besidePointer } from '../shared/popover.js'
import { holds } from '../views/pyexpr.js'
import { t } from '../shared/texts.js'
import { spanText } from './timeline.js'

export default {
  name: 'RecordPopover',
  props: { times: Object },
  setup(props) {
    const { data, parts, fields, search } = props.times
    const root = ref(null)
    const spot = ref({ left: '0px', top: '0px' })
    const shown = computed(() => data.open || data.making)
    const lines = computed(() => {
      if (!data.open) {
        return []
      }
      const { record } = data.open.event
      const values = { ...record, context: search.action.names.context, uid: search.action.names.uid }
      const empty = (value) => value === null || value === undefined || value === '' || value === false || (Array.isArray(value) && !value.length)
      return parts.fields
        .filter((node) => node.attrs.name !== 'name' && !holds(node.attrs.invisible, values) && (!empty(record[node.attrs.name]) || node.attrs.widget))
        .map((node) => ({ name: node.attrs.name, label: node.attrs.string || fields[node.attrs.name].label, field: fields[node.attrs.name], attrs: node.attrs }))
    })
    const settle = async () => {
      await nextTick()
      if (root.value && shown.value) {
        spot.value = besidePointer(root.value, shown.value.at)
      }
    }
    watch(shown, settle)
    // A press beside it closes it; the bars open and close it themselves.
    const away = (event) => {
      if (shown.value && !event.target.closest('.record-card, .time-event')) {
        data.open = null
        data.making = null
      }
    }
    onMounted(() => globalThis.addEventListener('pointerdown', away, true))
    onBeforeUnmount(() => globalThis.removeEventListener('pointerdown', away, true))
    return { ...props.times, root, spot, lines, spanText, t }
  },
}
</script>

<template>
<transition name="drop">
  <div v-if="data.open" :key="'r' + data.open.event.id" ref="root" class="record-card" role="dialog" :style="spot">
    <h3>{{ data.open.event.record.name || '#' + data.open.event.id }}</h3>
    <p class="muted">{{ spanText(data.open.event) }}</p>
    <dl>
      <template v-for="line in lines" :key="line.name">
        <dt>{{ line.label }}</dt>
        <dd><field-value :field="line.field" :attrs="line.attrs" :value="data.open.event.record[line.name]" :record="data.open.event.record" :may="may.write && !line.field.readonly && line.attrs.readonly !== '1'" @change="change(data.open.event.record, line.name, $event)"></field-value></dd>
      </template>
    </dl>
    <slot :event="data.open.event"></slot>
    <div class="quick-buttons">
      <button class="btn primary" type="button" @click="search.open(data.open.event.id)">{{ t('Open') }}</button>
      <button v-if="may.unlink" class="btn" type="button" @click="remove(data.open.event)">{{ t('Delete') }}</button>
    </div>
  </div>
  <form v-else-if="data.making" key="new" ref="root" class="record-card" :style="spot" @submit.prevent="make" @keyup.esc="data.making = null">
    <p class="muted">{{ spanText(data.making.times) }}</p>
    <input v-model="data.making.name" v-focus class="f-input" :placeholder="fields.name.label" :aria-label="fields.name.label">
    <div class="quick-buttons">
      <button class="btn primary" type="submit">{{ t('Add') }}</button>
      <button class="btn" type="button" @click="makeWhole">{{ t('More...') }}</button>
    </div>
  </form>
</transition>
</template>
