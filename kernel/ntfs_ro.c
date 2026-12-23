/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * NTFS (Windows), nur lesend (Dez 2026). Eigene Umsetzung nach den oeffentlich beschriebenen Datenstrukturen
 * (Bootsektor, MFT-Eintraege mit Fixups, Attribute, Laufliste, $I30-Verzeichnisindex, $ATTRIBUTE_LIST). Kein Fremdcode.
 * Hinweis: NTFS ist ein Microsoft-Format ohne offizielle Spezifikation; diese Umsetzung beruht auf frei verfuegbaren
 * Formatbeschreibungen und Tests mit Abbildern, nicht auf Microsoft-Quelltext.
 *
 * Unterstuetzt: residente/nicht residente Daten, Sparse-Dateien, Ordner mit Index-Wurzel und Index-Bloecken,
 * fragmentierte Dateien ueber $ATTRIBUTE_LIST, Win32-Namen (DOS-Kurznamen werden uebersprungen).
 * Nicht unterstuetzt (Lesen liefert Fehler, es wird nichts geraten): NTFS-Kompression, EFS-Verschluesselung,
 * System-Kompression (WOF) und Cloud-Platzhalter. BitLocker-Laufwerke werden nicht erkannt. Fragmentierte $MFT
 * (ueber $ATTRIBUTE_LIST) wird nicht unterstuetzt. Ordner werden in Speicherreihenfolge aufgezaehlt.
 */
#include "rofs.h"

#ifdef ROFS_HOST
#include <stdlib.h>
#include <string.h>
extern int rofs_host_lesen(int drive, uint64_t lba, uint32_t n, void* buf);
#define blk_lesen rofs_host_lesen
#define ro_alloc(n) calloc(1, (n))
#define ro_free free
#else
#include "ata.h"
#include "heap.h"
#include "string.h"
static int blk_lesen(int drive, uint64_t lba, uint32_t n, void* buf) { return ata_read_sectors(drive, lba, n, buf); }
static void* ro_alloc(uint64_t n) { void* p = kmalloc((size_t)n); if (p) memset(p, 0, (size_t)n); return p; }
static void ro_free(void* p) { kfree(p); }
#endif

#define MAX_RUNS 4096
#define PUF 65536

struct run { uint64_t vcn, len; int64_t lcn; };   /* lcn < 0: Loch (sparse) */
struct runlist { uint32_t n; struct run r[MAX_RUNS]; };

struct attr_info {
    int gefunden, resident;
    uint32_t flags;           /* 1 komprimiert, 0x4000 verschluesselt, 0x8000 sparse */
    uint64_t size, init;
    uint8_t  res[1024]; uint32_t res_len;
};

struct ntfs_vol {
    struct rofs_vol basis;
    int drive; uint64_t lba;
    uint32_t bps, cl_bytes, rec_size, idx_size;
    uint64_t gesamt_cl, mft_size;
    struct runlist* mft;
    uint8_t *rec, *rec2, *blk, *cl, *lst;   /* Arbeitspuffer */
    struct runlist* tmp;                    /* Laufliste fuer $ATTRIBUTE_LIST */
    char name[40];
    /* Datei-Zwischenspeicher fuer fortlaufendes Lesen */
    uint64_t c_nr; int c_ok; int c_bad; struct attr_info c_in; struct runlist* c_rl;
    /* Ordner-Zwischenspeicher */
    uint64_t d_nr; int d_ok; struct attr_info d_alloc, d_bm; struct runlist* d_arl; struct runlist* d_brl;
    uint64_t blk_nr; uint64_t blk_dir; int blk_ok;   /* aktuell in blk stehender Index-Block */
    uint64_t freie_cl; int frei_ok;
};

static uint16_t r16(const uint8_t* p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static uint32_t r32(const uint8_t* p) { return (uint32_t)(p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24)); }
static uint64_t r64(const uint8_t* p) { return (uint64_t)r32(p) | ((uint64_t)r32(p + 4) << 32); }

