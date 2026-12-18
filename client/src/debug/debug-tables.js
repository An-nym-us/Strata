// What a table of facts shows: searching every column and sorting by one, with no screen around it.
// columns: [{ name, label, kind }], kind 'text', 'code', 'yes' (true or false) or 'number'; rows: plain objects.
// sort: { name, direction }, direction 'up', 'down' or '' for the order given.

// Whether a value is missing: it is searched as no word and sorts last both ways.
function isEmptyValue(value) {
  return value === null || value === undefined || value === ''
}

// The text a value is searched as, with small and capital letters alike; a yes kind is found by its words and its value.
function searchableText(column, value) {
  if (isEmptyValue(value)) {
    return ''
  }
  if (column.kind === 'yes') {
    return value ? 'yes true' : 'no false'
  }
  return String(value).toLowerCase()
}

// The order of two present values of a kind: numbers by value, yes before no, text and code ignoring case.
function comparedValues(left, right, kind) {
  if (kind === 'number') {
    const difference = Number(left) - Number(right)
    return difference < 0 ? -1 : difference > 0 ? 1 : 0
  }
  if (kind === 'yes') {
    return left === right ? 0 : left ? -1 : 1
  }
  return String(left).toLowerCase().localeCompare(String(right).toLowerCase())
}

// The rows that match `search` in any column, sorted by `sort`; equal rows keep their order and empty values stay last.
export function shownRows(columns, rows, search, sort) {
  const wanted = String(search ?? '').trim().toLowerCase()
  const found = wanted ? rows.filter((row) => columns.some((column) => searchableText(column, row[column.name]).includes(wanted))) : [...rows]
  const column = sort && columns.find((one) => one.name === sort.name)
  const factor = sort && sort.direction === 'up' ? 1 : sort && sort.direction === 'down' ? -1 : 0
  if (!column || !factor) {
    return found
  }
  return found
    .map((row, at) => ({ row, at }))
    .sort((left, right) => {
      const leftValue = left.row[column.name]
      const rightValue = right.row[column.name]
      const leftEmpty = isEmptyValue(leftValue)
      const rightEmpty = isEmptyValue(rightValue)
      if (leftEmpty || rightEmpty) {
        return leftEmpty === rightEmpty ? left.at - right.at : leftEmpty ? 1 : -1
      }
      const order = comparedValues(leftValue, rightValue, column.kind)
      return order ? order * factor : left.at - right.at
    })
    .map((one) => one.row)
}

// The rows a table draws: the first 200, or all of them after "Show all".
export function rowsToDraw(rows, showAll) {
  return showAll ? rows : rows.slice(0, 200)
}
