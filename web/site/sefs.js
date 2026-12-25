/* Just enough of the SEFS disk format (kernel/fs.h, tools/sefs.py) to give an older disk the programs of
 * this version: the kernel starts programs from the disk only if they were built together with it. */
'use strict';
const sefs = (() => {
  const BLOCK = 4096, DIRECT = 26, POINTERS = 1024, INODE = 128, ENTRY = 64, FILE = 1, DIRECTORY = 2, JOURNAL_MAX = 24;
  const table = new Uint32Array(256).map((_, n) => { for (let k = 0; k < 8; k++) n = n & 1 ? n >>> 1 ^ 0xedb88320 : n >>> 1; return n; });
  function crc32(bytes, crc = 0) {
    crc = ~crc;
    for (const b of bytes) crc = crc >>> 8 ^ table[(crc ^ b) & 255];
    return ~crc >>> 0;
  }
  class Problem extends Error {}

  class Image {
    constructor(bytes) {
      this.bytes = bytes;
      this.view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
      if (!Image.is(bytes)) throw new Problem('This is not a disk of SE OpenOS.');
      const [version, size, blocks, journal, bitmap, bitmapBlocks, inodes, inodeBlocks, first, crc] = Array.from({ length: 10 }, (_, i) => this.get(8 + 4 * i));
      const good = crc === crc32(bytes.subarray(0, 44)) && version === 1 && size === BLOCK && blocks <= Math.floor(bytes.length / BLOCK) && journal === 1 &&
        bitmap === 2 + JOURNAL_MAX && bitmapBlocks === Math.ceil(blocks / (8 * BLOCK)) && inodes === bitmap + bitmapBlocks && inodeBlocks > 0 && inodeBlocks <= 128 &&
        first === inodes + inodeBlocks && first < blocks;
      if (!good) throw new Problem('The first block of this disk is damaged.');
      Object.assign(this, { blocks, bitmap, bitmapBlocks, inodes, count: inodeBlocks * 32, first });
      this.replay();
    }
    static is(bytes) { return bytes.length >= BLOCK && [0x53, 0x45, 0x46, 0x53, 0x0d, 0x0a, 0x1a, 0x0a].every((b, i) => bytes[i] === b); }
    get(at) { return this.view.getUint32(at, true); }
    set(at, v) { this.view.setUint32(at, v, true); }
    replay() {                              /* finish a change that a sudden end interrupted */
      const head = this.bytes.slice(BLOCK, BLOCK + 512), n = this.get(BLOCK + 4);
      if (this.get(BLOCK) !== 0x4c4e524a || !n || n > JOURNAL_MAX) return;
      head.fill(0, 8, 12);
      const to = Array.from({ length: n }, (_, i) => this.get(BLOCK + 12 + 4 * i)), copies = this.bytes.slice(2 * BLOCK, (2 + n) * BLOCK);
      if (crc32(copies, crc32(head)) !== this.get(BLOCK + 8) || !to.every((b) => b >= this.bitmap && b < this.blocks)) return;
      to.forEach((b, i) => this.bytes.set(copies.subarray(i * BLOCK, (i + 1) * BLOCK), b * BLOCK));
      this.bytes.fill(0, BLOCK, BLOCK + 512);
    }
    mark(block, used) {
      const at = this.bitmap * BLOCK + (block >> 3), bit = 1 << (block & 7);
      if (used) this.bytes[at] |= bit; else this.bytes[at] &= ~bit;
    }
    alloc() {
      const from = this.bitmap * BLOCK, end = from + this.bitmapBlocks * BLOCK;
      for (let at = from; at < end; at++) {
        if (this.bytes[at] === 255) continue;
        let bit = 0;
        while (this.bytes[at] >> bit & 1) bit++;
        const block = (at - from) * 8 + bit;
        this.mark(block, true);
        this.bytes.fill(0, block * BLOCK, (block + 1) * BLOCK);
        return block;
      }
      throw new Problem('The disk is full.');
    }
    place(ino) {
      if (!(ino > 0 && ino < this.count)) throw new Problem('A file number on this disk is wrong.');
      return this.inodes * BLOCK + ino * INODE;
    }
    inode(ino) {                            /* null when it is free */
      const at = this.place(ino), raw = this.bytes.subarray(at, at + INODE);
      if (raw.every((b) => !b)) return null;
      const kind = this.view.getUint16(at + 4, true), size = this.get(at + 8);
      if (this.get(at) !== crc32(raw.subarray(4)) || (kind !== FILE && kind !== DIRECTORY) || this.get(at + 12) || size > (DIRECT + POINTERS) * BLOCK) throw new Problem('A file on this disk is damaged.');
      const pointers = Array.from({ length: DIRECT }, (_, i) => this.get(at + 16 + 4 * i)), indirect = this.get(at + 16 + 4 * DIRECT);
      if (indirect) { this.check(indirect); for (let i = 0; i < POINTERS; i++) pointers.push(this.get(indirect * BLOCK + 4 * i)); }
      return { kind, size, pointers, indirect };
    }
    check(block) { if (block < this.first || block >= this.blocks) throw new Problem('A block number on this disk is wrong.'); return block; }
    setInode(ino, kind, size, pointers, indirect) {
      const at = this.place(ino);
      this.bytes.fill(0, at, at + INODE);
      this.view.setUint16(at + 4, kind, true);
      this.view.setUint16(at + 6, 1, true);
      this.set(at + 8, size);
      for (let i = 0; i < DIRECT; i++) this.set(at + 16 + 4 * i, pointers[i] || 0);
      this.set(at + 16 + 4 * DIRECT, indirect);
      this.set(at, crc32(this.bytes.subarray(at + 4, at + INODE)));
    }
    create(kind, content) {
      let ino = 2;
      while (ino < this.count && this.bytes.subarray(this.place(ino), this.place(ino) + INODE).some((b) => b)) ino++;
      if (ino === this.count) throw new Problem('The disk has no room for more files.');
      const pointers = [];
      for (let i = 0; i < content.length; i += BLOCK) {
        const block = this.alloc();
        this.bytes.set(content.subarray(i, i + BLOCK), block * BLOCK);
        pointers.push(block);
      }
      const indirect = pointers.length > DIRECT ? this.alloc() : 0;
      pointers.slice(DIRECT).forEach((p, i) => this.set(indirect * BLOCK + 4 * i, p));
      this.setInode(ino, kind, content.length, pointers, indirect);
      return ino;
    }
    free(ino) {
      const node = this.inode(ino), at = this.place(ino);
      for (const p of [...node.pointers, node.indirect]) if (p) this.mark(this.check(p), false);
      this.bytes.fill(0, at, at + INODE);
    }
    *entries(node) {                        /* [place, inode number, name] */
      for (let i = 0; i < node.size / BLOCK; i++) {
        const from = this.check(node.pointers[i]) * BLOCK;
        for (let at = from; at < from + BLOCK; at += ENTRY) {
          const ino = this.get(at);
          if (!ino) continue;
          const raw = this.bytes.subarray(at + 8, at + 40), end = raw.indexOf(0);
          yield [at, ino, String.fromCharCode(...raw.subarray(0, end < 0 ? 32 : end))];
        }
      }
    }
    lookup(path) {                          /* null when the folder above it is missing */
      let parent = 0, name = '', at = 0, ino = 1;
      for (const part of path.split('/').filter(Boolean)) {
        const node = ino && this.inode(ino);
        if (!node || node.kind !== DIRECTORY) return null;
        parent = ino;
        name = part;
        at = ino = 0;
        for (const [a, i, n] of this.entries(node)) if (n === part) { at = a; ino = i; }
      }
      return { parent, name, at, ino };
    }
    kind(path) { const f = this.lookup(path); return f && f.ino ? this.inode(f.ino).kind : 0; }
    read(path) {
      const node = this.inode(this.lookup(path).ino), out = new Uint8Array(node.size);
      for (let i = 0; i * BLOCK < node.size; i++) if (node.pointers[i]) {
        const from = this.check(node.pointers[i]) * BLOCK;
        out.set(this.bytes.subarray(from, from + Math.min(BLOCK, node.size - i * BLOCK)), i * BLOCK);
      }
      return out;
    }
    list(path) { return Array.from(this.entries(this.inode(this.lookup(path).ino)), (e) => e[2]); }
    addEntry(directory, name, ino) {
      const node = this.inode(directory), raw = new Uint8Array(ENTRY), view = new DataView(raw.buffer);
      view.setUint32(0, ino, true);
      for (let i = 0; i < name.length; i++) raw[8 + i] = name.charCodeAt(i);
      view.setUint32(4, crc32(raw.subarray(8, 40), crc32(raw.subarray(0, 4))), true);
      const n = node.size / BLOCK;
      for (let i = 0; i < n; i++) for (let at = node.pointers[i] * BLOCK; at < (node.pointers[i] + 1) * BLOCK; at += ENTRY)
        if (!this.get(at)) { this.bytes.set(raw, at); return; }
      if (n >= DIRECT) throw new Problem('A folder on this disk is full.');
      const block = this.alloc();
      this.bytes.set(raw, block * BLOCK);
      node.pointers[n] = block;
      this.setInode(directory, DIRECTORY, node.size + BLOCK, node.pointers, node.indirect);
    }
    remove(path) {
      const f = this.lookup(path);
      this.free(f.ino);
      this.bytes.fill(0, f.at, f.at + ENTRY);
    }
    write(path, content) {
      if (this.kind(path)) this.remove(path);
      const f = this.lookup(path);
      this.addEntry(f.parent, f.name, this.create(FILE, content));
    }
    mkdir(path) { const f = this.lookup(path); this.addEntry(f.parent, f.name, this.create(DIRECTORY, new Uint8Array(0))); }
  }

  const same = (a, b) => a.length === b.length && a.every((v, i) => v === b[i]);
  /* The rules are those of refresh() in tools/new_disk.py: only the programs of the system change, an
   * add-on that was removed stays away, and anything else with such a name is left alone. */
  function refresh(disk, fresh) {
    let changed = 0;
    const first = !disk.kind('/addons');
    const put = (path) => {
      if (disk.kind(path) === DIRECTORY) return;
      const content = fresh.read(path);
      if (disk.kind(path) === FILE && same(disk.read(path), content)) return;
      disk.write(path, content);
      changed++;
    };
    for (const folder of ['/bin', '/apps', '/addons']) {
      if (!fresh.kind(folder)) continue;
      if (!disk.kind(folder)) disk.mkdir(folder);
      if (disk.kind(folder) !== DIRECTORY) continue;
      for (const name of fresh.list(folder)) {
        const path = `${folder}/${name}`;
        if (fresh.kind(path) === FILE) { if (folder !== '/addons' || first) put(path); continue; }
        if (first && !disk.kind(path)) disk.mkdir(path);
        if (disk.kind(path) === DIRECTORY) for (const file of fresh.list(path)) put(`${path}/${file}`);
      }
    }
    return changed;
  }
  return { Image, Problem, refresh, crc32 };
})();
if (typeof module === 'object') module.exports = sefs;
