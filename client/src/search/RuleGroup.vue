<script>
// One group of a custom filter's rules: whether all, any or none of them must hold, and each rule as a line (a field, what
// is asked of it, a value), a group within it, or the rules of the records a field leads to. Fields are only those the
// server described to this person; the server checks them again when it is asked.
import { fieldsOf } from '../shared/exchange.js'
import { newBranch, newRule, operatorsFor, searchableFields } from './conditions.js'

const DEEPEST = 4 // groups within groups: the server takes 8 "any" within one another, a person rarely wants more than this

export default {
  name: 'RuleGroup',
  props: { group: Object, fields: Array, deep: { type: Number, default: 0 } },
  setup(props) {
    const fieldOf = (rule) => props.fields.find((field) => field.name === rule.field)
    const operatorOf = (rule) => operatorsFor(fieldOf(rule))[rule.at]
    // The rules of the records a field leads to are about that model's fields: asked when the branch is opened.
    const openBranch = async (rule) => {
      const operator = operatorOf(rule)
      if (!operator.branch) {
        rule.group = null
        return
      }
      rule.group = rule.group || { mode: 'all', rules: [] }
      rule.fieldsBelow = searchableFields(await fieldsOf(fieldOf(rule).model).catch(() => []))
      if (rule.group.rules.length === 0 && rule.fieldsBelow.length) {
        rule.group.rules.push(newRule(rule.fieldsBelow[0]))
      }
    }
    const addRule = () => props.fields.length && props.group.rules.push(newRule(props.fields[0]))
    const addBranch = () => props.group.rules.push({ ...newBranch(), group: { mode: 'any', rules: props.fields.length ? [newRule(props.fields[0])] : [] } })
    const pickField = (rule, name) => {
      Object.assign(rule, newRule(props.fields.find((field) => field.name === name)), { fieldsBelow: null })
      openBranch(rule)
    }
    const pickOperator = (rule, at) => {
      const before = operatorOf(rule)
      rule.at = Number(at)
      const now = operatorOf(rule)
      if (before.value !== now.value) {
        rule.value = now.value === 'choices' ? [] : ''
      }
      openBranch(rule)
    }
    const toggleChoice = (rule, key) => {
      const at = rule.value.indexOf(key)
      return at < 0 ? rule.value.push(key) : rule.value.splice(at, 1)
    }
    const remove = (at) => props.group.rules.splice(at, 1)
    return { DEEPEST, fieldOf, operatorOf, operatorsFor, addRule, addBranch, pickField, pickOperator, toggleChoice, remove }
  },
}
</script>

<template>
<div class="rule-group" :class="{ inner: deep > 0 }">
  <div class="rule-mode">
    <select :value="group.mode" class="f-input" :aria-label="t('Which of the rules')" @change="group.mode = $event.target.value">
      <option value="all">{{ t('All of these') }}</option>
      <option value="any">{{ t('Any of these') }}</option>
      <option value="none">{{ t('None of these') }}</option>
    </select>
  </div>
  <div v-for="(rule, at) in group.rules" :key="at" class="rule-line">
    <template v-if="rule.kind === 'group'">
      <rule-group :group="rule.group" :fields="fields" :deep="deep + 1"></rule-group>
    </template>
    <template v-else>
      <div class="rule-parts">
        <select class="f-input rule-field" :value="rule.field" :aria-label="t('Field')" @change="pickField(rule, $event.target.value)">
          <option v-for="field in fields" :key="field.name" :value="field.name">{{ field.label }}</option>
        </select>
        <select class="f-input rule-op" :value="rule.at" :aria-label="t('Condition')" @change="pickOperator(rule, $event.target.value)">
          <option v-for="(operator, index) in operatorsFor(fieldOf(rule))" :key="index" :value="index">{{ operator.label() }}</option>
        </select>
        <input v-if="operatorOf(rule).value === 'text'" v-model="rule.value" class="f-input rule-value" type="text" :aria-label="t('Value')">
        <input v-else-if="operatorOf(rule).value === 'number'" v-model="rule.value" class="f-input rule-value" type="number" step="any" :aria-label="t('Value')">
        <input v-else-if="operatorOf(rule).value === 'date'" v-model="rule.value" class="f-input rule-value" type="date" :aria-label="t('Value')">
        <input v-else-if="operatorOf(rule).value === 'datetime'" v-model="rule.value" class="f-input rule-value" type="datetime-local" :aria-label="t('Value')">
        <span v-else-if="operatorOf(rule).value === 'choices'" class="rule-choices">
          <label v-for="pair in fieldOf(rule).selection || []" :key="pair[0]"><input type="checkbox" :checked="rule.value.includes(pair[0])" @change="toggleChoice(rule, pair[0])"> {{ pair[1] }}</label>
        </span>
      </div>
      <rule-group v-if="operatorOf(rule).branch && rule.group && rule.fieldsBelow && deep < DEEPEST" :group="rule.group" :fields="rule.fieldsBelow" :deep="deep + 1"></rule-group>
    </template>
    <button class="tag-x rule-x" type="button" :aria-label="t('Delete')" @click="remove(at)">×</button>
  </div>
  <div class="rule-add">
    <button class="btn" type="button" :disabled="!fields.length" @click="addRule">+ {{ t('Rule') }}</button>
    <button v-if="deep < DEEPEST" class="btn" type="button" :disabled="!fields.length" @click="addBranch">+ {{ t('Group') }}</button>
  </div>
</div>
</template>