/* Laufliste eines nicht residenten Attributs anhaengen */
static int laufliste_lesen(const uint8_t* a, uint32_t attr_len, struct runlist* rl) {
    uint64_t vcn = r64(a + 0x10);
    uint32_t off = r16(a + 0x20);
    int64_t lcn = 0;
    while (off < attr_len && a[off]) {
        uint32_t lb = a[off] & 0xF, ob = a[off] >> 4;
        if (lb == 0 || lb > 8 || ob > 8 || off + 1 + lb + ob > attr_len) return -1;
        uint64_t len = 0;
        for (uint32_t i = 0; i < lb; i++) len |= (uint64_t)a[off + 1 + i] << (8 * i);
        if (ob) {
            int64_t delta = 0;
            for (uint32_t i = 0; i < ob; i++) delta |= (int64_t)((uint64_t)a[off + 1 + lb + i] << (8 * i));
            if (a[off + lb + ob] & 0x80) delta |= -(int64_t)((uint64_t)1 << (8 * ob));
            lcn += delta;
        }
        if (rl->n >= MAX_RUNS) return -1;
        rl->r[rl->n].vcn = vcn; rl->r[rl->n].len = len; rl->r[rl->n].lcn = ob ? lcn : -1;
        rl->n++;
        vcn += len;
        off += 1 + lb + ob;
    }
    return 0;
}

static int rl_lesen(struct ntfs_vol* v, const struct runlist* rl, uint64_t size, uint64_t init, uint64_t pos, void* buf, uint32_t n) {
    if (pos >= size) return 0;
    if (pos + n > size) n = (uint32_t)(size - pos);
    uint8_t* ziel = (uint8_t*)buf; uint32_t fertig = 0;
    while (fertig < n) {
        uint64_t p = pos + fertig;
        uint64_t vcn = p / v->cl_bytes; uint32_t off = (uint32_t)(p % v->cl_bytes);
        uint32_t m;
        if (p >= init) { memset(ziel + fertig, 0, n - fertig); return (int)n; }
        uint32_t lo = 0, hi = rl->n;
        while (lo < hi) { uint32_t mid = (lo + hi) / 2; if (rl->r[mid].vcn + rl->r[mid].len <= vcn) lo = mid + 1; else hi = mid; }
        if (lo >= rl->n || rl->r[lo].vcn > vcn) {   /* nicht abgedeckt: Nullen bis Clusterende */
            m = v->cl_bytes - off; if (m > n - fertig) m = n - fertig;
            memset(ziel + fertig, 0, m); fertig += m; continue;
        }
        const struct run* r = &rl->r[lo];
        uint64_t run_ende = (r->vcn + r->len) * v->cl_bytes;
        uint64_t lim = run_ende - p; if (lim > n - fertig) lim = n - fertig;
        if (r->lcn < 0) { memset(ziel + fertig, 0, (size_t)lim); fertig += (uint32_t)lim; continue; }
        if (lim > init - p) lim = init - p;
        uint64_t sek = v->lba + ((uint64_t)r->lcn + (vcn - r->vcn)) * (v->cl_bytes / 512);
        if (off == 0 && lim >= v->cl_bytes) {
            uint32_t ges = (uint32_t)(lim / v->cl_bytes) * (v->cl_bytes / 512), g = 0;
            while (g < ges) {
                uint32_t c = ges - g; if (c > 128) c = 128;
                if (blk_lesen(v->drive, sek + g, c, ziel + fertig + (uint64_t)g * 512)) return fertig ? (int)fertig : -1;
                g += c;
            }
            fertig += ges * 512;
            continue;
        }
        if (blk_lesen(v->drive, sek, v->cl_bytes / 512, v->cl)) return fertig ? (int)fertig : -1;
        m = v->cl_bytes - off; if (m > lim) m = (uint32_t)lim;
        memcpy(ziel + fertig, v->cl + off, m);
        fertig += m;
    }
    return (int)fertig;
}

