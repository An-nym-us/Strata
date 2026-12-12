<script>
// A model's records on a calendar, drawn from its calendar view: a year, a month, a week or a day.
// With more records than can be drawn the days show how many they have.
import { computed, ref } from 'vue'

import { t } from '../texts.js'
import { DAY, firstWeekday, weekStart } from '../timeline.js'
import { useTimes } from '../times.js'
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
    const hours = computed(() => ['week', 'day'].includes(times.scale.value))
    const startNew = () => times.search.open('new')
    return { times, zoom, hours, data: times.data, scale: times.scale, window: times.window, may: times.may, startNew, ZOOMS, t }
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
    <span v-if="hours && times.parts.type !== 'date'" class="kinds" role="group">
      <button class="kind" type="button" :title="t('Lower hours')" :aria-label="t('Lower hours')" :disabled="!zoom" @click="zoom -= 1">↧</button>
      <button class="kind" type="button" :title="t('Taller hours')" :aria-label="t('Taller hours')" :disabled="zoom === ZOOMS.length - 1" @click="zoom += 1">↥</button>
    </span>
  </time-bar>
  <div v-if="!data.ready" class="empty">{{ t('Loading...') }}</div>
  <div v-else class="time-sheet">
    <transition name="time" mode="out-in">
      <calendar-year v-if="scale === 'year'" :key="'y' + window.start" :times="times"></calendar-year>
      <calendar-month v-else-if="scale === 'month'" :key="'m' + window.start" :times="times"></calendar-month>
      <calendar-days v-else :key="scale + window.start" :times="times" :days="scale === 'day' ? 1 : 7" :zoom="zoom" @zoom="zoom = $event"></calendar-days>
    </transition>
  </div>
  <record-popover :times="times"></record-popover>
</div>
</template>
