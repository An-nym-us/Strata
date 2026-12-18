<script>
// "Add Custom Filter": rules built from the fields of the model this person may see, added to the search as one facet.
import { computed, reactive, ref } from 'vue'

import { fieldsOf } from '../shared/exchange.js'
import { groupIsWhole, keptFilter, newGroup, newRule, searchableFields } from './conditions.js'

export default {
  name: 'CustomFilter',
  props: { model: String },
  emits: ['close', 'add'],
  setup(props, { emit }) {
    const fields = ref([])
    const group = reactive(newGroup())
    fieldsOf(props.model).then((all) => {
      fields.value = searchableFields(all)
      if (fields.value.length) {
        group.rules.push(newRule(fields.value[0]))
      }
    })
    const whole = computed(() => groupIsWhole(group, fields.value))
    const add = () => whole.value && emit('add', keptFilter(group, fields.value))
    return { fields, group, whole, add }
  },
}
</script>

<template>
<dialog-box :title="t('Add Custom Filter')" wide @close="$emit('close')">
  <p class="dialog-lead">{{ t('Records that meet these rules are shown; the rules of a field that leads to other records are about those records.') }}</p>
  <rule-group v-if="fields.length" :group="group" :fields="fields"></rule-group>
  <template #foot>
    <button class="btn" type="button" @click="$emit('close')">{{ t('Cancel') }}</button>
    <button class="btn primary" type="button" :disabled="!whole" @click="add">{{ t('Add') }}</button>
  </template>
</dialog-box>
</template>