static int fixups(uint8_t* rec, uint32_t groesse, uint32_t sig) {
    if (r32(rec) != sig) return -1;
    uint32_t uo = r16(rec + 4), uc = r16(rec + 6);
    if (uc < 2 || uo + uc * 2 > groesse || (uc - 1) * 512 > groesse) return -1;
    for (uint32_t i = 1; i < uc; i++) {
        uint32_t ende = i * 512 - 2;
        if (rec[ende] != rec[uo] || rec[ende + 1] != rec[uo + 1]) return -1;
        rec[ende] = rec[uo + 2 * i]; rec[ende + 1] = rec[uo + 2 * i + 1];
    }
    return 0;
}

static int mft_lesen_in(struct ntfs_vol* v, uint64_t nr, uint8_t* puffer) {
    if (nr * v->rec_size + v->rec_size > v->mft_size) return -1;
    if (rl_lesen(v, v->mft, v->mft_size, v->mft_size, nr * v->rec_size, puffer, v->rec_size) != (int)v->rec_size) return -1;
    if (fixups(puffer, v->rec_size, 0x454C4946u)) return -1;   /* "FILE" */
    if (!(r16(puffer + 0x16) & 1)) return -1;
    return 0;
}

/* n-ten passenden Attributkopf (typ, name; name==0: ohne Namen) im Eintrag liefern */
static const uint8_t* attr_naechstes(const uint8_t* rec, uint32_t rec_size, uint32_t typ, const char* name, uint32_t* pos) {
    uint32_t off = *pos ? *pos : r16(rec + 0x14);
    while (off + 16 <= rec_size) {
        const uint8_t* a = rec + off;
        uint32_t t = r32(a), l = r32(a + 4);
        if (t == 0xFFFFFFFFu || l < 16 || l > rec_size - off) break;
        off += l;
        if (t == typ) {
            uint32_t nl = a[9]; const uint8_t* np = a + r16(a + 10);
            int passt;
            if (!name) passt = nl == 0;
            else {
                passt = nl == (uint32_t)strlen(name);
                for (uint32_t i = 0; passt && i < nl; i++) if (r16(np + 2 * i) != (uint8_t)name[i]) passt = 0;
            }
            if (passt) { *pos = off; return a; }
        }
    }
    return 0;
}

static void attr_aufnehmen(const uint8_t* a, struct attr_info* in) {
    in->gefunden = 1; in->flags = r16(a + 12);
    if (!a[8]) {
        uint32_t l = r32(a + 0x10), o = r16(a + 0x14);
        in->resident = 1; in->size = in->init = l;
        in->res_len = l > sizeof in->res ? (uint32_t)sizeof in->res : l;
        memcpy(in->res, a + o, in->res_len);
    } else {
        in->resident = 0; in->size = r64(a + 0x30); in->init = r64(a + 0x38);
    }
}

