// kvstore playground: terminal + live view of the binary write-ahead log.
import { boot } from './engine.js'

const KEY = 'kvstore-playground-wal'
const $ = (id) => document.getElementById(id)
const out = $('out')
const input = $('cmd')
let module = null
let kv = null
let shownRecords = 0
const history = []
let histPos = 0

function print(text, cls) {
  const div = document.createElement('div')
  div.className = cls
  div.textContent = text
  out.appendChild(div)
  out.scrollTop = out.scrollHeight
}

// --- WAL persistence in localStorage (base64) ----------------------------------------
function saveWal(bytes) {
  try {
    let s = ''
    for (let i = 0; i < bytes.length; i += 0x8000) s += String.fromCharCode(...bytes.subarray(i, i + 0x8000))
    localStorage.setItem(KEY, btoa(s))
  } catch { /* storage blocked or full: keep it in memory only */ }
}
function loadWal() {
  try {
    const s = localStorage.getItem(KEY)
    return s ? Uint8Array.from(atob(s), (c) => c.charCodeAt(0)) : null
  } catch { return null }
}

// --- decode the log the same way Store::replay_wal reads it --------------------------
function decode(bytes) {
  const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength)
  const dec = new TextDecoder()
  const recs = []
  let pos = 0
  while (pos < bytes.length) {
    const start = pos
    if (pos + 9 > bytes.length) { recs.push({ torn: true, size: bytes.length - start }); break }
    const op = String.fromCharCode(bytes[pos])
    const kl = view.getUint32(pos + 1, true)
    const vl = view.getUint32(pos + 5, true)
    pos += 9
    if (pos + kl + vl > bytes.length) { recs.push({ torn: true, size: bytes.length - start }); break }
    const key = dec.decode(bytes.subarray(pos, pos + kl))
    const value = dec.decode(bytes.subarray(pos + kl, pos + kl + vl))
    pos += kl + vl
    recs.push({ op, key, value, size: pos - start })
  }
  return recs
}

function renderWal(bytes, { highlightNew = true } = {}) {
  const recs = decode(bytes)
  const full = recs.filter((r) => !r.torn).length
  $('wal-meta').textContent = `${bytes.length.toLocaleString()} bytes · ${full} record${full === 1 ? '' : 's'}`
  const box = $('records')
  box.innerHTML = ''
  if (!recs.length) {
    box.innerHTML = '<div class="empty">Empty. Run a SET and its record appears here before it reaches memory.</div>'
  }
  recs.forEach((r, i) => {
    const row = document.createElement('div')
    row.className = 'rec' + (r.torn ? ' torn' : '') + (highlightNew && i >= shownRecords ? ' new' : '')
    const cells = [
      ['n', String(i + 1)],
      ['op ' + (r.torn ? '' : r.op), r.torn ? '?' : r.op],
      ['kv', ''],
      ['bytes', `${r.size} B`],
    ].map(([cls, text]) => {
      const span = document.createElement('span')
      span.className = cls
      span.textContent = text
      return span
    })
    const kvCell = cells[2]
    if (r.torn) kvCell.textContent = `torn record (${r.size} bytes): ignored on replay`
    else if (r.op === 'S') {
      const eq = document.createElement('i')
      eq.textContent = ' = '
      kvCell.append(r.key, eq, r.value)
    } else kvCell.textContent = r.key
    row.append(...cells)
    box.appendChild(row)
  })
  box.scrollTop = box.scrollHeight
  shownRecords = recs.length
  saveWal(bytes)
}

// --- process lifecycle --------------------------------------------------------------
async function start(walBytes, reason) {
  try {
    const t = performance.now()
    kv = await boot(module, walBytes)
    const ms = (performance.now() - t).toFixed(1)
    const after = kv.walBytes()
    if (reason) print(`${reason}: replayed the log in ${ms} ms, ${kv.loaded} key${kv.loaded === 1 ? '' : 's'} in memory` +
      (walBytes && after.length < walBytes.length ? `; cut off ${walBytes.length - after.length} torn bytes` : ''), 'sys')
    renderWal(after, { highlightNew: false })
    $('status').textContent = `${kv.loaded} key${kv.loaded === 1 ? '' : 's'} · running`
  } catch (e) {
    print(`the store stopped: ${e.message}`, 'err')
    $('status').textContent = 'stopped'
  }
}

function exec(line) {
  line = line.trim()
  if (!line) return
  history.push(line)
  histPos = history.length
  print(line, 'in')
  let reply
  try {
    reply = kv.run(line)
  } catch (e) {
    print(`the store stopped: ${e.message}. Press Restart.`, 'err')
    return
  }
  const cls = reply.startsWith('-ERR') ? 'err' : reply.startsWith('$') ? 'val' : 'ok'
  print(reply, cls)
  renderWal(kv.walBytes())
  const n = kv.run('SIZE').slice(1)
  $('status').textContent = `${n} key${n === '1' ? '' : 's'} · running`
}

$('form').addEventListener('submit', (e) => {
  e.preventDefault()
  exec(input.value)
  input.value = ''
})
input.addEventListener('keydown', (e) => {
  if (e.key === 'ArrowUp' && histPos > 0) { input.value = history[--histPos]; e.preventDefault() }
  if (e.key === 'ArrowDown') { histPos = Math.min(history.length, histPos + 1); input.value = history[histPos] || '' }
})
$('chips').addEventListener('click', (e) => {
  const cmd = e.target.closest('button')?.dataset.cmd
  if (cmd) { exec(cmd); input.focus() }
})
$('restart').addEventListener('click', () => start(kv.walBytes(), 'Restarted'))
$('compact').addEventListener('click', () => exec('COMPACT'))
$('crash').addEventListener('click', () => {
  // Power cut halfway through "SET crash-test lost": header and part of the key written.
  const bytes = kv.walBytes()
  const enc = new TextEncoder()
  const key = enc.encode('crash-test')
  const val = enc.encode('lost')
  const rec = new Uint8Array(9 + key.length + val.length)
  const v = new DataView(rec.buffer)
  rec[0] = 83 // 'S'
  v.setUint32(1, key.length, true)
  v.setUint32(5, val.length, true)
  rec.set(key, 9)
  rec.set(val, 9 + key.length)
  const torn = new Uint8Array([...bytes, ...rec.subarray(0, 9 + 4)])
  print('SET crash-test lost', 'in')
  print('⚡ power lost while writing that record (13 of 23 bytes reached the log)', 'err')
  renderWal(torn)
  setTimeout(() => start(torn, 'Rebooted after crash'), 900)
})
$('reset').addEventListener('click', async () => {
  out.innerHTML = ''
  try { localStorage.removeItem(KEY) } catch { /* ignore */ }
  await start(null, null)
  print('Fresh store. Try SET user:1 Bereket', 'sys')
})

;(async () => {
  try {
    const res = await fetch('kvstore.wasm')
    const bytes = await res.arrayBuffer()
    $('wasm-size').textContent = `${Math.round(bytes.byteLength / 1024)} KB`
    module = await WebAssembly.compile(bytes)
  } catch (e) {
    $('status').textContent = 'could not load'
    print(`Could not load the WebAssembly module: ${e.message}`, 'err')
    return
  }
  const saved = loadWal()
  await start(saved, saved ? 'Started' : null)
  if (!saved) print('Store started (empty). Type a command or tap one below.', 'sys')
  input.disabled = false
  input.focus({ preventScroll: true })
})()
