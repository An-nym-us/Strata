<script>
// Studio's home for Settings administrators: the companies, their sites and each site's pages,
// with the forms that create a site for one company and a new page for a site. If the catalog
// refuses the request (403 for someone who is not an administrator) a clear notice and a way
// home are shown instead of the lists.
import { computed, onMounted, reactive, ref } from 'vue'
import { useRouter } from 'vue-router'

import { api } from '../server/api.js'
import { notify } from '../shared/store.js'
import { t } from '../shared/texts.js'
import { normalizeUrlPath, urlPathProblems } from './page.js'

const STATUS_TEXT = { draft: 'Draft', previewed: 'Previewed', published: 'Published' }

export default {
  name: 'StudioHome',
  setup() {
    const router = useRouter()
    const catalog = ref(null)
    const loading = ref(true)
    const problem = ref('')
    const forbidden = ref(false)
    const siteProblem = ref('')
    const pageProblem = ref('')
    const savingSite = ref(false)
    const savingPage = ref(false)
    const siteForm = reactive({ companyId: '', name: '', key: '' })
    const pageForm = reactive({ siteId: '', name: '', urlPath: '/', title: '' })
    const companies = computed(() => (catalog.value && catalog.value.companies) || [])
    const allSites = computed(() => (catalog.value && catalog.value.sites) || [])
    const sitesOf = (companyId) => allSites.value.filter((site) => site.company_id === companyId)
    const pagesOf = (site) => site.pages || []
    const pageLink = (page) => ({ name: 'studio-page', params: { pageId: page.id } })
    const statusText = (status) => t(STATUS_TEXT[status] || String(status))
    const load = async () => {
      loading.value = true
      try {
        catalog.value = await api.studioCatalog()
        forbidden.value = false
        problem.value = ''
        if (!siteForm.companyId && companies.value.length) {
          siteForm.companyId = companies.value[0].id
        }
        if (!pageForm.siteId && allSites.value.length) {
          pageForm.siteId = allSites.value[0].id
        }
      } catch (failure) {
        catalog.value = null
        forbidden.value = failure.status === 403
        problem.value = failure.message || String(failure)
        if (!forbidden.value) {
          notify(problem.value)
        }
      } finally {
        loading.value = false
      }
    }
    onMounted(load)
    const createSite = async () => {
      siteProblem.value = ''
      const name = siteForm.name.trim()
      const key = siteForm.key.trim().toLowerCase()
      if (!siteForm.companyId) {
        siteProblem.value = t('Choose a company for the site.')
        return
      }
      if (!name) {
        siteProblem.value = t('Give the site a name.')
        return
      }
      if (!key) {
        siteProblem.value = t('Give the site a key, such as "acme".')
        return
      }
      savingSite.value = true
      try {
        const created = await api.createStudioSite({ company_id: Number(siteForm.companyId), name, key })
        siteForm.name = ''
        siteForm.key = ''
        await load()
        if (created && created.id) {
          pageForm.siteId = created.id
        }
        notify(t('Site created.'), 'ok')
      } catch (failure) {
        siteProblem.value = failure.message || String(failure)
        notify(siteProblem.value)
      } finally {
        savingSite.value = false
      }
    }
    const createPage = async () => {
      pageProblem.value = ''
      if (!pageForm.siteId) {
        pageProblem.value = t('Choose a site for the page.')
        return
      }
      const name = pageForm.name.trim()
      const title = pageForm.title.trim()
      const urlPath = normalizeUrlPath(pageForm.urlPath)
      pageForm.urlPath = urlPath
      if (!name) {
        pageProblem.value = t('Give the page a name.')
        return
      }
      const pathProblems = urlPathProblems(urlPath)
      if (pathProblems.length) {
        pageProblem.value = `${t('URL path')} ${pathProblems.join(' ')}`
        return
      }
      if (!title) {
        pageProblem.value = t('Give the page a title.')
        return
      }
      savingPage.value = true
      try {
        const created = await api.createStudioChangeSet({ site_id: Number(pageForm.siteId), name, url_path: urlPath, title })
        notify(t('Page created.'), 'ok')
        if (created && created.page_id) {
          await router.push({ name: 'studio-page', params: { pageId: created.page_id } })
        } else {
          await load()
        }
      } catch (failure) {
        pageProblem.value = failure.message || String(failure)
        notify(pageProblem.value)
      } finally {
        savingPage.value = false
      }
    }
    return {
      catalog, loading, problem, forbidden, siteProblem, pageProblem, savingSite, savingPage, siteForm, pageForm,
      companies, allSites, sitesOf, pagesOf, pageLink, statusText, load, createSite, createPage, t,
    }
  },
}
</script>

