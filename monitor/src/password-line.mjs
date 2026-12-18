// Reads one password line from a raw terminal or a pipe: cursor keys and Backspace edit the text, and split UTF-8 stays whole.
import { emitKeypressEvents } from 'node:readline'

// Reads one hidden password line; resolves { text, cancelled }, where Ctrl+C cancels without changing the text.
export function readPasswordLine(stream) {
  return new Promise((resolvePromise) => {
    emitKeypressEvents(stream)
    const characters = []
    let cursor = 0
    let settled = false
    const finish = (result) => {
      if (settled) {
        return
      }
      settled = true
      stream.off('keypress', onKeypress)
      stream.off('end', onEnd)
      resolvePromise(result)
    }
    const onEnd = () => finish({ text: characters.join(''), cancelled: false })
    const onKeypress = (text, key = {}) => {
      if (key.ctrl && key.name === 'c') {
        finish({ text: '', cancelled: true })
      } else if (key.name === 'return' || key.name === 'enter') {
        finish({ text: characters.join(''), cancelled: false })
      } else if (key.name === 'backspace') {
        if (cursor > 0) {
          characters.splice(cursor - 1, 1)
          cursor -= 1
        }
      } else if (key.name === 'delete') {
        if (cursor < characters.length) {
          characters.splice(cursor, 1)
        }
      } else if (key.name === 'left') {
        cursor = Math.max(0, cursor - 1)
      } else if (key.name === 'right') {
        cursor = Math.min(characters.length, cursor + 1)
      } else if (key.name === 'home') {
        cursor = 0
      } else if (key.name === 'end') {
        cursor = characters.length
      } else if (!key.ctrl && !key.meta && typeof text === 'string' && text.length && !/[\x00-\x1f\x7f]/.test(text)) {
        const added = Array.from(text)
        characters.splice(cursor, 0, ...added)
        cursor += added.length
      }
    }
    stream.on('keypress', onKeypress)
    stream.once('end', onEnd)
    stream.resume?.()
  })
}
