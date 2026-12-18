// Validates /api/series parameters and keeps its answer to at most 2,000 evenly spaced points.
import { isValidSourceName } from './names.mjs'

export const SERIES_POINT_LIMIT = 2000
export const SERIES_KINDS = new Set(['strata', 'postgres'])

// Reads source, kind and minutes, accepting only an integer from 1 through 1440.
export function readSeriesParameters(searchParameters) {
  const source = searchParameters.get('source')
  if (!isValidSourceName(source)) {
    throw new Error('source must be 1 to 64 letters, digits, dots, underscores or hyphens, and not . or ..')
  }
  const kind = searchParameters.get('kind')
  if (!SERIES_KINDS.has(kind)) {
    throw new Error('kind must be strata or postgres')
  }
  const minutesText = searchParameters.get('minutes')
  if (minutesText === null || !/^\d+$/.test(minutesText)) {
    throw new Error('minutes must be a whole number from 1 to 1440')
  }
  const minutes = Number(minutesText)
  if (!Number.isSafeInteger(minutes) || minutes < 1 || minutes > 1440) {
    throw new Error('minutes must be a whole number from 1 to 1440')
  }
  return { source, kind, minutes }
}

// Selects at most limit points, including the first and last, spread evenly across the ordered input.
export function thinEvenly(points, limit = SERIES_POINT_LIMIT) {
  if (!Number.isSafeInteger(limit) || limit < 1) {
    throw new Error('limit must be a positive whole number')
  }
  if (points.length <= limit) {
    return points.slice()
  }
  if (limit === 1) {
    return [points[0]]
  }
  const thinned = []
  for (let position = 0; position < limit; position += 1) {
    const index = Math.floor((position * (points.length - 1)) / (limit - 1))
    thinned.push(points[index])
  }
  return thinned
}
