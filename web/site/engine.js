/* The engine: the emulator, its clock and its disk. It normally runs in a worker, and page.js talks to
 * it by messages. Where a browser allows no worker, the page calls it directly. */
'use strict';
function seOpenosEngine(post) {
  const BLOCK = 4096, BUSY = 0, IDLE = 1, OFF = 2, RESET = 3;
  let w, place = {}, size, settings;
  let paused = false, stopped = true, asked = false, saving = null, drawn = true, timer = 0, printed = [];
  const again = new MessageChannel();
  again.port1.onmessage = () => step();

  const memory = (from, n) => new Uint8Array(w.memory.buffer, from, n);
  const host = {
    now: () => performance.now(),
    utc: () => Date.now() / 1000 - new Date().getTimezoneOffset() * 60,      /* the time of the place: clock=local */
    serial: (c) => { printed.push(c); },
    random: (to, n) => { crypto.getRandomValues(memory(to, n)); },
    flush: () => { asked = true; },
  };

  /* ---- the disk in the browser's database ----
   * "blocks" holds every 4 KiB block that is not all zeros. "about" says what disk it is, and which
   * page uses it: the page that was opened last. Another one must not write any more. */
  const me = String(Math.random()).slice(2) + Date.now();
  let db = null;
  const done = (request) => new Promise((yes, no) => { request.onsuccess = () => yes(request.result); request.onerror = () => no(request.error); });
  const finished = (change) => new Promise((yes, no) => { change.oncomplete = () => yes(); change.onabort = change.onerror = () => no(change.error || new Error('the browser refused')); });
  const begin = () => db.transaction(['blocks', 'about'], 'readwrite', { durability: 'strict' });
  async function open() {
    const request = indexedDB.open('se-openos', 1);
    request.onupgradeneeded = () => { request.result.createObjectStore('blocks'); request.result.createObjectStore('about'); };
    request.onblocked = () => {};
    db = await done(request);
    db.onversionchange = () => db.close();
  }
  async function owned(change) {
    if (await done(change.objectStore('about').get('owner')) === me) return true;
    change.abort();
    return false;
  }
  async function load() {                   /* { size, system, blocks: Map } or null for a new disk */
    const change = begin(), about = change.objectStore('about'), blocks = change.objectStore('blocks');
    about.put(me, 'owner');
    const [disk, keys, values] = await Promise.all([done(about.get('disk')), done(blocks.getAllKeys()), done(blocks.getAll())]);
    await finished(change);
    return disk ? { ...disk, keys, values } : null;
  }
  /* Stores all changed blocks in one step: after a sudden end there are all of them or none. */
  async function store() {
    if (!db) { for (let b; (b = w.changed_block(0)) >= 0;) w.block_saved(b); return true; }
    const taken = [];
    for (let b = 0; (b = w.changed_block(b)) >= 0; b++) { taken.push([b, memory(place.disk + b * BLOCK, BLOCK).slice()]); w.block_saved(b); }
    if (!taken.length) return true;
    try {
      const change = begin(), end = finished(change);
      end.catch(() => {});
      if (!await owned(change)) { stopped = true; post({ type: 'taken' }); return false; }
      const blocks = change.objectStore('blocks');
      for (const [b, bytes] of taken) blocks.put(bytes, b);
      change.objectStore('about').put({ size, system: settings.version }, 'disk');
      await end;
      return true;
    } catch (error) {
      for (const [b] of taken) w.block_changed(b);
      post({ type: 'unsaved', why: String(error && error.message || error) });
      return false;
    }
  }
  function save() {                         /* one after the other */
    const last = saving;
    const mine = (async () => { if (last) await last; return store(); })();
    saving = mine;
    mine.finally(() => { if (saving === mine) saving = null; });
    return mine;
  }

  /* ---- running ---- */
  function next(ms) {
    clearTimeout(timer);
    timer = 0;
    if (ms < 1) again.port2.postMessage(0); else timer = setTimeout(step, Math.min(ms, 1000));
  }
  function show() {
    if (!drawn || stopped) return;          /* the page is still busy with the last picture */
    const pixels = w.picture();
    if (!pixels) return;
    const width = w.width(), first = w.first_row(), rows = w.end_row() - first;
    const copy = memory(pixels + first * width * 4, rows * width * 4).slice().buffer;
    drawn = false;
    post({ type: 'picture', width, height: w.height(), first, rows, pixels: copy }, [copy]);
  }
  function print() {
    if (!printed.length) return;
    post({ type: 'text', text: String.fromCharCode(...printed.splice(0, 30000)) });
  }
  let steps = 0;                            /* only the latest chain of steps goes on */
  async function step() {
    if (paused || stopped) return;
    let state;
    try { state = w.run(performance.now() + 8); } catch (error) { fail(error); return; }
    print();
    show();
    if (asked) { asked = false; save().then((ok) => { if (!stopped) { w.flushed(ok ? 1 : 0); next(0); } }); }
    if (state === BUSY) next(0);
    else if (state === IDLE) next(w.wake() - performance.now());
    else {
      stopped = true;
      const chain = ++steps;
      await save();
      if (chain !== steps) return;
      if (state === RESET) begin_again(); else post({ type: 'off' });
    }
  }
  function fail(error) { stopped = true; post({ type: 'failed', why: String(error && error.message || error) }); }
  function text(at) { const bytes = memory(at, 200); return String.fromCharCode(...bytes.subarray(0, bytes.indexOf(0))); }
  function begin_again() {
    const line = new TextEncoder().encode(`screen=${settings.width}x${settings.height} clock=local${settings.append ? ' ' + settings.append : ''}\0`);
    memory(place.line, 256).set(line.subarray(0, 255));
    steps++;
    asked = false;
    drawn = true;
    const problem = w.start(place.ram, place.ramSize, place.kernel, place.kernelSize, place.line, place.disk, size);
    if (problem) { fail(new Error(text(problem))); return; }
    stopped = false;
    if (!paused) next(0);
  }

  /* ---- starting ---- */
  async function start(message) {
    settings = message;
    let bytes = message.wasm;
    w = (await WebAssembly.instantiate(bytes, { host })).instance.exports;
    bytes = message.wasm = null;
    const allocate = (n) => { const p = w.allocate(n); if (!p) throw new Error('memory'); return p; };
    const system = new Uint8Array(message.system), head = new DataView(message.system);
    const [kernelPacked, kernelSize, diskPacked, freshSize] = [0, 4, 8, 12].map((at) => head.getUint32(at, true));
    place.line = allocate(256);
    const packed = allocate(system.length);
    memory(packed, system.length).set(system);
    message.system = null;
    place.kernel = allocate(kernelSize);
    place.kernelSize = kernelSize;
    if (w.inflate(packed + 16, kernelPacked, place.kernel, kernelSize) !== kernelSize) throw new Error('A file of this page is damaged. Load it again.');
    const unpackDisk = (to) => { if (w.inflate(packed + 16 + kernelPacked, diskPacked, to, freshSize) !== freshSize) throw new Error('A file of this page is damaged. Load it again.'); };

    let old = null;
    if (message.keep) {
      try { await open(); old = await load(); } catch (error) { db = null; post({ type: 'temporary' }); }
    } else post({ type: 'temporary' });
    size = old ? old.size : freshSize;
    place.disk = allocate(size);
    for (const mib of [128, 96, 64]) {      /* an old phone, or many other pages */
      place.ramSize = mib << 20;
      if ((place.ram = w.allocate(place.ramSize))) break;
    }
    if (!place.ram) throw new Error('memory');
    if (old) {
      old.keys.forEach((b, i) => { if ((b + 1) * BLOCK <= size) memory(place.disk + b * BLOCK, BLOCK).set(old.values[i]); });
      if (old.system !== message.version && freshSize <= place.ramSize) {
        try {                               /* the RAM is not in use yet: room for a new disk to compare with */
          unpackDisk(place.ram);
          const before = memory(place.disk, size).slice();
          let changed = 0;
          try { changed = sefs.refresh(new sefs.Image(memory(place.disk, size)), new sefs.Image(memory(place.ram, freshSize))); }
          catch (error) { memory(place.disk, size).set(before); throw error; }
          if (changed) post({ type: 'refreshed', files: changed });
          place.compare = before;
        } catch (error) { post({ type: 'notice', text: 'The programs on the disk are from another version and could not be replaced.' }); }
      }
    } else {
      unpackDisk(place.disk);
    }
    begin_again();
    if (stopped) return;
    /* Everything on a new disk still has to be stored, and what refresh() changed. */
    const now = memory(place.disk, size), was = place.compare;
    if (!old || was) for (let b = 0; b * BLOCK < size; b++) {
      const block = now.subarray(b * BLOCK, (b + 1) * BLOCK);
      if (was ? !block.every((v, i) => v === was[b * BLOCK + i]) : block.some((v) => v)) w.block_changed(b);
    }
    delete place.compare;
    if (!old || was) save();
  }

  async function replace(bytes) {           /* the whole disk; null: a new one. The page loads itself again afterwards */
    stopped = true;
    if (saving) await saving;
    const change = begin(), end = finished(change), blocks = change.objectStore('blocks'), about = change.objectStore('about');
    blocks.clear();
    about.delete('disk');
    if (bytes) {
      for (let b = 0; b * BLOCK < bytes.length; b++) {
        const block = bytes.slice(b * BLOCK, (b + 1) * BLOCK);
        if (block.some((v) => v)) blocks.put(block, b);
      }
      about.put({ size: bytes.length, system: 'unknown' }, 'disk');
    }
    await end;
  }

  const actions = {
    start: (m) => start(m).catch((error) => fail(error)),
    pointer: (m) => { if (!stopped) w.pointer(m.x, m.y, m.down ? 1 : 0); },
    key: (m) => { if (!stopped) w.key(m.code, m.down ? 1 : 0); },
    type: (m) => { if (!stopped) for (const c of m.text) w.type(c.charCodeAt(0)); },
    drawn: () => { drawn = true; if (!paused) show(); },
    pause: () => { if (paused) return; paused = true; clearTimeout(timer); if (!stopped) save(); },
    resume: () => { if (!paused) return; paused = false; if (stopped) return; drawn = true; w.redraw(); next(0); },
    restart: async (m) => { stopped = true; if (m.width) Object.assign(settings, { width: m.width, height: m.height }); await save(); begin_again(); },
    export: async () => { await save(); const copy = memory(place.disk, size).slice().buffer; post({ type: 'export', data: copy }, [copy]); },
    replace: async (m) => {
      try {
        const bytes = m.data && new Uint8Array(m.data);
        if (bytes) new sefs.Image(bytes.slice());           /* says why when it is not a disk */
        if (!db) throw new sefs.Problem('This browser keeps nothing, so there is no place for another disk.');
        await replace(bytes);
        post({ type: 'replaced' });
      } catch (error) {
        post({ type: 'notice', text: error instanceof sefs.Problem ? error.message : 'The browser did not store the disk. The old one is still there.' });
        if (stopped) { stopped = false; next(0); }
      }
    },
    leave: () => { paused = stopped = true; clearTimeout(timer); },
    measure: () => post({ type: 'measured', instructions: w ? w.instructions() : 0, now: performance.now() }),
  };
  return (message) => actions[message.type](message);
}
if (typeof document === 'undefined') {
  const receive = seOpenosEngine((message, moved) => self.postMessage(message, moved || []));
  self.onmessage = (event) => receive(event.data);
  self.postMessage({ type: 'ready' });
}
