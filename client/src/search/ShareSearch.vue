<script>
// Whom a kept search of one's own is shared with: people of one's companies, and everyone in one of them. The server
// refuses whoever may not see all the search looks at, and says who; nothing here decides who may have it.
import { onMounted, reactive } from 'vue'

import { session } from '../server/api.js'
import { attempt } from '../shared/store.js'
import { share, sharingOf } from './saved.js'

export default {
  name: 'ShareSearch',
  props: { saved: Object }, // { id, name }
  emits: ['close'],
  setup(props, { emit }) {
    const said = reactive({ people: [], company: 0, ready: false, busy: false })
    const people = { name: 'user_ids', model: 'res.users', type: 'many2many' }
    const companies = (session.user.companies || []).filter((one) => (session.user.allowed_company_ids || []).includes(one.id))
    onMounted(async () => {
      Object.assign(said, (await attempt(() => sharingOf(props.saved.id))) || {}, { ready: true })
    })
    const save = async () => {
      said.busy = true
      const done = (await attempt(() => share(props.saved.id, said.people, said.company))) !== undefined
      said.busy = false
      if (done) {
        emit('close')
      }
    }
    return { said, people, companies, save }
  },
}
</script>

<template>
<dialog-box :title="t('Share {0}', saved.name)" :busy="said.busy" @close="$emit('close')">
  <div v-if="said.ready" class="share-search">
    <label class="f-label">{{ t('People') }}</label>
    <many2many-tags :field="people" v-model="said.people" :placeholder="t('Nobody')"></many2many-tags>
    <label class="f-label">{{ t('Everyone in') }}</label>
    <select v-model.number="said.company" class="f-input share-company">
      <option :value="0">{{ t('No company') }}</option>
      <option v-for="one in companies" :key="one.id" :value="one.id">{{ one.name }}</option>
    </select>
    <p class="muted">{{ t('Only people who may see everything this search looks at receive it.') }}</p>
  </div>
  <template #foot><span class="grow"></span><button class="btn quiet" type="button" @click="$emit('close')">{{ t('Cancel') }}</button><button class="btn primary share-save" type="button" :disabled="!said.ready || said.busy" @click="save">{{ t('Save') }}</button></template>
</dialog-box>
</template>
