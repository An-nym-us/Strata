// The ways of logging in beside the password, done once in a real browser as a person does them: a passkey is made, used
// and taken away, an AI agent is made, used and stopped, and two-factor login is switched on, gone through with a backup code, and switched off.
// Called by tools/screens.mjs with a page of somebody who is logged in, and their password.
import { createHmac } from 'node:crypto'

// What a phone shows for a secret written in base32 (RFC 6238).
function phoneCode(secret) {
  const bits = [...secret].map((letter) => 'ABCDEFGHIJKLMNOPQRSTUVWXYZ234567'.indexOf(letter).toString(2).padStart(5, '0')).join('')
  const counter = Buffer.alloc(8)
  counter.writeBigUInt64BE(BigInt(Math.floor(Date.now() / 30000)))
  const made = createHmac('sha1', Buffer.from(bits.match(/.{8}/g).map((byte) => parseInt(byte, 2)))).update(counter).digest()
  return String((made.readUInt32BE(made[19] & 15) & 0x7fffffff) % 1e6).padStart(6, '0')
}

const buttonSaying = (words) => `[...document.querySelectorAll('button')].find((one) => one.textContent.trim() === ${JSON.stringify(words)})`

// An AI agent is made, does something with its key as a program would, is read about, and is stopped.
async function agentJourney({ page, password, press, submit, account, until }) {
  const saying = (text) => page.run(`document.querySelector('.agents').textContent.includes(${JSON.stringify(text)})`)
  const asked = (key) =>
    page.run(`fetch('/api/mcp', { method: 'POST', credentials: 'omit', headers: { 'Content-Type': 'application/json', Authorization: 'Bearer ${key}' }, body: JSON.stringify({ jsonrpc: '2.0', id: 1, method: 'tools/call', params: { name: 'list_models', arguments: {} } }) }).then((answer) => answer.status)`)
  await account('making an AI agent')
  await press('Make an agent')
  await page.type('input[name=agent-name]', 'Walker')
  await page.run(`document.querySelector('input[name=agent-base-change]').click()`)
  await page.look('.agent-ticks')
  await page.type('input[name=agent-password]', password)
  await submit('agent-password')
  await until('the key', () => page.count('.agents .once-text'))
  await page.look('.agents')
  const key = await page.run(`document.querySelector('.agents .once-text').textContent`)
  const first = await asked(key)
  await account('reading what an AI agent did')
  await press('What it did')
  await until('what it did', () => saying('Asked what there is'))
  await page.look('.agent-deeds')
  page.where = 'stopping an AI agent'
  await press('Stop')
  await until('it to be gone', () => saying('Show the stopped ones'))
  page.expected = ({ status }) => status === 401
  const last = await asked(key)
  await page.settle()
  page.expected = () => false
  if (first !== 200 || last !== 401) {
    page.wrong(`the agent's key was answered ${first} while it ran and ${last} after it was stopped`)
  }
  await press('Show the stopped ones (1)')
  await page.look('.agent.stopped')
}

export async function loginJourney({ page, login, password, until }) {
  const press = async (words) => {
    await until(`the button "${words}"`, () => page.run(`Boolean(${buttonSaying(words)})`))
    await page.run(`${buttonSaying(words)}.click()`)
    await page.settle()
  }
  const submit = async (field) => {
    await page.run(`document.querySelector('input[name=${field}]').form.requestSubmit()`)
    await page.settle()
  }
  const account = async (step) => {
    page.where = step
    await page.go('/account')
    await page.look('.two')
  }
  const leave = async () => {
    await press('Log out')
    await until('the login screen', () => page.count('input[name=login]'))
  }

  // A security key made of software, which says it knew the person.
  await page.send('WebAuthn.enable')
  await page.send('WebAuthn.addVirtualAuthenticator', { options: { protocol: 'ctap2', transport: 'internal', hasResidentKey: true, hasUserVerification: true, isUserVerified: true, automaticPresenceSimulation: true } })
  await page.send('Emulation.setFocusEmulationEnabled', { enabled: true })
  await account('making a passkey')
  await press('Make a passkey')
  await page.type('input[name=passkey-name]', 'Walker')
  await page.type('input[name=passkey-password]', password)
  await submit('passkey-password')
  await until('the new passkey', () => page.run(`document.querySelector('.form-body').textContent.includes('Walker')`))
  await page.look('.two')
  await leave()
  page.where = 'logging in with the passkey'
  await press('Log in with a passkey')
  await until('home', () => page.count('.home'))
  await account('taking the passkey away')
  await press('Take away')
  await page.type('input[name=passkey-password]', password)
  await submit('passkey-password')
  await until('it to be gone', () => page.run(`document.querySelector('.form-body').textContent.includes('No passkeys.')`))
  await page.look('.two')

  await agentJourney({ page, password, press, submit, account, until })

  await account('switching two-factor login on')
  await press('Switch on')
  await page.type('input[name=two-password]', password)
  await submit('two-password')
  await until('the picture for the phone', () => page.count('.two-picture'))
  await page.look('.two-picture')
  await page.type('input[name=code]', phoneCode((await page.run(`document.querySelector('.two-key').textContent`)).replaceAll(' ', '')))
  await submit('code')
  await until('the backup codes', () => page.count('.two-codes'))
  await page.look('.two-codes')
  const codes = (await page.run(`document.querySelector('.two-codes .once-text').textContent`)).trim().split(/\s+/)
  if (codes.length !== 10) {
    page.wrong(`there are ${codes.length} backup codes, not 10`)
  }
  await press('I have saved them')
  await until('it to be on', () => page.count('.two-state.on'))
  await leave()
  page.where = 'logging in with a backup code'
  page.expected = ({ status }) => status === 401
  await page.type('input[name=login]', login)
  await page.type('input[name=password]', password)
  await submit('password')
  await until('the question for the code', () => page.count('input[name=code]'))
  await page.look('input[name=trust]')
  page.expected = () => false
  await press('I do not have my phone')
  await until('the question for a backup code', () => page.run(`document.querySelector('input[name=code]')?.inputMode === 'text'`))
  await page.look('input[name=code]')
  await page.type('input[name=code]', codes[0])
  await submit('code')
  await until('home', () => page.count('.home'))
  await account('switching two-factor login off')
  await press('Switch off')
  await page.type('input[name=two-own]', password)
  await submit('two-own')
  await until('it to be off', () => page.run(`document.querySelectorAll('.two-state').length && !document.querySelector('.two-state.on')`))
  await page.look('.two')
}
