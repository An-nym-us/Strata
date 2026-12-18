<script>
// The API reference screen: the models on the left and, on the right, the chosen model's fields,
// methods and copyable curl and JavaScript requests. It draws only what it is given and asks the server nothing.
import { computed, onBeforeUnmount, ref } from 'vue'

import { asCurl, asFetch, requestsOf } from './api-reference.js'
import { t } from '../shared/texts.js'

// Whether a model's name or description contains what was typed for the search.
function modelHasText(model, typed) {
  return `${model.model || ''} ${model.description || ''}`.toLowerCase().includes(typed)
}

// The choices of a selection as "value: label" pairs, each in the order the server described them.
function choicesText(field) {
  return (field.selection || []).map((choice) => (choice.label ? `${choice.value}: ${choice.label}` : String(choice.value))).join(', ')
}

// The arguments of a method on one line, or the empty text when it takes none.
function argumentsText(method) {
  return (method.args || []).join(', ')
}

export default {
  name: 'ApiReference',
  props: {
    models: { type: Array, default: () => [] },
    described: { type: Object, default: null },
    site: { type: String, default: '' },
  },
  emits: ['choose'],
  setup(props, { emit }) {
    const typed = ref('')
    const picked = ref('')
    const copied = ref('')
    let timer = 0
    const chosenName = computed(() => props.described?.model || picked.value || props.models[0]?.model || '')
    const summary = computed(() => props.models.find((one) => one.model === chosenName.value) || null)
    const shownModels = computed(() => {
      const wanted = typed.value.trim().toLowerCase()
      return props.models.filter((one) => modelHasText(one, wanted))
    })
    const description = computed(() => props.described?.description || summary.value?.description || '')
    const fields = computed(() => props.described?.fields || [])
    const methods = computed(() => props.described?.methods || [])
    const cards = computed(() =>
      props.described
        ? requestsOf(chosenName.value, props.described).map((request, at) => ({
            key: at,
            ...request,
            curl: asCurl(props.site, request),
            script: asFetch(props.site, request),
          }))
        : [],
    )
    const chooseModel = (model) => {
      picked.value = model.model
      emit('choose', model.model)
    }
    const copyText = async (text, key) => {
      try {
        await navigator.clipboard.writeText(text)
        copied.value = key
        clearTimeout(timer)
        timer = setTimeout(() => (copied.value = ''), 1600)
      } catch {
        // no clipboard here (an old browser, a page not served safely): the shown command stays selectable
      }
    }
    onBeforeUnmount(() => clearTimeout(timer))
    return { t, typed, copied, chosenName, shownModels, description, fields, methods, cards, chooseModel, copyText, choicesText, argumentsText }
  },
}
</script>

