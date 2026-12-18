<script>
// The lines of a record (a one2many field) inside its form: an order's lines,
// a contact's orders. Drawn from the <list> written inside the field, or from
// the other model's own list view. With editable="bottom" the lines are typed
// in place and saved with the record.
import { computed, inject, onMounted, reactive } from 'vue'

import { api } from '../server/api.js'
import { isMany, isNumber } from '../shared/format.js'
import { formatNumber } from '../server/moments.js'
import { attempt, loadViews } from '../shared/store.js'
import { listColumns, rowNames } from '../views/views.js'

const SHOWN = 200 // lines read at once; a record with more shows how many are left out

let nextKey = 1

export default {
  name: 'X2manyList',
  props: { node: Object, field: Object, readonly: Boolean },
  setup(props) {
    const form = inject('form')
    const name = props.field.name
    const state = reactive({ columns: [], fields: {}, editable: false, ready: false, hiddenCount: 0, may: {} })
    let arch = null // the list its columns come from
    const lines = computed(() => (form.lines[name] || []).filter((line) => !line.removed))
    // Lines are typed in place only by someone who may change records of their model.
    const canEdit = computed(() => state.editable && !props.readonly && state.may.write === true)

    onMounted(() =>
      attempt(async () => {
        const inner = props.node.children.find((child) => child.tag === 'list' || child.tag === 'tree')
        const screens = await loadViews(props.field.model, [[false, 'list']])
        arch = inner || screens.list
        state.fields = screens.fields
        state.may = screens.may
        // The column that points back at this record says nothing here.
        state.columns = listColumns(arch, screens.fields).filter((column) => column.name !== props.field.inverse && !isMany(column.field))
        state.editable = Boolean(arch.attrs.editable)
        form.lineFields[name] = screens.fields
        if (!form.lines[name]) {
          const ids = form.values[name] || []
          const names = rowNames(arch, screens.fields)
          const got = ids.length ? await form.ask(props.field.model, 'read', { ids: ids.slice(0, SHOWN), fields: names }) : { records: [] }
          form.lines[name] = got.records.map((record) => ({ key: nextKey++, id: record.id, values: record, original: { ...record }, removed: false }))
          state.hiddenCount = Math.max(0, ids.length - SHOWN)
        }
        state.ready = true
      }),
    )

    const add = () =>
      attempt(async () => {
        const defaults = (await api.model(props.field.model, 'default_get', {})).values || {}
        const values = {}
        for (const one of rowNames(arch, state.fields)) {
          values[one] = one in defaults ? defaults[one] : null
        }
        form.lines[name].push({ key: nextKey++, id: 0, values, original: {}, removed: false })
        form.touched += 1
      })
    const remove = (line) => {
      if (line.id) {
        line.removed = true
      } else {
        form.lines[name].splice(form.lines[name].indexOf(line), 1)
      }
      form.touched += 1
    }
    return { state, lines, canEdit, add, remove, isNumber, formatNumber }
  },
}
</script>

<template>
<div class="lines">
  <table v-if="state.ready" class="grid inner">
    <thead>
      <tr>
        <field-card v-for="column in state.columns" :key="column.name" tag="th" :class="{ num: isNumber(column.field) }" :field="column.field" :attrs="column.node.attrs" :model="field.model">{{ column.label }}</field-card>
        <th v-if="canEdit" class="line-x"></th>
      </tr>
    </thead>
    <tbody>
      <x2many-row v-for="line in lines" :key="line.key" :line="line" :columns="state.columns" :fields="state.fields" :model="field.model" :editable="canEdit" :removable="state.may.unlink === true" @remove="remove(line)"></x2many-row>
    </tbody>
  </table>
  <div v-if="state.hiddenCount" class="muted lines-more">+ {{ formatNumber(state.hiddenCount) }}</div>
  <button v-if="state.ready && canEdit && state.may.create" class="btn link" type="button" @click="add">{{ t('Add a line') }}</button>
</div>
</template>
