/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef VMPC_FS_H
#define VMPC_FS_H
/*
 * vmpc_fs.h - Dateisysteme fuer die UEFI-Firmware der VM: Partitionstabellen (GPT/MBR), FAT12/16/32, ISO 9660 und El Torito.
 * Alles liest ueber die Laufwerks-Rueckrufe des virtuellen PCs (512-Byte-Sektoren, CD: 4 Sektoren je 2048-Byte-Block).
 */

typedef struct {
    int      lw;                 /* Laufwerk im PC (2 = C:, 5 = CD) */
    uint32_t bs;                 /* Blockgroesse: 512 oder 2048 */
    uint64_t start;              /* erster Block des Bereichs (in Bloecken von bs) */
    uint64_t n;                  /* Zahl der Bloecke im Bereich */
} vm_vol;

static int vm_vol_lesen(vm_pc* pc, const vm_vol* v, uint64_t byteoff, void* ziel, uint32_t len) {
    /* liest len Bytes ab Byte-Offset im Bereich; arbeitet in 512-Byte-Sektoren des Laufwerks */
    uint8_t* z = (uint8_t*)ziel;
    uint64_t abs = v->start * v->bs + byteoff;
    uint64_t ende = abs + len;
    if (byteoff + len > v->n * v->bs) return 0;
    static uint8_t tmp[512 * 64];
    while (abs < ende) {
        uint64_t sek = abs / 512; uint32_t o = (uint32_t)(abs % 512);
        uint32_t m = (uint32_t)(ende - abs);
        uint32_t ns = (o + m + 511) / 512; if (ns > 64) ns = 64;
        if (sek + ns > 0xFFFFFFFFull) return 0;
        if (o == 0 && m >= ns * 512u && ns * 512u <= m) {                     /* ganze Sektoren direkt ins Ziel */
            uint32_t g = m / 512; if (g > 64) g = 64;
            if (!pc->disk_lesen(pc->host, v->lw, (uint32_t)sek, g, z)) return 0;
            z += g * 512u; abs += g * 512u; continue;
        }
        if (!pc->disk_lesen(pc->host, v->lw, (uint32_t)sek, ns, tmp)) return 0;
        uint32_t k = ns * 512u - o; if (k > m) k = m;
        for (uint32_t i = 0; i < k; i++) z[i] = tmp[o + i];
        z += k; abs += k;
    }
    return 1;
}

/* ================================================================ Partitionen */
typedef struct {
    uint64_t start, n;           /* in 512-Byte-Sektoren */
    uint8_t  typ_guid[16], id_guid[16];
    int      gpt, mbr_typ;
    int      esp;                /* EFI-Systempartition */
} vm_part;

static const uint8_t VM_GUID_ESP[16] = { 0x28,0x73,0x2a,0xc1,0x1f,0xf8,0xd2,0x11,0xba,0x4b,0x00,0xa0,0xc9,0x3e,0xc9,0x3b };

static int vm_parts_lesen(vm_pc* pc, int lw, vm_part* teile, int max) {
    uint8_t s[512];
    vm_vol whole = { lw, 512, 0, pc->lw[lw].sektoren };
    if (!pc->lw[lw].vorhanden || !vm_vol_lesen(pc, &whole, 0, s, 512) || s[510] != 0x55 || s[511] != 0xAA) return 0;
    int n = 0;
    if (s[450] == 0xEE) {                                     /* GPT */
        uint8_t h[512];
        if (!vm_vol_lesen(pc, &whole, 512, h, 512) || __builtin_memcmp(h, "EFI PART", 8)) return 0;
        uint64_t tab; __builtin_memcpy(&tab, h + 72, 8);
        uint32_t cnt, esz; __builtin_memcpy(&cnt, h + 80, 4); __builtin_memcpy(&esz, h + 84, 4);
        if (esz < 128 || esz > 512 || cnt > 256) return n;
        for (uint32_t i = 0; i < cnt && n < max; i++) {
            uint8_t e[512];
            if (!vm_vol_lesen(pc, &whole, tab * 512 + (uint64_t)i * esz, e, 128)) break;
            int leer = 1; for (int k = 0; k < 16; k++) if (e[k]) leer = 0;
            if (leer) continue;
            uint64_t a, b; __builtin_memcpy(&a, e + 32, 8); __builtin_memcpy(&b, e + 40, 8);
            vm_part* t = &teile[n++];
            t->start = a; t->n = b - a + 1; t->gpt = 1; t->mbr_typ = 0;
            __builtin_memcpy(t->typ_guid, e, 16); __builtin_memcpy(t->id_guid, e + 16, 16);
            t->esp = !__builtin_memcmp(e, VM_GUID_ESP, 16);
        }
        return n;
    }
    for (int i = 0; i < 4 && n < max; i++) {
        const uint8_t* e = s + 446 + 16 * i;
        uint32_t a, l; __builtin_memcpy(&a, e + 8, 4); __builtin_memcpy(&l, e + 12, 4);
        if (!e[4] || !l) continue;
        vm_part* t = &teile[n++];
        t->start = a; t->n = l; t->gpt = 0; t->mbr_typ = e[4]; t->esp = e[4] == 0xEF;
        for (int k = 0; k < 16; k++) { t->typ_guid[k] = 0; t->id_guid[k] = 0; }
        uint32_t sig; vm_vol_lesen(pc, &whole, 440, &sig, 4); __builtin_memcpy(t->id_guid, &sig, 4); t->id_guid[4] = (uint8_t)(i + 1);
    }
    return n;
}

