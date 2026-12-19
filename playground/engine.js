// Loads kvstore.wasm with an in-memory WASI filesystem holding /data/kvstore.wal.
// Used by the page (app.js) and the tests.
import { WASI, File, OpenFile, ConsoleStdout, PreopenDirectory } from '@bjorn3/browser_wasi_shim'

const enc = new TextEncoder()
const dec = new TextDecoder()

export async function boot(module, walBytes) {
  const dir = new PreopenDirectory('/data', new Map(walBytes ? [['kvstore.wal', new File(walBytes)]] : []))
  const log = ConsoleStdout.lineBuffered((m) => console.warn(m))
  const wasi = new WASI([], [], [new OpenFile(new File([])), log, log, dir])
  const inst = await WebAssembly.instantiate(module, { wasi_snapshot_preview1: wasi.wasiImport })
  wasi.initialize(inst)
  const e = inst.exports
  const loaded = e.kv_open()
  return {
    loaded,
    run(line) {
      const bytes = enc.encode(line)
      const p = e.kv_alloc(bytes.length)
      new Uint8Array(e.memory.buffer, p, bytes.length).set(bytes)
      const r = e.kv_exec(p, bytes.length)
      e.kv_free(p)
      return dec.decode(new Uint8Array(e.memory.buffer, r, e.kv_reply_len()))
    },
    walBytes() {
      const f = dir.dir.contents.get('kvstore.wal')
      return f ? new Uint8Array(f.data) : new Uint8Array()
    },
    close: () => e.kv_close(),
  }
}
