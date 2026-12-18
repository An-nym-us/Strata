// Custom filters, as Odoo's "Add Custom Filter": a tree of rules a person builds from the fields they may see, and the
// search conditions it stands for. The server checks every field and refuses those the person may not see; this only
// offers what describe gave.
import { and, or, single } from '../shared/domain.js'
import { fromBox } from '../server/moments.js'
import { t } from '../shared/texts.js'

const TEXTS = ['char', 'text', 'html']
const NUMBERS = ['integer', 'float', 'monetary']
const MOMENTS = ['date', 'datetime']
const LINKS = ['many2one', 'one2many', 'many2many']

// What a rule can ask of a field: `op` is the condition's operator, `value` what is typed ('text', 'number', 'date',
// 'choices' or '' for none), `fixed` the value of a rule that needs none, and `branch` a rule with rules of its own about
// the records the field leads to.
const SET = { op: '!=', fixed: false, value: '', label: () => t('is set') }
const NOT_SET = { op: '=', fixed: false, value: '', label: () => t('is not set') }
export function operatorsFor(field) {
  const type = field.type
  if (TEXTS.includes(type)) {
    return [
      { op: 'ilike', value: 'text', label: () => t('contains') },
      { op: 'not ilike', value: 'text', label: () => t('does not contain') },
      { op: '=', value: 'text', label: () => t('is equal to') },
      { op: '!=', value: 'text', label: () => t('is not equal to') },
      SET,
      NOT_SET,
    ]
  }
  if (NUMBERS.includes(type) || MOMENTS.includes(type)) {
    const value = MOMENTS.includes(type) ? (type === 'date' ? 'date' : 'datetime') : 'number'
    const after = MOMENTS.includes(type)
    return [
      { op: '=', value, label: () => t('is equal to') },
      { op: '!=', value, label: () => t('is not equal to') },
      { op: '>', value, label: () => (after ? t('is after') : t('is greater than')) },
      { op: '>=', value, label: () => (after ? t('is on or after') : t('is greater than or equal to')) },
      { op: '<', value, label: () => (after ? t('is before') : t('is less than')) },
      { op: '<=', value, label: () => (after ? t('is on or before') : t('is less than or equal to')) },
      SET,
      NOT_SET,
    ]
  }
  if (type === 'boolean') {
    return [
      { op: '=', fixed: true, value: '', label: () => t('is set') },
      { op: '=', fixed: false, value: '', label: () => t('is not set') },
    ]
  }
  if (type === 'selection') {
    return [{ op: 'in', value: 'choices', label: () => t('is in') }, { op: 'not in', value: 'choices', label: () => t('is not in') }, SET, NOT_SET]
  }
  if (LINKS.includes(type)) {
    return [
      { op: 'ilike', value: 'text', label: () => t('name contains') },
      { op: 'not ilike', value: 'text', label: () => t('name does not contain') },
      { op: 'any', branch: true, value: '', label: () => t('matches') },
      { op: 'not any', branch: true, value: '', label: () => t('matches none of') },
      SET,
      NOT_SET,
    ]
  }
  return [SET, NOT_SET]
}

// The fields a rule can be about: those the server can search on, by label.
export const searchableFields = (fields) => fields.filter((field) => field.searchable && field.type !== 'binary').sort((one, other) => one.label.localeCompare(other.label))

// An empty group of rules: all of them must hold ('all'), one of them ('any'), or none of them ('none').
export const newGroup = (mode = 'all') => ({ mode, rules: [] })
// A group within a group, about the same records.
export const newBranch = () => ({ kind: 'group', group: newGroup('any') })
// A rule about `field`, with its first operator.
export function newRule(field) {
  const first = operatorsFor(field)[0]
  return { field: field.name, at: 0, value: first.value === 'choices' ? [] : '', group: first.branch ? newGroup() : null }
}

