<script>
// A view's XML as text for debug mode: a real textarea over the coloured pieces of the same
// text, line numbers at the left, the problem line marked and its message below with a button
// that goes there. Save and Discard leave the choice to the parent. It asks the server nothing,
// stores nothing and emits only what the person does.
import { computed, nextTick, ref, watch } from 'vue'

import { t } from '../shared/texts.js'
import { indentAfter, lineOf, piecesOf, placeOf } from './xml-text.js'

// The text the editor shows for a given value, never null.
function textShown(value) {
  return value == null ? '' : String(value)
}

// The line a problem points at, or 0 when there is none or it names no real line.
function problemLineOf(problem) {
  const line = problem ? Number(problem.line) : 0
  return Number.isFinite(line) && line >= 1 ? Math.trunc(line) : 0
}

// Whether a key press is a plain one, with no modifier that gives it another meaning.
function plainPress(event) {
  return !event.shiftKey && !event.ctrlKey && !event.metaKey && !event.altKey
}

// Replaces what the textarea has selected with `inserted`, tells the parent the new text, and
// puts the caret after it once the textarea has taken the new value.
function insertText(draft, emit, event, inserted) {
  const target = event.target
  const value = target.value
  const start = typeof target.selectionStart === 'number' ? target.selectionStart : value.length
  const end = typeof target.selectionEnd === 'number' ? target.selectionEnd : start
  const next = value.slice(0, start) + inserted + value.slice(end)
  draft.value = next
  emit('change', next)
  const caret = start + inserted.length
  nextTick(() => {
    if (target.setSelectionRange) {
      target.setSelectionRange(caret, caret)
    }
  })
}

// What the person typed: nothing is emitted from a locked or busy editor.
function typedIn(props, emit, view, event) {
  if (props.locked || props.busy) {
    return
  }
  view.draft.value = event.target.value
  emit('change', view.draft.value)
}

// Saves the text now shown, unless the editor is locked or busy.
function saveText(props, emit, view) {
  if (props.locked || props.busy) {
    return
  }
  emit('save', view.draft.value)
}

// What a key does in the editor: Ctrl+S saves, Enter keeps the indentation, Tab puts in four
// spaces, and Escape then Tab lets Tab leave so the keyboard is never kept.
function keyIn(props, emit, view, event) {
  const key = typeof event.key === 'string' ? event.key : ''
  if (view.leaving.value) {
    view.leaving.value = false
    if (key === 'Tab') {
      return
    }
  }
  if (key === 'Escape') {
    if (typeof event.stopPropagation === 'function') {
      event.stopPropagation()
    }
    view.leaving.value = true
    return
  }
  if ((event.ctrlKey || event.metaKey) && !event.altKey && key.toLowerCase() === 's') {
    event.preventDefault()
    saveText(props, emit, view)
    return
  }
  if (props.locked || props.busy || !plainPress(event)) {
    return
  }
  if (key === 'Tab') {
    event.preventDefault()
    insertText(view.draft, emit, event, '    ')
    return
  }
  if (key === 'Enter') {
    event.preventDefault()
    const target = event.target
    const place = typeof target.selectionStart === 'number' ? target.selectionStart : target.value.length
    insertText(view.draft, emit, event, `\n${indentAfter(target.value, place)}`)
  }
}

// Keeps the coloured pre and the line numbers where the textarea is scrolled.
function syncScroll(view) {
  const target = view.input.value
  if (!target) {
    return
  }
  if (view.colours.value) {
    view.colours.value.scrollTop = target.scrollTop
    view.colours.value.scrollLeft = target.scrollLeft
  }
  if (view.numbers.value) {
    view.numbers.value.scrollTop = target.scrollTop
  }
}

// Puts the caret at the place of the problem and gives the textarea the focus, so the browser
// brings that line into sight.
function goToProblemLine(view, place) {
  const target = view.input.value
  if (!target) {
    return
  }
  target.focus()
  target.setSelectionRange(place, place)
}

export default {
  name: 'XmlEditor',
  props: { text: { type: String, default: '' }, problem: { type: Object, default: null }, locked: Boolean, busy: Boolean },
  emits: ['change', 'save', 'close'],
  setup(props, { emit }) {
    const input = ref(null)
    const colours = ref(null)
    const numbers = ref(null)
    const draft = ref(textShown(props.text))
    const leaving = ref(false)
    const view = { input, colours, numbers, draft, leaving }

    watch(
      () => props.text,
      (now) => {
        draft.value = textShown(now)
      },
    )

    const pieces = computed(() => piecesOf(draft.value))
    const lineCount = computed(() => lineOf(draft.value, draft.value.length).line)
    const lineNumbers = computed(() => Array.from({ length: lineCount.value }, (_, at) => at + 1))
    const problemLine = computed(() => problemLineOf(props.problem))
    const problemPlace = computed(() => (props.problem ? placeOf(draft.value, props.problem.line, props.problem.column) : 0))

    const typed = (event) => typedIn(props, emit, view, event)
    const keyed = (event) => keyIn(props, emit, view, event)
    const save = () => saveText(props, emit, view)
    const close = () => emit('close')
    const scrolled = () => syncScroll(view)
    const goToProblem = () => {
      if (props.problem) {
        goToProblemLine(view, problemPlace.value)
      }
    }
    // A new problem that names a line puts the caret there so the person may correct it at once.
    watch(
      () => props.problem,
      (now) => {
        if (now && problemLineOf(now)) {
          nextTick(() => {
            if (props.problem) {
              goToProblemLine(view, problemPlace.value)
            }
          })
        }
      },
    )
    watch(draft, () => nextTick(() => syncScroll(view)))

    // untested: the template, its styles, focus and scrolling are the browser's; node tests cover
    // xml-text.js and what these handlers and computed values give.
    return {
      t,
      input,
      colours,
      numbers,
      draft,
      pieces,
      lineNumbers,
      problemLine,
      problemPlace,
      typed,
      keyed,
      save,
      close,
      scrolled,
      goToProblem,
    }
  },
}
</script>

