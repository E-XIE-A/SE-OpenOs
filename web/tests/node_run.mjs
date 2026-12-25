// Runs the WebAssembly module in Node, without a page: node node_run.mjs "command line" [disk image] [seconds]
// Prints what the guest prints, then the speed. For measurements; the browser test is the real one.
import { readFileSync } from 'node:fs';
const [append = '', disk = '', seconds = '120'] = process.argv.slice(2);
const here = new URL('.', import.meta.url);
let w, pending = false, flushes = 0;
const out = [];
const host = {
  now: () => performance.now(), utc: () => Date.now() / 1000, serial: (c) => out.push(c),
  random: (p, n) => crypto.getRandomValues(new Uint8Array(w.memory.buffer, p, n)), flush: () => { pending = true; flushes++; },
};
const module = new WebAssembly.Module(readFileSync(new URL(process.env.WASM ?? '../build/emu.wasm', here)));
w = new WebAssembly.Instance(module, { host }).exports;
const put = (bytes) => { const p = w.allocate(bytes.length); new Uint8Array(w.memory.buffer, p, bytes.length).set(bytes); return p; };
const elf = readFileSync(new URL('../../kernel/kernel.elf', here)), image = disk ? readFileSync(disk) : null;
const text = put(new TextEncoder().encode(append + '\0')), kernel = put(elf), saved = image ? put(image) : 0, ram = w.allocate(128 << 20);
const problem = w.start(ram, 128 << 20, kernel, elf.length, text, saved, image ? image.length : 0);
if (problem) throw new Error('it does not start');
const show = () => { if (out.length) process.stdout.write(Buffer.from(out.splice(0))); };
const start = performance.now();
let busy = 0, state = 0;
while (performance.now() - start < seconds * 1000) {
  const t = performance.now();
  state = w.run(t + 8);
  busy += performance.now() - t;
  show();
  if (state >= 2) break;
  if (pending) { pending = false; for (let b; (b = w.changed_block(0)) >= 0;) w.block_saved(b); w.flushed(1); continue; }
  if (state === 1) await new Promise((r) => setTimeout(r, Math.min(1000, Math.max(0, w.wake() - performance.now()))));
}
show();
console.log(`wasm: ${(w.instructions() / 1e6).toFixed(0)} million instructions in ${(busy / 1000).toFixed(2)} s: ${(w.instructions() / busy / 1000).toFixed(0)} million per second; ${flushes} flushes; state ${state}`);