/* ================================================================ FAT */
typedef struct {
    vm_vol   v;
    uint32_t bps, spc, rsv, nfat, rootent, fatsz, total, root_clus, data_start, clusters;
    int      typ;                /* 12, 16, 32 */
    uint64_t fat_off, root_off;
    char     name[12];
} vm_fat;
typedef struct {
    uint32_t clus, size; uint8_t attr; char name[260]; int ist_dir;
    uint16_t lname[130];
} vm_fat_ent;

static int vm_fat_mount(vm_pc* pc, const vm_vol* v, vm_fat* f) {
    uint8_t b[512];
    if (!vm_vol_lesen(pc, v, 0, b, 512)) return 0;
    if (b[510] != 0x55 || b[511] != 0xAA) return 0;
    f->v = *v;
    f->bps = b[11] | (b[12] << 8); f->spc = b[13]; f->rsv = b[14] | (b[15] << 8); f->nfat = b[16];
    f->rootent = b[17] | (b[18] << 8);
    uint32_t ts = b[19] | (b[20] << 8); if (!ts) __builtin_memcpy(&ts, b + 32, 4);
    f->total = ts;
    uint32_t fs = b[22] | (b[23] << 8); if (!fs) __builtin_memcpy(&fs, b + 36, 4);
    f->fatsz = fs;
    if (f->bps != 512 && f->bps != 1024 && f->bps != 2048 && f->bps != 4096) return 0;
    if (!f->spc || (f->spc & (f->spc - 1)) || !f->nfat || !fs || !ts) return 0;
    uint32_t rootsec = (f->rootent * 32 + f->bps - 1) / f->bps;
    f->data_start = f->rsv + f->nfat * fs + rootsec;
    if (f->total < f->data_start) return 0;
    f->clusters = (f->total - f->data_start) / f->spc;
    f->typ = f->clusters < 4085 ? 12 : f->clusters < 65525 ? 16 : 32;
    f->fat_off = (uint64_t)f->rsv * f->bps;
    if (f->typ == 32) { __builtin_memcpy(&f->root_clus, b + 44, 4); f->root_off = 0; }
    else { f->root_clus = 0; f->root_off = (uint64_t)(f->rsv + f->nfat * fs) * f->bps; }
    return 1;
}
static uint32_t vm_fat_next(vm_pc* pc, vm_fat* f, uint32_t c) {
    uint32_t v = 0;
    if (f->typ == 32) { if (!vm_vol_lesen(pc, &f->v, f->fat_off + (uint64_t)c * 4, &v, 4)) return 0x0FFFFFFFu; return v & 0x0FFFFFFFu; }
    if (f->typ == 16) { uint16_t w; if (!vm_vol_lesen(pc, &f->v, f->fat_off + (uint64_t)c * 2, &w, 2)) return 0xFFFF; return w; }
    uint16_t w; if (!vm_vol_lesen(pc, &f->v, f->fat_off + (uint64_t)(c + c / 2), &w, 2)) return 0xFFF;
    return (c & 1) ? (uint32_t)(w >> 4) : (uint32_t)(w & 0xFFF);
}
static int vm_fat_ende(vm_fat* f, uint32_t c) { return f->typ == 32 ? c >= 0x0FFFFFF8u : f->typ == 16 ? c >= 0xFFF8u : c >= 0xFF8u; }
static uint64_t vm_fat_clus_off(vm_fat* f, uint32_t c) { return (uint64_t)(f->data_start + (c - 2) * f->spc) * f->bps; }

