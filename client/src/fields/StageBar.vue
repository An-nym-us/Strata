<script>
// widget="statusbar": the steps a record goes through, with the one it is at. For a choice field
// its choices; for a link, the records it may point at (in their order, under the view's domain).
// Where the view says options="{'clickable': '1'}", a press moves the record there at once.
import { computed, inject, ref, watch } from 'vue'

import { api } from '../server/api.js'
import { written } from '../views/pyexpr.js'

const MOST = 40 // steps read; a bar of more is no bar

export default {
  name: 'StageBar',
  props: { field: Object, attrs: Object, value: null, readonly: Boolean },
  setup(props) {
    const form = inject('form')
    const steps = ref([])
    const here = computed(() => (props.value && typeof props.value === 'object' ? props.value.id : props.value))
    const domain = computed(() => written(props.attrs.domain, form.values, []))
    const visible = String(props.attrs.statusbar_visible || '').split(',').filter(Boolean)
    watch(
      () => [props.field.name, JSON.stringify(domain.value)],
      async (asked, before, whenStale) => {
        let stale = false
        whenStale(() => (stale = true)) // the project changed again: its steps, not these
        if (props.field.type === 'selection') {
          steps.value = props.field.selection.filter((choice) => !visible.length || visible.includes(choice.value) || choice.value === here.value)
          return
        }
        // A step the person may not read is not there for them: the bar then shows where the record is.
        const got = await api.model(props.field.model, 'name_search', { name: '', domain: domain.value, limit: MOST }).catch(() => ({ result: [] }))
        if (!stale) {
          steps.value = got.result.map(([value, label]) => ({ value, label }))
        }
      },
      { immediate: true },
    )
    // The step it is at is always shown, also one the conditions leave out.
    const shown = computed(() => {
      const known = steps.value.some((step) => step.value === here.value)
      return known || !here.value || props.field.type === 'selection' ? steps.value : [...steps.value, { value: here.value, label: props.value.name || '' }]
    })
    const clickable = computed(() => !props.readonly && Boolean(Number(written(props.attrs.options, {}, {}).clickable || 0)))
    const go = (step) => {
      if (clickable.value && step.value !== here.value) {
        form.setValue(props.field.name, props.field.type === 'selection' ? step.value : { id: step.value, name: step.label })
        form.settle(props.field.name)
      }
    }
    return { here, shown, clickable, go }
  },
}
</script>

<template>
<div class="statusbar" :class="{ clickable }" role="group" :aria-label="field.label">
  <button v-for="step in shown" :key="step.value" class="status" :class="{ on: step.value === here }" type="button" :disabled="!clickable" :aria-pressed="step.value === here" @click="go(step)">{{ step.label }}</button>
</div>
</template>
