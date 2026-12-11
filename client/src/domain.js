// Search conditions, written as Odoo and the server write them: a list where
// conditions side by side must all hold, and '|', '&', '!' stand before what
// they apply to.

// The same conditions as one expression, with every "and" written out, so it
// can be put after a '|' or a '!'.
export function single(domain) {
  if (!domain || domain.length === 0) {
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
  return domains.filter((domain) => domain && domain.length).flat()
}

// Records that meet at least one of these.
export function or(...domains) {
  const parts = domains.filter((domain) => domain && domain.length).map(single)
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
