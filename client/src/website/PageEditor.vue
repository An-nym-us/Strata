<script>
// The website page editor screen: its template and the three panels it lays out (the block canvas,
// the block inspector and the history). The state and commands behind them are in usePageEditor.js.
import { usePageEditor } from './usePageEditor.js'
import BlockCanvas from './BlockCanvas.vue'
import BlockInspector from './BlockInspector.vue'
import StudioHistory from './StudioHistory.vue'

export default {
  name: 'PageEditor',
  components: { BlockCanvas, BlockInspector, StudioHistory },
  setup() {
    return usePageEditor()
  },
}
</script>

<template>
<!-- review: opus: save, preview, publish and rollback controls must reflect server can_publish/conflict state and announce changes. -->
<div class="studio-editor">
  <header class="studio-editor-head">
    <div class="studio-editor-crumbs">
      <router-link class="crumb" :to="{ name: 'studio' }">{{ t('Studio') }}</router-link>
      <template v-if="siteName"><span class="crumb-sep">/</span><span class="studio-editor-site">{{ siteName }}</span></template>
    </div>
    <div class="studio-editor-title-row">
      <h1 class="title">{{ editing ? (name || t('Untitled page')) : (published ? published.name : t('Page')) }}</h1>
      <span v-if="editing" class="studio-badge" :data-status="state">{{ stateText }}</span>
      <span v-if="editing && dirty" class="studio-unsaved">{{ t('Unsaved changes') }}</span>
    </div>
  </header>
  <p class="studio-status" role="status" aria-live="polite">{{ announcement }}</p>

  <div v-if="forbidden" class="studio-notice" role="alert">
    <p class="studio-notice-title">{{ t('Studio is only for Settings administrators.') }}</p>
    <p v-if="problem" class="studio-problem">{{ problem }}</p>
    <router-link class="btn" :to="{ name: 'home' }">{{ t('Back to home') }}</router-link>
  </div>

  <div v-else-if="!editing && modelProblem.length" class="studio-notice" role="alert">
    <p class="studio-notice-title">{{ t('This draft cannot be edited here.') }}</p>
    <p class="studio-problem">{{ modelProblem.join(' ') }}</p>
    <router-link class="btn" :to="{ name: 'studio' }">{{ t('Back to Studio') }}</router-link>
  </div>

  <div v-else-if="!editing && !published && problem" class="studio-notice" role="alert">
    <p class="studio-notice-title">{{ problem }}</p>
    <div class="studio-notice-actions">
      <button v-if="problem !== t('This page was not found in the Studio catalog.')" class="btn" type="button" @click="load()">{{ t('Try again') }}</button>
      <router-link class="btn" :to="{ name: 'studio' }">{{ t('Back to Studio') }}</router-link>
    </div>
  </div>

  <p v-else-if="loading && !catalog && !editing && !published" class="studio-hint">{{ t('Cooking...') }}</p>

  <section v-else-if="published && !editing" class="studio-panel studio-published" aria-labelledby="studio-published-title">
    <h2 id="studio-published-title" class="studio-panel-title">{{ published.status === 'published' ? t('This page is published') : t('This page has no open draft') }}</h2>
    <p class="studio-lead">{{ published.title }} <span class="studio-page-path">{{ published.url_path }}</span></p>
    <p v-if="published.public_url" class="studio-public"><span>{{ t('Public address') }}</span> <a :href="published.public_url" target="_blank" rel="noopener">{{ absoluteUrl(published.public_url) }}</a></p>
    <p v-else class="studio-hint">{{ t('This page has no public address yet.') }}</p>
    <p class="studio-hint">{{ t('A published page is edited in a new draft; the live page stays as it is until that draft is published.') }}</p>
    <p v-if="actionProblem" class="studio-problem" role="alert">{{ actionProblem }}</p>
    <div class="studio-actions">
      <button class="btn primary" type="button" :disabled="Boolean(busy)" @click="startDraft">{{ busy === 'draft' ? t('Opening a draft...') : t('Edit page') }}</button>
    </div>
    <StudioHistory :page-id="pageId" :refresh="historyKey" :busy="Boolean(busy)" :dirty="false" @rolled-back="rolledBack"></StudioHistory>
  </section>

  <template v-else-if="editing">
    <div class="studio-actions" role="toolbar" :aria-label="t('Page actions')">
      <button class="btn" type="button" :disabled="Boolean(busy) || !canUndo" :title="t('Undo the last block change')" :aria-label="t('Undo the last block change')" @click="undo">{{ t('Undo') }}</button>
      <button class="btn" type="button" :disabled="Boolean(busy) || !canRedo" :title="t('Redo the last block change')" :aria-label="t('Redo the last block change')" @click="redo">{{ t('Redo') }}</button>
      <span class="studio-actions-space"></span>
      <button class="btn" type="button" :disabled="Boolean(busy)" @click="saveDraft">{{ busy === 'save' ? t('Saving...') : t('Save draft') }}</button>
      <button class="btn" type="button" :disabled="Boolean(busy)" :title="t('Save the draft if needed, then preview the exact current draft')" @click="preview">{{ busy === 'preview' ? t('Preparing preview...') : t('Preview') }}</button>
      <button class="btn primary" type="button" :disabled="Boolean(busy) || !canPublish" :title="publishHint || t('Publish the previewed draft')" @click="publish">{{ busy === 'publish' ? t('Publishing...') : t('Publish') }}</button>
    </div>
    <p v-if="publishHint" class="studio-hint studio-publish-hint">{{ publishHint }}</p>
    <div v-if="conflict" class="studio-problem studio-conflict" role="alert">
      <span>{{ t('This draft changed elsewhere, so it was not saved: {0}', conflictMessage) }}</span>
      <button class="btn" type="button" :disabled="Boolean(busy)" @click="reloadDraft">{{ t('Reload the latest draft') }}</button>
    </div>
    <p v-else-if="actionProblem" class="studio-problem" role="alert">{{ actionProblem }}</p>
    <p v-if="validation.length && !actionProblem" class="studio-problem studio-validation" role="status">{{ t('Fix this before saving:') }} {{ validation.join(' ') }}</p>
    <div class="studio-editor-grid">
      <div class="studio-editor-main">
        <section class="studio-panel" aria-labelledby="studio-page-fields-title">
          <h2 id="studio-page-fields-title" class="studio-panel-title">{{ t('Page') }}</h2>
          <div class="studio-field-row">
            <label class="studio-field">
              <span>{{ t('Name') }}</span>
              <input v-model="name" class="f-input" type="text" maxlength="120" :disabled="Boolean(busy)" :aria-label="t('Page name')">
            </label>
            <label class="studio-field">
              <span>{{ t('URL path') }}</span>
              <input v-model="urlPath" class="f-input" type="text" maxlength="120" placeholder="/about" :disabled="Boolean(busy)" :aria-label="t('URL path')" @blur="normalizePath">
            </label>
          </div>
          <p class="studio-hint">{{ t('The URL path is stored in lowercase, begins with "/" and has no trailing "/" unless it is the home page "/".') }}</p>
          <label class="studio-field">
            <span>{{ t('Page title') }}</span>
            <input :value="root.props.title" class="f-input" type="text" maxlength="200" :disabled="Boolean(busy)" :aria-label="t('Page title')" @input="setTitle">
          </label>
        </section>

        <section class="studio-panel studio-canvas-panel" aria-labelledby="studio-blocks-title">
          <div class="studio-canvas-head">
            <h2 id="studio-blocks-title" class="studio-panel-title">{{ t('Blocks') }}</h2>
            <p class="studio-hint">{{ t('Select a block to edit it, or drag its handle to move it. The Up, Down and Delete buttons always work without dragging.') }}</p>
          </div>
          <BlockCanvas :block="root" :index="blockMap" :selected-id="selectedId" :busy="Boolean(busy)" :sync-token="syncToken" :site-id="siteId" :asset-map="assetMap" @select="selectBlock" @move="moveBy" @remove="removeById" @drag-start="onDragStart" @drag-add="onDragAdd" @drag-end="onDragEnd"></BlockCanvas>
        </section>
      </div>

      <aside class="studio-editor-side">
        <section class="studio-panel" aria-labelledby="studio-add-title">
          <h2 id="studio-add-title" class="studio-panel-title">{{ t('Add a block') }}</h2>
          <p class="studio-hint">{{ t('New blocks go into {0}. Select a section or card to add inside it.', targetLabel) }}</p>
          <div class="studio-add-row">
            <button v-for="type in addableTypes" :key="type" class="btn studio-add-button" type="button" :data-add-type="type" :disabled="Boolean(busy)" :aria-label="t('Add {0}', blockLabel(type))" @click="addBlock(type)">{{ t('Add {0}', blockLabel(type)) }}</button>
          </div>
        </section>

        <section class="studio-panel" aria-labelledby="studio-inspect-title">
          <h2 id="studio-inspect-title" class="studio-panel-title">{{ t('Block settings') }}</h2>
          <BlockInspector :block="selectedBlock" :assets="assets" :site-id="siteId" :busy="Boolean(busy)" @change="changeProps" @linked="assetLinked"></BlockInspector>
        </section>

        <section class="studio-panel studio-preview-panel" aria-labelledby="studio-preview-title">
          <h2 id="studio-preview-title" class="studio-panel-title">{{ t('Preview') }}</h2>
          <template v-if="previewUrl">
            <p class="studio-hint">{{ previewIsStale ? t('This is the preview of the last previewed draft; choose Preview again to show the current draft.') : t('This preview is of the exact current draft.') }}</p>
            <p class="studio-preview-link"><a :href="previewUrl" target="_blank" rel="noopener">{{ t('Open the preview in a new tab') }}</a></p>
            <div class="studio-copy-row">
              <label class="studio-field studio-copy-field">
                <span>{{ t('Preview address (for another signed-in account)') }}</span>
                <input class="f-input" type="text" readonly :value="absolutePreviewUrl" :aria-label="t('Preview address')" @focus="$event.target.select()">
              </label>
              <button class="btn" type="button" @click="copyPreviewUrl">{{ t('Copy preview URL') }}</button>
            </div>
            <iframe class="studio-preview-frame" :src="previewUrl" :title="t('Preview of the draft')"></iframe>
          </template>
          <p v-else class="studio-hint">{{ t('No preview yet. Choose Preview to save the draft if needed and prepare it.') }}</p>
          <p v-if="publicUrl" class="studio-public"><span>{{ t('Public address') }}</span> <a :href="publicUrl" target="_blank" rel="noopener">{{ absoluteUrl(publicUrl) }}</a></p>
          <p v-else class="studio-hint">{{ t('Not published yet.') }}</p>
        </section>

        <StudioHistory :page-id="pageId" :refresh="historyKey" :busy="Boolean(busy)" :dirty="dirty" :locked="true" @rolled-back="rolledBack"></StudioHistory>
      </aside>
    </div>
  </template>
</div>
</template>
