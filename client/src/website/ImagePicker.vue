<script>
// Picks an image for a block from the site's assets, or uploads a new one through the existing
// /api/files flow and links it to the site with linkStudioAsset. The picked asset is reported to
// the inspector; the page editor adds a linked asset to its list of site assets.
import { computed, reactive, ref } from 'vue'

import { api } from '../server/api.js'
import { sendFile } from '../files/files.js'
import { notify } from '../shared/store.js'
import { t } from '../shared/texts.js'
import { assetImageUrl } from './blocks.js'

export default {
  name: 'ImagePicker',
  props: {
    siteId: { type: Number, required: true },
    assets: { type: Array, default: () => [] },
    modelValue: { type: Object, default: null },
    disabled: { type: Boolean, default: false },
  },
  emits: ['pick', 'linked'],
  setup(props, { emit }) {
    const problem = ref('')
    // The same object is the job sendFile reports progress into: sent, waiting and stopped are its fields.
    const job = reactive({ name: '', size: 0, sent: 0, waiting: false, stopped: false, going: false })
    const currentId = computed(() => (props.modelValue && props.modelValue.attachment_id) || 0)
    const percent = computed(() => (job.size ? Math.round((job.sent / job.size) * 100) : 0))
    const pick = (asset) => {
      if (props.disabled || job.going) {
        return
      }
      problem.value = ''
      emit('pick', asset)
    }
    const upload = async (event) => {
      const input = event.target
      const file = input.files && input.files[0]
      if (!file || job.going || props.disabled) {
        return
      }
      if (file.type && !file.type.startsWith('image/')) {
        problem.value = t('Choose an image file.')
        input.value = ''
        return
      }
      problem.value = ''
      job.name = file.name
      job.size = file.size
      job.sent = 0
      job.waiting = false
      job.stopped = false
      job.going = true
      try {
        const known = await sendFile(file, job)
        const linked = await api.linkStudioAsset(props.siteId, { attachment_id: known.id, name: known.name || file.name, alt: '' })
        emit('linked', linked)
        emit('pick', linked)
      } catch (failure) {
        problem.value = failure.message || String(failure)
        notify(problem.value)
      } finally {
        job.going = false
        input.value = ''
      }
    }
    return { problem, job, currentId, percent, pick, upload, assetImageUrl, t }
  },
}
</script>

<template>
<!-- review: opus: upload uses the existing file endpoints then linkStudioAsset; the picker must only emit server-returned site assets. -->
<div class="wb-images">
  <p v-if="!assets.length" class="wb-images-empty">{{ t('No images for this site yet. Upload one to use it here.') }}</p>
  <div v-else class="wb-image-grid" role="group" :aria-label="t('Site images')">
    <button v-for="asset in assets" :key="asset.attachment_id" type="button" class="wb-image-choice" :class="{ 'is-current': asset.attachment_id === currentId }" :aria-pressed="asset.attachment_id === currentId" :aria-label="t('Use image {0}', asset.name)" :disabled="disabled || job.going" @click="pick(asset)">
      <img class="wb-image-thumb" :src="asset.url || assetImageUrl(siteId, asset.attachment_id)" :alt="asset.alt || asset.name" loading="lazy">
      <span class="wb-image-name">{{ asset.name }}</span>
    </button>
  </div>
  <label class="wb-upload">
    <span>{{ job.going ? t('Uploading...') : t('Upload an image') }}</span>
    <input class="wb-upload-input" type="file" accept="image/*" :disabled="disabled || job.going" :aria-label="t('Upload an image')" @change="upload">
  </label>
  <p v-if="job.going" class="wb-upload-status" role="status">{{ t('Uploading {0} ({1}%)', job.name, percent) }}</p>
  <p v-if="problem" class="wb-problem" role="alert">{{ problem }}</p>
</div>
</template>
