<script>
// The company picker in the bar, for someone with more than one company: tick the companies
// to work in (their records show), click a name to work in that one alone. The first ticked
// is the current company, where new records start. The server keeps the choice.
import { computed } from 'vue'

import { session } from '../api.js'
import { alone, shownOf, ticked } from '../companies.js'
import { staggerOf } from '../motion.js'
import { attempt, workIn } from '../store.js'

export default {
  name: 'CompanyPicker',
  setup() {
    const companies = computed(() => session.user.companies || [])
    const working = computed(() => session.user.allowed_company_ids || [])
    const shown = computed(() => shownOf(companies.value, working.value))
    const ask = (ids) => (ids === working.value ? null : attempt(() => workIn(ids)))
    const tick = (company, on) => ask(ticked(working.value, company.id, on))
    const only = (company) => ask(alone(company.id))
    return { companies, working, shown, tick, only, staggerOf }
  },
}
</script>

<template>
<div class="bar-drop bar-company">
  <button class="bar-link" type="button" :title="t('Companies you work in')">{{ shown.name }}<span v-if="shown.more" class="company-more">+{{ shown.more }}</span> ▾</button>
  <div class="bar-drop-list company-list">
    <div class="company-title">{{ t('Companies you work in') }}</div>
    <div v-for="(company, at) in companies" :key="company.id" class="company-row" :class="{ on: working.includes(company.id) }" :style="{ '--i': staggerOf(at) }">
      <input type="checkbox" :checked="working.includes(company.id)" :disabled="working.length === 1 && working[0] === company.id"
        :aria-label="company.name" @change="tick(company, $event.target.checked)">
      <button class="company-name" type="button" :title="t('Work in {0} alone', company.name)" @click="only(company)">{{ company.name }}</button>
      <span v-if="working[0] === company.id" class="company-current">{{ t('current') }}</span>
    </div>
    <div class="company-hint">{{ t('New records start in {0}.', shown.name) }}</div>
  </div>
</div>
</template>