/* Alle Teile des Attributs (typ,name) der Datei nr einsammeln. rl darf 0 sein. Der Basiseintrag steht danach in v->rec. 0 = gefunden */
static int attr_laden(struct ntfs_vol* v, uint64_t nr, uint32_t typ, const char* name, struct attr_info* in, struct runlist* rl) {
    memset(in, 0, sizeof *in);
    if (rl) rl->n = 0;
    if (mft_lesen_in(v, nr, v->rec)) return -1;
    uint32_t pos = 0;
    const uint8_t* a;
    while ((a = attr_naechstes(v->rec, v->rec_size, typ, name, &pos))) {
        if (!a[8] || r64(a + 0x10) == 0) { if (!in->gefunden) attr_aufnehmen(a, in); }
        if (a[8] && rl && laufliste_lesen(a, r32(a + 4), rl)) return -1;
    }
    pos = 0;
    const uint8_t* al = attr_naechstes(v->rec, v->rec_size, 0x20, 0, &pos);
    if (al) {   /* Teile koennen in anderen Eintraegen liegen */
        struct attr_info li; memset(&li, 0, sizeof li);
        attr_aufnehmen(al, &li);
        uint32_t lgr;
        if (li.resident) { lgr = li.res_len; memcpy(v->lst, li.res, lgr); }
        else {
            v->tmp->n = 0;
            if (laufliste_lesen(al, r32(al + 4), v->tmp)) return -1;
            lgr = li.size > PUF ? PUF : (uint32_t)li.size;
            if (rl_lesen(v, v->tmp, li.size, li.init, 0, v->lst, lgr) != (int)lgr) return -1;
        }
        uint64_t schon[48]; int ns = 0;
        uint32_t o = 0;
        while (o + 0x1A <= lgr) {
            uint32_t t = r32(v->lst + o), l = r16(v->lst + o + 4);
            if (l < 0x1A) break;
            uint32_t nl = v->lst[o + 6]; const uint8_t* np = v->lst + o + v->lst[o + 7];
            int passt = t == typ;
            if (passt) {
                if (!name) passt = nl == 0;
                else { passt = nl == (uint32_t)strlen(name); for (uint32_t i = 0; passt && i < nl; i++) if (r16(np + 2 * i) != (uint8_t)name[i]) passt = 0; }
            }
            uint64_t ref = r64(v->lst + o + 0x10) & 0xFFFFFFFFFFFFull;
            if (passt && ref != nr) {
                int da = 0; for (int i = 0; i < ns; i++) if (schon[i] == ref) da = 1;
                if (!da && ns < 48) {
                    schon[ns++] = ref;
                    if (mft_lesen_in(v, ref, v->rec2)) return -1;
                    uint32_t p2 = 0; const uint8_t* b;
                    while ((b = attr_naechstes(v->rec2, v->rec_size, typ, name, &p2))) {
                        if (!b[8] || r64(b + 0x10) == 0) { if (!in->gefunden) attr_aufnehmen(b, in); }
                        if (b[8] && rl && laufliste_lesen(b, r32(b + 4), rl)) return -1;
                    }
                }
            }
            o += l;
        }
        if (rl) for (uint32_t i = 1; i < rl->n; i++) { struct run x = rl->r[i]; uint32_t j = i; while (j > 0 && rl->r[j - 1].vcn > x.vcn) { rl->r[j] = rl->r[j - 1]; j--; } rl->r[j] = x; }
    }
    return in->gefunden ? 0 : -1;
}

/* Attribut-Kopf (typ,name) der Datei nr suchen, auch in Folgeeintraegen ($ATTRIBUTE_LIST). Zeiger zeigt nach v->rec oder v->rec2 */
static const uint8_t* attr_kopf(struct ntfs_vol* v, uint64_t nr, uint32_t typ, const char* name) {
    if (mft_lesen_in(v, nr, v->rec)) return 0;
    uint32_t pos = 0;
    const uint8_t* a = attr_naechstes(v->rec, v->rec_size, typ, name, &pos);
    if (a) return a;
    pos = 0;
    const uint8_t* al = attr_naechstes(v->rec, v->rec_size, 0x20, 0, &pos);
    if (!al) return 0;
    struct attr_info li; memset(&li, 0, sizeof li);
    attr_aufnehmen(al, &li);
    uint32_t lgr;
    if (li.resident) { lgr = li.res_len; memcpy(v->lst, li.res, lgr); }
    else {
        v->tmp->n = 0;
        if (laufliste_lesen(al, r32(al + 4), v->tmp)) return 0;
        lgr = li.size > PUF ? PUF : (uint32_t)li.size;
        if (rl_lesen(v, v->tmp, li.size, li.init, 0, v->lst, lgr) != (int)lgr) return 0;
    }
    uint32_t o = 0;
    while (o + 0x1A <= lgr) {
        uint32_t t = r32(v->lst + o), l = r16(v->lst + o + 4);
        if (l < 0x1A) break;
        uint32_t nl = v->lst[o + 6]; const uint8_t* np = v->lst + o + v->lst[o + 7];
        int passt = t == typ;
        if (passt) {
            if (!name) passt = nl == 0;
            else { passt = nl == (uint32_t)strlen(name); for (uint32_t i = 0; passt && i < nl; i++) if (r16(np + 2 * i) != (uint8_t)name[i]) passt = 0; }
        }
        uint64_t ref = r64(v->lst + o + 0x10) & 0xFFFFFFFFFFFFull;
        if (passt && ref != nr) {
            if (mft_lesen_in(v, ref, v->rec2)) return 0;
            uint32_t p2 = 0;
            const uint8_t* b = attr_naechstes(v->rec2, v->rec_size, typ, name, &p2);
            if (b) return b;
        }
        o += l;
    }
    return 0;
}

