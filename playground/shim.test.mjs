// Same checks as wasm.test.mjs, but through the in-memory filesystem the web page uses
// (@bjorn3/browser_wasi_shim), so the browser path is tested too.
import { test } from 'node:test'
import assert from 'node:assert/strict'
import { readFileSync } from 'node:fs'
import { boot } from './engine.js'

const wasm = await WebAssembly.compile(readFileSync(new URL('./kvstore.wasm', import.meta.url)))

test('in-memory WAL: replay, compaction (rename) and torn-tail truncation', async () => {
  let kv = await boot(wasm, null)
  for (let i = 0; i < 20; i++) kv.run(`SET k${i % 4} v${i}`)
  kv = await boot(wasm, kv.walBytes()) // "crash": new instance, same file bytes
  assert.equal(kv.loaded, 4)
  assert.equal(kv.run('GET k3'), '$v19')
  const before = kv.walBytes().length
  assert.equal(kv.run('COMPACT'), ':4')
  assert.ok(kv.walBytes().length < before / 3)
  const torn = new Uint8Array([...kv.walBytes(), 83, 9, 0, 0])
  kv = await boot(wasm, torn)
  assert.equal(kv.walBytes().length, torn.length - 4) // truncated back to the last full record
  kv.run('SET after crash')
  kv = await boot(wasm, kv.walBytes())
  assert.equal(kv.run('GET after'), '$crash')
})