/* liest Daten einer Kette ab Byte-Offset off; dir=1 und clus==0: Stammverzeichnis (FAT12/16) */
static int vm_fat_lesen(vm_pc* pc, vm_fat* f, uint32_t clus, uint32_t off, void* ziel, uint32_t len) {
    uint8_t* z = (uint8_t*)ziel;
    uint32_t cb = f->spc * f->bps;
    uint32_t c = clus;
    for (uint32_t k = off / cb; k > 0; k--) { c = vm_fat_next(pc, f, c); if (vm_fat_ende(f, c) || c < 2) return 0; }
    uint32_t o = off % cb;
    while (len) {
        uint32_t m = cb - o; if (m > len) m = len;
        /* zusammenhaengende Cluster in einem Zug lesen */
        uint32_t cnt = 1, cc = c;
        while (o == 0 && m == cb && len > m + cb - 1 + 0 && cnt < 64) {
            uint32_t nx = vm_fat_next(pc, f, cc);
            if (nx != cc + 1 || len < m + cb) break;
            cc = nx; cnt++; m += cb;
        }
        if (!vm_vol_lesen(pc, &f->v, vm_fat_clus_off(f, c) + o, z, m)) return 0;
        z += m; len -= m; o = 0;
        if (!len) break;
        c = vm_fat_next(pc, f, cc);
        if (vm_fat_ende(f, c) || c < 2) return 0;
    }
    return 1;
}
static uint32_t vm_fat_kette_laenge(vm_pc* pc, vm_fat* f, uint32_t c) {
    uint32_t n = 0; while (c >= 2 && !vm_fat_ende(f, c) && n < 0x1000000u) { n++; c = vm_fat_next(pc, f, c); } return n * f->spc * f->bps;
}
static int vm_ucs_gleich(uint16_t a, uint16_t b) { if (a >= 'a' && a <= 'z') a -= 32; if (b >= 'a' && b <= 'z') b -= 32; return a == b; }

