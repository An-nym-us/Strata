// The website page editor's state and commands: loading the page and its change set, editing the
// name, URL path, title and block tree, saving, previewing, publishing, history and rollback, and
// the drag adapter's drop handler. PageEditor.vue is only the screen around it.
import { computed, nextTick, onMounted, ref, watch } from 'vue'
import { useRoute } from 'vue-router'

import { api } from '../server/api.js'
import { notify } from '../shared/store.js'
import { t } from '../shared/texts.js'
import { useTree } from '../studio/useTree.js'
import { blockLabel, WEBSITE_BLOCKS } from './blocks.js'
import { buildPageContent, contentProblems, normalizeUrlPath, pageProblems } from './page.js'
import { pageReorder, pageTree } from './pageTree.js'

const STATE_TEXT = { draft: 'Draft', previewed: 'Previewed', published: 'Published' }

// review: opus: stale-draft conflicts, preview-before-publish, rollback refresh and dirty-state handling are the main client races here.
export function usePageEditor() {
  const route = useRoute()
  const pageId = computed(() => {
    const number = Number(route.params.pageId)
    return Number.isInteger(number) && number > 0 ? number : 0
  })
  const { root, canUndo, canRedo, commit, undo: undoTree, redo: redoTree, reset: resetTree } = useTree(null)
  const catalog = ref(null)
  const changeSet = ref(null)
  const pageSummary = ref(null)
  const loading = ref(true)
  const problem = ref('')
  const forbidden = ref(false)
  const actionProblem = ref('')
  const modelProblem = ref([])
  const conflict = ref(false)
  const conflictMessage = ref('')
  const busy = ref('')
  const loadedModel = ref(false)
  const name = ref('')
  const urlPath = ref('/')
  const savedSignature = ref('')
  const selectedId = ref('')
  const announcement = ref('')
  const syncToken = ref(0)
  const historyKey = ref(0)
  let announceToken = 0
  let dragSession = null

  const findPage = (list, id) => {
    for (const site of (list && list.sites) || []) {
      const found = (site.pages || []).find((page) => page.id === id)
      if (found) {
        return found
      }
    }
    return null
  }
  const editing = computed(() => Boolean(changeSet.value && loadedModel.value && changeSet.value.state !== 'published'))
  const published = computed(() => {
    if (editing.value) {
      return null
    }
    const cs = changeSet.value
    if (cs) {
      if (cs.state !== 'published') {
        return null
      }
      return { id: cs.page_id, name: cs.page_name, url_path: cs.url_path, title: cs.title, public_url: cs.public_url, status: 'published', site_id: cs.site_id }
    }
    return pageSummary.value || null
  })
  const pageSite = computed(() => ((catalog.value && catalog.value.sites) || []).find((site) => (site.pages || []).some((page) => page.id === pageId.value)) || null)
  const siteId = computed(() => {
    if (changeSet.value) {
      return changeSet.value.site_id
    }
    return (pageSite.value && pageSite.value.id) || (published.value && published.value.site_id) || 0
  })
  const siteName = computed(() => {
    if (changeSet.value && changeSet.value.site_name) {
      return changeSet.value.site_name
    }
    return pageSite.value ? pageSite.value.name : ''
  })
  const assets = computed(() => (((catalog.value && catalog.value.assets) || []).filter((asset) => asset.site_id === siteId.value)))
  const assetMap = computed(() => new Map(assets.value.map((asset) => [asset.attachment_id, asset])))
  const assetIds = computed(() => assets.value.map((asset) => asset.attachment_id))
  const state = computed(() => (changeSet.value && changeSet.value.state) || pageSummary.value && pageSummary.value.status || 'draft')
  const stateText = computed(() => t(STATE_TEXT[state.value] || String(state.value)))

  const signature = () => JSON.stringify(buildPageContent({ name: name.value, urlPath: urlPath.value, root: root.value }))
  const dirty = computed(() => editing.value && signature() !== savedSignature.value)
  const validation = computed(() => (editing.value ? pageProblems({ name: name.value, urlPath: urlPath.value, root: root.value, assetIds: assetIds.value }) : []))
  const canPublish = computed(() => Boolean(editing.value && changeSet.value && changeSet.value.can_publish === true && !dirty.value && !busy.value))
  const publishHint = computed(() => {
    if (!editing.value) {
      return ''
    }
    if (dirty.value) {
      return t('Preview the current draft before publishing: unsaved changes must be saved and previewed first.')
    }
    if (!changeSet.value || changeSet.value.can_publish !== true) {
      return t('Preview the draft to make it publishable.')
    }
    return ''
  })
  const previewUrl = computed(() => (changeSet.value && changeSet.value.preview_url) || '')
  const previewIsStale = computed(() => Boolean(previewUrl.value) && (dirty.value || state.value === 'draft'))
  const publicUrl = computed(() => (changeSet.value && changeSet.value.public_url) || (published.value && published.value.public_url) || '')
  const absoluteUrl = (path) => {
    if (!path) {
      return ''
    }
    try {
      return new URL(path, window.location.origin).href
    } catch {
      return path
    }
  }
  const absolutePreviewUrl = computed(() => absoluteUrl(previewUrl.value))
  const blockMap = computed(() => pageTree.indexBlocks(root.value))
  const selectedBlock = computed(() => pageTree.findBlock(root.value, selectedId.value))
  const target = computed(() => {
    const block = selectedBlock.value
    if (!block) {
      return root.value
    }
    const definition = WEBSITE_BLOCKS[block.type]
    return definition && (definition.slots || []).length ? block : root.value
  })
  const targetLabel = computed(() => {
    if (!target.value) {
      return ''
    }
    return target.value.id === (root.value && root.value.id) ? t('the page body') : t('the {0}', blockLabel(target.value.type).toLowerCase())
  })
  const addableTypes = computed(() => {
    const definition = target.value && WEBSITE_BLOCKS[target.value.type]
    return (definition && definition.children && definition.children.body) || []
  })

  const announce = (text) => {
    announceToken += 1
    const mine = announceToken
    announcement.value = ''
    nextTick(() => {
      if (mine === announceToken) {
        announcement.value = text
      }
    })
  }
  const showProblem = (failure) => {
    const message = failure && failure.message ? failure.message : String(failure)
    actionProblem.value = message
    announce(message)
    notify(message)
    return message
  }
  const commitTree = (next) => {
    const done = commit(next)
    if (done) {
      actionProblem.value = ''
    }
    return done
  }

  // Takes a change set as the screen's state: a draft (or previewed) change set opens the editor
  // with its content; a published one leaves the published page panel and its Edit page action.
  const applyChangeSet = (cs) => {
    changeSet.value = cs
    actionProblem.value = ''
    conflict.value = false
    conflictMessage.value = ''
    modelProblem.value = []
    if (!cs || cs.state === 'published') {
      loadedModel.value = false
      resetTree(null)
      savedSignature.value = ''
      selectedId.value = ''
      return
    }
    name.value = cs.content && typeof cs.content.name === 'string' ? cs.content.name : cs.page_name || ''
    urlPath.value = cs.content && typeof cs.content.url_path === 'string' ? cs.content.url_path : cs.url_path || '/'
    const problems = contentProblems(cs.content, assetIds.value)
    if (problems.length) {
      modelProblem.value = problems
      loadedModel.value = false
      resetTree(null)
      savedSignature.value = ''
      return
    }
    resetTree(cs.content.tree.root)
    savedSignature.value = signature()
    loadedModel.value = true
    selectedId.value = cs.content.tree.root.id
  }

  const load = async (quiet = false) => {
    if (!pageId.value) {
      loading.value = false
      problem.value = t('This page was not found in the Studio catalog.')
      return
    }
    if (!quiet) {
      loading.value = true
    }
    try {
      const foundCatalog = await api.studioCatalog()
      catalog.value = foundCatalog
      forbidden.value = false
      const page = findPage(foundCatalog, pageId.value)
      if (!page) {
        problem.value = t('This page was not found in the Studio catalog.')
        pageSummary.value = null
        changeSet.value = null
        loadedModel.value = false
        resetTree(null)
        return
      }
      pageSummary.value = page
      problem.value = ''
      let cs = null
      if (page.change_set_id !== null && page.change_set_id !== undefined) {
        cs = await api.studioChangeSet(page.change_set_id)
      }
      if (cs) {
        applyChangeSet(cs)
      } else {
        changeSet.value = null
        loadedModel.value = false
        modelProblem.value = []
        resetTree(null)
        savedSignature.value = ''
        selectedId.value = ''
        conflict.value = false
        actionProblem.value = ''
      }
    } catch (failure) {
      const message = failure.message || String(failure)
      if (quiet) {
        actionProblem.value = message
        notify(message)
        return
      }
      problem.value = message
      forbidden.value = failure.status === 403
      changeSet.value = null
      pageSummary.value = null
      loadedModel.value = false
      resetTree(null)
      if (!forbidden.value) {
        notify(message)
      }
    } finally {
      if (!quiet) {
        loading.value = false
      }
    }
  }

  // After publishing or rolling back: the same page may now have another change set (or none).
  const reloadState = async () => {
    await load(true)
    historyKey.value += 1
  }

  const saveDraft = async () => {
    if (!editing.value || busy.value) {
      return false
    }
    urlPath.value = normalizeUrlPath(urlPath.value)
    name.value = name.value.trim()
    const problems = validation.value
    if (problems.length) {
      actionProblem.value = problems[0]
      announce(t('Not saved: {0}', problems[0]))
      notify(problems[0])
      return false
    }
    const content = buildPageContent({ name: name.value, urlPath: urlPath.value, root: root.value })
    const sentSignature = JSON.stringify(content)
    busy.value = 'save'
    actionProblem.value = ''
    try {
      const saved = await api.saveStudioChangeSet(changeSet.value.id, { expected_digest: changeSet.value.digest, content })
      changeSet.value = { ...changeSet.value, ...saved }
      savedSignature.value = sentSignature
      conflict.value = false
      conflictMessage.value = ''
      announce(t('Draft saved.'))
      notify(t('Draft saved.'), 'ok')
      return true
    } catch (failure) {
      if (failure.status === 409) {
        conflict.value = true
        conflictMessage.value = failure.message || String(failure)
        actionProblem.value = conflictMessage.value
        announce(conflictMessage.value)
        notify(conflictMessage.value)
      } else {
        showProblem(failure)
      }
      return false
    } finally {
      busy.value = ''
    }
  }

  const preview = async () => {
    if (!editing.value || busy.value) {
      return
    }
    if (dirty.value) {
      const saved = await saveDraft()
      if (!saved) {
        return
      }
    }
    busy.value = 'preview'
    actionProblem.value = ''
    const beforeDigest = changeSet.value.digest
    try {
      const got = await api.previewStudioChangeSet(changeSet.value.id)
      // The preview is of the draft the server has now. If another session saved in the meantime
      // it is not the draft this screen holds, so that screen is loaded again instead of lying.
      if (got && got.digest && beforeDigest && got.digest !== beforeDigest) {
        const text = t('The draft changed elsewhere while previewing, so the latest draft was loaded.')
        notify(text)
        await load(true)
        actionProblem.value = text
        announce(text)
        return
      }
      changeSet.value = { ...changeSet.value, ...got }
      announce(t('Preview is ready.'))
      notify(t('Preview is ready.'), 'ok')
    } catch (failure) {
      showProblem(failure)
    } finally {
      busy.value = ''
    }
  }

  const publish = async () => {
    if (!editing.value || busy.value || !canPublish.value) {
      return
    }
    busy.value = 'publish'
    actionProblem.value = ''
    try {
      const got = await api.publishStudioChangeSet(changeSet.value.id, { expected_digest: changeSet.value.digest })
      changeSet.value = { ...changeSet.value, ...got }
      loadedModel.value = false
      resetTree(null)
      selectedId.value = ''
      savedSignature.value = ''
      dragSession = null
      announce(t('Published.'))
      notify(t('Published.'), 'ok')
      await reloadState()
    } catch (failure) {
      showProblem(failure)
    } finally {
      busy.value = ''
    }
  }

  const startDraft = async () => {
    if (busy.value) {
      return
    }
    busy.value = 'draft'
    actionProblem.value = ''
    try {
      const cs = await api.createStudioChangeSet({ page_id: pageId.value })
      applyChangeSet(cs)
      announce(t('A new draft is open.'))
      notify(t('A new draft is open.'), 'ok')
      await load(true)
    } catch (failure) {
      showProblem(failure)
    } finally {
      busy.value = ''
    }
  }

  const reloadDraft = async () => {
    if (busy.value) {
      return
    }
    conflict.value = false
    conflictMessage.value = ''
    await load(true)
    if (!actionProblem.value && !problem.value) {
      announce(t('The latest draft was loaded.'))
    }
  }

  const rolledBack = async (result) => {
    announce(t('Rolled back to revision {0}.', result.number))
    await reloadState()
  }

  const copyPreviewUrl = async () => {
    const address = absolutePreviewUrl.value
    if (!address) {
      return
    }
    try {
      if (!navigator.clipboard || typeof navigator.clipboard.writeText !== 'function') {
        throw new Error('clipboard')
      }
      await navigator.clipboard.writeText(address)
      announce(t('Preview link copied.'))
      notify(t('Preview link copied.'), 'ok')
    } catch {
      actionProblem.value = t('The preview link could not be copied. Select the address and copy it by hand.')
      announce(actionProblem.value)
    }
  }

  const selectBlock = (id) => {
    selectedId.value = id
  }
  const normalizePath = () => {
    urlPath.value = normalizeUrlPath(urlPath.value)
  }
  const changeProps = (id, changes) => {
    if (!editing.value || busy.value) {
      return
    }
    try {
      commitTree(pageTree.updateBlockProps(root.value, id, changes))
    } catch (failure) {
      showProblem(failure)
    }
  }
  const setTitle = (event) => {
    if (root.value) {
      changeProps(root.value.id, { title: event.target.value })
    }
  }
  const restoreFocus = (id, preferred) => {
    if (typeof document === 'undefined') {
      return
    }
    const keys = preferred === 'up' ? ['up', 'down', 'select', 'delete'] : preferred === 'down' ? ['down', 'up', 'select', 'delete'] : ['select', 'up', 'down', 'delete']
    for (const key of keys) {
      const found = document.querySelector(`[data-sb-focus="${id}:${key}"]`)
      if (found && !found.disabled) {
        found.focus()
        return
      }
    }
    const add = document.querySelector('.studio-add-button:not(:disabled)')
    if (add) {
      add.focus()
    }
  }
  const moveBy = ({ id, by }) => {
    if (!editing.value || busy.value) {
      return
    }
    const block = pageTree.findBlock(root.value, id)
    const label = block ? blockLabel(block.type) : ''
    try {
      const next = pageTree.moveBlockBy(root.value, id, by)
      if (next === root.value) {
        return
      }
      commitTree(next)
      selectedId.value = id
      announce(t('Moved {0} {1}.', label, by < 0 ? t('up') : t('down')))
      nextTick(() => restoreFocus(id, by < 0 ? 'up' : 'down'))
    } catch (failure) {
      showProblem(failure)
    }
  }
  const removeById = (id) => {
    if (!editing.value || busy.value || !root.value || id === root.value.id) {
      return
    }
    const order = pageTree.blocksInOrder(root.value)
    const at = order.findIndex((block) => block.id === id)
    const block = at >= 0 ? order[at] : null
    if (!block) {
      return
    }
    const label = blockLabel(block.type)
    const neighbour = order.slice(at + 1).find((one) => !pageTree.contains(block, one.id)) || order.slice(0, at).reverse().find((one) => !pageTree.contains(block, one.id)) || null
    try {
      commitTree(pageTree.removeBlock(root.value, id))
      if (selectedId.value === id || !pageTree.findBlock(root.value, selectedId.value)) {
        selectedId.value = root.value.id
      }
      announce(t('Deleted {0}.', label))
      nextTick(() => (neighbour ? restoreFocus(neighbour.id, 'select') : restoreFocus(root.value.id, 'select')))
    } catch (failure) {
      showProblem(failure)
    }
  }
  const restorePaletteFocus = (type) => {
    if (typeof document === 'undefined') {
      return
    }
    const same = document.querySelector(`[data-add-type="${type}"]`)
    if (same && !same.disabled) {
      same.focus()
      return
    }
    const first = document.querySelector('.studio-add-button:not(:disabled)')
    if (first) {
      first.focus()
    }
  }
  const addBlock = (type) => {
    if (!editing.value || busy.value || !target.value) {
      return
    }
    try {
      const block = pageTree.createBlock(type)
      const next = pageTree.insertBlock(root.value, target.value.id, 'body', block)
      commitTree(next)
      selectedId.value = block.id
      announce(t('Added {0}.', blockLabel(type)))
      nextTick(() => restorePaletteFocus(type))
    } catch (failure) {
      showProblem(failure)
    }
  }
  const assetLinked = (asset) => {
    if (!asset) {
      return
    }
    const current = (catalog.value && catalog.value.assets) || []
    if (!current.some((one) => one.attachment_id === asset.attachment_id)) {
      catalog.value = { ...catalog.value, assets: [...current, asset] }
    }
    announce(t('Image added to the site.'))
  }
  const undo = () => {
    if (!editing.value || busy.value) {
      return
    }
    if (undoTree()) {
      actionProblem.value = ''
      syncToken.value += 1
      announce(t('Undid the last change.'))
    }
  }
  const redo = () => {
    if (!editing.value || busy.value) {
      return
    }
    if (redoTree()) {
      actionProblem.value = ''
      syncToken.value += 1
      announce(t('Redid the last change.'))
    }
  }

  // Drag and drop: Sortable only changed local lists. The adapter checks the before and proposed
  // ids against the tree, then the ordinary moveBlockTo command applies the move (or the drop is
  // refused and every local list is rebuilt from the tree).
  const onDragStart = (info) => {
    dragSession = editing.value && !busy.value && info && info.blockId
      ? { blockId: info.blockId, parentId: info.parentId, slot: info.slot, beforeIds: info.ids.slice(), added: null }
      : null
  }
  const onDragAdd = (info) => {
    if (dragSession) {
      dragSession.added = { parentId: info.parentId, slot: info.slot, ids: info.ids.slice() }
    }
  }
  const onDragEnd = (info) => {
    const session = dragSession
    dragSession = null
    if (!session || !editing.value) {
      return
    }
    const tree = root.value
    const destination = session.added || { parentId: info.parentId, slot: info.slot, ids: info.ids.slice() }
    const sameSlot = destination.parentId === session.parentId && destination.slot === session.slot
    const plan = sameSlot
      ? pageReorder.planReorder(tree, session.parentId, session.slot, session.beforeIds, destination.ids)
      : pageReorder.planDrop(tree, { blockId: session.blockId, fromParentId: session.parentId, fromSlot: session.slot, fromIds: session.beforeIds, toParentId: destination.parentId, toSlot: destination.slot, toIds: destination.ids })
    if (plan.ok && plan.move) {
      try {
        const next = pageTree.moveBlockTo(tree, plan.move.id, plan.move.parentId, plan.move.slot, plan.move.index)
        if (commitTree(next)) {
          selectedId.value = plan.move.id
          const moved = pageTree.findBlock(next, plan.move.id)
          announce(t('Moved {0}.', moved ? blockLabel(moved.type) : ''))
        }
      } catch (failure) {
        showProblem(failure)
      }
    } else if (!plan.ok) {
      actionProblem.value = plan.reason
      announce(plan.reason)
      notify(plan.reason, 'warning')
    }
    // Every local list is rebuilt from the tree, so a refused drop never stays on screen.
    syncToken.value += 1
  }

  watch(root, (next) => {
    if (!next) {
      selectedId.value = ''
      return
    }
    if (!selectedId.value || !pageTree.findBlock(next, selectedId.value)) {
      selectedId.value = next.id
    }
  })
  watch(pageId, () => {
    changeSet.value = null
    pageSummary.value = null
    catalog.value = null
    loadedModel.value = false
    modelProblem.value = []
    problem.value = ''
    forbidden.value = false
    actionProblem.value = ''
    conflict.value = false
    conflictMessage.value = ''
    selectedId.value = ''
    resetTree(null)
    savedSignature.value = ''
    load()
  })
  onMounted(() => load())

  return {
    pageId, root, canUndo, canRedo, catalog, changeSet, pageSummary, loading, problem, forbidden, actionProblem, modelProblem,
    conflict, conflictMessage, busy, editing, published, siteId, siteName, assets, assetMap, state, stateText, dirty, validation,
    canPublish, publishHint, previewUrl, previewIsStale, publicUrl, absolutePreviewUrl, blockMap, selectedBlock, targetLabel, addableTypes,
    name, urlPath, selectedId, announcement, syncToken, historyKey,
    absoluteUrl, saveDraft, preview, publish, startDraft, reloadDraft, rolledBack, copyPreviewUrl, selectBlock, normalizePath,
    changeProps, setTitle, moveBy, removeById, addBlock, assetLinked, undo, redo, onDragStart, onDragAdd, onDragEnd, blockLabel, t,
  }
}
