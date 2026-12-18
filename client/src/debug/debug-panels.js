// What the debug panels show, worked out from what the screen already has and from the server's
// debug answers: the columns and rows of each table and the record the facts table draws. No request.

// A value as one cell reads it: links written as text stay as written, lists and objects as JSON.
function cellText(value) {
  if (value === null || value === undefined) {
    return ''
  }
  if (typeof value === 'object') {
    return JSON.stringify(value)
  }
  return String(value)
}

// A list of groups as its words, a single group as it came.
function groupsText(groups) {
  return Array.isArray(groups) ? groups.map(cellText).join(', ') : cellText(groups)
}

// The columns of the fields table: the names fields_get gives a field.
export const VIEW_FIELD_COLUMNS = [
  { name: 'name', label: 'Name', kind: 'code' },
  { name: 'string', label: 'String', kind: 'text' },
  { name: 'type', label: 'Type', kind: 'code' },
  { name: 'relation', label: 'Relation', kind: 'code' },
  { name: 'required', label: 'Required', kind: 'yes' },
  { name: 'readonly', label: 'Readonly', kind: 'yes' },
  { name: 'stored', label: 'Stored', kind: 'yes' },
]

// The columns of the action table: each field of the action and its value.
export const ACTION_FIELD_COLUMNS = [
  { name: 'name', label: 'Field', kind: 'code' },
  { name: 'value', label: 'Value', kind: 'text' },
]

// The columns of the access rights table: who may read, write, create and delete.
export const ACCESS_RIGHT_COLUMNS = [
  { name: 'name', label: 'Name', kind: 'text' },
  { name: 'group', label: 'Group', kind: 'text' },
  { name: 'read', label: 'Read', kind: 'yes' },
  { name: 'write', label: 'Write', kind: 'yes' },
  { name: 'create', label: 'Create', kind: 'yes' },
  { name: 'unlink', label: 'Delete', kind: 'yes' },
]

// The columns of the record rules table: the groups, the domain and what each rule allows.
export const RECORD_RULE_COLUMNS = [
  { name: 'name', label: 'Name', kind: 'text' },
  { name: 'groups', label: 'Groups', kind: 'text' },
  { name: 'domain', label: 'Domain', kind: 'code' },
  { name: 'read', label: 'Read', kind: 'yes' },
  { name: 'write', label: 'Write', kind: 'yes' },
  { name: 'create', label: 'Create', kind: 'yes' },
  { name: 'unlink', label: 'Delete', kind: 'yes' },
]

// The facts of a screen's fields, by name: what fields_get calls the label and the relation are
// this server's `label` and `model` (an Odoo-shaped answer may say `string` and `relation`).
export function viewFieldRows(fields) {
  const known = fields && typeof fields === 'object' ? fields : {}
  return Object.entries(known)
    .map(([name, field]) => ({
      name,
      string: cellText(field && field.string !== undefined ? field.string : field && field.label),
      type: cellText(field && field.type),
      relation: cellText(field && field.relation !== undefined ? field.relation : field && field.model),
      required: Boolean(field && field.required),
      readonly: Boolean(field && field.readonly),
      stored: field && field.stored !== undefined ? Boolean(field.stored) : null,
    }))
    .sort((left, right) => left.name.localeCompare(right.name))
}

// The action's own fields as rows, each value as one cell reads it.
export function actionFieldRows(action) {
  if (!action || typeof action !== 'object') {
    return []
  }
  return Object.entries(action)
    .map(([name, value]) => ({ name, value: cellText(value) }))
    .sort((left, right) => left.name.localeCompare(right.name))
}

// The access rights rows, as the server sent them, with the words of a group list in one cell.
export function accessRightRows(access) {
  return (Array.isArray(access) ? access : []).map((one) => ({
    name: cellText(one.name),
    group: groupsText(one.group),
    read: one.read === true,
    write: one.write === true,
    create: one.create === true,
    unlink: one.unlink === true,
  }))
}

// The record rules rows, as the server sent them, with the words of a group list in one cell.
export function recordRuleRows(rules) {
  return (Array.isArray(rules) ? rules : []).map((one) => ({
    name: cellText(one.name),
    groups: groupsText(one.groups),
    domain: cellText(one.domain),
    read: one.read === true,
    write: one.write === true,
    create: one.create === true,
    unlink: one.unlink === true,
  }))
}

// The inherited views of the debug answer as the list the panel draws: each with its name, app
// and the XML it contributes.
export function inheritedViews(answer) {
  const list = answer && answer.view && Array.isArray(answer.view.inherited) ? answer.view.inherited : []
  return list.map((one) => ({ id: one.id, name: one.name || '', app: one.app || '', arch: one.arch || '' }))
}

// The record the Record data facts draw: the record the form already holds, with the debug
// answer's kept values and its metadata laid over it. A link's [id, name] becomes the form's
// { id, name }, so the facts table names its model and id like any other link.
export function servedRecord(formRecord, answer) {
  const record = { ...(formRecord || {}) }
  if (!answer || typeof answer !== 'object') {
    return record
  }
  Object.assign(record, answer.values || {})
  if (answer.id !== undefined) {
    record.id = answer.id
  }
  for (const key of ['create_uid', 'write_uid']) {
    const link = answer[key]
    if (link === undefined) {
      continue
    }
    record[key] = Array.isArray(link) ? { id: link[0], name: link[1] } : link
  }
  for (const key of ['create_date', 'write_date', 'external_id']) {
    if (answer[key] !== undefined) {
      record[key] = answer[key]
    }
  }
  return record
}

// The field descriptions the facts table uses: the screen's own, with the external id the debug
// answer adds read as text.
export function recordFactFields(fields) {
  const known = fields && typeof fields === 'object' ? fields : {}
  return { ...known, external_id: known.external_id || { type: 'char' } }
}
