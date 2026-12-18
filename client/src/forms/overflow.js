// What a form's phone overflow holds: every action of its top row that is not Save, Discard or New, under one
// button. The pager's two ways, Delete, print, and every part the gear menu already holds; nothing is left out.
import { t } from '../shared/texts.js'

const withItems = (parts) => parts.filter((part) => part && Array.isArray(part.items) && part.items.length > 0)

// `steps`: the record pager ({ text, previous, next }) or null; `remove`: the Delete item or null; `print`: the
// single-document print item or null; `gear`: the gear menu's parts ([{ title, items: [{ label, run }] }]).
// Returns parts in the same shape, for the one overflow menu (GearMenu.vue) to draw; empty parts are left out.
export function formOverflow({ steps = null, remove = null, print = null, gear = [] } = {}) {
  const parts = []
  if (steps) {
    parts.push({
      title: steps.text,
      items: [
        { label: t('Previous record'), run: steps.previous },
        { label: t('Next record'), run: steps.next },
      ],
    })
  }
  const own = [remove, print].filter(Boolean)
  if (own.length) {
    parts.push({ title: '', items: own })
  }
  return [...withItems(parts), ...withItems(gear)]
}
