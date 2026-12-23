/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* ext2 fuer die Linux-Laufzeit (siehe linux_ext.h). Eigene Umsetzung nach dem oeffentlich dokumentierten ext2-Format. */
#include "linux_ext.h"
#include "heap.h"
#include "string.h"
#include "vfs.h"
#include "rtc.h"
extern void serial_debug_print(const char*);

#define BS 4096u
#define CHUNK (256u * 1024u * 1024u)
#define NCACHE 512u
#define E_NOENT 2
#define E_IO 5
#define E_NOMEM 12
#define E_EXIST 17
#define E_NOTDIR 20
#define E_ISDIR 21
#define E_INVAL 22
#define E_NOSPC 28
#define E_NAMETOOLONG 36
#define E_NOTEMPTY 39
#define E_LOOP 40
#define E_MLINK 31

struct lx_ino {
    uint32_t mode, uid, gid, links, blocks, flags, atime, ctime, mtime, dtime;
    uint64_t size;
    uint32_t b[15];
};

#define LX_OFFEN 4096
struct lx {
    char basis[200];
    struct { int idx, h; uint64_t last; } ch[3];
    uint64_t tick;
    uint32_t blocks, inodes, bpg, ipg, ngroups, first_data, isize, first_ino;
    uint32_t free_blocks, free_inodes;
    int filetype;
    uint8_t* gdt; uint32_t gdt_block, gdt_blocks; int gd_dirty, gd_ops;
    uint32_t ctag[NCACHE]; uint8_t* cdata; uint8_t cok[NCACHE];
    struct { uint32_t ino; int n; } offen[LX_OFFEN];   /* geoeffnete Inodes (Electron hat weit ueber 64 Dateien offen; bei voller Tabelle wurden geloeschte, noch offene Dateien zu frueh freigegeben) */
    uint32_t verwaist[16];      /* geloeschte, noch offene Inodes */
};

