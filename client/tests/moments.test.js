// Unit tests of how dates, times and numbers read for a person (their formats, their clock,
// their time zone) and of what the Settings screen takes from its view and its search box.
import assert from 'node:assert/strict'
import { test } from 'node:test'

import { formatValue, precisionOf } from '../src/format.js'
import { formatDate, formatMoment, formatNumber, fromBox, momentOf, setFormats, toBox, usualWays, wallOf } from '../src/moments.js'
import { marked, matchingSettings, settingsPages } from '../src/settings.js'
import { parseXml } from '../src/xml.js'

const chicago = (more = {}) => setFormats({ tz: 'America/Chicago', date_format: 'mdy', time_format: '12', number_format: 'comma_dot', ...more })

test('an import takes days and numbers as the person writes them', () => {
  setFormats({ date_format: 'dmy_dot', number_format: 'dot_comma' })
  assert.deepEqual(usualWays(), { dates: 'dmy', decimal: ',' })
  setFormats({ date_format: 'iso', number_format: 'one nobody knows' })
  assert.deepEqual(usualWays(), { dates: 'iso', decimal: '.' })
})

test('numbers are set apart as the format says, at every size and sign', () => {
  setFormats({})
  assert.equal(formatNumber(0, 2), '0.00')
  assert.equal(formatNumber(999), '999')
  assert.equal(formatNumber(1000), '1,000') // the first that needs a mark
  assert.equal(formatNumber(-1000, 2), '-1,000.00')
  assert.equal(formatNumber(1234567.891, 2), '1,234,567.89')
  assert.equal(formatNumber(-0.001, 2), '0.00') // nothing left to be negative
  assert.equal(formatNumber(2.5, 0), '3')
  setFormats({ number_format: 'dot_comma' })
  assert.equal(formatNumber(1234567.5, 2), '1.234.567,50')
  setFormats({ number_format: 'space_comma' })
  assert.equal(formatNumber(1234.5, 1), '1\u00a0234,5')
  setFormats({ number_format: 'apostrophe_dot' })
  assert.equal(formatNumber(1234567, 0), "1'234'567")
  setFormats({ number_format: 'one nobody knows' })
  assert.equal(formatNumber(1234.5, 2), '1,234.50')
  assert.equal(formatValue(1234.5, { type: 'float' }), '1,234.50')
  assert.equal(formatValue(-1234, { type: 'integer' }), '-1,234')
})

test('a day reads in the format chosen, and what is no day is left as it is', () => {
  setFormats({})
  assert.equal(formatDate('2026-12-31'), '12/31/2026') // what a new database starts with
  setFormats({ date_format: 'dmy' })
  assert.equal(formatDate('2026-12-31'), '31/12/2026')
  setFormats({ date_format: 'dmy_dot' })
  assert.equal(formatDate('2026-01-09'), '09.01.2026')
  setFormats({ date_format: 'iso' })
  assert.equal(formatDate('2026-12-31'), '2026-12-31')
  assert.equal(formatDate('soon'), 'soon')
  assert.equal(formatValue('2026-12-31', { type: 'date' }), '2026-12-31')
})

test('a moment reads on the clock of the time zone chosen, to the second, in 12 or 24 hours', () => {
  chicago()
  assert.equal(formatMoment('2026-12-31 20:05:37'), '12/31/2026 02:05:37 PM')
  assert.equal(formatMoment('2026-01-01 03:00:00'), '12/31/2025 09:00:00 PM') // another day there, and another year
  assert.equal(formatMoment('2026-12-31 18:00:00'), '12/31/2026 12:00:00 PM') // noon is 12 PM
  assert.equal(formatMoment('2026-12-31 06:00:00'), '12/31/2026 12:00:00 AM') // midnight is 12 AM
  assert.equal(formatMoment('2026-07-01 18:00:00'), '07/01/2026 01:00:00 PM') // summer time: an hour less behind
  chicago({ time_format: '24', date_format: 'iso' })
  assert.equal(formatMoment('2026-12-31 20:05:37'), '2026-12-31 14:05:37')
  assert.equal(formatMoment('2026-12-31 06:00:00'), '2026-12-31 00:00:00')
  // How exact is the view's to say.
  assert.equal(formatMoment('2026-12-31 20:05:37', 'minute'), '2026-12-31 14:05')
  assert.equal(formatMoment('2026-12-31 20:05:37', 'hour'), '2026-12-31 14:00')
  assert.equal(formatMoment('2026-12-31 20:05:37', 'day'), '2026-12-31')
  assert.equal(formatValue('2026-12-31 20:05:37', { type: 'datetime' }, 'minute'), '2026-12-31 14:05')
  assert.equal(formatMoment('whenever'), 'whenever')
  // A name that is no time zone does not break the screen: the browser's clock stands in.
  setFormats({ tz: 'Not/AZone', date_format: 'iso', time_format: '24' })
  const here = wallOf(Date.UTC(2026, 11, 31, 20, 5, 37), '')
  assert.equal(formatMoment('2026-12-31 20:05:37').slice(-8), [here.hour, here.minute, here.second].map((part) => String(part).padStart(2, '0')).join(':'))
})

