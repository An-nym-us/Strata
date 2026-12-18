// Who may see the page and who may send reports. Without viewers in monitor.conf the page is for this computer only;
// with them, for whoever logged in. A report always needs its server's key.
const LOOPBACK_ADDRESSES = new Set(['127.0.0.1', '::1', '::ffff:127.0.0.1'])

// Says whether an address is one of the loopback forms the hub accepts.
export function isLoopbackAddress(address) {
  return typeof address === 'string' && LOOPBACK_ADDRESSES.has(address)
}

// The headers a proxy puts on what it passes on. A request that has one came from wherever the proxy was reached, not
// from this computer, whatever its socket says (S34).
const FORWARDING_HEADERS = ['forwarded', 'x-forwarded-for', 'x-forwarded-host', 'x-forwarded-proto', 'x-real-ip']

// Whether a proxy passed the request on: its socket address is then the proxy's, and says nothing of who sent it.
export function isForwarded(request) {
  const headers = request?.headers ?? {}
  return FORWARDING_HEADERS.some((name) => headers[name] !== undefined)
}

// Whether the browser reached the proxy that passed the request on over HTTPS: its cookies are then sent only so.
export function cameOverHttps(request) {
  const proto = request?.headers?.['x-forwarded-proto']
  const forwarded = request?.headers?.forwarded
  return (typeof proto === 'string' && proto.split(',')[0].trim().toLowerCase() === 'https') ||
    (typeof forwarded === 'string' && /(^|[;,\s])proto="?https"?(\s*[;,]|\s*$)/i.test(forwarded.split(',')[0]))
}

// Reads the peer address from a Node request without assuming its shape: a request a proxy passed on is from elsewhere.
function isLoopbackRequest(request) {
  return isLoopbackAddress(request?.socket?.remoteAddress) && !isForwarded(request)
}

// The names a browser on this computer may use for the hub. Any other Host is a page of another site that made its own
// name lead here (DNS rebinding) and is answered with nothing.
const LOOPBACK_HOST = /^(localhost|127\.0\.0\.1|\[::1\])(:\d{1,5})?$/i

// Whether the request names the hub by one of its loopback names.
function hasLoopbackHost(request) {
  const host = request?.headers?.host
  return typeof host === 'string' && LOOPBACK_HOST.test(host)
}

// Whether a browser sent it from a page of another site: such a request is refused even when it reaches loopback.
function isFromAnotherSite(request) {
  const site = request?.headers?.['sec-fetch-site']
  if (site !== undefined && site !== 'same-origin' && site !== 'none') {
    return true
  }
  const origin = request?.headers?.origin
  if (origin === undefined) {
    return false
  }
  try {
    return new URL(origin).host.toLowerCase() !== String(request.headers.host).toLowerCase()
  } catch {
    return true
  }
}

// Allows the page, its API and source removal from the page itself only: with viewers, to whoever logged in (the session
// cookie is the hub's own, so a name made to lead here has none); without them, from loopback under a loopback name.
export function allowPage(request, logins) {
  if (isFromAnotherSite(request)) {
    return false
  }
  return logins?.any ? logins.viewerOf(request) !== null : isLoopbackRequest(request) && hasLoopbackHost(request)
}

// Whether a login may be tried: from the hub's own login page, and only when there are viewers.
export function allowLogin(request, logins) {
  return Boolean(logins?.any) && isJson(request) && !isFromAnotherSite(request)
}

// Whether a request says its body is JSON: a page of another site cannot send that without asking first.
function isJson(request) {
  return String(request?.headers?.['content-type'] ?? '').split(';')[0].trim().toLowerCase() === 'application/json'
}

// Whether a report may be read at all: JSON said to be so, with a key, and never from a browser (no Origin). Whose key
// it is can be told only from the report: keysMatch after reading it.
export function allowReport(request) {
  return isJson(request) && request.headers.origin === undefined && typeof request.headers.authorization === 'string'
}

// Refuses to listen beyond this computer without what keeps it safe there: encryption and at least one viewer.
export function assertSafeInterface(config) {
  if (isLoopbackAddress(config.httpInterface)) {
    return
  }
  const missing = [
    !config.tlsCertificate || !config.tlsKey ? 'tls_certificate and tls_key' : '',
    !config.viewers?.size ? 'a [viewer:<login>] section' : '',
  ].filter(Boolean)
  if (missing.length) {
    throw new Error(`refusing to listen on ${String(config.httpInterface)} without ${missing.join(' and ')}; or use a loopback address such as 127.0.0.1`)
  }
}
