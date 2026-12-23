/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * ext2 / ext3 / ext4 (Linux), nur lesend (Dez 2026). Eigene Umsetzung nach der oeffentlichen Beschreibung des Datentraegerformats
 * (Superblock, Gruppenbeschreibungen, Inodes, Extents bzw. Blockkarte, Verzeichniseintraege). Kein Fremdcode.
 *
 * Unterstuetzt: Blockgroessen 1 KB .. 64 KB, 32/64-Bit-Gruppenbeschreibungen, flex_bg, Extents und die alte Blockkarte (ext2/3),
 * grosse Dateien (64-Bit-Groesse), Verzeichnisse mit Hash-Baum (linear gelesen), Datei-Typ-Feld.
 * Nicht unterstuetzt (Einhaengen wird abgelehnt): Kompression, Journal-Geraet, meta_bg, Inline-Daten, Verschluesselung, Casefold.
 * Ein ungeklaerter Journalzustand (Linux wurde nicht sauber beendet) wird ignoriert: es wird nur gelesen, was auf der Platte steht.
 * Symbolische Links werden nicht verfolgt (sie erscheinen als kleine Datei mit dem Ziel als Inhalt).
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

#define EXT_MAGIC 0xEF53
#define INK_COMPRESS   0x0001
#define INK_JOURNALDEV 0x0008
#define INK_METABG     0x0010
#define INK_EXTENTS    0x0040
#define INK_64BIT      0x0080
#define INK_INLINEDATA 0x8000
#define INK_ENCRYPT    0x10000
#define INK_CASEFOLD   0x20000

#define IF_EXTENTS 0x80000u
#define IF_INLINE  0x10000000u
#define IF_ENCRYPT 0x800u

struct ext_vol {
    struct rofs_vol basis;
    int drive;
    uint64_t lba;           /* Partitionsanfang in 512-Byte-Sektoren */
    uint32_t bs;            /* Blockgroesse */
    uint32_t bs_sek;        /* Sektoren je Block */
    uint64_t blocks;
    uint64_t freie_blocks;
    uint32_t inodes_je_gruppe;
    uint32_t inode_groesse;
    uint32_t gdt_groesse;   /* Bytes je Gruppenbeschreibung */
    uint32_t first_data_block;
    uint32_t gruppen;
    int      extents;       /* Dateisystem kennt Extents (einzelne Inodes entscheiden per Flag) */
    char     name[17];
    uint8_t* blk;           /* Arbeitspuffer: ein Block */
    uint8_t* blk2;          /* zweiter Arbeitspuffer (Verzeichnisse / Index) */
    uint8_t* gdt_blk;       /* zwischengespeicherter Block der Gruppenbeschreibungen */
    uint64_t gdt_blk_nr;
    uint8_t* ind;           /* zwischengespeicherter Indirektblock (Blockkarte) */
    uint64_t ind_nr;
    /* letzte Zuordnung (Extent): logische Bloecke [e_l0, e_l0+e_len) liegen ab e_phys */
    uint64_t e_ino; uint64_t e_l0; uint32_t e_len; uint64_t e_phys; int e_gueltig;
};

struct ext_inode {
    uint16_t mode;
    uint64_t size;
    uint32_t mtime;
    uint32_t flags;
    uint8_t  blockfeld[60];
};

static uint16_t r16(const uint8_t* p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static uint32_t r32(const uint8_t* p) { return (uint32_t)(p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24)); }

/* Block (physisch) lesen. 0 = ok */
static int block_lesen(struct ext_vol* v, uint64_t nr, void* buf) {
    if (nr >= v->blocks) return -1;
    return blk_lesen(v->drive, v->lba + nr * v->bs_sek, v->bs_sek, buf);
}
/* zusammenhaengende Bloecke direkt in den Zielpuffer */
static int bloecke_lesen(struct ext_vol* v, uint64_t nr, uint32_t anzahl, uint8_t* buf) {
    if (nr + anzahl > v->blocks) return -1;
    uint32_t max = 128 / (v->bs_sek ? v->bs_sek : 1); if (!max) max = 1;
    while (anzahl) {
        uint32_t n = anzahl < max ? anzahl : max;
        if (blk_lesen(v->drive, v->lba + nr * v->bs_sek, n * v->bs_sek, buf)) return -1;
        nr += n; anzahl -= n; buf += (uint64_t)n * v->bs;
    }
    return 0;
}

