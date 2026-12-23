/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Windows-Programme: Datentraeger roh lesen/schreiben, Geraete- und Volume-Abfragen.
 *
 * Fuer Programme wie Rufus (bootfaehige USB-Sticks), Image-Schreiber und Partitionswerkzeuge. Abgebildet auf die
 * Blockgeraete-Liste des Kerns (blockdev.c) und die Laufwerksbuchstaben des VFS:
 *  - \\.\PhysicalDriveN          = Blockgeraet N (Reihenfolge wie in blockdev_get, also wie die Systemsteuerung sie zeigt)
 *  - \\?\usbstor#disk&...#w95osNNNN&0#{53f56307-...} (Datentraeger-Schnittstellenpfad aus SetupDi, Hilfs-DLL) = Blockgeraet N
 *  - \\.\X: und \\?\Volume{57393530-0000-0000-0000-0000000000XX}\ (XX = Buchstabe hex) = Partition hinter X:
 * Lesen/Schreiben wie unter Windows nur in ganzen Sektoren. Schreiben auf einen Datentraeger, von dem noch Partitionen
 * eingehaengt sind, lehnt Win95OS ab (Windows lehnt Schreiben in eingehaengte Volumes ebenso ab) - Programme haengen
 * vorher aus (FSCTL_DISMOUNT_VOLUME, DeleteVolumeMountPoint). Der Systemdatentraeger (C:) bleibt dadurch immer geschuetzt.
 * Partitionstabellen: IOCTL_DISK_GET/SET_DRIVE_LAYOUT_EX und CREATE_DISK fuer MBR und GPT (beide GPT-Kopien, CRC32).
 * Vereinfachung: nur 512-Byte-Sektoren und LBA unter 2^32 (wie ata_read_sectors), d. h. Datentraeger bis 2 TB. */
#include "windows_abi.h"
#include "blockdev.h"
#include "ata.h"
#include "vfs.h"
#include "blk_mount.h"
#include "crc32.h"
#include "heap.h"
#include "string.h"
#include "serial.h"
#include "mkfs_fat32.h"
#include "exfat.h"

#define SEKTOR 512u
static int wl(struct w_proz* w, uint64_t p, uint64_t n) { return w_uok(w, p, n); }

static int klein(char c) { return (c >= 'A' && c <= 'Z') ? c + 32 : c; }
static int beginnt_i(const char* s, const char* p) { while (*p) { if (klein(*s) != klein(*p)) return 0; s++; p++; } return 1; }

/* ───── Datentraeger und Volumes ───── */
int w_dt_anzahl(void) { return blockdev_anzahl(); }
static int dt_ata(int nr) { const struct blockdev* b = blockdev_get(nr); return b ? b->ata_drive : -1; }
static uint64_t dt_sektoren(int nr) { const struct blockdev* b = blockdev_get(nr); return b ? b->sectors : 0; }
static int dt_von_ata(int ata) { for (int i = 0; i < blockdev_anzahl(); i++) if (dt_ata(i) == ata) return i; return -1; }
/* Blockgeraet hinter Laufwerk X: (-1 = keins, z. B. Netz- oder virtuelles Laufwerk) */
int w_dt_von_buchstabe(char b) { if (!vfs_laufwerk_gemountet(b)) return -1; int a = vfs_laufwerk_ata_drive(b); return a < 0 ? -1 : dt_von_ata(a); }
/* eingehaengte Buchstaben eines Datentraegers ("DE"), Anzahl */
int w_dt_buchstaben(int nr, char* out, int max) {
    int n = 0; int a = dt_ata(nr); if (a < 0) { if (max) out[0] = 0; return 0; }
    for (char b = 'C'; b <= 'Z'; b++) if (vfs_laufwerk_gemountet(b) && vfs_laufwerk_ata_drive(b) == a && n < max - 1) out[n++] = b;
    if (max) out[n] = 0;
    return n;
}

/* Partitionstabelle lesen: MBR (4 Eintraege) oder GPT. Ergebnis als Liste {start, laenge, typ (MBR) / typ-GUID, id-GUID, name} */
struct w_part { uint64_t start, laenge; uint8_t mbr_typ, aktiv; uint8_t typ_guid[16], id_guid[16]; uint64_t attr; uint16_t name[36]; };
struct w_layout { int stil; /* 0 MBR, 1 GPT, 2 RAW */ uint32_t signatur; uint8_t disk_guid[16]; uint64_t erster, letzter; int n; struct w_part p[128]; };
static uint32_t le32(const uint8_t* p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }
static uint64_t le64(const uint8_t* p) { return le32(p) | ((uint64_t)le32(p + 4) << 32); }
static void sle32(uint8_t* p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }
static void sle64(uint8_t* p, uint64_t v) { sle32(p, (uint32_t)v); sle32(p + 4, (uint32_t)(v >> 32)); }

/* Nov 2026 - "4Kn": Tabellen stehen in ECHTEN Sektoren (GPT-Kopf in Sektor 1 = Byte 4096). w_layout rechnet
 * weiter in 512-Byte-Einheiten wie ata_read_sectors(); umgerechnet wird nur hier beim Lesen und Schreiben. */
static uint32_t dt_f(int nr) { uint32_t n = blockdev_nativ_sektor(dt_ata(nr)); return (n >= 512 && n <= 4096 && !(n % 512)) ? n / 512 : 1; }
static int layout_lesen(int nr, struct w_layout* L) {
    memset(L, 0, sizeof *L);
    int a = dt_ata(nr); if (a < 0) return -1;
    uint32_t f = dt_f(nr);
    uint8_t* s = kmalloc(SEKTOR * 34); if (!s) return -1;
    int r = -1;
    if (ata_read_sectors(a, 0, 1, s) != 0) goto ende;
    r = 0;
    if (s[510] != 0x55 || s[511] != 0xAA) { L->stil = 2; goto ende; }
    int schutz = 0; for (int i = 0; i < 4; i++) if (s[446 + i * 16 + 4] == 0xEE) schutz = 1;
    if (schutz && ata_read_sectors(a, f, 1, s) == 0 && !memcmp(s, "EFI PART", 8)
        && (le64(s + 72) != 2 || ata_read_sectors(a, 2ull * f, 32, s + SEKTOR) == 0)) {
        L->stil = 1; memcpy(L->disk_guid, s + 56, 16); L->erster = le64(s + 40) * f; L->letzter = le64(s + 48) * f + f - 1;
        uint64_t elba = le64(s + 72); uint32_t en = le32(s + 80), eg = le32(s + 84);
        if (elba != 2 || eg != 128 || en > 128) en = en > 128 ? 128 : en;   /* uebliche Lage: Eintraege ab LBA 2, je 128 Byte */
        if (elba == 2 && eg == 128) for (uint32_t i = 0; i < en; i++) {
            const uint8_t* e = s + SEKTOR + i * 128;
            int leer = 1; for (int k = 0; k < 16; k++) if (e[k]) leer = 0;
            if (leer) continue;
            struct w_part* p = &L->p[L->n++];
            memcpy(p->typ_guid, e, 16); memcpy(p->id_guid, e + 16, 16);
            p->start = le64(e + 32) * f; p->laenge = (le64(e + 40) + 1) * f - p->start; p->attr = le64(e + 48);
            memcpy(p->name, e + 56, 72);
        }
        goto ende;
    }
    L->stil = 0; L->signatur = le32(s + 440);
    for (int i = 0; i < 4; i++) {
        const uint8_t* e = s + 446 + i * 16; struct w_part* p = &L->p[L->n++];
        p->aktiv = e[0] == 0x80; p->mbr_typ = e[4]; p->start = (uint64_t)le32(e + 8) * f; p->laenge = (uint64_t)le32(e + 12) * f;
    }
ende:
    kfree(s);
    return r;
}

