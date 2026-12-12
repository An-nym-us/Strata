<script>
// Chooses what goes into a file: fields from the left, going deeper through links, into the list on
// the right, in the order the columns will have. It starts with the columns of the list one came from.
import { computed, onMounted, reactive, ref, watch } from 'vue'

import { api } from '../api.js'
import { exportable, fieldsOf, saveFile } from '../exchange.js'
import { formatNumber } from '../moments.js'
import { attempt, notify } from '../store.js'
import { t } from '../texts.js'

export default {
  name: 'ExportDialog',
  // what: what is asked for, { ids } or { domain, order }; count: how many that is, null when not counted to the end
  props: { model: String, what: Object, count: Number, start: Array },
  emits: ['close'],
  setup(props, { emit }) {
    const tree = reactive([]) // [{ path, label, full, model, deep, open }], as it stands on screen
    const chosen = reactive([]) // [{ path, label }]
    const typed = ref('')
    const busy = ref(false)
    const how = reactive({ format: 'xlsx', compatible: false })
    const lines = (fields, above) => exportable(fields).map((field) => ({ path: (above ? `${above.path}/` : '') + field.name, label: field.label, full: (above ? `${above.full} / ` : '') + field.label, model: field.model, deep: above ? above.deep + 1 : 0, open: false }))
    const idLine = (above, name, label) => ({ path: `${above ? `${above.path}/` : ''}${name}`, label, full: `${above ? `${above.full} / ` : ''}${label}`, model: '', deep: above ? above.deep + 1 : 0, open: false })
    const ids = (above) => [idLine(above, 'id', t('External ID')), idLine(above, '.id', t('ID'))]
    onMounted(() =>
      attempt(async () => {
        tree.push(...ids(null), ...lines(await fieldsOf(props.model), null))
        chosen.push(...props.start.map((name) => tree.find((line) => line.path === name)).filter(Boolean).map(({ path, full }) => ({ path, label: full })))
      }),
    )
    const toggle = (line) =>
      attempt(async () => {
        const at = tree.indexOf(line)
        if (line.open) {
          let end = at + 1
          while (end < tree.length && tree[end].deep > line.deep) {
            end += 1
          }
          tree.splice(at + 1, end - at - 1)
        } else {
          tree.splice(at + 1, 0, ...ids(line), ...lines(await fieldsOf(line.model), line))
        }
        line.open = !line.open
      })
    const shown = computed(() => {
      const said = typed.value.trim().toLowerCase()
      return said ? tree.filter((line) => line.full.toLowerCase().includes(said)) : tree
    })
    const isOn = (line) => chosen.some((one) => one.path === line.path)
    const drop = (path) => chosen.splice(chosen.findIndex((one) => one.path === path), 1)
    const pick = (line) => (isOn(line) ? drop(line.path) : chosen.push({ path: line.path, label: line.full }))
    // A file to be imported again has to say which record each line is, or every line becomes a new one.
    watch(
      () => how.compatible,
      (on) => {
        if (on && !chosen.some((one) => one.path === 'id' || one.path === '.id')) {
          chosen.unshift({ path: '.id', label: t('ID') })
        }
      },
    )
    const move = (at, by) => chosen.splice(at + by, 0, ...chosen.splice(at, 1))
    // Dragged to another place in the list: it moves while it is over the others.
    const held = ref(-1)
    const over = (at) => {
      if (held.value >= 0 && held.value !== at) {
        move(held.value, at - held.value)
        held.value = at
      }
    }
    const save = async () => {
      busy.value = true
      const file = await attempt(() => api.model(props.model, 'export', { ...props.what, ...how, fields: chosen.map((one) => one.path) }))
      busy.value = false
      if (file) {
        saveFile(file)
        notify(t('{0} lines written to {1}', formatNumber(file.rows), file.name), 'ok')
        emit('close')
      }
    }
    const said = computed(() => (props.count === null ? t('Every record found') : t('{0} record(s)', formatNumber(props.count))))
    return { chosen, typed, busy, how, toggle, shown, isOn, drop, pick, move, held, over, save, said }
  },
}
</script>

<template>
<dialog-box :title="t('Export')" wide :busy="busy" @close="$emit('close')">
  <p class="dialog-lead"><b>{{ said }}</b> · {{ t('tick what the file is to hold, and put it in order on the right') }}</p>
  <div class="export-sides">
    <div class="export-side">
      <input v-model="typed" v-focus class="f-input" type="search" :placeholder="t('Search...')" :aria-label="t('Search...')">
      <div class="export-scroll">
        <div v-for="line in shown" :key="line.path" class="export-line" :style="{ '--deep': typed ? 0 : line.deep }">
          <button v-if="line.model && !typed && line.deep < 6" class="pivot-open" type="button" :aria-expanded="line.open" :aria-label="line.label" @click="toggle(line)">{{ line.open ? '−' : '+' }}</button><span v-else class="pivot-open none"></span>
          <label><input type="checkbox" :checked="isOn(line)" @change="pick(line)"> {{ typed ? line.full : line.label }}</label>
        </div>
      </div>
    </div>
    <div class="export-side">
      <div class="sp-title">{{ t('Columns of the file') }} ({{ chosen.length }})</div>
      <transition-group tag="div" name="sorted" class="export-scroll">
        <div v-for="(one, at) in chosen" :key="one.path" class="export-chosen" :class="{ held: held === at }" draggable="true" @dragstart="held = at" @dragend="held = -1" @dragover.prevent="over(at)">
          <span class="export-grip" aria-hidden="true">⠿</span><span class="export-name">{{ one.label }}</span>
          <button class="tag-x" type="button" :disabled="at === 0" :aria-label="t('Up')" @click="move(at, -1)">↑</button>
          <button class="tag-x" type="button" :disabled="at === chosen.length - 1" :aria-label="t('Down')" @click="move(at, 1)">↓</button>
          <button class="tag-x" type="button" :aria-label="t('Remove')" @click="drop(one.path)">×</button>
        </div>
      </transition-group>
    </div>
  </div>
  <template #foot>
    <span class="kinds" role="radiogroup" :aria-label="t('File')"><button v-for="[format, label] in [['xlsx', 'Excel'], ['csv', 'CSV']]" :key="format" class="kind word" :class="{ on: how.format === format }" type="button" role="radio" :aria-checked="how.format === format" @click="how.format = format">{{ label }}</button></span>
    <label class="export-again" :title="t('The columns are headed with the fields\' own names, so that the file can be changed and imported again.')"><input v-model="how.compatible" type="checkbox"> {{ t('to be imported again') }}</label>
    <span class="grow"></span>
    <button class="btn quiet" type="button" :disabled="busy" @click="$emit('close')">{{ t('Cancel') }}</button>
    <button class="btn primary" type="button" :disabled="busy || !chosen.length" @click="save">{{ busy ? t('Writing...') : t('Export') }}</button>
  </template>
</dialog-box>
</template>