<template>
<div class="api-reference">
  <aside class="api-reference-models" :aria-label="t('Models')">
    <div class="api-reference-models-bar">
      <h1 class="title">{{ t('API Reference') }}</h1>
      <input v-model="typed" class="f-input api-reference-search" type="search" :placeholder="t('Search models...')" :aria-label="t('Search models')">
    </div>
    <ul v-if="shownModels.length" class="api-reference-model-list">
      <li v-for="model in shownModels" :key="model.model">
        <button type="button" class="api-reference-model" :class="{ on: model.model === chosenName }" :aria-current="model.model === chosenName ? 'true' : null" @click="chooseModel(model)">
          <span class="api-reference-model-name">{{ model.model }}</span>
          <span v-if="model.description" class="muted api-reference-model-says">{{ model.description }}</span>
        </button>
      </li>
    </ul>
    <p v-else class="muted api-reference-none">{{ models.length ? t('No models match the search.') : t('No models.') }}</p>
  </aside>

  <section class="api-reference-detail">
    <template v-if="chosenName">
      <header class="api-reference-head">
        <h2 class="api-reference-title">{{ chosenName }}</h2>
        <p v-if="description" class="muted api-reference-description">{{ description }}</p>
      </header>

      <div v-if="!described" class="empty">{{ t('Cooking...') }}</div>
      <template v-else>
        <section class="api-reference-section">
          <h3>{{ t('Fields') }}</h3>
          <div v-if="fields.length" class="api-reference-sheet">
            <table class="api-reference-table">
              <thead>
                <tr>
                  <th>{{ t('Name') }}</th>
                  <th>{{ t('Type') }}</th>
                  <th>{{ t('Label') }}</th>
                  <th>{{ t('Required') }}</th>
                  <th>{{ t('Readonly') }}</th>
                  <th>{{ t('Links to') }}</th>
                  <th>{{ t('Choices') }}</th>
                </tr>
              </thead>
              <tbody>
                <tr v-for="field in fields" :key="field.name">
                  <td><code>{{ field.name }}</code></td>
                  <td>{{ field.type }}</td>
                  <td>{{ field.label }}</td>
                  <td>{{ field.required ? t('Yes') : t('No') }}</td>
                  <td>{{ field.readonly ? t('Yes') : t('No') }}</td>
                  <td><code v-if="field.model">{{ field.model }}</code></td>
                  <td class="api-reference-choices">{{ choicesText(field) }}</td>
                </tr>
              </tbody>
            </table>
          </div>
          <p v-else class="muted api-reference-none">{{ t('No fields.') }}</p>
        </section>

        <section class="api-reference-section">
          <h3>{{ t('Methods') }}</h3>
          <div v-if="methods.length" class="api-reference-sheet">
            <table class="api-reference-table">
              <thead>
                <tr>
                  <th>{{ t('Method') }}</th>
                  <th>{{ t('Arguments') }}</th>
                  <th>{{ t('Result') }}</th>
                  <th>{{ t('From outside') }}</th>
                </tr>
              </thead>
              <tbody>
                <tr v-for="method in methods" :key="method.name">
                  <td><code>{{ method.name }}</code></td>
                  <td><code v-if="argumentsText(method)">{{ argumentsText(method) }}</code><span v-else class="muted">{{ t('None') }}</span></td>
                  <td><code>{{ method.returns || '' }}</code></td>
                  <td>{{ method.remote === false ? t('No') : t('Yes') }}</td>
                </tr>
              </tbody>
            </table>
          </div>
          <p v-else class="muted api-reference-none">{{ t('No methods.') }}</p>
        </section>

        <section class="api-reference-section">
          <h3>{{ t('Requests') }}</h3>
          <div class="api-reference-requests">
            <details v-for="card in cards" :key="card.key" class="api-reference-request">
              <summary class="api-reference-request-head">
                <span class="api-reference-verb">{{ card.method }}</span>
                <span class="api-reference-request-title">{{ t(card.title) }}</span>
                <code class="api-reference-request-path">{{ card.path }}</code>
              </summary>
              <div class="api-reference-request-body">
                <p class="muted api-reference-says">{{ t(card.says) }}</p>
                <div class="api-reference-code-block">
                  <div class="api-reference-code-bar">
                    <span class="api-reference-code-name">curl</span>
                    <button class="btn quiet api-reference-copy" type="button" :aria-label="t('Copy curl for {0}', card.title)" :title="t('Copy curl for {0}', card.title)" @click="copyText(card.curl, card.key + '-curl')">{{ copied === card.key + '-curl' ? t('Copied') : t('Copy curl') }}</button>
                  </div>
                  <pre class="api-reference-code"><code>{{ card.curl }}</code></pre>
                </div>
                <div class="api-reference-code-block">
                  <div class="api-reference-code-bar">
                    <span class="api-reference-code-name">JavaScript</span>
                    <button class="btn quiet api-reference-copy" type="button" :aria-label="t('Copy JavaScript for {0}', card.title)" :title="t('Copy JavaScript for {0}', card.title)" @click="copyText(card.script, card.key + '-js')">{{ copied === card.key + '-js' ? t('Copied') : t('Copy JavaScript') }}</button>
                  </div>
                  <pre class="api-reference-code"><code>{{ card.script }}</code></pre>
                </div>
              </div>
            </details>
          </div>
        </section>
      </template>
    </template>
    <div v-else class="empty">{{ t('No models.') }}</div>
  </section>
</div>
</template>