/* Partition hinter einem Buchstaben: Start/Laenge/Nummer (1-basiert) */
static int volume_partition(char b, int* nr, uint64_t* start, uint64_t* laenge, int* pnum) {
    *nr = w_dt_von_buchstabe(b); if (*nr < 0) return -1;
    *start = (uint64_t)vfs_laufwerk_partition_lba(b); *laenge = 0; *pnum = 1;
    struct w_layout* L = kmalloc(sizeof *L); if (!L) return 0;
    if (layout_lesen(*nr, L) == 0) for (int i = 0; i < L->n; i++) if (L->p[i].start == *start && L->p[i].laenge) { *laenge = L->p[i].laenge; *pnum = i + 1; break; }
    if (!*laenge) *laenge = dt_sektoren(*nr) - *start;   /* "Superfloppy" ohne Tabelle */
    kfree(L);
    return 0;
}

/* Partitionen ohne Laufwerksbuchstaben (leer, unformatiert oder kein FAT32) sind unter Windows trotzdem Volumes: Rufus
 * partitioniert, wartet auf das neue Volume und formatiert es erst dann. Volume-Kennung 0x80 + Datentraeger * 8 + Index
 * (0..7) in den letzten zwei Ziffern des Volume-Namens; Buchstaben-Volumes behalten ihren Buchstaben als Kennung. */
static int part_buchstabe(int nr, uint64_t start) {   /* eingehaengt? -> Buchstabe, sonst 0 */
    for (char b = 'C'; b <= 'Z'; b++) if (w_dt_von_buchstabe(b) == nr && (uint64_t)vfs_laufwerk_partition_lba(b) == start) return b;
    return 0;
}
static int roh_volume(int kennung, int* nr, uint64_t* start, uint64_t* laenge, int* pnum) {   /* 1 = vorhanden und ohne Buchstaben */
    if (kennung < 0x80 || kennung > 0xFF) return 0;
    *nr = (kennung - 0x80) / 8; int idx = (kennung - 0x80) % 8;
    if (*nr >= blockdev_anzahl()) return 0;
    struct w_layout* L = kmalloc(sizeof *L); if (!L) return 0;
    int ok = layout_lesen(*nr, L) == 0 && L->stil != 2 && idx < L->n && L->p[idx].laenge && L->p[idx].start &&
             (L->stil == 1 || L->p[idx].mbr_typ) && !part_buchstabe(*nr, L->p[idx].start);
    if (ok) { *start = L->p[idx].start; *laenge = L->p[idx].laenge; *pnum = idx + 1; }
    kfree(L); return ok;
}

/* ───── Oeffnen ───── */
/* -2 = kein Geraetename, -1 = Fehler (*err), sonst Handle-Index */
int w_geraet_oeffnen(struct w_proz* w, const char* n, uint32_t zugriff, uint32_t* err) {
    int nr = -1; char vol = 0;
    if (beginnt_i(n, "\\\\.\\PhysicalDrive")) {
        const char* z = n + 17; if (*z < '0' || *z > '9') return -2;
        nr = 0; while (*z >= '0' && *z <= '9') nr = nr * 10 + (*z++ - '0');
        if (*z) return -2;
    } else if ((n[0] == '\\' && n[1] == '\\' && (n[2] == '.' || n[2] == '?') && n[3] == '\\') && n[5] == ':' && n[6] == 0 &&
               ((n[4] >= 'A' && n[4] <= 'Z') || (n[4] >= 'a' && n[4] <= 'z'))) {
        vol = (char)(n[4] & ~0x20);
    } else if (beginnt_i(n, "\\\\?\\Volume{57393530-0000-0000-0000-0000000000")) {
        const char* z = n + 45; int v = 0;
        for (int k = 0; k < 2; k++) { char c = (char)klein(z[k]); v = v * 16 + (c >= 'a' ? c - 'a' + 10 : c - '0'); }
        if (z[2] != '}') return -2;
        vol = (char)v;
    } else if (beginnt_i(n, "\\\\?\\usb#root_hub30#")) {   /* Hub (SetupDi, Hilfs-DLL): nur Abfragen zum angeschlossenen Geraet */
        const char* z = n; while (*z && !beginnt_i(z, "#w95os")) z++;
        if (!*z) return -2;
        z += 6; int k = 0; while (*z >= '0' && *z <= '9') k = k * 10 + (*z++ - '0');
        if (k >= blockdev_anzahl() || w_dt_bus(k) != 7) { *err = 2; return -1; }
        int i = w_h_neu(w, WH_GERAET); if (i < 0) { *err = 4; return -1; }
        struct w_h* h = &w->h[i];
        h->fd = k; h->zugriff = zugriff; h->rechte = w_datei_rechte(zugriff); h->pos = 0; h->buchst = 0; h->gesperrt = 0;
        h->vol_start = 0; h->vol_len = 0; h->vol_part = -1; return i;
    } else if (beginnt_i(n, "\\\\?\\usbstor#") || beginnt_i(n, "\\\\?\\scsi#") || beginnt_i(n, "\\\\?\\ide#") || beginnt_i(n, "\\\\?\\nvme#")) {
        const char* z = n; while (*z && !beginnt_i(z, "#w95os")) z++;
        if (!*z) return -2;
        z += 6; nr = 0; while (*z >= '0' && *z <= '9') nr = nr * 10 + (*z++ - '0');
    } else return -2;
    if (vol == 'Z') vol = 'C';   /* Z: der Programme = Laufwerk C: von Win95OS */
    if ((unsigned char)vol >= 0x80) {   /* Partition ohne Buchstaben */
        uint64_t st, l; int pn;
        if (!roh_volume((unsigned char)vol, &nr, &st, &l, &pn)) { *err = 2; return -1; }
        int i = w_h_neu(w, WH_GERAET); if (i < 0) { *err = 4; return -1; }
        struct w_h* h = &w->h[i];
        h->fd = nr; h->zugriff = zugriff; h->rechte = w_datei_rechte(zugriff); h->pos = 0; h->buchst = 0; h->gesperrt = 0;
        h->vol_start = st; h->vol_len = l; h->vol_part = pn; return i;
    }
    if (vol) {
        if (vol < 'A' || vol > 'Z' || !vfs_laufwerk_gemountet(vol)) { *err = 2; return -1; }
        nr = w_dt_von_buchstabe(vol);
        if (nr < 0) { *err = 2; return -1; }
    }
    if (nr < 0 || nr >= blockdev_anzahl()) { *err = 2; return -1; }   /* ERROR_FILE_NOT_FOUND wie Windows */
    int i = w_h_neu(w, WH_GERAET); if (i < 0) { *err = 4; return -1; }
    struct w_h* h = &w->h[i];
    h->fd = nr; h->zugriff = zugriff; h->rechte = w_datei_rechte(zugriff); h->pos = 0; h->buchst = vol; h->gesperrt = 0;
    h->vol_start = 0; h->vol_len = 0; h->vol_part = 0;
    if (vol) { int pn = 1; uint64_t l = 0; volume_partition(vol, &nr, &h->vol_start, &l, &pn); h->vol_len = l; h->vol_part = pn; }
    return i;
}

