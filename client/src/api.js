// Talks to the Strata server: JSON over HTTP, under /api.
import { reactive } from 'vue'

// What every request carries. `lang` is '' for the language the apps are written in.
// `theme` is 'dark' unless someone chose 'light'. Who is logged in is the server's to say:
// the session itself is a cookie scripts cannot read, and nothing of it is kept here.
export const session = reactive({
  lang: localStorage.getItem('strata.lang') || '',
  theme: localStorage.getItem('strata.theme') === 'light' ? 'light' : 'dark',
  user: null, // what GET /api/session answered; null when no one is logged in
  asked: false, // whether the server has said who is logged in yet
  changing: false, // the user asked for the "new password" screen
  pending: 0, // requests the server has not answered yet: the bar shows a line while there are any
})

// `code` is the server's word for the refusal ('login_required', 'wrong_login', 'busy', ...), or ''.
export class ApiError extends Error {
  constructor(message, status, code = '') {
    super(message)
    this.status = status
    this.code = code
  }
}

// What a refusal means for the session: it is over (the login screen comes back), or the
// server wants a new password before anything else.
function noteRefusal(status, code) {
  if (status === 401 && code === 'login_required') {
    session.user = null
  } else if (status === 403 && code === 'password_change_required' && session.user) {
    session.user.must_change_password = true
  }
}

async function send(method, path, body) {
  let response
  let data = null
  session.pending += 1
  try {
    try {
      response = await fetch(`/api${path}`, {
        method,
        headers: body === undefined ? {} : { 'Content-Type': 'application/json' },
        body: body === undefined ? undefined : JSON.stringify(body),
      })
    } catch {
      throw new ApiError('The server cannot be reached. Is "strata serve" running?', 0)
    }
    try {
      data = await response.json()
    } catch {
      // an answer without JSON: the status says what happened
    }
  } finally {
    session.pending -= 1
  }
  if (!response.ok) {
    const code = (data && data.error && data.error.code) || ''
    noteRefusal(response.status, code)
    throw new ApiError((data && data.error && data.error.message) || `The server answered ${response.status}`, response.status, code)
  }
  return data
}

// The request's body with the language added, when one is chosen.
function spoken(body = {}) {
  return session.lang ? { ...body, context: { ...(body.context || {}), lang: session.lang } } : body
}

export const api = {
  whoami: () => send('GET', '/session'),
  login: (login, password) => send('POST', '/session/login', { login, password }),
  logout: () => send('POST', '/session/logout', {}),
  changePassword: (old, fresh) => send('POST', '/session/password', { old, new: fresh }),
  info: () => send('GET', ''),
  menus: () => (session.lang ? send('POST', '/menus', spoken()) : send('GET', '/menus')),
  action: (id) => (session.lang ? send('POST', `/actions/${id}`, spoken()) : send('GET', `/actions/${id}`)),
  // search, count, read, create, write, unlink, default_get, name_search,
  // onchange, read_group, get_views, and `call/<method>`.
  model: (model, action, body) => send('POST', `/models/${encodeURIComponent(model)}/${action}`, spoken(body)),
}
