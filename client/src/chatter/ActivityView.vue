<script>
// What is planned on a model's records, as a table: a line for each record, a column for each kind
// of activity, and in each place the soonest one, coloured by how near it is. A press on a place
// shows its activities, to tick off or change, or plans the first one there.
import { computed, nextTick, onBeforeUnmount, onMounted, reactive, ref } from 'vue'

import { activityKinds, dueOf } from './chatter.js'
import { useDebugScreen } from '../debug/debug-screen.js'
import { useCount } from '../search/counting.js'
import { and } from '../shared/domain.js'
import { look } from './inbox.js'
import { staggerOf } from '../shared/motion.js'
import { besidePointer } from '../shared/popover.js'
import { useSearch } from '../search/search.js'
import { attempt } from '../shared/store.js'
import { fieldNames } from '../views/views.js'

const PAGE = 80 // records at a time
const TONES = ['late', 'today', 'planned']

export default {
  name: 'ActivityView',
  props: { action: Object, screens: Object, trail: Object, kind: String, crumbs: Array },
  setup(props) {
    const { fields } = props.screens
    const model = props.action.res_model
    useDebugScreen({
      model,
      viewType: props.kind || 'activity',
      viewId: props.screens.ids?.[props.kind || 'activity'] || 0,
      actionId: Number(props.action.id) || 0,
      fields,
    })
    // What stands under a record's name: the other fields the view names.
    const more = fieldNames(props.screens.activity).filter((name) => Object.hasOwn(fields, name) && name !== 'name')
    const search = useSearch(props, () => load(), { busy: () => Boolean(picked.value) })
    const { view, domain, keep, open } = search
    const data = reactive({ kinds: [], rows: [], ready: false })
    const { counted, read: count, show, all: countAll } = useCount(search.live.ask, model)
    const picked = ref(null) // the place pressed: { row, kind, at: { x, y }, adding }
    const card = ref(null)
    const spot = ref({})

    let asked = 0
    async function load() {
      const turn = ++asked
      search.live.begin()
      const { ask } = search.live
      await attempt(async () => {
        const where = and(domain(), [['activity_ids', '!=', false]])
        const [kinds, found, number] = await Promise.all([
          activityKinds(),
          ask(model, 'search', { domain: where, fields: more, limit: PAGE, offset: view.offset }),
          count(where, view.offset + PAGE),
        ])
        if (turn !== asked) {
          return undefined // a later question is on its way
        }
        if (!found.records.length && view.offset > 0) {
          view.offset = 0 // the page that was shown no longer exists
          keep('replace')
          return load()
        }
        const ids = found.records.map((record) => record.id)
        const activities = ids.length ? (await ask(`${model}.activity`, 'search', { domain: [['res_id', 'in', ids]], fields: ['res_id', 'activity_type_id', 'summary', 'note', 'date_deadline', 'user_id'], limit: 0 })).records : []
        if (turn !== asked) {
          return undefined
        }
        // The soonest first, as the server orders them. Each says what its record is called.
        const rows = found.records.map((record) => ({ record, all: activities.filter((one) => one.res_id.id === record.id) }))
        rows.forEach((row) => (row.name = row.all.length ? row.all[0].res_id.name : `#${row.record.id}`))
        rows.sort((one, other) => String(one.all[0] && one.all[0].date_deadline).localeCompare(String(other.all[0] && other.all[0].date_deadline)))
        Object.assign(data, { kinds, rows, ready: true })
        show(number)
        return undefined
      })
    }
    const cell = (row, kind) => row.all.filter((one) => one.activity_type_id.id === kind.id)
    const toneOf = (one) => dueOf(one.date_deadline).tone
    // Under each kind's name: how many of those on screen are late, for today and for later.
    const sums = computed(() =>
      data.kinds.map((kind) => {
        const all = data.rows.flatMap((row) => cell(row, kind))
        return TONES.map((tone) => ({ tone, count: all.filter((one) => toneOf(one) === tone).length })).filter((part) => part.count)
      }),
    )
    const here = computed(() => (picked.value ? cell(data.rows.find((row) => row.record.id === picked.value.id) || { all: [] }, picked.value.kind) : []))

    const settle = async () => {
      await nextTick()
      if (card.value && picked.value) {
        spot.value = besidePointer(card.value, picked.value.at)
      }
    }
    const press = (event, row, kind) => {
      spot.value = { left: `${event.clientX}px`, top: `${event.clientY}px` } // at once: what is typed in first would scroll the page to the card otherwise
      picked.value = { id: row.record.id, name: row.name, kind, at: { x: event.clientX, y: event.clientY }, adding: !cell(row, kind).length }
      return settle()
    }
    const add = () => {
      picked.value.adding = true
      return settle()
    }
    // After a change: read again, and the card goes once there is nothing left in its place.
    const changed = async () => {
      picked.value.adding = false
      await load()
      look()
      if (!here.value.length) {
        picked.value = null
      }
    }
    const away = (event) => picked.value && card.value && !card.value.contains(event.target) && (picked.value = null)
    onMounted(() => {
      globalThis.addEventListener('pointerdown', away, true)
      return load()
    })
    onBeforeUnmount(() => globalThis.removeEventListener('pointerdown', away, true))
    const turn = (by) => {
      view.offset = Math.max(0, view.offset + by * PAGE)
      keep()
      return load()
    }
    const mayChange = props.screens.may.write
    return { data, more, fields, model, view, picked, card, spot, sums, here, mayChange, cell, toneOf, dueOf, press, add, changed, open, turn, staggerOf, counted, countAll }
  },
}
</script>

