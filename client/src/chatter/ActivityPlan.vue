<script>
// Plans an activity on a record, or changes one: what kind, what about, by when, and whose it is.
import { onMounted, reactive, ref } from 'vue'

import { api, session } from '../server/api.js'
import { activityKinds, today } from './chatter.js'
import { attempt } from '../shared/store.js'

export default {
  name: 'ActivityPlan',
  // activity: the one to change; nothing for a new one. `day`, `kind`: what a new one starts with.
  props: { model: String, id: Number, activity: Object, kind: Number },
  emits: ['done', 'cancel'],
  setup(props, { emit }) {
    const kinds = ref([])
    const busy = ref(false)
    const typed = ref(null)
    const was = props.activity
    const plan = reactive({
      kind: was ? was.activity_type_id.id : 0,
      summary: (was && was.summary) || '',
      note: (was && was.note) || '',
      day: was ? was.date_deadline : today(),
      whose: was ? was.user_id : { id: session.user.uid, name: session.user.name },
    })
    const choose = (kind) => {
      plan.kind = kind.id
      if (!was) {
        plan.day = today(kind.delay_count || 0)
      }
    }
    onMounted(() =>
      attempt(async () => {
        kinds.value = await activityKinds()
        if (!plan.kind && kinds.value.length) {
          choose(kinds.value.find((kind) => kind.id === props.kind) || kinds.value[0])
        }
      }),
    )
    const give = (one) => {
      plan.whose = one
      typed.value = null
    }
    const save = async () => {
      busy.value = true
      const values = { activity_type_id: plan.kind, summary: plan.summary.trim() || null, note: plan.note.trim() || null, date_deadline: plan.day, user_id: plan.whose.id }
      const done = await attempt(async () => {
        await (was ? api.model(`${props.model}.activity`, 'write', { ids: [was.id], values }) : api.model(`${props.model}.activity`, 'create', { values: { ...values, res_id: props.id } }))
        return true
      })
      busy.value = false
      if (done) {
        emit('done')
      }
    }
    return { kinds, plan, busy, typed, choose, give, save }
  },
}
</script>

<template>
<form class="plan" @submit.prevent="save" @keydown.esc="$emit('cancel')">
  <div class="plan-kinds" role="radiogroup" :aria-label="t('Activity type')">
    <button v-for="kind in kinds" :key="kind.id" class="plan-kind" :class="{ on: plan.kind === kind.id }" type="button" role="radio" :aria-checked="plan.kind === kind.id" @click="choose(kind)"><activity-icon :icon="kind.icon"></activity-icon>{{ kind.name }}</button>
  </div>
  <input v-model="plan.summary" v-focus class="f-input" type="text" :placeholder="t('What is it about?')" :aria-label="t('Summary')">
  <div class="plan-line">
    <label class="plan-cell"><span class="f-label">{{ t('Due') }}</span><input v-model="plan.day" class="f-input" type="date" required></label>
    <div class="plan-cell"><span class="f-label">{{ t('Assigned to') }}</span>
      <people-box :model="model" :id="id" :typed="typed" :searched="!!typed" @pick="give">
        <template #default="{ keys }"><input class="f-input" type="text" :value="typed === null ? plan.whose.name : typed" :placeholder="plan.whose.name" :aria-label="t('Assigned to')" @focus="typed = ''" @blur="typed = null" @input="typed = $event.target.value" @keydown="keys($event)"></template>
      </people-box>
    </div>
  </div>
  <textarea v-model="plan.note" class="f-input" rows="2" :placeholder="t('Anything to remember...')" :aria-label="t('Note')"></textarea>
  <div class="writer-foot">
    <button class="btn quiet" type="button" @click="$emit('cancel')">{{ t('Discard') }}</button>
    <button class="btn primary" type="submit" :disabled="busy || !plan.kind || !plan.day">{{ activity ? t('Save') : t('Plan it') }}</button>
  </div>
</form>
</template>
