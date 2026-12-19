// Inventory's units of measure in a real browser (tools/journeys/journeys.mjs): the switch is off to begin with, then
// turned on as an administrator, and the menu it shows leads to the list and form of the standard units.
const waysOf = (menus, way = []) =>
  menus.flatMap((menu) => [...(menu.action ? [{ id: menu.action.id ?? menu.action, way: [...way, menu.name].join(' / ') }] : []), ...waysOf(menu.children ?? [], [...way, menu.name])])

export async function seeUnits({ page, boss, ask, until }) {
  page.where = 'the units of measure in Inventory'
  const off = waysOf(await ask(boss, '/menus'))
  if (off.some((one) => one.way === 'Inventory / Configuration / Units of Measure')) {
    page.wrong('the Units of Measure menu is there while its setting is off')
  }
  const saved = await ask(boss, '/models/res.config.settings/call/set_values', { args: [{ group_uom: true }] })
  if (saved !== true) {
    page.wrong(`turning Units of measure on answered ${JSON.stringify(saved)}`)
  }
  const action = waysOf(await ask(boss, '/menus')).find((one) => one.way === 'Inventory / Configuration / Units of Measure')
  if (!action) {
    page.wrong('the Units of Measure menu is not there after its setting was turned on')
    return
  }
  await page.reload()
  await page.look('.home-app')
  if (!(await page.run(`document.querySelector('.home').textContent.includes('Inventory')`))) {
    page.wrong('the Inventory app is not among the home apps after its setting was turned on')
  }
  page.where = 'the list of units of measure'
  await page.go(`/a/${action.id}?v=list`)
  await page.look('.sheet-table')
  await until('the standard units', async () => (await page.count('.record-row')) === 19)
  if (!(await page.run(`document.querySelector('.sheet-table').textContent.includes('Dozens') && document.querySelector('.sheet-table').textContent.includes('gal')`))) {
    page.wrong('the standard units are not all listed')
  }
  page.where = 'the form of a unit of measure'
  const row = await page.run(`[...document.querySelectorAll('.record-row')].findIndex((one) => one.textContent.includes('kg'))`)
  if (row < 0) {
    page.wrong('kg is not in the list of units')
    return
  }
  await page.click('.record-row', row)
  await page.look('.form-body')
  if (!(await page.run(`['Category', 'Factor', 'Rounding Precision'].every((label) => document.querySelector('.form-body').textContent.includes(label))`))) {
    page.wrong('the form of a unit does not show its category, factor and rounding')
  }
  page.where = 'Inventory users after the setting is on'
  // The setting stays on for the screens and the roles walked after this.
}
