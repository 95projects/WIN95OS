// SPDX-License-Identifier: MPL-2.0
// Copyright (c) 2026 Quadrat
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.
/* ───────── Chromium-Abgleich Runde 7a: Kleinigkeiten, Geraete-Abfragen, Performance-Klassen ─────────
   Alles, woran Seiten beim Start oft scheitern, weil sie die Schnittstelle voraussetzen. Wo es keine Hardware/Oberflaeche gibt (Standort,
   Benachrichtigungen, Berechtigungsabfragen), antworten die Schnittstellen ehrlich mit "abgelehnt" statt zu fehlen. */
{
for (const t of ['success', 'upgradeneeded', 'blocked', 'complete', 'versionchange', 'close', 'prioritychange', 'messageerror', 'chargingchange', 'chargingtimechange', 'dischargingtimechange', 'levelchange', 'resourcetimingbufferfull', 'cancel', 'toggle', 'beforetoggle']) {
  if ('on' + t in EventTarget.prototype) continue;
  Object.defineProperty(EventTarget.prototype, 'on' + t, { configurable: true, enumerable: false,
    get() { const o = OP.get(this); const h = o && o[t]; return h === undefined ? null : h; },
    set(f) { let o = OP.get(this); if (!o) OP.set(this, o = Object.create(null)); o[t] = typeof f === 'function' ? f : null; } });
}
 const dex = (m, n) => new DOMException(m, n);
const AKTIV = () => D.now() - aktZeit < 5000;
const frei = (o, k, v) => Object.defineProperty(o, k, { value: v, writable: true, configurable: true, enumerable: true });
const ill = n => { throw new TypeError('Illegal constructor'); };
const TOK = {};
const NAV = G.navigator;
const nprop = (k, get) => Object.defineProperty(NAV, k, { get, configurable: true, enumerable: true });
const nwert = (k, v) => Object.defineProperty(NAV, k, { value: v, writable: true, configurable: true, enumerable: true });

/* --- Fenster-Kleinigkeiten --- */
Object.defineProperty(G, 'crossOriginIsolated', { get() { return false; }, configurable: true, enumerable: true });
if (!('opener' in G)) Object.defineProperty(G, 'opener', { value: null, writable: true, configurable: true, enumerable: true });
if (!('length' in G)) Object.defineProperty(G, 'length', { get() { try { return G.frames && typeof G.frames.length === 'number' && G.frames !== G ? G.frames.length : 0; } catch (e) { return 0; } }, configurable: true, enumerable: true });
if (!G.external) exp('external', { AddSearchProvider() { }, IsSearchProviderInstalled() { return 0; } });
exp('reportError', function reportError(e) {
  if (arguments.length < 1) throw new TypeError("Failed to execute 'reportError' on 'Window': 1 argument required, but only 0 present.");
  const ev = new ErrorEvent('error', { cancelable: true, error: e, message: e && e.message !== undefined ? S(e.message) : 'Uncaught ' + S(e) });
  if (G.dispatchEvent(ev)) D.msg('Uncaught ' + (e && e.stack ? S(e.stack).split('\n')[0] : S(e)));
});

/* --- AbortSignal.timeout / any, scheduler --- */
Object.defineProperty(AbortSignal, 'timeout', { value: function timeout(ms) {
  ms = +ms; if (!(ms >= 0) || ms > 9007199254740991) throw new TypeError("Failed to execute 'timeout' on 'AbortSignal': Value is outside the 'unsigned long long' value range.");
  const c = new AbortController(); addT(() => c.abort(dex('signal timed out', 'TimeoutError')), ms, [], 0); return c.signal;
}, writable: true, configurable: true });
Object.defineProperty(AbortSignal, 'any', { value: function any(liste) {
  const c = new AbortController(); const arr = [...liste];
  for (const s of arr) if (!(s instanceof AbortSignal)) throw new TypeError("Failed to execute 'any' on 'AbortSignal': Failed to convert value to 'AbortSignal'.");
  for (const s of arr) if (s.aborted) { c.abort(s.reason); return c.signal; }
  for (const s of arr) s.addEventListener('abort', () => c.abort(s.reason), { once: true });
  return c.signal;
}, writable: true, configurable: true });
const PRIO = ['user-blocking', 'user-visible', 'background'];
const prioPruefen = (p, wo) => { if (p === undefined) return 'user-visible'; if (!PRIO.includes(p)) throw new TypeError("Failed to execute '" + wo + "': The provided value '" + p + "' is not a valid enum value of type TaskPriority."); return p; };
class TaskSignal extends AbortSignal { constructor() { ill(); } }
class TaskPriorityChangeEvent extends Event { constructor(t, o) { super(t, o); frei(this, 'previousPriority', o && o.previousPriority); } }
class TaskController extends AbortController {
  constructor(o) { super(); const s = this.signal; Object.setPrototypeOf(s, TaskSignal.prototype); hide(s, '_p', prioPruefen(o && o.priority, 'TaskController')); }
  setPriority(p) { p = prioPruefen(p, 'setPriority'); const s = this.signal; const alt = s._p; if (alt === p) return; s._p = p; const ev = new TaskPriorityChangeEvent('prioritychange', { previousPriority: alt }); dispatch(s, ev); }
}
Object.defineProperty(TaskSignal.prototype, 'priority', { get() { return this._p; }, configurable: true, enumerable: true });
class Scheduler {
  constructor() { ill(); }
  postTask(fn, o) {
    o = o || {}; if (typeof fn !== 'function') return Promise.reject(new TypeError("Failed to execute 'postTask' on 'Scheduler': The callback provided as parameter 1 is not a function."));
    let sig = o.signal; const delay = Math.max(0, +o.delay || 0);
    try { prioPruefen(o.priority, 'postTask'); } catch (e) { return Promise.reject(e); }
    if (sig && sig.aborted) return Promise.reject(sig.reason);
    return new Promise((ok, err) => {
      let id; const ab = () => { clr(id); err(sig.reason); };
      if (sig) sig.addEventListener('abort', ab, { once: true });
      const prio = o.priority || (sig && sig._p) || 'user-visible';
      id = addT(() => { if (sig) sig.removeEventListener('abort', ab); try { ok(fn()); } catch (e) { err(e); } }, delay + (prio === 'background' ? 1 : 0), [], 0);
    });
  }
  yield() { return new Promise(ok => addT(ok, 0, [], 0)); }
}
const sch = Object.create(Scheduler.prototype);
exp('Scheduler', Scheduler); exp('TaskController', TaskController); exp('TaskSignal', TaskSignal); exp('TaskPriorityChangeEvent', TaskPriorityChangeEvent);
exp('scheduler', sch);
nwert('scheduling', { isInputPending() { return false; } });

/* --- VisualViewport, checkVisibility --- */
class VisualViewport extends EventTarget {
  constructor() { ill(); }
  get offsetLeft() { return 0; } get offsetTop() { return 0; }
  get pageLeft() { return G.scrollX || 0; } get pageTop() { return G.scrollY || 0; }
  get width() { return G.innerWidth; } get height() { return G.innerHeight; } get scale() { return 1; }
}
const vv = Object.create(VisualViewport.prototype);
try { const t = new EventTarget(); for (const k of Reflect.ownKeys(t)) Object.defineProperty(vv, k, Object.getOwnPropertyDescriptor(t, k)); } catch (e) { }
exp('VisualViewport', VisualViewport);
Object.defineProperty(G, 'visualViewport', { get() { return vv; }, configurable: true, enumerable: true });
defs(Element.prototype, {
  checkVisibility(o) {
    o = o || {}; if (!this.isConnected) return false;
    const cs = G.getComputedStyle(this); if (cs.display === 'none' || cs.display === 'contents') return false;
    for (let p = this.parentElement; p; p = p.parentElement) { const d = G.getComputedStyle(p).display; if (d === 'none') return false; }
    if ((o.checkVisibilityCSS || o.visibilityProperty) && cs.visibility !== 'visible') return false;
    if ((o.checkOpacity || o.opacityProperty) && +cs.opacity === 0) return false;
    return true;
  },
});

/* --- Intl-Ergaenzungen (Segmenter, DisplayNames, Locale) --- */
if (typeof Intl !== 'undefined') {
  const L = (Intl.__w7 = {});
  class Segmenter {
    constructor(l, o) { o = o || {}; this._g = o.granularity || 'grapheme'; if (!['grapheme', 'word', 'sentence'].includes(this._g)) throw new RangeError("Value " + this._g + " out of range for Intl.Segmenter options property granularity"); this._l = S(Array.isArray(l) ? l[0] || 'de' : l || 'de'); }
    resolvedOptions() { return { locale: this._l, granularity: this._g }; }
    segment(text) {
      text = S(text); const g = this._g; const teile = [];
      if (g === 'grapheme') { const re = /(?:\r\n|\p{RI}\p{RI}|(?:\P{M}\p{M}*(?:‍\P{M}\p{M}*)*)|\p{M}+)/gu; let m; while ((m = re.exec(text))) { teile.push([m[0], m.index, undefined]); if (!m[0]) re.lastIndex++; } }
      else if (g === 'word') { const re = /[\p{L}\p{N}_]+(?:['’.][\p{L}\p{N}_]+)*|\s+|[^\p{L}\p{N}_\s]/gu; let m; while ((m = re.exec(text))) teile.push([m[0], m.index, /[\p{L}\p{N}_]/u.test(m[0])]); }
      else { const re = /[^.!?。]+(?:[.!?。]+["')\]]*\s*|$)|[.!?。]+\s*/g; let m; while ((m = re.exec(text))) { if (!m[0]) { re.lastIndex++; continue; } teile.push([m[0], m.index, undefined]); } }
      const seg = (t) => { const o = { segment: t[0], index: t[1], input: text }; if (t[2] !== undefined) o.isWordLike = t[2]; return o; };
      const res = { containing(i) { i = +i || 0; for (const t of teile) if (i >= t[1] && i < t[1] + t[0].length) return seg(t); return undefined; }, [Symbol.iterator]() { let k = 0; return { next() { return k < teile.length ? { value: seg(teile[k++]), done: false } : { value: undefined, done: true }; }, [Symbol.iterator]() { return this; } }; } };
      return res;
    }
    static supportedLocalesOf(l) { return [].concat(l || []); }
  }
  const SPR = { de: 'Deutsch', en: 'Englisch', fr: 'Franzoesisch', es: 'Spanisch', it: 'Italienisch', pt: 'Portugiesisch', nl: 'Niederlaendisch', pl: 'Polnisch', ru: 'Russisch', ja: 'Japanisch', zh: 'Chinesisch', ko: 'Koreanisch', tr: 'Tuerkisch', ar: 'Arabisch', sv: 'Schwedisch', da: 'Daenisch', fi: 'Finnisch', nb: 'Norwegisch Bokmal', cs: 'Tschechisch', hu: 'Ungarisch', uk: 'Ukrainisch', el: 'Griechisch', he: 'Hebraeisch', hi: 'Hindi' };
  const SPR_EN = { de: 'German', en: 'English', fr: 'French', es: 'Spanish', it: 'Italian', pt: 'Portuguese', nl: 'Dutch', pl: 'Polish', ru: 'Russian', ja: 'Japanese', zh: 'Chinese', ko: 'Korean', tr: 'Turkish', ar: 'Arabic', sv: 'Swedish', da: 'Danish', fi: 'Finnish', nb: 'Norwegian Bokmal', cs: 'Czech', hu: 'Hungarian', uk: 'Ukrainian', el: 'Greek', he: 'Hebrew', hi: 'Hindi' };
  const LAND = { DE: 'Deutschland', AT: 'Oesterreich', CH: 'Schweiz', US: 'Vereinigte Staaten', GB: 'Vereinigtes Koenigreich', FR: 'Frankreich', ES: 'Spanien', IT: 'Italien', NL: 'Niederlande', PL: 'Polen', JP: 'Japan', CN: 'China', KR: 'Suedkorea', BR: 'Brasilien', CA: 'Kanada', AU: 'Australien', RU: 'Russland', IN: 'Indien', TR: 'Tuerkei', SE: 'Schweden' };
  const LAND_EN = { DE: 'Germany', AT: 'Austria', CH: 'Switzerland', US: 'United States', GB: 'United Kingdom', FR: 'France', ES: 'Spain', IT: 'Italy', NL: 'Netherlands', PL: 'Poland', JP: 'Japan', CN: 'China', KR: 'South Korea', BR: 'Brazil', CA: 'Canada', AU: 'Australia', RU: 'Russia', IN: 'India', TR: 'Turkey', SE: 'Sweden' };
  class DisplayNames {
    constructor(l, o) {
      if (!o || o.type === undefined) throw new TypeError("Failed to construct 'Intl.DisplayNames': Required option 'type' is missing");
      if (!['language', 'region', 'script', 'currency', 'calendar', 'dateTimeField'].includes(o.type)) throw new RangeError('Value ' + o.type + ' out of range for Intl.DisplayNames options property type');
      this._t = o.type; this._fb = o.fallback || 'code'; this._l = S(Array.isArray(l) ? l[0] || 'de' : l || 'de'); this._de = /^de/i.test(this._l);
    }
    of(c) {
      c = S(c); let r;
      if (this._t === 'language') { const p = c.split('-'); const n = (this._de ? SPR : SPR_EN)[p[0].toLowerCase()]; if (n) { const rg = p[1] && (this._de ? LAND : LAND_EN)[p[1].toUpperCase()]; r = rg ? n + ' (' + rg + ')' : n; } }
      else if (this._t === 'region') r = (this._de ? LAND : LAND_EN)[c.toUpperCase()];
      else if (this._t === 'currency') r = { EUR: 'Euro', USD: this._de ? 'US-Dollar' : 'US Dollar', GBP: this._de ? 'Britisches Pfund' : 'British Pound', JPY: this._de ? 'Japanischer Yen' : 'Japanese Yen', CHF: this._de ? 'Schweizer Franken' : 'Swiss Franc' }[c.toUpperCase()];
      return r !== undefined ? r : (this._fb === 'none' ? undefined : c);
    }
    resolvedOptions() { return { locale: this._l, style: 'long', type: this._t, fallback: this._fb }; }
    static supportedLocalesOf(l) { return [].concat(l || []); }
  }
  class Locale {
    constructor(tag, o) {
      if (tag === undefined) throw new TypeError("First argument to Intl.Locale constructor can't be empty or missing");
      tag = S(tag && tag.baseName ? tag.toString() : tag); o = o || {};
      const m = /^([A-Za-z]{2,3}|[A-Za-z]{5,8})(?:[-_]([A-Za-z]{4}))?(?:[-_]([A-Za-z]{2}|\d{3}))?((?:[-_][A-Za-z0-9]{5,8}|[-_]\d[A-Za-z0-9]{3})*)(?:[-_]u(?:[-_][A-Za-z0-9]+)*)?$/.exec(tag);
      if (!m) throw new RangeError('Incorrect locale information provided');
      this._l = (o.language || m[1]).toLowerCase(); this._s = o.script || (m[2] ? m[2][0].toUpperCase() + m[2].slice(1).toLowerCase() : undefined); this._r = o.region || (m[3] ? m[3].toUpperCase() : undefined);
    }
    get language() { return this._l; } get script() { return this._s; } get region() { return this._r; }
    get baseName() { return [this._l, this._s, this._r].filter(Boolean).join('-'); }
    toString() { return this.baseName; }
    maximize() { const l = new Locale(this.baseName); const M = { de: ['Latn', 'DE'], en: ['Latn', 'US'], fr: ['Latn', 'FR'], es: ['Latn', 'ES'], it: ['Latn', 'IT'], ja: ['Jpan', 'JP'], zh: ['Hans', 'CN'], ru: ['Cyrl', 'RU'], ko: ['Kore', 'KR'] }[l._l]; if (M) { l._s = l._s || M[0]; l._r = l._r || M[1]; } return l; }
    minimize() { const l = new Locale(this.baseName); l._s = undefined; return l; }
    get calendar() { return undefined; } get collation() { return undefined; } get hourCycle() { return undefined; } get numeric() { return false; } get numberingSystem() { return undefined; } get caseFirst() { return undefined; }
  }
  const add = (k, v) => { if (!Intl[k]) Object.defineProperty(Intl, k, { value: v, writable: true, configurable: true, enumerable: false }); };
  add('Segmenter', Segmenter); add('DisplayNames', DisplayNames); add('Locale', Locale);
  add('getCanonicalLocales', l => [].concat(l === undefined ? [] : l).map(x => { const m = /^([A-Za-z]{2,3})(?:[-_]([A-Za-z]{2}))?/.exec(S(x)); if (!m) throw new RangeError('Incorrect locale information provided'); return m[1].toLowerCase() + (m[2] ? '-' + m[2].toUpperCase() : ''); }));
  add('supportedValuesOf', k => { const T = { calendar: ['gregory', 'iso8601'], collation: ['default'], currency: ['CHF', 'EUR', 'GBP', 'JPY', 'USD'], numberingSystem: ['latn'], timeZone: ['Europe/Berlin', 'UTC'], unit: ['byte', 'day', 'hour', 'kilobyte', 'megabyte', 'meter', 'minute', 'percent', 'second'] }[k]; if (!T) throw new RangeError('Invalid key : ' + k); return T.slice(); });
}

/* --- Navigator: Berechtigungen, Benachrichtigungen, Browserkennung, Netz, Medien-Sitzung, Standort, Batterie --- */
class PermissionStatus extends EventTarget {
  constructor(n, s, t) { if (t !== TOK) ill(); super(); hide(this, '_n', n); hide(this, '_s', s); this.onchange = null; }
  get name() { return this._n; } get state() { return this._s; }
}
const PNAMEN = { geolocation: 'denied', notifications: 'denied', push: 'denied', midi: 'denied', camera: 'denied', microphone: 'denied', 'speaker-selection': 'denied', 'device-info': 'denied', 'background-fetch': 'granted', 'background-sync': 'granted', bluetooth: 'denied', 'persistent-storage': 'denied', 'ambient-light-sensor': 'denied', accelerometer: 'denied', gyroscope: 'denied', magnetometer: 'denied', 'clipboard-read': 'denied', 'clipboard-write': 'granted', 'screen-wake-lock': 'denied', nfc: 'denied', 'display-capture': 'denied', 'storage-access': 'denied', 'window-management': 'denied', 'local-fonts': 'denied', 'top-level-storage-access': 'denied', 'idle-detection': 'denied', 'payment-handler': 'denied', 'compute-pressure': 'denied' };
class Permissions {
  constructor() { ill(); }
  query(d) {
    if (d === null || typeof d !== 'object') return Promise.reject(new TypeError("Failed to execute 'query' on 'Permissions': The provided value is not of type 'PermissionDescriptor'."));
    const n = d.name; if (typeof n !== 'string' || !(n in PNAMEN)) return Promise.reject(new TypeError("Failed to execute 'query' on 'Permissions': Failed to read the 'name' property from 'PermissionDescriptor': The provided value '" + n + "' is not a valid enum value of type PermissionName."));
    return Promise.resolve(new PermissionStatus(n, PNAMEN[n], TOK));
  }
  request(d) { return this.query(d); } revoke(d) { return this.query(d); }
}
const perm = Object.create(Permissions.prototype);
nwert('permissions', perm);
exp('Permissions', Permissions); exp('PermissionStatus', PermissionStatus);

class Notification extends EventTarget {
  constructor(title, o) {
    if (arguments.length < 1) throw new TypeError("Failed to construct 'Notification': 1 argument required, but only 0 present.");
    super(); o = o || {}; hide(this, '_o', o); hide(this, '_t', S(title)); this.onclick = this.onshow = this.onerror = this.onclose = null;
    addT(() => { dispatch(this, new Event('error')); }, 0, [], 0);   /* keine Berechtigung: Chromium meldet "error" */
  }
  get title() { return this._t; } get body() { return S(this._o.body || ''); } get tag() { return S(this._o.tag || ''); } get icon() { return S(this._o.icon || ''); } get data() { return this._o.data === undefined ? null : this._o.data; }
  get lang() { return S(this._o.lang || ''); } get dir() { return this._o.dir || 'auto'; } get silent() { return this._o.silent === undefined ? null : !!this._o.silent; } get requireInteraction() { return !!this._o.requireInteraction; }
  get badge() { return S(this._o.badge || ''); } get image() { return S(this._o.image || ''); } get timestamp() { return this._o.timestamp || D.wall(); } get renotify() { return !!this._o.renotify; } get vibrate() { return this._o.vibrate || []; } get actions() { return []; }
  close() { }
  static get permission() { return 'denied'; }
  static get maxActions() { return 2; }
  static requestPermission(cb) { if (typeof cb === 'function') { try { cb('denied'); } catch (e) { } } return Promise.resolve('denied'); }
}
exp('Notification', Notification);

class NavigatorUAData {
  constructor() { ill(); }
  get brands() { return [{ brand: 'Win95OS Browser', version: '3' }]; }
  get mobile() { return false; } get platform() { return 'Win95OS'; }
  getHighEntropyValues(h) {
    if (!Array.isArray(h)) return Promise.reject(new TypeError("Failed to execute 'getHighEntropyValues' on 'NavigatorUAData': The provided value cannot be converted to a sequence."));
    const r = { brands: this.brands, mobile: false, platform: 'Win95OS' };
    const V = { architecture: 'x86', bitness: '64', model: '', platformVersion: '95', uaFullVersion: '3.0', fullVersionList: [{ brand: 'Win95OS Browser', version: '3.0' }], wow64: false, formFactors: ['Desktop'] };
    for (const k of h) if (k in V) r[k] = V[k];
    return Promise.resolve(r);
  }
  toJSON() { return { brands: this.brands, mobile: false, platform: 'Win95OS' }; }
}
const uad = Object.create(NavigatorUAData.prototype);
nwert('userAgentData', uad); exp('NavigatorUAData', NavigatorUAData);

class NetworkInformation extends EventTarget {
  constructor() { ill(); }
  get effectiveType() { return '4g'; } get downlink() { return 10; } get rtt() { return 50; } get saveData() { return false; } get type() { return 'unknown'; } get downlinkMax() { return Infinity; }
}
const conn = Object.create(NetworkInformation.prototype); try { const t = new EventTarget(); for (const k of Reflect.ownKeys(t)) Object.defineProperty(conn, k, Object.getOwnPropertyDescriptor(t, k)); } catch (e) { }
nwert('connection', conn); exp('NetworkInformation', NetworkInformation);
nwert('deviceMemory', 4);

class MediaMetadata {
  constructor(o) { o = o || {}; this.title = S(o.title || ''); this.artist = S(o.artist || ''); this.album = S(o.album || ''); this.artwork = Array.isArray(o.artwork) ? o.artwork.map(a => ({ src: S(a.src), sizes: S(a.sizes || ''), type: S(a.type || '') })) : []; }
}
const MS_AKTIONEN = ['play', 'pause', 'seekbackward', 'seekforward', 'previoustrack', 'nexttrack', 'skipad', 'stop', 'seekto', 'togglemicrophone', 'togglecamera', 'hangup', 'previousslide', 'nextslide', 'enterpictureinpicture'];
class MediaSession {
  constructor() { ill(); }
  get metadata() { return this._md === undefined ? null : this._md; }
  set metadata(v) { if (v !== null && !(v instanceof MediaMetadata)) throw new TypeError("Failed to set the 'metadata' property on 'MediaSession': Failed to convert value to 'MediaMetadata'."); this._md = v; }
  get playbackState() { return this._ps || 'none'; }
  set playbackState(v) { if (['none', 'paused', 'playing'].includes(v)) this._ps = v; }
  setActionHandler(a, f) { if (!MS_AKTIONEN.includes(a)) throw new TypeError("Failed to execute 'setActionHandler' on 'MediaSession': The provided value '" + a + "' is not a valid enum value of type MediaSessionAction."); (this._h || (this._h = {}))[a] = f || null; }
  setPositionState(s) { if (s !== undefined) { if (s.duration < 0 || s.position < 0 || s.position > s.duration) throw new TypeError("Failed to execute 'setPositionState' on 'MediaSession': The provided position cannot be greater than the duration."); } }
  setCameraActive() { return Promise.resolve(); } setMicrophoneActive() { return Promise.resolve(); }
}
const ms = Object.create(MediaSession.prototype);
nwert('mediaSession', ms); exp('MediaSession', MediaSession); exp('MediaMetadata', MediaMetadata);

class PluginArray { constructor() { ill(); } get length() { return 0; } item() { return null; } namedItem() { return null; } refresh() { } [Symbol.iterator]() { return [][Symbol.iterator](); } }
class MimeTypeArray { constructor() { ill(); } get length() { return 0; } item() { return null; } namedItem() { return null; } [Symbol.iterator]() { return [][Symbol.iterator](); } }
class Plugin { constructor() { ill(); } }
class MimeType { constructor() { ill(); } }
nwert('plugins', Object.create(PluginArray.prototype)); nwert('mimeTypes', Object.create(MimeTypeArray.prototype));
nwert('pdfViewerEnabled', false); nwert('javaEnabled', function javaEnabled() { return false; });
exp('PluginArray', PluginArray); exp('MimeTypeArray', MimeTypeArray); exp('Plugin', Plugin); exp('MimeType', MimeType);
nwert('appCodeName', 'Mozilla'); nwert('productSub', '20030107'); nwert('vendorSub', '');

class GeolocationPositionError { constructor() { ill(); } get PERMISSION_DENIED() { return 1; } get POSITION_UNAVAILABLE() { return 2; } get TIMEOUT() { return 3; } }
for (const [k, v] of [['PERMISSION_DENIED', 1], ['POSITION_UNAVAILABLE', 2], ['TIMEOUT', 3]]) Object.defineProperty(GeolocationPositionError, k, { value: v, enumerable: true });
class GeolocationPosition { constructor() { ill(); } }
class GeolocationCoordinates { constructor() { ill(); } }
let gwid = 0;
class Geolocation {
  constructor() { ill(); }
  getCurrentPosition(ok, err) {
    if (typeof ok !== 'function') throw new TypeError("Failed to execute 'getCurrentPosition' on 'Geolocation': 1 argument required, but only 0 present.");
    if (typeof err === 'function') addT(() => { const e = Object.create(GeolocationPositionError.prototype); frei(e, 'code', 1); frei(e, 'message', 'User denied Geolocation'); err(e); }, 0, [], 0);
  }
  watchPosition(ok, err) { this.getCurrentPosition(ok, err); return ++gwid; }
  clearWatch() { }
}
nwert('geolocation', Object.create(Geolocation.prototype));
exp('Geolocation', Geolocation); exp('GeolocationPositionError', GeolocationPositionError); exp('GeolocationPosition', GeolocationPosition); exp('GeolocationCoordinates', GeolocationCoordinates);

class BatteryManager extends EventTarget {
  constructor() { ill(); }
  get charging() { return true; } get chargingTime() { return 0; } get dischargingTime() { return Infinity; } get level() { return 1; }
}
let batt = null;
nwert('getBattery', function getBattery() { if (!batt) { batt = Object.create(BatteryManager.prototype); try { const t = new EventTarget(); for (const k of Reflect.ownKeys(t)) Object.defineProperty(batt, k, Object.getOwnPropertyDescriptor(t, k)); } catch (e) { } } return Promise.resolve(batt); });
exp('BatteryManager', BatteryManager);
nwert('vibrate', function vibrate(p) { return false; });
nwert('getGamepads', function getGamepads() { return [null, null, null, null]; });

/* --- Touch, TouchList --- */
class Touch {
  constructor(i) {
    if (!i || i.identifier === undefined) throw new TypeError("Failed to construct 'Touch': required member identifier is undefined.");
    if (!i.target) throw new TypeError("Failed to construct 'Touch': required member target is undefined.");
    const d = (k, v) => frei(this, k, v === undefined ? 0 : +v);
    frei(this, 'identifier', +i.identifier); frei(this, 'target', i.target);
    d('clientX', i.clientX); d('clientY', i.clientY); d('screenX', i.screenX); d('screenY', i.screenY); d('pageX', i.pageX === undefined ? i.clientX : i.pageX); d('pageY', i.pageY === undefined ? i.clientY : i.pageY);
    d('radiusX', i.radiusX); d('radiusY', i.radiusY); d('rotationAngle', i.rotationAngle); d('force', i.force);
  }
}
class TouchList { constructor() { ill(); } get length() { return this._n; } item(i) { return this[i] || null; } [Symbol.iterator]() { return Array.prototype[Symbol.iterator].call({ length: this._n, ...this }); } }
exp('Touch', Touch); exp('TouchList', TouchList);
exp('__touchList', arr => { const l = Object.create(TouchList.prototype); hide(l, '_n', arr.length); arr.forEach((t, i) => Object.defineProperty(l, i, { value: t, enumerable: true })); return l; });

/* --- Performance: Eintraege, Beobachter, Zeitpunkte --- */
const PE = [];                                            /* alle Eintraege (Messpunkte, Messungen, Ressourcen, Navigation, Malen) */
const OBS = new Set();
const ZEITEN = { mark: 1, measure: 1, navigation: 1, paint: 1, resource: 1 };
class PerformanceEntry {
  constructor() { ill(); }
  get name() { return this._d.name; } get entryType() { return this._d.entryType; } get startTime() { return this._d.startTime; } get duration() { return this._d.duration; }
  toJSON() { const o = {}; for (const k of ['name', 'entryType', 'startTime', 'duration']) o[k] = this[k]; return o; }
}
const mkEntry = (Kl, d) => { const e = Object.create(Kl.prototype); hide(e, '_d', d); return e; };
class PerformanceMark extends PerformanceEntry {
  constructor(name, o) {
    if (arguments.length < 1) throw new TypeError("Failed to construct 'PerformanceMark': 1 argument required, but only 0 present.");
    const e = mkEntry(PerformanceMark, { name: S(name), entryType: 'mark', startTime: o && o.startTime !== undefined ? +o.startTime : D.now(), duration: 0, detail: o && o.detail !== undefined ? structuredClone(o.detail) : null });
    if (!(e._d.startTime >= 0)) throw new TypeError("Failed to construct 'PerformanceMark': 'startTime' cannot be negative.");
    return e;
  }
  get detail() { return this._d.detail; }
  toJSON() { return Object.assign(super.toJSON(), { detail: this.detail }); }
}
class PerformanceMeasure extends PerformanceEntry { constructor() { ill(); } get detail() { return this._d.detail; } toJSON() { return Object.assign(super.toJSON(), { detail: this.detail }); } }
class PerformanceResourceTiming extends PerformanceEntry {
  constructor() { ill(); }
  get initiatorType() { return this._d.initiatorType; } get nextHopProtocol() { return this._d.nextHopProtocol; } get workerStart() { return 0; }
  get redirectStart() { return 0; } get redirectEnd() { return 0; } get fetchStart() { return this._d.startTime; } get domainLookupStart() { return this._d.startTime; } get domainLookupEnd() { return this._d.startTime; }
  get connectStart() { return this._d.startTime; } get connectEnd() { return this._d.startTime; } get secureConnectionStart() { return this._d.startTime; } get requestStart() { return this._d.startTime; }
  get responseStart() { return this._d.startTime + this._d.duration; } get responseEnd() { return this._d.startTime + this._d.duration; }
  get transferSize() { return this._d.transferSize; } get encodedBodySize() { return this._d.size; } get decodedBodySize() { return this._d.size; } get responseStatus() { return this._d.status; }
  get renderBlockingStatus() { return 'non-blocking'; } get contentType() { return this._d.contentType || ''; } get serverTiming() { return []; }
  toJSON() { const o = super.toJSON(); for (const k of ['initiatorType', 'nextHopProtocol', 'transferSize', 'encodedBodySize', 'decodedBodySize', 'responseStatus', 'serverTiming']) o[k] = this[k]; return o; }
}
class PerformanceNavigationTiming extends PerformanceResourceTiming {
  constructor() { ill(); }
  get type() { return 'navigate'; } get redirectCount() { return 0; } get unloadEventStart() { return 0; } get unloadEventEnd() { return 0; }
  get domInteractive() { return this._d.di; } get domContentLoadedEventStart() { return this._d.dcl; } get domContentLoadedEventEnd() { return this._d.dcl; } get domComplete() { return this._d.load; }
  get loadEventStart() { return this._d.load; } get loadEventEnd() { return this._d.load; } get activationStart() { return 0; } get criticalCHRestart() { return 0; }
}
class PerformancePaintTiming extends PerformanceEntry { constructor() { ill(); } }
class LargestContentfulPaint extends PerformanceEntry { constructor() { ill(); } }
class LayoutShift extends PerformanceEntry { constructor() { ill(); } }
class PerformanceEventTiming extends PerformanceEntry { constructor() { ill(); } }
class PerformanceElementTiming extends PerformanceEntry { constructor() { ill(); } }
class PerformanceServerTiming { constructor() { ill(); } }
class PerformanceLongTaskTiming extends PerformanceEntry { constructor() { ill(); } }
for (const [k, v] of Object.entries({ PerformanceEntry, PerformanceMark, PerformanceMeasure, PerformanceResourceTiming, PerformanceNavigationTiming, PerformancePaintTiming, LargestContentfulPaint, LayoutShift, PerformanceEventTiming, PerformanceElementTiming, PerformanceServerTiming, PerformanceLongTaskTiming })) exp(k, v);

let obsAnstoss = false;
const meldenSpaeter = () => { if (obsAnstoss) return; obsAnstoss = true; addT(() => { obsAnstoss = false; for (const o of [...OBS]) { if (!o._q.length) continue; const l = o._q; o._q = []; try { o._f.call(o, new PerformanceObserverEntryList(l), o, { droppedEntriesCount: 0 }); } catch (e) { D.msg('PerformanceObserver: ' + (e && e.message || e)); } } }, 0, [], 0); };
const eintrag = e => {
  PE.push(e); if (PE.length > 2000) PE.splice(0, 200);
  for (const o of OBS) if (o._t.has(e.entryType)) { o._q.push(e); meldenSpaeter(); }
};
class PerformanceObserverEntryList {
  constructor(l) { hide(this, '_l', l); }
  getEntries() { return this._l.slice(); }
  getEntriesByType(t) { return this._l.filter(e => e.entryType === t); }
  getEntriesByName(n, t) { return this._l.filter(e => e.name === n && (t === undefined || e.entryType === t)); }
}
class PerformanceObserver {
  constructor(f) { if (typeof f !== 'function') throw new TypeError("Failed to construct 'PerformanceObserver': The callback provided as parameter 1 is not a function."); hide(this, '_f', f); hide(this, '_t', new Set()); hide(this, '_q', []); }
  observe(o) {
    o = o || {}; let typen;
    if (o.entryTypes !== undefined) { if (o.type !== undefined) throw new TypeError("Failed to execute 'observe' on 'PerformanceObserver': An observe() call must not include both entryTypes and type arguments."); this._t.clear(); typen = [...o.entryTypes]; }
    else if (o.type !== undefined) typen = [S(o.type)];
    else throw new TypeError("Failed to execute 'observe' on 'PerformanceObserver': An observe() call must include either entryTypes or type arguments.");
    let nutzbar = 0; for (const t of typen) if (ZEITEN[t]) { this._t.add(t); nutzbar++; if (o.buffered) for (const e of PE) if (e.entryType === t) this._q.push(e); }
    if (!nutzbar) { D.msg('PerformanceObserver: Typ nicht unterstuetzt: ' + typen.join(', ')); return; }
    OBS.add(this); if (this._q.length) meldenSpaeter();
  }
  unobserve() { }
  disconnect() { OBS.delete(this); this._q = []; this._t.clear(); }
  takeRecords() { const l = this._q; this._q = []; return l; }
  static get supportedEntryTypes() { return ['mark', 'measure', 'navigation', 'paint', 'resource']; }
}
exp('PerformanceObserver', PerformanceObserver); exp('PerformanceObserverEntryList', PerformanceObserverEntryList);

class PerformanceNavigation { constructor() { ill(); } get type() { return 0; } get redirectCount() { return 0; } }
for (const [k, v] of [['TYPE_NAVIGATE', 0], ['TYPE_RELOAD', 1], ['TYPE_BACK_FORWARD', 2], ['TYPE_RESERVED', 255]]) Object.defineProperty(PerformanceNavigation.prototype, k, { value: v, enumerable: true });
class EventCounts { constructor() { ill(); } get size() { return 0; } get(k) { return undefined; } has() { return false; } keys() { return [][Symbol.iterator](); } values() { return [][Symbol.iterator](); } entries() { return [][Symbol.iterator](); } forEach() { } [Symbol.iterator]() { return [][Symbol.iterator](); } }
class Performance extends EventTarget {
  constructor() { ill(); }
  now() { return D.now(); }
  get timeOrigin() { return this._to; }
  get eventCounts() { return this._ec; }
  get navigation() { return this._nv; }
  get timing() { return this._tm; }
  get memory() { const m = D.heap ? D.heap() : [0, 0]; return { jsHeapSizeLimit: 2147483648, totalJSHeapSize: 33554432, usedJSHeapSize: 16777216 }; }
  mark(name, o) { const m = new PerformanceMark(name, o); eintrag(m); return m; }
  measure(name, a, b) {
    const jetzt = D.now(); let s = 0, e = jetzt, detail = null;
    const zeit = v => { if (typeof v === 'number') { if (v < 0) throw new TypeError("Failed to execute 'measure' on 'Performance': The measure's start/end cannot be negative."); return v; } const m = [...PE].reverse().find(x => x.entryType === 'mark' && x.name === S(v)); if (!m) { if (S(v) in this._tm) return Math.max(0, this._tm[S(v)] - this._tm.navigationStart); throw dex("Failed to execute 'measure' on 'Performance': The mark '" + S(v) + "' does not exist.", 'SyntaxError'); } return m.startTime; };
    if (a !== null && typeof a === 'object') {
      if (b !== undefined) throw new TypeError("Failed to execute 'measure' on 'Performance': If a non-empty PerformanceMeasureOptions object was passed, |end_mark| must not be passed.");
      if (a.detail !== undefined) detail = structuredClone(a.detail);
      if (a.start !== undefined) s = zeit(a.start); if (a.end !== undefined) e = zeit(a.end); else if (a.duration !== undefined && a.start !== undefined) e = s + +a.duration;
      if (a.start === undefined && a.duration !== undefined && a.end !== undefined) s = e - +a.duration;
    } else { if (a !== undefined) s = zeit(a); if (b !== undefined) e = zeit(b); }
    const m = mkEntry(PerformanceMeasure, { name: S(name), entryType: 'measure', startTime: s, duration: e - s, detail }); eintrag(m); return m;
  }
  getEntries() { return PE.slice().sort((x, y) => x.startTime - y.startTime); }
  getEntriesByType(t) { return PE.filter(e => e.entryType === S(t)).sort((x, y) => x.startTime - y.startTime); }
  getEntriesByName(n, t) { return PE.filter(e => e.name === S(n) && (t === undefined || e.entryType === S(t))).sort((x, y) => x.startTime - y.startTime); }
  clearMarks(n) { for (let i = PE.length - 1; i >= 0; i--) if (PE[i].entryType === 'mark' && (n === undefined || PE[i].name === S(n))) PE.splice(i, 1); }
  clearMeasures(n) { for (let i = PE.length - 1; i >= 0; i--) if (PE[i].entryType === 'measure' && (n === undefined || PE[i].name === S(n))) PE.splice(i, 1); }
  clearResourceTimings() { for (let i = PE.length - 1; i >= 0; i--) if (PE[i].entryType === 'resource') PE.splice(i, 1); }
  setResourceTimingBufferSize() { }
  toJSON() { return { timeOrigin: this.timeOrigin, timing: this.timing, navigation: { type: 0, redirectCount: 0 }, eventCounts: {} }; }
}
const alt = G.performance;
const pf = Object.create(Performance.prototype);
try { const t = new EventTarget(); for (const k of Reflect.ownKeys(t)) Object.defineProperty(pf, k, Object.getOwnPropertyDescriptor(t, k)); } catch (e) { }
hide(pf, '_to', alt && alt.timeOrigin || D.wall()); hide(pf, '_tm', alt && alt.timing || {}); hide(pf, '_nv', Object.create(PerformanceNavigation.prototype)); hide(pf, '_ec', Object.create(EventCounts.prototype));
exp('Performance', Performance); exp('PerformanceNavigation', PerformanceNavigation); exp('EventCounts', EventCounts);
exp('performance', pf);
/* Navigationseintrag und Malen: einmal beim Laden */
const nav0 = mkEntry(PerformanceNavigationTiming, { name: G.location ? G.location.href : '', entryType: 'navigation', startTime: 0, duration: 0, initiatorType: 'navigation', nextHopProtocol: '', transferSize: 0, size: 0, status: 200, di: 0, dcl: 0, load: 0 });
PE.push(nav0);
exp('__perfGeladen', () => { const t = D.now(); const d = nav0._d; d.di = t; d.dcl = t; d.load = t; d.duration = t; for (const n of ['first-paint', 'first-contentful-paint']) eintrag(mkEntry(PerformancePaintTiming, { name: n, entryType: 'paint', startTime: t, duration: 0 })); });
/* Ressourcen-Zeiten: fetch/XMLHttpRequest melden hierher */
exp('__perfRessource', (url, art, start, status, size) => {
  const e = mkEntry(PerformanceResourceTiming, { name: S(url), entryType: 'resource', startTime: start, duration: Math.max(0, D.now() - start), initiatorType: art, nextHopProtocol: /^https:/.test(S(url)) ? 'http/1.1' : '', transferSize: size ? size + 300 : 0, size: size || 0, status: status || 0 });
  eintrag(e);
});
}