/* ───── Lesen / Schreiben ───── */
/* 0 = ok, sonst Windows-Fehlercode */
uint32_t w_geraet_rw(struct w_proz* w, struct w_h* h, uint64_t puf, uint64_t n, int schreiben, uint64_t* fertig) {
    (void)w; *fertig = 0;
    if (h->vol_part < 0) return 1;   /* Hub: kein Datentraeger */
    if (!n) return 0;
    if ((h->pos % SEKTOR) || (n % SEKTOR)) return 87;   /* ERROR_INVALID_PARAMETER: nur ganze Sektoren */
    int a = dt_ata(h->fd); if (a < 0) return 21;        /* ERROR_NOT_READY */
    uint64_t lba = h->pos / SEKTOR + (h->vol_part ? h->vol_start : 0), anz = n / SEKTOR, ges = h->vol_part ? h->vol_start + h->vol_len : dt_sektoren(h->fd);
    if (lba >= ges) return schreiben ? 112 : 38;         /* hinter dem Ende: ERROR_DISK_FULL / ERROR_HANDLE_EOF */
    if (lba + anz > ges) anz = ges - lba;
    if (schreiben) {
        if (!(h->zugriff & (0x40000000u | 0x10000000u | 0x2u))) return 5;
        char b[8];
        if (!h->vol_part && w_dt_buchstaben(h->fd, b, sizeof b)) return 5;   /* noch eingehaengt (siehe oben) */
        if (h->buchst && vfs_laufwerk_gemountet(h->buchst) && !h->gesperrt) return 5;
    }
    if (lba + anz > 0xFFFFFFFFull) return 1117;          /* ERROR_IO_DEVICE: ueber 2 TB nicht ansprechbar */
    uint8_t* k = kmalloc(64 * SEKTOR); if (!k) return 8;
    uint32_t fehler = 0;
    while (anz) {
        uint32_t c = anz > 64 ? 64 : (uint32_t)anz;
        if (schreiben) { memcpy(k, (void*)(puf + *fertig), c * SEKTOR); if (ata_write_sectors(a, lba, c, k) != 0) { fehler = 1117; break; } }
        else { if (ata_read_sectors(a, lba, c, k) != 0) { fehler = 23; break; } memcpy((void*)(puf + *fertig), k, c * SEKTOR); }
        lba += c; anz -= c; *fertig += (uint64_t)c * SEKTOR;
    }
    kfree(k);
    h->pos += *fertig;
    return *fertig ? 0 : fehler;
}

/* ───── Partitionstabellen schreiben ───── */
static int mbr_schreiben(int nr, const struct w_layout* L) {
    int a = dt_ata(nr); uint8_t s[SEKTOR]; uint32_t f = dt_f(nr);
    if (ata_read_sectors(a, 0, 1, s) != 0) memset(s, 0, sizeof s);
    if (s[510] != 0x55 || s[511] != 0xAA) memset(s, 0, sizeof s);   /* kein MBR: Startcode leer */
    memset(s + 446, 0, 64);
    sle32(s + 440, L->signatur); s[444] = s[445] = 0;
    for (int i = 0; i < 4 && i < L->n; i++) {
        const struct w_part* p = &L->p[i]; uint8_t* e = s + 446 + i * 16;
        if (!p->mbr_typ || !p->laenge) continue;
        e[0] = p->aktiv ? 0x80 : 0; e[1] = 0xFE; e[2] = 0xFF; e[3] = 0xFF; e[4] = p->mbr_typ; e[5] = 0xFE; e[6] = 0xFF; e[7] = 0xFF;   /* CHS: LBA-Kennung */
        sle32(e + 8, (uint32_t)(p->start / f)); sle32(e + 12, (uint32_t)(p->laenge / f));
    }
    s[510] = 0x55; s[511] = 0xAA;
    return ata_write_sectors(a, 0, 1, s);
}
static int gpt_schreiben_aus(int nr, const struct w_layout* L) {
    int a = dt_ata(nr); uint32_t f = dt_f(nr); uint64_t ges = dt_sektoren(nr) / f;   /* ges: echte Sektoren */
    uint32_t tn = 32 / f;                                                             /* Sektoren der Eintragstabelle (16 KB) */
    if (ges < 4 + 2ull * tn) return -1;
    uint8_t* t = kmalloc(32 * SEKTOR); uint8_t* k = kmalloc(4096); uint8_t* m = kmalloc(SEKTOR);
    if (!t || !k || !m) { if (t) kfree(t); if (k) kfree(k); if (m) kfree(m); return -1; }
    memset(t, 0, 32 * SEKTOR);
    for (int i = 0; i < L->n && i < 128; i++) {
        const struct w_part* p = &L->p[i]; uint8_t* e = t + i * 128;
        int leer = 1; for (int q = 0; q < 16; q++) if (p->typ_guid[q]) leer = 0;
        if (leer || !p->laenge) continue;
        memcpy(e, p->typ_guid, 16); memcpy(e + 16, p->id_guid, 16);
        sle64(e + 32, p->start / f); sle64(e + 40, (p->start + p->laenge) / f - 1); sle64(e + 48, p->attr); memcpy(e + 56, p->name, 72);
    }
    uint32_t ecrc = crc32_berechnen(t, 32 * SEKTOR);
    uint64_t erster = 2 + tn, letzter = ges - 2 - tn;
    for (int kopie = 0; kopie < 2; kopie++) {
        memset(k, 0, 4096); memcpy(k, "EFI PART", 8); sle32(k + 8, 0x00010000); sle32(k + 12, 92);
        uint64_t eigen = kopie ? ges - 1 : 1, andere = kopie ? 1 : ges - 1, elba = kopie ? ges - 1 - tn : 2;
        sle64(k + 24, eigen); sle64(k + 32, andere); sle64(k + 40, erster); sle64(k + 48, letzter);
        memcpy(k + 56, L->disk_guid, 16); sle64(k + 72, elba); sle32(k + 80, 128); sle32(k + 84, 128); sle32(k + 88, ecrc);
        sle32(k + 16, crc32_berechnen(k, 92));
        if (ata_write_sectors(a, elba * f, 32, t) != 0 || ata_write_sectors(a, eigen * f, f, k) != 0) { kfree(t); kfree(k); kfree(m); return -1; }
    }
    /* Schutz-MBR: ein Eintrag Typ EE ueber die ganze Platte (Startcode bleibt erhalten) */
    if (ata_read_sectors(a, 0, 1, m) != 0 || m[510] != 0x55 || m[511] != 0xAA) memset(m, 0, SEKTOR);
    memset(m + 446, 0, 64);
    uint8_t* e = m + 446; e[1] = 0; e[2] = 2; e[3] = 0; e[4] = 0xEE; e[5] = 0xFF; e[6] = 0xFF; e[7] = 0xFF;
    sle32(e + 8, 1); sle32(e + 12, ges - 1 > 0xFFFFFFFFull ? 0xFFFFFFFFu : (uint32_t)(ges - 1));
    m[510] = 0x55; m[511] = 0xAA;
    int r = ata_write_sectors(a, 0, 1, m);
    kfree(t); kfree(k); kfree(m);
    return r;
}

/* ───── DeviceIoControl ───── */
static uint8_t bus_von_name(const char* n) {   /* STORAGE_BUS_TYPE */
    if (!memcmp(n, "usb", 3)) return 7; if (!memcmp(n, "nvme", 4)) return 17; if (!memcmp(n, "ahci", 4)) return 11;
    if (!memcmp(n, "ata", 3)) return 3; if (!memcmp(n, "sd", 2)) return 12; return 0;
}
int w_dt_bus(int nr) { const struct blockdev* b = blockdev_get(nr); return b ? bus_von_name(b->name) : 0; }