static int inode_lesen(struct ext_vol* v, uint64_t nr, struct ext_inode* out) {
    if (nr == 0 || nr > 0xFFFFFFFFull) return -1;
    uint32_t grp = (uint32_t)((nr - 1) / v->inodes_je_gruppe), idx = (uint32_t)((nr - 1) % v->inodes_je_gruppe);
    if (grp >= v->gruppen) return -1;
    /* Gruppenbeschreibung */
    uint64_t gdt_pos = (uint64_t)grp * v->gdt_groesse;
    uint64_t gblk = (uint64_t)v->first_data_block + 1 + gdt_pos / v->bs;
    if (v->gdt_blk_nr != gblk) {
        if (block_lesen(v, gblk, v->gdt_blk)) return -1;
        v->gdt_blk_nr = gblk;
    }
    const uint8_t* g = v->gdt_blk + (gdt_pos % v->bs);
    uint64_t tabelle = r32(g + 8);
    if (v->gdt_groesse >= 64) tabelle |= (uint64_t)r32(g + 0x28) << 32;
    uint64_t byte_pos = idx * (uint64_t)v->inode_groesse;
    uint64_t blk = tabelle + byte_pos / v->bs;
    if (block_lesen(v, blk, v->blk2)) return -1;
    const uint8_t* ip = v->blk2 + (byte_pos % v->bs);
    out->mode = r16(ip);
    out->size = r32(ip + 4);
    if ((out->mode & 0xF000) == 0x8000) out->size |= (uint64_t)r32(ip + 108) << 32;   /* i_size_high nur bei Dateien */
    out->mtime = r32(ip + 16);
    out->flags = r32(ip + 32);
    memcpy(out->blockfeld, ip + 40, 60);
    return 0;
}

/* Extent-Baum: logischen Block abbilden. Rueckgabe 1 = gefunden (phys, *laenge = Bloecke ab diesem), 0 = Loch, -1 Fehler */
static int extent_abbilden(struct ext_vol* v, struct ext_inode* in, uint64_t lblk, uint64_t* phys, uint32_t* laenge) {
    const uint8_t* knoten = in->blockfeld;
    uint8_t* puf = v->blk2;   /* Arbeitspuffer fuer innere Knoten */
    uint32_t ebene_max = 6;
    for (;;) {
        if (r16(knoten) != 0xF30A) return -1;
        uint16_t eintraege = r16(knoten + 2), tiefe = r16(knoten + 6);
        if (ebene_max-- == 0) return -1;
        if (tiefe == 0) {
            for (uint32_t i = 0; i < eintraege; i++) {
                const uint8_t* e = knoten + 12 + 12 * i;
                uint32_t l0 = r32(e); uint32_t len = r16(e + 4); int uninit = len > 32768; if (uninit) len -= 32768;
                if (lblk >= l0 && lblk < (uint64_t)l0 + len) {
                    if (uninit) return 0;   /* zugeteilt, aber nie beschrieben: liest sich wie Nullen */
                    *phys = ((uint64_t)r16(e + 6) << 32 | r32(e + 8)) + (lblk - l0);
                    *laenge = (uint32_t)(l0 + len - lblk);
                    return 1;
                }
                if (l0 > lblk) break;
            }
            return 0;
        }
        /* innerer Knoten: letzten Eintrag mit ei_block <= lblk */
        const uint8_t* wahl = 0;
        for (uint32_t i = 0; i < eintraege; i++) {
            const uint8_t* e = knoten + 12 + 12 * i;
            if (r32(e) <= lblk) wahl = e; else break;
        }
        if (!wahl) return 0;
        uint64_t kind = r32(wahl + 4) | ((uint64_t)r16(wahl + 8) << 32);
        /* die Knoten-Puffer nicht uebereinander legen: der Wurzelknoten liegt in 'in', danach immer v->blk2 */
        if (block_lesen(v, kind, puf)) return -1;
        knoten = puf;
    }
}

