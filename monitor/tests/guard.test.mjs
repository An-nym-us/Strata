// Loopback-only page/report access and the hub's refusal to listen on a non-loopback interface.
import assert from 'node:assert/strict'
import { mkdtempSync, rmSync, writeFileSync } from 'node:fs'
import { tmpdir } from 'node:os'
import { join } from 'node:path'
import test from 'node:test'
import { spawnSync } from 'node:child_process'
import { fileURLToPath } from 'node:url'

import { allowLogin, allowPage, allowReport, assertSafeInterface, cameOverHttps, isForwarded, isLoopbackAddress } from '../src/guard.mjs'

const hubPath = fileURLToPath(new URL('../hub.mjs', import.meta.url))

const json = { host: '127.0.0.1:8790', 'content-type': 'application/json', authorization: 'Bearer some-key' }

test('allowPage and allowReport say yes only for the three loopback socket addresses', () => {
  for (const address of ['127.0.0.1', '::1', '::ffff:127.0.0.1']) {
    const request = { socket: { remoteAddress: address }, headers: json }
    assert.equal(isLoopbackAddress(address), true)
    assert.equal(allowPage(request), true)
  }
  for (const address of ['10.0.0.5', '192.168.1.2', '127.0.0.2', '', undefined]) {
    const request = { socket: { remoteAddress: address }, headers: json }
    assert.equal(allowPage(request), false)
    assert.equal(allowReport(request), true) // from anywhere: its key decides
  }
  assert.equal(allowPage({}), false)
  assert.equal(allowReport(undefined), false)
})

test('a request a proxy on this computer passed on is from elsewhere (S34)', () => {
  const via = (extra) => ({ socket: { remoteAddress: '127.0.0.1' }, headers: { host: '127.0.0.1:8790', ...extra } })
  assert.equal(allowPage(via({})), true)
  for (const header of ['forwarded', 'x-forwarded-for', 'x-forwarded-host', 'x-forwarded-proto', 'x-real-ip']) {
    assert.equal(isForwarded(via({ [header]: 'x' })), true, header)
    assert.equal(allowPage(via({ [header]: 'x' })), false, header)
  }
  assert.equal(cameOverHttps(via({ 'x-forwarded-proto': 'https' })), true)
  assert.equal(cameOverHttps(via({ 'x-forwarded-proto': 'HTTPS, http' })), true)
  assert.equal(cameOverHttps(via({ forwarded: 'for=1.2.3.4;proto=https;host=a' })), true)
  assert.equal(cameOverHttps(via({ forwarded: 'for=1.2.3.4;proto="https"' })), true)
  for (const said of [{ 'x-forwarded-proto': 'http' }, { forwarded: 'for=1.2.3.4;proto=http' }, { forwarded: 'for=httpsish' }, {}]) {
    assert.equal(cameOverHttps(via(said)), false, JSON.stringify(said))
  }
})

test('a page of another site reaches nothing, though its request comes from this computer', () => {
  const from = (headers) => ({ socket: { remoteAddress: '127.0.0.1' }, headers })
  for (const host of ['localhost', 'LOCALHOST:8790', '127.0.0.1', '[::1]:8790']) {
    assert.equal(allowPage(from({ host })), true, host)
  }
  for (const host of ['evil.example:8790', '127.0.0.1.evil.example', 'localhost.evil.example', '127.0.0.2:8790', '', undefined]) {
    assert.equal(allowPage(from({ host })), false, String(host)) // a name made to lead here (DNS rebinding)
  }
  assert.equal(allowPage(from({ host: 'localhost:8790', 'sec-fetch-site': 'same-origin', origin: 'http://localhost:8790' })), true)
  assert.equal(allowPage(from({ host: 'localhost:8790', 'sec-fetch-site': 'none' })), true)
  assert.equal(allowPage(from({ host: 'localhost:8790', 'sec-fetch-site': 'cross-site' })), false)
  assert.equal(allowPage(from({ host: 'localhost:8790', 'sec-fetch-site': 'same-site' })), false)
  assert.equal(allowPage(from({ host: 'localhost:8790', origin: 'http://evil.example' })), false)
  assert.equal(allowPage(from({ host: 'localhost:8790', origin: 'http://localhost:8791' })), false)
  assert.equal(allowPage(from({ host: 'localhost:8790', origin: 'null' })), false)
  // a report is JSON said to be so, which a form or a plain request of another site cannot send, and no browser's
  assert.equal(allowReport(from(json)), true)
  assert.equal(allowReport(from({ ...json, 'content-type': 'Application/JSON; charset=utf-8' })), true)
  for (const type of ['text/plain', 'application/x-www-form-urlencoded', 'multipart/form-data', '', undefined]) {
    assert.equal(allowReport(from({ ...json, 'content-type': type })), false, String(type))
  }
  assert.equal(allowReport(from({ ...json, origin: 'http://127.0.0.1:8790' })), false)
  assert.equal(allowReport(from({ ...json, authorization: undefined })), false)
})