static void layout_ausgeben(const struct w_layout* L, uint8_t* o, uint32_t* n, uint32_t max, int* zuklein) {
    uint32_t cnt = L->stil == 0 ? 4 : (uint32_t)L->n;
    uint32_t need = 48 + cnt * 144;
    if (max < need) { *zuklein = 1; *n = 0; return; }
    memset(o, 0, need);
    sle32(o, L->stil == 2 ? 2 : (uint32_t)L->stil); sle32(o + 4, cnt);
    if (L->stil == 0) sle32(o + 8, L->signatur);
    else if (L->stil == 1) { memcpy(o + 8, L->disk_guid, 16); sle64(o + 24, L->erster * SEKTOR); sle64(o + 32, (L->letzter - L->erster + 1) * SEKTOR); sle32(o + 40, 128); }
    for (uint32_t i = 0; i < cnt; i++) {
        uint8_t* e = o + 48 + i * 144; const struct w_part* p = &L->p[i];
        sle32(e, (uint32_t)L->stil); sle64(e + 8, p->start * SEKTOR); sle64(e + 16, p->laenge * SEKTOR);
        sle32(e + 24, (p->laenge && (L->stil != 0 || p->mbr_typ)) ? i + 1 : 0);
        if (L->stil == 0) { e[32] = p->mbr_typ; e[33] = p->aktiv; e[34] = p->mbr_typ != 0; sle32(e + 36, (uint32_t)p->start); }
        else { memcpy(e + 32, p->typ_guid, 16); memcpy(e + 48, p->id_guid, 16); sle64(e + 64, p->attr); memcpy(e + 72, p->name, 72); }
    }
    *n = need;
}
static int layout_einlesen(const uint8_t* in, uint32_t n, struct w_layout* L) {
    if (n < 48) return -1;
    memset(L, 0, sizeof *L);
    L->stil = (int)le32(in); uint32_t cnt = le32(in + 4);
    if (cnt > 128 || n < 48 + cnt * 144) return -1;
    if (L->stil == 0) L->signatur = le32(in + 8);
    else if (L->stil == 1) memcpy(L->disk_guid, in + 8, 16);
    else return -1;
    for (uint32_t i = 0; i < cnt; i++) {
        const uint8_t* e = in + 48 + i * 144; struct w_part* p = &L->p[L->n++];
        p->start = le64(e + 8) / SEKTOR; p->laenge = le64(e + 16) / SEKTOR;
        if (L->stil == 0) { p->mbr_typ = e[32]; p->aktiv = e[33]; }
        else { memcpy(p->typ_guid, e + 32, 16); memcpy(p->id_guid, e + 48, 16); p->attr = le64(e + 64); memcpy(p->name, e + 72, 72); }
    }
    return 0;
}

