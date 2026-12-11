// Talks to the Strata server: JSON over HTTP, under /api.
import { reactive } from 'vue'

// What every request carries. `lang` is '' for the language the apps are written in.
// `theme` is 'dark' unless someone chose 'light'.
export const session = reactive({
  lang: localStorage.getItem('strata.lang') || '',
  theme: localStorage.getItem('strata.theme') === 'light' ? 'light' : 'dark',
})

export class ApiError extends Error {
  constructor(message, status) {
    super(message)
    this.status = status
  }
}

async function send(method, path, body) {
  let response
  try {
    response = await fetch(`/api${path}`, {
      method,
      headers: body === undefined ? {} : { 'Content-Type': 'application/json' },
      body: body === undefined ? undefined : JSON.stringify(body),
    })
  } catch {
    throw new ApiError('The server cannot be reached. Is "strata serve" running?', 0)
  }
  let data = null
  try {
    data = await response.json()
  } catch {
    // an answer without JSON: the status says what happened
  }
  if (!response.ok) {
    throw new ApiError((data && data.error && data.error.message) || `The server answered ${response.status}`, response.status)
  }
  return data
}

// The request's body with the language added, when one is chosen.
function spoken(body = {}) {
  return session.lang ? { ...body, context: { ...(body.context || {}), lang: session.lang } } : body
}

export const api = {
  info: () => send('GET', ''),
  menus: () => (session.lang ? send('POST', '/menus', spoken()) : send('GET', '/menus')),
  action: (id) => (session.lang ? send('POST', `/actions/${id}`, spoken()) : send('GET', `/actions/${id}`)),
  // search, count, read, create, write, unlink, default_get, name_search,
  // onchange, read_group, get_views, and `call/<method>`.
  model: (model, action, body) => send('POST', `/models/${encodeURIComponent(model)}/${action}`, spoken(body)),
}
