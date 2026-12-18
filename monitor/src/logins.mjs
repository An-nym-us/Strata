// Logins for the page: the viewers of monitor.conf, sessions kept in this process only (the hub is one program; a restart
// asks everybody to log in again), and a limit on tries so a password cannot be guessed by trying.
import { createHash } from 'node:crypto'

import { hashPassword, newRandomKey, passwordMatches } from './keys.mjs'

export const SESSION_COOKIE = 'monitor_session'
export const SESSION_HOURS = 12
// Tries in a row that may go wrong, from one address or for one login, before it has to wait a minute.
export const TRIES_BEFORE_WAITING = 5
const WAIT_MS = 60 * 1000

// What an unknown login is checked against, so that it takes as long as a known one and does not say which exist.
const NOBODY = hashPassword('no viewer has this password at all')

// A session's token is kept only as its hash: what is in memory does not open the page.
function tokenHash(token) {
  return createHash('sha256').update(token, 'utf8').digest('base64url')
}

// The value of one cookie of a request, or null.
export function cookieOf(request, name) {
  const header = request?.headers?.cookie
  if (typeof header !== 'string') {
    return null
  }
  for (const part of header.split(';')) {
    const at = part.indexOf('=')
    if (at > 0 && part.slice(0, at).trim() === name) {
      return part.slice(at + 1).trim()
    }
  }
  return null
}

// The viewers' sessions and failed tries. `viewers` maps a login to its password hash; `clock` gives the time.
export function createLogins({ viewers, clock = () => Date.now() }) {
  const sessions = new Map() // token hash -> { login, until }
  const failures = new Map() // 'address:<a>' or 'login:<l>' -> { count, since }

  // Whether a key (an address or a login) has to wait, and it is forgotten once its minute is over.
  const mustWait = (key) => {
    const seen = failures.get(key)
    if (!seen) {
      return false
    }
    if (clock() - seen.since >= WAIT_MS) {
      failures.delete(key)
      return false
    }
    return seen.count >= TRIES_BEFORE_WAITING
  }
  const failed = (key) => {
    const seen = failures.get(key)
    failures.set(key, seen && clock() - seen.since < WAIT_MS ? { count: seen.count + 1, since: seen.since } : { count: 1, since: clock() })
  }

  // What is over is forgotten, so many addresses or sessions cannot fill the memory.
  const sweep = () => {
    const now = clock()
    for (const [key, seen] of failures) {
      if (now - seen.since >= WAIT_MS) {
        failures.delete(key)
      }
    }
    for (const [key, session] of sessions) {
      if (session.until <= now) {
        sessions.delete(key)
      }
    }
  }

  return {
    // Whether anybody may log in at all: without viewers the page is for this computer only.
    get any() {
      return viewers.size > 0
    },
    // A new session's token, or { wait: true } after too many wrong tries, or null for a wrong login or password.
    // `address`: null when it is not known (behind a proxy): the login's own tries count then.
    logIn(login, password, address) {
      sweep()
      const byAddress = address === null ? null : `address:${address}`
      const byLogin = `login:${String(login).slice(0, 64)}`
      if ((byAddress !== null && mustWait(byAddress)) || mustWait(byLogin)) {
        return { wait: true }
      }
      const stored = typeof login === 'string' ? viewers.get(login) : undefined
      const right = passwordMatches(password, stored ?? NOBODY) && stored !== undefined
      if (!right) {
        if (byAddress !== null) {
          failed(byAddress)
        }
        failed(byLogin)
        return null
      }
      if (byAddress !== null) {
        failures.delete(byAddress)
      }
      failures.delete(byLogin)
      const token = newRandomKey()
      sessions.set(tokenHash(token), { login, until: clock() + SESSION_HOURS * 3600 * 1000 })
      return { token }
    },
    // The login a request's session cookie is for, or null; a viewer taken out of monitor.conf has none.
    viewerOf(request) {
      const token = cookieOf(request, SESSION_COOKIE)
      if (!token || token.length > 100) {
        return null
      }
      const key = tokenHash(token)
      const session = sessions.get(key)
      if (!session || session.until <= clock() || !viewers.has(session.login)) {
        sessions.delete(key)
        return null
      }
      return session.login
    },
    logOut(request) {
      const token = cookieOf(request, SESSION_COOKIE)
      if (token) {
        sessions.delete(tokenHash(token))
      }
    },
  }
}