uint64_t w_geraet_ioctl(struct w_proz* w, struct w_h* h, uint32_t code, uint64_t in, uint32_t inl, uint64_t out, uint32_t outl, uint64_t ret) {
    int nr = h->fd; uint64_t ges = dt_sektoren(nr);
    uint8_t o[640]; uint32_t n = 0; uint32_t fehler = 0; int zuklein = 0;
    const uint8_t* ip = (inl && wl(w, in, inl)) ? (const uint8_t*)in : 0;
    struct w_layout* L = 0;
    memset(o, 0, sizeof o);
    if (h->vol_part < 0) {   /* Hub-Griff: IOCTL_USB_GET_NODE_CONNECTION_INFORMATION_EX(_V2) fuer Anschluss 1 */
        extern int w_dt_usb_desc(int ata_drive, uint8_t* desc18, uint16_t* adresse, uint8_t* tempo);
        uint8_t ds[18]; uint16_t adr = 0; uint8_t tempo = 2;
        if (!ip || inl < 4 || le32(ip) != 1 || !w_dt_usb_desc(dt_ata(nr), ds, &adr, &tempo)) fehler = 87;
        else if (code == 0x00220448) {   /* USB_NODE_CONNECTION_INFORMATION_EX (gepackt, 35 Byte) */
            sle32(o, 1); memcpy(o + 4, ds, 18); o[22] = 1; o[23] = tempo; o[24] = 0; o[25] = (uint8_t)adr; o[26] = (uint8_t)(adr >> 8);
            sle32(o + 27, 0); sle32(o + 31, 1); n = 35; if (outl < 35) zuklein = 1;   /* DeviceConnected */
        } else if (code == 0x0022045C) {   /* _V2: unterstuetzte Protokolle und Flags */
            uint32_t prot = 1 | 2 | (tempo >= 3 ? 4 : 0), fl = tempo >= 3 ? (1u | 2u) : 0;
            sle32(o, 1); sle32(o + 4, 16); sle32(o + 8, prot); sle32(o + 12, fl); n = 16; if (outl < 16) zuklein = 1;
        } else fehler = 1;
        goto ende_ioctl;
    }
    switch (code) {
    case 0x00070000:   /* IOCTL_DISK_GET_DRIVE_GEOMETRY */
    case 0x000700A0: { /* IOCTL_DISK_GET_DRIVE_GEOMETRY_EX */
        uint64_t zyl = ges / dt_f(nr) / (255 * 63); if (!zyl) zyl = 1;   /* BytesPerSector: echte Sektorgroesse (4Kn: 4096) */
        sle64(o, zyl); sle32(o + 8, w_dt_bus(nr) == 7 || w_dt_bus(nr) == 12 ? 11 : 12); sle32(o + 12, 255); sle32(o + 16, 63); sle32(o + 20, SEKTOR * dt_f(nr));
        n = 24;
        if (code == 0x000700A0) {
            sle64(o + 24, ges * SEKTOR); n = 32;
            L = kmalloc(sizeof *L);
            if (L && layout_lesen(nr, L) == 0 && outl >= 56) {   /* DISK_PARTITION_INFO */
                sle32(o + 32, 24); sle32(o + 36, L->stil == 2 ? 2 : (uint32_t)L->stil);
                if (L->stil == 0) sle32(o + 40, L->signatur); else if (L->stil == 1) memcpy(o + 40, L->disk_guid, 16);
                n = 56;
            }
        }
        if (outl < (code == 0x00070000 ? 24u : 32u)) zuklein = 1;
        break; }
    case 0x0007405C: sle64(o, (h->vol_part ? h->vol_len : ges) * SEKTOR); n = 8;   /* IOCTL_DISK_GET_LENGTH_INFO */
        if (outl < 8) zuklein = 1; break;
    case 0x002D1080: { /* IOCTL_STORAGE_GET_DEVICE_NUMBER */
        int pn = h->vol_part;
        sle32(o, 7); sle32(o + 4, (uint32_t)nr); sle32(o + 8, (uint32_t)pn); n = 12; if (outl < 12) zuklein = 1; break; }
    case 0x002D1400: { /* IOCTL_STORAGE_QUERY_PROPERTY */
        if (!ip || inl < 8) { fehler = 87; break; }
        uint32_t id = le32(ip), art = le32(ip + 4);
        if (art == 1) { if (id > 1) fehler = 50; break; }   /* PropertyExistsQuery */
        if (id == 0) {   /* StorageDeviceProperty: STORAGE_DEVICE_DESCRIPTOR */
            char ven[9] = "Win95OS", prod[17] = "Datentraeger", rev[5] = "1.0", ser[24];
            const struct blockdev* b = blockdev_get(nr); int wechsel = w_dt_bus(nr) == 7 || w_dt_bus(nr) == 12;
            uint16_t vid, pid; if (b && w_dt_usb_info(b->ata_drive, &vid, &pid, ven, prod, rev)) { /* Werte gesetzt */ }
            ser[0] = 'W'; ser[1] = '9'; ser[2] = '5'; ser[3] = (char)('0' + nr / 10); ser[4] = (char)('0' + nr % 10); ser[5] = 0;
            uint32_t p = 40; uint32_t ov = p; memcpy(o + p, ven, strlen(ven) + 1); p += (uint32_t)strlen(ven) + 1;
            uint32_t op = p; memcpy(o + p, prod, strlen(prod) + 1); p += (uint32_t)strlen(prod) + 1;
            uint32_t orv = p; memcpy(o + p, rev, strlen(rev) + 1); p += (uint32_t)strlen(rev) + 1;
            uint32_t os = p; memcpy(o + p, ser, strlen(ser) + 1); p += (uint32_t)strlen(ser) + 1;
            sle32(o, 40); sle32(o + 4, p); o[8] = 0; o[9] = 0; o[10] = (uint8_t)wechsel; o[11] = 0;
            sle32(o + 12, ov); sle32(o + 16, op); sle32(o + 20, orv); sle32(o + 24, os); sle32(o + 28, w_dt_bus(nr)); sle32(o + 32, 0);
            n = p;
        } else if (id == 1) {   /* StorageAdapterProperty: STORAGE_ADAPTER_DESCRIPTOR */
            sle32(o, 32); sle32(o + 4, 32); sle32(o + 8, 64 * SEKTOR); sle32(o + 12, 17); sle32(o + 16, 0);
            o[24] = (uint8_t)w_dt_bus(nr); n = 32;
        } else { fehler = 50; break; }   /* ERROR_NOT_SUPPORTED */
        if (outl < n) { if (outl >= 8) { n = 8; } else zuklein = 1; }   /* zu klein: nur STORAGE_DESCRIPTOR_HEADER (Version, Size) */
        break; }
    case 0x002D0C14: sle32(o, 8); o[4] = (uint8_t)(w_dt_bus(nr) == 7 || w_dt_bus(nr) == 12); o[5] = o[4]; o[6] = o[4]; n = 8; if (outl < 8) zuklein = 1; break;   /* IOCTL_STORAGE_GET_HOTPLUG_INFO */
    case 0x00070050: { /* IOCTL_DISK_GET_DRIVE_LAYOUT_EX */
        L = kmalloc(sizeof *L); if (!L || layout_lesen(nr, L) != 0) { fehler = 21; break; }
        uint8_t* g = kmalloc(48 + 128 * 144); if (!g) { fehler = 8; break; }
        layout_ausgeben(L, g, &n, outl, &zuklein);
        if (!zuklein) { if (!wl(w, out, n)) { kfree(g); fehler = 998; break; } memcpy((void*)out, g, n); }
        kfree(g);
        if (zuklein) break;
        if (ret && wl(w, ret, 4)) *(uint32_t*)ret = n;
        kfree(L); w_fehler(w, 0); return 1; }
    case 0x0007C054:   /* IOCTL_DISK_SET_DRIVE_LAYOUT_EX */
    case 0x0007C058:   /* IOCTL_DISK_CREATE_DISK */
    case 0x0007C100: { /* IOCTL_DISK_DELETE_DRIVE_LAYOUT */
        if (!(h->zugriff & (0x40000000u | 0x10000000u))) { fehler = 5; break; }
        char b[8]; if (w_dt_buchstaben(nr, b, sizeof b)) { fehler = 5; break; }   /* erst aushaengen (wie Schreiben) */
        L = kmalloc(sizeof *L); if (!L) { fehler = 8; break; }
        memset(L, 0, sizeof *L);
        if (code == 0x0007C054) { if (!ip || layout_einlesen(ip, inl, L) != 0) { fehler = 87; break; } }
        else if (code == 0x0007C058) { if (!ip || inl < 8) { fehler = 87; break; } L->stil = (int)le32(ip); if (L->stil == 0) L->signatur = le32(ip + 4); else if (L->stil == 1 && inl >= 20) memcpy(L->disk_guid, ip + 4, 16); else if (L->stil != 1 && L->stil != 2) { fehler = 87; break; } }
        else L->stil = 2;   /* DELETE_DRIVE_LAYOUT: wie CREATE_DISK mit PARTITION_STYLE_RAW */
        int r = L->stil == 1 ? gpt_schreiben_aus(nr, L) : L->stil == 0 ? mbr_schreiben(nr, L) : 0;
        if (r != 0) fehler = 1117;
        if (!fehler && L->stil == 2) {   /* RAW (Rufus: "Initializing disk"): Sektor 0 und die GPT-Koepfe loeschen */
            uint8_t z[SEKTOR]; memset(z, 0, sizeof z); if (ata_write_sectors(dt_ata(nr), 0, 1, z) != 0) fehler = 1117;
            ata_write_sectors(dt_ata(nr), 1, 1, z); if (ges > 1) ata_write_sectors(dt_ata(nr), (uint32_t)(ges - 1), 1, z);
        }
        break; }
    case 0x00070140: {  /* IOCTL_DISK_UPDATE_PROPERTIES: Tabelle neu einlesen, FAT-Partitionen einhaengen */
        char b[8]; if (!w_dt_buchstaben(nr, b, sizeof b)) blk_einhaengen(dt_ata(nr), b, sizeof b);
        break; }
    case 0x00070024: case 0x002D4800: case 0x002D0800: case 0x00074800:   /* IOCTL_DISK_IS_WRITABLE, CHECK_VERIFY(2) */
        break;
    case 0x00090018: h->gesperrt = 1; break;   /* FSCTL_LOCK_VOLUME */
    case 0x0009001C: h->gesperrt = 0; break;   /* FSCTL_UNLOCK_VOLUME */
    case 0x00090020:   /* FSCTL_DISMOUNT_VOLUME */
        if (h->buchst == 'C') { fehler = 5; break; }
        if (h->buchst && vfs_laufwerk_gemountet(h->buchst)) vfs_laufwerk_aushaengen(h->buchst);
        break;
    case 0x00090083: case 0x000900A8: break;   /* FSCTL_ALLOW_EXTENDED_DASD_IO, FSCTL_IS_VOLUME_MOUNTED */
    case 0x00560000: { /* IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS */
        if (!h->vol_part) { fehler = 1; break; }
        sle32(o, 1); sle32(o + 8, (uint32_t)h->fd); sle64(o + 16, h->vol_start * SEKTOR); sle64(o + 24, h->vol_len * SEKTOR); n = 32; if (outl < 32) zuklein = 1; break; }
    case 0x00070048: { /* IOCTL_DISK_GET_PARTITION_INFO_EX */
        L = kmalloc(sizeof *L); if (!L || layout_lesen(nr, L) != 0) { fehler = 21; break; }
        sle32(o, L->stil == 2 ? 2 : (uint32_t)L->stil);
        if (h->vol_part) {
            int pn = h->vol_part; uint64_t st = h->vol_start, l = h->vol_len;
            sle64(o + 8, st * SEKTOR); sle64(o + 16, l * SEKTOR); sle32(o + 24, (uint32_t)pn);
            if (L->stil == 0 && pn >= 1 && pn <= 4) { o[32] = L->p[pn - 1].mbr_typ; o[33] = L->p[pn - 1].aktiv; o[34] = 1; sle32(o + 36, (uint32_t)st); }
            else if (L->stil == 1 && pn >= 1 && pn <= L->n) { memcpy(o + 32, L->p[pn - 1].typ_guid, 16); memcpy(o + 48, L->p[pn - 1].id_guid, 16); sle64(o + 64, L->p[pn - 1].attr); memcpy(o + 72, L->p[pn - 1].name, 72); }
        } else sle64(o + 16, ges * SEKTOR);
        n = 144; if (outl < 144) zuklein = 1; break; }
    case 0x00074004: { /* IOCTL_DISK_GET_PARTITION_INFO (nur MBR) */
        int pn = h->vol_part; uint64_t st = h->vol_part ? h->vol_start : 0, l = h->vol_part ? h->vol_len : ges;
        sle64(o, st * SEKTOR); sle64(o + 8, l * SEKTOR); sle32(o + 16, (uint32_t)st); sle32(o + 20, (uint32_t)pn); o[24] = 0x0C; o[26] = 1; n = 32; if (outl < 32) zuklein = 1; break; }
    default:
        fehler = 1;   /* ERROR_INVALID_FUNCTION */
    }
ende_ioctl:
    if (L) kfree(L);
    if (zuklein && !fehler) fehler = 122;   /* ERROR_INSUFFICIENT_BUFFER */
    if (fehler) { w_fehler(w, fehler); if (ret && wl(w, ret, 4)) *(uint32_t*)ret = 0; return 0; }
    if (n) { if (n > outl) n = outl; if (!wl(w, out, n)) { w_fehler(w, 998); return 0; } memcpy((void*)out, o, n); }
    if (ret && wl(w, ret, 4)) *(uint32_t*)ret = n;
    w_fehler(w, 0);
    return 1;
}