<style>
.api-reference {
  display: grid;
  grid-template-columns: minmax(220px, 300px) minmax(0, 1fr);
  gap: 18px;
  align-items: start;
  animation: api-reference-in 0.2s ease both;
}
.api-reference-models,
.api-reference-sheet,
.api-reference-request {
  border: 1px solid var(--line);
  border-radius: var(--radius);
  background: var(--paper);
  color: var(--ink);
}
.api-reference-models {
  padding: 12px;
}
.api-reference-models-bar {
  display: grid;
  gap: 8px;
  margin-bottom: 10px;
}
.api-reference-models-bar .title {
  margin: 0;
  font-size: 17px;
}
.api-reference-search {
  width: 100%;
}
.api-reference-model-list {
  display: grid;
  gap: 2px;
  max-height: 70vh;
  margin: 0;
  padding: 0;
  overflow-y: auto;
  list-style: none;
}
.api-reference-model {
  display: grid;
  gap: 2px;
  width: 100%;
  padding: 6px 8px;
  border: 0;
  border-radius: var(--radius);
  background: none;
  color: var(--ink);
  font: inherit;
  text-align: left;
  cursor: pointer;
}
.api-reference-model:hover {
  background: var(--hover);
}
.api-reference-model.on {
  background: var(--accent-soft);
  color: var(--accent-soft-ink);
}
.api-reference-model-name {
  font-family: ui-monospace, SFMono-Regular, Consolas, monospace;
  font-size: 13px;
  overflow-wrap: anywhere;
}
.api-reference-model-says {
  font-size: 12px;
  overflow-wrap: anywhere;
}
.api-reference-detail {
  display: grid;
  gap: 14px;
  min-width: 0;
}
.api-reference-head {
  display: grid;
  gap: 2px;
}
.api-reference-title {
  margin: 0;
  font-size: 22px;
  font-weight: 600;
  overflow-wrap: anywhere;
}
.api-reference-description {
  margin: 0;
}
.api-reference-section {
  display: grid;
  gap: 8px;
  min-width: 0;
}
.api-reference-section h3 {
  margin: 0;
  font-size: 15px;
  font-weight: 600;
}
.api-reference-sheet {
  overflow-x: auto;
}
.api-reference-table {
  width: 100%;
  border-collapse: collapse;
  font-size: 12.5px;
}
.api-reference-table th {
  padding: 8px 10px;
  border-bottom: 1px solid var(--line);
  color: var(--ink-soft);
  font-size: 12px;
  font-weight: 600;
  text-align: left;
  white-space: nowrap;
}
.api-reference-table td {
  padding: 6px 10px;
  border-bottom: 1px solid var(--line-soft);
  vertical-align: top;
  overflow-wrap: anywhere;
}
.api-reference-table tbody tr:last-child td {
  border-bottom: 0;
}
.api-reference-table tbody tr:hover {
  background: var(--hover);
}
.api-reference-table code,
.api-reference-request-path,
.api-reference-code {
  font-family: ui-monospace, SFMono-Regular, Consolas, monospace;
}
.api-reference-choices {
  min-width: 120px;
}
.api-reference-requests {
  display: grid;
  gap: 8px;
}
.api-reference-request {
  overflow: hidden;
}
.api-reference-request-head {
  display: flex;
  flex-wrap: wrap;
  align-items: baseline;
  gap: 8px;
  padding: 9px 12px;
  cursor: pointer;
  list-style: none;
}
.api-reference-request-head::-webkit-details-marker {
  display: none;
}
.api-reference-request-head::before {
  content: '▸';
  color: var(--ink-soft);
}
.api-reference-request[open] > .api-reference-request-head::before {
  content: '▾';
}
.api-reference-request-head:hover {
  background: var(--hover);
}
.api-reference-verb {
  padding: 1px 6px;
  border-radius: var(--radius);
  background: var(--accent-soft);
  color: var(--accent-soft-ink);
  font-family: ui-monospace, SFMono-Regular, Consolas, monospace;
  font-size: 11px;
  font-weight: 600;
}
.api-reference-request-title {
  font-weight: 600;
}
.api-reference-request-path {
  min-width: 0;
  color: var(--ink-soft);
  font-size: 12px;
  overflow-wrap: anywhere;
}
.api-reference-request-body {
  display: grid;
  gap: 10px;
  padding: 10px 12px 12px;
  border-top: 1px solid var(--line);
}
.api-reference-says {
  margin: 0;
}
.api-reference-code-block {
  min-width: 0;
  border: 1px solid var(--line);
  border-radius: var(--radius);
  background: var(--ground);
  overflow: hidden;
}
.api-reference-code-bar {
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 8px;
  padding: 4px 6px 4px 10px;
  border-bottom: 1px solid var(--line);
}
.api-reference-code-name {
  color: var(--ink-soft);
  font-size: 12px;
  font-weight: 600;
}
.api-reference-copy {
  height: 24px;
  padding: 0 8px;
  font-size: 12px;
}
.api-reference-code {
  margin: 0;
  padding: 10px;
  color: var(--ink);
  font-size: 12.5px;
  line-height: 1.45;
  white-space: pre-wrap;
  overflow-wrap: anywhere;
}
.api-reference-none {
  margin: 0;
}
@keyframes api-reference-in {
  from {
    opacity: 0;
    transform: translateY(4px);
  }
}
@media (prefers-reduced-motion: reduce) {
  .api-reference {
    animation: none;
  }
}
</style>
