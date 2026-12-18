// Files as the client shows and sends them: in pieces, on from where it stopped, and never claimed sent when they were not.
import assert from 'node:assert/strict'
import { test } from 'node:test'

globalThis.localStorage = { getItem: () => null, setItem: () => {} }
const { endingOf, fitted, sendFile, sizeText, sortOf } = await import('../src/files/files.js')

test('files: what they are called and how large', () => {
  assert.deepEqual(['plan.pdf', 'a.b.docx', '.hidden', 'README', 'x.numbers'].map(endingOf), ['PDF', 'DOCX', '', '', 'NUMB'])
  assert.deepEqual([0, 1023, 1536, 20 * 1024, 2 * 1024 ** 3].map(sizeText), ['0 B', '1,023 B', '1.5 KB', '20 KB', '2.0 GB'])
  assert.deepEqual(['image/png', 'video/mp4', 'audio/mpeg', 'application/pdf', 'text/plain; charset=utf-8', 'application/octet-stream', undefined].map((kind) => sortOf({ kind })), ['picture', 'video', 'sound', 'pdf', 'text', 'other', 'other'])
  assert.deepEqual([fitted(4000, 1000), fitted(300, 200), fitted(5000, 1)], [[512, 128], [300, 200], [512, 1]])
})

// A server that keeps what it is sent, and breaks the connection when told to.
function pretendServer(breaks) {
  const kept = { bytes: [], calls: 0 }
  globalThis.fetch = async (path, { method, body }) => {
    kept.calls += 1
    const broken = breaks(kept.calls, path)
    const answer = (status, data) => ({ ok: status < 400, status, json: async () => data })
    const known = () => ({ id: 7, name: 'n', kind: 'text/plain', size: kept.size, small: false, received: kept.bytes.length, ready: kept.bytes.length === kept.size })
    if (broken === 'before') {
      throw new TypeError('no connection')
    }
    if (method === 'POST' && path === '/api/files') {
      kept.size = JSON.parse(body).size
      return answer(200, { ...known(), piece: 300 * 1024 })
    }
    if (method === 'POST') {
      const at = Number(path.split('/').pop())
      if (at !== kept.bytes.length) {
        return answer(409, { error: { message: 'elsewhere' } })
      }
      kept.bytes = kept.bytes.concat([...new Uint8Array(await body.arrayBuffer())])
    }
    if (broken === 'after') {
      throw new TypeError('the answer was lost')
    }
    return answer(200, known())
  }
  return kept
}

test('files: a broken connection goes on where it stopped', async () => {
  const bytes = Uint8Array.from({ length: 700 * 1024 }, (_, at) => at % 251)
  const file = new File([bytes], 'n.txt', { type: 'text/plain' })
  const pass = globalThis.setTimeout
  globalThis.setTimeout = (done) => pass(done, 0)
  const kept = pretendServer((call) => ({ 1: 'before', 3: 'after', 5: 'before' })[call])
  const job = { sent: 0 }
  const known = await sendFile(file, job)
  assert.equal(known.ready, true)
  assert.equal(job.sent, bytes.length)
  assert.deepEqual(Uint8Array.from(kept.bytes), bytes)
  // Never an end: it says so and does not pretend.
  pretendServer(() => 'before')
  await assert.rejects(sendFile(file, { sent: 0 }), /cannot be reached/)
  globalThis.setTimeout = pass
})
