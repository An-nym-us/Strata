// Prints the documents sent to a Strata print station through the operating system, without a browser left open.
// All settings come from environment variables; see README.md beside this file.
import { execFile } from 'node:child_process'
import { statSync } from 'node:fs'
import { mkdtemp, rm, unlink, writeFile } from 'node:fs/promises'
import { tmpdir } from 'node:os'
import { isAbsolute, join } from 'node:path'
import { setTimeout as wait } from 'node:timers/promises'

const askEvery = 3000
const mostDownloadBytes = 50 * 1024 * 1024
const pdfSignature = Buffer.from('%PDF-')
const twoFactorMessage = 'The printing account must be one without two-factor sign-in.'

// The account needs a code after its password; this program never asks for one, so the run must end.
class TwoFactorSignInError extends Error {}

// The server permanently refused the account's login; retrying every three seconds would only repeat the refusal.
class LoginRefusedError extends Error {}

// Sends a request with the session cookie. A 401 logs in again and sends the same request once more.
async function fetchWithSession(helper, path, options = {}) {
  let answer
  for (let attempt = 0; attempt < 2; attempt += 1) {
    answer = await fetch(`${helper.server}${path}`, {
      ...options,
      headers: { ...(options.headers || {}), Cookie: helper.cookie },
      redirect: 'error',
      signal: helper.shutdown.signal,
    })
    if (answer.status !== 401 || attempt === 1) {
      return answer
    }
    await cancelBody(answer)
    helper.cookie = ''
    await logIn(helper)
  }
  return answer
}

// Sends JSON (POST when a body is given, GET otherwise) and returns the parsed answer. Refusals are reported by
// status only, so a server's words are never repeated into the log.
async function requestJson(helper, path, body) {
  const hasBody = body !== undefined
  const answer = await fetchWithSession(helper, `/api${path}`, {
    method: hasBody ? 'POST' : 'GET',
    headers: hasBody ? { 'Content-Type': 'application/json' } : {},
    body: hasBody ? JSON.stringify(body) : undefined,
  })
  if (!answer.ok) {
    await throwForRefusal(answer, `for ${path}`)
  }
  try {
    return await answer.json()
  } catch (error) {
    if (helper.stopping) {
      throw error
    }
    throw new Error(`The server sent an invalid JSON answer for ${path}.`)
  }
}

// Releases an answer whose bytes are not wanted, without letting a cancellation failure hide the real error.
async function cancelBody(answer) {
  if (answer.body) {
    await answer.body.cancel().catch(() => {})
  }
}

// Logs in with the configured account and keeps only its session cookie. A second sign-in step stops the run.
async function logIn(helper) {
  let answer
  try {
    answer = await fetch(`${helper.server}/api/session/login`, {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ login: helper.login, password: helper.password }),
      redirect: 'error',
      signal: helper.shutdown.signal,
    })
  } catch (error) {
    throw new Error(`Could not reach the server to log in: ${describeError(error)}`)
  }
  if (!answer.ok) {
    const code = await refusalCodeFrom(answer)
    if (answer.status === 401 && code === 'code_required') {
      throw new TwoFactorSignInError(twoFactorMessage)
    }
    if (answer.status === 401) {
      throw new LoginRefusedError('The server refused the login. Check STRATA_PRINT_LOGIN and STRATA_PRINT_PASSWORD.')
    }
    if (answer.status === 403) {
      throw new LoginRefusedError('The server refused the printing account its login (HTTP 403).')
    }
    throw new Error(`The server answered HTTP ${answer.status} to the login.`)
  }
  const cookie = sessionCookieFrom(answer)
  await cancelBody(answer)
  if (!cookie) {
    throw new Error('The server did not return a session cookie for the printing account.')
  }
  helper.cookie = cookie
}