<template>
<div class="list-page">
  <control-panel :crumbs="crumbs"><template #right>
    <span class="pager"><span class="pager-text">{{ counted.count ? view.offset + 1 : 0 }}-{{ view.offset + data.rows.length }} / <record-count :count="counted.count" :more="counted.more" :action="action" @all="countAll"></record-count></span>
      <button class="btn icon" :disabled="view.offset === 0" :aria-label="t('Earlier')" @click="turn(-1)">‹</button>
      <button class="btn icon" :disabled="view.offset + data.rows.length >= counted.count && !counted.more" :aria-label="t('Later')" @click="turn(1)">›</button></span>
  </template></control-panel>
  <div v-if="!data.ready" class="empty">{{ t('Cooking...') }}</div>
  <div v-else-if="!data.rows.length" class="sheet-table"><div class="empty in-table"><p class="empty-title">{{ t('Nothing is planned on these records.') }}</p></div></div>
  <div v-else class="sheet-table">
    <table class="grid act-grid">
      <thead><tr><th></th><th v-for="(kind, at) in data.kinds" :key="kind.id" class="act-col"><span class="act-col-name"><activity-icon :icon="kind.icon"></activity-icon>{{ kind.name }}</span>
        <span class="act-sum"><i v-for="part in sums[at]" :key="part.tone" :class="part.tone" :style="{ flexGrow: part.count }" :title="part.count">{{ part.count }}</i></span></th></tr></thead>
      <tbody>
        <tr v-for="(row, at) in data.rows" :key="row.record.id" class="record-row" :style="{ '--i': staggerOf(at) }">
          <td class="act-record" @click="open(row.record.id, data.rows.map((one) => one.record.id))"><b>{{ row.name }}</b><span v-for="name in more" :key="name" class="muted"><field-value :field="fields[name]" :value="row.record[name]" :record="row.record"></field-value></span></td>
          <td v-for="kind in data.kinds" :key="kind.id" class="act-place">
            <button v-if="cell(row, kind).length" class="act-cell" :class="toneOf(cell(row, kind)[0])" type="button" :title="cell(row, kind)[0].summary || kind.name" @click="press($event, row, kind)"><span>{{ dueOf(cell(row, kind)[0].date_deadline).text }}</span><face-mark :name="cell(row, kind)[0].user_id.name" model="res.users" :id="cell(row, kind)[0].user_id.id"></face-mark><span v-if="cell(row, kind).length > 1" class="act-more">+{{ cell(row, kind).length - 1 }}</span></button>
            <button v-else-if="mayChange" class="act-cell none" type="button" :aria-label="t('Plan it')" @click="press($event, row, kind)">+</button>
          </td>
        </tr>
      </tbody>
    </table>
  </div>
  <transition name="drop">
    <div v-if="picked" :key="picked.id + '/' + picked.kind.id" ref="card" class="record-card act-popover" role="dialog" :style="spot" @keydown.esc="picked = null">
      <h3>{{ picked.name }}</h3>
      <activity-card v-for="one in here" :key="one.id" :model="model" :id="picked.id" :activity="one" :icon="picked.kind.icon" :may="mayChange" @changed="changed"></activity-card>
      <activity-plan v-if="picked.adding" :model="model" :id="picked.id" :kind="picked.kind.id" @done="changed" @cancel="picked = null"></activity-plan>
      <button v-else-if="mayChange" class="btn quiet" type="button" @click="add">+ {{ t('Plan another') }}</button>
    </div>
  </transition>
</div>
</template>
