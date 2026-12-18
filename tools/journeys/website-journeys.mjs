// Studio's first website page, done once through the browser as a Settings administrator:
// create a site and page, add a heading, save, preview, publish, edit, preview and publish again,
// then roll back to the first revision. The server tests cover the hostile inputs and the second
// account's preview; this walk proves the real screen reaches that lifecycle.
export async function makeWebsitePage({ page, until }) {
  const fill = (selector, at, text) =>
    page.run(`(() => { const field = document.querySelectorAll(${JSON.stringify(selector)})[${at}]; field.focus(); field.value = ${JSON.stringify(text)}; field.dispatchEvent(new Event('input', { bubbles: true })); field.dispatchEvent(new Event('change', { bubbles: true })); })()`)
  const clickAction = async (label) => {
    await page.run(`[...document.querySelectorAll('.studio-actions button')].find((one) => one.textContent.trim() === ${JSON.stringify(label)}).click()`)
    await page.settle()
  }
  const waitAnnouncement = (words) => until(words, () => page.run(`document.querySelector('.studio-status')?.textContent.includes(${JSON.stringify(words)}) || false`))
  page.where = 'Studio home'
  await page.go('/studio')
  await page.look('.studio-form')
  await until('the company choice', () => page.run(`Boolean(document.querySelectorAll('.studio-forms .studio-panel')[0]?.querySelector('select')?.value)`))
  await fill('.studio-forms .studio-panel:nth-child(1) input[type=text]', 0, 'Walked Site')
  await fill('.studio-forms .studio-panel:nth-child(1) input[type=text]', 1, 'walked-site')
  await page.click('.studio-forms .studio-panel:nth-child(1) button[type=submit]')
  await until('the new site', () => page.run(`[...document.querySelectorAll('.studio-site-name')].some((one) => one.textContent.includes('Walked Site'))`))
  page.where = 'Studio new page form'
  await until('the site choice', () => page.run(`Boolean(document.querySelectorAll('.studio-forms .studio-panel')[1]?.querySelector('select')?.value)`))
  await fill('.studio-forms .studio-panel:nth-child(2) input[type=text]', 0, 'Home')
  await fill('.studio-forms .studio-panel:nth-child(2) input[type=text]', 1, '/')
  await fill('.studio-forms .studio-panel:nth-child(2) input[type=text]', 2, 'Walked page title')
  await page.click('.studio-forms .studio-panel:nth-child(2) button[type=submit]')
  await page.look('.studio-editor')
  await until('the editor blocks', () => page.count('.studio-canvas-panel .wb-block'))
  page.where = 'adding a heading'
  await page.click('[data-add-type="site.heading"]')
  await until('a heading block', () => page.count('.wb-block[data-block-type="site.heading"]'))
  await page.run(`[...document.querySelectorAll('.wb-block[data-block-type="site.heading"]')].at(-1).querySelector('.wb-block-pick').click()`)
  await page.settle()
  await page.type('.wb-inspector[data-inspector-type="site.heading"] input[aria-label="Text"]', 'Walked heading')
  await until('unsaved changes', () => page.count('.studio-unsaved'))
  for (const type of ['site.rich_text', 'site.section', 'site.card']) {
    page.where = `adding a ${type} block`
    await page.click(`[data-add-type="${type}"]`)
    await until(`a ${type} block`, () => page.count(`.wb-block[data-block-type="${type}"]`))
  }
  page.where = 'saving and previewing the first draft'
  await clickAction('Save draft')
  await waitAnnouncement('Draft saved.')
  await clickAction('Preview')
  await until('the preview frame', () => page.count('.studio-preview-frame'))
  await until('preview ready', () => page.count('.studio-actions button.primary:not([disabled])'))
  await page.look('.studio-preview-frame')
  page.where = 'publishing the first revision'
  await clickAction('Publish')
  await until('the published page panel', () => page.count('.studio-published'))
  await page.look('.studio-history-item')
  if ((await page.run(`document.querySelectorAll('.studio-history-item').length`)) !== 1) {
    page.wrong('the first publication did not leave exactly one history revision')
  }
  page.where = 'opening a second draft and publishing an edit'
  await page.click('.studio-published .studio-actions .btn.primary')
  await until('the editor again', () => page.count('.studio-canvas-panel .wb-block'))
  await page.run(`[...document.querySelectorAll('.wb-block[data-block-type="site.heading"]')].at(-1).querySelector('.wb-block-pick').click()`)
  await page.settle()
  await page.type('.wb-inspector[data-inspector-type="site.heading"] input[aria-label="Text"]', 'Walked changed heading')
  await until('unsaved changes', () => page.count('.studio-unsaved'))
  await clickAction('Save draft')
  await waitAnnouncement('Draft saved.')
  await clickAction('Preview')
  await until('the preview frame again', () => page.count('.studio-preview-frame'))
  await until('preview ready', () => page.count('.studio-actions button.primary:not([disabled])'))
  await clickAction('Publish')
  await until('two history revisions', async () => (await page.count('.studio-history-item')) === 2)
  page.where = 'rolling back through a new revision'
  await page.click('.studio-history-item button')
  await page.look('.dialog-foot .btn.primary')
  await page.click('.dialog-foot .btn.primary')
  await until('three history revisions', async () => (await page.count('.studio-history-item')) === 3)
  await page.look('.studio-history-item.is-current')
  const restored = await page.run(`document.querySelector('.studio-history-item.is-current .studio-history-title')?.textContent.trim()`)
  if (restored !== 'Walked page title') {
    page.wrong(`rollback's current revision says "${restored}", not the first title`)
  }
  const href = await page.run(`document.querySelector('.studio-public a')?.getAttribute('href') || ''`)
  if (!href) {
    page.wrong('the published page has no public link')
  } else {
    const got = await page.run(`fetch(${JSON.stringify(href)}).then(async (answer) => ({ status: answer.status, csp: answer.headers.get('content-security-policy') || '', text: await answer.text() }))`)
    if (got.status !== 200 || !got.text.includes('Walked heading') || got.text.includes('<script') || !got.csp.includes("default-src 'none'")) {
      page.wrong(`the public page after rollback is not the safe restored page (${got.status}, ${got.csp})`)
    }
  }
}