test('what is typed into a date-and-time box goes back as the same moment, also where clocks change', () => {
  chicago()
  assert.equal(toBox('2026-12-31 20:05:37'), '2026-12-31T14:05:37')
  assert.equal(fromBox('2026-12-31T14:05:37'), '2026-12-31 20:05:37')
  assert.equal(fromBox('2026-12-31T14:05'), '2026-12-31 20:05:00') // a box that gives no seconds
  assert.equal(fromBox(''), null)
  assert.equal(fromBox('yesterday'), null)
  assert.equal(toBox('never'), '')
  for (const moment of ['2026-03-08 07:59:59', '2026-03-08 08:00:00', '2026-11-01 05:59:59', '2026-11-01 08:00:00', '2026-06-15 12:00:01']) {
    assert.equal(fromBox(toBox(moment)), moment) // either side of both clock changes
  }
  // The hour the clock skips in spring names no moment: the one after is taken.
  assert.equal(fromBox('2026-03-08T02:30:00'), '2026-03-08 08:30:00')
  // The hour it repeats in autumn names two: the first is taken.
  assert.equal(fromBox('2026-11-01T01:30:00'), '2026-11-01 06:30:00')
  assert.equal(fromBox(toBox('2026-11-01 07:30:00')), '2026-11-01 06:30:00') // so the second of the two cannot be typed: a box holds no time zone
  assert.equal(momentOf({ year: 2026, month: 12, day: 31, hour: 14, minute: 5, second: 37 }), Date.UTC(2026, 11, 31, 20, 5, 37))
})

test('a view says how exact its moments are shown', () => {
  assert.equal(precisionOf({}), 'second')
  assert.equal(precisionOf(undefined), 'second')
  assert.equal(precisionOf({ precision: 'minute' }), 'minute')
  assert.equal(precisionOf({ precision: 'week' }), 'second') // not a precision
  assert.equal(precisionOf({ options: "{'show_seconds': False}" }), 'minute')
  assert.equal(precisionOf({ options: '{"show_time": false}' }), 'day')
  assert.equal(precisionOf({ options: "{'show_seconds': True}" }), 'second')
})

const VIEW = `<form class="oe_form_configuration">
  <app name="general" string="General Settings">
    <block title="Companies"><setting id="company"><widget name="res_config_company"/></setting><setting><field name="multi"/></setting></block>
    <block title="Hidden"><setting><field name="not_theirs"/></setting></block>
  </app>
  <app name="sale" string="Sales">
    <block title="Customers"><setting string="Credit" help="What a new customer starts with"><field name="credit"/></setting></block>
  </app>
  <app name="empty" string="Empty"><block title="Nothing"><setting><field name="not_theirs"/></setting></block></app>
</form>`
const FIELDS = { multi: { name: 'multi', type: 'boolean', label: 'Multi-company', help: 'Work in several companies' }, credit: { name: 'credit', type: 'float', label: 'Default credit limit' } }

test('the Settings screen shows the apps, blocks and settings that are there for the person, and no empty ones', () => {
  const pages = settingsPages(parseXml(VIEW), FIELDS)
  assert.deepEqual(pages.map((page) => page.label), ['General Settings', 'Sales']) // the app with nothing in it is no page
  assert.deepEqual(pages[0].blocks.map((block) => block.title), ['Companies']) // nor is the block of a field kept from them
  assert.deepEqual(pages[0].blocks[0].settings.map((setting) => [setting.key, setting.label, setting.help]), [['company', '', ''], ['multi', 'Multi-company', 'Work in several companies']])
  assert.deepEqual(pages[1].blocks[0].settings.map((setting) => [setting.key, setting.label, setting.help, setting.fields]), [['credit', 'Credit', 'What a new customer starts with', ['credit']]]) // the view's own words win
  assert.deepEqual(settingsPages(parseXml('<form/>'), FIELDS), [])
})

test('the search box narrows the settings by name, explanation and block, whatever the case', () => {
  const pages = settingsPages(parseXml(VIEW), FIELDS)
  assert.equal(matchingSettings(pages, '  '), pages)
  assert.deepEqual(matchingSettings(pages, 'CREDIT').map((page) => page.name), ['sale'])
  assert.deepEqual(matchingSettings(pages, 'several').map((page) => page.blocks[0].settings.map((setting) => setting.key)), [['multi']]) // found in the explanation; the widget beside it is not
  assert.deepEqual(matchingSettings(pages, 'compan').map((page) => page.blocks[0].settings.length), [2]) // the block's title brings all of it
  assert.deepEqual(matchingSettings(pages, 'zebra'), [])
  assert.deepEqual(marked('Default credit', 'CRE'), [{ text: 'Default ' }, { text: 'cre', hit: true }, { text: 'dit' }])
  assert.deepEqual(marked('aaa', 'aa'), [{ text: 'aa', hit: true }, { text: 'a' }]) // finds do not overlap
  assert.deepEqual(marked('abab', 'ab'), [{ text: 'ab', hit: true }, { text: 'ab', hit: true }])
  assert.deepEqual(marked('Plain', ''), [{ text: 'Plain' }])
  assert.deepEqual(marked('', 'x'), [])
  assert.deepEqual(marked(null, ''), [])
})