// Returns the error code of a non-successful answer, or nothing when it has no JSON error code. Its words are never
// logged; the answer body is consumed here.
async function refusalCodeFrom(answer) {
  try {
    const data = await answer.json()
    return typeof data?.error?.code === 'string' ? data.error.code : ''
  } catch {
    return ''
  }
}

// Refuses a non-successful answer. A two-factor setup gate stops the run; other refusals become a status-only error.
async function throwForRefusal(answer, description) {
  const status = answer.status
  if (status === 403) {
    const code = await refusalCodeFrom(answer)
    if (code === 'two_factor_required') {
      throw new TwoFactorSignInError(twoFactorMessage)
    }
    throw new Error(`The server answered HTTP ${status} ${description}.`)
  }
  await cancelBody(answer)
  throw new Error(`The server answered HTTP ${status} ${description}.`)
}

// Keeps only the session cookie, never the remembered-device cookie. Strata prefixes the same cookie with __Secure-
// when it answers over HTTPS.
function sessionCookieFrom(answer) {
  for (const header of answer.headers.getSetCookie()) {
    const pair = header.split(';', 1)[0].trim()
    const equal = pair.indexOf('=')
    const name = equal < 0 ? '' : pair.slice(0, equal)
    if ((name === 'session_id' || name === '__Secure-session_id') && equal < pair.length - 1) {
      return pair
    }
  }
  return ''
}

// Returns an origin with no credentials, path, query or fragment; plain HTTP is accepted only for the local machine.
function serverAddressFrom(said) {
  if (!said) {
    throw new Error('STRATA_SERVER is not set.')
  }
  let address
  try {
    address = new URL(said)
  } catch {
    throw new Error('STRATA_SERVER is not a valid address.')
  }
  const local = address.hostname === 'localhost' || address.hostname === '127.0.0.1' || address.hostname === '[::1]'
  if (address.protocol !== 'https:' && !(address.protocol === 'http:' && local)) {
    throw new Error('STRATA_SERVER must use https://; plain http:// is allowed only for localhost, 127.0.0.1, or [::1].')
  }
  if (address.username || address.password) {
    throw new Error('STRATA_SERVER must not contain a user name or password.')
  }
  if (address.pathname !== '/' || address.search || address.hash) {
    throw new Error('STRATA_SERVER must be only an address, with no path, query, or fragment.')
  }
  return address.origin
}

// Reads the Windows print program from SUMATRA_PDF and requires the full path of an existing file.
function sumatraPathFromEnvironment(environment) {
  const executable = environment.SUMATRA_PDF
  if (!executable) {
    throw new Error('SUMATRA_PDF must be set to the full path of SumatraPDF.exe to print on Windows.')
  }
  if (!isAbsolute(executable)) {
    throw new Error('SUMATRA_PDF must be the full path of SumatraPDF.exe.')
  }
  let isFile = false
  try {
    isFile = statSync(executable).isFile()
  } catch {
    // The clear message below covers a missing path as well as a path that cannot be read.
  }
  if (!isFile) {
    throw new Error('SUMATRA_PDF does not name an existing SumatraPDF.exe file.')
  }
  return executable
}

// Chooses the direct print command for this operating system. The only arguments before the file are fixed flags
// and, on Linux, the optional printer name; no shell parses any of them.
function printProgramFromEnvironment(environment) {
  if (process.platform === 'win32') {
    const executable = sumatraPathFromEnvironment(environment)
    return { executable, argumentsBeforeFile: ['-print-to-default', '-silent'] }
  }
  if (process.platform === 'linux') {
    const printer = environment.PRINTER_NAME
    return { executable: 'lp', argumentsBeforeFile: printer ? ['-d', printer] : [] }
  }
  throw new Error('This print helper runs only on Windows and Linux.')
}