static void unix_von_ntfs(uint64_t t, uint32_t* out) {
    uint64_t s = t / 10000000ull;
    *out = s > 11644473600ull ? (uint32_t)(s - 11644473600ull) : 0;
}

static void name_umsetzen(const uint8_t* u16, uint32_t n, char* out, int max) {
    int i = 0;
    for (uint32_t k = 0; k < n && i < max - 1; k++) { uint16_t c = r16(u16 + 2 * k); out[i++] = c < 256 ? (char)c : '_'; }
    out[i] = 0;
}

#define V(x) ((struct ntfs_vol*)(x))

/* Index-Eintraege eines Knotens ab Offset durchsuchen. node = Anfang der Eintragsfolge, ende = Ende. Liefert 0 mit Eintrag und neuem Offset */
static int eintrag_holen(const uint8_t* node, uint32_t ende, uint32_t* off, char* name, int max, struct rofs_obj* o) {
    while (*off + 16 <= ende) {
        const uint8_t* e = node + *off;
        uint32_t el = r16(e + 8), kl = r16(e + 10), fl = r32(e + 12);
        if (el < 16 || *off + el > ende) { *off = ende; return -1; }
        *off += el;
        if (fl & 2) { *off = ende; return -1; }             /* letzter Eintrag (nur Verweis) */
        if (kl < 66 || 16 + kl > el) continue;
        const uint8_t* k = e + 16;
        uint32_t nl = k[64], ns = k[65];
        if (ns == 2 || 66 + 2 * nl > kl) continue;            /* nur DOS-Kurzname */
        uint64_t nr = r64(e) & 0xFFFFFFFFFFFFull;
        if (nr < 24 && nr != 5) continue;                      /* Metadateien ($MFT ...) */
        if (nr == 5 && nl == 1 && r16(k + 66) == '.') continue;
        name_umsetzen(k + 66, nl, name, max);
        o->id = nr;
        uint32_t fa = r32(k + 56);
        o->ist_ordner = (fa & 0x10000000u) ? 1 : 0;
        o->size = o->ist_ordner ? 0 : r64(k + 48);
        unix_von_ntfs(r64(k + 16), &o->unix_zeit);
        o->attr = (o->ist_ordner ? 0x10 : 0) | ((fa & 1) ? 1 : 0) | ((fa & 2) ? 2 : 0) | ((fa & 4) ? 4 : 0);
        return 0;
    }
    return -1;
}

