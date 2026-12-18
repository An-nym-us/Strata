// Coming back from a mail provider's page (client/src/sign-in.js).
import assert from 'node:assert/strict'
import test from 'node:test'

Object.defineProperty(globalThis, 'localStorage', { configurable: true, value: { getItem: () => null, setItem: () => {} } })

const { broughtBack, pageIn } = await import('../src/chatter/sign-in.js')

test('what somebody comes back with is read from the address, and only when a sign-in put it there', () => {
  assert.deepEqual(broughtBack('?code=a%2Fb&state=s&scope=x'), { state: 's', code: 'a/b', problem: '' })
  assert.deepEqual(broughtBack('?error=access_denied&state=s'), { state: 's', code: '', problem: 'access_denied' })
  assert.deepEqual(broughtBack('?error=access_denied&error_description=No+thanks&state=s'), { state: 's', code: '', problem: 'No thanks' })
  for (const other of ['', '?code=a', '?state=s', '?debug=1']) {
    assert.equal(broughtBack(other), null)
  }
})

test('an answer sends the person to an encrypted page, and nowhere else', () => {
  assert.equal(pageIn('{"type":"ir.actions.act_url","url":"https://provider.example/in?a=1"}'), 'https://provider.example/in?a=1')
  for (const other of ['{"type":"ir.actions.act_url","url":"javascript:alert(1)"}', '{"type":"else","url":"https://x.example"}', 'It works', '', true, undefined]) {
    assert.equal(pageIn(other), '')
  }
})