// Reads and checks all five settings from the environment. An absent or empty login or password is refused before
// any request is sent.
function configurationFromEnvironment(environment) {
  const server = serverAddressFrom(environment.STRATA_SERVER)
  const login = environment.STRATA_PRINT_LOGIN
  const password = environment.STRATA_PRINT_PASSWORD
  if (!login || !password) {
    throw new Error('STRATA_PRINT_LOGIN and STRATA_PRINT_PASSWORD must both be set.')
  }
  return { server, login, password, printProgram: printProgramFromEnvironment(environment) }
}

// Creates the state kept for this run.
function makeHelper(configuration) {
  return {
    ...configuration,
    temporaryFolder: '',
    cookie: '',
    printerIds: [],
    stopping: false,
    shutdown: new AbortController(),
  }
}

// The first Ctrl+C or SIGTERM stops new work and aborts current requests and printing; cleanup still runs before exit.
function stopOnSignal(helper) {
  const stop = () => {
    helper.stopping = true
    helper.shutdown.abort()
  }
  process.once('SIGINT', stop)
  process.once('SIGTERM', stop)
}

// A positive integer id is the only part of server data allowed in a URL path or a file name.
function isPositiveId(value) {
  return Number.isSafeInteger(value) && value > 0
}

// Errors that cannot be cured by trying again on the next round of the loop.
function isPermanentSignInError(error) {
  return error instanceof TwoFactorSignInError || error instanceof LoginRefusedError
}

// A bounded, single-line description of an error; stack traces and response bodies never reach the log.
function describeError(error) {
  const message = error instanceof Error ? error.message : String(error)
  const cause = error instanceof Error ? error.cause : null
  const code = cause && typeof cause === 'object' && 'code' in cause ? String(cause.code) : ''
  const line = `${message || 'Unknown error'}${code ? ` (${code})` : ''}`
    .replace(/[\u0000-\u001f\u007f-\u009f]+/g, ' ')
    .replace(/\s+/g, ' ')
    .trim()
  return line.length > 400 ? `${line.slice(0, 397)}...` : line
}

// Finds the logged-in user's id, which the printer search uses as station_user_id.
async function loadUserId(helper) {
  const account = await requestJson(helper, '/session')
  if (account?.must_set_up_two_factor === true) {
    throw new TwoFactorSignInError(twoFactorMessage)
  }
  if (!isPositiveId(account?.uid)) {
    throw new Error('The server did not say which user is logged in.')
  }
  return account.uid
}

// Finds this account's printers once; printers added later are picked up only by restarting the helper.
async function findPrinterIds(helper, userId) {
  const answer = await requestJson(helper, '/models/ir.printer/search', {
    domain: [['station_user_id', '=', userId]],
    fields: ['name'],
  })
  if (!Array.isArray(answer?.records)) {
    throw new Error('The server sent an invalid printer list.')
  }
  const printerIds = answer.records.map((record) => record?.id)
  if (!printerIds.every(isPositiveId)) {
    throw new Error('The server sent a printer without a valid id.')
  }
  return printerIds
}

// Takes every queued job for this run's printers and returns their numeric ids.
async function takeWaitingJobs(helper) {
  const answer = await requestJson(helper, '/models/ir.printer/call/take_jobs', {
    ids: helper.printerIds,
    args: [],
  })
  if (!Array.isArray(answer?.result) || !answer.result.every(isPositiveId)) {
    throw new Error('The server sent an invalid waiting job list.')
  }
  return answer.result
}

// Reads the records the screen reads. The name is requested but never used in a file name or a path.
async function readJobRecords(helper, jobIds) {
  const answer = await requestJson(helper, '/models/ir.printer.job/read', {
    ids: jobIds,
    fields: ['name', 'document_id'],
  })
  if (!Array.isArray(answer?.records)) {
    throw new Error('The server sent an invalid job record list.')
  }
  return answer.records
}

