<script>
// What an app changes in the others, for who administers the database: the models of other apps it extends, with the
// fields it adds or changes and its methods that run before or after other apps' versions; the apps that extend its own
// models; and the screens of others it changes, each change with the element it is anchored on. A change found by its
// place, not by a name, may land elsewhere once another app adds something before it: it is marked.
import { titleOf } from './apps.js'
import { t } from '../shared/texts.js'

export default {
  name: 'AppChanges',
  props: { app: { type: String, required: true }, changes: { type: Object, required: true } },
  emits: ['close'],
  setup(props) {
    // The apps a method's versions belong to, the one that runs first first; this app's own stands out. An app with two versions
    // in a row (one of its own models and one it mixes in) is named once, with how many.
    const order = (apps) =>
      apps.reduce((out, name, at) => {
        const last = out[out.length - 1]
        if (last && last.name === name) {
          last.times += 1
        } else {
          out.push({ name, at, times: 1, own: name === props.app })
        }
        return out
      }, [])
    const loose = (screen) => screen.anchors.filter((anchor) => !anchor.named).length
    const nothing = () => !props.changes.models.length && !props.changes.changed_by.length && !props.changes.screens.length
    return { t, titleOf, order, loose, nothing }
  },
}
</script>

<template>
  <dialog-box :title="t('What {0} changes', titleOf(app))" wide @close="$emit('close')">
    <p v-if="nothing()" class="muted">{{ t('It changes no other app, and no app changes it.') }}</p>
    <section v-if="changes.models.length" class="changes-part">
      <h3>{{ t('Models of other apps it extends') }}</h3>
      <article v-for="(model, at) in changes.models" :key="model.model" class="change-card" :style="{ '--i': at }">
        <header><b>{{ model.model }}</b><span class="muted">{{ t('made by {0}', titleOf(model.made_by)) }}</span></header>
        <p v-if="model.fields.length" class="change-fields">
          <span v-for="field in model.fields" :key="field.name" class="change-field" :class="{ added: field.added }" :title="field.added ? t('Added by this app') : t('Changed by: {0}', field.apps.map(titleOf).join(', '))">{{ field.added ? '+' : '~' }} {{ field.name }}</span>
        </p>
        <div v-for="method in model.methods" :key="method.name" class="change-method">
          <code>{{ method.name }}</code>
          <ol class="change-order" :aria-label="t('Runs first')">
            <li v-for="one in order(method.apps)" :key="`${one.name} ${one.at}`" :class="{ own: one.own }">{{ titleOf(one.name) }}<span v-if="one.times > 1" class="muted"> &times;{{ one.times }}</span></li>
          </ol>
        </div>
      </article>
    </section>
    <section v-if="changes.changed_by.length" class="changes-part">
      <h3>{{ t('Apps that extend its models') }}</h3>
      <article v-for="(model, at) in changes.changed_by" :key="`${model.app} ${model.model}`" class="change-card" :style="{ '--i': at }">
        <header><b>{{ titleOf(model.app) }}</b><span class="muted">{{ model.model }}</span></header>
        <p v-if="model.fields.length" class="change-fields">
          <span v-for="field in model.fields" :key="field.name" class="change-field" :class="{ added: field.added }">{{ field.added ? '+' : '~' }} {{ field.name }}</span>
        </p>
        <div v-for="method in model.methods" :key="method.name" class="change-method">
          <code>{{ method.name }}</code>
          <ol class="change-order"><li v-for="one in order(method.apps)" :key="`${one.name} ${one.at}`">{{ titleOf(one.name) }}</li></ol>
        </div>
      </article>
    </section>
    <section v-if="changes.screens.length" class="changes-part">
      <h3>{{ t('Screens of other apps it changes') }}</h3>
      <article v-for="(screen, at) in changes.screens" :key="screen.view" class="change-card" :class="{ loose: loose(screen) }" :style="{ '--i': at }">
        <header><b>{{ screen.changes }}</b><span class="muted">{{ screen.model }}</span></header>
        <ul class="change-anchors">
          <li v-for="(anchor, place) in screen.anchors" :key="place" :class="{ loose: !anchor.named }" :title="anchor.named ? t('Found by its name: it stays put when the screen changes.') : t('Found by its place or its kind: another app adding something first may move it.')">
            <span class="change-where">{{ anchor.position }}</span><code>{{ anchor.at }}</code>
          </li>
        </ul>
      </article>
    </section>
    <template #foot><span class="grow"></span><button class="btn quiet" type="button" @click="$emit('close')">{{ t('Close') }}</button></template>
  </dialog-box>
</template>

<style>
.changes-part { margin-bottom: 18px; }
.changes-part h3 { margin: 0 0 8px; font-size: 13px; text-transform: uppercase; letter-spacing: 0.04em; color: var(--ink-soft); }
.change-card { border: 1px solid var(--line); border-radius: 8px; padding: 10px 12px; margin-bottom: 8px; animation: change-in 0.25s ease both; animation-delay: calc(var(--i, 0) * 40ms); }
.change-card.loose { border-left: 3px solid var(--series-4); }
.change-card header { display: flex; gap: 10px; align-items: baseline; flex-wrap: wrap; }
.change-fields { display: flex; flex-wrap: wrap; gap: 6px; margin: 8px 0 0; }
.change-field { font-size: 12px; padding: 2px 8px; border-radius: 10px; background: var(--hover); }
.change-field.added { background: color-mix(in srgb, var(--accent) 22%, transparent); }
.change-method { display: flex; gap: 10px; align-items: center; margin-top: 8px; flex-wrap: wrap; }
.change-order { display: flex; gap: 4px; list-style: none; margin: 0; padding: 0; flex-wrap: wrap; }
.change-order li { font-size: 12px; padding: 2px 8px; border-radius: 10px; border: 1px solid var(--line); }
.change-order li + li::before { content: '\2192'; margin-right: 6px; color: var(--ink-soft); }
.change-order li.own { border-color: var(--accent); }
.change-anchors { list-style: none; margin: 8px 0 0; padding: 0; display: grid; gap: 4px; }
.change-anchors li { display: flex; gap: 8px; align-items: baseline; font-size: 12px; }
.change-anchors li.loose code { color: var(--series-4); }
.change-where { min-width: 60px; color: var(--ink-soft); }
@keyframes change-in { from { opacity: 0; transform: translateY(6px); } }
@media (prefers-reduced-motion: reduce) { .change-card { animation: none; } }
</style>
