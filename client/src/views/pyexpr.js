// Views say when something shows with small Python expressions:
//   invisible="state != 'draft'"      readonly="not active or amount > 100"
//   required="kind in ('company', 'reseller')"
// This evaluates them against a record's values. It knows comparisons, in,
// and / or / not, brackets, numbers, texts, True / False / None, lists, {'a': 1}, and
// names (a field of the record; a many2one counts as its id, as in Odoo). The names an action
// gives besides are uid, active_id and context, of which context.get('key') is read.
// What it cannot read is treated as false, so a screen still shows.

function tokenize(source) {
  const tokens = []
  const pattern = /\s*(?:(\d+\.\d*|\.\d+|\d+)|'((?:[^'\\]|\\.)*)'|"((?:[^"\\]|\\.)*)"|([A-Za-z_][A-Za-z0-9_.]*)|(==|!=|<=|>=|<|>|\(|\)|\[|\]|\{|\}|:|-|,))/y
  let at = 0
  while (at < source.length) {
    pattern.lastIndex = at
    const match = pattern.exec(source)
    if (!match) {
      if (!source.slice(at).trim()) {
        break
      }
      throw new Error(`cannot read "${source}" at character ${at}`)
    }
    at = pattern.lastIndex
    if (match[1] !== undefined) {
      tokens.push({ kind: 'value', value: Number(match[1]) })
    } else if (match[2] !== undefined || match[3] !== undefined) {
      tokens.push({ kind: 'value', value: (match[2] !== undefined ? match[2] : match[3]).replace(/\\(.)/g, '$1') })
    } else if (match[4] !== undefined) {
      const word = match[4]
      if (word === 'True' || word === 'False') {
        tokens.push({ kind: 'value', value: word === 'True' })
      } else if (word === 'None') {
        tokens.push({ kind: 'value', value: null })
      } else if (word === 'and' || word === 'or' || word === 'not' || word === 'in') {
        tokens.push({ kind: 'op', value: word })
      } else {
        tokens.push({ kind: 'name', value: word })
      }
    } else {
      tokens.push({ kind: 'op', value: match[5] })
    }
  }
  return tokens
}

// What a field's value counts as in an expression.
function plain(value) {
  if (value && typeof value === 'object' && !Array.isArray(value) && 'id' in value) {
    return value.model ? `${value.model},${value.id}` : value.id // a reference, a many2one
  }
  return value === undefined ? null : value
}

function truthy(value) {
  if (Array.isArray(value)) {
    return value.length > 0
  }
  return Boolean(value)
}

function same(left, right) {
  if (Array.isArray(left) && Array.isArray(right)) {
    return left.length === right.length && left.every((item, index) => same(item, right[index]))
  }
  // Python's False == 0 and True == 1; an empty field reads as False.
  const norm = (value) => (value === null || value === false ? 0 : value === true ? 1 : value)
  return norm(left) === norm(right)
}

// Brackets inside brackets are read by the reader calling itself; past this many it refuses,
// before a text made of a hundred thousand brackets runs the stack out. No view needs more.
const DEEPEST = 100

// `strict`: a name that is not among the values is an error, not an empty value.
export function evaluate(source, values = {}, strict = false) {
  const tokens = tokenize(String(source))
  let at = 0
  let depth = 0
  const peek = (value) => at < tokens.length && tokens[at].kind === 'op' && tokens[at].value === value
  const take = (value) => {
    if (peek(value)) {
      at += 1
      return true
    }
    return false
  }
  const atom = () => {
    const token = tokens[at++]
    if (!token) {
      throw new Error(`"${source}" ends too soon`)
    }
    if (token.kind === 'value') {
      return token.value
    }
    if (token.kind === 'name') {
      // Only what the values themselves hold: a name like "constructor" is not taken from what every object has.
      const parts = token.value.split('.')
      const asks = peek('(') && parts.length > 1 && parts[parts.length - 1] === 'get' ? parts.pop() : ''
      if (strict && !Object.hasOwn(values, parts[0])) {
        throw new Error(`"${source}": ${parts[0]} is not known here`)
      }
      let value = values
      for (const part of parts) {
        value = value !== null && typeof value === 'object' && Object.hasOwn(value, part) ? value[part] : null
      }
      if (asks) {
        const given = [].concat(atom())
        return value !== null && typeof value === 'object' && Object.hasOwn(value, String(given[0])) ? plain(value[given[0]]) : plain(given[1])
      }
      return plain(value)
    }
    if (token.value === '-') {
      return -atom()
    }
    if (token.value === '{') {
      const out = {}
      while (!take('}')) {
        const key = String(atom())
        if (!take(':')) {
          throw new Error(`"${source}": : is missing`)
        }
        out[key] = or()
        if (!take(',') && !peek('}')) {
          throw new Error(`"${source}": } is missing`)
        }
      }
      return out
    }
    if (token.value === '(' || token.value === '[') {
      if (++depth > DEEPEST) {
        throw new Error(`"${String(source).slice(0, 40)}...": it is nested too deep`)
      }
      const close = token.value === '(' ? ')' : ']'
      const items = []
      let bList = token.value === '['
      while (!take(close)) {
        items.push(or())
        if (take(',')) {
          bList = true
        } else if (!peek(close)) {
          throw new Error(`"${source}": ${close} is missing`)
        }
      }
      depth -= 1
      return bList || items.length !== 1 ? items : items[0]
    }
    throw new Error(`"${source}": ${token.value} is not expected there`)
  }
  const comparison = () => {
    let left = atom()
    for (;;) {
      if (take('==')) {
        left = same(left, atom())
      } else if (take('!=')) {
        left = !same(left, atom())
      } else if (take('<=')) {
        left = left <= atom()
      } else if (take('>=')) {
        left = left >= atom()
      } else if (take('<')) {
        left = left < atom()
      } else if (take('>')) {
        left = left > atom()
      } else if (take('in')) {
        const list = atom()
        left = Array.isArray(list) ? list.some((item) => same(item, left)) : String(list ?? '').includes(String(left))
      } else if (peek('not') && tokens[at + 1] && tokens[at + 1].value === 'in') {
        at += 2
        const list = atom()
        left = !(Array.isArray(list) ? list.some((item) => same(item, left)) : String(list ?? '').includes(String(left)))
      } else {
        return left
      }
    }
  }
  // "not not not x": counted, not read by calling itself once per word.
  const not = () => {
    let count = 0
    while (take('not')) {
      count += 1
    }
    const value = comparison()
    return count === 0 ? value : count % 2 === 1 ? !truthy(value) : truthy(value)
  }
  const and = () => {
    let left = not()
    while (take('and')) {
      const right = not()
      left = truthy(left) ? right : left
    }
    return left
  }
  function or() {
    let left = and()
    while (take('or')) {
      const right = and()
      left = truthy(left) ? left : right
    }
    return left
  }
  const result = or()
  if (at !== tokens.length) {
    throw new Error(`"${source}": there is more after the expression`)
  }
  return result
}

// Whether an attribute like invisible="..." holds for a record. Missing: false.
export function holds(expression, values) {
  if (expression === undefined || expression === null || expression === '') {
    return false
  }
  try {
    return truthy(evaluate(expression, values))
  } catch {
    return false
  }
}

// What an attribute written in Python says (a domain, a context, options), with the names it may
// use; `otherwise` where it is missing or cannot be read.
export function written(text, names, otherwise) {
  if (!text) {
    return otherwise
  }
  try {
    return evaluate(text, names, true)
  } catch {
    return otherwise
  }
}
