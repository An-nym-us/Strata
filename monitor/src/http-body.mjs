// Reads a request body up to a byte limit, counting actual bytes and stopping as soon as the limit is crossed.
// The buffered body is returned as a Buffer only when it is within the limit.
export function readRequestBody(request, limitBytes) {
  return new Promise((resolve, reject) => {
    const chunks = []
    let byteCount = 0
    let settled = false

    const settleRequest = (result) => {
      if (settled) {
        return
      }
      settled = true
      request.off('data', handleBodyData)
      request.off('end', handleBodyEnd)
      request.off('aborted', handleBodyAborted)
      resolve(result)
    }

    const handleBodyData = (chunk) => {
      if (settled) {
        return
      }
      byteCount += chunk.length
      if (byteCount > limitBytes) {
        request.pause()
        settleRequest({ tooLarge: true, body: null, aborted: false })
        return
      }
      chunks.push(chunk)
    }

    const handleBodyEnd = () => {
      settleRequest({ tooLarge: false, body: Buffer.concat(chunks, byteCount), aborted: false })
    }

    const handleBodyAborted = () => {
      settleRequest({ tooLarge: false, body: null, aborted: true })
    }

    // Keep an error listener after settling too: a paused request may later emit while its response closes.
    request.on('error', (error) => {
      if (!settled) {
        settled = true
        request.off('data', handleBodyData)
        request.off('end', handleBodyEnd)
        request.off('aborted', handleBodyAborted)
        reject(error)
      }
    })
    request.on('data', handleBodyData)
    request.on('end', handleBodyEnd)
    request.on('aborted', handleBodyAborted)
  })
}