<template>
<!-- review: opus: Settings-only home; non-administrator 403 must stay a clear notice, and site/page creation stays scoped to allowed companies. -->
<div class="studio-home">
  <header class="studio-home-head">
    <h1 class="title">{{ t('Studio') }}</h1>
    <p class="studio-lead">{{ t('The websites of your companies: their sites, pages and drafts.') }}</p>
  </header>

  <div v-if="forbidden" class="studio-notice" role="alert">
    <p class="studio-notice-title">{{ t('Studio is only for Settings administrators.') }}</p>
    <p v-if="problem" class="studio-problem">{{ problem }}</p>
    <router-link class="btn" :to="{ name: 'home' }">{{ t('Back to home') }}</router-link>
  </div>

  <div v-else-if="problem && !catalog" class="studio-notice" role="alert">
    <p class="studio-problem">{{ problem }}</p>
    <div class="studio-notice-actions">
      <button class="btn" type="button" @click="load">{{ t('Try again') }}</button>
      <router-link class="btn" :to="{ name: 'home' }">{{ t('Back to home') }}</router-link>
    </div>
  </div>

  <p v-else-if="loading && !catalog" class="studio-hint">{{ t('Cooking...') }}</p>

  <template v-else-if="catalog">
    <section class="studio-panel" aria-labelledby="studio-companies-title">
      <h2 id="studio-companies-title" class="studio-panel-title">{{ t('Companies and sites') }}</h2>
      <p v-if="!companies.length" class="studio-hint">{{ t('No companies are in this database yet.') }}</p>
      <div v-for="company in companies" :key="company.id" class="studio-company">
        <h3 class="studio-company-name">{{ company.name }}</h3>
        <p v-if="!sitesOf(company.id).length" class="studio-hint">{{ t('No sites for this company yet.') }}</p>
        <div v-for="site in sitesOf(company.id)" :key="site.id" class="studio-site">
          <div class="studio-site-head">
            <h4 class="studio-site-name">{{ site.name }}</h4>
            <span class="studio-site-key">{{ site.key }}</span>
          </div>
          <p v-if="!pagesOf(site).length" class="studio-hint">{{ t('No pages yet.') }}</p>
          <ul v-else class="studio-page-list">
            <li v-for="page in pagesOf(site)" :key="page.id" class="studio-page-row">
              <div class="studio-page-text">
                <router-link class="studio-page-link" :to="pageLink(page)">{{ page.name }}</router-link>
                <span class="studio-page-path">{{ page.url_path }}</span>
                <span class="studio-page-title">{{ page.title }}</span>
                <span class="studio-badge" :data-status="page.status">{{ statusText(page.status) }}</span>
              </div>
              <div class="studio-page-actions">
                <a v-if="page.public_url" class="btn" :href="page.public_url" target="_blank" rel="noopener">{{ t('Public page') }}</a>
                <a v-if="page.preview_url" class="btn" :href="page.preview_url" target="_blank" rel="noopener">{{ t('Preview') }}</a>
                <router-link class="btn primary" :to="pageLink(page)">{{ t('Edit page') }}</router-link>
              </div>
            </li>
          </ul>
        </div>
      </div>
    </section>

    <div class="studio-forms">
      <section class="studio-panel" aria-labelledby="studio-new-site-title">
        <h2 id="studio-new-site-title" class="studio-panel-title">{{ t('New site') }}</h2>
        <form class="studio-form" @submit.prevent="createSite">
          <label class="studio-field">
            <span>{{ t('Company') }}</span>
            <select v-model="siteForm.companyId" class="f-input" :disabled="savingSite">
              <option v-for="company in companies" :key="company.id" :value="company.id">{{ company.name }}</option>
            </select>
          </label>
          <label class="studio-field">
            <span>{{ t('Name') }}</span>
            <input v-model="siteForm.name" class="f-input" type="text" maxlength="120" :disabled="savingSite" required>
          </label>
          <label class="studio-field">
            <span>{{ t('Key') }}</span>
            <input v-model="siteForm.key" class="f-input" type="text" maxlength="40" placeholder="acme" :disabled="savingSite" required>
          </label>
          <p class="studio-hint">{{ t('The key is the short name the site is known by; the server checks its form.') }}</p>
          <p v-if="siteProblem" class="studio-problem" role="alert">{{ siteProblem }}</p>
          <button class="btn primary" type="submit" :disabled="savingSite">{{ savingSite ? t('Creating...') : t('Create site') }}</button>
        </form>
      </section>

      <section class="studio-panel" aria-labelledby="studio-new-page-title">
        <h2 id="studio-new-page-title" class="studio-panel-title">{{ t('New page') }}</h2>
        <form class="studio-form" @submit.prevent="createPage">
          <label class="studio-field">
            <span>{{ t('Site') }}</span>
            <select v-model="pageForm.siteId" class="f-input" :disabled="savingPage || !allSites.length">
              <option v-for="site in allSites" :key="site.id" :value="site.id">{{ site.name }} — {{ site.key }}</option>
            </select>
          </label>
          <label class="studio-field">
            <span>{{ t('Name') }}</span>
            <input v-model="pageForm.name" class="f-input" type="text" maxlength="120" :disabled="savingPage" required>
          </label>
          <label class="studio-field">
            <span>{{ t('URL path') }}</span>
            <input v-model="pageForm.urlPath" class="f-input" type="text" maxlength="120" placeholder="/about" :disabled="savingPage" required>
          </label>
          <label class="studio-field">
            <span>{{ t('Title') }}</span>
            <input v-model="pageForm.title" class="f-input" type="text" maxlength="200" :disabled="savingPage" required>
          </label>
          <p v-if="pageProblem" class="studio-problem" role="alert">{{ pageProblem }}</p>
          <button class="btn primary" type="submit" :disabled="savingPage || !allSites.length">{{ savingPage ? t('Creating...') : t('Create page') }}</button>
        </form>
      </section>
    </div>
  </template>
</div>
</template>