/* naechsten Eintrag des Verzeichnisses lesen. *pos = Byte-Position im Verzeichnis. Liefert 1 = Eintrag, 0 = Ende */
static int vm_fat_dirnext(vm_pc* pc, vm_fat* f, uint32_t dclus, uint32_t* pos, vm_fat_ent* e) {
    uint16_t lfn[260]; int lfn_n = 0, lfn_ok = 0; uint8_t sum = 0;
    for (;;) {
        uint8_t r[32];
        if (dclus == 0 && f->typ != 32) {
            if (*pos >= f->rootent * 32u) return 0;
            if (!vm_vol_lesen(pc, &f->v, f->root_off + *pos, r, 32)) return 0;
        } else if (!vm_fat_lesen(pc, f, dclus, *pos, r, 32)) return 0;
        *pos += 32;
        if (r[0] == 0) return 0;
        if (r[0] == 0xE5) { lfn_ok = 0; lfn_n = 0; continue; }
        if (r[11] == 0x0F) {                                  /* LFN-Teil */
            int idx = (r[0] & 0x3F) - 1;
            if (r[0] & 0x40) { lfn_n = 0; lfn_ok = 1; sum = r[13]; for (int i = 0; i < 260; i++) lfn[i] = 0; }
            if (!lfn_ok || idx < 0 || idx >= 20) { lfn_ok = 0; continue; }
            static const int po[13] = { 1,3,5,7,9,14,16,18,20,22,24,28,30 };
            for (int k = 0; k < 13; k++) lfn[idx * 13 + k] = (uint16_t)(r[po[k]] | (r[po[k] + 1] << 8));
            if (idx + 1 > lfn_n) lfn_n = idx + 1;
            continue;
        }
        if (r[11] & 0x08) { lfn_ok = 0; continue; }           /* Datentraegername */
        e->attr = r[11]; e->ist_dir = (r[11] & 0x10) != 0;
        uint32_t hi = r[20] | (r[21] << 8), lo = r[26] | (r[27] << 8);
        e->clus = (f->typ == 32 ? (hi << 16) : 0) | lo;
        __builtin_memcpy(&e->size, r + 28, 4);
        int ok = 0;
        if (lfn_ok) {
            uint8_t s = 0; for (int i = 0; i < 11; i++) s = (uint8_t)(((s & 1) ? 0x80 : 0) + (s >> 1) + r[i]);
            if (s == sum) ok = 1;
        }
        if (ok) {
            int n = 0; for (int i = 0; i < lfn_n * 13 && lfn[i] && n < 129; i++) e->lname[n++] = lfn[i];
            e->lname[n] = 0;
        } else {
            int n = 0;
            for (int i = 0; i < 8 && r[i] != ' '; i++) { uint8_t ch = r[i]; if (i == 0 && ch == 5) ch = 0xE5; if ((r[12] & 8) && ch >= 'A' && ch <= 'Z') ch += 32; e->lname[n++] = ch; }
            if (r[8] != ' ') { e->lname[n++] = '.'; for (int i = 8; i < 11 && r[i] != ' '; i++) { uint8_t ch = r[i]; if ((r[12] & 16) && ch >= 'A' && ch <= 'Z') ch += 32; e->lname[n++] = ch; } }
            e->lname[n] = 0;
        }
        { int i = 0; for (; e->lname[i] && i < 259; i++) e->name[i] = e->lname[i] < 128 ? (char)e->lname[i] : '?'; e->name[i] = 0; }
        lfn_ok = 0; lfn_n = 0;
        if (e->lname[0] == '.' && (e->lname[1] == 0 || (e->lname[1] == '.' && e->lname[2] == 0))) { continue; }
        return 1;
    }
}
/* Pfad ("\EFI\BOOT\BOOTX64.EFI" oder mit '/') als UCS-2 aufloesen */
static int vm_fat_pfad(vm_pc* pc, vm_fat* f, const uint16_t* p, vm_fat_ent* aus) {
    uint32_t dir = f->typ == 32 ? f->root_clus : 0;
    vm_fat_ent cur; cur.clus = dir; cur.size = 0; cur.attr = 0x10; cur.ist_dir = 1; cur.name[0] = 0; cur.lname[0] = 0;
    while (*p) {
        while (*p == '\\' || *p == '/') p++;
        if (!*p) break;
        uint16_t teil[130]; int n = 0;
        while (*p && *p != '\\' && *p != '/' && n < 129) teil[n++] = *p++;
        teil[n] = 0;
        if (!cur.ist_dir) return 0;
        uint32_t pos = 0; vm_fat_ent e; int gef = 0;
        uint32_t d = cur.clus;
        if (n == 1 && teil[0] == '.') continue;
        while (vm_fat_dirnext(pc, f, d, &pos, &e)) {
            int g = 1; for (int i = 0; ; i++) { if (!vm_ucs_gleich(e.lname[i], teil[i])) { g = 0; break; } if (!e.lname[i]) break; }
            if (g) { gef = 1; break; }
        }
        if (!gef) return 0;
        cur = e;
    }
    *aus = cur;
    if (!cur.ist_dir && cur.size == 0 && cur.name[0] == 0 && 0) return 0;
    return 1;
}

/* ================================================================ ISO 9660 */
typedef struct {
    vm_vol v;
    uint32_t root_lba, root_len;
    int ok;
} vm_iso;
typedef struct { uint32_t lba, len; int ist_dir; uint16_t lname[130]; char name[130]; } vm_iso_ent;

