// Directory entry point for `node --test tests/`: Node runs this module, which imports every *.test.mjs beside it, so a
// new test file is never left out.
import { readdirSync } from 'node:fs'

for (const file of readdirSync(new URL('.', import.meta.url)).filter((name) => name.endsWith('.test.mjs')).sort()) {
  await import(new URL(file, import.meta.url))
}
