// The companies a person is working in, as the picker in the bar changes them. The list is
// ids, the current company first: where new records start. The server keeps it and checks it;
// this only works out what to ask for.

// The list with company `id` ticked or unticked. The last one stays: a person always works
// somewhere. A company newly ticked goes to the end, so the current one stays current.
export function ticked(working, id, on) {
  if (on) {
    return working.includes(id) ? working : [...working, id]
  }
  const left = working.filter((other) => other !== id)
  return left.length ? left : working
}

// Working in one company alone: a click on its name.
export function alone(id) {
  return [id]
}

// What the bar shows: the current company's name, and how many more are ticked.
export function shownOf(companies, working) {
  const current = companies.find((company) => company.id === working[0])
  return { name: current ? current.name : '', more: Math.max(working.length - 1, 0) }
}
