<script>
// Tiptap inside the closed rich-text schema: heading levels 2-4, bold, italic, bullet and
// ordered lists, blockquotes, hard breaks and http(s) links. Editor JSON goes through the adapter
// on the way in and out; an update the adapter refuses is shown, never emitted to the page.
import { EditorContent, useEditor } from '@tiptap/vue-3'
import { ref, watch } from 'vue'

import { richTextExtensions } from './editorSchema.js'
import { fromRichDoc, isSafeHttpUrl, toRichDoc } from './richtext.js'
import { t } from '../shared/texts.js'

export default {
  name: 'RichTextEditor',
  components: { EditorContent },
  props: {
    modelValue: { type: Object, required: true },
    label: { type: String, default: '' },
    disabled: { type: Boolean, default: false },
  },
  emits: ['update:modelValue', 'invalid'],
  setup(props, { emit }) {
    const problem = ref('')
    const linkUrl = ref('')
    const linkProblem = ref('')
    const read = (doc) => {
      try {
        return fromRichDoc(doc)
      } catch {
        return { type: 'doc' }
      }
    }
    const shown = () => {
      try {
        return JSON.stringify(toRichDoc(editor.value.getJSON()))
      } catch {
        return ''
      }
    }
    const editor = useEditor({
      content: read(props.modelValue),
      extensions: richTextExtensions,
      editable: !props.disabled,
      editorProps: {
        attributes: {
          class: 'rt-content',
          role: 'textbox',
          'aria-multiline': 'true',
          'aria-label': props.label || t('Rich text'),
        },
      },
      onUpdate: ({ editor: current }) => {
        try {
          const doc = toRichDoc(current.getJSON())
          problem.value = ''
          emit('update:modelValue', doc)
        } catch (failure) {
          problem.value = failure.message || String(failure)
          emit('invalid', problem.value)
        }
      },
    })
    // Another tree (undo, redo, a reload) changed this block's document: take it in without
    // echoing it back as an edit. Comparing canonical documents stops every echo loop.
    watch(
      () => props.modelValue,
      (incoming) => {
        const current = editor.value
        if (!current) {
          return
        }
        let wanted
        try {
          wanted = JSON.stringify(toRichDoc(fromRichDoc(incoming)))
        } catch (failure) {
          problem.value = failure.message || String(failure)
          return
        }
        if (shown() === wanted) {
          return
        }
        try {
          current.commands.setContent(fromRichDoc(incoming), { emitUpdate: false })
          problem.value = ''
        } catch (failure) {
          problem.value = failure.message || String(failure)
          emit('invalid', problem.value)
        }
      },
      { deep: true },
    )
    watch(
      () => props.disabled,
      (disabled) => {
        if (editor.value) {
          editor.value.setEditable(!disabled)
        }
      },
    )
    const chain = () => (editor.value ? editor.value.chain().focus() : null)
    const toggleBold = () => chain() && chain().toggleBold().run()
    const toggleItalic = () => chain() && chain().toggleItalic().run()
    const toggleBulletList = () => chain() && chain().toggleBulletList().run()
    const toggleOrderedList = () => chain() && chain().toggleOrderedList().run()
    const toggleBlockquote = () => chain() && chain().toggleBlockquote().run()
    const toggleHeading = (level) => chain() && chain().toggleHeading({ level }).run()
    const active = (name, attrs) => Boolean(editor.value && editor.value.isActive(name, attrs))
    const applyLink = () => {
      linkProblem.value = ''
      const address = linkUrl.value.trim()
      if (!isSafeHttpUrl(address)) {
        linkProblem.value = t('A link must be an http:// or https:// address of printable ASCII with no spaces, in 2048 characters at the most.')
        return
      }
      const current = chain()
      if (!current) {
        return
      }
      current.extendMarkRange('link').setLink({ href: address }).run()
    }
    const removeLink = () => {
      linkProblem.value = ''
      const current = chain()
      if (current) {
        current.extendMarkRange('link').unsetLink().run()
      }
    }
    return {
      editor,
      problem,
      linkUrl,
      linkProblem,
      active,
      toggleBold,
      toggleItalic,
      toggleBulletList,
      toggleOrderedList,
      toggleBlockquote,
      toggleHeading,
      applyLink,
      removeLink,
      t,
    }
  },
}
</script>

<template>
<!-- review: opus: Tiptap stays inside the closed schema; refused adapter output must never be emitted into the page tree. -->
<div class="rt-shell">
  <div class="rt-toolbar" role="toolbar" :aria-label="t('Text formatting')">
    <button class="rt-tool" type="button" :disabled="!editor || disabled" :aria-label="t('Bold')" :title="t('Bold')" :aria-pressed="active('bold')" @click="toggleBold"><strong>B</strong></button>
    <button class="rt-tool" type="button" :disabled="!editor || disabled" :aria-label="t('Italic')" :title="t('Italic')" :aria-pressed="active('italic')" @click="toggleItalic"><em>I</em></button>
    <button class="rt-tool" type="button" :disabled="!editor || disabled" :aria-label="t('Heading level 2')" :title="t('Heading level 2')" :aria-pressed="active('heading', { level: 2 })" @click="toggleHeading(2)">H2</button>
    <button class="rt-tool" type="button" :disabled="!editor || disabled" :aria-label="t('Heading level 3')" :title="t('Heading level 3')" :aria-pressed="active('heading', { level: 3 })" @click="toggleHeading(3)">H3</button>
    <button class="rt-tool" type="button" :disabled="!editor || disabled" :aria-label="t('Heading level 4')" :title="t('Heading level 4')" :aria-pressed="active('heading', { level: 4 })" @click="toggleHeading(4)">H4</button>
    <button class="rt-tool" type="button" :disabled="!editor || disabled" :aria-label="t('Bullet list')" :title="t('Bullet list')" :aria-pressed="active('bulletList')" @click="toggleBulletList">{{ t('Bullets') }}</button>
    <button class="rt-tool" type="button" :disabled="!editor || disabled" :aria-label="t('Numbered list')" :title="t('Numbered list')" :aria-pressed="active('orderedList')" @click="toggleOrderedList">{{ t('Numbers') }}</button>
    <button class="rt-tool" type="button" :disabled="!editor || disabled" :aria-label="t('Quote')" :title="t('Quote')" :aria-pressed="active('blockquote')" @click="toggleBlockquote">{{ t('Quote') }}</button>
  </div>
  <div class="rt-link-row">
    <label class="rt-link-label">
      <span>{{ t('Link address') }}</span>
      <input v-model="linkUrl" class="f-input rt-url" type="url" inputmode="url" placeholder="https://" :disabled="!editor || disabled" :aria-label="t('Link address')" @keydown.enter.prevent="applyLink">
    </label>
    <button class="rt-tool" type="button" :disabled="!editor || disabled" :aria-label="t('Apply link')" :title="t('Apply link to the selected words')" @click="applyLink">{{ t('Link') }}</button>
    <button class="rt-tool" type="button" :disabled="!editor || disabled" :aria-label="t('Remove link')" :title="t('Remove the link from the selected words')" @click="removeLink">{{ t('Unlink') }}</button>
  </div>
  <div class="rt-editor">
    <EditorContent v-if="editor" :editor="editor" />
  </div>
  <p v-if="problem" class="rt-problem" role="alert">{{ t('The text was not changed: {0}', problem) }}</p>
  <p v-if="linkProblem" class="rt-problem" role="alert">{{ linkProblem }}</p>
</div>
</template>
