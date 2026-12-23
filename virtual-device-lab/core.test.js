'use strict';
const test = require('node:test');
const assert = require('node:assert/strict');
const OS = require('./core.js');
test('clean boot starts every core service within RAM budget', () => {
  const m = OS.createMachine(); assert.equal(OS.boot(m).ok, true); assert.equal(m.state, 'READY');
  assert.ok(m.memoryUsed <= OS.RAM_MB); assert.ok(OS.SERVICES.every(s => m.services[s] === 'RUNNING'));
  assert.ok(OS.check(m).every(x => x.passed));
});
test('injected service failure enters safe recovery', () => {
  const m = OS.createMachine(); OS.injectFault(m, 'settings');
  assert.equal(OS.boot(m).ok, false); assert.equal(m.state, 'RECOVERY'); assert.equal(m.memoryUsed, 0);
  assert.ok(OS.check(m).every(x => x.passed)); assert.equal(OS.recover(m).ok, true); assert.equal(m.state, 'OFF');
});
test('shell reports status, services, memory and virtual files', () => {
  const m = OS.createMachine(); OS.boot(m);
  assert.match(OS.command(m, 'status'), /state=READY/); assert.match(OS.command(m, 'ps'), /launcher RUNNING/);
  assert.match(OS.command(m, 'free'), /total=512MB/); assert.match(OS.command(m, 'cat /etc/os-release'), /SE OpenOS/);
});
test('unknown service fault is rejected and reset is safe', () => {
  const m = OS.createMachine(); assert.equal(OS.injectFault(m, 'bluetooth').ok, false);
  OS.boot(m); OS.reset(m); assert.equal(m.state, 'OFF'); assert.equal(m.memoryUsed, 0);
});
test('cat never exposes JavaScript internals', () => {
  const m = OS.createMachine();
  for (const name of ['toString', 'constructor', '__proto__', '']) assert.match(OS.command(m, `cat ${name}`), /file not found$/);
});
test('meminfo and free agree before and after boot', () => {
  const m = OS.createMachine();
  for (const step of [() => {}, () => OS.boot(m)]) {
    step();
    const free = Number(OS.command(m, 'free').match(/available=(\d+)MB/)[1]);
    const info = Number(OS.command(m, 'cat /proc/meminfo').match(/MemAvailable: (\d+) kB/)[1]);
    assert.equal(info, free * 1024);
  }
});
test('recovery mode requires cleanup before the next boot', () => {
  const m = OS.createMachine(); OS.injectFault(m, 'console'); OS.boot(m);
  assert.equal(OS.boot(m).ok, false); assert.equal(m.state, 'RECOVERY'); assert.equal(m.bootCount, 1);
  OS.recover(m); assert.equal(OS.boot(m).ok, true);
});
