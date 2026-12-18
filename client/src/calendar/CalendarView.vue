<script>
// A model's records on a calendar, drawn from its calendar view: a year, a month, a week or a day.
// With more records than can be drawn the days show how many they have. On a phone it opens as an
// agenda list of the same records, and the Calendar switch shows the grid instead.
import { computed, ref } from 'vue'

import { device } from '../shared/device.js'
import { t } from '../shared/texts.js'
import { useDebugScreen } from '../debug/debug-screen.js'
import { DAY, firstWeekday, spanText, weekStart } from './timeline.js'
import { useTimes } from './times.js'
import { ZOOMS } from './CalendarDays.vue'

export default {
  name: 'CalendarView',
  props: { action: Object, screens: Object, trail: Object, kind: String, crumbs: Array },
  setup(props) {
    const first = firstWeekday()
    const zoom = ref(0) // how tall the hours are
    const times = useTimes(props, props.screens.calendar, {
      first,
      scales: ['year', 'month', 'week', 'day'],
      points: true,
      grouped: () => ({ by: 'day', rows: '' }),
      // A month shows the days before and after it that fill its weeks.
      widen: ({ start, stop }) => (times.scale.value === 'month' ? { start: weekStart(start, first), stop: weekStart(stop - DAY, first) + 7 * DAY } : { start, stop }),
    })
    useDebugScreen({
      model: props.action.res_model,
      viewType: props.kind || 'calendar',
      viewId: props.screens.ids?.[props.kind || 'calendar'] || 0,
      actionId: Number(props.action.id) || 0,
      fields: props.screens.fields,
    })
    const hours = computed(() => ['week', 'day'].includes(times.scale.value))
    // The agenda is the phone's default; the Calendar switch shows the grid, and the scale switches keep working.
    const phoneAgenda = ref(true)
    const agenda = computed(() => device.phone && phoneAgenda.value)
    const startNew = () => times.search.open('new')
    return { times, zoom, hours, data: times.data, scale: times.scale, window: times.window, may: times.may, startNew, ZOOMS, t, device, agenda, phoneAgenda, spanText }
  },
}
</script>

<template>
<div class="board-page time-page">
  <control-panel :crumbs="crumbs">
    <template #left><button v-if="may.create" class="btn primary" type="button" @click="startNew">{{ t('New') }}</button></template>
    <template #right><span class="pager"><span class="pager-text"><record-count :count="data.count" :action="action"></record-count></span></span></template>
  </control-panel>
  <time-bar :times="times">
    <span v-if="device.phone" class="kinds" role="group">
      <button class="kind word" type="button" :class="{ on: agenda }" :aria-pressed="agenda" @click="phoneAgenda = true">{{ t('Agenda') }}</button>
      <button class="kind word" type="button" :class="{ on: !agenda }" :aria-pressed="!agenda" @click="phoneAgenda = false">{{ t('Calendar') }}</button>
    </span>
    <span v-if="hours && times.parts.type !== 'date'" class="kinds" role="group">
      <button class="kind" type="button" :title="t('Lower hours')" :aria-label="t('Lower hours')" :disabled="!zoom" @click="zoom -= 1">↧</button>
      <button class="kind" type="button" :title="t('Taller hours')" :aria-label="t('Taller hours')" :disabled="zoom === ZOOMS.length - 1" @click="zoom += 1">↥</button>
    </span>
  </time-bar>
  <div v-if="!data.ready" class="empty">{{ t('Cooking...') }}</div>
  <div v-else class="time-sheet">
    <ul v-if="agenda" class="agenda">
      <li v-for="event in times.shown" :key="event.id">
        <button class="agenda-row" type="button" @click="times.search.open(event.id)">
          <i class="tint-mark" :class="'tint-' + times.tintOfEvent(event)"></i>
          <span class="agenda-name">{{ event.record.name || '#' + event.id }}</span>
          <span class="agenda-when muted">{{ spanText(event) }}</span>
        </button>
      </li>
      <li v-if="!times.shown.length && !data.over" class="empty">{{ t('No records match.') }}</li>
    </ul>
    <transition v-else name="time" mode="out-in">
      <calendar-year v-if="scale === 'year'" :key="'y' + window.start" :times="times"></calendar-year>
      <calendar-month v-else-if="scale === 'month'" :key="'m' + window.start" :times="times"></calendar-month>
      <calendar-days v-else :key="scale + window.start" :times="times" :days="scale === 'day' ? 1 : 7" :zoom="zoom" @zoom="zoom = $event"></calendar-days>
    </transition>
  </div>
  <record-popover :times="times"></record-popover>
</div>
</template>
