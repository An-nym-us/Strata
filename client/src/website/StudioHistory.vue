<script>
// A page's published revisions: loads GET /api/studio/history/page/<id>, shows each revision's
// number, date, title and Current marker, and rolls a non-current revision back after asking.
// The page editor reloads the page and its catalog when a rollback is reported.
import { ref, watch } from 'vue'

import { api } from '../server/api.js'
import { notify, sure } from '../shared/store.js'
import { t } from '../shared/texts.js'

export default {
  name: 'StudioHistory',
  props: {
    pageId: { type: Number, required: true },
    refresh: { type: Number, default: 0 },
    busy: { type: Boolean, default: false },
    dirty: { type: Boolean, default: false },
    locked: { type: Boolean, default: false },
  },
  emits: ['rolled-back'],
  setup(props, { emit }) {
    const history = ref(null)
    const loading = ref(false)
    const problem = ref('')
    const rolling = ref(0)
    const load = async () => {
      loading.value = true
      problem.value = ''
      try {
        history.value = await api.studioHistory(props.pageId)
      } catch (failure) {
        problem.value = failure.message || String(failure)
        history.value = null
      } finally {
        loading.value = false
      }
    }
    watch(() => [props.pageId, props.refresh], load, { immediate: true })
    const isCurrent = (revision) => revision.is_current === true || Boolean(history.value && revision.id === history.value.current_revision_id)
    const rollback = async (revision) => {
      if (props.busy || props.locked || rolling.value) {
        return
      }
      const question = props.dirty
        ? t('Roll the page back to revision {0}? The unsaved changes in the open draft will be lost.', revision.number)
        : t('Roll the page back to revision {0}?', revision.number)
      const agreed = await sure(question, t('Roll back'))
      if (!agreed) {
        return
      }
      rolling.value = revision.id
      problem.value = ''
      try {
        const result = await api.rollbackStudioPage({ page_id: props.pageId, revision_id: revision.id })
        notify(t('Rolled back to revision {0}.', result.number), 'ok')
        emit('rolled-back', result)
        await load()
      } catch (failure) {
        problem.value = failure.message || String(failure)
        notify(problem.value)
      } finally {
        rolling.value = 0
      }
    }
    return { history, loading, problem, rolling, load, isCurrent, rollback, t }
  },
}
</script>

<template>
<!-- review: opus: rollback is disabled while a draft is open and always asks first; history list is append-only server data. -->
<section class="studio-history" aria-labelledby="studio-history-title">
  <div class="studio-history-head">
    <h2 id="studio-history-title" class="studio-panel-title">{{ t('History') }}</h2>
    <button class="btn" type="button" :disabled="loading" @click="load">{{ loading ? t('Loading...') : t('Refresh') }}</button>
  </div>
  <p v-if="problem" class="studio-problem" role="alert">{{ problem }}</p>
  <p v-else-if="loading && !history" class="studio-hint">{{ t('Cooking...') }}</p>
  <p v-else-if="history && !history.revisions.length" class="studio-hint">{{ t('No revisions yet. Publish the page to keep one.') }}</p>
  <ol v-else-if="history" class="studio-history-list">
    <li v-for="revision in history.revisions" :key="revision.id" class="studio-history-item" :class="{ 'is-current': isCurrent(revision) }">
      <div class="studio-history-main">
        <span class="studio-history-number">#{{ revision.number }}</span>
        <span class="studio-history-date">{{ revision.published_at }}</span>
        <span class="studio-history-title">{{ revision.title }}</span>
        <span v-if="isCurrent(revision)" class="studio-history-current">{{ t('Current') }}</span>
      </div>
      <button v-if="!isCurrent(revision)" class="btn" type="button" :disabled="busy || locked || Boolean(rolling)" :aria-label="t('Roll back to revision {0}', revision.number)" @click="rollback(revision)">{{ rolling === revision.id ? t('Rolling back...') : t('Roll back') }}</button>
    </li>
  </ol>
  <p v-if="locked && history && history.revisions.length" class="studio-hint">{{ t('Finish the open draft first: a page with an open draft cannot be rolled back.') }}</p>
</section>
</template>
