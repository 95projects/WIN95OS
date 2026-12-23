// SPDX-License-Identifier: MPL-2.0
// Copyright (c) 2026 Quadrat
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.
/* ───────── Dateisystemzugriff, Runde 6: File System Access API, OPFS, <input type=file>, FileList ─────────
   Eine Seite sieht nie einen echten Pfad. Der Nutzer waehlt im Systemdialog (D.fsdlg/D.fsstand), die Seite bekommt eine Wurzelnummer und
   arbeitet ueber D.fsa nur darunter (dateizugriff.c prueft jeden Namen). OPFS (navigator.storage.getDirectory) liegt im Speicher und
   gilt nur bis die Seite beendet wird. Grenzen: showOpenFilePicker liefert immer genau eine Datei, Dateien werden ganz gelesen (bis 64 MB),
   kein createSyncAccessHandle, keine Drag&Drop-Ordner. */
{
const dex = (m, n) => new DOMException(m, n);
const TOK = {};
const FEHL = {
  '-1': () => new TypeError('Name is not allowed.'),
  '-2': () => dex('A requested file or directory could not be found at the time an operation was processed.', 'NotFoundError'),
  '-3': () => dex('The path supplied exists, but was not an entry of requested type.', 'TypeMismatchError'),
  '-4': () => dex('The object can not be modified in this way.', 'InvalidModificationError'),
  '-5': () => dex('An error occurred while reading or writing the file.', 'NoModificationAllowedError'),
  '-6': () => dex('The file is too large to be read into memory.', 'NotReadableError'),
};
const wirf = r => { throw (FEHL[r] || FEHL['-5'])(); };
const nameOk = n => typeof n === 'string' && n.length > 0 && n.length < 200 && n !== '.' && n !== '..' && !/[\/\\:*?"<>|\x00-\x1f]/.test(n) && !/[ .]$/.test(n);
const MIME = { txt: 'text/plain', html: 'text/html', htm: 'text/html', css: 'text/css', js: 'text/javascript', json: 'application/json', csv: 'text/csv', xml: 'text/xml', png: 'image/png', jpg: 'image/jpeg', jpeg: 'image/jpeg', gif: 'image/gif', webp: 'image/webp', svg: 'image/svg+xml', bmp: 'image/bmp', pdf: 'application/pdf', mp3: 'audio/mpeg', wav: 'audio/wav', ogg: 'audio/ogg', opus: 'audio/ogg', m4a: 'audio/mp4', mp4: 'video/mp4', webm: 'video/webm', zip: 'application/zip', md: 'text/markdown' };
const mime = n => { const m = /\.([A-Za-z0-9]+)$/.exec(n); return m ? (MIME[m[1].toLowerCase()] || '') : ''; };

/* --- Rueckseiten: Systemdateien (D.fsa) und Speicher (OPFS) --- */
const hostBk = id => ({
  id,
  stat(rel) { const r = D.fsa(0, id, rel, 0); if (typeof r === 'number') wirf(r); return { dir: !!r[0], size: r[1], mtime: r[2] }; },
  list(rel) { const t = D.fsa(1, id, rel, 0); if (typeof t === 'number') wirf(t); return t.split('\n').filter(Boolean).map(z => { const p = z.split('\t'); return [p[0], p[1] === 'D', +p[2]]; }); },
  read(rel) { const r = D.fsa(2, id, rel, 0); if (typeof r === 'number') wirf(r); return r; },
  write(rel, ab) { const r = D.fsa(3, id, rel, ab); if (r < 0) wirf(r); },
  mk(rel, dir) { const r = D.fsa(4, id, rel, dir ? 1 : 0); if (r < 0) wirf(r); },
  rm(rel, rec) { const r = D.fsa(5, id, rel, rec ? 1 : 0); if (r < 0) wirf(r); },
  same(o) { return o.id === id; },
});
function memBk() {
  const wurzel = { dir: true, kids: new Map(), mtime: Date.now() };
  const find = rel => { let n = wurzel; if (rel) for (const p of rel.split('/')) { if (!n.dir) return null; n = n.kids.get(p); if (!n) return null; } return n; };
  const eltern = rel => { const i = rel.lastIndexOf('/'); return [find(i < 0 ? '' : rel.slice(0, i)), rel.slice(i + 1)]; };
  const bk = {
    stat(rel) { const n = find(rel); if (!n) wirf(-2); return { dir: n.dir, size: n.dir ? 0 : n.data.byteLength, mtime: n.mtime }; },
    list(rel) { const n = find(rel); if (!n || !n.dir) wirf(-2); return [...n.kids].map(([k, v]) => [k, v.dir, v.dir ? 0 : v.data.byteLength]); },
    read(rel) { const n = find(rel); if (!n || n.dir) wirf(-2); return n.data.slice(0); },
    write(rel, ab) { const [p, nm] = eltern(rel); if (!p || !p.dir) wirf(-2); let n = p.kids.get(nm); if (n && n.dir) wirf(-3); if (!n) p.kids.set(nm, n = { dir: false }); n.data = ab.slice(0); n.mtime = Date.now(); },
    mk(rel, dir) { const [p, nm] = eltern(rel); if (!p || !p.dir) wirf(-2); const n = p.kids.get(nm); if (n) { if (n.dir !== !!dir) wirf(-3); return; } p.kids.set(nm, dir ? { dir: true, kids: new Map(), mtime: Date.now() } : { dir: false, data: new ArrayBuffer(0), mtime: Date.now() }); },
    rm(rel, rec) { const [p, nm] = eltern(rel); const n = p && p.kids.get(nm); if (!n) wirf(-2); if (n.dir && n.kids.size && !rec) wirf(-4); p.kids.delete(nm); },
    same(o) { return o === bk; },
    usage() { let u = 0; const lauf = n => { if (n.dir) for (const k of n.kids.values()) lauf(k); else u += n.data.byteLength; }; lauf(wurzel); return u; },
  };
  return bk;
}

/* --- Handles --- */
class FileSystemHandle {
  constructor(tok, bk, rel, name) { if (tok !== TOK) illegal(); hide(this, '_bk', bk); hide(this, '_rel', rel); hide(this, '_n', name); }
  get name() { return this._n; }
  isSameEntry(o) { return Promise.resolve(!!o && o._bk !== undefined && this._bk.same(o._bk) && this._rel === o._rel && this.kind === o.kind); }
  queryPermission() { return Promise.resolve('granted'); }
  requestPermission() { return Promise.resolve('granted'); }
}
const kind = (o, k) => Object.defineProperty(o.prototype, 'kind', { get() { return k; }, enumerable: true, configurable: true });
const kindStat = (h, wollDir) => { let s; try { s = h._bk.stat(h._rel); } catch (e) { throw e; } if (s.dir !== wollDir) wirf(-3); return s; };
const unter = (h, nm) => h._rel ? h._rel + '/' + nm : nm;
const toBytes = d => {
  if (typeof d === 'string') return new Uint8Array(ENC.encode(d));
  if (d instanceof Blob) return new Uint8Array(d._b);
  if (d instanceof ArrayBuffer) return new Uint8Array(d);
  if (ArrayBuffer.isView(d)) return new Uint8Array(d.buffer, d.byteOffset, d.byteLength);
  throw new TypeError('Failed to execute \'write\' on \'FileSystemWritableFileStream\': Invalid data type.');
};
class FileSystemWritableFileStream extends WritableStream {
  constructor(tok, h, init) {
    if (tok !== TOK) illegal();
    const me = {};
    super({ write: c => me.s._op(c), close: () => me.s._commit(), abort: () => { me.s._aus = true; } });
    me.s = this; hide(this, '_h', h); hide(this, '_u', init); hide(this, '_len', init.length); hide(this, '_pos', 0); hide(this, '_aus', false);
  }
  _platz(n) { if (n > this._u.length) { const u = new Uint8Array(Math.max(n, this._u.length * 2, 64)); u.set(this._u.subarray(0, this._len)); this._u = u; } }
  _op(c) {
    if (c && typeof c === 'object' && !(c instanceof Blob) && !ArrayBuffer.isView(c) && !(c instanceof ArrayBuffer) && 'type' in c) {
      if (c.type === 'seek') { if (!(c.position >= 0)) throw new TypeError('Invalid seek position'); this._pos = c.position; return; }
      if (c.type === 'truncate') { const s = c.size; if (!(s >= 0)) throw new TypeError('Invalid size'); this._platz(s); if (s > this._len) this._u.fill(0, this._len, s); this._len = s; if (this._pos > s) this._pos = s; return; }
      if (c.type !== 'write') throw new TypeError('Invalid write type: ' + c.type);
      if (c.position !== undefined && c.position !== null) this._pos = c.position;
      if (c.data === undefined) throw new TypeError('Failed to execute \'write\' on \'FileSystemWritableFileStream\': Invalid params passed. write requires a data field.');
      c = c.data;
    }
    const b = toBytes(c); const ende = this._pos + b.length;
    this._platz(ende); if (this._pos > this._len) this._u.fill(0, this._len, this._pos);
    this._u.set(b, this._pos); this._pos = ende; if (ende > this._len) this._len = ende;
  }
  _commit() { if (this._aus) return; const ab = this._u.buffer.slice(this._u.byteOffset, this._u.byteOffset + this._len); this._h._bk.write(this._h._rel, ab); }
  write(d) { if (this.locked) return Promise.reject(new TypeError('Failed to execute \'write\' on \'FileSystemWritableFileStream\': Cannot write to a locked stream')); return this._schreiben(d); }
  seek(p) { if (this.locked) return Promise.reject(new TypeError('Cannot write to a locked stream')); return this._schreiben({ type: 'seek', position: p }); }
  truncate(s) { if (this.locked) return Promise.reject(new TypeError('Cannot write to a locked stream')); return this._schreiben({ type: 'truncate', size: s }); }
}
class FileSystemFileHandle extends FileSystemHandle {
  async getFile() {
    const s = kindStat(this, false); const ab = this._bk.read(this._rel);
    const f = new G.File([ab], this._n, { type: mime(this._n) }); f.lastModified = Math.floor(s.mtime); return f;
  }
  async createWritable(o) {
    kindStat(this, false);
    const keep = !!(o && o.keepExistingData); const alt = keep ? new Uint8Array(this._bk.read(this._rel)) : new Uint8Array(0);
    return new FileSystemWritableFileStream(TOK, this, alt);
  }
  createSyncAccessHandle() { return Promise.reject(dex('Failed to execute \'createSyncAccessHandle\' on \'FileSystemFileHandle\': not supported in this context.', 'NotSupportedError')); }
}
class FileSystemDirectoryHandle extends FileSystemHandle {
  async *entries() {
    kindStat(this, true);
    for (const [nm, d] of this._bk.list(this._rel)) yield [nm, d ? new FileSystemDirectoryHandle(TOK, this._bk, unter(this, nm), nm) : new FileSystemFileHandle(TOK, this._bk, unter(this, nm), nm)];
  }
  async *keys() { for await (const [k] of this.entries()) yield k; }
  async *values() { for await (const [, v] of this.entries()) yield v; }
  [Symbol.asyncIterator]() { return this.entries(); }
  async getFileHandle(nm, o) {
    nm = S(nm); if (!nameOk(nm)) throw new TypeError('Name is not allowed.'); kindStat(this, true); const rel = unter(this, nm);
    let s = null; try { s = this._bk.stat(rel); } catch (e) { if (e.name !== 'NotFoundError') throw e; }
    if (s) { if (s.dir) wirf(-3); } else { if (!(o && o.create)) wirf(-2); this._bk.mk(rel, false); }
    return new FileSystemFileHandle(TOK, this._bk, rel, nm);
  }
  async getDirectoryHandle(nm, o) {
    nm = S(nm); if (!nameOk(nm)) throw new TypeError('Name is not allowed.'); kindStat(this, true); const rel = unter(this, nm);
    let s = null; try { s = this._bk.stat(rel); } catch (e) { if (e.name !== 'NotFoundError') throw e; }
    if (s) { if (!s.dir) wirf(-3); } else { if (!(o && o.create)) wirf(-2); this._bk.mk(rel, true); }
    return new FileSystemDirectoryHandle(TOK, this._bk, rel, nm);
  }
  async removeEntry(nm, o) {
    nm = S(nm); if (!nameOk(nm)) throw new TypeError('Name is not allowed.'); kindStat(this, true);
    this._bk.rm(unter(this, nm), !!(o && o.recursive));
  }
  async resolve(h) {
    if (!h || h._bk === undefined || !this._bk.same(h._bk)) return null;
    if (h._rel === this._rel) return [];
    const pre = this._rel ? this._rel + '/' : '';
    return h._rel.startsWith(pre) ? h._rel.slice(pre.length).split('/') : null;
  }
}
kind(FileSystemFileHandle, 'file'); kind(FileSystemDirectoryHandle, 'directory');
exp('FileSystemHandle', FileSystemHandle); exp('FileSystemFileHandle', FileSystemFileHandle);
exp('FileSystemDirectoryHandle', FileSystemDirectoryHandle); exp('FileSystemWritableFileStream', FileSystemWritableFileStream);

/* --- Dialoge --- */
const aktiv = () => D.now() - aktZeit < 5000;
const endungen = tokens => { const s = new Set(); for (const t of tokens) if (typeof t === 'string' && /^\.[A-Za-z0-9]{1,8}$/.test(t.trim())) s.add(t.trim().toLowerCase()); return s.size === 1 ? [...s][0] : ''; };
const endungAusTypes = o => { const l = []; for (const t of (o && o.types) || []) for (const v of Object.values((t && t.accept) || {})) for (const e of [].concat(v)) l.push(e); return endungen(l); };
function dialogWarten(modus, ext, vorschlag) {
  return new Promise((res, rej) => {
    if (D.fsdlg(modus, ext, vorschlag) !== 0) { rej(dex('File picker already active.', 'NotAllowedError')); return; }
    const poll = () => { const s = D.fsstand(); if (s === null) { addT(poll, 60, [], 0); return; } if (s === 0) { res(null); return; } res(s); };
    addT(poll, 30, [], 0);
  });
}
const gate = fn => { if (!aktiv()) throw dex('Failed to execute \'' + fn + '\' on \'Window\': Must be handling a user gesture to show a file picker.', 'SecurityError'); };
const abbruch = () => dex('The user aborted a request.', 'AbortError');
exp('showOpenFilePicker', async function showOpenFilePicker(o) {
  gate('showOpenFilePicker'); const s = await dialogWarten(0, endungAusTypes(o), ''); if (!s) throw abbruch();
  return [new FileSystemFileHandle(TOK, hostBk(s[0]), '', s[1])];
});
exp('showSaveFilePicker', async function showSaveFilePicker(o) {
  gate('showSaveFilePicker'); const nm = o && o.suggestedName !== undefined ? S(o.suggestedName) : '';
  const s = await dialogWarten(1, endungAusTypes(o), nm.replace(/[\/\\:*?"<>|]/g, '_')); if (!s) throw abbruch();
  return new FileSystemFileHandle(TOK, hostBk(s[0]), '', s[1]);
});
exp('showDirectoryPicker', async function showDirectoryPicker() {
  gate('showDirectoryPicker'); const s = await dialogWarten(2, '', ''); if (!s) throw abbruch();
  return new FileSystemDirectoryHandle(TOK, hostBk(s[0]), '', s[1]);
});

/* --- OPFS und StorageManager --- */
class StorageManager {
  constructor() { if (!StorageManager._frei) illegal(); }
  async getDirectory() { return opfs(); }
  async estimate() { return { quota: 1073741824, usage: opfsBk ? opfsBk.usage() : 0 }; }
  async persist() { return false; }
  async persisted() { return false; }
}
let opfsBk = null, opfsWurzel = null;
const opfs = () => { if (!opfsWurzel) { opfsBk = memBk(); opfsWurzel = new FileSystemDirectoryHandle(TOK, opfsBk, '', ''); } return opfsWurzel; };
exp('StorageManager', StorageManager);
try { StorageManager._frei = true; const sm = new StorageManager(); StorageManager._frei = false; Object.defineProperty(G.navigator, 'storage', { value: sm, configurable: true, enumerable: false }); } catch (e) { }

/* --- FileList und <input type=file> --- */
class FileList {
  constructor() { illegal(); }
  get length() { return this._n; }
  item(i) { i = i >>> 0; return i < this._n ? this[i] : null; }
  *[Symbol.iterator]() { for (let i = 0; i < this._n; i++) yield this[i]; }
}
const neueListe = arr => { const l = Object.create(FileList.prototype); hide(l, '_n', arr.length); arr.forEach((f, i) => { Object.defineProperty(l, i, { value: f, enumerable: true }); }); return l; };
exp('FileList', FileList);
const FILES = new WeakMap();
const istDatei = el => (D.attr(el, 'type') || '').toLowerCase() === 'file';
const baseVal = (() => { for (let p = Object.getPrototypeOf(tagKlassen.input || HTMLElement.prototype); p; p = Object.getPrototypeOf(p)) { const d = Object.getOwnPropertyDescriptor(p, 'value'); if (d) return d; } return { get() { return ''; }, set() { } }; })();
if (tagKlassen.input) defs(tagKlassen.input, {
  get files() { if (!istDatei(this)) return null; let l = FILES.get(this); if (!l) { l = neueListe([]); FILES.set(this, l); } return l; },
  set files(v) { if (!istDatei(this)) return; if (v === null) { FILES.set(this, neueListe([])); return; } if (!(v instanceof FileList)) throw new TypeError('Failed to set the \'files\' property on \'HTMLInputElement\': The provided value is not of type \'FileList\'.'); FILES.set(this, v); },
  get value() { if (!istDatei(this)) return baseVal.get.call(this); const l = this.files; return l.length ? 'C:\\fakepath\\' + l[0].name : ''; },
  set value(v) { if (!istDatei(this)) { baseVal.set.call(this, v); return; } if (S(v) !== '') throw dex('Failed to set the \'value\' property on \'HTMLInputElement\': This input element accepts a filename, which may only be programmatically set to the empty string.', 'InvalidStateError'); FILES.set(this, neueListe([])); },
});
let dateiDialogOffen = false;
async function dateiWaehlen(el) {
  if (dateiDialogOffen) return; dateiDialogOffen = true;
  try {
    const ext = endungen(S(D.attr(el, 'accept') || '').split(','));
    const s = await dialogWarten(0, ext, '');
    if (!s) { fire(el, 'cancel'); return; }
    const bk = hostBk(s[0]); let ab, st;
    try { st = bk.stat(''); ab = bk.read(''); } catch (e) { fire(el, 'cancel'); return; }
    const f = new G.File([ab], s[1], { type: mime(s[1]) }); f.lastModified = Math.floor(st.mtime);
    FILES.set(el, neueListe([f])); fire(el, 'input'); fire(el, 'change');
  } catch (e) { } finally { dateiDialogOffen = false; }
}
G.addEventListener('click', e => {
  if (e.defaultPrevented) return;
  let t = e.target; if (!t || t.nodeType !== 1) return;
  const tag = D.tag(t);
  if (tag !== 'input') { const lab = t.closest ? t.closest('label') : null; if (!lab) return; const fur = D.attr(lab, 'for'); t = fur ? G.document.getElementById(fur) : lab.querySelector('input'); if (!t || D.tag(t) !== 'input') return; }
  if (!istDatei(t) || D.attr(t, 'disabled') !== null || !aktiv()) return;
  dateiWaehlen(t);
}, false);
}
