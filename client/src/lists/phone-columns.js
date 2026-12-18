// The columns a list shows on a phone: the record's name and at most three more, chosen here and nowhere else.
// Required fields come first, then the view's own order; the data and the view's full column list are unchanged.

export const PHONE_COLUMN_COUNT = 4

const isName = (column) => column.name === 'name' || column.name === 'display_name'
const isRequired = (column) => Boolean((column.field && column.field.required) || (column.node && column.node.attrs && (column.node.attrs.required === '1' || column.node.attrs.required === 'true')))

// `columns`: a list view's columns ({ name, label, field, node }), as views.js's listColumns gives them.
// The name column (or the first column, where the view has none) is always first; then the required columns and the
// rest of the view's order, up to three more. A view with fewer columns keeps them all; none stays none.
export function phoneColumns(columns) {
  if (!Array.isArray(columns) || columns.length === 0) {
    return []
  }
  const first = columns.find(isName) || columns[0]
  const rest = columns.filter((column) => column !== first)
  return [first, ...rest.filter(isRequired), ...rest.filter((column) => !isRequired(column))].slice(0, PHONE_COLUMN_COUNT)
}
