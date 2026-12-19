// Runs the WebAssembly build through the same in-memory WASI filesystem the web page uses
// (engine.js + @bjorn3/browser_wasi_shim) and checks it behaves like the native server:
// same replies, WAL replay on restart, compaction, and recovery from torn records.
// (Node's own experimental node:wasi segfaulted on GitHub's runners, so it isn't used.)
import { test } from 'node:test'
import assert from 'node:assert/strict'
import { readFileSync } from 'node:fs'
import { boot } from './engine.js'

const wasm = await WebAssembly.compile(readFileSync(new URL('./kvstore.wasm', import.meta.url)))
const tornTail = (bytes, n) => bytes.slice(0, bytes.length - n) // a crash that lost the last n bytes

test('commands give the same replies as the native protocol', async () => {
  const kv = await boot(wasm, null)
  const cases = [
    ['PING', '+PONG'], ['SET artist Bereket', '+OK'], ['GET artist', '$Bereket'],
    ['SET msg hello world  with spaces', '+OK'], ['GET msg', '$hello world  with spaces'],
    ['get artist', '$Bereket'], ['GET nope', 'NIL'], ['SIZE', ':2'], ['DEL artist', ':1'],
    ['DEL artist', ':0'], ['SET k', '-ERR missing value'], ['GET', '-ERR missing key'],
    ['FLY away', "-ERR unknown command 'FLY'"], ['PING\r', '+PONG'],
  ]
  for (const [cmd, want] of cases) assert.equal(kv.run(cmd), want, cmd)
})

test('restart replays the write-ahead log; COMPACT shrinks it (atomic rename)', async () => {
  let kv = await boot(wasm, null)
  for (let i = 0; i < 50; i++) kv.run(`SET k${i % 5} v${i}`)
  kv.run('DEL k4')
  const before = kv.walBytes().length
  kv = await boot(wasm, kv.walBytes()) // new process, same log, no clean close: like a crash
  assert.equal(kv.loaded, 4)
  assert.equal(kv.run('GET k3'), '$v48')
  assert.equal(kv.run('GET k4'), 'NIL')
  assert.equal(kv.run('COMPACT'), ':4')
  assert.ok(kv.walBytes().length < before / 5)
  kv = await boot(wasm, kv.walBytes())
  assert.equal(kv.run('GET k0'), '$v45')
})

test('a record torn by a crash is skipped and cut off; earlier data survives', async () => {
  let kv = await boot(wasm, null)
  kv.run('SET a 1')
  kv.run('SET b 2')
  const torn = tornTail(kv.walBytes(), 1)
  kv = await boot(wasm, torn)
  assert.equal(kv.loaded, 1)
  assert.equal(kv.run('GET a'), '$1')
  assert.equal(kv.run('GET b'), 'NIL')
  assert.equal(kv.walBytes().length, 11) // back to the end of "SET a 1": op + 2 lengths + key + value = 1+4+4+1+1
})

test('writes made after recovering from a torn record survive the next restart', async () => {
  let kv = await boot(wasm, null)
  kv.run('SET a 1')
  kv.run('SET b 2')
  kv = await boot(wasm, tornTail(kv.walBytes(), 1))
  kv.run('SET c 3')
  kv = await boot(wasm, kv.walBytes())
  assert.equal(kv.run('GET c'), '$3')
  assert.equal(kv.run('GET a'), '$1')
})

test('a torn header with garbage lengths does not crash the store', async () => {
  let kv = await boot(wasm, null)
  kv.run('SET a 1')
  const bytes = new Uint8Array([...kv.walBytes(), 83, 255, 255, 255, 255, 255, 255, 255, 255])
  kv = await boot(wasm, bytes)
  assert.equal(kv.loaded, 1)
  assert.equal(kv.run('GET a'), '$1')
})
