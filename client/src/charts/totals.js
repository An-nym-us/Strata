// What a chart and a pivot table both start from: the search they stand under, what their model
// can be measured and grouped by, and reading their numbers, of which only the latest asked for count.
import { reactive } from 'vue'

import { session } from '../server/api.js'
import { dimensionsOf, measureParts, measuresOf } from './measures.js'
import { useSearch } from '../search/search.js'
import { attempt } from '../shared/store.js'

// `props` are the view's, `arch` its XML; `read(ask, domain)` reads the numbers, `ask` being the
// server's read_group for the model.
export function useTotals(props, arch, read) {
  const { fields } = props.screens
  const model = props.action.res_model
  const parts = measureParts(arch, fields, props.action.names)
  const search = useSearch(props, () => load())
  const data = reactive({ read: null, count: 0 })
  let asked = 0
  async function load() {
    const mine = ++asked
    search.live.begin()
    const { ask } = search.live
    const domain = search.domain()
    await attempt(async () => {
      const [got, counted] = await Promise.all([read((body) => ask(model, 'read_group', body), domain), ask(model, 'count', { domain })])
      if (mine === asked) {
        Object.assign(data, { read: got, count: counted.count })
      }
    })
  }
  return {
    search,
    fields,
    parts,
    measures: measuresOf(fields, parts.hidden),
    dimensions: dimensionsOf(fields, session.user.multi_company ? session.user.companies.length : 1, parts.hidden),
    // The grouping chosen in the search panel, as a text; null without one.
    grouping: () => {
      const chosen = search.grouping.value
      return chosen ? chosen.field + (chosen.by ? `:${chosen.by}` : '') : null
    },
    data,
    load,
    linked: !['1', 'true', 'True'].includes(parts.attrs.disable_linking), // whether a press on a number opens its records
  }
}
