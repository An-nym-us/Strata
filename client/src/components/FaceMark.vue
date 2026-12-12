<script>
// A person as a round mark: their initials on a colour that is always theirs.
import { colorOf, initialsOf } from '../appicon.js'

export default { name: 'FaceMark', props: { name: String }, setup: () => ({ colorOf, initialsOf }) }
</script>

<template>
<span class="face" :style="{ background: colorOf(name || '') }" :title="name">{{ initialsOf(name || '') }}</span>
</template>
