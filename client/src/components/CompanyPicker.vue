<script>
// The company picker in the bar, for someone with more than one company: tick the companies
// to work in (their records show), click a name to work in that one alone. The first ticked
// is the current company, where new records start. The server keeps the choice. A branch stands
// under its parent company; ticking a company ticks its branches too, as in Odoo.
import { computed } from 'vue'

import { session } from '../api.js'
import { alone, shownOf, ticked, treeOf } from '../companies.js'
import { staggerOf } from '../motion.js'
import { attempt, workIn } from '../store.js'

export default {
  name: 'CompanyPicker',
  setup() {
    const companies = computed(() => session.user.companies || [])
    const working = computed(() => session.user.allowed_company_ids || [])
    const shown = computed(() => shownOf(companies.value, working.value))
    const rows = computed(() => treeOf(companies.value, session.user.parent_companies || []))
    // Unticking it would leave nowhere to work.
    const stays = (company) => working.value.includes(company.id) && ticked(working.value, company.id, false, companies.value) === working.value
    const ask = (ids) => (ids === working.value ? null : attempt(() => workIn(ids)))
    const tick = (company, on) => ask(ticked(working.value, company.id, on, companies.value))
    const only = (company) => ask(alone(company.id, companies.value))
    return { rows, stays, working, shown, tick, only, staggerOf }
  },
}
</script>

<template>
<div class="bar-drop bar-company">
  <button class="bar-link" type="button" :title="t('Companies you work in')">{{ shown.name }}<span v-if="shown.more" class="company-more">+{{ shown.more }}</span> ▾</button>
  <div class="bar-drop-list company-list">
    <div class="company-title">{{ t('Companies you work in') }}</div>
    <div v-for="(company, at) in rows" :key="company.id" class="company-row" :class="{ on: working.includes(company.id), above: !company.mine }" :style="{ '--i': staggerOf(at), '--depth': company.depth }">
      <template v-if="company.mine">
        <input type="checkbox" :checked="working.includes(company.id)" :disabled="stays(company)"
          :aria-label="company.name" @change="tick(company, $event.target.checked)">
        <button class="company-name" type="button" :title="t('Work in {0} alone', company.name)" @click="only(company)">{{ company.name }}</button>
        <span v-if="working[0] === company.id" class="company-current">{{ t('current') }}</span>
      </template>
      <span v-else class="company-name">{{ company.name }}</span>
    </div>
    <div class="company-hint">{{ t('New records start in {0}.', shown.name) }}</div>
  </div>
</div>
</template>