test('with viewers the page is for whoever logged in, from anywhere, and never for a page of another site', () => {
  const logins = { any: true, viewerOf: (request) => (request.headers.cookie === 'monitor_session=right' ? 'ana' : null) }
  const from = (address, headers) => ({ socket: { remoteAddress: address }, headers })
  assert.equal(allowPage(from('10.0.0.5', { host: 'monitor.example', cookie: 'monitor_session=right' }), logins), true)
  assert.equal(allowPage(from('127.0.0.1', { host: 'localhost' }), logins), false) // loopback is no login
  assert.equal(allowPage(from('10.0.0.5', { host: 'monitor.example', cookie: 'monitor_session=right', 'sec-fetch-site': 'cross-site' }), logins), false)
  assert.equal(allowLogin(from('10.0.0.5', { host: 'monitor.example', 'content-type': 'application/json' }), logins), true)
  assert.equal(allowLogin(from('10.0.0.5', { host: 'monitor.example', 'content-type': 'text/plain' }), logins), false)
  assert.equal(allowLogin(from('10.0.0.5', { host: 'monitor.example', 'content-type': 'application/json', origin: 'https://evil.example' }), logins), false)
  assert.equal(allowLogin(from('127.0.0.1', { host: 'localhost', 'content-type': 'application/json' }), { any: false }), false)
})

test('beyond this computer the hub needs encryption and a viewer', () => {
  const viewers = new Map([['ana', 'hash']])
  for (const httpInterface of ['127.0.0.1', '::1']) {
    assert.doesNotThrow(() => assertSafeInterface({ httpInterface, viewers: new Map() }))
  }
  assert.throws(() => assertSafeInterface({ httpInterface: '0.0.0.0', viewers }), /tls_certificate and tls_key/)
  assert.throws(() => assertSafeInterface({ httpInterface: '0.0.0.0', viewers, tlsCertificate: 'c' }), /tls_certificate and tls_key/)
  assert.throws(() => assertSafeInterface({ httpInterface: '0.0.0.0', viewers: new Map(), tlsCertificate: 'c', tlsKey: 'k' }), /viewer/)
  assert.doesNotThrow(() => assertSafeInterface({ httpInterface: '0.0.0.0', viewers, tlsCertificate: 'c', tlsKey: 'k' }))
})

test('hub refuses a non-loopback http_interface and names the missing security pieces', () => {
  const folder = mkdtempSync(join(tmpdir(), 'strata-monitor-guard-'))
  const configPath = join(folder, 'monitor.conf')
  writeFileSync(configPath, '[options]\nhttp_interface = 0.0.0.0\nhttp_port = 8790\n', 'utf8')
  try {
    const run = spawnSync(process.execPath, [hubPath, '-c', configPath], { encoding: 'utf8', timeout: 20000 })
    assert.equal(run.status, 1)
    assert.match(run.stderr, /tls_certificate and tls_key and a \[viewer:<login>\] section/)
    assert.equal(run.stdout.includes('listening'), false)
  } finally {
    rmSync(folder, { recursive: true, force: true, maxRetries: 5, retryDelay: 100 })
  }
})