static int ntfs_naechster(struct rofs_vol* rv, const struct rofs_obj* ordner, uint32_t* zustand, char* name, int max, struct rofs_obj* o) {
    struct ntfs_vol* v = V(rv);
    if (!ordner->ist_ordner) return -1;
    for (;;) {
        uint32_t blocknr = *zustand >> 16, off = *zustand & 0xFFFF;
        if (blocknr == 0) {   /* Index-Wurzel */
            const uint8_t* a = attr_kopf(v, ordner->id, 0x90, "$I30");
            if (!a || a[8]) return -1;
            const uint8_t* w = a + r16(a + 0x14);
            const uint8_t* nh = w + 16;
            uint32_t e0 = r32(nh), tot = r32(nh + 4);
            if (e0 + 16 > v->rec_size || tot > v->rec_size) return -1;
            uint32_t ende = tot;
            if (off == 0) off = e0;
            if (eintrag_holen(nh, ende, &off, name, max, o) == 0) { *zustand = off; return 0; }
            *zustand = 1u << 16;
            continue;
        }
        /* Ordner-Zwischenspeicher */
        if (!v->d_ok || v->d_nr != ordner->id) {
            v->d_ok = 0; v->blk_ok = 0;
            struct attr_info ib;
            if (attr_laden(v, ordner->id, 0xA0, "$I30", &v->d_alloc, v->d_arl)) return -1;
            if (v->d_alloc.resident) return -1;
            memset(&v->d_bm, 0, sizeof v->d_bm);
            if (attr_laden(v, ordner->id, 0xB0, "$I30", &v->d_bm, v->d_brl)) memset(&v->d_bm, 0, sizeof v->d_bm);
            (void)ib;
            v->d_nr = ordner->id; v->d_ok = 1;
        }
        uint64_t bytes = (uint64_t)(blocknr - 1) * v->idx_size;
        if (bytes + v->idx_size > v->d_alloc.size) return -1;   /* Ende */
        if (off == 0) {
            int benutzt = 1;
            if (v->d_bm.gefunden) {
                uint8_t b = 0; uint64_t bi = (blocknr - 1) / 8;
                if (v->d_bm.resident) { if (bi < v->d_bm.res_len) b = v->d_bm.res[bi]; }
                else if (rl_lesen(v, v->d_brl, v->d_bm.size, v->d_bm.init, bi, &b, 1) != 1) b = 0;
                benutzt = (b >> ((blocknr - 1) & 7)) & 1;
            }
            if (!benutzt) { *zustand = (blocknr + 1) << 16; continue; }
        }
        if (!v->blk_ok || v->blk_nr != blocknr || v->blk_dir != ordner->id) {
            v->blk_ok = 0;
            if (rl_lesen(v, v->d_arl, v->d_alloc.size, v->d_alloc.init, bytes, v->blk, v->idx_size) != (int)v->idx_size ||
                fixups(v->blk, v->idx_size, 0x58444E49u)) { *zustand = (blocknr + 1) << 16; continue; }   /* "INDX" */
            v->blk_nr = blocknr; v->blk_dir = ordner->id; v->blk_ok = 1;
        }
        const uint8_t* nh = v->blk + 0x18;
        uint32_t e0 = r32(nh), tot = r32(nh + 4);
        if (0x18 + tot > v->idx_size || e0 > tot) { *zustand = (blocknr + 1) << 16; continue; }
        if (off == 0) off = e0;
        if (eintrag_holen(nh, tot, &off, name, max, o) == 0) { *zustand = (blocknr << 16) | off; return 0; }
        *zustand = (blocknr + 1) << 16;
    }
}

static int ntfs_suchen(struct rofs_vol* rv, const char* pfad, struct rofs_obj* o) {
    struct ntfs_vol* v = V(rv);
    memset(o, 0, sizeof *o);
    o->id = 5; o->ist_ordner = 1; o->attr = 0x10;
    const char* p = pfad;
    while (*p) {
        while (*p == '\\' || *p == '/') p++;
        if (!*p) break;
        char teil[256]; int l = 0;
        while (*p && *p != '\\' && *p != '/' && l < 255) teil[l++] = *p++;
        teil[l] = 0;
        if (!o->ist_ordner) return -1;
        uint32_t z = 0; char nm[256]; struct rofs_obj k, treffer; int gef = 0;
        while (ntfs_naechster(rv, o, &z, nm, sizeof nm, &k) == 0) {
            if (!strcmp(nm, teil)) { treffer = k; gef = 1; break; }
            if (!gef && rofs_namen_gleich(nm, teil)) { treffer = k; gef = 2; }
        }
        if (!gef) return -1;
        *o = treffer;
    }
    if (!o->ist_ordner) {   /* genaue Groesse aus dem $DATA-Attribut */
        struct attr_info in;
        if (attr_laden(v, o->id, 0x80, 0, &in, 0) == 0) o->size = in.size;
    }
    (void)v;
    return 0;
}

