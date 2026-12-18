// The companies a person is working in, as the picker in the bar changes them. The list is
// ids, the current company first: where new records start. The server keeps it and checks it;
// this only works out what to ask for.

// The person's companies as the picker lists them: each with its branches under it and how deep
// it stands. A company that is not theirs is there only as the name their branches stand under
// (`mine` false).
export function treeOf(companies, parents = []) {
  const all = [...companies.map((company) => ({ ...company, mine: true })), ...parents.map((company) => ({ ...company, mine: false }))]
  const known = new Set(all.map((company) => company.id))
  const rows = []
  const add = (company, depth) => {
    rows.push({ ...company, depth })
    all.filter((other) => other.parent_id === company.id).forEach((branch) => add(branch, depth + 1))
  }
  all.filter((company) => !known.has(company.parent_id)).forEach((company) => add(company, 0))
  return rows
}

// Company `id` with the person's branches under it, all the way down.
export function withBranches(companies, id) {
  const below = companies.filter((company) => company.parent_id === id).flatMap((company) => withBranches(companies, company.id))
  return [id, ...below]
}

// The list with company `id` and its branches ticked or unticked. The last one stays: a person
// always works somewhere. A company newly ticked goes to the end, so the current one stays current.
export function ticked(working, id, on, companies = []) {
  const meant = withBranches(companies, id)
  if (on) {
    const added = meant.filter((other) => !working.includes(other))
    return added.length ? [...working, ...added] : working
  }
  const left = working.filter((other) => !meant.includes(other))
  return left.length ? left : working
}

// Working in one company alone, its branches included: a click on its name.
export function alone(id, companies = []) {
  return withBranches(companies, id)
}

// What the bar shows: the current company's name, and how many more are ticked.
export function shownOf(companies, working) {
  const current = companies.find((company) => company.id === working[0])
  return { name: current ? current.name : '', more: Math.max(working.length - 1, 0) }
}
