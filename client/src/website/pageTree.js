// The website page's bound tree kit: the generic Studio tree commands and the drag adapter over
// the site.* block registry, with the server's root type and limits.
import { createReorderKit } from '../studio/reorder.js'
import { createTreeKit, DEFAULT_LIMITS } from '../studio/tree.js'
import { WEBSITE_BLOCKS } from './blocks.js'

export const pageTree = createTreeKit(WEBSITE_BLOCKS, { rootType: 'site.page', limits: DEFAULT_LIMITS })

export const pageReorder = createReorderKit(pageTree)
