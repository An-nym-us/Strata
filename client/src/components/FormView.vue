<script>
// One record, drawn from the model's form view. The form is always open for
// typing; Save and Discard appear once something changed.
import { computed, onMounted, provide, reactive, ref } from 'vue'
import { onBeforeRouteLeave, onBeforeRouteUpdate, useRoute, useRouter } from 'vue-router'

import { api } from '../api.js'
import { isMany, sameValue, toServer } from '../format.js'
import { attempt, flashSaved, notify, state } from '../store.js'
import { t } from '../texts.js'
import { fieldNames } from '../views.js'

const copy = (value) => JSON.parse(JSON.stringify(value))

export default {
  name: 'FormView',
  props: { action: Object, screens: Object, recordId: Number },
  setup(props) {
    const route = useRoute()
    const router = useRouter()
    const model = props.action.res_model
    const fields = props.screens.fields
    const arch = props.screens.form
    const names = fieldNames(arch).filter((name) => fields[name])
    const version = ref(0) // the form is drawn afresh after each load
    const missing = ref(false)
    let original = {}
    let leaving = false
    const may = props.screens.may // what the user may do with these records

    // What the fields and buttons inside the form work with.
    const form = reactive({
      model,
      fields,
      values: {},
      id: props.recordId,
      // Nothing can be typed into a record the user may not change, or a new one they may not make.
      locked: computed(() => (form.id ? !may.write : !may.create)),
      busy: true,
      touched: 0,
      lines: {}, // one2many field -> [{ key, id, values, original, removed }]
      lineFields: {}, // one2many field -> the fields of its lines
      tabs: {},
      setValue(name, value) {
        form.values[name] = value
        form.touched += 1
      },
      commit: (name) => onchange(name),
      press: (node) => press(node),
    })
    provide('form', form)

    const dirty = computed(() => {
      void form.touched
      if (names.some((name) => !isOne2many(name) && !sameValue(form.values[name], original[name], fields[name]))) {
        return true
      }
      return Object.keys(form.lines).some((name) => lineCommands(name).length > 0)
    })
    const title = computed(() => {
      const shown = form.values.name || form.values.display_name
      return typeof shown === 'string' && shown ? shown : form.id ? `#${form.id}` : t('New')
    })

    function isOne2many(name) {
      return fields[name].type === 'one2many'
    }

    async function load() {
      form.busy = true
      await attempt(async () => {
        let values
        if (form.id) {
          const got = await api.model(model, 'read', { ids: [form.id], fields: names })
          if (got.records.length === 0) {
            missing.value = true
            return
          }
          values = got.records[0]
        } else {
          values = (await api.model(model, 'default_get', {})).values || {}
        }
        for (const name of names) {
          if (!(name in values) || values[name] === undefined) {
            values[name] = isMany(fields[name]) ? [] : null
          }
        }
        original = copy(values)
        if (!form.id) {
          // What the action sets for new records: {'default_kind': 'company'}.
          for (const [key, value] of Object.entries(props.action.context || {})) {
            if (key.startsWith('default_') && fields[key.slice(8)]) {
              values[key.slice(8)] = value
            }
          }
        }
        for (const key of Object.keys(form.values)) {
          delete form.values[key]
        }
        Object.assign(form.values, values)
        form.lines = {}
        form.touched = 0
        version.value += 1
      })
      form.busy = false
    }

    // What changed in the lines of a one2many field, as the server takes it.
    function lineCommands(name) {
      const commands = []
      const lineFields = form.lineFields[name] || {}
      for (const line of form.lines[name] || []) {
        if (line.removed) {
          if (line.id) {
            commands.push([2, line.id])
          }
          continue
        }
        const changed = {}
        for (const [key, value] of Object.entries(line.values)) {
          const field = lineFields[key]
          if (!field || field.readonly || isMany(field) || key === 'id') {
            continue
          }
          if (!line.id || !sameValue(value, line.original[key], field)) {
            changed[key] = toServer(value, field)
          }
        }
        if (!line.id) {
          commands.push([0, 0, changed])
        } else if (Object.keys(changed).length) {
          commands.push([1, line.id, changed])
        }
      }
      return commands
    }

    function changes() {
      const out = {}
      for (const name of names) {
        const field = fields[name]
        if (isOne2many(name)) {
          const commands = lineCommands(name)
          if (commands.length) {
            out[name] = commands
          }
        } else if (!field.readonly && !sameValue(form.values[name], original[name], field)) {
          out[name] = isMany(field) ? form.values[name] || [] : toServer(form.values[name], field)
        }
      }
      return out
    }

    async function save() {
      const empty = names.filter((name) => {
        const field = fields[name]
        const value = form.values[name]
        return field.required && !field.readonly && field.type !== 'boolean' && !isMany(field) && (value === null || value === undefined || value === '')
      })
      if (empty.length) {
        notify(t('Fill in: {0}', empty.map((name) => fields[name].label).join(', ')))
        return false
      }
      form.busy = true
      let saved = false
      await attempt(async () => {
        const values = changes()
        if (!form.id) {
          const made = await api.model(model, 'create', { values })
          form.id = made.id
          leaving = true
          await router.replace({ name: 'action', params: { action: props.action.id, record: made.id }, query: route.query })
        } else {
          if (Object.keys(values).length) {
            await api.model(model, 'write', { ids: [form.id], values })
          }
          await load()
        }
        saved = true
        flashSaved()
      })
      form.busy = false
      return saved
    }

    async function discard() {
      if (!form.id) {
        leaving = true
        return back()
      }
      return load()
    }

    async function remove() {
      if (!window.confirm(t('Delete this record? This cannot be undone.'))) {
        return
      }
      const done = await attempt(async () => {
        await api.model(model, 'unlink', { ids: [form.id] })
        return true
      })
      if (done) {
        leaving = true
        back()
      }
    }

    // A button of the view: <button name="confirm" type="object"/> calls the model's method on this record.
    async function press(node) {
      if (node.attrs.confirm && !window.confirm(node.attrs.confirm)) {
        return
      }
      if ((dirty.value || !form.id) && !(await save())) {
        return
      }
      if (!form.id) {
        return // saved as a new record: the form is opening again on it
      }
      form.busy = true
      await attempt(() => api.model(model, `call/${encodeURIComponent(node.attrs.name)}`, { ids: [form.id] }))
      await load()
    }

    // The model's own reactions to a change (its onchange methods): what they set is taken over.
    async function onchange(name) {
      if (!fields[name] || isMany(fields[name])) {
        return
      }
      const values = {}
      for (const key of names) {
        const field = fields[key]
        if (!field.readonly && !isMany(field)) {
          values[key] = toServer(form.values[key], field)
        }
      }
      try {
        const got = await api.model(model, 'onchange', form.id ? { id: form.id, values, field: name } : { values, field: name })
        for (const [key, value] of Object.entries(got.value || {})) {
          if (names.includes(key) && !isMany(fields[key])) {
            form.values[key] = value
          }
        }
      } catch {
        // a model that cannot react yet (a value still missing) says so when saving
      }
    }

    const back = () => router.push({ name: 'action', params: { action: props.action.id }, query: route.query })
    const another = () => router.push({ name: 'action', params: { action: props.action.id, record: 'new' }, query: route.query })
    const guard = () => leaving || !dirty.value || window.confirm(t('Discard the changes?'))
    onBeforeRouteLeave(guard)
    onBeforeRouteUpdate(guard)
    // A new record asked for by its address, by someone who may not make one: back to the list.
    onMounted(() => (!form.id && !may.create ? back() : load()))

    return { arch, form, version, missing, dirty, title, may, state, save, discard, remove, back, another }
  },
}
</script>

