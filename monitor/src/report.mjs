// Validates version 1 reports strictly before any value reaches storage or the page.
import { isValidSourceName } from './names.mjs'

export const REPORT_LIMIT_BYTES = 64 * 1024
export const REPORT_VERSION_LIMIT = 64

const REPORT_KEYS = new Set(['format', 'server', 'version', 'started_at', 'sent_at', 'host', 'requests', 'sessions_open', 'jobs', 'database'])
const HOST_KEYS = ['cpu_percent', 'memory_used_bytes', 'memory_total_bytes', 'disk_free_bytes', 'disk_total_bytes']
const REQUEST_KEYS = ['count', 'errors_4xx', 'errors_5xx', 'by_route']
const ROUTE_KEYS = ['route', 'count', 'p50_ms', 'p95_ms', 'p99_ms']
const JOB_KEYS = ['queued', 'running', 'failed']
const DATABASE_KEYS = ['pool_in_use', 'pool_size', 'wait_ms_p95']
const ROUTE_PATTERN = /^[\x20-\x7E]{1,200}$/
const TIME_PATTERN = /^\d{4}-\d{2}-\d{2}[Tt]\d{2}:\d{2}:\d{2}(?:\.\d+)?(?:[Zz]|[+-]\d{2}:?\d{2})?$/

// Reports whether a parsed JSON value is a plain object.
function isObject(value) {
  return value !== null && typeof value === 'object' && !Array.isArray(value)
}

// Rejects any key outside the contract at the current object depth.
function unknownKeyProblem(value, allowedKeys, where) {
  for (const key of Object.keys(value)) {
    if (!allowedKeys.has(key)) {
      return `${where} has unknown key "${key.slice(0, 80)}"`
    }
  }
  return null
}

// Checks that every listed field is present and is a finite, non-negative number.
function numberFieldsProblem(value, keys, where) {
  for (const key of keys) {
    if (!Object.hasOwn(value, key)) {
      return `${where}.${key} is required`
    }
    const number = value[key]
    if (typeof number !== 'number') {
      return `${where}.${key} must be a number`
    }
    if (!Number.isFinite(number)) {
      return `${where}.${key} must be finite`
    }
    if (number < 0) {
      return `${where}.${key} must not be negative`
    }
  }
  return null
}

// Checks an ISO date-time string; Date.parse alone accepts too many unrelated strings.
function timeProblem(value, where) {
  if (typeof value !== 'string' || !TIME_PATTERN.test(value) || !Number.isFinite(Date.parse(value))) {
    return `${where} must be an ISO time`
  }
  return null
}

// Validates the required host block.
function hostProblem(value) {
  if (!isObject(value)) {
    return 'host must be an object'
  }
  return unknownKeyProblem(value, new Set(HOST_KEYS), 'host') ?? numberFieldsProblem(value, HOST_KEYS, 'host')
}

// Validates one route timing row and its printable ASCII route.
function routeProblem(value, index) {
  const where = `requests.by_route[${index}]`
  if (!isObject(value)) {
    return `${where} must be an object`
  }
  const unknown = unknownKeyProblem(value, new Set(ROUTE_KEYS), where)
  if (unknown) {
    return unknown
  }
  if (!Object.hasOwn(value, 'route')) {
    return `${where}.route is required`
  }
  if (typeof value.route !== 'string' || !ROUTE_PATTERN.test(value.route)) {
    return `${where}.route must be 1 to 200 printable ASCII characters`
  }
  return numberFieldsProblem(value, ROUTE_KEYS.filter((key) => key !== 'route'), where)
}

// Validates optional request totals, errors and route rows.
function requestsProblem(value) {
  if (!isObject(value)) {
    return 'requests must be an object'
  }
  const unknown = unknownKeyProblem(value, new Set(REQUEST_KEYS), 'requests')
  if (unknown) {
    return unknown
  }
  for (const key of ['count', 'errors_4xx', 'errors_5xx', 'by_route']) {
    if (!Object.hasOwn(value, key)) {
      return `requests.${key} is required`
    }
  }
  const numbers = numberFieldsProblem(value, ['count', 'errors_4xx', 'errors_5xx'], 'requests')
  if (numbers) {
    return numbers
  }
  if (!Array.isArray(value.by_route)) {
    return 'requests.by_route must be an array'
  }
  if (value.by_route.length > 50) {
    return 'requests.by_route must have at most 50 entries'
  }
  for (let index = 0; index < value.by_route.length; index += 1) {
    const problem = routeProblem(value.by_route[index], index)
    if (problem) {
      return problem
    }
  }
  return null
}

// Validates optional jobs and database pool objects against their exact schemas.
function shapeProblem(value, keys, where) {
  if (!isObject(value)) {
    return `${where} must be an object`
  }
  return unknownKeyProblem(value, new Set(keys), where) ?? numberFieldsProblem(value, keys, where)
}

// Whether text has a NUL or an unpaired surrogate code unit, which PostgreSQL jsonb refuses.
function hasUnstorableText(text) {
  for (let index = 0; index < text.length; index += 1) {
    const code = text.charCodeAt(index)
    if (code === 0) {
      return true
    }
    if (code >= 0xd800 && code <= 0xdbff) {
      const partner = text.charCodeAt(index + 1)
      if (!(partner >= 0xdc00 && partner <= 0xdfff)) {
        return true
      }
      index += 1
    } else if (code >= 0xdc00 && code <= 0xdfff) {
      return true
    }
  }
  return false
}

// Returns the first contract violation in a parsed report, or null when the report is valid.
export function reportValidationError(value) {
  if (!isObject(value)) {
    return 'report must be an object'
  }
  const unknown = unknownKeyProblem(value, REPORT_KEYS, 'report')
  if (unknown) {
    return unknown
  }
  for (const key of ['format', 'server', 'sent_at', 'host']) {
    if (!Object.hasOwn(value, key)) {
      return `${key} is required`
    }
  }
  if (value.format !== 1) {
    return 'format must be 1'
  }
  if (!isValidSourceName(value.server)) {
    return 'server must be 1 to 64 letters, digits, dots, underscores or hyphens, and not . or ..'
  }
  if (Object.hasOwn(value, 'version')) {
    if (typeof value.version !== 'string') {
      return 'version must be a string'
    }
    if (value.version.length > REPORT_VERSION_LIMIT) {
      return `version must have at most ${REPORT_VERSION_LIMIT} characters`
    }
    if (hasUnstorableText(value.version)) {
      return 'version must not contain NUL or unpaired surrogates'
    }
  }
  for (const key of ['sent_at', 'started_at']) {
    if (Object.hasOwn(value, key)) {
      const problem = timeProblem(value[key], key)
      if (problem) {
        return problem
      }
    }
  }
  const host = hostProblem(value.host)
  if (host) {
    return host
  }
  if (Object.hasOwn(value, 'sessions_open')) {
    const problem = numberFieldsProblem(value, ['sessions_open'], '')
    if (problem) {
      return problem.replace(/^\./, '')
    }
  }
  if (Object.hasOwn(value, 'requests')) {
    const problem = requestsProblem(value.requests)
    if (problem) {
      return problem
    }
  }
  if (Object.hasOwn(value, 'jobs')) {
    const problem = shapeProblem(value.jobs, JOB_KEYS, 'jobs')
    if (problem) {
      return problem
    }
  }
  if (Object.hasOwn(value, 'database')) {
    const problem = shapeProblem(value.database, DATABASE_KEYS, 'database')
    if (problem) {
      return problem
    }
  }
  return null
}