uint64_t rtc_epoch(void);
static uint32_t jetzt(void) { return (uint32_t)rtc_epoch(); }
static uint16_t rd16(const uint8_t* p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static uint32_t rd32(const uint8_t* p) { return p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }
static void wr16(uint8_t* p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void wr32(uint8_t* p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }

/* ───── "Platte" aus Teildateien ───── */
static void chunk_pfad(struct lx* l, int idx, char* out) {
    int n = 0; while (l->basis[n] && n < 190) { out[n] = l->basis[n]; n++; }
    out[n++] = '.'; out[n++] = (char)('0' + idx / 100); out[n++] = (char)('0' + (idx / 10) % 10); out[n++] = (char)('0' + idx % 10); out[n] = 0;
}
static int chunk_hol(struct lx* l, int idx, int anlegen) {
    for (int i = 0; i < 3; i++) if (l->ch[i].h > 0 && l->ch[i].idx == idx) { l->ch[i].last = ++l->tick; return l->ch[i].h; }
    char p[220]; chunk_pfad(l, idx, p);
    if (!vfs_exists(p)) { if (!anlegen) return -1; if (vfs_create(p) < 0) return -1; }
    int h = vfs_open(p);
    if (h < 0) return -1;
    int v = 0;
    for (int i = 0; i < 3; i++) { if (l->ch[i].h <= 0) { v = i; break; } if (l->ch[i].last < l->ch[v].last) v = i; }
    if (l->ch[v].h > 0) vfs_close(l->ch[v].h);
    l->ch[v].h = h; l->ch[v].idx = idx; l->ch[v].last = ++l->tick;
    return h;
}
static int dev_lesen(struct lx* l, uint64_t off, void* buf, uint32_t n) {
    uint8_t* d = buf;
    while (n) {
        int idx = (int)(off / CHUNK); uint32_t o = (uint32_t)(off % CHUNK), k = CHUNK - o; if (k > n) k = n;
        int h = idx < 1000 ? chunk_hol(l, idx, 0) : -1;
        uint32_t got = 0;
        if (h > 0) {
            vfs_seek(h, 0, VFS_SEEK_END); uint32_t sz = (uint32_t)vfs_tell(h);
            if (o < sz) {
                vfs_seek(h, (int32_t)o, VFS_SEEK_SET);
                uint32_t want = k < sz - o ? k : sz - o;
                int r = vfs_read(h, d, want); got = r > 0 ? (uint32_t)r : 0;
            }
        }
        if (got < k) memset(d + got, 0, k - got);
        d += k; off += k; n -= k;
    }
    return 0;
}
static int dev_schreiben(struct lx* l, uint64_t off, const void* buf, uint32_t n) {
    const uint8_t* d = buf;
    while (n) {
        int idx = (int)(off / CHUNK); uint32_t o = (uint32_t)(off % CHUNK), k = CHUNK - o; if (k > n) k = n;
        if (idx >= 1000) return -E_IO;
        int h = chunk_hol(l, idx, 1); if (h < 0) return -E_IO;
        vfs_seek(h, 0, VFS_SEEK_END); uint32_t sz = (uint32_t)vfs_tell(h);
        if (o > sz) {   /* Luecke mit Nullen fuellen */
            static uint8_t z[1u << 20];   /* (bss, bleibt Null) grosse Stuecke: jeder FAT-Schreibaufruf belegt Cluster und
                                           * frischt FSInfo einmal auf - mit 4 KB je Aufruf stand das System beim
                                           * Vergroessern des Abbilds sekundenlang */
            while (sz < o) { uint32_t q = o - sz; if (q > sizeof z) q = sizeof z; if (vfs_write(h, z, q) != (int)q) return -E_IO; sz += q; }
        }
        vfs_seek(h, (int32_t)o, VFS_SEEK_SET);
        if (vfs_write(h, d, k) != (int)k) return -E_IO;
        d += k; off += k; n -= k;
    }
    return 0;
}

/* ───── Blockpuffer (durchschreibend) ───── */
static uint8_t* blk(struct lx* l, uint32_t b) {
    uint32_t s = b % NCACHE;
    if (l->cok[s] && l->ctag[s] == b) return l->cdata + (uint64_t)s * BS;
    dev_lesen(l, (uint64_t)b * BS, l->cdata + (uint64_t)s * BS, BS);
    l->ctag[s] = b; l->cok[s] = 1;
    return l->cdata + (uint64_t)s * BS;
}
static int blk_dirty(struct lx* l, uint32_t b) {
    uint32_t s = b % NCACHE;
    if (!l->cok[s] || l->ctag[s] != b) return -E_IO;
    return dev_schreiben(l, (uint64_t)b * BS, l->cdata + (uint64_t)s * BS, BS);
}
static int blk_nullen(struct lx* l, uint32_t b) {
    uint32_t s = b % NCACHE;
    memset(l->cdata + (uint64_t)s * BS, 0, BS); l->ctag[s] = b; l->cok[s] = 1;
    return dev_schreiben(l, (uint64_t)b * BS, l->cdata + (uint64_t)s * BS, BS);
}

/* ───── Gruppenbeschreibung ───── */
static uint8_t* gd(struct lx* l, uint32_t g) { return l->gdt + (uint64_t)g * 32; }
static void gd_fertig(struct lx* l) { l->gd_dirty = 1; if (++l->gd_ops >= 64) lx_sync(l); }

void lx_sync(struct lx* l) {
    if (!l->gd_dirty) return;
    for (uint32_t i = 0; i < l->gdt_blocks; i++) dev_schreiben(l, (uint64_t)(l->gdt_block + i) * BS, l->gdt + (uint64_t)i * BS, BS);
    /* Zaehler im Superblock (Byte 1024) */
    uint8_t sb[1024]; dev_lesen(l, 1024, sb, 1024);
    wr32(sb + 12, l->free_blocks); wr32(sb + 16, l->free_inodes); wr32(sb + 48, jetzt());
    dev_schreiben(l, 1024, sb, 1024);
    for (uint32_t i = 0; i < NCACHE; i++) if (l->cok[i] && (l->ctag[i] == 0 || (l->ctag[i] >= l->gdt_block && l->ctag[i] < l->gdt_block + l->gdt_blocks))) l->cok[i] = 0;
    l->gd_dirty = 0; l->gd_ops = 0;
}

/* ───── Inode ───── */
static int ino_pos(struct lx* l, uint32_t ino, uint32_t* b, uint32_t* off) {
    if (ino == 0 || ino > l->inodes) return -E_INVAL;
    uint32_t g = (ino - 1) / l->ipg, i = (ino - 1) % l->ipg;
    uint64_t byte = (uint64_t)i * l->isize;
    *b = rd32(gd(l, g) + 8) + (uint32_t)(byte / BS); *off = (uint32_t)(byte % BS);
    return 0;
}
static int ino_lesen(struct lx* l, uint32_t ino, struct lx_ino* o) {
    uint32_t b, off; int r = ino_pos(l, ino, &b, &off); if (r) return r;
    const uint8_t* p = blk(l, b) + off;
    o->mode = rd16(p); o->uid = rd16(p + 2) | ((uint32_t)rd16(p + 120) << 16); o->size = rd32(p + 4);
    o->atime = rd32(p + 8); o->ctime = rd32(p + 12); o->mtime = rd32(p + 16); o->dtime = rd32(p + 20);
    o->gid = rd16(p + 24) | ((uint32_t)rd16(p + 122) << 16); o->links = rd16(p + 26); o->blocks = rd32(p + 28); o->flags = rd32(p + 32);
    for (int i = 0; i < 15; i++) o->b[i] = rd32(p + 40 + i * 4);
    if ((o->mode & 0xF000) == 0x8000) o->size |= (uint64_t)rd32(p + 108) << 32;
    return 0;
}
static int ino_schreiben(struct lx* l, uint32_t ino, const struct lx_ino* o) {
    uint32_t b, off; int r = ino_pos(l, ino, &b, &off); if (r) return r;
    uint8_t* p = blk(l, b) + off;
    wr16(p, o->mode); wr16(p + 2, o->uid); wr32(p + 4, (uint32_t)o->size); wr32(p + 8, o->atime); wr32(p + 12, o->ctime); wr32(p + 16, o->mtime); wr32(p + 20, o->dtime);
    wr16(p + 24, o->gid); wr16(p + 26, o->links); wr32(p + 28, o->blocks); wr32(p + 32, o->flags);
    wr16(p + 120, o->uid >> 16); wr16(p + 122, o->gid >> 16);
    for (int i = 0; i < 15; i++) wr32(p + 40 + i * 4, o->b[i]);
    if ((o->mode & 0xF000) == 0x8000) wr32(p + 108, (uint32_t)(o->size >> 32));
    return blk_dirty(l, b);
}

/* ───── Belegung ───── */
static int bit_suchen(const uint8_t* bm, uint32_t n) {
    for (uint32_t i = 0; i < n; i += 8) {
        if (bm[i >> 3] == 0xFF) continue;
        for (uint32_t k = 0; k < 8 && i + k < n; k++) if (!(bm[(i + k) >> 3] & (1u << k))) return (int)(i + k);
    }
    return -1;
}
/* ───── Wachsen ─────
 * Das Abbild hat feste Groesse (mke2fs), die Teildateien LINUX.0xx entstehen aber erst beim Schreiben. Wird der Platz knapp,
 * haengt lx_wachsen() neue Blockgruppen (je 128 MB) hinten an - wie resize2fs beim Vergroessern: Block-/Inode-Bitmap und
 * Inode-Tabelle am Gruppenanfang, in den sparse_super-Gruppen (Potenzen von 3, 5, 7) vorher Superblock- und GDT-Kopie.
 * Die Gruppenbeschreibungen muessen in die vorhandenen GDT-Bloecke passen (1 Block = 128 Gruppen = 16 GB), die letzte
 * Gruppe muss voll sein, und auf dem Laufwerk muss Platz fuer die Gruppe plus Reserve bleiben. */
#define LX_RESERVE_MB 512u        /* so viel soll frei sein; darunter wird vergroessert */
#define LX_HOST_RESERVE_MB 256u   /* so viel bleibt auf dem Windows-Laufwerk mindestens frei */
static int gruppe_sparse(uint32_t g) {
    if (g <= 1) return 1;
    for (uint32_t b = 3; b <= 7; b += 2) { uint32_t p = b; while (p < g) p *= b; if (p == g) return 1; }
    return 0;
}
static int lx_eine_gruppe(struct lx* l) {
    uint32_t g = l->ngroups;
    if (l->first_data != 0 || (l->blocks % l->bpg) != 0) return -E_NOSPC;          /* letzte Gruppe nicht voll */
    if ((g + 1) * 32 > l->gdt_blocks * BS) return -E_NOSPC;                           /* GDT voll */
    if ((uint64_t)(g + 1) * l->bpg * BS / CHUNK >= 1000) return -E_NOSPC;              /* Teildateien .000-.999 */
    uint32_t itb = (l->ipg * l->isize + BS - 1) / BS;
    uint32_t basis = g * l->bpg, off = gruppe_sparse(g) ? 1 + l->gdt_blocks : 0;
    uint32_t bb = basis + off, ib = bb + 1, it = ib + 1, belegt = off + 2 + itb;
    if (belegt >= l->bpg || l->ipg > BS * 8 || l->bpg > BS * 8) return -E_NOSPC;
    {   char p0[220]; chunk_pfad(l, 0, p0); uint64_t frei = 0;
        if (vfs_platz_fuer_pfad(p0, &frei) == 0 && frei < (uint64_t)l->bpg * BS + (uint64_t)LX_HOST_RESERVE_MB * 1024 * 1024) return -E_NOSPC; }
    /* Zuerst den letzten Block der Gruppe schreiben: legt die Teildatei bis dorthin an (Nullen). Scheitert das (Laufwerk
     * voll), bleibt das Dateisystem unveraendert. */
    if (blk_nullen(l, basis + l->bpg - 1)) return -E_IO;
    for (uint32_t i = 0; i < itb; i++) if (blk_nullen(l, it + i)) return -E_IO;
    uint8_t* bm = blk(l, ib); memset(bm, 0, BS); for (uint32_t i = l->ipg; i < BS * 8; i++) bm[i >> 3] |= (uint8_t)(1u << (i & 7));
    if (blk_dirty(l, ib)) return -E_IO;
    bm = blk(l, bb); memset(bm, 0, BS); for (uint32_t i = 0; i < belegt; i++) bm[i >> 3] |= (uint8_t)(1u << (i & 7));
    for (uint32_t i = l->bpg; i < BS * 8; i++) bm[i >> 3] |= (uint8_t)(1u << (i & 7));
    if (blk_dirty(l, bb)) return -E_IO;
    uint8_t* d = gd(l, g); memset(d, 0, 32);
    wr32(d, bb); wr32(d + 4, ib); wr32(d + 8, it); wr16(d + 12, l->bpg - belegt); wr16(d + 14, l->ipg); wr16(d + 16, 0);
    l->ngroups = g + 1; l->blocks += l->bpg; l->inodes += l->ipg;
    l->free_blocks += l->bpg - belegt; l->free_inodes += l->ipg;
    l->gd_dirty = 1; lx_sync(l);
    /* Groessen im Hauptsuperblock (Zaehler hat lx_sync geschrieben) */
    uint8_t sb[1024]; dev_lesen(l, 1024, sb, 1024);
    wr32(sb + 0, l->inodes); wr32(sb + 4, l->blocks);
    dev_schreiben(l, 1024, sb, 1024);
    if (off) {   /* Kopien in der neuen Gruppe: Superblock (mit Gruppennummer) und GDT */
        uint8_t* k = blk(l, basis); memset(k, 0, BS); memcpy(k, sb, 1024); wr16(k + 90, g); blk_dirty(l, basis);
        for (uint32_t i = 0; i < l->gdt_blocks; i++) { uint8_t* z = blk(l, basis + 1 + i); memcpy(z, l->gdt + (uint64_t)i * BS, BS); blk_dirty(l, basis + 1 + i); }
    }
    for (uint32_t i = 0; i < NCACHE; i++) if (l->cok[i] && l->ctag[i] == 0) l->cok[i] = 0;
    return 0;
}
/* Vergroessern, bis wieder LX_RESERVE_MB frei sind (hoechstens max Gruppen). Rueckgabe: Zahl neuer Gruppen. */
int lx_wachsen(struct lx* l, int max) {
    int n = 0;
    while (n < max && (uint64_t)l->free_blocks * BS < (uint64_t)LX_RESERVE_MB * 1024 * 1024) {
        if (lx_eine_gruppe(l)) break;
        n++;
    }
    return n;
}
static uint32_t blk_alloc(struct lx* l, uint32_t ino) {
    uint32_t g0 = ino ? (ino - 1) / l->ipg : 0;
    for (uint32_t t = 0; t < l->ngroups; t++) {
        uint32_t g = (g0 + t) % l->ngroups; uint8_t* d = gd(l, g);
        if (rd16(d + 12) == 0) continue;
        uint32_t bb = rd32(d), nbits = l->bpg;
        if (g == l->ngroups - 1) nbits = l->blocks - l->first_data - g * l->bpg;
        uint8_t* bm = blk(l, bb);
        int bit = bit_suchen(bm, nbits);
        if (bit < 0) continue;
        bm[bit >> 3] |= (uint8_t)(1u << (bit & 7));
        if (blk_dirty(l, bb)) return 0;
        wr16(d + 12, rd16(d + 12) - 1); l->free_blocks--; gd_fertig(l);
        return l->first_data + g * l->bpg + (uint32_t)bit;
    }
    if (lx_wachsen(l, 1) > 0) return blk_alloc(l, ino);
    return 0;
}
static void blk_frei(struct lx* l, uint32_t b) {
    if (b < l->first_data || b >= l->blocks) return;
    uint32_t g = (b - l->first_data) / l->bpg, bit = (b - l->first_data) % l->bpg;
    uint8_t* d = gd(l, g); uint32_t bb = rd32(d);
    uint8_t* bm = blk(l, bb);
    if (!(bm[bit >> 3] & (1u << (bit & 7)))) return;
    bm[bit >> 3] &= (uint8_t)~(1u << (bit & 7));
    blk_dirty(l, bb);
    wr16(d + 12, rd16(d + 12) + 1); l->free_blocks++; gd_fertig(l);
}
static uint32_t ino_alloc(struct lx* l, int ist_dir, uint32_t eltern) {
    uint32_t g0 = eltern ? (eltern - 1) / l->ipg : 0;
    for (uint32_t t = 0; t < l->ngroups; t++) {
        uint32_t g = (g0 + t) % l->ngroups; uint8_t* d = gd(l, g);
        if (rd16(d + 14) == 0) continue;
        uint32_t ib = rd32(d + 4);
        uint8_t* bm = blk(l, ib);
        int bit = -1;
        for (uint32_t i = 0; i < l->ipg; i++) {
            uint32_t no = g * l->ipg + i + 1;
            if (no < l->first_ino) continue;
            if (!(bm[i >> 3] & (1u << (i & 7)))) { bit = (int)i; break; }
        }
        if (bit < 0) continue;
        bm[bit >> 3] |= (uint8_t)(1u << (bit & 7));
        if (blk_dirty(l, ib)) return 0;
        wr16(d + 14, rd16(d + 14) - 1); if (ist_dir) wr16(d + 16, rd16(d + 16) + 1); l->free_inodes--; gd_fertig(l);
        return g * l->ipg + (uint32_t)bit + 1;
    }
    if (lx_eine_gruppe(l) == 0) return ino_alloc(l, ist_dir, eltern);   /* keine Inodes mehr: Gruppe anhaengen */
    return 0;
}
static void ino_frei(struct lx* l, uint32_t ino, int war_dir) {
    uint32_t g = (ino - 1) / l->ipg, i = (ino - 1) % l->ipg; uint8_t* d = gd(l, g); uint32_t ib = rd32(d + 4);
    uint8_t* bm = blk(l, ib);
    bm[i >> 3] &= (uint8_t)~(1u << (i & 7));
    blk_dirty(l, ib);
    wr16(d + 14, rd16(d + 14) + 1); if (war_dir && rd16(d + 16)) wr16(d + 16, rd16(d + 16) - 1); l->free_inodes++; gd_fertig(l);
}

/* ───── Blockabbildung ───── */
#define PPB (BS / 4)
/* Liefert den Plattenblock fuer logischen Block lb (0 = Loch). create: anlegen (nullen: Datenblock vorher nullen). */
static uint32_t bmap(struct lx* l, struct lx_ino* in, uint32_t ino, uint64_t lb, int create, int nullen, int* fehler) {
    uint32_t* root; int level; uint64_t idx = lb;
    *fehler = 0;
    if (lb < 12) { root = &in->b[lb]; level = 0; }
    else if ((idx = lb - 12) < PPB) { root = &in->b[12]; level = 1; }
    else if ((idx = lb - 12 - PPB) < (uint64_t)PPB * PPB) { root = &in->b[13]; level = 2; }
    else if ((idx = lb - 12 - PPB - (uint64_t)PPB * PPB) < (uint64_t)PPB * PPB * PPB) { root = &in->b[14]; level = 3; }
    else return 0;
    uint32_t cur = *root;
    if (!cur) {
        if (!create) return 0;
        cur = blk_alloc(l, ino); if (!cur) { *fehler = -E_NOSPC; return 0; }
        if (level > 0 || nullen) blk_nullen(l, cur);
        *root = cur; in->blocks += BS / 512;
    }
    for (int lv = level; lv > 0; lv--) {
        uint64_t span = 1; for (int k = 1; k < lv; k++) span *= PPB;
        uint32_t i = (uint32_t)(idx / span); idx %= span;
        uint32_t nx = rd32(blk(l, cur) + i * 4);
        if (!nx) {
            if (!create) return 0;
            nx = blk_alloc(l, ino); if (!nx) { *fehler = -E_NOSPC; return 0; }
            if (lv > 1 || nullen) blk_nullen(l, nx);
            wr32(blk(l, cur) + i * 4, nx); blk_dirty(l, cur);
            in->blocks += BS / 512;
        }
        cur = nx;
    }
    return cur;
}

/* Unterbaum ab Logischem Block 'keep' freigeben. Rueckgabe 1 = Block ganz leer (darf freigegeben werden). */
static int baum_kuerzen(struct lx* l, uint32_t b, int level, uint64_t base, uint64_t keep, uint32_t* freigegeben) {
    uint32_t* kopie = kmalloc(BS); if (!kopie) return 0;
    memcpy(kopie, blk(l, b), BS);
    uint64_t span = 1; for (int k = 1; k < level; k++) span *= PPB;
    int leer = 1, geaendert = 0;
    for (uint32_t i = 0; i < PPB; i++) {
        uint32_t c = rd32((uint8_t*)kopie + i * 4); if (!c) continue;
        uint64_t cb = base + (uint64_t)i * span;
        if (cb + span <= keep) { leer = 0; continue; }
        if (level == 1) {
            if (cb >= keep) { blk_frei(l, c); (*freigegeben)++; wr32((uint8_t*)kopie + i * 4, 0); geaendert = 1; } else leer = 0;
        } else {
            uint64_t k2 = cb >= keep ? 0 : keep;
            if (baum_kuerzen(l, c, level - 1, cb, k2, freigegeben)) { blk_frei(l, c); (*freigegeben)++; wr32((uint8_t*)kopie + i * 4, 0); geaendert = 1; } else leer = 0;
        }
    }
    if (geaendert && !leer) { memcpy(blk(l, b), kopie, BS); blk_dirty(l, b); }
    kfree(kopie);
    return leer;
}
static int ino_kuerzen(struct lx* l, uint32_t ino, struct lx_ino* in, uint64_t neu) {
    uint64_t keep = (neu + BS - 1) / BS; uint32_t frei = 0;
    if ((in->mode & 0xF000) == 0xA000 && in->size < 60 && in->blocks == 0) { in->size = neu; return 0; }   /* schneller Symlink */
    for (uint32_t i = 0; i < 12; i++) if (in->b[i] && i >= keep) { blk_frei(l, in->b[i]); frei++; in->b[i] = 0; }
    uint64_t basen[3] = { 12, 12 + PPB, 12 + PPB + (uint64_t)PPB * PPB };
    for (int lv = 1; lv <= 3; lv++) {
        uint32_t* rb = &in->b[11 + lv]; if (!*rb) continue;
        uint64_t span = PPB; for (int k = 1; k < lv; k++) span *= PPB;
        if (basen[lv - 1] + span <= keep) continue;
        uint64_t k2 = keep <= basen[lv - 1] ? 0 : keep;
        if (baum_kuerzen(l, *rb, lv, basen[lv - 1], k2 ? k2 : basen[lv - 1] , &frei) ) { blk_frei(l, *rb); frei++; *rb = 0; }
    }
    if (frei * (BS / 512) <= in->blocks) in->blocks -= frei * (BS / 512); else in->blocks = 0;
    /* Rest des letzten Blocks nullen */
    if (neu % BS && neu < in->size) {
        int fe; uint32_t pb = bmap(l, in, ino, neu / BS, 0, 0, &fe);
        if (pb) { uint8_t* p = blk(l, pb); memset(p + neu % BS, 0, BS - neu % BS); blk_dirty(l, pb); }
    }
    in->size = neu;
    return 0;
}

/* ───── Verzeichnisse ───── */
static int ft_von_mode(uint32_t m) {
    switch (m & 0xF000) { case 0x8000: return 1; case 0x4000: return 2; case 0x2000: return 3; case 0x6000: return 4; case 0x1000: return 5; case 0xC000: return 6; case 0xA000: return 7; }
    return 0;
}
static int dir_suchen(struct lx* l, uint32_t dino, const char* name, uint32_t* ino, uint8_t* typ) {
    struct lx_ino di; int r = ino_lesen(l, dino, &di); if (r) return r;
    if ((di.mode & 0xF000) != 0x4000) return -E_NOTDIR;
    uint32_t nl = (uint32_t)strlen(name); int fe;
    for (uint64_t lb = 0; lb * BS < di.size; lb++) {
        uint32_t pb = bmap(l, &di, dino, lb, 0, 0, &fe); if (!pb) continue;
        const uint8_t* p = blk(l, pb);
        for (uint32_t o = 0; o + 8 <= BS; ) {
            uint32_t rl = rd16(p + o + 4), in_ = rd32(p + o);
            if (rl < 8 || o + rl > BS) break;
            if (in_ && p[o + 6] == nl && !memcmp(p + o + 8, name, nl)) { *ino = in_; if (typ) *typ = p[o + 7]; return 0; }
            o += rl;
        }
    }
    return -E_NOENT;
}
static int dir_add(struct lx* l, uint32_t dino, const char* name, uint32_t ino, uint32_t mode) {
    uint32_t nl = (uint32_t)strlen(name); if (nl > 255) return -E_NAMETOOLONG; if (!nl) return -E_INVAL;
    uint32_t need = (8 + nl + 3) & ~3u;
    struct lx_ino di; int r = ino_lesen(l, dino, &di); if (r) return r;
    int ft = l->filetype ? ft_von_mode(mode) : 0, fe;
    for (uint64_t lb = 0; lb * BS < di.size; lb++) {
        uint32_t pb = bmap(l, &di, dino, lb, 0, 0, &fe); if (!pb) continue;
        uint8_t* p = blk(l, pb);
        for (uint32_t o = 0; o + 8 <= BS; ) {
            uint32_t rl = rd16(p + o + 4), in_ = rd32(p + o);
            if (rl < 8 || o + rl > BS) break;
            uint32_t used = in_ ? ((8 + p[o + 6] + 3) & ~3u) : 0;
            if (rl - used >= need) {
                uint32_t no = o + used, nrl = rl - used;
                if (in_) wr16(p + o + 4, used);
                wr32(p + no, ino); wr16(p + no + 4, nrl); p[no + 6] = (uint8_t)nl; p[no + 7] = (uint8_t)ft; memcpy(p + no + 8, name, nl);
                blk_dirty(l, pb);
                if (di.flags & 0x1000) { di.flags &= ~0x1000u; }
                di.mtime = di.ctime = jetzt(); return ino_schreiben(l, dino, &di);
            }
            o += rl;
        }
    }
    /* neuer Block */
    uint64_t lb = di.size / BS; int f2 = 0;
    uint32_t pb = bmap(l, &di, dino, lb, 1, 1, &f2); if (!pb) return f2 ? f2 : -E_NOSPC;
    uint8_t* p = blk(l, pb); memset(p, 0, BS);
    wr32(p, ino); wr16(p + 4, BS); p[6] = (uint8_t)nl; p[7] = (uint8_t)ft; memcpy(p + 8, name, nl);
    blk_dirty(l, pb);
    di.size += BS; di.flags &= ~0x1000u; di.mtime = di.ctime = jetzt();
    return ino_schreiben(l, dino, &di);
}
static int dir_entfernen(struct lx* l, uint32_t dino, const char* name, uint32_t* ino) {
    struct lx_ino di; int r = ino_lesen(l, dino, &di); if (r) return r;
    uint32_t nl = (uint32_t)strlen(name); int fe;
    for (uint64_t lb = 0; lb * BS < di.size; lb++) {
        uint32_t pb = bmap(l, &di, dino, lb, 0, 0, &fe); if (!pb) continue;
        uint8_t* p = blk(l, pb); uint32_t prev = 0xFFFFFFFFu;
        for (uint32_t o = 0; o + 8 <= BS; ) {
            uint32_t rl = rd16(p + o + 4), in_ = rd32(p + o);
            if (rl < 8 || o + rl > BS) break;
            if (in_ && p[o + 6] == nl && !memcmp(p + o + 8, name, nl)) {
                *ino = in_;
                if (prev != 0xFFFFFFFFu) wr16(p + prev + 4, rd16(p + prev + 4) + rl); else wr32(p + o, 0);
                blk_dirty(l, pb);
                di.mtime = di.ctime = jetzt(); di.flags &= ~0x1000u; return ino_schreiben(l, dino, &di);
            }
            prev = o; o += rl;
        }
    }
    return -E_NOENT;
}
static int dir_leer(struct lx* l, uint32_t dino) {
    struct lx_ino di; if (ino_lesen(l, dino, &di)) return 0; int fe;
    for (uint64_t lb = 0; lb * BS < di.size; lb++) {
        uint32_t pb = bmap(l, &di, dino, lb, 0, 0, &fe); if (!pb) continue;
        const uint8_t* p = blk(l, pb);
        for (uint32_t o = 0; o + 8 <= BS; ) {
            uint32_t rl = rd16(p + o + 4), in_ = rd32(p + o), nl = p[o + 6];
            if (rl < 8 || o + rl > BS) break;
            if (in_ && !(nl == 1 && p[o + 8] == '.') && !(nl == 2 && p[o + 8] == '.' && p[o + 9] == '.')) return 0;
            o += rl;
        }
    }
    return 1;
}

int lx_verz_lesen(struct lx* l, uint32_t dino, uint64_t* pos, char* name, uint32_t* ino, uint8_t* typ) {
    struct lx_ino di; int r = ino_lesen(l, dino, &di); if (r) return r;
    if ((di.mode & 0xF000) != 0x4000) return -E_NOTDIR;
    for (;;) {
        uint64_t lb = *pos / BS; uint32_t o = (uint32_t)(*pos % BS);
        if (lb * BS >= di.size) return 0;
        int fe; uint32_t pb = bmap(l, &di, dino, lb, 0, 0, &fe);
        if (!pb) { *pos = (lb + 1) * BS; continue; }
        const uint8_t* p = blk(l, pb);
        uint32_t rl = rd16(p + o + 4);
        if (rl < 8 || o + rl > BS) { *pos = (lb + 1) * BS; continue; }
        *pos += rl;
        uint32_t in_ = rd32(p + o); if (!in_) continue;
        uint32_t nl = p[o + 6]; memcpy(name, p + o + 8, nl); name[nl] = 0; *ino = in_;
        uint8_t t = p[o + 7];
        if (!t) { struct lx_ino ci; if (ino_lesen(l, in_, &ci) == 0) t = (uint8_t)ft_von_mode(ci.mode); }
        static const uint8_t dt[8] = { 0, 8, 4, 2, 6, 1, 12, 10 };
        *typ = dt[t & 7];
        return 1;
    }
}

/* ───── Pfade ───── */
int lx_stat(struct lx* l, uint32_t ino, struct lx_stat* st) {
    struct lx_ino in; int r = ino_lesen(l, ino, &in); if (r) return r;
    st->ino = ino; st->mode = in.mode; st->uid = in.uid; st->gid = in.gid; st->nlink = in.links; st->size = in.size;
    st->atime = in.atime; st->mtime = in.mtime; st->ctime = in.ctime; st->blocks512 = in.blocks;
    return 0;
}
int lx_readlink(struct lx* l, uint32_t ino, char* buf, uint32_t max) {
    struct lx_ino in; int r = ino_lesen(l, ino, &in); if (r) return r;
    if ((in.mode & 0xF000) != 0xA000) return -E_INVAL;
    uint32_t n = (uint32_t)in.size; if (n > max) n = max;
    if (in.blocks == 0) { memcpy(buf, in.b, n); return (int)n; }
    int64_t k = lx_lesen(l, ino, 0, buf, n); return k < 0 ? (int)k : (int)k;
}
int lx_aufloesen(struct lx* l, uint32_t cwd, const char* pfad, int folge, uint32_t* ino_aus, uint32_t* parent_aus, char* name_aus) {
    char* buf = kmalloc(4200); if (!buf) return -E_NOMEM;
    int n = 0; while (pfad[n] && n < 4000) { buf[n] = pfad[n]; n++; } buf[n] = 0;
    uint32_t cur = pfad[0] == '/' ? LX_ROOT : cwd, par = cur; int depth = 0, res = 0;
    char comp[260]; const char* q = buf; if (*q == '/') while (*q == '/') q++;
    if (name_aus) name_aus[0] = 0;
    if (!*q) { *ino_aus = cur; if (parent_aus) *parent_aus = cur; kfree(buf); return 0; }
    for (;;) {
        int k = 0; while (q[k] && q[k] != '/') k++;
        if (k > 255) { res = -E_NAMETOOLONG; break; }
        memcpy(comp, q, (size_t)k); comp[k] = 0; q += k; while (*q == '/') q++;
        int last = !*q;
        if (!strcmp(comp, ".") ) { if (last) { *ino_aus = cur; if (parent_aus) *parent_aus = par; if (name_aus) strcpy(name_aus, comp); break; } continue; }
        uint32_t child; uint8_t ty;
        int r = dir_suchen(l, cur, comp, &child, &ty);
        if (r == -E_NOENT && last) { if (parent_aus) *parent_aus = cur; if (name_aus) strcpy(name_aus, comp); res = -E_NOENT; break; }
        if (r) { res = r; break; }
        struct lx_ino ci; r = ino_lesen(l, child, &ci); if (r) { res = r; break; }
        if ((ci.mode & 0xF000) == 0xA000 && (!last || folge)) {
            if (++depth > 40) { res = -E_LOOP; break; }
            char tgt[1100]; int tl = lx_readlink(l, child, tgt, 1024); if (tl < 0) { res = tl; break; }
            tgt[tl] = 0;
            char* nb = kmalloc(4200); if (!nb) { res = -E_NOMEM; break; }
            int m = 0; for (int i = 0; tgt[i] && m < 4000; i++) nb[m++] = tgt[i];
            if (*q) { if (m && nb[m - 1] != '/') nb[m++] = '/'; for (int i = 0; q[i] && m < 4190; i++) nb[m++] = q[i]; }
            nb[m] = 0; kfree(buf); buf = nb; q = buf;
            if (tgt[0] == '/') { cur = LX_ROOT; while (*q == '/') q++; }
            if (!*q) { *ino_aus = cur; if (parent_aus) *parent_aus = cur; kfree(buf); return 0; }
            continue;
        }
        if (last) { *ino_aus = child; if (parent_aus) *parent_aus = cur; if (name_aus) strcpy(name_aus, comp); break; }
        if ((ci.mode & 0xF000) != 0x4000) { res = -E_NOTDIR; break; }
        par = cur; cur = child;
    }
    kfree(buf);
    return res;
}

/* ───── Lesen / Schreiben ───── */
int64_t lx_lesen(struct lx* l, uint32_t ino, uint64_t pos, void* buf, uint64_t n) {
    struct lx_ino in; int r = ino_lesen(l, ino, &in); if (r) return r;
    if ((in.mode & 0xF000) == 0x4000) return -E_ISDIR;
    if (pos >= in.size) return 0;
    if (n > in.size - pos) n = in.size - pos;
    uint8_t* d = buf; uint64_t fertig = 0;
    while (fertig < n) {
        uint64_t lb = (pos + fertig) / BS; uint32_t o = (uint32_t)((pos + fertig) % BS), k = BS - o; if (k > n - fertig) k = (uint32_t)(n - fertig);
        int fe; uint32_t pb = bmap(l, &in, ino, lb, 0, 0, &fe);
        if (pb) memcpy(d + fertig, blk(l, pb) + o, k); else memset(d + fertig, 0, k);
        fertig += k;
    }
    return (int64_t)fertig;
}
int64_t lx_schreiben(struct lx* l, uint32_t ino, uint64_t pos, const void* buf, uint64_t n) {
    struct lx_ino in; int r = ino_lesen(l, ino, &in); if (r) return r;
    if ((in.mode & 0xF000) == 0x4000) return -E_ISDIR;
    const uint8_t* d = buf; uint64_t fertig = 0; int fe = 0;
    while (fertig < n) {
        uint64_t lb = (pos + fertig) / BS; uint32_t o = (uint32_t)((pos + fertig) % BS), k = BS - o; if (k > n - fertig) k = (uint32_t)(n - fertig);
        uint32_t pb = bmap(l, &in, ino, lb, 1, k != BS, &fe);
        if (!pb) break;
        uint8_t* p = blk(l, pb); memcpy(p + o, d + fertig, k); if (blk_dirty(l, pb)) break;
        fertig += k;
    }
    if (pos + fertig > in.size) in.size = pos + fertig;
    in.mtime = in.ctime = jetzt();
    ino_schreiben(l, ino, &in);
    if (!fertig && n) return fe ? fe : -E_NOSPC;
    return (int64_t)fertig;
}
int lx_kuerzen(struct lx* l, uint32_t ino, uint64_t gr) {
    struct lx_ino in; int r = ino_lesen(l, ino, &in); if (r) return r;
    if ((in.mode & 0xF000) == 0x4000) return -E_ISDIR;
    if (gr < in.size) ino_kuerzen(l, ino, &in, gr); else in.size = gr;
    in.mtime = in.ctime = jetzt();
    return ino_schreiben(l, ino, &in);
}

/* ───── Anlegen / Loeschen ───── */
extern void lx_seitencache_verwerfen(struct lx* l, uint32_t ino);
static void inode_freigeben(struct lx* l, uint32_t ino) {
    lx_seitencache_verwerfen(l, ino);   /* gemeinsam abgebildete Dateiseiten (linux_abi.c) gehoeren zur alten Datei */
    struct lx_ino in; if (ino_lesen(l, ino, &in)) return;
    int war_dir = (in.mode & 0xF000) == 0x4000;
    ino_kuerzen(l, ino, &in, 0);
    in.links = 0; in.dtime = jetzt(); in.size = 0;
    ino_schreiben(l, ino, &in);
    ino_frei(l, ino, war_dir);
}
static int offen_zahl(struct lx* l, uint32_t ino) { for (int i = 0; i < LX_OFFEN; i++) if (l->offen[i].n && l->offen[i].ino == ino) return l->offen[i].n; return 0; }
void lx_ref(struct lx* l, uint32_t ino) {
    for (int i = 0; i < LX_OFFEN; i++) if (l->offen[i].n && l->offen[i].ino == ino) { l->offen[i].n++; return; }
    for (int i = 0; i < LX_OFFEN; i++) if (!l->offen[i].n) { l->offen[i].ino = ino; l->offen[i].n = 1; return; }
    serial_debug_print("[linux-ext] Tabelle der offenen Inodes voll\n");
}
void lx_unref(struct lx* l, uint32_t ino) {
    for (int i = 0; i < LX_OFFEN; i++) if (l->offen[i].n && l->offen[i].ino == ino) {
        if (--l->offen[i].n == 0) {
            struct lx_ino in;
            if (ino_lesen(l, ino, &in) == 0 && in.links == 0 && in.mode) inode_freigeben(l, ino);
        }
        return;
    }
}
static int neu_anlegen(struct lx* l, uint32_t dino, const char* name, uint32_t mode, uint32_t uid, uint32_t gid, uint32_t* ino_aus, int ist_dir) {
    uint32_t x; int r = dir_suchen(l, dino, name, &x, 0);
    if (r == 0) return -E_EXIST; if (r != -E_NOENT) return r;
    uint32_t ino = ino_alloc(l, ist_dir, dino); if (!ino) return -E_NOSPC;
    struct lx_ino in; memset(&in, 0, sizeof in);
    in.mode = mode; in.uid = uid; in.gid = gid; in.links = ist_dir ? 2 : 1; in.atime = in.ctime = in.mtime = jetzt();
    uint32_t b, off; ino_pos(l, ino, &b, &off);
    { uint8_t* p = blk(l, b) + off; memset(p, 0, l->isize); blk_dirty(l, b); }
    if (ist_dir) {
        int fe; uint32_t pb = bmap(l, &in, ino, 0, 1, 1, &fe); if (!pb) { ino_frei(l, ino, 1); return fe ? fe : -E_NOSPC; }
        uint8_t* p = blk(l, pb); memset(p, 0, BS);
        int ft = l->filetype ? 2 : 0;
        wr32(p, ino); wr16(p + 4, 12); p[6] = 1; p[7] = (uint8_t)ft; p[8] = '.';
        wr32(p + 12, dino); wr16(p + 16, BS - 12); p[18] = 2; p[19] = (uint8_t)ft; p[20] = '.'; p[21] = '.';
        blk_dirty(l, pb); in.size = BS;
    }
    r = ino_schreiben(l, ino, &in); if (r) return r;
    r = dir_add(l, dino, name, ino, mode);
    if (r) { inode_freigeben(l, ino); return r; }
    if (ist_dir) { struct lx_ino pi; if (ino_lesen(l, dino, &pi) == 0) { pi.links++; ino_schreiben(l, dino, &pi); } }
    *ino_aus = ino;
    return 0;
}
int lx_erzeugen(struct lx* l, uint32_t d, const char* n, uint32_t mode, uint32_t u, uint32_t g, uint32_t* ino) { return neu_anlegen(l, d, n, (mode & 07777) | 0x8000, u, g, ino, 0); }
int lx_mkdir(struct lx* l, uint32_t d, const char* n, uint32_t mode, uint32_t u, uint32_t g, uint32_t* ino) { return neu_anlegen(l, d, n, (mode & 07777) | 0x4000, u, g, ino, 1); }
/* Sonderdatei ohne Inhalt (FIFO 0x1000, Socket 0xC000): Typ-Bits aus mode */
int lx_knoten(struct lx* l, uint32_t d, const char* n, uint32_t mode, uint32_t u, uint32_t g, uint32_t* ino) { return neu_anlegen(l, d, n, mode & 0xFFFF, u, g, ino, 0); }
int lx_symlink(struct lx* l, uint32_t d, const char* n, const char* ziel, uint32_t u, uint32_t g, uint32_t* ino_aus) {
    uint32_t tl = (uint32_t)strlen(ziel); if (tl >= BS) return -E_NAMETOOLONG;
    uint32_t ino; int r = neu_anlegen(l, d, n, 0xA000 | 0777, u, g, &ino, 0); if (r) return r;
    struct lx_ino in; ino_lesen(l, ino, &in);
    if (tl < 60) { memcpy(in.b, ziel, tl + 1); in.size = tl; ino_schreiben(l, ino, &in); }
    else { ino_schreiben(l, ino, &in); int64_t w = lx_schreiben(l, ino, 0, ziel, tl); if (w != (int64_t)tl) { lx_unlink(l, d, n); return -E_NOSPC; } }
    if (ino_aus) *ino_aus = ino;
    return 0;
}
int lx_link(struct lx* l, uint32_t d, const char* n, uint32_t ino) {
    struct lx_ino in; int r = ino_lesen(l, ino, &in); if (r) return r;
    if ((in.mode & 0xF000) == 0x4000) return -1;   /* EPERM */
    if (in.links >= 65000) return -E_MLINK;
    uint32_t x; if (dir_suchen(l, d, n, &x, 0) == 0) return -E_EXIST;
    r = dir_add(l, d, n, ino, in.mode); if (r) return r;
    in.links++; in.ctime = jetzt(); return ino_schreiben(l, ino, &in);
}
static void link_abbauen(struct lx* l, uint32_t ino) {
    struct lx_ino in; if (ino_lesen(l, ino, &in)) return;
    if (in.links) in.links--;
    in.ctime = jetzt(); ino_schreiben(l, ino, &in);
    if (in.links == 0 && !offen_zahl(l, ino)) inode_freigeben(l, ino);
}
int lx_unlink(struct lx* l, uint32_t d, const char* n) {
    uint32_t ino; int r = dir_suchen(l, d, n, &ino, 0); if (r) return r;
    struct lx_ino in; r = ino_lesen(l, ino, &in); if (r) return r;
    if ((in.mode & 0xF000) == 0x4000) return -E_ISDIR;
    r = dir_entfernen(l, d, n, &ino); if (r) return r;
    link_abbauen(l, ino);
    return 0;
}
int lx_rmdir(struct lx* l, uint32_t d, const char* n) {
    if (!strcmp(n, ".") || !strcmp(n, "..")) return -E_INVAL;
    uint32_t ino; int r = dir_suchen(l, d, n, &ino, 0); if (r) return r;
    struct lx_ino in; r = ino_lesen(l, ino, &in); if (r) return r;
    if ((in.mode & 0xF000) != 0x4000) return -E_NOTDIR;
    if (!dir_leer(l, ino)) return -E_NOTEMPTY;
    r = dir_entfernen(l, d, n, &ino); if (r) return r;
    struct lx_ino pi; if (ino_lesen(l, d, &pi) == 0 && pi.links > 2) { pi.links--; ino_schreiben(l, d, &pi); }
    in.links = 0; ino_schreiben(l, ino, &in);
    if (!offen_zahl(l, ino)) inode_freigeben(l, ino);
    return 0;
}
/* Ordnerinhalt rekursiv loeschen (der Ordner selbst bleibt). Fuer /tmp beim ersten Einhaengen nach dem Start:
 * unter Linux ist /tmp nach jedem Neustart leer (tmpfs); alte Sperrdateien (/tmp/.X0-lock) blockieren sonst Xwayland. */
int lx_ordner_leeren(struct lx* l, uint32_t dino, int tiefe) {
    if (tiefe > 24) return -E_INVAL;
    char* name = kmalloc(264); if (!name) return -E_NOMEM;
    int n = 0;
    for (int runde = 0; runde < 8192; runde++) {
        uint64_t pos = 0; uint32_t ino; uint8_t typ; int r, gefunden = 0;
        while ((r = lx_verz_lesen(l, dino, &pos, name, &ino, &typ)) == 1) {
            if (!strcmp(name, ".") || !strcmp(name, "..")) continue;
            gefunden = 1; break;
        }
        if (!gefunden) break;
        if (typ == 4) { lx_ordner_leeren(l, ino, tiefe + 1); r = lx_rmdir(l, dino, name); }
        else r = lx_unlink(l, dino, name);
        if (r) break;   /* nicht loeschbar: aufhoeren statt endlos zu suchen */
        n++;
    }
    kfree(name);
    return n;
}
int lx_rename(struct lx* l, uint32_t od, const char* on, uint32_t nd, const char* nn) {
    uint32_t src; uint8_t st; int r = dir_suchen(l, od, on, &src, &st); if (r) return r;
    struct lx_ino si; r = ino_lesen(l, src, &si); if (r) return r;
    int sdir = (si.mode & 0xF000) == 0x4000;
    uint32_t dst; r = dir_suchen(l, nd, nn, &dst, 0);
    if (r == 0) {
        if (dst == src) return 0;
        struct lx_ino di; ino_lesen(l, dst, &di);
        int ddir = (di.mode & 0xF000) == 0x4000;
        if (sdir && !ddir) return -E_NOTDIR;
        if (!sdir && ddir) return -E_ISDIR;
        if (ddir && !dir_leer(l, dst)) return -E_NOTEMPTY;
        uint32_t tmp; dir_entfernen(l, nd, nn, &tmp);
        if (ddir) { struct lx_ino pi; if (ino_lesen(l, nd, &pi) == 0 && pi.links > 2) { pi.links--; ino_schreiben(l, nd, &pi); } di.links = 0; ino_schreiben(l, dst, &di); if (!offen_zahl(l, dst)) inode_freigeben(l, dst); }
        else link_abbauen(l, dst);
    } else if (r != -E_NOENT) return r;
    if (sdir && od != nd) {   /* nicht in den eigenen Unterbaum verschieben */
        uint32_t c = nd; for (int i = 0; i < 64 && c != LX_ROOT; i++) { if (c == src) return -E_INVAL; uint32_t up; if (dir_suchen(l, c, "..", &up, 0)) break; if (up == c) break; c = up; }
    }
    r = dir_add(l, nd, nn, src, si.mode); if (r) return r;
    uint32_t tmp; r = dir_entfernen(l, od, on, &tmp); if (r) return r;
    if (sdir && od != nd) {
        /* ".." im verschobenen Ordner umsetzen, Linkzaehler der Eltern */
        struct lx_ino di; ino_lesen(l, src, &di); int fe; uint32_t pb = bmap(l, &di, src, 0, 0, 0, &fe);
        if (pb) { uint8_t* p = blk(l, pb); uint32_t o = rd16(p + 4); if (o + 12 <= BS && p[o + 6] == 2) { wr32(p + o, nd); blk_dirty(l, pb); } }
        struct lx_ino a; if (ino_lesen(l, od, &a) == 0 && a.links > 2) { a.links--; ino_schreiben(l, od, &a); }
        struct lx_ino b; if (ino_lesen(l, nd, &b) == 0) { b.links++; ino_schreiben(l, nd, &b); }
    }
    si.ctime = jetzt(); ino_lesen(l, src, &si); si.ctime = jetzt(); ino_schreiben(l, src, &si);
    return 0;
}
int lx_chmod(struct lx* l, uint32_t ino, uint32_t mode) { struct lx_ino in; int r = ino_lesen(l, ino, &in); if (r) return r; in.mode = (in.mode & 0xF000) | (mode & 07777); in.ctime = jetzt(); return ino_schreiben(l, ino, &in); }
int lx_chown(struct lx* l, uint32_t ino, int64_t u, int64_t g) { struct lx_ino in; int r = ino_lesen(l, ino, &in); if (r) return r; if (u >= 0) in.uid = (uint32_t)u; if (g >= 0) in.gid = (uint32_t)g; in.ctime = jetzt(); return ino_schreiben(l, ino, &in); }
int lx_zeiten(struct lx* l, uint32_t ino, int64_t a, int64_t m) { struct lx_ino in; int r = ino_lesen(l, ino, &in); if (r) return r; if (a >= 0) in.atime = (uint32_t)a; if (m >= 0) in.mtime = (uint32_t)m; in.ctime = jetzt(); return ino_schreiben(l, ino, &in); }
int lx_statfs(struct lx* l, uint64_t* b, uint64_t* f, uint64_t* i, uint64_t* fi) { lx_wachsen(l, 2); *b = l->blocks; *f = l->free_blocks; *i = l->inodes; *fi = l->free_inodes; return 0; }

/* ───── Einbinden ───── */
struct lx* lx_mount(const char* basis) {
    struct lx* l = kmalloc(sizeof *l); if (!l) return 0;
    memset(l, 0, sizeof *l);
    int n = 0; while (basis[n] && n < 190) { l->basis[n] = basis[n]; n++; }
    char p0[220]; chunk_pfad(l, 0, p0);
    if (!vfs_exists(p0)) { kfree(l); return 0; }
    uint8_t sb[1024]; dev_lesen(l, 1024, sb, 1024);
    if (rd16(sb + 56) != 0xEF53) { kfree(l); return 0; }
    uint32_t lbs = rd32(sb + 24);
    if (lbs != 2 || rd32(sb + 76) != 1) { kfree(l); return 0; }               /* nur 4-KB-Bloecke, Revision 1 */
    uint32_t inc = rd32(sb + 96), ro = rd32(sb + 100);
    if ((inc & ~0x2u) != 0 || (ro & ~0x23u) != 0) { kfree(l); return 0; }      /* nur filetype; sparse_super, large_file, dir_nlink */
    l->blocks = rd32(sb + 4); l->inodes = rd32(sb); l->bpg = rd32(sb + 32); l->ipg = rd32(sb + 40); l->first_data = rd32(sb + 20);
    l->isize = rd16(sb + 88); l->first_ino = rd32(sb + 84); l->free_blocks = rd32(sb + 12); l->free_inodes = rd32(sb + 16);
    l->filetype = (inc & 2) != 0;
    if (!l->bpg || !l->ipg || l->isize < 128 || l->isize > BS) { kfree(l); return 0; }
    l->ngroups = (l->blocks - l->first_data + l->bpg - 1) / l->bpg;
    l->gdt_block = l->first_data + 1; l->gdt_blocks = (l->ngroups * 32 + BS - 1) / BS;
    l->gdt = kmalloc((uint64_t)l->gdt_blocks * BS);
    l->cdata = kmalloc((uint64_t)NCACHE * BS);
    if (!l->gdt || !l->cdata) { if (l->gdt) kfree(l->gdt); if (l->cdata) kfree(l->cdata); kfree(l); return 0; }
    dev_lesen(l, (uint64_t)l->gdt_block * BS, l->gdt, l->gdt_blocks * BS);
    return l;
}
void lx_umount(struct lx* l) {
    if (!l) return;
    lx_sync(l);
    for (int i = 0; i < 3; i++) if (l->ch[i].h > 0) vfs_close(l->ch[i].h);
    kfree(l->gdt); kfree(l->cdata); kfree(l);
}