// Reads a download up to the size limit and accepts only bytes that begin with the PDF signature. Reading stops and
// the stream is cancelled as soon as the limit would be crossed.
async function readPdfDownload(answer) {
  const reader = answer.body?.getReader()
  if (!reader) {
    return { skipped: 'the document is empty' }
  }
  const chunks = []
  let total = 0
  for (;;) {
    const { done, value } = await reader.read()
    if (done) {
      break
    }
    total += value.byteLength
    if (total > mostDownloadBytes) {
      await reader.cancel().catch(() => {})
      return { skipped: 'the document is larger than 50 MB' }
    }
    chunks.push(Buffer.from(value.buffer, value.byteOffset, value.byteLength))
  }
  const bytes = Buffer.concat(chunks, total)
  if (bytes.length < pdfSignature.length || !bytes.subarray(0, pdfSignature.length).equals(pdfSignature)) {
    return { skipped: 'the document is not a PDF' }
  }
  return { bytes }
}

// Downloads one job's document with the session cookie, refusing by declared size before reading when possible.
async function downloadDocument(helper, documentId) {
  const answer = await fetchWithSession(helper, `/api/files/${documentId}/content`, { method: 'GET' })
  if (!answer.ok) {
    await throwForRefusal(answer, 'for the document')
  }
  const declared = answer.headers.get('content-length')
  if (declared !== null && Number(declared) > mostDownloadBytes) {
    await cancelBody(answer)
    return { skipped: 'the document is larger than 50 MB' }
  }
  return readPdfDownload(answer)
}

// The print program gets the system's ordinary environment, but not the Strata printing password it never needs.
function printEnvironment() {
  const environment = {}
  for (const [name, value] of Object.entries(process.env)) {
    if (name.toUpperCase() !== 'STRATA_PRINT_PASSWORD') {
      environment[name] = value
    }
  }
  return environment
}

// Runs the chosen program directly, with the downloaded file as its last argument and never through a shell.
function printPdfFile(helper, filePath) {
  return new Promise((resolve, reject) => {
    execFile(
      helper.printProgram.executable,
      [...helper.printProgram.argumentsBeforeFile, filePath],
      { shell: false, signal: helper.shutdown.signal, windowsHide: true, env: printEnvironment() },
      (error) => {
        if (error) {
          reject(error)
        } else {
          resolve()
        }
      },
    )
  })
}

// Removes one job's temporary file; a missing file is already clean, and any other failure is only reported.
async function deleteTemporaryFile(filePath) {
  try {
    await unlink(filePath)
  } catch (error) {
    if (error?.code !== 'ENOENT') {
      console.error(`Could not delete a temporary PDF: ${describeError(error)}.`)
    }
  }
}

// Downloads, verifies, prints and marks one job. Only print exit code 0 reaches mark_printed; the file is deleted
// afterwards on every path. A stopped run abandons the job without marking it.
async function printOneJob(helper, jobId, documentId) {
  const filePath = join(helper.temporaryFolder, `job-${jobId}.pdf`)
  let fileWritten = false
  try {
    const download = await downloadDocument(helper, documentId)
    if (download.skipped) {
      console.error(`Skipped job ${jobId}: ${download.skipped}; it remains waiting.`)
      return
    }
    if (helper.stopping) {
      return
    }
    fileWritten = true
    await writeFile(filePath, download.bytes, { mode: 0o600 })
    if (helper.stopping) {
      return
    }
    try {
      await printPdfFile(helper, filePath)
    } catch (error) {
      if (helper.stopping) {
        return
      }
      console.error(`Could not print job ${jobId}: ${describeError(error)}. It remains waiting.`)
      return
    }
    if (helper.stopping) {
      return
    }
    try {
      await requestJson(helper, '/models/ir.printer.job/call/mark_printed', { ids: [jobId], args: [] })
    } catch (error) {
      if (helper.stopping) {
        return
      }
      if (isPermanentSignInError(error)) {
        throw error
      }
      console.error(`Job ${jobId} was printed but could not be marked printed: ${describeError(error)}. It may print again.`)
      return
    }
    console.log(`Printed job ${jobId}.`)
  } catch (error) {
    if (helper.stopping) {
      return
    }
    if (isPermanentSignInError(error)) {
      throw error
    }
    console.error(`Could not print job ${jobId}: ${describeError(error)}. It remains waiting.`)
  } finally {
    if (fileWritten) {
      await deleteTemporaryFile(filePath)
    }
  }
}