static uint64_t f_DeviceIoControl(struct w_proz* w, struct interrupt_frame* f) {   /* (h, code, in, inl, out, outl, ret, ov) */
    struct w_h* h = w_h_hol(w, P1); if (!h) { w_fehler(w, 6); return 0; }
    uint64_t ov = P8;
    if (h->typ != WH_GERAET) { w_fehler(w, 1); return 0; }   /* andere Handles: ERROR_INVALID_FUNCTION */
    uint64_t r = w_geraet_ioctl(w, h, (uint32_t)P2, P3, (uint32_t)P4, P5, (uint32_t)P6, P7);
    if (ov && wl(w, ov, 32)) {   /* OVERLAPPED: sofort fertig - Ereignis setzen, Paket an den Abschlussport */
        uint32_t n = (P7 && wl(w, P7, 4)) ? *(uint32_t*)P7 : 0;
        *(uint64_t*)ov = r ? 0 : 0xC0000001u; *(uint64_t*)(ov + 8) = n;
        uint64_t ev = *(uint64_t*)(ov + 24); if (ev) w_ereignis_setzen(w, ev & ~1ULL);
        if (r) w_iocp_melden(w, P1, ov, n, 0);
    }
    return r;
}

/* ───── Volumes und Bereitstellungspunkte (kernel32) ───── */
static int volname(char b, uint16_t* o, uint32_t max) {   /* "\\?\Volume{57393530-0000-0000-0000-0000000000XX}\" */
    static const char* k = "\\\\?\\Volume{57393530-0000-0000-0000-0000000000";
    if (max < 50) return -1;
    int i = 0; while (k[i]) { o[i] = (uint16_t)k[i]; i++; }
    o[i++] = (uint16_t)"0123456789abcdef"[((unsigned char)b >> 4) & 15]; o[i++] = (uint16_t)"0123456789abcdef"[(unsigned char)b & 15]; o[i++] = '}'; o[i++] = '\\'; o[i] = 0;
    return i;
}
static int buchstabe_aus_mountpunkt(struct w_proz* w, uint64_t p, int wide) {
    char n[64]; if (!p || (wide ? w_wstr(w, p, n, sizeof n) : w_str(w, p, n, sizeof n)) < 0) return -1;
    if (((n[0] >= 'A' && n[0] <= 'Z') || (n[0] >= 'a' && n[0] <= 'z')) && n[1] == ':') return n[0] & ~0x20;
    return -1;
}
static uint64_t ausgabe_w(struct w_proz* w, uint64_t out, uint32_t max, const uint16_t* s, int wide) {
    uint32_t l = 0; while (s[l]) l++;
    if (max < l + 1) { w_fehler(w, 234); return 0; }   /* ERROR_MORE_DATA */
    if (wide) { if (!wl(w, out, (l + 1) * 2)) { w_fehler(w, 998); return 0; } memcpy((void*)out, s, (l + 1) * 2); }
    else { if (!wl(w, out, l + 1)) { w_fehler(w, 998); return 0; } for (uint32_t i = 0; i <= l; i++) ((char*)out)[i] = (char)s[i]; }
    return 1;
}
static uint64_t gvn(struct w_proz* w, struct interrupt_frame* f, int wide) {   /* GetVolumeNameForVolumeMountPoint(mp, out, max) */
    int b = buchstabe_aus_mountpunkt(w, P1, wide);
    if (b < 0 || !vfs_laufwerk_gemountet((char)b)) { w_fehler(w, 2); return 0; }
    uint16_t v[64]; volname((char)b, v, 64);
    return ausgabe_w(w, P2, (uint32_t)P3, v, wide);
}
static uint64_t f_GetVolumeNameForVolumeMountPointW(struct w_proz* w, struct interrupt_frame* f) { return gvn(w, f, 1); }
static uint64_t f_GetVolumeNameForVolumeMountPointA(struct w_proz* w, struct interrupt_frame* f) { return gvn(w, f, 0); }
/* FindFirstVolume/FindNextVolume: der Suchgriff ist ein kleiner Block im Speicher des Programms [Magic, naechster Buchstabe]
 * (vorher stand der Buchstabe im Griffwert selbst - FindNextVolume konnte ihn nicht weiterzaehlen: Rufus lief endlos) */