<template>
<div class="form-page">
  <div class="cp">
    <div class="cp-left">
    <button v-if="form.id && may.create" class="btn primary" :disabled="form.busy" @click="another">{{ t('New') }}</button>
    <h1 class="title"><a class="crumb" href="#" @click.prevent="back">{{ action.name }}</a> <span class="crumb-sep">/</span> {{ title }}</h1>
    <template v-if="(dirty || !form.id) && !form.locked">
      <button class="btn" :class="{ primary: !form.id }" :disabled="form.busy" @click="save">{{ t('Save') }}</button>
      <button class="btn" :disabled="form.busy" @click="discard">{{ t('Discard') }}</button>
      <span v-if="dirty" class="muted unsaved">{{ t('Unsaved changes') }}</span>
    </template>
    <span v-if="state.saved && !dirty" class="saved-tick" role="status">✓ {{ t('Saved') }}</span>
    </div>
    <div class="cp-right">
    <button v-if="form.id && !missing && may.unlink" class="btn danger quiet" :disabled="form.busy" @click="remove">{{ t('Delete') }}</button>
    </div>
  </div>
  <div v-if="missing" class="empty"><p class="empty-title">{{ t('This record no longer exists.') }}</p></div>
  <div v-else-if="version" class="form-body" :class="{ busy: form.busy }">
    <form-node :key="version" :node="arch"></form-node>
  </div>
  <div v-else class="empty">{{ t('Loading...') }}</div>
</div>
</template>
