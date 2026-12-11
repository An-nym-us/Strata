// What the roles picker on a user's form works out, with no screen and no server: the lines the
// roles are chosen on (one per heading, with its levels in order), which roles come with the
// ones held, and the list of roles after a choice. The server stays the judge of what is saved.

const bySequence = (left, right) => (left.sequence || 0) - (right.sequence || 0) || left.id - right.id

// roles: [{ id, name, privilege_id: { id, name } | null, sequence, comment, implied_ids }] as the
// server sends them; headings: [{ id, name, sequence }]. Gives the headings that have roles, in
// their order, each with its roles from the lowest level up, and the roles under no heading.
export function roleLines(roles, headings) {
  const lines = []
  for (const heading of [...headings].sort(bySequence)) {
    const levels = roles.filter((role) => role.privilege_id && role.privilege_id.id === heading.id).sort(bySequence)
    if (levels.length) {
      lines.push({ id: heading.id, name: heading.name, levels })
    }
  }
  const known = new Set(headings.map((heading) => heading.id))
  const loose = roles.filter((role) => !role.privilege_id || !known.has(role.privilege_id.id)).sort((left, right) => left.name.localeCompare(right.name) || left.id - right.id)
  return { lines, loose }
}

// The roles that come with the held ones because those are built on them, each with the held
// role that brings it: Map(role id -> the bringing role). A held role is not in it.
export function broughtBy(roles, held) {
  const byId = new Map(roles.map((role) => [role.id, role]))
  const brought = new Map()
  for (const id of held) {
    const from = byId.get(id)
    const todo = from ? [...(from.implied_ids || [])] : []
    while (todo.length) {
      const next = todo.pop()
      if (held.includes(next) || brought.has(next) || !byId.has(next)) {
        continue
      }
      brought.set(next, from)
      todo.push(...(byId.get(next).implied_ids || []))
    }
  }
  return brought
}

// The level of a heading the user holds themself: the highest of its roles in `held`, or 0.
export function levelOf(line, held) {
  const mine = line.levels.filter((role) => held.includes(role.id))
  return mine.length ? mine[mine.length - 1].id : 0
}

// The held roles after a heading's level is chosen (0 for none): no other role of that heading
// stays, so two levels of one app are never held together.
export function withLevel(line, held, roleId) {
  const others = new Set(line.levels.map((role) => role.id))
  const kept = held.filter((id) => !others.has(id))
  return roleId ? [...kept, roleId] : kept
}

// The held roles after a role under no heading is ticked or unticked.
export function withRole(held, roleId, bOn) {
  const kept = held.filter((id) => id !== roleId)
  return bOn ? [...kept, roleId] : kept
}