// Whether a rule says enough to be asked: a value where one is typed, a branch with a whole rule in it.
export function ruleIsWhole(rule, field, fields) {
  if (rule.kind === 'group') {
    return groupIsWhole(rule.group, fields)
  }
  const operator = field && operatorsFor(field)[rule.at]
  if (!operator) {
    return false
  }
  if (operator.branch) {
    return groupIsWhole(rule.group, rule.fieldsBelow)
  }
  if (operator.value === 'choices') {
    return Array.isArray(rule.value) && rule.value.length > 0
  }
  return !operator.value || String(rule.value).trim() !== ''
}
// Whether every rule of a group is whole; `fields` are those its rules are about. An empty group is not.
export function groupIsWhole(group, fields) {
  return Boolean(group) && group.rules.length > 0 && group.rules.every((rule) => ruleIsWhole(rule, (fields || []).find((field) => field.name === rule.field), fields))
}

// What a rule asks for, as the server takes it: a moment typed on the person's clock is sent as the server keeps it (UTC).
function valueOf(operator, typed) {
  if ('fixed' in operator) {
    return operator.fixed
  }
  if (operator.value === 'number') {
    return Number(typed)
  }
  if (operator.value === 'datetime') {
    return fromBox(typed) // on the clock of the time zone the person chose
  }
  return typed
}

// The search conditions a group stands for; a branch keeps the fields of the records it is about in `fieldsBelow`.
export function domainOf(group, fields) {
  const parts = group.rules.map((rule) => {
    if (rule.kind === 'group') {
      return single(domainOf(rule.group, fields))
    }
    const field = fields.find((one) => one.name === rule.field)
    const operator = operatorsFor(field)[rule.at]
    if (operator.branch) {
      return [[rule.field, operator.op, domainOf(rule.group, rule.fieldsBelow || [])]]
    }
    return [[rule.field, operator.op, valueOf(operator, rule.value)]]
  })
  if (group.mode === 'none') {
    return ['!', ...or(...parts)]
  }
  return group.mode === 'any' ? or(...parts) : single(and(...parts))
}

// The words a facet shows for a group: "Name contains "Acme" and Country is set".
export function wordsOf(group, fields) {
  const said = group.rules.map((rule) => {
    if (rule.kind === 'group') {
      return `(${wordsOf(rule.group, fields)})`
    }
    const field = fields.find((one) => one.name === rule.field)
    const operator = operatorsFor(field)[rule.at]
    if (operator.branch) {
      return `${field.label} ${operator.label()} (${wordsOf(rule.group, rule.fieldsBelow || [])})`
    }
    const value = operator.value === 'choices' ? rule.value.map((key) => (field.selection || []).find((pair) => pair[0] === key)?.[1] ?? key).join(', ') : rule.value
    return [field.label, operator.label(), operator.value === 'text' ? `"${value}"` : value].filter((part) => part !== '').join(' ')
  })
  if (group.mode === 'none') {
    return `${t('none of')}: ${said.join(` ${t('or')} `)}`
  }
  return said.join(group.mode === 'any' ? ` ${t('or')} ` : ` ${t('and')} `)
}

// What a custom filter keeps in the address: its conditions and its words, nothing else (the fields below a branch are
// asked again when it is edited).
export const keptFilter = (group, fields) => ({ domain: domainOf(group, fields), words: wordsOf(group, fields) })

// The fields a list can be grouped by: those the database sorts and groups by, one value to a record.
export const groupable = (field) => Boolean(field.sortable) && !['one2many', 'many2many', 'binary', 'text', 'html'].includes(field.type)
export const groupableFields = (fields) => Object.values(fields).filter(groupable).sort((one, other) => one.label.localeCompare(other.label))

// The grouping a person chose from the fields ('field:partner_id'), in the shape of a view's own; a date by its month.
// Null for anything else, a field that is not described, or one that cannot be grouped by.
export function customGrouping(name, fields) {
  const field = typeof name === 'string' && name.startsWith('field:') && Object.hasOwn(fields, name.slice(6)) ? fields[name.slice(6)] : null
  if (!field || !groupable(field)) {
    return null
  }
  return { name, label: field.label, field: field.name, by: MOMENTS.includes(field.type) ? 'month' : '' }
}
