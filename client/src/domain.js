// Search conditions, written as Odoo and the server write them: a list where
// conditions side by side must all hold, and '|', '&', '!' stand before what
// they apply to.

// The lists among these that hold something. A condition is always a list: anything else
// (a number, a text, an object) is refused rather than read letter by letter.
function lists(domains) {
  return domains.filter((domain) => {
    if (domain === undefined || domain === null) {
      return false
    }
    if (!Array.isArray(domain)) {
      throw new Error(`a search condition is a list, not a ${typeof domain}`)
    }
    return domain.length > 0
  })
}

// The same conditions as one expression, with every "and" written out, so it
// can be put after a '|' or a '!'.
export function single(domain) {
  if (lists([domain]).length === 0) {
    return []
  }
  // How many whole expressions the list holds: an operator needs one more.
  let expressions = 0
  let wanted = 0
  for (const item of domain) {
    if (item === '|' || item === '&') {
      wanted += 1
    } else if (item !== '!') {
      if (wanted > 0) {
        wanted -= 1
      } else {
        expressions += 1
      }
    }
  }
  return [...Array(Math.max(0, expressions - 1)).fill('&'), ...domain]
}

// Records that meet every one of these.
export function and(...domains) {
  return lists(domains).flat()
}

// Records that meet at least one of these.
export function or(...domains) {
  const parts = lists(domains).map(single)
  if (parts.length === 0) {
    return []
  }
  return [...Array(parts.length - 1).fill('|'), ...parts.flat()]
}

// What the search box asks: the text in any of these fields.
export function textSearch(text, fieldNames) {
  const wanted = text.trim()
  if (!wanted || fieldNames.length === 0) {
    return []
  }
  return or(...fieldNames.map((name) => [[name, 'ilike', wanted]]))
}
