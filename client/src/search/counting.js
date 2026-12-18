// Counting the records of a view. Going through millions to show an exact number takes seconds, so
// a view counts to MANY and says "10,000+"; a click on that counts them all.
import { reactive } from 'vue'

export const MANY = 10000

// The number of records of `model` a view is about, asked with the view's `ask` (live.js). `counted.more` says that there are more than
// `counted.count`. `read` counts what a domain finds and gives {count, more} for the view to show
// with the records (`show`) read at the same time; `all` counts to the end, and so does every later
// look at the same domain, and one at a page that lies `past` MANY. `after` does it for a page that was
// read, { records, more } from `start` on: one that holds the last record says how many there are by itself,
// and looking through millions for a rare word is not done twice. False when something else was asked since.
export function useCount(ask, model) {
  const counted = reactive({ count: 0, more: false })
  let asked = [] // the domain counted last
  let whole = '' // the domain the user wants counted to the end, as a text
  const read = async (domain, past = 0) => {
    asked = domain
    const all = past >= MANY || JSON.stringify(domain) === whole
    const { count } = await ask(model, 'count', { domain, limit: all ? undefined : MANY + 1 })
    return !all && count > MANY ? { count: MANY, more: true } : { count, more: false }
  }
  const show = (found) => Object.assign(counted, found)
  const after = async (domain, start, { records, more }) => {
    asked = domain
    show({ count: start + records.length, more })
    const found = more ? await read(domain, start + records.length) : null
    if (found && domain === asked) {
      show(found)
    }
    return domain === asked
  }
  const all = async () => {
    const domain = asked
    whole = JSON.stringify(domain)
    const found = await read(domain)
    if (domain === asked) {
      show(found)
    }
  }
  return { counted, read, show, after, all }
}
