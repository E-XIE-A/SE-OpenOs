/* The page around the emulator: draws its picture, passes on fingers, mouse and keys, and has the menu.
 * The emulator itself is in engine.js, which runs in a worker. This also has to work in a closed-off
 * frame: without a database, a service worker, downloads or reloading. */
'use strict';
(() => {
  const $ = (id) => document.getElementById(id);
  const VERSION = '@VERSION@', packed = window.seOpenosFiles;     /* set when everything is in one file */
  const test = window.seOpenosTest || {};                         /* set by tests/, never by a link */
  const canvas = $('screen'), paper = canvas.getContext('2d', { alpha: false });
  const PHONE = [375, 667], SMALLEST = [320, 480], LARGEST = [1280, 1600];
  const attempt = (action, otherwise) => { try { return action(); } catch (error) { return otherwise; } };
  const framed = attempt(() => self !== top, true);
  let send = null, worker = null, state = 'loading', keeps = true, width = 0, height = 0, scale = 1;
  const seen = window.seOpenos = { version: VERSION, text: '', pictures: 0, state: () => state, size: () => [width, height], post: (m) => send(m) };

  /* ---- messages that cover everything ---- */
  function cover(text, button, action) {
    $('cover').hidden = false;
    $('cover').classList.toggle('busy', !button);
    $('cover-text').textContent = text;
    $('cover-button').hidden = !button;
    $('cover-button').textContent = button || '';
    $('cover-button').onclick = action || null;
    if (button) $('cover-button').focus();
  }
  function end() {
    if (worker) { worker.onerror = null; worker.terminate(); }
    worker = send = null;
  }
  function stop(text, button = 'Start again') {
    lift();
    state = 'stopped';
    end();
    closeMenu();
    cover(text, button, launch);
  }
  function note(text, seconds = 12) {
    $('strip-note').textContent = text;
    clearTimeout(note.timer);
    note.timer = setTimeout(() => { $('strip-note').textContent = ''; }, seconds * 1000);
  }

  /* ---- size: a phone's screen is filled, on a bigger one the picture is as big as a phone ----
   * The guest gets its size when it starts and keeps it. Later changes of the window only scale the picture. */
  const isPhone = () => matchMedia('(pointer: coarse)').matches && Math.min(innerWidth, innerHeight) <= 500;
  const clamp = (v, low, high) => Math.max(low, Math.min(high, Math.floor(v)));
  function bestSize() {
    if (test.size) return test.size;
    if (!isPhone()) return PHONE;
    let [w, h] = [$('stage').clientWidth, $('stage').clientHeight];
    if (w > h) [w, h] = [Math.min(screen.width, screen.height), Math.max(screen.width, screen.height) - $('strip').offsetHeight];   /* held sideways */
    return [clamp(w, SMALLEST[0], LARGEST[0]), clamp(h, SMALLEST[1], LARGEST[1])];
  }
  function fit() {
    const desk = !isPhone(), room = $('room');
    document.body.classList.toggle('desk', desk);
    if (!width) return;
    const w = desk ? room.clientWidth : $('stage').clientWidth, h = desk ? room.clientHeight - $('strip').offsetHeight - 16 : $('stage').clientHeight;
    scale = Math.max(0.1, Math.min(w / width, h / height, desk ? 1 : 4));
    if (!desk && scale > 1 && scale < 1.02) scale = 1;            /* a point or two of border is better than a blur */
    canvas.classList.toggle('smooth', !Number.isInteger(scale * devicePixelRatio));
    canvas.style.width = `${width * scale}px`;
    canvas.style.height = `${height * scale}px`;
  }

  /* ---- fingers, mouse, keys ---- */
  let finger = null, last = [0, 0];
  function place(event) {
    const box = canvas.getBoundingClientRect();
    const at = (v, size, n) => Math.ceil(clamp(v * n / size, 0, n - 1) * 32768 / n);
    last = [at(event.clientX - box.left, box.width, width), at(event.clientY - box.top, box.height, height)];
    return last;
  }
  function point(event, down) {
    const [x, y] = event ? place(event) : last;
    if (send && state === 'running') { seen.touched = performance.now(); send({ type: 'pointer', x, y, down }); }
  }
  function lift() { if (finger !== null) { finger = null; point(null, false); } }
  const stage = $('stage');
  stage.addEventListener('pointerdown', (event) => {
    if (finger !== null || event.button > 0 || !width) return;    /* one finger at a time */
    finger = event.pointerId;
    attempt(() => stage.setPointerCapture(finger));               /* the finger may be gone already */
    canvas.focus({ preventScroll: true });
    point(event, true);
  });
  stage.addEventListener('pointermove', (event) => {
    if (!width) return;
    if (event.pointerId === finger) point(event, true);
    else if (finger === null && event.pointerType === 'mouse') point(event, false);
  });
  for (const kind of ['pointerup', 'pointercancel', 'lostpointercapture']) stage.addEventListener(kind, (event) => {
    if (event.pointerId !== finger) return;
    finger = null;
    point(kind === 'pointerup' ? event : null, false);
  });
  /* No scrolling, zooming, magnifying glass or menu of the browser. */
  for (const kind of ['touchstart', 'touchmove', 'touchend']) stage.addEventListener(kind, (event) => { if (event.cancelable) event.preventDefault(); }, { passive: false });
  for (const kind of ['gesturestart', 'contextmenu', 'dblclick', 'selectstart']) document.addEventListener(kind, (event) => event.preventDefault());
  document.addEventListener('touchmove', (event) => { if (event.cancelable && !$('panel').contains(event.target)) event.preventDefault(); }, { passive: false });

  /* From the names of keys in a browser to the numbers of virtio-input. */
  const codes = {};
  ('Escape Digit1 Digit2 Digit3 Digit4 Digit5 Digit6 Digit7 Digit8 Digit9 Digit0 Minus Equal Backspace Tab KeyQ KeyW KeyE KeyR KeyT KeyY KeyU KeyI KeyO KeyP ' +
   'BracketLeft BracketRight Enter ControlLeft KeyA KeyS KeyD KeyF KeyG KeyH KeyJ KeyK KeyL Semicolon Quote Backquote ShiftLeft Backslash KeyZ KeyX KeyC KeyV ' +
   'KeyB KeyN KeyM Comma Period Slash ShiftRight NumpadMultiply AltLeft Space CapsLock F1 F2 F3 F4 F5 F6 F7 F8 F9 F10 NumLock ScrollLock Numpad7 Numpad8 ' +
   'Numpad9 NumpadSubtract Numpad4 Numpad5 Numpad6 NumpadAdd Numpad1 Numpad2 Numpad3 Numpad0 NumpadDecimal').split(' ').forEach((name, i) => { codes[name] = i + 1; });
  Object.assign(codes, { F11: 87, F12: 88, NumpadEnter: 96, ControlRight: 97, NumpadDivide: 98, AltRight: 100, Home: 102, ArrowUp: 103, PageUp: 104,
    ArrowLeft: 105, ArrowRight: 106, End: 107, ArrowDown: 108, PageDown: 109, Insert: 110, Delete: 111 });
  const held = new Set();
  function key(event, down) {
    const code = codes[event.code];
    if (!code || state !== 'running' || !$('menu').hidden) return;
    if (event.metaKey || ['F5', 'F11', 'F12'].includes(event.code)) return;     /* these belong to the browser */
    event.preventDefault();
    if (down) held.add(code); else if (!held.delete(code)) return;
    send({ type: 'key', code, down });
  }
  addEventListener('keydown', (event) => key(event, true));
  addEventListener('keyup', (event) => key(event, false));
  function letGo() {
    if (send) for (const code of held) send({ type: 'key', code, down: false });
    held.clear();
    lift();
  }
  addEventListener('blur', letGo);

  /* ---- the menu ---- */
  function menu(text, items) {
    $('menu-text').textContent = text;
    $('menu-items').replaceChildren(...items.map(([label, action, danger]) => {
      const button = document.createElement('button');
      button.type = 'button';
      button.textContent = label;
      if (danger) button.className = 'danger';
      button.onclick = action;
      return button;
    }));
    $('menu').hidden = false;
    $('menu-items').firstElementChild.focus();
  }
  function closeMenu() { $('menu').hidden = true; if (state === 'running') canvas.focus({ preventScroll: true }); }
  function openMenu() {
    if (state !== 'running') return;
    letGo();
    const items = [['Go on', closeMenu], ['Start again', () => { closeMenu(); restart(); }]];
    if (!framed) items.push(['Save the disk as a file', () => { menu('Making the file', [['Cancel', closeMenu]]); send({ type: 'export' }); }]);
    if (keeps) items.push(['Load a disk file', () => { $('file').value = ''; $('file').click(); }],
      ['Erase everything', () => menu('This deletes all your files in SE OpenOS and starts with a new disk. It cannot be undone.', [
        ['Keep my files', closeMenu],
        ['Erase everything', () => { closeMenu(); cover('Erasing'); state = 'replacing'; send({ type: 'replace', data: null }); }, true]]), true]);
    menu(`Alpha ${VERSION.split('-')[0]}. ${keeps ? 'Your files are kept in this browser, on this device.' : 'Files are not kept here: they are gone when the page closes.'}`, items);
  }
  $('strip').onclick = openMenu;
  $('menu').addEventListener('pointerdown', (event) => { if (event.target === $('menu')) closeMenu(); });
  addEventListener('keydown', (event) => { if (event.key === 'Escape' && !$('menu').hidden) { closeMenu(); event.stopPropagation(); } }, true);
  function restart() {
    [width, height] = bestSize();
    cover('Starting');
    state = 'starting';
    send({ type: 'restart', width, height });
  }
  $('file').onchange = async () => {
    const file = $('file').files[0];
    if (!file) return;
    if (file.size > 64 << 20 || file.size % 4096 || !file.size) { menu('This is not a disk of SE OpenOS that fits in here.', [['Go on', closeMenu]]); return; }
    const data = await file.arrayBuffer();
    menu(`${file.name}\nThis disk replaces the one that is in use now, with all files on it.`, [
      ['Keep my files', closeMenu],
      ['Replace them', () => { closeMenu(); cover('Storing the disk'); state = 'replacing'; send({ type: 'replace', data }, [data]); }, true]]);
  };
  function offer(data) {                    /* a file for the user: a phone may want to share it, a PC saves it */
    const name = `se-openos-${new Date().toISOString().slice(0, 10)}.img`;
    const file = new File([data], name, { type: 'application/octet-stream' });
    const save = () => {
      const link = document.createElement('a');
      link.href = URL.createObjectURL(file);
      link.download = name;
      link.click();
      setTimeout(() => URL.revokeObjectURL(link.href), 60000);
      closeMenu();
    };
    if (!isPhone() || !navigator.canShare || !navigator.canShare({ files: [file] })) { save(); return; }
    menu(`${name}, ${Math.round(file.size / 1048576)} MB`, [
      ['Save', () => navigator.share({ files: [file] }).then(closeMenu, (error) => { if (error.name !== 'AbortError') save(); })],
      ['Cancel', closeMenu]]);
  }

  /* ---- what the engine says ---- */
  const said = {
    ready() {},
    picture(m) {
      if (state === 'starting') { state = 'running'; $('cover').hidden = true; seen.started = performance.now(); canvas.focus({ preventScroll: true }); }
      if (m.width !== canvas.width || m.height !== canvas.height) { canvas.width = m.width; canvas.height = m.height; }
      if (m.width !== width || m.height !== height) { [width, height] = [m.width, m.height]; fit(); }
      paper.putImageData(new ImageData(new Uint8ClampedArray(m.pixels), m.width, m.rows), 0, m.first);
      seen.pictures++;
      seen.shown = performance.now();
      if (send) send({ type: 'drawn' });
    },
    text(m) { seen.text = (seen.text + m.text).slice(-200000); },
    off() { lift(); state = 'off'; cover(keeps ? 'SE OpenOS is switched off. Your files are safe.' : 'SE OpenOS is switched off.', 'Switch on', restart); },
    failed(m) { stop(m.why === 'memory' ? 'There is not enough free memory. Close other pages and try again.' : `SE OpenOS had to stop.\n${m.why}`); },
    taken() { stop('SE OpenOS was opened in another tab or window, and the files can only be used in one place.', 'Use it here'); },
    temporary() { keeps = false; note('Files are not kept here.', 30); },
    unsaved() { note('The browser did not store the last changes.', 60); },
    refreshed() { note('The programs were updated.'); },
    notice(m) { if (state === 'replacing') { state = 'running'; $('cover').hidden = true; } menu(m.text, [['Go on', closeMenu]]); },
    export(m) { if (!$('menu').hidden) offer(m.data); },
    replaced() { launch(); },
    measured(m) { seen.measured = m; },
  };
  const hear = (message) => said[message.type](message);

  /* ---- loading and starting ---- */
  const decode = (text) => Uint8Array.from(atob(text), (c) => c.charCodeAt(0)).buffer;
  async function file(name) {
    if (packed) return decode($(`file-${name}`).textContent);
    const answer = await fetch(name);
    if (!answer.ok) throw new Error(`${name}: ${answer.status}`);
    return answer.arrayBuffer();
  }
  function inPage() {                       /* no worker: the same code, but drawing has to wait for it */
    let live = true;
    const receive = window.seOpenosEngine((message) => setTimeout(() => { if (live) hear(message); }));
    send = (message) => { receive(message); };
    worker = { terminate: () => { live = false; receive({ type: 'leave' }); } };
  }
  function inWorker() {
    const url = packed ? URL.createObjectURL(new Blob([$('engine').textContent], { type: 'text/javascript' })) : 'engine.js';
    return new Promise((yes, no) => {
      const timer = setTimeout(() => no(new Error('no answer')), 5000);
      worker = new Worker(url);
      worker.onmessage = (event) => { if (event.data.type === 'ready') { clearTimeout(timer); yes(); } else hear(event.data); };
      worker.onerror = (event) => {
        event.preventDefault();
        no(new Error('no worker'));
        if (state !== 'loading' && state !== 'stopped') said.failed({ why: event.message || 'The worker ended.' });
      };
      send = (message, moved) => worker.postMessage(message, moved || []);
    });
  }
  async function begin() {
    if (typeof WebAssembly !== 'object' || typeof WebAssembly.instantiate !== 'function') {
      cover('This browser cannot run SE OpenOS, because it has no WebAssembly. An up-to-date browser has it, unless a protection mode switches it off.');
      $('cover').classList.remove('busy');
      state = 'stopped';
      return;
    }
    const [wasm, system] = await Promise.all([file('emu.wasm'), file('system.bin')]);
    if (!test.noWorker) try { await inWorker(); } catch (error) { end(); }
    if (!send) {
      if (!window.seOpenosEngine) await new Promise((yes, no) => { const s = document.createElement('script'); s.src = 'engine.js'; s.onload = yes; s.onerror = no; document.head.append(s); });
      inPage();
    }
    state = 'starting';
    keeps = !test.temporary;
    [width, height] = bestSize();
    fit();
    if (channel) channel.postMessage('opened');
    send({ type: 'start', wasm, system, version: VERSION, width, height, append: test.append || '', keep: keeps }, [wasm, system]);
    attempt(() => navigator.storage.persist().catch(() => {}));
    if (document.hidden) send({ type: 'pause' });
  }
  function launch() {                       /* the first start, and every later one that begins from nothing */
    end();
    state = 'loading';
    cover('Starting');
    begin().catch((error) => stop(navigator.onLine === false && !packed ? 'There is no connection, and this page is not stored on the device yet.' : `The page could not be loaded.\n${error.message}`, 'Try again'));
  }
  /* The page that was opened last has the files; the others stop. The engine makes sure of it as well. */
  const channel = attempt(() => new BroadcastChannel('se-openos'), null);
  if (channel) channel.onmessage = () => { if (send && keeps && state !== 'stopped') said.taken(); };

  document.addEventListener('visibilitychange', () => {
    if (document.hidden) letGo();
    if (send && state !== 'loading') send({ type: document.hidden ? 'pause' : 'resume' });
  });
  addEventListener('pagehide', () => { if (send && state !== 'loading') send({ type: 'pause' }); });
  addEventListener('pageshow', () => { if (send && state !== 'loading' && !document.hidden) send({ type: 'resume' }); });
  addEventListener('resize', fit);
  if (window.visualViewport) visualViewport.addEventListener('resize', fit);

  if (!packed && location.protocol.startsWith('http')) attempt(() => navigator.serviceWorker.register('sw.js').catch(() => {}));
  fit();
  launch();
})();
