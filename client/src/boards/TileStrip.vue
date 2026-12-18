<script>
// The strip of numbers above a view's records (tiles.js): each counts up, and a press opens the records behind it. One whose
// action the person may not open is not there.
import { onMounted, ref } from 'vue'
import { useRouter } from 'vue-router'

import { and } from '../shared/domain.js'
import { useLive } from '../server/live.js'
import { staggerOf } from '../shared/motion.js'
import { bindAction, loadAction, loadActionViews } from '../shared/store.js'
import { readTile, tilesOf, tileText } from './tiles.js'
import { routeOf } from '../shared/trail.js'

const ROUND = 2 * Math.PI * 15 // the length of the ring a share is drawn on

export default {
  name: 'TileStrip',
  props: { arch: Object, names: Object },
  setup(props) {
    const router = useRouter()
    const tiles = ref(tilesOf(props.arch, props.names).map((tile, at) => ({ ...tile, at, state: 'asked', value: 0 })))
    const { ask, begin } = useLive(() => readAll(), { atOnce: true })
    async function read(tile) {
      try {
        const action = bindAction(await loadAction(tile.action), 0)
        const { fields } = await loadActionViews(action)
        tile.value = await readTile((body) => ask(action.res_model, 'read_group', body, true), tile, action, fields)
        tile.state = 'shown'
      } catch {
        tile.state = 'hidden' // not this person's to see, or the server is away: the records below say so
      }
    }
    const open = (tile) => {
      const domain = and(tile.of || [], tile.domain)
      return router.push(routeOf({ action: tile.action, record: '', links: [], from: null }, domain.length ? { d: JSON.stringify(domain), dn: tile.label } : {}))
    }
    const textOf = (tile) => (value) => tileText(tile, value)
    const readAll = () => {
      begin()
      return Promise.all(tiles.value.map(read))
    }
    onMounted(readAll)
    return { tiles, open, textOf, staggerOf, ROUND }
  },
}
</script>

<template>
<div v-if="tiles.some((tile) => tile.state !== 'hidden')" class="tiles">
  <template v-for="tile in tiles" :key="tile.at">
    <button v-if="tile.state !== 'hidden'" class="tile" :class="[tile.tone, { asked: tile.state === 'asked', nothing: !tile.value }]" type="button" :style="{ '--i': staggerOf(tile.at, 45) }" @click="open(tile)">
      <svg v-if="tile.of" class="tile-ring" viewBox="0 0 36 36" aria-hidden="true"><circle cx="18" cy="18" r="15"></circle><circle class="part" cx="18" cy="18" r="15" :style="{ strokeDasharray: ROUND, strokeDashoffset: ROUND * (1 - (tile.value || 0)) }"></circle></svg>
      <span class="tile-words"><b class="tile-number"><span v-if="tile.value === null">–</span><count-up v-else :value="tile.value" :digits="tile.of ? 2 : tile.measure === '__count' ? 0 : 1" :show="textOf(tile)"></count-up></b><span class="tile-label">{{ tile.label }}</span></span>
    </button>
  </template>
</div>
</template>
