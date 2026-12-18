// Searches people keep under a name (the server's ir.filters): their own, and those shared with them or their company. The
// server gives only those the person may use (get_filters); what one holds is used as a custom filter is: an ordinary
// search, which the server checks as every search.
import { api } from '../server/api.js'
import { idsOf } from '../shared/format.js'
import { rememberName } from '../shared/store.js'

// What a kept text says, or `otherwise` where it says nothing that can be used.
const parsed = (text, otherwise) => {
  try {
    const said = JSON.parse(text)
    return said === null || typeof said !== 'object' ? otherwise : said
  } catch {
    return otherwise
  }
}

// One kept search as the search bar uses it: { id, name, domain, group, own }. Null when its conditions are not a list.
export function readSaved(record) {
  const domain = parsed(record.domain, null)
  if (!Array.isArray(domain)) {
    return null
  }
  const context = parsed(record.context, {})
  return { id: record.id, name: record.name, domain, group: typeof context.group_by === 'string' ? context.group_by : '', own: record.own === true }
}

// The searches kept for `model`; null where the person may not keep any.
export async function savedFor(model) {
  try {
    const got = JSON.parse(await api.call('ir.filters', [], 'get_filters', [model], true))
    return Array.isArray(got) ? got.map(readSaved).filter(Boolean) : []
  } catch {
    return null
  }
}

// Keeps what is searched for now under `name`, for the person alone.
export const keepSearch = (model, name, domain, group) => api.model('ir.filters', 'create', { values: { name, model_id: model, domain: JSON.stringify(domain), context: JSON.stringify(group ? { group_by: group } : {}) } })

export const forgetSearch = (id) => api.model('ir.filters', 'unlink', { ids: [id] })

// Whom one's own kept search is shared with: { people: ids, company: id or 0 }.
export async function sharingOf(id) {
  // asked once: as the sharing dialog opens
  const [record] = (await api.model('ir.filters', 'read', { ids: [id], fields: ['user_ids', 'company_id'] }, true)).records
  for (const one of record.user_ids || []) {
    if (one && one.id) {
      rememberName('res.users', one.id, one.name)
    }
  }
  return { people: idsOf(record.user_ids), company: (record.company_id && record.company_id.id) || 0 }
}
export const share = (id, people, company) => api.model('ir.filters', 'write', { ids: [id], values: { user_ids: people, company_id: company || null } })