static int ntfs_lesen(struct rofs_vol* rv, const struct rofs_obj* o, uint64_t pos, void* buf, uint32_t n) {
    struct ntfs_vol* v = V(rv);
    if (o->ist_ordner) return -1;
    if (!v->c_ok || v->c_nr != o->id) {
        v->c_ok = 0; v->c_bad = 0;
        if (attr_laden(v, o->id, 0x80, 0, &v->c_in, v->c_rl)) return -1;
        if (v->c_in.flags & (1 | 0x4000)) v->c_bad = 1;   /* komprimiert / verschluesselt */
        uint32_t pos2 = 0;
        const uint8_t* rp = attr_naechstes(v->rec, v->rec_size, 0xC0, 0, &pos2);   /* Reparse-Punkt: nur Links erlaubt */
        if (rp && !rp[8]) {
            uint32_t tag = r32(rp + r16(rp + 0x14));
            if (tag != 0xA000000Cu && tag != 0xA0000003u) v->c_bad = 1;   /* WOF, Cloud u.a. */
        }
        v->c_nr = o->id; v->c_ok = 1;
    }
    if (v->c_bad) return -1;
    if (v->c_in.resident) {
        if (pos >= v->c_in.size) return 0;
        if (pos + n > v->c_in.size) n = (uint32_t)(v->c_in.size - pos);
        if (pos + n > v->c_in.res_len) return -1;
        memcpy(buf, v->c_in.res + pos, n);
        return (int)n;
    }
    return rl_lesen(v, v->c_rl, v->c_in.size, v->c_in.init, pos, buf, n);
}

static int ntfs_platz(struct rofs_vol* rv, uint64_t* gesamt, uint64_t* frei) {
    struct ntfs_vol* v = V(rv);
    *gesamt = v->gesamt_cl * v->cl_bytes;
    if (!v->frei_ok) {
        struct attr_info in;
        v->c_ok = 0;
        if (attr_laden(v, 6, 0x80, 0, &in, v->c_rl) == 0 && !in.resident) {
            uint64_t bits = v->gesamt_cl, bytes = (bits + 7) / 8, belegt = 0, p = 0;
            while (p < bytes) {
                uint32_t c = bytes - p > PUF ? PUF : (uint32_t)(bytes - p);
                if (rl_lesen(v, v->c_rl, in.size, in.init, p, v->blk, c) != (int)c) { *frei = 0; return -1; }
                v->blk_ok = 0;
                for (uint32_t i = 0; i < c; i++) {
                    uint8_t b = v->blk[i];
                    if (p + i == bytes - 1 && (bits & 7)) b &= (uint8_t)((1u << (bits & 7)) - 1);
                    while (b) { belegt += b & 1; b >>= 1; }
                }
                p += c;
            }
            v->freie_cl = bits - belegt; v->frei_ok = 1;
        } else { *frei = 0; return -1; }
    }
    *frei = v->freie_cl * v->cl_bytes;
    return 0;
}

static int ntfs_bezeichnung(struct rofs_vol* rv, char* out, int max) {
    struct ntfs_vol* v = V(rv);
    int i = 0; for (; v->name[i] && i < max - 1; i++) out[i] = v->name[i];
    out[i] = 0; return 0;
}
static uint32_t ntfs_cluster_bytes(struct rofs_vol* rv) { return V(rv)->cl_bytes; }
static void ntfs_freigeben(struct rofs_vol* rv) {
    struct ntfs_vol* v = V(rv);
    ro_free(v->mft); ro_free(v->tmp); ro_free(v->c_rl); ro_free(v->d_arl); ro_free(v->d_brl);
    ro_free(v->rec); ro_free(v->rec2); ro_free(v->blk); ro_free(v->cl); ro_free(v->lst); ro_free(v);
}

