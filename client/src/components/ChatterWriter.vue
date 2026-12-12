<script>
// The box a comment or a note is written in, or changed in afterwards. "@" offers the people who
// may open the record. Ctrl+Enter sends. What is typed is the parent's to keep (`modelValue`).
import { nextTick, onMounted, ref } from 'vue'

import { mentionAt, namedIn, withMention } from '../chatter.js'

export default {
  name: 'ChatterWriter',
  props: { model: String, id: Number, modelValue: String, people: { type: Array, default: () => [] }, hint: String, label: String, busy: Boolean, focused: Boolean, cancels: Boolean },
  emits: ['update:modelValue', 'send', 'cancel'],
  setup(props, { emit }) {
    const box = ref(null)
    const at = ref(null) // the name being typed
    const picked = props.people // everybody chosen so far, kept with the text by the parent; who is still named is said on sending
    const fit = () => {
      box.value.style.height = 'auto'
      box.value.style.height = `${box.value.scrollHeight + 2}px`
    }
    const look = () => (at.value = mentionAt(box.value.value, box.value.selectionStart))
    const typing = () => {
      emit('update:modelValue', box.value.value)
      look()
      fit()
    }
    const pick = async (one) => {
      const { text, caret } = withMention(props.modelValue, at.value, one.name)
      picked.push(one)
      at.value = null
      emit('update:modelValue', text)
      await nextTick()
      box.value.focus()
      box.value.setSelectionRange(caret, caret)
      fit()
    }
    const send = async () => {
      if (props.modelValue.trim() && !props.busy) {
        emit('send', props.modelValue, namedIn(props.modelValue, picked))
        await nextTick()
        fit()
      }
    }
    onMounted(() => {
      fit()
      if (props.focused) {
        box.value.focus()
        box.value.setSelectionRange(props.modelValue.length, props.modelValue.length)
      }
    })
    // The keys of the box itself, once the list of names had no use for them.
    const press = (event) => {
      if (event.key === 'Enter' && (event.ctrlKey || event.metaKey)) {
        event.preventDefault()
        send()
      } else if (event.key === 'Escape') {
        emit('cancel')
      }
    }
    return { box, at, look, typing, pick, send, press }
  },
}
</script>

<template>
<people-box class="writer" :model="model" :id="id" :typed="at ? at.typed : null" @pick="pick">
  <template #default="{ keys }">
    <textarea ref="box" class="f-input writer-text" rows="1" :value="modelValue" :placeholder="hint" :aria-label="hint" @input="typing" @click="look" @blur="at = null"
      @keydown="keys($event) || press($event)"></textarea>
    <div v-if="modelValue.trim() || cancels" class="writer-foot">
      <span class="muted writer-hint">{{ t('@ names somebody, Ctrl+Enter sends') }}</span>
      <button v-if="cancels" class="btn quiet" type="button" @click="$emit('cancel')">{{ t('Discard') }}</button>
      <button class="btn primary" type="button" :disabled="busy || !modelValue.trim()" @click="send">{{ label }}</button>
    </div>
  </template>
</people-box>
</template>
