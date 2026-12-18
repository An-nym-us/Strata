<script>
// The + or - before a group of a pivot table: opens or closes it, or, under the last level, offers
// the fields to go on by.
import { t } from '../shared/texts.js'

export default { name: 'PivotOpen', props: { node: Object, last: Boolean, free: Array }, emits: ['toggle', 'pick'], setup: () => ({ t }) }
</script>

<template>
<button v-if="!last" class="pivot-open" type="button" :aria-expanded="node.open" :aria-label="node.label" @click="$emit('toggle')">{{ node.open ? '−' : '+' }}</button>
<field-menu v-else-if="free.length" :options="free" :title="t('Open by')" quiet @pick="(text) => $emit('pick', text)">+</field-menu>
</template>