static int vm_iso_mount(vm_pc* pc, const vm_vol* v, vm_iso* iso) {
    uint8_t s[2048];
    iso->v = *v; iso->ok = 0;
    for (int blk = 16; blk < 40; blk++) {
        if (!vm_vol_lesen(pc, v, (uint64_t)blk * 2048, s, 2048)) return 0;
        if (__builtin_memcmp(s + 1, "CD001", 5)) continue;
        if (s[0] == 255) break;
        if (s[0] == 1) {                                      /* Primaerer Datentraegerbeschreiber */
            __builtin_memcpy(&iso->root_lba, s + 156 + 2, 4); __builtin_memcpy(&iso->root_len, s + 156 + 10, 4);
            iso->ok = 1; return 1;
        }
    }
    return 0;
}
static int vm_iso_dirnext(vm_pc* pc, vm_iso* iso, uint32_t lba, uint32_t len, uint32_t* pos, vm_iso_ent* e) {
    for (;;) {
        if (*pos >= len) return 0;
        uint8_t r[256];
        uint32_t blkrest = 2048 - (*pos % 2048);
        uint8_t l1;
        if (!vm_vol_lesen(pc, &iso->v, (uint64_t)lba * 2048 + *pos, &l1, 1)) return 0;
        if (l1 == 0) { *pos += blkrest; continue; }
        if (!vm_vol_lesen(pc, &iso->v, (uint64_t)lba * 2048 + *pos, r, l1 > 255 ? 255 : l1)) return 0;
        *pos += l1;
        __builtin_memcpy(&e->lba, r + 2, 4); __builtin_memcpy(&e->len, r + 10, 4);
        e->ist_dir = (r[25] & 2) != 0;
        int nl = r[32], n = 0;
        if (nl == 1 && (r[33] == 0 || r[33] == 1)) continue;                 /* . und .. */
        int joliet = 0; (void)joliet;
        for (int i = 0; i < nl && n < 129; i++) {
            uint8_t ch = r[33 + i];
            if (ch == ';') break;
            e->lname[n++] = ch;
        }
        if (n > 0 && e->lname[n - 1] == '.') n--;
        e->lname[n] = 0;
        for (int i = 0; i <= n; i++) e->name[i] = (char)e->lname[i];
        return 1;
    }
}
static int vm_iso_pfad(vm_pc* pc, vm_iso* iso, const uint16_t* p, vm_iso_ent* aus) {
    vm_iso_ent cur; cur.lba = iso->root_lba; cur.len = iso->root_len; cur.ist_dir = 1;
    while (*p) {
        while (*p == '\\' || *p == '/') p++;
        if (!*p) break;
        uint16_t teil[130]; int n = 0;
        while (*p && *p != '\\' && *p != '/' && n < 129) teil[n++] = *p++;
        teil[n] = 0;
        if (!cur.ist_dir) return 0;
        uint32_t pos = 0; vm_iso_ent e; int gef = 0;
        while (vm_iso_dirnext(pc, iso, cur.lba, cur.len, &pos, &e)) {
            int g = 1; for (int i = 0; ; i++) { if (!vm_ucs_gleich(e.lname[i], teil[i])) { g = 0; break; } if (!e.lname[i]) break; }
            if (g) { gef = 1; break; }
        }
        if (!gef) return 0;
        cur = e;
    }
    *aus = cur; return 1;
}

/* El Torito: sucht den Eintrag fuer die Plattform (0xEF = EFI, 0 = BIOS). Liefert Start (2048-Byte-Block) und Groesse (in 512-Byte-Sektoren). */
static int vm_eltorito(vm_pc* pc, const vm_vol* v, int plattform, uint32_t* start_blk, uint32_t* sek512) {
    uint8_t s[2048];
    if (!vm_vol_lesen(pc, v, 17 * 2048, s, 2048)) return 0;
    if (s[0] != 0 || __builtin_memcmp(s + 1, "CD001", 5) || __builtin_memcmp(s + 7, "EL TORITO SPECIFICATION", 23)) return 0;
    uint32_t cat; __builtin_memcpy(&cat, s + 0x47, 4);
    uint8_t k[2048];
    if (!vm_vol_lesen(pc, v, (uint64_t)cat * 2048, k, 2048)) return 0;
    if (k[0] != 1) return 0;
    int plat = k[1];
    for (int i = 32; i + 32 <= 2048; i += 32) {
        const uint8_t* e = k + i;
        if (e[0] == 0x91 || e[0] == 0x90) { plat = e[1]; continue; }       /* Abschnittskopf */
        if (e[0] == 0x88 || e[0] == 0x00) {
            if (e[0] == 0x00 && i > 32 && e[1] == 0 && e[8] == 0 && e[9] == 0 && e[10] == 0 && e[11] == 0) { if (i > 64) break; }
            if (plat != plattform) continue;
            if (e[0] != 0x88) continue;
            uint16_t cnt; __builtin_memcpy(&cnt, e + 6, 2); uint32_t rba; __builtin_memcpy(&rba, e + 8, 4);
            *start_blk = rba; *sek512 = cnt;
            return 1;
        }
    }
    return 0;
}
#endif
