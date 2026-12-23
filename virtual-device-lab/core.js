/* SE OpenOS Virtual Lab core. Deterministic in-memory model; no device or network APIs. */
'use strict';
(function (root) {
  const RAM_MB = 512;
  const SERVICES = ['init', 'console', 'settings', 'files', 'launcher'];
  const FILES = {
    '/etc/os-release': 'NAME="SE OpenOS"\nVERSION="2.5.0-virtual"\nTARGET="A13 concept model; not device firmware"\n',
    '/etc/motd': 'Welcome to the SE OpenOS virtual development shell.\n',
    '/proc/cpuinfo': 'Processor: simulated AArch64 profile\nCores: 6 (model only)\n',
    '/proc/meminfo': m => `MemTotal: ${RAM_MB * 1024} kB\nMemAvailable: ${(RAM_MB - m.memoryUsed) * 1024} kB\n`
  };

  function createMachine() {
    return { state: 'OFF', uptime: 0, memoryUsed: 0, services: {}, logs: [], faultAt: null, bootCount: 0 };
  }
  function log(m, message, level = 'info') { m.logs.push({ message, level }); }
  function boot(m) {
    if (m.state === 'READY') return { ok: false, message: 'System is already running.' };
    if (m.state === 'RECOVERY') return { ok: false, message: 'Run recovery cleanup before booting again.' };
    m.state = 'BOOTING'; m.memoryUsed = 0; m.services = {}; m.uptime = 0; m.bootCount += 1;
    log(m, `Boot attempt ${m.bootCount} started.`);
    for (const service of SERVICES) {
      if (m.faultAt === service) {
        m.state = 'RECOVERY'; m.memoryUsed = 0;
        log(m, `Service ${service} failed to start; entering recovery mode.`, 'error');
        m.faultAt = null;
        return { ok: false, message: `Boot stopped at ${service}. Recovery mode active.` };
      }
      m.services[service] = 'RUNNING';
      m.memoryUsed += service === 'launcher' ? 24 : 8;
      log(m, `service/${service}: RUNNING`);
    }
    m.state = 'READY'; m.uptime = 1;
    log(m, 'System reached READY state.');
    return { ok: true, message: 'Virtual system booted.' };
  }
  function reset(m) { const count = m.bootCount; Object.assign(m, createMachine(), { bootCount: count }); log(m, 'Virtual board reset.'); }
  function injectFault(m, service = 'settings') {
    if (!SERVICES.includes(service)) return { ok: false, message: 'Unknown service.' };
    m.faultAt = service; log(m, `Fault armed for service/${service}.`, 'warn'); return { ok: true, message: `Fault armed: ${service}` };
  }
  function recover(m) {
    if (m.state !== 'RECOVERY') return { ok: false, message: 'Recovery is only available after a boot failure.' };
    m.services = {}; m.memoryUsed = 0; m.state = 'OFF'; log(m, 'Recovery cleanup complete; safe to retry boot.', 'warn'); return { ok: true, message: 'Recovery cleanup complete.' };
  }
  function command(m, raw) {
    const parts = String(raw || '').trim().split(/\s+/); const cmd = (parts.shift() || '').toLowerCase(); const arg = parts.join(' ');
    if (!cmd) return '';
    if (cmd === 'help') return 'help | status | ps | free | ls | cat PATH | reboot | clear';
    if (cmd === 'status') return `state=${m.state} uptime=${m.uptime}s boots=${m.bootCount}`;
    if (cmd === 'ps') return m.state === 'READY' ? SERVICES.map((s, i) => `${100 + i} ${s} ${m.services[s] || 'STOPPED'}`).join('\n') : 'No user services running.';
    if (cmd === 'free') return `RAM total=${RAM_MB}MB used=${m.memoryUsed}MB available=${RAM_MB - m.memoryUsed}MB`;
    if (cmd === 'ls') return Object.keys(FILES).join('\n');
    if (cmd === 'cat') {
      if (!Object.hasOwn(FILES, arg)) return `cat: ${arg || 'missing path'}: file not found`;
      return typeof FILES[arg] === 'function' ? FILES[arg](m) : FILES[arg];
    }
    if (cmd === 'reboot') { reset(m); return 'Virtual system reset. Use Simulate boot.'; }
    if (cmd === 'clear') { m.logs = []; return ''; }
    return `${cmd}: command not found`;
  }
  function check(m) {
    const checks = [
      ['State is valid', ['OFF', 'BOOTING', 'READY', 'RECOVERY'].includes(m.state)],
      ['Memory stays within model RAM', Number.isInteger(m.memoryUsed) && m.memoryUsed >= 0 && m.memoryUsed <= RAM_MB],
      ['Ready state has all core services', m.state !== 'READY' || SERVICES.every(s => m.services[s] === 'RUNNING')],
      ['Recovery state has no allocated service memory', m.state !== 'RECOVERY' || m.memoryUsed === 0],
      ['Virtual filesystem is read-only and populated', Object.hasOwn(FILES, '/etc/os-release') && Object.keys(FILES).length === 4]
    ];
    return checks.map(([name, passed]) => ({ name, passed: !!passed }));
  }
  const api = { createMachine, boot, reset, injectFault, recover, command, check, RAM_MB, SERVICES };
  if (typeof module !== 'undefined' && module.exports) module.exports = api;
  root.SEOpenOSLab = api;
})(typeof globalThis !== 'undefined' ? globalThis : this);