#define V_MAGIC 0x56353957u   /* "W95V" */
static uint64_t fnv(struct w_proz* w, uint64_t out, uint32_t max, int ab, int wide, int* naechster) {   /* Buchstaben, dann Partitionen ohne Buchstaben */
    for (int k = ab; k <= 0xFF; k++) {
        if (k > 'Z' && k < 0x80) continue;
        int da;
        if (k <= 'Z') da = vfs_laufwerk_gemountet((char)k) && w_dt_von_buchstabe((char)k) >= 0;
        else { int nr, pn; uint64_t st, l; da = roh_volume(k, &nr, &st, &l, &pn); }
        if (!da) continue;
        uint16_t v[64]; volname((char)k, v, 64);
        if (!ausgabe_w(w, out, max, v, wide)) return 0;
        *naechster = k + 1; return 1;
    }
    w_fehler(w, 18); return 0;   /* ERROR_NO_MORE_FILES */
}
static uint64_t ffv(struct w_proz* w, struct interrupt_frame* f, int wide) {
    int n; if (!fnv(w, P1, (uint32_t)P2, 'C', wide, &n)) return (uint64_t)-1;
    uint64_t g = w_alloc(w, 16, 1); if (!g) { w_fehler(w, 8); return (uint64_t)-1; }
    *(uint32_t*)g = V_MAGIC; *(uint32_t*)(g + 4) = (uint32_t)n; return g;
}
static uint64_t fnxv(struct w_proz* w, struct interrupt_frame* f, int wide) {
    if (!wl(w, P1, 16) || *(uint32_t*)P1 != V_MAGIC) { w_fehler(w, 6); return 0; }
    int n; if (!fnv(w, P2, (uint32_t)P3, (int)*(uint32_t*)(P1 + 4), wide, &n)) return 0;
    *(uint32_t*)(P1 + 4) = (uint32_t)n; return 1;
}
static uint64_t f_FindFirstVolumeW(struct w_proz* w, struct interrupt_frame* f) { return ffv(w, f, 1); }
static uint64_t f_FindFirstVolumeA(struct w_proz* w, struct interrupt_frame* f) { return ffv(w, f, 0); }
static uint64_t f_FindNextVolumeW(struct w_proz* w, struct interrupt_frame* f) { return fnxv(w, f, 1); }
static uint64_t f_FindNextVolumeA(struct w_proz* w, struct interrupt_frame* f) { return fnxv(w, f, 0); }
static uint64_t f_FindVolumeClose(struct w_proz* w, struct interrupt_frame* f) {
    if (!wl(w, P1, 16) || *(uint32_t*)P1 != V_MAGIC) { w_fehler(w, 6); return 0; }
    *(uint32_t*)P1 = 0; w_frei(w, P1); return 1;
}
/* GetVolumePathNamesForVolumeName(vol, out, max, needed): "X:\\\0\0" */
static int buchstabe_aus_volname(struct w_proz* w, uint64_t p, int wide) {
    char n[80]; if (!p || (wide ? w_wstr(w, p, n, sizeof n) : w_str(w, p, n, sizeof n)) < 0) return -1;
    if (!beginnt_i(n, "\\\\?\\Volume{57393530-0000-0000-0000-0000000000")) return -1;
    int v = 0; for (int k = 0; k < 2; k++) { char c = (char)klein(n[45 + k]); v = v * 16 + (c >= 'a' ? c - 'a' + 10 : c - '0'); }
    return v;
}
static uint64_t gvpn(struct w_proz* w, struct interrupt_frame* f, int wide) {
    int b = buchstabe_aus_volname(w, P1, wide); if (b < 'A' || (b > 'Z' && b < 0x80) || b > 0xFF) { w_fehler(w, 87); return 0; }
    int da = b <= 'Z' && vfs_laufwerk_gemountet((char)b);   /* Partition ohne Buchstaben: leere Liste */
    uint32_t brauch = da ? 5 : 2;
    if (P4 && wl(w, P4, 4)) *(uint32_t*)P4 = brauch;
    if ((uint32_t)P3 < brauch || !wl(w, P2, brauch * (wide ? 2 : 1))) { w_fehler(w, 234); return 0; }
    uint16_t o[5] = { 0, 0, 0, 0, 0 }; if (da) { o[0] = (uint16_t)b; o[1] = ':'; o[2] = '\\'; }
    for (uint32_t i = 0; i < brauch; i++) { if (wide) ((uint16_t*)P2)[i] = o[i]; else ((char*)P2)[i] = (char)o[i]; }
    return 1;
}
static uint64_t f_GetVolumePathNamesForVolumeNameW(struct w_proz* w, struct interrupt_frame* f) { return gvpn(w, f, 1); }
static uint64_t f_GetVolumePathNamesForVolumeNameA(struct w_proz* w, struct interrupt_frame* f) { return gvpn(w, f, 0); }
/* Bereitstellungspunkte: Buchstabe ein-/aushaengen */
static uint64_t svmp(struct w_proz* w, struct interrupt_frame* f, int wide) {   /* SetVolumeMountPoint("X:\\", vol) */
    int b = buchstabe_aus_mountpunkt(w, P1, wide), v = buchstabe_aus_volname(w, P2, wide);
    if (b < 'D' || v < 0) { w_fehler(w, 87); return 0; }
    if (vfs_laufwerk_gemountet((char)b)) { w_fehler(w, 145); return 0; }   /* belegter Bereitstellungspunkt: ERROR_DIR_NOT_EMPTY wie Windows (Rufus prueft dann die Volume-Kennung) */
    if (v >= 0x80) {   /* Partition ohne Buchstaben (z. B. gerade von Rufus formatiert): unter b einhaengen, wenn FAT32 */
        int nr, pn; uint64_t st, l;
        if (b > 'Z' || !roh_volume(v, &nr, &st, &l, &pn)) { w_fehler(w, 87); return 0; }
        if (st > 0xFFFFFFFFull || vfs_laufwerk_mounten((char)b, dt_ata(nr), (uint32_t)st) != 0) { w_fehler(w, 1005); return 0; }   /* ERROR_UNRECOGNIZED_VOLUME */
        return 1;
    }
    /* ein ausgehaengtes Volume kennt Win95OS nur ueber seinen alten Buchstaben: Datentraeger neu einlesen und einhaengen */
    for (int nr = 0; nr < blockdev_anzahl(); nr++) {
        if (v != b) break;
        char x[8]; if (w_dt_buchstaben(nr, x, sizeof x)) continue;
        blk_einhaengen(dt_ata(nr), x, sizeof x);
        if (vfs_laufwerk_gemountet((char)b)) return 1;
    }
    if (vfs_laufwerk_gemountet((char)b)) return 1;
    w_fehler(w, 1117); return 0;
}
static uint64_t f_SetVolumeMountPointW(struct w_proz* w, struct interrupt_frame* f) { return svmp(w, f, 1); }
static uint64_t f_SetVolumeMountPointA(struct w_proz* w, struct interrupt_frame* f) { return svmp(w, f, 0); }
static uint64_t dvmp(struct w_proz* w, struct interrupt_frame* f, int wide) {
    int b = buchstabe_aus_mountpunkt(w, P1, wide);
    if (b < 'A' || !vfs_laufwerk_gemountet((char)b)) { w_fehler(w, 2); return 0; }
    if (b == 'C') { w_fehler(w, 5); return 0; }   /* Systemlaufwerk */
    vfs_laufwerk_aushaengen((char)b); return 1;
}
static uint64_t f_DeleteVolumeMountPointW(struct w_proz* w, struct interrupt_frame* f) { return dvmp(w, f, 1); }
static uint64_t f_DeleteVolumeMountPointA(struct w_proz* w, struct interrupt_frame* f) { return dvmp(w, f, 0); }
/* QueryDosDevice: "X:" -> \Device\HarddiskVolumeN, "PhysicalDriveN" -> \Device\HarddiskN\DR0; NULL: Liste */
static uint64_t qdd(struct w_proz* w, struct interrupt_frame* f, int wide) {
    char n[64] = ""; if (P1 && (wide ? w_wstr(w, P1, n, sizeof n) : w_str(w, P1, n, sizeof n)) < 0) { w_fehler(w, 87); return 0; }
    uint16_t o[160]; int l = 0;
    #define AN(s) do { const char* _s = (s); while (*_s && l < 150) o[l++] = (uint16_t)*_s++; } while (0)
    #define ZIF(v) do { int _v = (v); if (_v >= 100) o[l++] = (uint16_t)('0' + _v / 100); if (_v >= 10) o[l++] = (uint16_t)('0' + _v / 10 % 10); o[l++] = (uint16_t)('0' + _v % 10); } while (0)
    if (!n[0]) {
        for (char b = 'C'; b <= 'Z'; b++) if (vfs_laufwerk_gemountet(b)) { o[l++] = (uint16_t)b; o[l++] = ':'; o[l++] = 0; }
        for (int i = 0; i < blockdev_anzahl() && l < 140; i++) { AN("PhysicalDrive"); ZIF(i); o[l++] = 0; }
        o[l++] = 0;
    } else if ((n[1] == ':' && !n[2]) || beginnt_i(n, "Volume{57393530-0000-0000-0000-0000000000")) {   /* "X:" oder Volume-Name ohne \\?\ */
        char b = (char)(n[0] & ~0x20);
        int kn = (unsigned char)b;
        if (n[1] != ':') { int v = 0; for (int k = 0; k < 2; k++) { char c = (char)klein(n[41 + k]); v = v * 16 + (c >= 'a' ? c - 'a' + 10 : c - '0'); } kn = v; }
        if (kn >= 0x80) { int nr, pn; uint64_t st, ln; if (!roh_volume(kn, &nr, &st, &ln, &pn)) { w_fehler(w, 2); return 0; } }
        else if (kn < 'A' || kn > 'Z' || !vfs_laufwerk_gemountet((char)kn)) { w_fehler(w, 2); return 0; }
        AN("\\Device\\HarddiskVolume"); ZIF(kn >= 0x80 ? 26 + (kn - 0x80) : kn - 'A'); o[l++] = 0; o[l++] = 0;
    } else if (beginnt_i(n, "PhysicalDrive")) {
        int i = 0; const char* z = n + 13; while (*z >= '0' && *z <= '9') i = i * 10 + (*z++ - '0');
        if (i >= blockdev_anzahl()) { w_fehler(w, 2); return 0; }
        AN("\\Device\\Harddisk"); ZIF(i); AN("\\DR0"); o[l++] = 0; o[l++] = 0;
    } else { w_fehler(w, 2); return 0; }
    #undef AN
    #undef ZIF
    if ((uint32_t)P3 < (uint32_t)l) { w_fehler(w, 122); return 0; }
    if (wide) { if (!wl(w, P2, (uint64_t)l * 2)) { w_fehler(w, 998); return 0; } memcpy((void*)P2, o, (size_t)l * 2); }
    else { if (!wl(w, P2, (uint64_t)l)) { w_fehler(w, 998); return 0; } for (int i = 0; i < l; i++) ((char*)P2)[i] = (char)o[i]; }
    return (uint64_t)l;
}
static uint64_t f_QueryDosDeviceW(struct w_proz* w, struct interrupt_frame* f) { return qdd(w, f, 1); }
static uint64_t f_QueryDosDeviceA(struct w_proz* w, struct interrupt_frame* f) { return qdd(w, f, 0); }
static uint64_t f_DefineDosDeviceA(struct w_proz* w, struct interrupt_frame* f) { (void)f; w_fehler(w, 0); return 1; }   /* nur Namen: ohne Wirkung */
static uint64_t f_DefineDosDeviceW(struct w_proz* w, struct interrupt_frame* f) { (void)f; w_fehler(w, 0); return 1; }

