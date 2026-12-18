// The Tiptap extension list of the closed rich-text schema: only the nodes and marks the server
// accepts. List items hold paragraphs only, blockquotes paragraphs and headings only, ordered
// lists carry only their start, hard breaks take no marks, and links carry only a safe href.
import { Blockquote } from '@tiptap/extension-blockquote'
import { HardBreak } from '@tiptap/extension-hard-break'
import { Link } from '@tiptap/extension-link'
import { ListItem, OrderedList } from '@tiptap/extension-list'
import StarterKit from '@tiptap/starter-kit'

import { isSafeHttpUrl } from './richtext.js'

// Tiptap's list item accepts nested blocks; the server accepts 1 to 10 paragraphs.
const ClosedListItem = ListItem.extend({ content: 'paragraph+' })

// An ordered list's only attribute is its start, a whole number from 1 to 1000.
const ClosedOrderedList = OrderedList.extend({
  addAttributes() {
    return {
      start: {
        default: 1,
        parseHTML: (element) => {
          const start = parseInt(element.getAttribute('start') || '', 10)
          return Number.isInteger(start) && start >= 1 && start <= 1000 ? start : 1
        },
      },
    }
  },
})

const ClosedBlockquote = Blockquote.extend({ content: 'paragraph heading+' })

// A hard break never carries a mark in the stored document, so the schema allows none on it.
const ClosedHardBreak = HardBreak.extend({ marks: '' })

// The link mark carries only an href, and only an http(s) address that isSafeHttpUrl accepts.
const ClosedLink = Link.extend({
  addAttributes() {
    return {
      href: {
        default: null,
        parseHTML: (element) => element.getAttribute('href'),
        renderHTML: (attributes) => (attributes.href ? { href: attributes.href } : {}),
      },
    }
  },
})

// review: opus: closed Tiptap schema; confirm every enabled extension/attribute still matches the server's rich-text schema.
export const richTextExtensions = [
  StarterKit.configure({
    blockquote: false,
    code: false,
    codeBlock: false,
    dropcursor: false,
    gapcursor: false,
    hardBreak: false,
    heading: { levels: [2, 3, 4] },
    horizontalRule: false,
    link: false,
    listItem: false,
    listKeymap: false,
    orderedList: false,
    strike: false,
    trailingNode: false,
    underline: false,
  }),
  ClosedListItem,
  ClosedOrderedList,
  ClosedBlockquote,
  ClosedHardBreak.configure({ keepMarks: false }),
  ClosedLink.configure({
    openOnClick: false,
    autolink: false,
    linkOnPaste: false,
    protocols: ['http', 'https'],
    isAllowedUri: (url) => isSafeHttpUrl(url),
  }),
]