/* Blockkarte (ext2/ext3): logischer Block -> physischer Block; 0 = Loch */
static uint64_t ind_lesen(struct ext_vol* v, uint64_t blk, uint32_t i) {
    if (!blk) return 0;
    if (v->ind_nr != blk) { if (block_lesen(v, blk, v->ind)) return 0; v->ind_nr = blk; }
    return r32(v->ind + 4 * i);
}
static uint64_t blockkarte(struct ext_vol* v, struct ext_inode* in, uint64_t l) {
    uint32_t pro = v->bs / 4;
    if (l < 12) return r32(in->blockfeld + 4 * l);
    l -= 12;
    if (l < pro) return ind_lesen(v, r32(in->blockfeld + 48), (uint32_t)l);
    l -= pro;
    if (l < (uint64_t)pro * pro) {
        uint64_t b1 = ind_lesen(v, r32(in->blockfeld + 52), (uint32_t)(l / pro));
        return ind_lesen(v, b1, (uint32_t)(l % pro));
    }
    l -= (uint64_t)pro * pro;
    uint64_t b1 = ind_lesen(v, r32(in->blockfeld + 56), (uint32_t)(l / ((uint64_t)pro * pro)));
    uint64_t b2 = ind_lesen(v, b1, (uint32_t)((l / pro) % pro));
    return ind_lesen(v, b2, (uint32_t)(l % pro));
}

/* Inhalt lesen (Datei oder Ordner) */
static int inode_daten_lesen(struct ext_vol* v, uint64_t nr, struct ext_inode* in, uint64_t pos, void* buf, uint32_t n) {
    if (pos >= in->size) return 0;
    if (pos + n > in->size) n = (uint32_t)(in->size - pos);
    if (in->flags & (IF_INLINE | IF_ENCRYPT)) return -1;
    uint8_t* ziel = (uint8_t*)buf; uint32_t fertig = 0;
    int extent = (in->flags & IF_EXTENTS) != 0;
    uint8_t* tmp = v->blk;
    while (fertig < n) {
        uint64_t l = (pos + fertig) / v->bs; uint32_t off = (uint32_t)((pos + fertig) % v->bs);
        uint64_t phys = 0; uint32_t lauf = 1; int r;
        if (extent) {
            if (v->e_gueltig && v->e_ino == nr && l >= v->e_l0 && l < v->e_l0 + v->e_len) { phys = v->e_phys + (l - v->e_l0); lauf = (uint32_t)(v->e_l0 + v->e_len - l); r = 1; }
            else {
                r = extent_abbilden(v, in, l, &phys, &lauf);
                if (r == 1) { v->e_ino = nr; v->e_l0 = l; v->e_len = lauf; v->e_phys = phys; v->e_gueltig = 1; }
            }
            if (r < 0) return fertig ? (int)fertig : -1;
        } else {
            phys = blockkarte(v, in, l); r = phys ? 1 : 0;
        }
        if (r == 0) {   /* Loch: Nullen bis zum Blockende */
            uint32_t m = v->bs - off; if (m > n - fertig) m = n - fertig;
            memset(ziel + fertig, 0, m); fertig += m; continue;
        }
        if (off == 0 && n - fertig >= v->bs) {
            uint32_t ganze = (n - fertig) / v->bs;
            if (extent && ganze > lauf) ganze = lauf;
            if (!extent) ganze = 1;
            if (bloecke_lesen(v, phys, ganze, ziel + fertig)) return fertig ? (int)fertig : -1;
            fertig += ganze * v->bs;
        } else {
            if (block_lesen(v, phys, tmp)) return fertig ? (int)fertig : -1;
            uint32_t m = v->bs - off; if (m > n - fertig) m = n - fertig;
            memcpy(ziel + fertig, tmp + off, m); fertig += m;
        }
    }
    return (int)fertig;
}

/* UTF-8 -> Latin-1 (Zeichen ab 256 = '_') */
static void name_umsetzen(const uint8_t* s, uint32_t len, char* out, int max) {
    int n = 0;
    for (uint32_t i = 0; i < len && n < max - 1;) {
        uint32_t c = s[i];
        if (c < 0x80) { i++; }
        else if ((c & 0xE0) == 0xC0 && i + 1 < len) { c = ((c & 0x1F) << 6) | (s[i + 1] & 0x3F); i += 2; }
        else if ((c & 0xF0) == 0xE0 && i + 2 < len) { c = ((c & 0x0F) << 12) | ((s[i + 1] & 0x3F) << 6) | (s[i + 2] & 0x3F); i += 3; }
        else if ((c & 0xF8) == 0xF0 && i + 3 < len) { c = 0x10000; i += 4; }
        else { c = '_'; i++; }
        out[n++] = c < 256 ? (char)c : '_';
    }
    out[n] = 0;
}