/* Hilfs-DLL (SetupDi/cfgmgr32): Datentraeger i beschreiben. Struktur siehe userlib/windows_helfer/geraete.c */
struct w95_dt_info { uint32_t nr, bus, wechsel, system; uint64_t sektoren; uint16_t vid, pid; char ven[9], prod[17], rev[5], name[16], buchst[8]; };
static uint64_t f_w95k_Datentraeger(struct w_proz* w, struct interrupt_frame* f) {   /* (i, struct w95_dt_info*) -> 1 = vorhanden */
    int i = (int)P1; if (i < 0 || i >= blockdev_anzahl() || !wl(w, P2, sizeof(struct w95_dt_info))) return 0;
    const struct blockdev* b = blockdev_get(i);
    struct w95_dt_info* o = (struct w95_dt_info*)P2; memset(o, 0, sizeof *o);
    o->nr = (uint32_t)i; o->bus = (uint32_t)w_dt_bus(i); o->sektoren = b->sectors; o->wechsel = o->bus == 7 || o->bus == 12;
    memcpy(o->name, b->name, sizeof o->name); o->name[15] = 0;
    w_dt_buchstaben(i, o->buchst, sizeof o->buchst);
    o->system = vfs_laufwerk_gemountet('C') && vfs_laufwerk_ata_drive('C') == b->ata_drive;
    if (!w_dt_usb_info(b->ata_drive, &o->vid, &o->pid, o->ven, o->prod, o->rev)) { memcpy(o->ven, "Win95OS", 8); memcpy(o->prod, b->name, 15); memcpy(o->rev, "1.0", 4); }
    return 1;
}

/* Hilfs-DLL (fmifs FormatEx): Volume-Griff formatieren - FAT32 (mkfs_fat32.c, Clustergroesse waehlt mkfs wie bei
 * "Standard") oder, mit Bit 31 im Cluster-Wert, exFAT (exfat.c, Clustergroesse aus den unteren Bits, 0 = wie Windows).
 * Nur Volumes ohne eingehaengten Buchstaben bzw. gesperrt+ausgehaengt. Rueckgabe: Windows-Fehlercode. */
static uint64_t f_w95k_Formatieren(struct w_proz* w, struct interrupt_frame* f) {   /* (Griff, Bezeichnung ANSI, Clustergroesse) */
    struct w_h* h = w_h_hol(w, P1); if (!h || h->typ != WH_GERAET) return 6;
    if (!h->vol_part) return 87;                                                   /* nur Volumes, nicht ganze Datentraeger */
    if (!(h->zugriff & (0x40000000u | 0x10000000u))) return 5;
    if (h->buchst && vfs_laufwerk_gemountet(h->buchst)) return 5;                 /* erst aushaengen (FSCTL_DISMOUNT_VOLUME) */
    char bez[12] = ""; if (P2) w_str(w, P2, bez, sizeof bez);
    uint32_t cl = (uint32_t)P3;
    if (cl & 0x80000000u) {
        cl &= 0x7FFFFFFFu;
        if (cl && (cl & (cl - 1))) return 87;                                   /* Clustergroesse: Zweierpotenz */
        exfat_format_sektor = blockdev_nativ_sektor(dt_ata(h->fd));
        return exfat_formatieren(dt_ata(h->fd), h->vol_start, h->vol_len, bez[0] ? bez : 0, cl) == 0 ? 0 : 1117;
    }
    /* FAT32: hoechstens 2^32 - 1 Sektoren (2 TB), der Rest eines groesseren Volumes bleibt frei */
    return mkfs_formatieren(dt_ata(h->fd), h->vol_start, h->vol_len, bez[0] ? bez : 0, MKFS_FS_FAT32) == 0 ? 0 : 1117;
}

/* Hilfs-DLL (GetVolumeInformation, NtQueryVolumeInformationFile): Dateisystem, Bezeichnung und Seriennummer eines
 * Laufwerks (Nov 2026: exFAT liefert "exFAT" statt pauschal "FAT32"). (Buchstabe, struct w95_vol_info*) -> 1 = vorhanden */
struct w95_vol_info { char fs[8]; char bez[32]; uint32_t seriennr; };
static uint64_t f_w95k_Volume(struct w_proz* w, struct interrupt_frame* f) {
    char b = (char)P1; if (b >= 'a' && b <= 'z') b -= 32;
    if (b < 'A' || b > 'Z' || !wl(w, P2, sizeof(struct w95_vol_info))) return 0;
    const char* fs = vfs_laufwerk_dateisystem(b);
    if (!fs) return 0;
    struct w95_vol_info* o = (struct w95_vol_info*)P2; memset(o, 0, sizeof *o);
    for (int i = 0; fs[i] && i < 7; i++) o->fs[i] = fs[i];
    vfs_laufwerk_bezeichnung(b, o->bez, (int)sizeof o->bez, &o->seriennr);
    return 1;
}

uint64_t f_w95k_Ton(struct w_proz* w, struct interrupt_frame* f);   /* windows_ton.c */
#define A(n) { #n, f_##n, 0 }
const struct w_api w_api_geraet[] = {
    A(DeviceIoControl), A(GetVolumeNameForVolumeMountPointW), A(GetVolumeNameForVolumeMountPointA),
    A(FindFirstVolumeW), A(FindFirstVolumeA), A(FindNextVolumeW), A(FindNextVolumeA), A(FindVolumeClose),
    A(GetVolumePathNamesForVolumeNameW), A(GetVolumePathNamesForVolumeNameA), A(SetVolumeMountPointW), A(SetVolumeMountPointA), A(DeleteVolumeMountPointW), A(DeleteVolumeMountPointA),
    A(QueryDosDeviceW), A(QueryDosDeviceA), A(DefineDosDeviceA), A(DefineDosDeviceW), A(w95k_Datentraeger), A(w95k_Formatieren), A(w95k_Volume), A(w95k_Ton),
};
const int w_api_geraet_n = (int)(sizeof w_api_geraet / sizeof w_api_geraet[0]);
