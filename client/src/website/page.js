// The website page around the block tree: the page content envelope, the page name and URL path
// rules, and the problems that must be clear before a draft may be saved.
import { plainTextProblems } from '../studio/tree.js'
import { pageTree } from './pageTree.js'

function isRecord(value) {
  return value !== null && typeof value === 'object' && !Array.isArray(value)
}

// A URL path as it is stored: trimmed, lowercase, one leading slash, no trailing slash unless it
// is the root. Like the server, internal double slashes are left alone (and then reported), not
// rewritten. What is left that is not a valid path (spaces, dots, a query string) is reported by
// urlPathProblems rather than silently removed. An empty input stays empty, which is not a path.
export function normalizeUrlPath(value) {
  let path = typeof value === 'string' ? value.trim().toLowerCase() : ''
  if (!path) {
    return ''
  }
  if (!path.startsWith('/')) {
    path = `/${path}`
  }
  while (path.length > 1 && path.endsWith('/')) {
    path = path.slice(0, -1)
  }
  return path
}

// What is wrong with a stored URL path: the root "/" or segments of lowercase letters, digits and
// dashes that begin and end with a letter or digit, in 120 characters at most.
export function urlPathProblems(path) {
  if (typeof path !== 'string' || path === '') {
    return ['must be a path such as "/about".']
  }
  const problems = []
  if (path.length > 120) {
    problems.push('must be 120 characters at the most.')
  }
  if (path !== normalizeUrlPath(path)) {
    problems.push('must be lowercase, begin with "/", use single "/" between segments and have no trailing "/" unless it is the root.')
  }
  if (path !== '/' && !/^(?:\/[a-z0-9](?:[a-z0-9-]*[a-z0-9])?)+$/.test(path)) {
    problems.push('may use only lowercase letters, digits and dashes in each segment, with no dash at either end and no empty segment.')
  }
  return problems
}

// Everything that must be right about the page's name, URL path and block tree. `assetIds` (a Set
// or array), when given, also holds the image attachments this site has.
export function pageProblems({ name, urlPath, root, assetIds }) {
  const problems = []
  const nameSaid = plainTextProblems(name, { min: 1, max: 120, nonBlank: true })
  if (nameSaid.length) {
    problems.push(`Page name ${nameSaid.join(' ')}`)
  }
  for (const said of urlPathProblems(urlPath)) {
    problems.push(`URL path ${said}`)
  }
  problems.push(...pageTree.validateTree(root, { assetIds }).errors)
  return problems
}

// What is wrong with a page content envelope as the server returned it: the two format markers,
// the name and URL path, and the block tree (checked like any tree). Empty when it can be edited.
// review: opus: client page validation is convenience only; every rule is checked again by the server on save/preview/publish.
export function contentProblems(content, assetIds) {
  if (!isRecord(content)) {
    return ['The saved page content is not an object.']
  }
  const problems = []
  if (content.format !== 'strata.page') {
    problems.push('The saved content is not a strata.page document.')
  }
  if (content.formatVersion !== 1) {
    problems.push('The saved page content is not version 1.')
  }
  const tree = content.tree
  if (!isRecord(tree)) {
    problems.push('The saved page content has no block tree.')
    return problems
  }
  if (tree.format !== 'strata.blocks') {
    problems.push('The saved block tree is not a strata.blocks tree.')
  }
  if (tree.formatVersion !== 1) {
    problems.push('The saved block tree is not version 1.')
  }
  if (!isRecord(tree.root)) {
    problems.push('The saved block tree has no root block.')
    return problems
  }
  problems.push(...pageProblems({ name: content.name, urlPath: content.url_path, root: tree.root, assetIds }))
  return problems
}

// The page content a draft is saved with: the exact envelope the server's schema states.
export function buildPageContent({ name, urlPath, root }) {
  return {
    format: 'strata.page',
    formatVersion: 1,
    name,
    url_path: urlPath,
    tree: {
      format: 'strata.blocks',
      formatVersion: 1,
      root: JSON.parse(JSON.stringify(root)),
    },
  }
}
