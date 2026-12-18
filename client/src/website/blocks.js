// The website page's block registry: the site.* block types, their exact props, defaults and
// allowed children as the server's page schema states them, plus the token maps that turn a
// block's prop values into the preview's CSS classes.
import { emptyRichDoc } from '../studio/richtext.js'

// review: opus: site.* block definitions, defaults, allowed children and token maps must mirror apps/studio and apps/website.
export const WEBSITE_BLOCKS = {
  'site.page': {
    name: 'site.page',
    label: 'Page',
    rootOnly: true,
    slots: ['body'],
    children: { body: ['site.heading', 'site.rich_text', 'site.image', 'site.section', 'site.card'] },
    defaults: { title: 'Untitled page', width: 'wide' },
    props: {
      title: { kind: 'text', min: 1, max: 200, nonBlank: true },
      width: { kind: 'enum', values: ['narrow', 'wide'] },
    },
  },
  'site.section': {
    name: 'site.section',
    label: 'Section',
    slots: ['body'],
    children: { body: ['site.heading', 'site.rich_text', 'site.image', 'site.card'] },
    defaults: { tone: 'plain', width: 'wide', spacing: 'normal' },
    props: {
      tone: { kind: 'enum', values: ['plain', 'soft', 'accent'] },
      width: { kind: 'enum', values: ['narrow', 'wide'] },
      spacing: { kind: 'enum', values: ['compact', 'normal', 'roomy'] },
    },
  },
  'site.card': {
    name: 'site.card',
    label: 'Card',
    slots: ['body'],
    children: { body: ['site.heading', 'site.rich_text', 'site.image'] },
    defaults: { tone: 'plain', outlined: false },
    props: {
      tone: { kind: 'enum', values: ['plain', 'soft'] },
      outlined: { kind: 'boolean' },
    },
  },
  'site.heading': {
    name: 'site.heading',
    label: 'Heading',
    slots: [],
    defaults: { level: 2, text: 'New heading', tone: 'ink' },
    props: {
      level: { kind: 'integer', min: 2, max: 4 },
      text: { kind: 'text', min: 1, max: 200, nonBlank: true },
      tone: { kind: 'enum', values: ['ink', 'muted', 'accent'] },
    },
  },
  'site.rich_text': {
    name: 'site.rich_text',
    label: 'Rich text',
    slots: [],
    defaults: { content: emptyRichDoc() },
    props: {
      content: { kind: 'rich' },
    },
  },
  'site.image': {
    name: 'site.image',
    label: 'Image',
    slots: [],
    defaults: { asset: { attachment_id: 0, alt: '', decorative: false }, width: 'content' },
    props: {
      asset: { kind: 'asset', maxAlt: 300 },
      width: { kind: 'enum', values: ['content', 'wide'] },
    },
  },
}

// The preview's vocabulary: every class name the block canvas applies is spelled out here, so the
// style sheet and the registry agree on the same words.
export const WEBSITE_TOKENS = {
  headingTone: { ink: 'wb-tone-ink', muted: 'wb-tone-muted', accent: 'wb-tone-accent' },
  sectionTone: { plain: 'wb-tone-plain', soft: 'wb-tone-soft', accent: 'wb-tone-accent' },
  cardTone: { plain: 'wb-tone-plain', soft: 'wb-tone-soft' },
  width: { narrow: 'wb-width-narrow', wide: 'wb-width-wide' },
  spacing: { compact: 'wb-spacing-compact', normal: 'wb-spacing-normal', roomy: 'wb-spacing-roomy' },
  imageWidth: { content: 'wb-image-content', wide: 'wb-image-wide' },
  outlined: 'wb-outlined',
}

const PROP_LABELS = {
  title: 'Title',
  width: 'Width',
  tone: 'Tone',
  spacing: 'Spacing',
  outlined: 'Outlined',
  level: 'Level',
  text: 'Text',
  content: 'Content',
  asset: 'Image',
}

// The words shown for a property in the inspector.
export function propLabel(name) {
  return PROP_LABELS[name] || name
}

// The words shown for a block type in the canvas, buttons and announcements.
export function blockLabel(type) {
  return (WEBSITE_BLOCKS[type] && WEBSITE_BLOCKS[type].label) || type
}

// The classes the block canvas puts on a block's preview: a heading's tone, a section's tone,
// width and spacing, a card's tone and outline, an image's width. Unknown values add nothing.
export function previewClasses(block) {
  if (!block || !block.props) {
    return []
  }
  const tokens = WEBSITE_TOKENS
  const pick = (map, value) => (map && map[value]) || ''
  switch (block.type) {
    case 'site.heading':
      return ['wb-heading', pick(tokens.headingTone, block.props.tone)].filter(Boolean)
    case 'site.rich_text':
      return ['wb-richtext']
    case 'site.image':
      return ['wb-picture', pick(tokens.imageWidth, block.props.width)].filter(Boolean)
    case 'site.section':
      return ['wb-section', pick(tokens.sectionTone, block.props.tone), pick(tokens.width, block.props.width), pick(tokens.spacing, block.props.spacing)].filter(Boolean)
    case 'site.card':
      return ['wb-card', pick(tokens.cardTone, block.props.tone), block.props.outlined ? tokens.outlined : ''].filter(Boolean)
    default:
      return []
  }
}

// The URL an image block and the image picker load a site asset from, as the Studio API states it.
export function assetImageUrl(siteId, attachmentId) {
  return `/api/studio/sites/${siteId}/assets/${attachmentId}`
}
