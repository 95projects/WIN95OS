// SPDX-License-Identifier: MPL-2.0
// Copyright (c) 2026 Quadrat
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.
/* ───────── Chromium-Abgleich, Runde 8 (Nov 2026): fehlende Schnittstellen und Mitglieder ─────────
 * Grundlage: Liste aller globalen Schnittstellen und Prototyp-Mitglieder eines aktuellen Chromium gegen unsere Liste.
 * Eingespleisst ans Ende von qjs_prelude.js. Reihenfolge: Range/Selection, Tabellen, Spiegelattribute, Formulare,
 * Ereignisse, Dokument/Fenster, XPath, SVG, Kleinigkeiten (View Transitions, Sprachausgabe, URLPattern, CloseWatcher ...). */
{
  const DEX = (m, n) => new G.DOMException(m, n);
  const fehlt = (o, k) => !(k in o);
  const setze = (proto, src) => { for (const k of Reflect.ownKeys(src)) if (fehlt(proto, k)) { const d = Object.getOwnPropertyDescriptor(src, k); d.enumerable = false; d.configurable = true; Object.defineProperty(proto, k, d); } };
  const typ = n => D.typ(n);
  const kinder = n => { const a = []; for (let c = D.erstes(n); c; c = D.naechstes(c)) a.push(c); return a; };
  const index = n => { let i = 0; for (let c = D.vorheriges(n); c; c = D.vorheriges(c)) i++; return i; };
  const laenge = n => { const t = typ(n); return t === 3 || t === 8 || t === 4 || t === 7 ? D.data(n).length : kinder(n).length; };
  const wurzel = n => { while (D.eltern(n)) n = D.eltern(n); return n; };
  const reflS = (proto, map) => { for (const [prop, attr] of Object.entries(map)) if (fehlt(proto, prop)) Object.defineProperty(proto, prop, { configurable: true, get() { return D.attr(this, attr) ?? ''; }, set(v) { D.attrset(this, attr, S(v)); } }); };
  const reflB = (proto, map) => { for (const [prop, attr] of Object.entries(map)) if (fehlt(proto, prop)) Object.defineProperty(proto, prop, { configurable: true, get() { return D.attr(this, attr) !== null; }, set(v) { if (v) D.attrset(this, attr, ''); else D.attrdel(this, attr); } }); };
  const reflN = (proto, map) => { for (const [prop, [attr, def]] of Object.entries(map)) if (fehlt(proto, prop)) Object.defineProperty(proto, prop, { configurable: true, get() { const v = parseInt(D.attr(this, attr), 10); return Number.isFinite(v) ? v : def; }, set(v) { D.attrset(this, attr, String(v | 0)); } }); };
  const klasseFuer = (tags, name, Basis) => {
    let K = G[name];
    if (!K) { K = { [name]: class extends (Basis || HTMLElement) { constructor() { throw new TypeError('Illegal constructor'); } } }[name]; exp(name, K); try { Object.defineProperty(K.prototype, Symbol.toStringTag, { value: name, configurable: true }); } catch (e) { } }
    for (const t of tags) if (!(t in tagKlassen) || tagKlassen[t] === HTMLElement.prototype) tagKlassen[t] = K.prototype;
    return K;
  };

  /* ── Range: echte Grenzpunkte (DOM-Standard), Inhalt klonen/herausloesen/loeschen, Vergleiche ── */
  const vergleich = (na, oa, nb, ob) => {   /* -1 vor, 0 gleich, 1 nach */
    if (na === nb) return oa === ob ? 0 : oa < ob ? -1 : 1;
    const pos = Node.prototype.compareDocumentPosition.call(na, nb);
    if (pos & 4) { /* nb folgt */
      if (pos & 16) { let c = nb; while (D.eltern(c) !== na) c = D.eltern(c); return index(c) < oa ? 1 : -1; }
      return -1;
    }
    if (pos & 8) { let c = na; while (D.eltern(c) !== nb) c = D.eltern(c); return index(c) < ob ? -1 : 1; }
    return 1;
  };
  /* lebende Ranges: bei Entfernen/Einfuegen von Knoten werden die Grenzpunkte nachgefuehrt (DOM-Standard 5.5) */
  const LEBEND = new Set();
  const jedeRange = f => { for (const w of LEBEND) { const r = w.deref(); if (!r) { LEBEND.delete(w); continue; } f(r); } };
  const vorEntfernen = k => {
    const p = D.eltern(k); if (!p || !LEBEND.size) return; const i = index(k);
    jedeRange(r => {
      if (r._sc === k || D.vorfahr(k, r._sc)) { r._sc = p; r._so = i; }
      if (r._ec === k || D.vorfahr(k, r._ec)) { r._ec = p; r._eo = i; }
      if (r._sc === p && r._so > i) r._so--;
      if (r._ec === p && r._eo > i) r._eo--;
    });
  };
  const nachEinfuegen = (p, k, anz) => {
    if (!LEBEND.size || !p) return; const i = index(k);
    jedeRange(r => { if (r._sc === p && r._so > i) r._so += anz; if (r._ec === p && r._eo > i) r._eo += anz; });
  };
  {
    const loesenAlt = D.loesen, vorAlt = D.vor, anhAlt = D.anhaengen;
    D.loesen = function (k) { vorEntfernen(k); return loesenAlt.call(this, k); };
    D.vor = function (p, k, ref) {
      if (!LEBEND.size) return vorAlt.call(this, p, k, ref);
      const frag = typ(k) === 11, liste = frag ? kinder(k) : [k];
      if (frag) for (const c of liste) vorEntfernen(c); else if (D.eltern(k)) vorEntfernen(k);
      const r = vorAlt.call(this, p, k, ref); if (r) nachEinfuegen(p, liste[0], liste.length); return r;
    };
    D.anhaengen = function (p, k) {
      if (!LEBEND.size) return anhAlt.call(this, p, k);
      const frag = typ(k) === 11, liste = frag ? kinder(k) : [k];
      if (frag) for (const c of liste) vorEntfernen(c); else if (D.eltern(k)) vorEntfernen(k);
      return anhAlt.call(this, p, k);
    };
  }
  const enthalten = (n, r) => wurzel(n) === wurzel(r.startContainer) && vergleich(n, 0, r.startContainer, r.startOffset) >= 0 && vergleich(n, laenge(n), r.endContainer, r.endOffset) <= 0;
  const RangeNeu = class Range {
    constructor() { this._sc = document; this._so = 0; this._ec = document; this._eo = 0; LEBEND.add(new WeakRef(this)); }
    get startContainer() { return this._sc; } get startOffset() { return this._so; } get endContainer() { return this._ec; } get endOffset() { return this._eo; }
    get collapsed() { return this._sc === this._ec && this._so === this._eo; }
    get commonAncestorContainer() { let a = this._sc; while (a && !(a === this._ec || D.vorfahr(a, this._ec))) a = D.eltern(a); return a; }
    _pruef(n, o) { if (!istKnoten(n)) throw new TypeError('parameter 1 is not of type Node'); if (typ(n) === 10) throw DEX('The node provided is of type DocumentType.', 'InvalidNodeTypeError'); o = o >>> 0; if (o > laenge(n)) throw DEX('The offset ' + o + ' is larger than the node\'s length (' + laenge(n) + ').', 'IndexSizeError'); return o; }
    setStart(n, o) { o = this._pruef(n, o); this._sc = n; this._so = o; if (wurzel(n) !== wurzel(this._ec) || vergleich(n, o, this._ec, this._eo) > 0) { this._ec = n; this._eo = o; } }
    setEnd(n, o) { o = this._pruef(n, o); this._ec = n; this._eo = o; if (wurzel(n) !== wurzel(this._sc) || vergleich(n, o, this._sc, this._so) < 0) { this._sc = n; this._so = o; } }
    setStartBefore(n) { const p = D.eltern(n); if (!p) throw DEX('the given Node has no parent.', 'InvalidNodeTypeError'); this.setStart(p, index(n)); }
    setStartAfter(n) { const p = D.eltern(n); if (!p) throw DEX('the given Node has no parent.', 'InvalidNodeTypeError'); this.setStart(p, index(n) + 1); }
    setEndBefore(n) { const p = D.eltern(n); if (!p) throw DEX('the given Node has no parent.', 'InvalidNodeTypeError'); this.setEnd(p, index(n)); }
    setEndAfter(n) { const p = D.eltern(n); if (!p) throw DEX('the given Node has no parent.', 'InvalidNodeTypeError'); this.setEnd(p, index(n) + 1); }
    collapse(zumStart) { if (zumStart) { this._ec = this._sc; this._eo = this._so; } else { this._sc = this._ec; this._so = this._eo; } }
    selectNode(n) { const p = D.eltern(n); if (!p) throw DEX('the given Node has no parent.', 'InvalidNodeTypeError'); const i = index(n); this._sc = this._ec = p; this._so = i; this._eo = i + 1; }
    selectNodeContents(n) { if (typ(n) === 10) throw DEX('The node provided is of type DocumentType.', 'InvalidNodeTypeError'); this._sc = this._ec = n; this._so = 0; this._eo = laenge(n); }
    compareBoundaryPoints(how, r) {
      how = +how; if (!(how >= 0 && how <= 3)) throw DEX('The comparison method provided must be one of START_TO_START, START_TO_END, END_TO_END, or END_TO_START.', 'NotSupportedError');
      if (wurzel(this._sc) !== wurzel(r.startContainer)) throw DEX('The two Ranges are not in the same tree.', 'WrongDocumentError');
      const [a, ao] = how === 0 || how === 3 ? [this._sc, this._so] : [this._ec, this._eo];
      const [b, bo] = how === 0 || how === 1 ? [r.startContainer, r.startOffset] : [r.endContainer, r.endOffset];
      return vergleich(a, ao, b, bo);
    }
    comparePoint(n, o) {
      if (wurzel(n) !== wurzel(this._sc)) throw DEX('The node provided and the Range are not in the same tree.', 'WrongDocumentError');
      o = this._pruef(n, o);
      if (vergleich(n, o, this._sc, this._so) < 0) return -1; if (vergleich(n, o, this._ec, this._eo) > 0) return 1; return 0;
    }
    isPointInRange(n, o) { if (wurzel(n) !== wurzel(this._sc)) return false; o = this._pruef(n, o); return vergleich(n, o, this._sc, this._so) >= 0 && vergleich(n, o, this._ec, this._eo) <= 0; }
    intersectsNode(n) {
      if (!istKnoten(n)) throw new TypeError("Failed to execute 'intersectsNode' on 'Range': parameter 1 is not of type 'Node'.");
      if (wurzel(n) !== wurzel(this._sc)) return false; const p = D.eltern(n); if (!p) return true; const i = index(n);
      return vergleich(p, i, this._ec, this._eo) < 0 && vergleich(p, i + 1, this._sc, this._so) > 0;
    }
    _bearbeiten(art) {   /* 0 loeschen, 1 klonen, 2 herausloesen */
      const frag = art ? document.createDocumentFragment() : null;
      if (this.collapsed) return frag;
      const sc = this._sc, so = this._so, ec = this._ec, eo = this._eo, cd = n => { const t = typ(n); return t === 3 || t === 8 || t === 4 || t === 7; };
      if (sc === ec && cd(sc)) {
        const d = D.data(sc), teil = d.slice(so, eo);
        if (art) { const k = D.klon(sc, false); D.dataset(k, teil); D.anhaengen(frag, k); }
        if (art !== 1) D.dataset(sc, d.slice(0, so) + d.slice(eo));
        if (art !== 1) this._eo = so;
        return frag;
      }
      const gem = this.commonAncestorContainer;
      let erstTeil = null, letztTeil = null;
      if (!(sc === gem || D.vorfahr(sc, gem) === false && false) && !(D.vorfahr(sc, ec))) { for (const c of kinder(gem)) if (c === sc || D.vorfahr(c, sc)) { erstTeil = c; break; } }
      if (!(ec === gem || D.vorfahr(ec, sc))) { for (const c of kinder(gem)) if (c === ec || D.vorfahr(c, ec)) { letztTeil = c; break; } }
      const ganz = kinder(gem).filter(c => enthalten(c, this));
      let neuN = sc, neuO = so;
      if (!(sc === ec || D.vorfahr(sc, ec))) { let r = sc; while (D.eltern(r) && D.eltern(r) !== gem && !D.vorfahr(D.eltern(r), ec)) r = D.eltern(r); neuN = D.eltern(r); neuO = index(r) + 1; }
      if (erstTeil) {
        if (cd(erstTeil)) { const d = D.data(sc); if (art) { const k = D.klon(sc, false); D.dataset(k, d.slice(so)); D.anhaengen(frag, k); } if (art !== 1) D.dataset(sc, d.slice(0, so)); }
        else { const k = art ? D.klon(erstTeil, false) : null; if (k) D.anhaengen(frag, k); const sub = new RangeNeu(); sub.setStart(sc, so); sub.setEnd(erstTeil, laenge(erstTeil)); const f2 = sub._bearbeiten(art); if (k && f2) while (D.erstes(f2)) D.anhaengen(k, D.erstes(f2)); }
      }
      for (const c of ganz) { if (art === 1) D.anhaengen(frag, D.klon(c, true)); else if (art === 2) D.anhaengen(frag, c); else D.loesen(c); }
      if (letztTeil) {
        if (cd(letztTeil)) { const d = D.data(ec); if (art) { const k = D.klon(ec, false); D.dataset(k, d.slice(0, eo)); D.anhaengen(frag, k); } if (art !== 1) D.dataset(ec, d.slice(eo)); }
        else { const k = art ? D.klon(letztTeil, false) : null; if (k) D.anhaengen(frag, k); const sub = new RangeNeu(); sub.setStart(letztTeil, 0); sub.setEnd(ec, eo); const f2 = sub._bearbeiten(art); if (k && f2) while (D.erstes(f2)) D.anhaengen(k, D.erstes(f2)); }
      }
      if (art !== 1) { this._sc = this._ec = neuN; this._so = this._eo = neuO; }
      return frag;
    }
    deleteContents() { this._bearbeiten(0); }
    cloneContents() { return this._bearbeiten(1); }
    extractContents() { return this._bearbeiten(2); }
    insertNode(n) {
      const sc = this._sc, so = this._so;
      if (typ(sc) === 8 || typ(sc) === 7 || (typ(sc) === 3 && !D.eltern(sc)) || sc === n) throw DEX('The node provided cannot be inserted here.', 'HierarchyRequestError');
      let eltern, ref;
      if (typ(sc) === 3) { ref = Text.prototype.splitText.call(sc, so); eltern = D.eltern(ref); }
      else { eltern = sc; ref = kinder(sc)[so] || null; }
      if (ref === n) ref = D.naechstes(n);
      if (D.eltern(n)) D.loesen(n);
      const neuLen = typ(n) === 11 ? kinder(n).length : 1;
      eltern.insertBefore(n, ref);
      if (this.collapsed) { this._ec = eltern; this._eo = (ref ? index(ref) : kinder(eltern).length); }
      void neuLen;
    }
    surroundContents(n) {
      const nicht = c => (c !== this._sc && D.vorfahr(c, this._sc) && !D.vorfahr(c, this._ec)) || (c !== this._ec && D.vorfahr(c, this._ec) && !D.vorfahr(c, this._sc));
      for (let c = this._sc; c; c = D.eltern(c)) if (typ(c) !== 3 && nicht(c)) throw DEX('The Range has partially selected a non-Text node.', 'InvalidStateError');
      const t = typ(n); if (t === 9 || t === 10 || t === 11) throw DEX('The node provided is of an invalid type.', 'InvalidNodeTypeError');
      const f = this.extractContents(); while (D.erstes(n)) D.loesen(D.erstes(n));
      this.insertNode(n); D.anhaengen(n, f); this.selectNode(n);
    }
    cloneRange() { const r = new RangeNeu(); r._sc = this._sc; r._so = this._so; r._ec = this._ec; r._eo = this._eo; return r; }
    detach() { }
    toString() {
      const sc = this._sc, ec = this._ec;
      if (sc === ec && typ(sc) === 3) return D.data(sc).slice(this._so, this._eo);
      let s = '';
      if (typ(sc) === 3) s += D.data(sc).slice(this._so);
      const ende = typ(ec) === 3 ? ec : (kinder(ec)[this._eo] || null);
      const naechster = n => { if (D.erstes(n)) return D.erstes(n); while (n) { if (D.naechstes(n)) return D.naechstes(n); n = D.eltern(n); } return null; };
      let n = typ(sc) === 3 ? naechster(sc) : (kinder(sc)[this._so] || naechster(sc));
      while (n && n !== ende && !(ende === null && !(n === ec || D.vorfahr(ec, n)))) { if (typ(n) === 3) s += D.data(n); n = naechster(n); }
      if (typ(ec) === 3 && ec !== sc) s += D.data(ec).slice(0, this._eo);
      return s;
    }
    createContextualFragment(h) { const t = D.neuel('div'); D.htmlset(t, S(h)); const f = document.createDocumentFragment(); while (D.erstes(t)) D.anhaengen(f, D.erstes(t)); return f; }
    getBoundingClientRect() { const n = typ(this._sc) === 1 ? this._sc : D.eltern(this._sc); return n && n.getBoundingClientRect ? n.getBoundingClientRect() : new DOMRect(0, 0, 0, 0); }
    getClientRects() { return [this.getBoundingClientRect()]; }
    expand() { }
  };
  for (const [k, v] of Object.entries({ START_TO_START: 0, START_TO_END: 1, END_TO_END: 2, END_TO_START: 3 })) { Object.defineProperty(RangeNeu, k, { value: v, enumerable: true }); Object.defineProperty(RangeNeu.prototype, k, { value: v, enumerable: true }); }
  Object.defineProperty(RangeNeu.prototype, Symbol.toStringTag, { value: 'Range', configurable: true });
  if (G.AbstractRange) Object.setPrototypeOf(RangeNeu.prototype, G.AbstractRange.prototype);
  exp('Range', RangeNeu);
  defs(Document.prototype, { createRange() { const r = new RangeNeu(); r._sc = r._ec = this; return r; } });

  /* ── Selection (eine Range; die gemalte Auswahl der Seite bleibt davon getrennt) ── */
  class Selection {
    constructor() { this._r = null; this._rueck = false; }
    get rangeCount() { return this._r ? 1 : 0; } get isCollapsed() { return !this._r || this._r.collapsed; }
    get type() { return !this._r ? 'None' : this._r.collapsed ? 'Caret' : 'Range'; }
    get anchorNode() { return this._r ? (this._rueck ? this._r.endContainer : this._r.startContainer) : null; }
    get anchorOffset() { return this._r ? (this._rueck ? this._r.endOffset : this._r.startOffset) : 0; }
    get focusNode() { return this._r ? (this._rueck ? this._r.startContainer : this._r.endContainer) : null; }
    get focusOffset() { return this._r ? (this._rueck ? this._r.startOffset : this._r.endOffset) : 0; }
    get direction() { return !this._r || this._r.collapsed ? 'none' : this._rueck ? 'backward' : 'forward'; }
    getRangeAt(i) { if (i !== 0 || !this._r) throw DEX('The index provided (' + i + ') is greater than or equal to the maximum bound (' + this.rangeCount + ').', 'IndexSizeError'); return this._r; }
    addRange(r) { if (!this._r) { this._r = r; this._rueck = false; } }
    removeRange(r) { if (r === this._r) this._r = null; else throw DEX('The given range isn\'t in document.', 'NotFoundError'); }
    removeAllRanges() { this._r = null; } empty() { this._r = null; }
    collapse(n, o) { if (n === null) { this._r = null; return; } const r = new RangeNeu(); r.setStart(n, o || 0); this._r = r; this._rueck = false; } setPosition(n, o) { this.collapse(n, o); }
    collapseToStart() { if (!this._r) throw DEX('there is no selection.', 'InvalidStateError'); const r = this._r.cloneRange(); r.collapse(true); this._r = r; }
    collapseToEnd() { if (!this._r) throw DEX('there is no selection.', 'InvalidStateError'); const r = this._r.cloneRange(); r.collapse(false); this._r = r; }
    extend(n, o) { if (!this._r) throw DEX('This Selection object doesn\'t have any Ranges.', 'InvalidStateError'); const a = this.anchorNode, ao = this.anchorOffset, r = new RangeNeu(); if (vergleich(n, o || 0, a, ao) < 0) { r.setStart(n, o || 0); r.setEnd(a, ao); this._rueck = true; } else { r.setStart(a, ao); r.setEnd(n, o || 0); this._rueck = false; } this._r = r; }
    setBaseAndExtent(a, ao, f, fo) { const r = new RangeNeu(); if (vergleich(f, fo, a, ao) < 0) { r.setStart(f, fo); r.setEnd(a, ao); this._rueck = true; } else { r.setStart(a, ao); r.setEnd(f, fo); this._rueck = false; } this._r = r; }
    selectAllChildren(n) { const r = new RangeNeu(); r.selectNodeContents(n); this._r = r; this._rueck = false; }
    deleteFromDocument() { if (this._r) this._r.deleteContents(); }
    containsNode(n, teil) { if (!this._r) return false; return teil ? this._r.intersectsNode(n) : enthalten(n, this._r); }
    modify() { } getComposedRanges() { return this._r ? [new StaticRange({ startContainer: this._r.startContainer, startOffset: this._r.startOffset, endContainer: this._r.endContainer, endOffset: this._r.endOffset })] : []; }
    toString() { if (this._r) return this._r.toString(); try { return altSel ? altSel().toString() : ''; } catch (e) { return ''; } }
  }
  const altSel = G.getSelection;
  exp('Selection', Selection);
  const dieAuswahl = new Selection();
  exp('getSelection', function getSelection() { return dieAuswahl; });
  defs(Document.prototype, { getSelection() { return dieAuswahl; } });

  /* ── Tabellen-DOM (HTMLTableElement, -Section, -Row, -Cell) ── */
  const TB = G.HTMLTableElement && G.HTMLTableElement.prototype;
  const kindTag = (n, tag) => kinder(n).filter(c => typ(c) === 1 && D.tag(c) === tag);
  const zeilenVon = t => { const r = []; const kopf = kindTag(t, 'thead'), rumpf = kinder(t).filter(c => typ(c) === 1 && (D.tag(c) === 'tbody' || D.tag(c) === 'tr')), fuss = kindTag(t, 'tfoot');
    for (const g of kopf) r.push(...kindTag(g, 'tr')); for (const g of rumpf) { if (D.tag(g) === 'tr') r.push(g); else r.push(...kindTag(g, 'tr')); } for (const g of fuss) r.push(...kindTag(g, 'tr')); return r; };
  if (TB) {
    Object.defineProperty(TB, 'rows', { configurable: true, get() { return zeilenVon(this); } });
    setze(TB, {
      get caption() { return kindTag(this, 'caption')[0] || null; },
      get tHead() { return kindTag(this, 'thead')[0] || null; }, get tFoot() { return kindTag(this, 'tfoot')[0] || null; },
      get tBodies() { return kindTag(this, 'tbody'); },
      createCaption() { let c = this.caption; if (!c) { c = document.createElement('caption'); this.insertBefore(c, D.erstes(this)); } return c; },
      deleteCaption() { const c = this.caption; if (c) D.loesen(c); },
      createTHead() { let h = this.tHead; if (!h) { h = document.createElement('thead'); const ref = kinder(this).find(c => typ(c) === 1 && !['caption', 'colgroup'].includes(D.tag(c))) || null; this.insertBefore(h, ref); } return h; },
      deleteTHead() { const h = this.tHead; if (h) D.loesen(h); },
      createTFoot() { let f = this.tFoot; if (!f) { f = document.createElement('tfoot'); this.appendChild(f); } return f; },
      deleteTFoot() { const f = this.tFoot; if (f) D.loesen(f); },
      createTBody() { const b = document.createElement('tbody'); const l = this.tBodies; const ref = l.length ? D.naechstes(l[l.length - 1]) : null; this.insertBefore(b, ref); return b; },
      insertRow(i) {
        if (i === undefined) i = -1; i = +i; const z = zeilenVon(this);
        if (i < -1 || i > z.length) throw DEX('The index provided (' + i + ') is outside the range [-1, ' + z.length + '].', 'IndexSizeError');
        const tr = document.createElement('tr');
        if (!z.length) { const b = this.tBodies; if (b.length) b[b.length - 1].appendChild(tr); else { const nb = document.createElement('tbody'); nb.appendChild(tr); this.appendChild(nb); } }
        else if (i === -1 || i === z.length) D.eltern(z[z.length - 1]).appendChild(tr);
        else D.eltern(z[i]).insertBefore(tr, z[i]);
        return tr;
      },
      deleteRow(i) { const z = zeilenVon(this); i = +i; if (i === -1) i = z.length - 1; if (i < 0 || i >= z.length) { if (i === -1 || (z.length === 0 && +arguments[0] === -1)) return; throw DEX('The index provided (' + i + ') is outside the range.', 'IndexSizeError'); } D.loesen(z[i]); },
    });
    reflS(TB, { align: 'align', bgColor: 'bgcolor', border: 'border', cellPadding: 'cellpadding', cellSpacing: 'cellspacing', frame: 'frame', rules: 'rules', summary: 'summary', width: 'width' });
  }
  const TS = G.HTMLTableSectionElement && G.HTMLTableSectionElement.prototype;
  if (TS) setze(TS, {
    get rows() { return kindTag(this, 'tr'); },
    insertRow(i) { if (i === undefined) i = -1; const z = kindTag(this, 'tr'); if (i < -1 || i > z.length) throw DEX('The provided index (' + i + ') is outside the range [-1, ' + z.length + '].', 'IndexSizeError'); const tr = document.createElement('tr'); this.insertBefore(tr, i === -1 || i === z.length ? null : z[i]); return tr; },
    deleteRow(i) { const z = kindTag(this, 'tr'); if (i === -1) i = z.length - 1; if (i < 0 || i >= z.length) { if (+arguments[0] === -1) return; throw DEX('The provided index (' + i + ') is outside the range.', 'IndexSizeError'); } D.loesen(z[i]); },
  });
  const TR = G.HTMLTableRowElement && G.HTMLTableRowElement.prototype;
  if (TR) {
    setze(TR, {
      get cells() { return kinder(this).filter(c => typ(c) === 1 && (D.tag(c) === 'td' || D.tag(c) === 'th')); },
      get rowIndex() { let t = D.eltern(this); if (t && D.tag(t) !== 'table') t = D.eltern(t); if (!t || D.tag(t) !== 'table') return -1; return zeilenVon(t).indexOf(this); },
      get sectionRowIndex() { const p = D.eltern(this); return p ? kindTag(p, 'tr').indexOf(this) : -1; },
      insertCell(i) { if (i === undefined) i = -1; const z = this.cells; if (i < -1 || i > z.length) throw DEX('The value provided (' + i + ') is outside the range [-1, ' + z.length + '].', 'IndexSizeError'); const td = document.createElement('td'); this.insertBefore(td, i === -1 || i === z.length ? null : z[i]); return td; },
      deleteCell(i) { const z = this.cells; if (i === -1) i = z.length - 1; if (i < 0 || i >= z.length) { if (+arguments[0] === -1) return; throw DEX('The value provided (' + i + ') is outside the range.', 'IndexSizeError'); } D.loesen(z[i]); },
    });
    reflS(TR, { align: 'align', bgColor: 'bgcolor', ch: 'char', chOff: 'charoff', vAlign: 'valign' });
  }
  const TC = G.HTMLTableCellElement && G.HTMLTableCellElement.prototype;
  if (TC) {
    setze(TC, { get cellIndex() { const p = D.eltern(this); return p && D.tag(p) === 'tr' ? TR && Object.getOwnPropertyDescriptor(TR, 'cells').get.call(p).indexOf(this) : -1; } });
    reflS(TC, { abbr: 'abbr', align: 'align', axis: 'axis', bgColor: 'bgcolor', ch: 'char', chOff: 'charoff', headers: 'headers', height: 'height', scope: 'scope', vAlign: 'valign', width: 'width' });
    reflB(TC, { noWrap: 'nowrap' });
    reflN(TC, { colSpan: ['colspan', 1], rowSpan: ['rowspan', 1] });
  }
  klasseFuer(['col', 'colgroup'], 'HTMLTableColElement'); reflN(G.HTMLTableColElement.prototype, { span: ['span', 1] });
  klasseFuer(['time'], 'HTMLTimeElement'); reflS(G.HTMLTimeElement.prototype, { dateTime: 'datetime' });
  klasseFuer(['q', 'blockquote'], 'HTMLQuoteElement'); reflS(G.HTMLQuoteElement.prototype, { cite: 'cite' });
  klasseFuer(['picture'], 'HTMLPictureElement');
  klasseFuer(['track'], 'HTMLTrackElement'); reflS(G.HTMLTrackElement.prototype, { kind: 'kind', src: 'src', srclang: 'srclang', label: 'label' }); reflB(G.HTMLTrackElement.prototype, { default: 'default' });
  for (const [k, v] of Object.entries({ NONE: 0, LOADING: 1, LOADED: 2, ERROR: 3 })) Object.defineProperty(G.HTMLTrackElement, k, { value: v, enumerable: true });
  if (!G.MathMLElement) exp('MathMLElement', class MathMLElement extends Element { constructor() { throw new TypeError('Illegal constructor'); } });

  /* ── Spiegelattribute an Element/HTMLElement (ARIA, inert, inputMode ...) ── */
  const ARIA8 = ['ariaAtomic', 'ariaAutoComplete', 'ariaBrailleLabel', 'ariaBrailleRoleDescription', 'ariaBusy', 'ariaChecked', 'ariaColCount', 'ariaColIndex', 'ariaColIndexText', 'ariaColSpan', 'ariaCurrent', 'ariaDescription', 'ariaDisabled', 'ariaExpanded', 'ariaHasPopup', 'ariaHidden', 'ariaInvalid', 'ariaKeyShortcuts', 'ariaLabel', 'ariaLevel', 'ariaLive', 'ariaModal', 'ariaMultiLine', 'ariaMultiSelectable', 'ariaOrientation', 'ariaPlaceholder', 'ariaPosInSet', 'ariaPressed', 'ariaReadOnly', 'ariaRelevant', 'ariaRequired', 'ariaRoleDescription', 'ariaRowCount', 'ariaRowIndex', 'ariaRowIndexText', 'ariaRowSpan', 'ariaSelected', 'ariaSetSize', 'ariaSort', 'ariaValueMax', 'ariaValueMin', 'ariaValueNow', 'ariaValueText', 'role'];
  for (const p of ARIA8) if (fehlt(Element.prototype, p)) {
    const attr = p === 'role' ? 'role' : 'aria-' + p.slice(4).toLowerCase();
    Object.defineProperty(Element.prototype, p, { configurable: true, get() { return D.attr(this, attr); }, set(v) { if (v === null) D.attrdel(this, attr); else D.attrset(this, attr, S(v)); } });
  }
  for (const p of ['ariaActiveDescendantElement']) if (fehlt(Element.prototype, p)) Object.defineProperty(Element.prototype, p, { configurable: true, get() { const id = D.attr(this, 'aria-activedescendant'); return id ? document.getElementById(id) : null; }, set(v) { if (v && v.id) D.attrset(this, 'aria-activedescendant', v.id); else D.attrdel(this, 'aria-activedescendant'); } });
  for (const p of ['ariaControlsElements', 'ariaDescribedByElements', 'ariaDetailsElements', 'ariaErrorMessageElements', 'ariaFlowToElements', 'ariaLabelledByElements', 'ariaOwnsElements', 'ariaActionsElements']) if (fehlt(Element.prototype, p)) {
    const attr = 'aria-' + p.slice(4, -8).toLowerCase();
    Object.defineProperty(Element.prototype, p, { configurable: true, get() { const v = D.attr(this, attr); return v === null ? null : v.split(/\s+/).filter(Boolean).map(i => document.getElementById(i)).filter(Boolean); }, set(v) { if (!v) D.attrdel(this, attr); else D.attrset(this, attr, [...v].map(e => e.id).filter(Boolean).join(' ')); } });
  }
  const HE = HTMLElement.prototype;
  reflS(HE, { autocapitalize: 'autocapitalize', enterKeyHint: 'enterkeyhint', inputMode: 'inputmode', nonce: 'nonce', accessKey: 'accesskey', dir: 'dir', lang: 'lang', title: 'title', translate_: 'translate' });
  reflB(HE, { inert: 'inert', autofocus: 'autofocus' });
  if (fehlt(HE, 'autocorrect')) Object.defineProperty(HE, 'autocorrect', { configurable: true, get() { return D.attr(this, 'autocorrect') !== 'off'; }, set(v) { D.attrset(this, 'autocorrect', v ? 'on' : 'off'); } });
  if (fehlt(HE, 'editContext')) Object.defineProperty(HE, 'editContext', { configurable: true, get() { return null; }, set(v) { } });
  if (fehlt(Element.prototype, 'activeViewTransition')) Object.defineProperty(Element.prototype, 'activeViewTransition', { configurable: true, get() { return null; } });

  /* ── Formulare: Eingabefelder ── */
  const IN = G.HTMLInputElement && G.HTMLInputElement.prototype;
  const labelsVon = el => { const r = []; const id = D.attr(el, 'id'); for (const l of D.suche(document, 'label', 0)) { const f = D.attr(l, 'for'); if (f !== null ? f === id && id : (D.vorfahr(l, el) && D.suche(l, 'input,select,textarea,button,meter,output,progress', 1)[0] === el)) r.push(l); } return r; };
  for (const K of ['HTMLInputElement', 'HTMLSelectElement', 'HTMLTextAreaElement', 'HTMLButtonElement', 'HTMLOutputElement', 'HTMLMeterElement', 'HTMLProgressElement']) if (G[K]) setze(G[K].prototype, { get labels() { return labelsVon(this); } });
  if (IN) {
    const numTyp = t => ['number', 'range', 'date', 'month', 'week', 'time', 'datetime-local'].includes(t);
    const datumZuMs = (t, v) => { if (!v) return NaN; if (t === 'date') return Date.parse(v + 'T00:00:00Z'); if (t === 'month') return Date.parse(v + '-01T00:00:00Z'); if (t === 'datetime-local') return Date.parse(v + 'Z'); if (t === 'time') { const m = /^(\d\d):(\d\d)(?::(\d\d(?:\.\d+)?))?$/.exec(v); return m ? ((+m[1]) * 3600 + (+m[2]) * 60 + (+(m[3] || 0))) * 1000 : NaN; } return NaN; };
    const msZuDatum = (t, ms) => { const d = new Date(ms), z = n => String(n).padStart(2, '0'); if (t === 'date') return d.toISOString().slice(0, 10); if (t === 'month') return d.toISOString().slice(0, 7); if (t === 'datetime-local') return d.toISOString().slice(0, 16); if (t === 'time') return z(d.getUTCHours()) + ':' + z(d.getUTCMinutes()); return ''; };
    setze(IN, {
      get valueAsNumber() { const t = (D.attr(this, 'type') || 'text').toLowerCase(); if (!numTyp(t)) return NaN; const v = this.value; if (t === 'number' || t === 'range') { const n = parseFloat(v); return v.trim() !== '' && Number.isFinite(n) ? n : NaN; } return datumZuMs(t, v); },
      set valueAsNumber(n) { const t = (D.attr(this, 'type') || 'text').toLowerCase(); if (!numTyp(t)) throw DEX('This input element does not support Number values.', 'InvalidStateError'); if (!Number.isFinite(+n)) { if (Number.isNaN(+n)) { this.value = ''; return; } throw new TypeError('The value provided is infinite.'); } this.value = (t === 'number' || t === 'range') ? String(+n) : msZuDatum(t, +n); },
      get valueAsDate() { const t = (D.attr(this, 'type') || 'text').toLowerCase(); if (!['date', 'month', 'week', 'time', 'datetime-local'].includes(t) || t === 'datetime-local') return null; const ms = datumZuMs(t, this.value); return Number.isFinite(ms) ? new Date(ms) : null; },
      set valueAsDate(d) { const t = (D.attr(this, 'type') || 'text').toLowerCase(); if (!['date', 'month', 'week', 'time'].includes(t)) throw DEX('This input element does not support Date values.', 'InvalidStateError'); this.value = d === null ? '' : msZuDatum(t, +d); },
      stepUp(n) { this._stufe(n === undefined ? 1 : +n); }, stepDown(n) { this._stufe(n === undefined ? -1 : -n); },
      _stufe(k) {
        const t = (D.attr(this, 'type') || 'text').toLowerCase(); if (!numTyp(t)) throw DEX('This form element is not steppable.', 'InvalidStateError');
        const st = D.attr(this, 'step'); if (st === 'any') throw DEX('This form element does not have an allowed value step.', 'InvalidStateError');
        const schritt = (parseFloat(st) > 0 ? parseFloat(st) : 1) * (t === 'date' ? 864e5 : t === 'time' ? 1000 * (st ? 1 : 60) : 1);
        let v = this.valueAsNumber; if (!Number.isFinite(v)) v = 0;
        let neu = v + schritt * k; const mn = parseFloat(D.attr(this, 'min')), mx = parseFloat(D.attr(this, 'max'));
        if (Number.isFinite(mn) && neu < mn) neu = mn; if (Number.isFinite(mx) && neu > mx) neu = mx;
        this.valueAsNumber = Math.round(neu * 1e10) / 1e10;
      },
      showPicker() { if (!aktivNutzer()) throw DEX('HTMLInputElement::showPicker() requires a user gesture.', 'NotAllowedError'); },
      get list() { const id = D.attr(this, 'list'); return id ? document.getElementById(id) : null; },
    });
    if (fehlt(IN, 'indeterminate')) { const IND = new WeakMap(); Object.defineProperty(IN, 'indeterminate', { configurable: true, get() { return !!IND.get(this); }, set(v) { IND.set(this, !!v); } }); }
    reflS(IN, { align: 'align', dirName: 'dirname', formAction: 'formaction', formEnctype: 'formenctype', formMethod: 'formmethod', formTarget: 'formtarget', useMap: 'usemap' });
    reflB(IN, { formNoValidate: 'formnovalidate', incremental: 'incremental', webkitdirectory: 'webkitdirectory' });
    if (fehlt(IN, 'webkitEntries')) Object.defineProperty(IN, 'webkitEntries', { configurable: true, get() { return []; } });
  }
  const aktivNutzer = () => { try { return !!(navigator.userActivation && navigator.userActivation.isActive); } catch (e) { return false; } };
  if (G.HTMLButtonElement) { reflS(G.HTMLButtonElement.prototype, { formAction: 'formaction', formEnctype: 'formenctype', formMethod: 'formmethod', formTarget: 'formtarget', command: 'command' }); reflB(G.HTMLButtonElement.prototype, { formNoValidate: 'formnovalidate' }); }

  /* ── Ereignisse: Tastatur/Maus/Rad ── */
  const mod = function (k) { k = S(k); return k === 'Alt' ? !!this.altKey : k === 'Control' ? !!this.ctrlKey : k === 'Shift' ? !!this.shiftKey : k === 'Meta' ? !!this.metaKey : false; };
  if (G.KeyboardEvent) {
    for (const [k, v] of Object.entries({ DOM_KEY_LOCATION_STANDARD: 0, DOM_KEY_LOCATION_LEFT: 1, DOM_KEY_LOCATION_RIGHT: 2, DOM_KEY_LOCATION_NUMPAD: 3 })) { if (fehlt(KeyboardEvent, k)) Object.defineProperty(KeyboardEvent, k, { value: v, enumerable: true }); if (fehlt(KeyboardEvent.prototype, k)) Object.defineProperty(KeyboardEvent.prototype, k, { value: v, enumerable: true }); }
    setze(KeyboardEvent.prototype, { getModifierState: mod, initKeyboardEvent(t, b, c, v, key, loc, ctrl, alt, shift, meta) { this.initEvent(t, b, c); Object.assign(this, { key: key === undefined ? '' : S(key), location: loc | 0, ctrlKey: !!ctrl, altKey: !!alt, shiftKey: !!shift, metaKey: !!meta }); } });
  }
  if (G.MouseEvent) setze(MouseEvent.prototype, { getModifierState: mod,
    initMouseEvent(t, b, c, v, det, sx, sy, cx, cy, ctrl, alt, shift, meta, btn, rel) { this.initEvent(t, b, c); Object.assign(this, { screenX: sx | 0, screenY: sy | 0, clientX: cx | 0, clientY: cy | 0, ctrlKey: !!ctrl, altKey: !!alt, shiftKey: !!shift, metaKey: !!meta, button: btn | 0, relatedTarget: rel || null }); } });
  if (G.WheelEvent) for (const [k, v] of Object.entries({ DOM_DELTA_PIXEL: 0, DOM_DELTA_LINE: 1, DOM_DELTA_PAGE: 2 })) { if (fehlt(WheelEvent, k)) Object.defineProperty(WheelEvent, k, { value: v, enumerable: true }); if (fehlt(WheelEvent.prototype, k)) Object.defineProperty(WheelEvent.prototype, k, { value: v, enumerable: true }); }
  if (G.FileReader) {
    for (const [k, v] of Object.entries({ EMPTY: 0, LOADING: 1, DONE: 2 })) { if (fehlt(FileReader, k)) Object.defineProperty(FileReader, k, { value: v, enumerable: true }); if (fehlt(FileReader.prototype, k)) Object.defineProperty(FileReader.prototype, k, { value: v, enumerable: true }); }
    setze(FileReader.prototype, { readAsBinaryString(b) { const fr = this; const r = new FileReader(); r.onload = () => { const u = new Uint8Array(r.result); let s = ''; for (let i = 0; i < u.length; i += 8192) s += String.fromCharCode.apply(null, u.subarray(i, i + 8192)); Object.defineProperty(fr, 'result', { value: s, configurable: true }); Object.defineProperty(fr, 'readyState', { value: 2, configurable: true }); fr.dispatchEvent(new ProgressEvent('load')); fr.dispatchEvent(new ProgressEvent('loadend')); if (typeof fr.onload === 'function') fr.onload({ target: fr }); }; r.readAsArrayBuffer(b); } });
  }
  if (G.CSSRule) for (const [k, v] of Object.entries({ STYLE_RULE: 1, CHARSET_RULE: 2, IMPORT_RULE: 3, MEDIA_RULE: 4, FONT_FACE_RULE: 5, PAGE_RULE: 6, KEYFRAMES_RULE: 7, KEYFRAME_RULE: 8, MARGIN_RULE: 9, NAMESPACE_RULE: 10, COUNTER_STYLE_RULE: 11, SUPPORTS_RULE: 12, FONT_FEATURE_VALUES_RULE: 14 })) { if (fehlt(CSSRule, k)) Object.defineProperty(CSSRule, k, { value: v, enumerable: true }); if (fehlt(CSSRule.prototype, k)) Object.defineProperty(CSSRule.prototype, k, { value: v, enumerable: true }); }

  /* ── Ereignis-Handler-Eigenschaften (on...), die noch fehlen, an Fenster, Dokument und Elementen ── */
  const HANDLER = ['abort', 'auxclick', 'beforeinput', 'beforematch', 'beforetoggle', 'cancel', 'canplay', 'canplaythrough', 'close', 'command', 'contentvisibilityautostatechange', 'contextlost', 'contextrestored', 'cuechange',
    'drag', 'dragenter', 'dragleave', 'dragover', 'durationchange', 'emptied', 'ended', 'formdata', 'loadeddata', 'loadedmetadata', 'mousewheel', 'pause', 'play', 'playing', 'ratechange', 'securitypolicyviolation',
    'seeked', 'seeking', 'slotchange', 'stalled', 'suspend', 'timeupdate', 'toggle', 'volumechange', 'waiting', 'webkitanimationend', 'webkitanimationiteration', 'webkitanimationstart', 'webkittransitionend',
    'gotpointercapture', 'lostpointercapture', 'pointerdown', 'pointermove', 'pointerup', 'pointercancel', 'pointerover', 'pointerout', 'pointerenter', 'pointerleave', 'selectstart', 'selectionchange',
    'beforexrselect', 'afterprint', 'beforeprint', 'languagechange', 'messageerror', 'rejectionhandled', 'unhandledrejection', 'search', 'appinstalled', 'beforeinstallprompt', 'pagereveal', 'pageswap',
    'scrollsnapchange', 'scrollsnapchanging', 'gamepadconnected', 'gamepaddisconnected', 'beforecopy', 'beforecut', 'beforepaste', 'freeze', 'resume', 'fullscreenchange', 'fullscreenerror',
    'pointerlockchange', 'pointerlockerror', 'prerenderingchange', 'webkitfullscreenchange', 'webkitfullscreenerror'];
  const HM = new WeakMap();
  for (const t of HANDLER) {
    if (('on' + t) in EventTarget.prototype) continue;
    let fn = null;
    Object.defineProperty(EventTarget.prototype, 'on' + t, { configurable: true, enumerable: false,
      get() { const m = HM.get(this); return (m && m[t]) || null; },
      set(f) {
        let m = HM.get(this); if (!m) HM.set(this, m = Object.create(null));
        if (m[t + '#']) this.removeEventListener(t, m[t + '#']);
        m[t] = typeof f === 'function' ? f : null; m[t + '#'] = null;
        if (m[t]) { const h = m[t], self = this; const w = function (ev) { const r = h.call(self, ev); if (r === false) ev.preventDefault(); }; m[t + '#'] = w; this.addEventListener(t, w); }
      } });
    void fn;
  }

  /* ── Dokument ── */
  const leer = () => undefined;
  setze(Document.prototype, {
    get doctype() { for (let c = D.erstes(this); c; c = D.naechstes(c)) if (typ(c) === 10) return c; return this === G.document ? (DOKTYP || (DOKTYP = Object.assign(Object.create((G.DocumentType || Object).prototype), { name: 'html', publicId: '', systemId: '', nodeType: 10, nodeName: 'html' }))) : null; },
    get dir() { const h = this.documentElement; return h ? (D.attr(h, 'dir') || '') : ''; }, set dir(v) { const h = this.documentElement; if (h) D.attrset(h, 'dir', S(v)); },
    get lastModified() { const d = new Date(), z = n => String(n).padStart(2, '0'); return z(d.getMonth() + 1) + '/' + z(d.getDate()) + '/' + d.getFullYear() + ' ' + z(d.getHours()) + ':' + z(d.getMinutes()) + ':' + z(d.getSeconds()); },
    get inputEncoding() { return 'UTF-8'; }, get xmlEncoding() { return null; }, get xmlVersion() { return null; }, get xmlStandalone() { return false; }, set xmlStandalone(v) { },
    get embeds() { return D.suche(this, 'embed', 0); }, get plugins() { return D.suche(this, 'embed', 0); }, get applets() { return []; },
    get fgColor() { return this.body ? D.attr(this.body, 'text') || '' : ''; }, set fgColor(v) { if (this.body) D.attrset(this.body, 'text', S(v)); },
    get bgColor() { return this.body ? D.attr(this.body, 'bgcolor') || '' : ''; }, set bgColor(v) { if (this.body) D.attrset(this.body, 'bgcolor', S(v)); },
    get linkColor() { return this.body ? D.attr(this.body, 'link') || '' : ''; }, set linkColor(v) { if (this.body) D.attrset(this.body, 'link', S(v)); },
    get vlinkColor() { return this.body ? D.attr(this.body, 'vlink') || '' : ''; }, set vlinkColor(v) { if (this.body) D.attrset(this.body, 'vlink', S(v)); },
    get alinkColor() { return this.body ? D.attr(this.body, 'alink') || '' : ''; }, set alinkColor(v) { if (this.body) D.attrset(this.body, 'alink', S(v)); },
    clear: leer, captureEvents: leer, releaseEvents: leer,
    queryCommandState() { return false; }, queryCommandValue() { return ''; }, queryCommandIndeterm() { return false; }, queryCommandEnabled() { return false; },
    get prerendering() { return false; }, get wasDiscarded() { return false; }, get webkitHidden() { return false; }, get webkitVisibilityState() { return 'visible'; },
    get webkitCurrentFullScreenElement() { return this.fullscreenElement || null; }, get rootElement() { return null; },
    get pictureInPictureEnabled() { return false; }, get pictureInPictureElement() { return null; }, exitPictureInPicture() { return Promise.reject(DEX('There is no Picture-in-Picture element in this document.', 'InvalidStateError')); },
    hasStorageAccess() { return Promise.resolve(true); }, requestStorageAccess() { return Promise.resolve(); }, requestStorageAccessFor() { return Promise.reject(DEX('Not supported.', 'NotAllowedError')); }, hasUnpartitionedCookieAccess() { return Promise.resolve(true); },
    get fragmentDirective() { return FD || (FD = new (G.FragmentDirective || (exp('FragmentDirective', class FragmentDirective { constructor() { throw new TypeError('Illegal constructor'); } }), G.FragmentDirective))()); },
    get featurePolicy() { return null; }, get timeline() { return G.DocumentTimeline ? (TL || (TL = new G.DocumentTimeline())) : null; },
    createAttribute(n) { n = S(n); if (!/^[^\s"'>/=]+$/.test(n)) throw DEX("The localName provided ('" + n + "') contains the invalid name-start character.", 'InvalidCharacterError'); return neuesAttr(n.toLowerCase(), '', null); },
    createAttributeNS(ns, q) { q = S(q); const i = q.indexOf(':'); return neuesAttr(q, '', ns === undefined || ns === '' ? null : ns, i >= 0 ? q.slice(0, i) : null, i >= 0 ? q.slice(i + 1) : q); },
    caretPositionFromPoint(x, y) { const el = this.elementFromPoint(x, y); if (!el) return null; const cp = Object.create(CaretPosition.prototype); Object.assign(cp, { offsetNode: el, offset: 0 }); return cp; },
    caretRangeFromPoint(x, y) { const el = this.elementFromPoint(x, y); if (!el) return null; const r = this.createRange(); r.setStart(el, 0); return r; },
    evaluate(expr, ctx, ns, typ_, res) { return xpAuswerten(S(expr), ctx || this, +typ_ || 0); },
    createExpression(expr) { const e = S(expr); xpParsen(e); const x = Object.create(XPathExpression.prototype); x._e = e; return x; },
    createNSResolver(n) { return n; },
    startViewTransition(cb) { return viewTransition(typeof cb === 'function' ? cb : cb && cb.update); },
    get activeViewTransition() { return AKT_VT; },
  });
  let DOKTYP = null, FD = null, TL = null;
  class CaretPosition { constructor() { throw new TypeError('Illegal constructor'); } getClientRect() { return this.offsetNode && this.offsetNode.getBoundingClientRect ? this.offsetNode.getBoundingClientRect() : null; } }
  exp('CaretPosition', CaretPosition);

  /* Attr-Objekte mit Bezug zum Element (getAttributeNode/setAttributeNode) */
  const AttrK = G.Attr;
  const neuesAttr = (name, wert, ns, prefix, lokal) => { const a = Object.create(AttrK.prototype); Object.defineProperties(a, { _n: { value: name, writable: true }, _v: { value: wert, writable: true }, _el: { value: null, writable: true }, _ns: { value: ns || null }, _p: { value: prefix || null }, _l: { value: lokal || name } }); return a; };
  setze(AttrK.prototype, {
    get name() { return this._n; }, get localName() { return this._l; }, get prefix() { return this._p; }, get namespaceURI() { return this._ns; },
    get value() { return this._el ? (D.attr(this._el, this._n) ?? this._v) : this._v; }, set value(v) { this._v = S(v); if (this._el) D.attrset(this._el, this._n, this._v); },
    get nodeValue() { return this.value; }, set nodeValue(v) { this.value = v; }, get textContent() { return this.value; }, set textContent(v) { this.value = v; },
    get ownerElement() { return this._el; }, get specified() { return true; }, get nodeType() { return 2; }, get nodeName() { return this._n; }, get ownerDocument() { return G.document; },
    get parentNode() { return null; }, get childNodes() { return []; }, get firstChild() { return null; }, cloneNode() { return neuesAttr(this._n, this.value, this._ns, this._p, this._l); },
  });
  const ATTRO = new WeakMap();
  const attrObj = (el, name) => { let m = ATTRO.get(el); if (!m) ATTRO.set(el, m = new Map()); let a = m.get(name); if (!a) { a = neuesAttr(name, D.attr(el, name) ?? ''); a._el = el; m.set(name, a); } return a; };
  setze(Element.prototype, {
    getAttributeNode(n) { n = S(n).toLowerCase(); return D.attr(this, n) === null ? null : attrObj(this, n); },
    getAttributeNodeNS(ns, l) { const q = Element.prototype.getAttributeNS ? (() => { for (let i = 0, a; (a = D.attrnr(this, i)); i++) { const j = a[0].indexOf(':'); if ((j >= 0 ? a[0].slice(j + 1) : a[0]) === S(l)) return a[0]; } return null; })() : null; return q ? attrObj(this, q) : null; },
    setAttributeNode(a) {
      if (!(a instanceof AttrK)) throw new TypeError("parameter 1 is not of type 'Attr'.");
      if (a._el && a._el !== this) throw DEX('The node provided is an attribute node that is already an attribute of another Element; attribute nodes must be explicitly cloned.', 'InUseAttributeError');
      const alt = D.attr(this, a._n) === null ? null : attrObj(this, a._n); if (alt === a) return a;
      if (alt) { alt._v = D.attr(this, a._n); alt._el = null; }
      D.attrset(this, a._n, a._v); a._el = this; let m = ATTRO.get(this); if (!m) ATTRO.set(this, m = new Map()); m.set(a._n, a); return alt;
    },
    setAttributeNodeNS(a) { return this.setAttributeNode(a); },
    removeAttributeNode(a) { if (!a || a._el !== this) throw DEX('The node provided is owned by another element.', 'NotFoundError'); a._v = D.attr(this, a._n) ?? a._v; D.attrdel(this, a._n); a._el = null; const m = ATTRO.get(this); if (m) m.delete(a._n); return a; },
  });
  /* NamedNodeMap: element.attributes als echte, lebende Sammlung */
  class NamedNodeMap {
    constructor() { throw new TypeError('Illegal constructor'); }
    get length() { let i = 0; while (D.attrnr(this._el, i)) i++; return i; }
    item(i) { const a = D.attrnr(this._el, i >>> 0); return a ? attrObj(this._el, a[0]) : null; }
    getNamedItem(n) { return this._el.getAttributeNode(n); } getNamedItemNS(ns, l) { return this._el.getAttributeNodeNS(ns, l); }
    setNamedItem(a) { return this._el.setAttributeNode(a); } setNamedItemNS(a) { return this._el.setAttributeNode(a); }
    removeNamedItem(n) { const a = this._el.getAttributeNode(n); if (!a) throw DEX("No item with name '" + n + "' was found.", 'NotFoundError'); return this._el.removeAttributeNode(a); }
    removeNamedItemNS(ns, l) { const a = this._el.getAttributeNodeNS(ns, l); if (!a) throw DEX('No item was found.', 'NotFoundError'); return this._el.removeAttributeNode(a); }
    [Symbol.iterator]() { const l = []; for (let i = 0; i < this.length; i++) l.push(this.item(i)); return l[Symbol.iterator](); }
  }
  exp('NamedNodeMap', NamedNodeMap);
  const NNM = new WeakMap();
  Object.defineProperty(Element.prototype, 'attributes', { configurable: true, get() {
    let m = NNM.get(this); if (m) return m;
    m = new Proxy(Object.create(NamedNodeMap.prototype, { _el: { value: this } }), {
      get(t, k, r) { if (typeof k === 'string') { if (/^\d+$/.test(k)) return t.item(+k); if (!(k in t) && D.attr(t._el, k.toLowerCase()) !== null) return t.getNamedItem(k); } const v = Reflect.get(t, k, t); return typeof v === 'function' ? v.bind(t) : v; },
      has(t, k) { if (typeof k === 'string' && /^\d+$/.test(k)) return +k < t.length; return Reflect.has(t, k); },
      ownKeys(t) { const k = []; for (let i = 0; i < t.length; i++) k.push(String(i)); return k; },
      getOwnPropertyDescriptor(t, k) { if (typeof k === 'string' && /^\d+$/.test(k) && +k < t.length) return { value: t.item(+k), enumerable: true, configurable: true }; return undefined; },
    });
    NNM.set(this, m); return m;
  } });

  /* ── Fenster ── */
  class BarProp { constructor() { throw new TypeError('Illegal constructor'); } get visible() { return true; } }
  exp('BarProp', BarProp);
  const bar = Object.create(BarProp.prototype);
  for (const n of ['locationbar', 'menubar', 'personalbar', 'scrollbars', 'statusbar', 'toolbar']) if (fehlt(G, n)) exp(n, bar);
  if (fehlt(G, 'status')) { let st = ''; Object.defineProperty(G, 'status', { configurable: true, get() { return st; }, set(v) { st = S(v); } }); }
  if (fehlt(G, 'clientInformation')) Object.defineProperty(G, 'clientInformation', { configurable: true, get() { return G.navigator; } });
  if (fehlt(G, 'screenLeft')) Object.defineProperty(G, 'screenLeft', { configurable: true, get() { return G.screenX || 0; } });
  if (fehlt(G, 'screenTop')) Object.defineProperty(G, 'screenTop', { configurable: true, get() { return G.screenY || 0; } });
  if (fehlt(G, 'offscreenBuffering')) exp('offscreenBuffering', true);
  if (fehlt(G, 'originAgentCluster')) exp('originAgentCluster', false);
  if (fehlt(G, 'credentialless')) exp('credentialless', false);
  if (fehlt(G, 'frameElement')) exp('frameElement', null);
  if (fehlt(G, 'styleMedia')) exp('styleMedia', { type: 'screen', matchMedium(q) { return G.matchMedia ? G.matchMedia(q).matches : false; } });
  for (const n of ['captureEvents', 'releaseEvents', 'moveBy', 'resizeBy']) if (fehlt(G, n)) exp(n, function () { });
  if (fehlt(G, 'find')) exp('find', function () { return false; });
  if (fehlt(G, 'webkitRequestAnimationFrame') && G.requestAnimationFrame) exp('webkitRequestAnimationFrame', G.requestAnimationFrame);
  if (fehlt(G, 'webkitCancelAnimationFrame') && G.cancelAnimationFrame) exp('webkitCancelAnimationFrame', G.cancelAnimationFrame);
  if (fehlt(G, 'webkitURL')) exp('webkitURL', G.URL);
  if (fehlt(G, 'WebKitMutationObserver') && G.MutationObserver) exp('WebKitMutationObserver', G.MutationObserver);
  if (fehlt(G, 'Navigator') && G.navigator) { const N = function Navigator() { throw new TypeError('Illegal constructor'); }; N.prototype = Object.getPrototypeOf(G.navigator); exp('Navigator', N); }
  if (fehlt(G, 'Location')) { const L = function Location() { throw new TypeError('Illegal constructor'); }; L.prototype = Object.getPrototypeOf(G.location); exp('Location', L); }
  if (fehlt(G, 'Screen') && G.screen) { const Sc = function Screen() { throw new TypeError('Illegal constructor'); }; Sc.prototype = Object.getPrototypeOf(G.screen); exp('Screen', Sc); }
  if (G.navigator) {
    const nav = G.navigator;
    if (fehlt(nav, 'userActivation')) { const UA = { get hasBeenActive() { return aktZeit > -1e8; }, get isActive() { return D.now() - aktZeit < 5000; } }; Object.defineProperty(nav, 'userActivation', { configurable: true, get() { return UA; } }); }
    if (fehlt(nav, 'mediaCapabilities')) Object.defineProperty(nav, 'mediaCapabilities', { configurable: true, get() { return { decodingInfo: () => Promise.resolve({ supported: false, smooth: false, powerEfficient: false }), encodingInfo: () => Promise.resolve({ supported: false, smooth: false, powerEfficient: false }) }; } });
    if (fehlt(nav, 'windowControlsOverlay')) Object.defineProperty(nav, 'windowControlsOverlay', { configurable: true, get() { return { visible: false, getTitlebarAreaRect: () => new DOMRect(0, 0, 0, 0), addEventListener() { }, removeEventListener() { } }; } });
    for (const n of ['webkitPersistentStorage', 'webkitTemporaryStorage']) if (fehlt(nav, n)) Object.defineProperty(nav, n, { configurable: true, get() { return { queryUsageAndQuota(ok) { if (ok) ok(0, 0); }, requestQuota(q, ok) { if (ok) ok(0); } }; } });
  }

  /* ── Sprachausgabe/-erkennung: Schnittstelle vorhanden, aber keine Stimmen (ehrlich: es wird nichts gesprochen) ── */
  class SpeechSynthesisVoice { constructor() { throw new TypeError('Illegal constructor'); } }
  class SpeechSynthesisUtterance extends EventTarget {
    constructor(t) { super(); this.text = t === undefined ? '' : S(t); this.lang = ''; this.voice = null; this.volume = 1; this.rate = 1; this.pitch = 1; this.onstart = this.onend = this.onerror = this.onpause = this.onresume = this.onboundary = this.onmark = null; }
  }
  class SpeechSynthesisEvent extends Event { constructor(t, o) { super(t, o); o = o || {}; this.utterance = o.utterance || null; this.charIndex = o.charIndex | 0; this.charLength = o.charLength | 0; this.elapsedTime = +o.elapsedTime || 0; this.name = o.name || ''; } }
  class SpeechSynthesisErrorEvent extends SpeechSynthesisEvent { constructor(t, o) { super(t, o); this.error = (o && o.error) || 'synthesis-unavailable'; } }
  class SpeechSynthesis extends EventTarget {
    constructor() { super(); this.onvoiceschanged = null; }
    get pending() { return false; } get speaking() { return false; } get paused() { return false; }
    getVoices() { return []; }
    speak(u) { if (!(u instanceof SpeechSynthesisUtterance)) throw new TypeError("parameter 1 is not of type 'SpeechSynthesisUtterance'."); setTimeout(() => { const e = new SpeechSynthesisErrorEvent('error', { utterance: u, error: 'synthesis-unavailable' }); if (typeof u.onerror === 'function') u.onerror(e); u.dispatchEvent(e); }, 0); }
    cancel() { } pause() { } resume() { }
  }
  for (const [n, K] of Object.entries({ SpeechSynthesisVoice, SpeechSynthesisUtterance, SpeechSynthesisEvent, SpeechSynthesisErrorEvent, SpeechSynthesis })) if (fehlt(G, n)) exp(n, K);
  if (fehlt(G, 'speechSynthesis')) { const ss = Object.create(SpeechSynthesis.prototype); ss.onvoiceschanged = null; exp('speechSynthesis', ss); }
  class SpeechRecognition extends EventTarget {
    constructor() { super(); this.lang = ''; this.continuous = false; this.interimResults = false; this.maxAlternatives = 1; this.grammars = null; }
    start() { setTimeout(() => { const e = new Event('error'); e.error = 'not-allowed'; e.message = 'Spracherkennung ist nicht verfuegbar.'; if (typeof this.onerror === 'function') this.onerror(e); this.dispatchEvent(e); const en = new Event('end'); if (typeof this.onend === 'function') this.onend(en); this.dispatchEvent(en); }, 0); }
    stop() { } abort() { }
  }
  class SpeechGrammarList { constructor() { this.length = 0; } addFromString() { } addFromURI() { } item() { return null; } }
  class SpeechGrammar { constructor() { this.src = ''; this.weight = 1; } }
  class SpeechRecognitionEvent extends Event { constructor(t, o) { super(t, o); this.resultIndex = (o && o.resultIndex) | 0; this.results = (o && o.results) || []; } }
  class SpeechRecognitionErrorEvent extends Event { constructor(t, o) { super(t, o); this.error = (o && o.error) || ''; this.message = (o && o.message) || ''; } }
  for (const [n, K] of Object.entries({ SpeechRecognition, SpeechGrammarList, SpeechGrammar, SpeechRecognitionEvent, SpeechRecognitionErrorEvent })) { if (fehlt(G, n)) exp(n, K); if (fehlt(G, 'webkit' + n)) exp('webkit' + n, K); }
  if (fehlt(G, 'webkitSpeechRecognitionError')) exp('webkitSpeechRecognitionError', SpeechRecognitionErrorEvent);

  /* ── View Transitions: Rueckruf laeuft, ohne Animation (Zustand wechselt sofort) ── */
  let AKT_VT = null;
  class ViewTransitionTypeSet extends Set { }
  class ViewTransition {
    constructor() { throw new TypeError('Illegal constructor'); }
    skipTransition() { this._skip = true; }
    get types() { return this._types; } get transitionRoot() { return G.document.documentElement; }
  }
  const viewTransition = (cb) => {
    const vt = Object.create(ViewTransition.prototype);
    vt._types = new ViewTransitionTypeSet();
    let fertigAuf, fertigAb; const upd = Promise.resolve().then(() => cb ? cb() : undefined);
    vt.updateCallbackDone = upd.then(() => undefined);
    vt.ready = upd.then(() => { throw DEX('Transition was skipped', 'AbortError'); });
    vt.ready.catch(() => { });
    vt.finished = upd.then(() => { AKT_VT = null; }, () => { AKT_VT = null; });
    AKT_VT = vt; void fertigAuf; void fertigAb;
    return vt;
  };
  exp('ViewTransition', ViewTransition); exp('ViewTransitionTypeSet', ViewTransitionTypeSet);

  /* ── CloseWatcher (Esc schliesst; requestClose/close/destroy) ── */
  if (fehlt(G, 'CloseWatcher')) {
    const AKT = [];
    class CloseWatcher extends EventTarget {
      constructor(o) { super(); this.oncancel = null; this.onclose = null; this._aktiv = true; AKT.push(this); const sig = o && o.signal; if (sig) { if (sig.aborted) this.destroy(); else sig.addEventListener('abort', () => this.destroy()); } }
      requestClose() { if (!this._aktiv) return; const c = new Event('cancel', { cancelable: true }); if (typeof this.oncancel === 'function') this.oncancel(c); this.dispatchEvent(c); if (!c.defaultPrevented) this.close(); }
      close() { if (!this._aktiv) return; this.destroy(); const e = new Event('close'); if (typeof this.onclose === 'function') this.onclose(e); this.dispatchEvent(e); }
      destroy() { this._aktiv = false; const i = AKT.indexOf(this); if (i >= 0) AKT.splice(i, 1); }
    }
    exp('CloseWatcher', CloseWatcher);
    G.addEventListener('keydown', e => { if (e.key === 'Escape' && AKT.length) AKT[AKT.length - 1].requestClose(); });
  }

  /* ── URLPattern (Mustervergleich fuer Adressen: :name, *, (regex), {gruppe}?) ── */
  if (fehlt(G, 'URLPattern')) {
    const TEILE = ['protocol', 'username', 'password', 'hostname', 'port', 'pathname', 'search', 'hash'];
    const muster = (p, teil) => {
      if (p === undefined) return { re: /^.*$/su, namen: [], roh: '*' };
      let re = '', namen = [], i = 0, anon = 0; const tr = teil === 'hostname' ? '[^.]' : teil === 'pathname' ? '[^/]' : '.';
      while (i < p.length) {
        const c = p[i];
        if (c === '\\') { re += '\\' + p[i + 1]; i += 2; continue; }
        if (c === ':') { const m = /^:([A-Za-z_$][\w$]*)/.exec(p.slice(i)); if (m) { i += m[0].length; let sub = tr + '+?'; if (p[i] === '(') { let t = 1, j = i + 1; while (j < p.length && t) { if (p[j] === '(') t++; else if (p[j] === ')') t--; j++; } sub = p.slice(i + 1, j - 1); i = j; } let mod = ''; if ('?*+'.includes(p[i])) mod = p[i++]; namen.push(m[1]); re += mod === '?' ? '(' + sub + ')?' : mod === '*' ? '((?:' + sub + ')*)' : mod === '+' ? '((?:' + sub + ')+)' : '(' + sub + ')'; if (teil === 'pathname' && mod === '?' && re.endsWith(')?')) { re = re.replace(/\/\((.*)\)\?$/, '(?:/($1))?'); } continue; } }
        if (c === '*') { namen.push(String(anon++)); re += '(.*)'; i++; continue; }
        if (c === '(') { let t = 1, j = i + 1; while (j < p.length && t) { if (p[j] === '(') t++; else if (p[j] === ')') t--; j++; } namen.push(String(anon++)); re += '(' + p.slice(i + 1, j - 1) + ')'; i = j; continue; }
        if (c === '{') { const j = p.indexOf('}', i); const inn = muster(p.slice(i + 1, j), teil); i = j + 1; let mod = ''; if ('?*+'.includes(p[i])) mod = p[i++]; re += '(?:' + inn.re.source.slice(1, -1) + ')' + mod; namen.push(...inn.namen); continue; }
        re += c.replace(/[.+?^$|[\]]/g, '\\$&'); i++;
      }
      return { re: new RegExp('^' + re + '$', 'u'), namen, roh: p };
    };
    class URLPattern {
      constructor(eing, basis, opt) {
        let o = {};
        if (typeof eing === 'string') {
          const s = eing;
          if (/^[a-z][a-z0-9+.-]*:\/\//i.test(s) || basis) { const m = /^([^:]+):\/\/([^/?#]*)([^?#]*)(?:\?([^#]*))?(?:#(.*))?$/.exec(s); if (m) { o = { protocol: m[1], hostname: m[2].split(':')[0], port: m[2].includes(':') ? m[2].split(':')[1] : '', pathname: m[3] || '/', search: m[4], hash: m[5] }; } else { const b = new URL(S(basis)); o = { protocol: b.protocol.slice(0, -1), hostname: b.hostname, port: b.port, pathname: s.split(/[?#]/)[0] }; } }
          else o = { pathname: s.split(/[?#]/)[0] };
        } else o = Object.assign({}, eing || {});
        this._m = {}; for (const t of TEILE) this._m[t] = muster(o[t], t);
        for (const t of TEILE) Object.defineProperty(this, t, { value: o[t] === undefined ? '*' : S(o[t]), enumerable: true });
        this.hasRegExpGroups = TEILE.some(t => /\((?!\?)/.test(o[t] || ''));
        void opt;
      }
      _zerlegen(eing, basis) {
        let u; try { u = typeof eing === 'string' ? new URL(eing, basis) : null; } catch (e) { return null; }
        if (u) return { protocol: u.protocol.slice(0, -1), username: u.username, password: u.password, hostname: u.hostname, port: u.port, pathname: u.pathname, search: u.search.slice(1), hash: u.hash.slice(1), input: eing };
        return Object.assign({ protocol: '', username: '', password: '', hostname: '', port: '', pathname: '', search: '', hash: '' }, eing);
      }
      test(eing, basis) { return this.exec(eing, basis) !== null; }
      exec(eing, basis) {
        const t = this._zerlegen(eing, basis); if (!t) return null; const r = { inputs: [eing] };
        for (const k of TEILE) { const m = this._m[k], w = m.re.exec(S(t[k] ?? '')); if (!w) return null; const g = {}; m.namen.forEach((n, i) => g[n] = w[i + 1]); r[k] = { input: S(t[k] ?? ''), groups: g }; }
        return r;
      }
      static compareComponent(c, a, b) { return S(a[c]).localeCompare(S(b[c])); }
    }
    exp('URLPattern', URLPattern);
  }

  /* ── Sanitizer / setHTML (Skripte, Ereignis-Attribute und javascript:-Adressen werden entfernt) ── */
  if (fehlt(G, 'Sanitizer')) {
    class Sanitizer { constructor(c) { this._c = c || {}; } get() { return this._c; } allowElement() { } removeElement() { } replaceElementWithChildren() { } allowAttribute() { } removeAttribute() { } setComments() { } setDataAttributes() { } removeUnsafe() { } }
    exp('Sanitizer', Sanitizer);
    const saeubern = n => { for (const c of kinder(n)) { if (typ(c) !== 1) continue; const t = D.tag(c); if (['script', 'iframe', 'object', 'embed', 'frame', 'frameset', 'noscript'].includes(t)) { D.loesen(c); continue; } for (let i = 0, a; (a = D.attrnr(c, i));) { if (/^on/i.test(a[0]) || (/^(href|src|action|formaction|xlink:href)$/i.test(a[0]) && /^\s*javascript:/i.test(a[1]))) D.attrdel(c, a[0]); else i++; } saeubern(c); } };
    const sicher = function (h) { D.htmlset(this, S(h)); saeubern(this); };
    setze(Element.prototype, { setHTML: sicher, setHTMLUnsafe(h) { D.htmlset(this, S(h)); }, getHTML() { return D.html(this); } });
    if (G.ShadowRoot) setze(ShadowRoot.prototype, { setHTML(h) { this.innerHTML = S(h); }, setHTMLUnsafe(h) { this.innerHTML = S(h); } });
    if (fehlt(Document, 'parseHTMLUnsafe')) Document.parseHTMLUnsafe = h => new DOMParser().parseFromString(S(h), 'text/html');
    if (fehlt(Document, 'parseHTML')) Document.parseHTML = h => { const d = new DOMParser().parseFromString(S(h), 'text/html'); saeubern(d); return d; };
  }
  setze(Element.prototype, { moveBefore(n, r) { return this.insertBefore(n, r); } });
  setze(Document.prototype, { moveBefore(n, r) { return this.insertBefore(n, r); } });
  setze(DocumentFragment.prototype, { moveBefore(n, r) { return this.insertBefore(n, r); } });

  /* ── XMLDocument ── */
  if (fehlt(G, 'XMLDocument')) exp('XMLDocument', class XMLDocument extends Document { constructor() { throw new TypeError('Illegal constructor'); } });

  /* ── XPath (Teilmenge von XPath 1.0: Achsen child/descendant/parent/ancestor/following-sibling/preceding-sibling/self/attribute,
       Knotentests, Praedikate mit Zahlen, Vergleichen, and/or, Funktionen position(), last(), count(), contains(), starts-with(),
       text(), normalize-space(), string(), not(), name(), local-name(), string-length(), concat()) ── */
  const XR = { ANY_TYPE: 0, NUMBER_TYPE: 1, STRING_TYPE: 2, BOOLEAN_TYPE: 3, UNORDERED_NODE_ITERATOR_TYPE: 4, ORDERED_NODE_ITERATOR_TYPE: 5, UNORDERED_NODE_SNAPSHOT_TYPE: 6, ORDERED_NODE_SNAPSHOT_TYPE: 7, ANY_UNORDERED_NODE_TYPE: 8, FIRST_ORDERED_NODE_TYPE: 9 };
  class XPathResult {
    constructor() { throw new TypeError('Illegal constructor'); }
    get resultType() { return this._t; }
    get numberValue() { if (this._t !== 1) throw new TypeError('The result type is not a number.'); return this._w; }
    get stringValue() { if (this._t !== 2) throw new TypeError('The result type is not a string.'); return this._w; }
    get booleanValue() { if (this._t !== 3) throw new TypeError('The result type is not a boolean.'); return this._w; }
    get singleNodeValue() { if (this._t !== 8 && this._t !== 9) throw new TypeError('The result type is not a single node.'); return this._w[0] || null; }
    get snapshotLength() { if (this._t !== 6 && this._t !== 7) throw new TypeError('The result type is not a snapshot.'); return this._w.length; }
    get invalidIteratorState() { return false; }
    snapshotItem(i) { if (this._t !== 6 && this._t !== 7) throw new TypeError('The result type is not a snapshot.'); return this._w[i] || null; }
    iterateNext() { if (this._t !== 4 && this._t !== 5) throw new TypeError('The result type is not an iterator.'); return this._w[this._i++] || null; }
  }
  for (const [k, v] of Object.entries(XR)) { Object.defineProperty(XPathResult, k, { value: v, enumerable: true }); Object.defineProperty(XPathResult.prototype, k, { value: v, enumerable: true }); }
  class XPathExpression { constructor() { throw new TypeError('Illegal constructor'); } evaluate(ctx, t) { return xpAuswerten(this._e, ctx, +t || 0); } }
  class XPathEvaluator { createExpression(e) { return G.document.createExpression(e); } createNSResolver(n) { return n; } evaluate(e, c, ns, t) { return xpAuswerten(S(e), c, +t || 0); } }
  exp('XPathResult', XPathResult); exp('XPathExpression', XPathExpression); exp('XPathEvaluator', XPathEvaluator);
  if (fehlt(G, 'XSLTProcessor')) exp('XSLTProcessor', class XSLTProcessor { importStylesheet() { } transformToFragment() { return null; } transformToDocument() { return null; } setParameter() { } getParameter() { return null; } removeParameter() { } clearParameters() { } reset() { } });
  /* Zerlegen in Zeichen */
  const xpTokens = s => {
    const t = []; let i = 0;
    while (i < s.length) {
      const c = s[i];
      if (/\s/.test(c)) { i++; continue; }
      if (s.startsWith('//', i)) { t.push('//'); i += 2; continue; }
      if (s.startsWith('::', i)) { t.push('::'); i += 2; continue; }
      if (s.startsWith('..', i)) { t.push('..'); i += 2; continue; }
      if (s.startsWith('!=', i) || s.startsWith('<=', i) || s.startsWith('>=', i)) { t.push(s.substr(i, 2)); i += 2; continue; }
      if ('/[]()@,|=<>*.+-$'.includes(c) && !(c === '.' && /\d/.test(s[i + 1] || ''))) { t.push(c); i++; continue; }
      if (c === '"' || c === "'") { const j = s.indexOf(c, i + 1); if (j < 0) throw DEX("The string '" + s + "' is not a valid XPath expression.", 'SyntaxError'); t.push({ s: s.slice(i + 1, j) }); i = j + 1; continue; }
      const m = /^(\d+(\.\d*)?|\.\d+)/.exec(s.slice(i)); if (m) { t.push({ n: +m[0] }); i += m[0].length; continue; }
      const w = /^[A-Za-z_][\w.\-]*(:[A-Za-z_*][\w.\-]*)?/.exec(s.slice(i)); if (w) { t.push(w[0]); i += w[0].length; continue; }
      throw DEX("The string '" + s + "' is not a valid XPath expression.", 'SyntaxError');
    }
    return t;
  };
  const xpParsen = s => {
    const t = xpTokens(s); let p = 0;
    const peek = () => t[p], weg = x => { if (x !== undefined && t[p] !== x) throw DEX("The string '" + s + "' is not a valid XPath expression.", 'SyntaxError'); return t[p++]; };
    const ODER = () => { let l = UND(); while (peek() === 'or') { p++; l = { op: 'or', l, r: UND() }; } return l; };
    const UND = () => { let l = GLEICH(); while (peek() === 'and') { p++; l = { op: 'and', l, r: GLEICH() }; } return l; };
    const GLEICH = () => { let l = REL(); while (peek() === '=' || peek() === '!=') { const o = t[p++]; l = { op: o, l, r: REL() }; } return l; };
    const REL = () => { let l = ADD(); while (['<', '>', '<=', '>='].includes(peek())) { const o = t[p++]; l = { op: o, l, r: ADD() }; } return l; };
    const ADD = () => { let l = MUL(); while (peek() === '+' || peek() === '-') { const o = t[p++]; l = { op: o, l, r: MUL() }; } return l; };
    const MUL = () => { let l = UNAER(); while (peek() === '*' && p > 0 || ['div', 'mod'].includes(peek())) { if (peek() === '*' && !(typeof t[p - 1] === 'object' || t[p - 1] === ')' || t[p - 1] === ']' || /^[\w]/.test(t[p - 1] || ''))) break; const o = t[p++]; l = { op: o, l, r: UNAER() }; } return l; };
    const UNAER = () => { if (peek() === '-') { p++; return { op: 'neg', l: UNAER() }; } return VEREIN(); };
    const VEREIN = () => { let l = PFAD(); while (peek() === '|') { p++; l = { op: '|', l, r: PFAD() }; } return l; };
    const istSchritt = x => x === '.' || x === '..' || x === '@' || x === '*' || (typeof x === 'string' && /^[A-Za-z_]/.test(x) && t[p + 1] !== '(' || ['text', 'node', 'comment', 'processing-instruction'].includes(x));
    const PFAD = () => {
      let start = null, schritte = [];
      if (peek() === '/' || peek() === '//') {
        start = 'wurzel';
        if (peek() === '//') { p++; schritte.push({ achse: 'descendant-or-self', test: 'node()' , pr: [] }); schritte.push(SCHRITT()); }
        else { p++; if (peek() !== undefined && istSchritt(peek())) schritte.push(SCHRITT()); }
      } else if (typeof peek() === 'object' || peek() === '(' || peek() === '$' || (typeof peek() === 'string' && t[p + 1] === '(' && !['text', 'node', 'comment', 'processing-instruction'].includes(peek()))) {
        let prim = PRIMAER(); const pr = []; while (peek() === '[') { p++; pr.push(ODER()); weg(']'); }
        if (pr.length) prim = { op: 'filter', l: prim, pr };
        if (peek() !== '/' && peek() !== '//') return prim;
        start = prim;
      } else schritte.push(SCHRITT());
      while (peek() === '/' || peek() === '//') { if (t[p++] === '//') schritte.push({ achse: 'descendant-or-self', test: 'node()', pr: [] }); schritte.push(SCHRITT()); }
      return { op: 'pfad', start, schritte };
    };
    const SCHRITT = () => {
      if (peek() === '.') { p++; return { achse: 'self', test: 'node()', pr: [] }; }
      if (peek() === '..') { p++; return { achse: 'parent', test: 'node()', pr: [] }; }
      let achse = 'child';
      if (peek() === '@') { p++; achse = 'attribute'; }
      else if (typeof peek() === 'string' && t[p + 1] === '::') { achse = t[p]; p += 2; }
      let test = t[p++];
      if (typeof test !== 'string') throw DEX("The string '" + s + "' is not a valid XPath expression.", 'SyntaxError');
      if (peek() === '(' && ['text', 'node', 'comment', 'processing-instruction'].includes(test)) { p++; if (peek() !== ')') p++; weg(')'); test += '()'; }
      const pr = []; while (peek() === '[') { p++; pr.push(ODER()); weg(']'); }
      return { achse, test, pr };
    };
    const PRIMAER = () => {
      const x = t[p];
      if (typeof x === 'object') { p++; return x.s !== undefined ? { op: 'str', w: x.s } : { op: 'num', w: x.n }; }
      if (x === '(') { p++; const e = ODER(); weg(')'); return e; }
      if (x === '$') { p++; const n = t[p++]; return { op: 'var', w: n }; }
      p++; weg('('); const args = []; if (peek() !== ')') { args.push(ODER()); while (peek() === ',') { p++; args.push(ODER()); } } weg(')');
      return { op: 'fn', name: x, args };
    };
    const e = ODER(); if (p < t.length) throw DEX("The string '" + s + "' is not a valid XPath expression.", 'SyntaxError');
    return e;
  };
  const xpText = n => n && n._xpattr ? n.value : !n ? '' : typ(n) === 3 || typ(n) === 8 ? D.data(n) : D.text(n);
  const zuZahl = v => Array.isArray(v) ? +xpText(v[0]) : typeof v === 'boolean' ? +v : typeof v === 'string' ? (v.trim() === '' ? NaN : +v) : v;
  const zuText = v => Array.isArray(v) ? xpText(v[0]) : typeof v === 'number' ? (Number.isInteger(v) ? String(v) : String(v)) : String(v);
  const zuBool = v => Array.isArray(v) ? v.length > 0 : typeof v === 'number' ? v !== 0 && !Number.isNaN(v) : typeof v === 'string' ? v.length > 0 : !!v;
  const xpAttrKnoten = (el, name) => { const a = el.getAttributeNode ? el.getAttributeNode(name) : null; if (a) Object.defineProperty(a, '_xpattr', { value: true, configurable: true }); return a; };
  const achse = (n, a) => {
    const r = [];
    const nach = x => { for (let c = D.erstes(x); c; c = D.naechstes(c)) { r.push(c); nach(c); } };
    switch (a) {
      case 'child': return kinder(n);
      case 'descendant': nach(n); return r;
      case 'descendant-or-self': r.push(n); nach(n); return r;
      case 'self': return [n];
      case 'parent': return D.eltern(n) ? [D.eltern(n)] : [];
      case 'ancestor': for (let x = D.eltern(n); x; x = D.eltern(x)) r.push(x); return r;
      case 'ancestor-or-self': for (let x = n; x; x = D.eltern(x)) r.push(x); return r;
      case 'following-sibling': for (let x = D.naechstes(n); x; x = D.naechstes(x)) r.push(x); return r;
      case 'preceding-sibling': for (let x = D.vorheriges(n); x; x = D.vorheriges(x)) r.push(x); return r;
      case 'following': for (let x = n; x; x = D.eltern(x)) for (let y = D.naechstes(x); y; y = D.naechstes(y)) { r.push(y); nach(y); } return r;
      case 'preceding': { const alle = []; const w = wurzel(n); const lauf = x => { for (let c = D.erstes(x); c; c = D.naechstes(c)) { alle.push(c); lauf(c); } }; lauf(w); const anc = new Set(); for (let x = n; x; x = D.eltern(x)) anc.add(x); for (const x of alle) { if (x === n) break; if (!anc.has(x)) r.push(x); } return r.reverse(); }
      case 'attribute': if (typ(n) === 1) for (let i = 0, a2; (a2 = D.attrnr(n, i)); i++) r.push(xpAttrKnoten(n, a2[0])); return r.filter(Boolean);
      default: throw DEX('Unsupported XPath axis: ' + a, 'NotSupportedError');
    }
  };
  const passt = (n, test, a) => {
    if (test === 'node()') return true;
    if (test === 'text()') return typ(n) === 3 || typ(n) === 4;
    if (test === 'comment()') return typ(n) === 8;
    if (test === 'processing-instruction()') return typ(n) === 7;
    if (a === 'attribute') return test === '*' || n.name === test.toLowerCase();
    if (typ(n) !== 1) return false;
    if (test === '*') return true;
    const lok = test.includes(':') ? test.split(':')[1] : test;
    return lok === '*' || D.tag(n) === lok.toLowerCase();
  };
  const ordnen = l => { const s = [...new Set(l)]; return s.sort((a, b) => a === b ? 0 : a._xpattr || b._xpattr ? 0 : (Node.prototype.compareDocumentPosition.call(a, b) & 4 ? -1 : 1)); };
  const xpWert = (e, ctx, pos, gr) => {
    switch (e.op) {
      case 'str': return e.w; case 'num': return e.w; case 'var': return '';
      case 'neg': return -zuZahl(xpWert(e.l, ctx, pos, gr));
      case 'or': return zuBool(xpWert(e.l, ctx, pos, gr)) || zuBool(xpWert(e.r, ctx, pos, gr));
      case 'and': return zuBool(xpWert(e.l, ctx, pos, gr)) && zuBool(xpWert(e.r, ctx, pos, gr));
      case '+': return zuZahl(xpWert(e.l, ctx, pos, gr)) + zuZahl(xpWert(e.r, ctx, pos, gr));
      case '-': return zuZahl(xpWert(e.l, ctx, pos, gr)) - zuZahl(xpWert(e.r, ctx, pos, gr));
      case '*': return zuZahl(xpWert(e.l, ctx, pos, gr)) * zuZahl(xpWert(e.r, ctx, pos, gr));
      case 'div': return zuZahl(xpWert(e.l, ctx, pos, gr)) / zuZahl(xpWert(e.r, ctx, pos, gr));
      case 'mod': return zuZahl(xpWert(e.l, ctx, pos, gr)) % zuZahl(xpWert(e.r, ctx, pos, gr));
      case '=': case '!=': case '<': case '>': case '<=': case '>=': {
        const a = xpWert(e.l, ctx, pos, gr), b = xpWert(e.r, ctx, pos, gr);
        const cmp = (x, y) => { if (e.op === '=' || e.op === '!=') { let r; if (typeof x === 'boolean' || typeof y === 'boolean') r = zuBool(x) === zuBool(y); else if (typeof x === 'number' || typeof y === 'number') r = zuZahl(x) === zuZahl(y); else r = zuText(x) === zuText(y); return e.op === '=' ? r : !r; } const p = zuZahl(x), q = zuZahl(y); return e.op === '<' ? p < q : e.op === '>' ? p > q : e.op === '<=' ? p <= q : p >= q; };
        const la = Array.isArray(a) ? a.map(xpText) : [a], lb = Array.isArray(b) ? b.map(xpText) : [b];
        if (Array.isArray(a) && !a.length || Array.isArray(b) && !b.length) return false;
        for (const x of la) for (const y of lb) if (cmp(Array.isArray(a) && typeof b === 'number' ? +x : x, Array.isArray(b) && typeof a === 'number' ? +y : y)) return true;
        return false;
      }
      case '|': return ordnen([...xpWert(e.l, ctx, pos, gr), ...xpWert(e.r, ctx, pos, gr)]);
      case 'filter': { let l = xpWert(e.l, ctx, pos, gr); for (const pr of e.pr) l = l.filter((n, i) => { const v = xpWert(pr, n, i + 1, l.length); return typeof v === 'number' ? v === i + 1 : zuBool(v); }); return l; }
      case 'pfad': {
        let menge = e.start === 'wurzel' ? [wurzel(ctx)] : e.start ? xpWert(e.start, ctx, pos, gr) : [ctx];
        for (const st of e.schritte) {
          const neu = [];
          for (const n of menge) {
            let l = achse(n, st.achse).filter(x => passt(x, st.test, st.achse));
            for (const pr of st.pr) l = l.filter((x, i) => { const v = xpWert(pr, x, i + 1, l.length); return typeof v === 'number' ? v === i + 1 : zuBool(v); });
            neu.push(...l);
          }
          menge = ordnen(neu);
        }
        return menge;
      }
      case 'fn': {
        const A = e.args.map(a => () => xpWert(a, ctx, pos, gr));
        switch (e.name) {
          case 'position': return pos; case 'last': return gr;
          case 'count': return A[0]().length;
          case 'text': return kinder(ctx).filter(x => typ(x) === 3);
          case 'string': return A.length ? zuText(A[0]()) : xpText(ctx);
          case 'number': return A.length ? zuZahl(A[0]()) : zuZahl(xpText(ctx));
          case 'boolean': return zuBool(A[0]());
          case 'not': return !zuBool(A[0]());
          case 'true': return true; case 'false': return false;
          case 'contains': return zuText(A[0]()).includes(zuText(A[1]()));
          case 'starts-with': return zuText(A[0]()).startsWith(zuText(A[1]()));
          case 'ends-with': return zuText(A[0]()).endsWith(zuText(A[1]()));
          case 'concat': return A.map(f => zuText(f())).join('');
          case 'string-length': return (A.length ? zuText(A[0]()) : xpText(ctx)).length;
          case 'normalize-space': return (A.length ? zuText(A[0]()) : xpText(ctx)).trim().replace(/\s+/g, ' ');
          case 'substring': { const s = zuText(A[0]()), b = Math.round(zuZahl(A[1]())); const l = A[2] ? Math.round(zuZahl(A[2]())) : Infinity; return [...s].filter((c, i) => i + 1 >= b && i + 1 < b + l).join(''); }
          case 'substring-before': { const s = zuText(A[0]()), x = zuText(A[1]()), i = s.indexOf(x); return i < 0 ? '' : s.slice(0, i); }
          case 'substring-after': { const s = zuText(A[0]()), x = zuText(A[1]()), i = s.indexOf(x); return i < 0 ? '' : s.slice(i + x.length); }
          case 'translate': { const s = zuText(A[0]()), a = zuText(A[1]()), b = zuText(A[2]()); return [...s].map(c => { const i = a.indexOf(c); return i < 0 ? c : (b[i] || ''); }).join(''); }
          case 'name': case 'local-name': { const n = A.length ? A[0]()[0] : ctx; return !n ? '' : n._xpattr ? n.name : typ(n) === 1 ? D.tag(n) : ''; }
          case 'sum': return A[0]().reduce((s, n) => s + +xpText(n), 0);
          case 'floor': return Math.floor(zuZahl(A[0]())); case 'ceiling': return Math.ceil(zuZahl(A[0]())); case 'round': return Math.round(zuZahl(A[0]()));
          case 'id': return zuText(A[0]()).split(/\s+/).map(i => G.document.getElementById(i)).filter(Boolean);
          case 'lang': { const l = zuText(A[0]()).toLowerCase(); for (let n = ctx; n; n = D.eltern(n)) { const v = typ(n) === 1 && D.attr(n, 'lang'); if (v) return v.toLowerCase() === l || v.toLowerCase().startsWith(l + '-'); } return false; }
          default: throw DEX('Unknown XPath function: ' + e.name, 'SyntaxError');
        }
      }
    }
    throw DEX('Unsupported XPath expression', 'SyntaxError');
  };
  const xpAuswerten = (expr, ctx, t) => {
    const e = xpParsen(expr); const v = xpWert(e, ctx, 1, 1);
    const r = Object.create(XPathResult.prototype); r._i = 0;
    if (t === 0) t = Array.isArray(v) ? 4 : typeof v === 'number' ? 1 : typeof v === 'string' ? 2 : 3;
    if (t >= 4 && !Array.isArray(v)) throw new TypeError('The result is not a node set, and therefore cannot be converted to the desired type.');
    r._t = t; r._w = t === 1 ? zuZahl(v) : t === 2 ? zuText(v) : t === 3 ? zuBool(v) : v;
    return r;
  };

  /* ── SVG: Klassen je Tag, Geometrie (getBBox, getTotalLength/getPointAtLength fuer einfache Formen, getScreenCTM) ── */
  const SE = G.SVGElement;
  if (SE) {
    const SG = klasseFuer([], 'SVGGraphicsElement', SE), SGeo = klasseFuer([], 'SVGGeometryElement', SG), STC = klasseFuer([], 'SVGTextContentElement', SG), STP = klasseFuer([], 'SVGTextPositioningElement', STC);
    const SGr = klasseFuer([], 'SVGGradientElement', SE), SComp = klasseFuer([], 'SVGComponentTransferFunctionElement', SE), SAn = klasseFuer([], 'SVGAnimationElement', SE);
    const svgT = { svg: ['SVGSVGElement', SG], g: ['SVGGElement', SG], defs: ['SVGDefsElement', SG], use: ['SVGUseElement', SG], symbol: ['SVGSymbolElement', SE], image: ['SVGImageElement', SG], switch: ['SVGSwitchElement', SG], a: ['SVGAElement', SG], foreignObject: ['SVGForeignObjectElement', SG], foreignobject: ['SVGForeignObjectElement', SG],
      path: ['SVGPathElement', SGeo], rect: ['SVGRectElement', SGeo], circle: ['SVGCircleElement', SGeo], ellipse: ['SVGEllipseElement', SGeo], line: ['SVGLineElement', SGeo], polyline: ['SVGPolylineElement', SGeo], polygon: ['SVGPolygonElement', SGeo],
      text: ['SVGTextElement', STP], tspan: ['SVGTSpanElement', STP], textPath: ['SVGTextPathElement', STC], textpath: ['SVGTextPathElement', STC],
      linearGradient: ['SVGLinearGradientElement', SGr], lineargradient: ['SVGLinearGradientElement', SGr], radialGradient: ['SVGRadialGradientElement', SGr], radialgradient: ['SVGRadialGradientElement', SGr], stop: ['SVGStopElement', SE],
      clipPath: ['SVGClipPathElement', SE], clippath: ['SVGClipPathElement', SE], mask: ['SVGMaskElement', SE], pattern: ['SVGPatternElement', SE], marker: ['SVGMarkerElement', SE], filter: ['SVGFilterElement', SE],
      title: ['SVGTitleElement', SE], desc: ['SVGDescElement', SE], metadata: ['SVGMetadataElement', SE], style: ['SVGStyleElement', SE], script: ['SVGScriptElement', SE], view: ['SVGViewElement', SE], mpath: ['SVGMPathElement', SE],
      animate: ['SVGAnimateElement', SAn], animateMotion: ['SVGAnimateMotionElement', SAn], animateTransform: ['SVGAnimateTransformElement', SAn], set: ['SVGSetElement', SAn] };
    for (const f of ['Blend', 'ColorMatrix', 'ComponentTransfer', 'Composite', 'ConvolveMatrix', 'DiffuseLighting', 'DisplacementMap', 'DistantLight', 'DropShadow', 'Flood', 'GaussianBlur', 'Image', 'Merge', 'MergeNode', 'Morphology', 'Offset', 'PointLight', 'SpecularLighting', 'SpotLight', 'Tile', 'Turbulence']) svgT['fe' + f] = ['SVGFE' + f + 'Element', SE];
    for (const f of ['A', 'B', 'G', 'R']) svgT['feFunc' + f] = ['SVGFEFunc' + f + 'Element', SComp];
    /* SVG-Elemente kommen aus dem HTML-Parser als kleingeschriebene Tags; die Klassen werden ueber den Namensraum-Eltern <svg> gewaehlt */
    const SVGKL = Object.create(null);
    for (const [tag, [name, B]] of Object.entries(svgT)) { let K = G[name]; if (!K) { K = { [name]: class extends B { constructor() { throw new TypeError('Illegal constructor'); } } }[name]; exp(name, K); try { Object.defineProperty(K.prototype, Symbol.toStringTag, { value: name, configurable: true }); } catch (e) { } } SVGKL[tag.toLowerCase()] = K.prototype; }
    SVGKL['*'] = SE.prototype; D.svgprotos(SVGKL);
    const zahl = (el, a) => parseFloat(D.attr(el, a)) || 0;
    const umfang = el => {
      const t = D.tag(el);
      if (t === 'rect') return 2 * (zahl(el, 'width') + zahl(el, 'height'));
      if (t === 'circle') return 2 * Math.PI * zahl(el, 'r');
      if (t === 'ellipse') { const a = zahl(el, 'rx'), b = zahl(el, 'ry'); return Math.PI * (3 * (a + b) - Math.sqrt((3 * a + b) * (a + 3 * b))); }
      if (t === 'line') return Math.hypot(zahl(el, 'x2') - zahl(el, 'x1'), zahl(el, 'y2') - zahl(el, 'y1'));
      const pkt = punkteVon(el); let l = 0; for (let i = 1; i < pkt.length; i++) l += Math.hypot(pkt[i][0] - pkt[i - 1][0], pkt[i][1] - pkt[i - 1][1]); return l;
    };
    const punkteVon = el => {
      const t = D.tag(el);
      if (t === 'polyline' || t === 'polygon') { const z = (D.attr(el, 'points') || '').trim().split(/[\s,]+/).map(Number); const p = []; for (let i = 0; i + 1 < z.length; i += 2) p.push([z[i], z[i + 1]]); if (t === 'polygon' && p.length) p.push(p[0]); return p; }
      if (t === 'line') return [[zahl(el, 'x1'), zahl(el, 'y1')], [zahl(el, 'x2'), zahl(el, 'y2')]];
      if (t === 'path') {   /* Pfad grob abtasten: M L H V Z exakt, Kurven ueber 16 Stuetzpunkte */
        const d = D.attr(el, 'd') || '', tok = d.match(/[a-df-z]|[-+]?(?:\d*\.\d+|\d+\.?)(?:e[-+]?\d+)?/gi) || [];
        const p = []; let i = 0, cmd = '', x = 0, y = 0, sx = 0, sy = 0;
        const n = () => +tok[i++];
        while (i < tok.length) {
          if (/[a-z]/i.test(tok[i])) cmd = tok[i++];
          const rel = cmd === cmd.toLowerCase(), C = cmd.toUpperCase();
          if (C === 'M') { x = (rel ? x : 0) + n(); y = (rel ? y : 0) + n(); sx = x; sy = y; p.push([x, y]); cmd = rel ? 'l' : 'L'; }
          else if (C === 'L') { x = (rel ? x : 0) + n(); y = (rel ? y : 0) + n(); p.push([x, y]); }
          else if (C === 'H') { x = (rel ? x : 0) + n(); p.push([x, y]); }
          else if (C === 'V') { y = (rel ? y : 0) + n(); p.push([x, y]); }
          else if (C === 'Z') { x = sx; y = sy; p.push([x, y]); }
          else if (C === 'C' || C === 'S' || C === 'Q' || C === 'T' || C === 'A') {
            const k = { C: 6, S: 4, Q: 4, T: 2, A: 7 }[C]; const a = []; for (let j = 0; j < k; j++) a.push(n());
            const ex = (rel ? x : 0) + a[k - 2], ey = (rel ? y : 0) + a[k - 1];
            if (C === 'C' || C === 'Q' || C === 'S') { const c1x = (rel ? x : 0) + a[0], c1y = (rel ? y : 0) + a[1], c2x = C === 'C' ? (rel ? x : 0) + a[2] : c1x, c2y = C === 'C' ? (rel ? y : 0) + a[3] : c1y;
              for (let s = 1; s <= 16; s++) { const u = s / 16, v = 1 - u; p.push([v * v * v * x + 3 * v * v * u * c1x + 3 * v * u * u * c2x + u * u * u * ex, v * v * v * y + 3 * v * v * u * c1y + 3 * v * u * u * c2y + u * u * u * ey]); } }
            else p.push([ex, ey]);
            x = ex; y = ey;
          } else i++;
        }
        return p;
      }
      return [];
    };
    setze(SG.prototype, {
      getBBox() { const t = D.tag(this);
        if (t === 'rect') return new DOMRect(zahl(this, 'x'), zahl(this, 'y'), zahl(this, 'width'), zahl(this, 'height'));
        if (t === 'circle') { const r = zahl(this, 'r'); return new DOMRect(zahl(this, 'cx') - r, zahl(this, 'cy') - r, 2 * r, 2 * r); }
        if (t === 'ellipse') { const a = zahl(this, 'rx'), b = zahl(this, 'ry'); return new DOMRect(zahl(this, 'cx') - a, zahl(this, 'cy') - b, 2 * a, 2 * b); }
        const p = punkteVon(this); if (p.length) { const xs = p.map(q => q[0]), ys = p.map(q => q[1]); const x0 = Math.min(...xs), y0 = Math.min(...ys); return new DOMRect(x0, y0, Math.max(...xs) - x0, Math.max(...ys) - y0); }
        const r = this.getBoundingClientRect(); return new DOMRect(0, 0, r.width, r.height); },
      getCTM() { return new DOMMatrix(); },
      getScreenCTM() { const r = this.getBoundingClientRect(); return new DOMMatrix([1, 0, 0, 1, r.left, r.top]); },
      get transform() { return { baseVal: { numberOfItems: 0, consolidate() { return null; }, getItem() { return null; } }, animVal: { numberOfItems: 0 } }; },
      get nearestViewportElement() { for (let n = D.eltern(this); n; n = D.eltern(n)) if (D.tag(n) === 'svg') return n; return null; },
      get farthestViewportElement() { let f = null; for (let n = D.eltern(this); n; n = D.eltern(n)) if (D.tag(n) === 'svg') f = n; return f; },
    });
    setze(SGeo.prototype, {
      getTotalLength() { return umfang(this); },
      getPointAtLength(d) { const p = punkteVon(this); if (!p.length) return new DOMPoint(0, 0); let rest = Math.max(0, +d); for (let i = 1; i < p.length; i++) { const l = Math.hypot(p[i][0] - p[i - 1][0], p[i][1] - p[i - 1][1]); if (rest <= l) { const u = l ? rest / l : 0; return new DOMPoint(p[i - 1][0] + (p[i][0] - p[i - 1][0]) * u, p[i - 1][1] + (p[i][1] - p[i - 1][1]) * u); } rest -= l; } const e = p[p.length - 1]; return new DOMPoint(e[0], e[1]); },
      isPointInFill() { return false; }, isPointInStroke() { return false; },
      get pathLength() { return { baseVal: zahl(this, 'pathLength'), animVal: zahl(this, 'pathLength') }; },
    });
    setze(STC.prototype, {
      getComputedTextLength() { const r = this.getBoundingClientRect(); if (r.width) return r.width; const fs = parseFloat(getComputedStyle(this).fontSize) || 16; return D.text(this).length * fs * 0.55; },
      getNumberOfChars() { return D.text(this).length; },
      getSubStringLength(a, n) { const l = D.text(this).length; return l ? this.getComputedTextLength() * Math.min(n, l - a) / l : 0; },
    });
    const SVGSVG = G.SVGSVGElement.prototype;
    setze(SVGSVG, {
      createSVGPoint() { return new DOMPoint(); }, createSVGMatrix() { return new DOMMatrix(); }, createSVGRect() { return new DOMRect(); }, createSVGTransform() { return { type: 1, matrix: new DOMMatrix(), angle: 0, setMatrix(m) { this.matrix = m; }, setTranslate(x, y) { this.matrix = new DOMMatrix([1, 0, 0, 1, x, y]); }, setScale(a, b) { this.matrix = new DOMMatrix([a, 0, 0, b, 0, 0]); }, setRotate(a) { this.angle = a; } }; },
      createSVGNumber() { return { value: 0 }; }, createSVGLength() { return { value: 0, unitType: 1, valueAsString: '0', convertToSpecifiedUnits() { }, newValueSpecifiedUnits(u, v) { this.value = v; } }; }, createSVGAngle() { return { value: 0, unitType: 1 }; },
      getCurrentTime() { return 0; }, setCurrentTime() { }, pauseAnimations() { }, unpauseAnimations() { }, animationsPaused() { return false; },
      suspendRedraw() { return 0; }, unsuspendRedraw() { }, unsuspendRedrawAll() { }, forceRedraw() { },
      getIntersectionList() { return []; }, getEnclosureList() { return []; }, checkIntersection() { return false; }, checkEnclosure() { return false; }, deselectAll() { },
      getElementById(i) { return D.suche(this, '#' + S(i), 1)[0] || null; },
      get viewBox() { const v = (D.attr(this, 'viewBox') || D.attr(this, 'viewbox') || '').trim().split(/[\s,]+/).map(Number); const r = v.length === 4 ? new DOMRect(v[0], v[1], v[2], v[3]) : new DOMRect(0, 0, 0, 0); return { baseVal: r, animVal: r }; },
      get width() { const r = this.getBoundingClientRect(); return { baseVal: { value: r.width }, animVal: { value: r.width } }; },
      get height() { const r = this.getBoundingClientRect(); return { baseVal: { value: r.height }, animVal: { value: r.height } }; },
      get currentScale() { return 1; }, set currentScale(v) { }, get currentTranslate() { return new DOMPoint(); },
    });
    for (const [n, w] of Object.entries({ SVG_UNIT_TYPE_UNKNOWN: 0, SVG_UNIT_TYPE_USERSPACEONUSE: 1, SVG_UNIT_TYPE_OBJECTBOUNDINGBOX: 2 })) { if (!G.SVGUnitTypes) exp('SVGUnitTypes', { [Symbol.toStringTag]: 'SVGUnitTypes' }); G.SVGUnitTypes[n] = w; }
    for (const n of ['SVGAngle', 'SVGLength', 'SVGLengthList', 'SVGNumber', 'SVGNumberList', 'SVGPoint', 'SVGPointList', 'SVGPreserveAspectRatio', 'SVGRect', 'SVGStringList', 'SVGTransform', 'SVGTransformList',
      'SVGAnimatedAngle', 'SVGAnimatedBoolean', 'SVGAnimatedEnumeration', 'SVGAnimatedInteger', 'SVGAnimatedLength', 'SVGAnimatedLengthList', 'SVGAnimatedNumber', 'SVGAnimatedNumberList', 'SVGAnimatedPreserveAspectRatio', 'SVGAnimatedRect', 'SVGAnimatedString', 'SVGAnimatedTransformList'])
      if (fehlt(G, n)) exp(n, { [n]: class { constructor() { throw new TypeError('Illegal constructor'); } } }[n]);
  }

  /* ── weitere Klassen, die Seiten fuer instanceof/Erkennung abfragen ── */
  const leerK = (n, B) => { if (fehlt(G, n)) exp(n, { [n]: class extends (B || Object) { constructor() { throw new TypeError('Illegal constructor'); } } }[n]); };
  for (const n of ['IntersectionObserverEntry', 'ResizeObserverEntry', 'ResizeObserverSize', 'IdleDeadline', 'MediaError', 'ValidityState', 'TextTrack', 'TextTrackCue', 'TextTrackCueList', 'TextTrackList', 'VideoPlaybackQuality', 'RadioNodeList',
    'ReadableStreamDefaultController', 'ReadableByteStreamController', 'ReadableStreamBYOBReader', 'ReadableStreamBYOBRequest', 'WritableStreamDefaultController', 'TransformStreamDefaultController', 'XMLHttpRequestEventTarget', 'XMLHttpRequestUpload',
    'ReportBody', 'LayoutShiftAttribution', 'TaskAttributionTiming', 'PerformanceTiming', 'InputDeviceCapabilities', 'MediaCapabilities', 'ScreenOrientation', 'PushManager', 'PushSubscription', 'PushSubscriptionOptions', 'SyncManager', 'PeriodicSyncManager',
    'BackgroundFetchManager', 'BackgroundFetchRecord', 'BackgroundFetchRegistration', 'PermissionsPolicy', 'FeaturePolicy', 'External', 'AudioParamMap', 'RemotePlayback', 'WebGLObject', 'StyleMedia', 'Scheduling', 'Ink', 'Profiler', 'LaunchQueue', 'LaunchParams'])
    leerK(n);
  for (const n of ['MediaStreamTrackEvent', 'MediaStreamEvent', 'TrackEvent', 'MediaEncryptedEvent', 'SecurityPolicyViolationEvent', 'TextEvent', 'PageRevealEvent', 'PageSwapEvent', 'SnapEvent', 'PictureInPictureEvent', 'WebGLContextEvent', 'FontFaceSetLoadEvent', 'ContentVisibilityAutoStateChangeEvent', 'BeforeInstallPromptEvent', 'RTCErrorEvent', 'RTCDataChannelEvent', 'RTCPeerConnectionIceEvent', 'RTCTrackEvent', 'RTCDTMFToneChangeEvent', 'RTCPeerConnectionIceErrorEvent', 'DocumentPictureInPictureEvent'])
    if (fehlt(G, n)) exp(n, { [n]: class extends Event { constructor(t, o) { super(t, o); if (o) for (const [k, v] of Object.entries(o)) if (!(k in this)) this[k] = v; } } }[n]);
  if (fehlt(G, 'VTTCue')) exp('VTTCue', class VTTCue extends EventTarget { constructor(s, e, t) { super(); this.startTime = +s; this.endTime = +e; this.text = S(t); this.id = ''; this.pauseOnExit = false; this.vertical = ''; this.snapToLines = true; this.line = 'auto'; this.position = 'auto'; this.size = 100; this.align = 'center'; } getCueAsHTML() { const f = document.createDocumentFragment(); f.appendChild(document.createTextNode(this.text)); return f; } });
  if (fehlt(G, 'WebSocketError')) exp('WebSocketError', class WebSocketError extends G.DOMException { constructor(m, o) { super(m, 'WebSocketError'); this.closeCode = o && o.closeCode !== undefined ? o.closeCode : null; this.reason = (o && o.reason) || ''; } });
  if (fehlt(G, 'QuotaExceededError')) exp('QuotaExceededError', class QuotaExceededError extends G.DOMException { constructor(m, o) { super(m, 'QuotaExceededError'); this.quota = o && o.quota !== undefined ? o.quota : null; this.requested = o && o.requested !== undefined ? o.requested : null; } });
}