static const struct rofs_ops ntfs_ops = { "NTFS", ntfs_suchen, ntfs_lesen, ntfs_naechster, ntfs_platz, ntfs_bezeichnung, ntfs_cluster_bytes, ntfs_freigeben };

int ntfs_ro_mounten(int drive, uint64_t lba, struct rofs_vol** out) {
    uint8_t bs[512];
    if (blk_lesen(drive, lba, 1, bs)) return -1;
    if (memcmp(bs + 3, "NTFS    ", 8) || bs[510] != 0x55 || bs[511] != 0xAA) return -1;
    uint32_t bps = r16(bs + 0x0B), spc = bs[0x0D];
    if (bps < 512 || bps > 4096 || (bps & (bps - 1)) || !spc) return -1;
    if (spc > 128) spc = 1u << (256 - spc);   /* neuere Formatierer: 2er-Potenz kodiert */
    uint32_t cl = bps * spc;
    if (cl < 512 || cl > 65536) return -1;
    int8_t cpr = (int8_t)bs[0x40], cpi = (int8_t)bs[0x44];
    uint32_t rec = cpr > 0 ? (uint32_t)cpr * cl : 1u << (-cpr);
    uint32_t idx = cpi > 0 ? (uint32_t)cpi * cl : 1u << (-cpi);
    if (rec < 512 || rec > 16384 || idx < 512 || idx > 65536) return -1;
    uint64_t total_sek = r64(bs + 0x28), mft_lcn = r64(bs + 0x30);
    struct ntfs_vol* v = ro_alloc(sizeof *v);
    if (!v) return -1;
    v->basis.ops = &ntfs_ops; v->drive = drive; v->lba = lba; v->bps = bps; v->cl_bytes = cl;
    v->rec_size = rec; v->idx_size = idx; v->gesamt_cl = total_sek * bps / cl;
    v->mft = ro_alloc(sizeof(struct runlist)); v->tmp = ro_alloc(sizeof(struct runlist));
    v->c_rl = ro_alloc(sizeof(struct runlist)); v->d_arl = ro_alloc(sizeof(struct runlist)); v->d_brl = ro_alloc(sizeof(struct runlist));
    v->rec = ro_alloc(rec); v->rec2 = ro_alloc(rec); v->blk = ro_alloc(PUF); v->cl = ro_alloc(cl); v->lst = ro_alloc(PUF);
    if (!v->mft || !v->tmp || !v->c_rl || !v->d_arl || !v->d_brl || !v->rec || !v->rec2 || !v->blk || !v->cl || !v->lst) goto fehler;
    /* $MFT (Eintrag 0) direkt lesen */
    {
        uint64_t sek = lba + mft_lcn * (cl / 512);
        if (blk_lesen(drive, sek, rec / 512, v->rec) || fixups(v->rec, rec, 0x454C4946u)) goto fehler;
        uint32_t pos = 0;
        const uint8_t* a = attr_naechstes(v->rec, rec, 0x80, 0, &pos);
        if (!a || !a[8]) goto fehler;
        v->mft->n = 0;
        if (laufliste_lesen(a, r32(a + 4), v->mft)) goto fehler;
        v->mft_size = r64(a + 0x30);
        if (v->mft_size < rec) goto fehler;
    }
    /* Bezeichnung aus $Volume (Eintrag 3) */
    {
        struct attr_info in;
        if (attr_laden(v, 3, 0x60, 0, &in, 0) == 0 && in.resident) name_umsetzen(in.res, in.res_len / 2 > 38 ? 38 : in.res_len / 2, v->name, sizeof v->name);
        /* Wurzelordner muss lesbar sein */
        if (mft_lesen_in(v, 5, v->rec)) goto fehler;
    }
    *out = &v->basis;
    return 0;
fehler:
    ntfs_freigeben(&v->basis);
    return -1;
}