<template>
<div class="xml-editor">
  <div class="xml-editor-frame" :aria-busy="busy ? 'true' : 'false'">
    <div ref="numbers" class="xml-editor-numbers" aria-hidden="true">
      <div v-for="number in lineNumbers" :key="number" class="xml-editor-number" :class="{ 'xml-editor-problem-line': number === problemLine }">{{ number }}</div>
    </div>
    <div class="xml-editor-pane">
      <pre ref="colours" class="xml-editor-colours" aria-hidden="true"><span v-for="(piece, at) in pieces" :key="at" :class="'xml-editor-' + piece.kind">{{ piece.text }}</span></pre>
      <textarea
        ref="input"
        class="xml-editor-input"
        :value="draft"
        :readonly="locked || busy"
        :aria-label="t('View XML')"
        :aria-describedby="problem ? 'xml-editor-help xml-editor-problem' : 'xml-editor-help'"
        :aria-invalid="problem ? 'true' : null"
        spellcheck="false"
        autocomplete="off"
        autocapitalize="off"
        wrap="off"
        @input="typed"
        @keydown="keyed"
        @scroll="scrolled"
      ></textarea>
    </div>
  </div>
  <div class="xml-editor-tools">
    <template v-if="problem">
      <p id="xml-editor-problem" class="xml-editor-message" role="alert">{{ problem.message }}</p>
      <button class="btn quiet xml-editor-go" type="button" @click="goToProblem">{{ t('Go to line {0}', problemLine) }}</button>
    </template>
    <span class="grow"></span>
    <button class="btn primary xml-editor-save" type="button" :disabled="locked || busy" @click="save">{{ t('Save') }}</button>
    <button class="btn quiet xml-editor-close" type="button" @click="close">{{ t('Discard') }}</button>
  </div>
  <p id="xml-editor-help" class="xml-editor-help">{{ t('Ctrl+S saves. Enter keeps the indentation. Tab puts in four spaces. Press Escape and then Tab to leave the editor.') }}</p>
</div>
</template>

<style>
.xml-editor { display: flex; flex-direction: column; gap: 8px; min-width: 0; color: var(--ink); }
.xml-editor-frame { display: flex; height: 300px; max-height: 60vh; overflow: hidden; border: 1px solid var(--line); border-radius: var(--radius); background: var(--paper); }
.xml-editor-frame:focus-within { border-color: var(--accent); box-shadow: 0 0 0 1px var(--accent); }
.xml-editor-numbers { flex: none; overflow: hidden; padding: 8px 0; border-right: 1px solid var(--line); background: var(--ground); color: var(--ink-soft); font-family: ui-monospace, SFMono-Regular, Consolas, 'Cascadia Mono', Menlo, monospace; font-size: 13px; line-height: 20px; text-align: right; user-select: none; }
.xml-editor-number { height: 20px; padding: 0 8px 0 12px; font-variant-numeric: tabular-nums; }
.xml-editor-number.xml-editor-problem-line { background: var(--danger); color: var(--paper); font-weight: 600; }
.xml-editor-pane { position: relative; flex: 1 1 auto; min-width: 0; min-height: 0; }
.xml-editor-colours, .xml-editor-input { position: absolute; inset: 0; box-sizing: border-box; width: 100%; height: 100%; margin: 0; padding: 8px 10px; border: 0; font-family: ui-monospace, SFMono-Regular, Consolas, 'Cascadia Mono', Menlo, monospace; font-size: 13px; line-height: 20px; tab-size: 4; white-space: pre; }
.xml-editor-colours { overflow: hidden; background: var(--paper); color: var(--ink); pointer-events: none; }
.xml-editor-input { overflow: auto; resize: none; background: transparent; color: transparent; caret-color: var(--ink); outline: none; }
.xml-editor-tag { color: var(--accent); }
.xml-editor-name { color: var(--ink-soft); }
.xml-editor-value { color: var(--series-7); }
.xml-editor-comment { color: var(--ink-soft); }
.xml-editor-text { color: var(--ink); }
.xml-editor-other { color: var(--ink-soft); }
.xml-editor-tools { display: flex; align-items: center; flex-wrap: wrap; gap: 8px; min-height: 30px; }
.xml-editor-message { margin: 0; color: var(--danger); font-size: 12.5px; }
.xml-editor-help { margin: 0; color: var(--ink-soft); font-size: 12px; }
</style>
