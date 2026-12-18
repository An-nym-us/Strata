// The facts of one field of a screen, as the debug card tells them: what the server described of the
// field and what the view wrote on its <field> element. It asks the server nothing: all is given.
import { formatValue } from '../shared/format.js'
import { t } from '../shared/texts.js'

// The conditions a view may write on a field, in the order the card tells them; their labels say they are the view's.
const CONDITIONS = [
  ['invisible', 'view.invisible', 'Invisible'],
  ['readonly', 'view.readonly', 'Readonly in view'],
  ['required', 'view.required', 'Required in view'],
  ['domain', 'view.domain', 'Domain'],
  ['context', 'view.context', 'Context'],
  ['groups', 'view.groups', 'Groups'],
]

// The attributes of the <field> element; a whole view node, as xml.js reads it, is accepted too.
function viewAttrsOf(attrs) {
  return attrs && typeof attrs === 'object' && attrs.attrs && typeof attrs.attrs === 'object' ? attrs.attrs : attrs || {}
}

// How a screen draws the field: the view's widget, else the one a file field brings, else the tags of a many2many.
function widgetOf(field, view) {
  return view.widget || field.file || (field.type === 'many2many' ? 'many2many_tags' : '')
}

// A default as a new record would show it; null and an empty text still say they are the default.
function defaultText(value, field) {
  if (value === null || value === undefined) {
    return 'null'
  }
  const shown = formatValue(value, field)
  return shown === '' ? JSON.stringify(value) : field.type === 'boolean' ? t(shown) : shown
}

// The choices as "value: label" pairs in the server's order.
function choicesText(field) {
  return field.selection
    .map((choice) => (choice.label ? `${choice.value}: ${choice.label}` : String(choice.value)))
    .join(', ')
}

// The facts of one field, in order, each only when there is something to tell.
export function fieldFacts(field, attrs, model) {
  const described = field || {}
  const view = viewAttrsOf(attrs)
  const facts = []
  const add = (key, label, value) => {
    if (value !== '' && value !== null && value !== undefined) {
      facts.push({ key, label, value: String(value) })
    }
  }
  if (described.name) add('name', t('Field'), described.name)
  if (model) add('model', t('Model'), model)
  if (described.type) add('type', t('Type'), described.type)
  const widget = widgetOf(described, view)
  if (widget) add('widget', t('Widget'), widget)
  if (described.model) add('link', t('Links to'), described.model)
  if (described.domain) add('field.domain', t('Field domain'), described.domain)
  if (described.context) add('field.context', t('Field context'), described.context)
  if (Array.isArray(described.selection) && described.selection.length) add('choices', t('Choices'), choicesText(described))
  if (described.required) add('required', t('Required'), t('Yes'))
  if (described.readonly) add('readonly', t('Readonly'), t('Yes'))
  if (described.computed) add('computed', t('Computed'), t('Yes'))
  if (described.computed && typeof described.stored === 'boolean') add('stored', t('Stored'), described.stored ? t('Yes') : t('No'))
  if (Array.isArray(described.depends) && described.depends.length) add('depends', t('Depends on'), described.depends.join(', '))
  if (described.related) add('related', t('Related'), described.related)
  if (described.kept_on) add('kept_on', t('Kept on'), described.kept_on)
  if (described.size) add('size', t('Size'), described.size)
  if (typeof described.digits === 'number' && described.digits >= 0) add('digits', t('Digits'), described.digits)
  if (Object.hasOwn(described, 'default')) add('default', t('Default'), defaultText(described.default, described))
  for (const [name, key, label] of CONDITIONS) {
    const written = view[name]
    if (written !== undefined && written !== null && written !== '') add(key, t(label), written)
  }
  if (Array.isArray(described.apps)) add('apps', t('Apps'), described.apps.join(', ')) // the server sends them to whoever may know them
  if (described.help) add('help', t('Help'), described.help)
  return facts
}
