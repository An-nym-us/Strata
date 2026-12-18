<script>
// One password box in a database dialog: its label, a hidden type and the autocomplete the browser needs.
export default {
  name: 'PasswordField',
  props: {
    modelValue: { type: String, default: '' },
    label: { type: String, required: true },
    name: { type: String, required: true },
    autocomplete: { type: String, default: 'current-password' },
    focus: Boolean,
    required: Boolean,
  },
  emits: ['update:modelValue'],
}
</script>

<template>
<label class="database-field">
  <span>{{ label }}</span>
  <input class="f-input" :name="name" :value="modelValue" type="password" :autocomplete="autocomplete" :required="required" v-focus="focus" @input="$emit('update:modelValue', $event.target.value)">
</label>
</template>
