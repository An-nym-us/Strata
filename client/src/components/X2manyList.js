// The lines of a record (a one2many field) inside its form: an order's lines,
// a contact's orders. Drawn from the <list> written inside the field, or from
// the other model's own list view. With editable="bottom" the lines are typed
// in place and saved with the record.
import { computed, inject, onMounted, provide, reactive } from 'vue'

import { api } from '../api.js'
import { isMany, isNumber } from '../format.js'
import { attempt, loadViews } from '../store.js'
import { listColumns } from '../views.js'

const SHOWN = 200 // lines read at once; a record with more shows how many are left out

let nextKey = 1

export const X2manyList = {
  props: { node: Object, field: Object, readonly: Boolean },
  setup(props) {
    const form = inject('form')
    const name = props.field.name
    const state = reactive({ columns: [], fields: {}, editable: false, ready: false, hiddenCount: 0 })
    const lines = computed(() => (form.lines[name] || []).filter((line) => !line.removed))
    const canEdit = computed(() => state.editable && !props.readonly)

    onMounted(() =>
      attempt(async () => {
        const inner = props.node.children.find((child) => child.tag === 'list' || child.tag === 'tree')
        const screens = await loadViews(props.field.model, [[false, 'list']])
        const arch = inner || screens.list
        state.fields = screens.fields
        // The column that points back at this record says nothing here.
        state.columns = listColumns(arch, screens.fields).filter((column) => column.name !== props.field.inverse && !isMany(column.field))
        state.editable = Boolean(arch.attrs.editable)
        form.lineFields[name] = screens.fields
        if (!form.lines[name]) {
          const ids = form.values[name] || []
          const names = state.columns.map((column) => column.name)
          const got = ids.length ? await api.model(props.field.model, 'read', { ids: ids.slice(0, SHOWN), fields: names }) : { records: [] }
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
        for (const column of state.columns) {
          values[column.name] = column.name in defaults ? defaults[column.name] : null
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
    return { state, lines, canEdit, add, remove, isNumber }
  },
  template: `
    <div class="lines">
      <table v-if="state.ready" class="grid inner">
        <thead>
          <tr>
            <th v-for="column in state.columns" :key="column.name" :class="{ num: isNumber(column.field) }">{{ column.label }}</th>
            <th v-if="canEdit" class="line-x"></th>
          </tr>
        </thead>
        <tbody>
          <x2many-row v-for="line in lines" :key="line.key" :line="line" :columns="state.columns" :fields="state.fields" :model="field.model" :editable="canEdit" @remove="remove(line)"></x2many-row>
        </tbody>
      </table>
      <div v-if="state.hiddenCount" class="muted lines-more">+ {{ state.hiddenCount.toLocaleString() }}</div>
      <button v-if="state.ready && canEdit" class="btn link" type="button" @click="add">{{ t('Add a line') }}</button>
    </div>
  `,
}

// One line: its cells are fields like any others, working on the line's values.
export const X2manyRow = {
  props: { line: Object, columns: Array, fields: Object, model: String, editable: Boolean },
  emits: ['remove'],
  setup(props) {
    const parent = inject('form')
    provide(
      'form',
      reactive({
        model: props.model,
        fields: props.fields,
        values: props.line.values,
        locked: computed(() => !props.editable),
        busy: computed(() => parent.busy),
        lines: {},
        lineFields: {},
        tabs: {},
        setValue(name, value) {
          props.line.values[name] = value
          parent.touched += 1
        },
        commit() {},
        press() {},
      }),
    )
    return { isNumber }
  },
  template: `
    <tr>
      <td v-for="column in columns" :key="column.name" :class="{ num: isNumber(column.field) }"><field-widget :node="column.node"></field-widget></td>
      <td v-if="editable" class="line-x"><button class="tag-x" type="button" aria-label="Remove line" @click="$emit('remove')">×</button></td>
    </tr>
  `,
}
