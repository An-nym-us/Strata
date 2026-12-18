<script>
// A background job as a ring that fills while it runs, with a tick, a cross or a pause in it once it is over.
import { computed } from 'vue'

import { jobWords, shareOf } from './jobs.js'

export default {
  name: 'JobMark',
  props: { progress: Object, large: Boolean, words: Boolean },
  setup(props) {
    const at = computed(() => props.progress || { state: 'waiting', done: 0, total: 0 })
    const share = computed(() => shareOf(at.value))
    const percent = computed(() => (share.value === null ? '' : `${Math.floor(share.value * 100)}%`))
    const said = computed(() => jobWords()[at.value.state])
    return { at, share, percent, said }
  },
}
</script>

<template>
<span class="job-mark" :class="[at.state, { large, unknown: at.state === 'running' && share === null }]" :title="said" role="img" :aria-label="at.state === 'running' ? said + ' ' + percent : said">
  <svg viewBox="0 0 40 40" aria-hidden="true">
    <circle class="job-track" cx="20" cy="20" r="16"></circle>
    <circle class="job-done" cx="20" cy="20" r="16" pathLength="100" :stroke-dasharray="(at.state === 'failed' ? 100 : (share || (at.state === 'running' ? 0.2 : 0)) * 100) + ' 100'"></circle>
    <path v-if="at.state === 'done'" class="job-sign" d="M13 20.5l5 5 9.5-11"></path>
    <path v-else-if="at.state === 'failed'" class="job-sign" d="M20 11.5v11M20 27v1"></path>
    <path v-else-if="at.state === 'stopped'" class="job-sign" d="M16 14v12M24 14v12"></path>
    <path v-else-if="at.state === 'waiting'" class="job-sign" d="M20 13v7.5l5 3"></path>
  </svg>
  <b v-if="large && at.state === 'running' && percent">{{ percent }}</b>
</span><span v-if="words" class="job-said" :class="at.state">{{ at.state === 'running' && percent ? percent : said }}</span>
</template>