static void obj_fuellen(struct rofs_obj* o, uint64_t nr, const struct ext_inode* in) {
    o->id = nr; o->unix_zeit = in->mtime;
    o->ist_ordner = (in->mode & 0xF000) == 0x4000;
    o->size = o->ist_ordner ? 0 : in->size;
    o->attr = o->ist_ordner ? 0x10 : 0;
    if (!(in->mode & 0222)) o->attr |= 0x01;   /* keine Schreibrechte: schreibgeschuetzt */
}

#define V(x) ((struct ext_vol*)(x))

static int ext_naechster(struct rofs_vol* rv, const struct rofs_obj* ordner, uint32_t* zustand, char* name, int max, struct rofs_obj* o) {
    struct ext_vol* v = V(rv);
    struct ext_inode dir;
    if (inode_lesen(v, ordner->id, &dir) || (dir.mode & 0xF000) != 0x4000) return -1;
    static uint8_t dpuf[65536];
    for (;;) {
        uint64_t pos = *zustand;
        if (pos >= dir.size) return -1;
        uint32_t blk_off = (uint32_t)(pos % v->bs);
        uint32_t blk_start = (uint32_t)(pos - blk_off);
        if (inode_daten_lesen(v, ordner->id, &dir, blk_start, dpuf, v->bs) != (int)v->bs) return -1;
        /* in diesem Block ab blk_off die naechsten Eintraege */
        while (blk_off + 8 <= v->bs) {
            const uint8_t* e = dpuf + blk_off;
            uint32_t ino = r32(e); uint32_t rec = r16(e + 4); uint32_t nl = e[6];
            if (rec < 8 || (rec & 3) || blk_off + rec > v->bs) { *zustand = blk_start + v->bs; goto naechster_block; }
            blk_off += rec;
            *zustand = blk_start + blk_off;
            if (!ino || nl == 0 || 8 + nl > rec) continue;
            if ((nl == 1 && e[8] == '.') || (nl == 2 && e[8] == '.' && e[9] == '.')) continue;
            struct ext_inode in;
            if (inode_lesen(v, ino, &in)) continue;
            name_umsetzen(e + 8, nl, name, max);
            obj_fuellen(o, ino, &in);
            return 0;
        }
        *zustand = blk_start + v->bs;
naechster_block:;
    }
}

static int ext_suchen(struct rofs_vol* rv, const char* pfad, struct rofs_obj* o) {
    struct ext_vol* v = V(rv);
    struct ext_inode in;
    if (inode_lesen(v, 2, &in)) return -1;
    obj_fuellen(o, 2, &in);
    const char* p = pfad;
    while (*p) {
        while (*p == '\\' || *p == '/') p++;
        if (!*p) break;
        char teil[256]; int l = 0;
        while (*p && *p != '\\' && *p != '/' && l < 255) teil[l++] = *p++;
        teil[l] = 0;
        if (!o->ist_ordner) return -1;
        uint32_t z = 0; char nm[256]; struct rofs_obj k, treffer; int gefunden = 0;
        while (ext_naechster(rv, o, &z, nm, sizeof nm, &k) == 0) {
            if (!strcmp(nm, teil)) { treffer = k; gefunden = 1; break; }
            if (!gefunden && rofs_namen_gleich(nm, teil)) { treffer = k; gefunden = 2; }
        }
        if (!gefunden) return -1;
        *o = treffer;
    }
    return 0;
}

static int ext_lesen(struct rofs_vol* rv, const struct rofs_obj* o, uint64_t pos, void* buf, uint32_t n) {
    struct ext_vol* v = V(rv);
    struct ext_inode in;
    if (inode_lesen(v, o->id, &in)) return -1;
    if ((in.mode & 0xF000) == 0xA000 && in.size < 60 && !(in.flags & IF_EXTENTS)) {   /* kurzer symbolischer Link: Ziel steht im Inode */
        if (pos >= in.size) return 0;
        if (pos + n > in.size) n = (uint32_t)(in.size - pos);
        memcpy(buf, in.blockfeld + pos, n);
        return (int)n;
    }
    return inode_daten_lesen(v, o->id, &in, pos, buf, n);
}