// Takes and handles one batch of waiting jobs in order, checking for Ctrl+C between jobs.
async function printWaitingJobs(helper) {
  const jobIds = await takeWaitingJobs(helper)
  if (jobIds.length === 0) {
    return
  }
  const records = await readJobRecords(helper, jobIds)
  for (const record of records) {
    if (helper.stopping) {
      return
    }
    const jobId = record?.id
    if (!isPositiveId(jobId)) {
      console.error('Skipped a job record without a valid id; it remains waiting.')
      continue
    }
    const document = record.document_id
    if (document === null || document === undefined) {
      console.error(`Skipped job ${jobId}: it has no document; it remains waiting.`)
      continue
    }
    if (!isPositiveId(document?.id)) {
      console.error(`Skipped job ${jobId}: its document has no valid id; it remains waiting.`)
      continue
    }
    await printOneJob(helper, jobId, document.id)
  }
}

// Performs startup once, then asks every three seconds until Ctrl+C or a permanent refusal. Temporary server or
// network failures are reported in one line and tried again on the next round.
async function runHelper(helper) {
  try {
    await logIn(helper)
    const userId = await loadUserId(helper)
    const printerIds = await findPrinterIds(helper, userId)
    if (printerIds.length === 0) {
      console.error('No printer names this printing account as its machine; configure one in Settings, Printers.')
      return 1
    }
    helper.printerIds = printerIds
  } catch (error) {
    if (helper.stopping) {
      return 0
    }
    if (isPermanentSignInError(error)) {
      console.error(error.message)
      return 1
    }
    console.error(`Print helper could not start: ${describeError(error)}`)
    return 1
  }
  const count = helper.printerIds.length
  console.log(`Print helper watching ${count} printer${count === 1 ? '' : 's'}. Press Ctrl+C to stop.`)
  while (!helper.stopping) {
    try {
      await printWaitingJobs(helper)
    } catch (error) {
      if (helper.stopping) {
        break
      }
      if (isPermanentSignInError(error)) {
        console.error(error.message)
        return 1
      }
      console.error(`Could not check for printing jobs: ${describeError(error)}`)
    }
    if (helper.stopping) {
      break
    }
    try {
      await wait(askEvery, undefined, { signal: helper.shutdown.signal })
    } catch (error) {
      if (!helper.stopping) {
        console.error(`Print helper stopped: ${describeError(error)}`)
        return 1
      }
    }
  }
  return 0
}

// Validates settings, creates the run's temporary folder, runs the helper and removes that folder on every exit.
async function main() {
  let helper = null
  let exitCode = 0
  try {
    const configuration = configurationFromEnvironment(process.env)
    helper = makeHelper(configuration)
    stopOnSignal(helper)
    if (!helper.stopping) {
      helper.temporaryFolder = await mkdtemp(join(tmpdir(), 'strata-print-'))
      if (!helper.stopping) {
        exitCode = await runHelper(helper)
      }
    }
  } catch (error) {
    if (!helper?.stopping) {
      console.error(`Print helper stopped: ${describeError(error)}`)
      exitCode = 1
    }
  } finally {
    if (helper?.temporaryFolder) {
      try {
        await rm(helper.temporaryFolder, { recursive: true, force: true, maxRetries: 3, retryDelay: 100 })
      } catch (error) {
        console.error(`Could not remove the temporary folder: ${describeError(error)}`)
        exitCode = 1
      }
    }
  }
  return exitCode
}

process.exitCode = await main()
