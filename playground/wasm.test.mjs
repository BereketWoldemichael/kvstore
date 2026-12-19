// Runs the WebAssembly build in Node (node:wasi with a real temp directory) and checks it
// behaves like the native server: same replies, WAL replay on restart, compaction, and
// recovery from a record torn by a crash.     node --test playground/
import { test } from 'node:test'
import assert from 'node:assert/strict'
import { WASI } from 'node:wasi'
import { readFileSync, mkdtempSync, statSync, truncateSync } from 'node:fs'
import { tmpdir } from 'node:os'
import { join, dirname } from 'node:path'
import { fileURLToPath } from 'node:url'

const wasmBytes = readFileSync(join(dirname(fileURLToPath(import.meta.url)), 'kvstore.wasm'))
const mod = await WebAssembly.compile(wasmBytes)

async function boot(dir) {
  const wasi = new WASI({ version: 'preview1', preopens: { '/data': dir } })
  const inst = await WebAssembly.instantiate(mod, wasi.getImportObject())
  wasi.initialize(inst)
  const e = inst.exports
  const enc = new TextEncoder()
  const dec = new TextDecoder()
  const loaded = e.kv_open()
  const run = (line) => {
    const bytes = enc.encode(line)
    const p = e.kv_alloc(bytes.length)
    new Uint8Array(e.memory.buffer, p, bytes.length).set(bytes)
    const r = e.kv_exec(p, bytes.length)
    e.kv_free(p)
    return dec.decode(new Uint8Array(e.memory.buffer, r, e.kv_reply_len()))
  }
  return { loaded, run, close: () => e.kv_close() }
}

test('commands give the same replies as the native protocol', async () => {
  const kv = await boot(mkdtempSync(join(tmpdir(), 'kvw-')))
  const cases = [
    ['PING', '+PONG'], ['SET artist Bereket', '+OK'], ['GET artist', '$Bereket'],
    ['SET msg hello world  with spaces', '+OK'], ['GET msg', '$hello world  with spaces'],
    ['get artist', '$Bereket'], ['GET nope', 'NIL'], ['SIZE', ':2'], ['DEL artist', ':1'],
    ['DEL artist', ':0'], ['SET k', '-ERR missing value'], ['GET', '-ERR missing key'],
    ['FLY away', "-ERR unknown command 'FLY'"], ['PING\r', '+PONG'],
  ]
  for (const [cmd, want] of cases) assert.equal(kv.run(cmd), want, cmd)
})

test('restart replays the write-ahead log; COMPACT shrinks it', async () => {
  const dir = mkdtempSync(join(tmpdir(), 'kvw-'))
  let kv = await boot(dir)
  for (let i = 0; i < 50; i++) kv.run(`SET k${i % 5} v${i}`)
  kv.run('DEL k4')
  const before = statSync(join(dir, 'kvstore.wal')).size
  kv = await boot(dir) // no clean close: like a crash after the last write
  assert.equal(kv.loaded, 4)
  assert.equal(kv.run('GET k3'), '$v48')
  assert.equal(kv.run('GET k4'), 'NIL')
  assert.equal(kv.run('COMPACT'), ':4')
  assert.ok(statSync(join(dir, 'kvstore.wal')).size < before / 5)
  kv.close()
  kv = await boot(dir)
  assert.equal(kv.run('GET k0'), '$v45')
})

test('a record torn by a crash is skipped, earlier data survives', async () => {
  const dir = mkdtempSync(join(tmpdir(), 'kvw-'))
  let kv = await boot(dir)
  kv.run('SET a 1')
  kv.run('SET b 2')
  kv.close()
  const wal = join(dir, 'kvstore.wal')
  truncateSync(wal, statSync(wal).size - 1) // chop the last byte of "SET b 2"
  kv = await boot(dir)
  assert.equal(kv.loaded, 1)
  assert.equal(kv.run('GET a'), '$1')
  assert.equal(kv.run('GET b'), 'NIL')
})

test('writes made after recovering from a torn record survive the next restart', async () => {
  const dir = mkdtempSync(join(tmpdir(), 'kvw-'))
  let kv = await boot(dir)
  kv.run('SET a 1')
  kv.run('SET b 2')
  kv.close()
  const wal = join(dir, 'kvstore.wal')
  truncateSync(wal, statSync(wal).size - 1)
  kv = await boot(dir) // recovers: a=1, b lost
  kv.run('SET c 3')
  kv.close()
  kv = await boot(dir)
  assert.equal(kv.run('GET c'), '$3')
})