static int ext_platz(struct rofs_vol* rv, uint64_t* gesamt, uint64_t* frei) {
    struct ext_vol* v = V(rv);
    *gesamt = v->blocks * v->bs; *frei = v->freie_blocks * v->bs;
    return 0;
}
static int ext_bezeichnung(struct rofs_vol* rv, char* out, int max) {
    struct ext_vol* v = V(rv);
    int i = 0; for (; v->name[i] && i < max - 1; i++) out[i] = v->name[i];
    out[i] = 0; return 0;
}
static uint32_t ext_cluster_bytes(struct rofs_vol* rv) { return V(rv)->bs; }
static void ext_freigeben(struct rofs_vol* rv) {
    struct ext_vol* v = V(rv);
    ro_free(v->blk); ro_free(v->blk2); ro_free(v->gdt_blk); ro_free(v->ind); ro_free(v);
}

static const struct rofs_ops ext_ops = { "ext2/3/4", ext_suchen, ext_lesen, ext_naechster, ext_platz, ext_bezeichnung, ext_cluster_bytes, ext_freigeben };

int ext_ro_mounten(int drive, uint64_t lba, struct rofs_vol** out) {
    uint8_t sb[1024];
    {
        uint8_t zwei[1024];
        if (blk_lesen(drive, lba + 2, 2, zwei)) return -1;
        memcpy(sb, zwei, 1024);
    }
    if (r16(sb + 56) != EXT_MAGIC) return -1;
    uint32_t log = r32(sb + 24);
    if (log > 6) return -1;
    uint32_t inkomp = r32(sb + 96);
    if (inkomp & (INK_COMPRESS | INK_JOURNALDEV | INK_METABG | INK_INLINEDATA | INK_ENCRYPT | INK_CASEFOLD)) return -1;
    struct ext_vol* v = (struct ext_vol*)ro_alloc(sizeof *v);
    if (!v) return -1;
    v->basis.ops = &ext_ops;
    v->drive = drive; v->lba = lba;
    v->bs = 1024u << log; v->bs_sek = v->bs / 512;
    v->blocks = r32(sb + 4);
    v->freie_blocks = r32(sb + 12);
    v->gdt_groesse = 32;
    if (inkomp & INK_64BIT) {
        uint32_t ds = r16(sb + 254);
        if (ds < 64 || ds > 1024 || (ds & (ds - 1))) { ro_free(v); return -1; }
        v->gdt_groesse = ds;
        v->blocks |= (uint64_t)r32(sb + 336) << 32;
        v->freie_blocks |= (uint64_t)r32(sb + 344) << 32;
    }
    v->first_data_block = r32(sb + 20);
    uint32_t bpg = r32(sb + 32);
    v->inodes_je_gruppe = r32(sb + 40);
    uint32_t rev = r32(sb + 76);
    v->inode_groesse = rev >= 1 ? r16(sb + 88) : 128;
    v->extents = (inkomp & INK_EXTENTS) != 0;
    if (!bpg || !v->inodes_je_gruppe || v->inode_groesse < 128 || v->inode_groesse > v->bs || !v->blocks) { ro_free(v); return -1; }
    v->gruppen = (uint32_t)((v->blocks - v->first_data_block + bpg - 1) / bpg);
    for (int i = 0; i < 16 && sb[120 + i]; i++) v->name[i] = (char)sb[120 + i];
    v->blk = (uint8_t*)ro_alloc(v->bs); v->blk2 = (uint8_t*)ro_alloc(v->bs);
    v->gdt_blk = (uint8_t*)ro_alloc(v->bs); v->ind = (uint8_t*)ro_alloc(v->bs);
    v->gdt_blk_nr = ~0ull; v->ind_nr = ~0ull;
    if (!v->blk || !v->blk2 || !v->gdt_blk || !v->ind) { ext_freigeben(&v->basis); return -1; }
    struct ext_inode wurzel;
    if (inode_lesen(v, 2, &wurzel) || (wurzel.mode & 0xF000) != 0x4000) { ext_freigeben(&v->basis); return -1; }
    *out = &v->basis;
    return 0;
}
