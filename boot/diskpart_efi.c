/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * diskpart_efi.c — UEFI-Backend fuer diskpart in der Bootmanager-Shell (Kern: kernel/diskpart.c).
 * Plattenzugriff ueber EFI_BLOCK_IO_PROTOCOL; die Kernel-Funktionen gpt.c/mkfs_fat32.c laufen unveraendert,
 * ihr ata_read_sectors()/ata_write_sectors() steht hier (Shim) und geht auf die UEFI-Platten.
 * Nur 512-Byte-Sektoren werden unterstuetzt (wie im ganzen Projekt).
 */
#include <efi.h>
#include <efilib.h>
#include <stdint.h>
#include <stddef.h>
#include "../kernel/diskpart_backend.h"
#include "../kernel/diskpart.h"
#include "../kernel/rtc.h"

#define DE_MAX 16
static EFI_HANDLE        de_handle[DE_MAX];
static EFI_BLOCK_IO*     de_bio[DE_MAX];
static UINTN             de_n = 0;
static EFI_HANDLE        de_eigenes = NULL;       /* Partition, von der der Bootmanager lief */

void dp_efi_init(EFI_HANDLE eigene_partition) { de_eigenes = eigene_partition; }

/* ---------- Shim fuer die Kernel-Module ---------- */
void* memmove(void* d, const void* s, size_t n) {
    unsigned char* a = d; const unsigned char* b = s;
    if (a < b) while (n--) *a++ = *b++; else { a += n; b += n; while (n--) *--a = *--b; }
    return d;
}
int memcmp(const void* x, const void* y, size_t n) { const unsigned char* a = x; const unsigned char* b = y; for (; n; n--, a++, b++) if (*a != *b) return *a - *b; return 0; }
size_t strlen(const char* s) { size_t n = 0; while (s[n]) n++; return n; }
char* strcpy(char* d, const char* s) { char* r = d; while ((*d++ = *s++)) {} return r; }
int strcmp(const char* a, const char* b) { while (*a && *a == *b) { a++; b++; } return (unsigned char)*a - (unsigned char)*b; }
char* strchr(const char* t, int c) { for (; *t; t++) if (*t == c) return (char*)t; return c == 0 ? (char*)t : NULL; }
char* strstr(const char* h, const char* n) {
    if (!*n) return (char*)h;
    for (; *h; h++) { const char* a = h; const char* b = n; while (*a && *b && *a == *b) { a++; b++; } if (!*b) return (char*)h; }
    return NULL;
}
void serial_debug_print(const char* s) { (void)s; }
/* kernel/fat32.c (Lesen am Stueck) holt sich einen ausgerichteten Puffer. Fehlte diese Funktion, blieb der Bezug im
 * Bootmanager offen: der Linker legte dafuer einen PLT-Eintrag an und verschob dabei DT_RELA - die Selbst-Relokation
 * von gnu-efi lief ins Leere, alle Zeigertabellen (Menuetexte "Reparatur", "Wiederherstellung") blieben leer. */
void* dma_alloc(size_t groesse, size_t ausrichtung) {
    (void)ausrichtung;   /* Seiten sind 4-KB-ausgerichtet */
    EFI_PHYSICAL_ADDRESS a = 0;
    if (EFI_ERROR(uefi_call_wrapper(BS->AllocatePages, 4, AllocateAnyPages, EfiLoaderData, (groesse + 4095) / 4096, &a))) return 0;
    return (void*)(UINTN)a;
}
uint64_t konten_zufallszahl(void) { return __builtin_ia32_rdtsc() * 6364136223846793005ull + 1442695040888963407ull; }
void rtc_read(struct rtc_time* t) {
    EFI_TIME et;
    if (EFI_ERROR(uefi_call_wrapper(RT->GetTime, 2, &et, NULL))) { t->seconds = t->minutes = t->hours = 0; t->day = 1; t->month = 1; t->year = 2025; return; }
    t->seconds = et.Second; t->minutes = et.Minute; t->hours = et.Hour; t->day = et.Day; t->month = et.Month; t->year = et.Year;
}
/* ---------- Ziel fuer die Dateisystem-Pruefung (kernel/fat32.c + scandisk.c) ----------
 * Eine einzelne PARTITION (logisches BlockIO, LBA 0 = Partitionsanfang), nicht eine ganze Platte. Der Kernel-Treiber fragt
 * ata_read_sectors() mit dem Laufwerk DE_ZIEL. fat32_next_cluster() liest fuer JEDEN Cluster einen einzelnen Sektor - ueber UEFI
 * waere das bei grossen Partitionen viel zu langsam, darum gibt es einen Lese-Cache (je 128 Sektoren = 64 KB). Schreiben geht
 * direkt durch und leert den Cache. */
#define DE_ZIEL 100
#define DE_CACHE_SEKT 128
static EFI_BLOCK_IO* de_ziel = NULL;
static UINT8*  de_cache = NULL;
static UINT64  de_cache_start = 0;      /* erster Sektor im Cache (Vielfaches von DE_CACHE_SEKT) */
static UINTN   de_cache_n = 0;          /* gueltige Sektoren im Cache, 0 = leer */

/* Nov 2026 - Platten mit 4096 Byte pro Sektor ("4Kn"): nach oben (gpt.c, diskpart.c, mkfs, fat32.c) zaehlt alles in
 * 512-Byte-Einheiten wie im Kernel. bio_rw() rechnet auf die echten Bloecke um; Teilbloecke am Rand werden gelesen,
 * geaendert und zurueckgeschrieben. */
static UINT8* bio_puffer = NULL;          /* 64 KB, nur fuer nicht ausgerichtete Zugriffe */
#define BIO_PUFFER 65536u
static int bio_rw(EFI_BLOCK_IO* b, uint64_t lba, uint32_t count, void* buf, int schreiben) {
    UINT32 bs = b->Media->BlockSize;
    if (bs < 512 || bs % 512 || bs > BIO_PUFFER) return -1;
    UINT32 f = bs / 512;
    if ((lba + count + f - 1) / f > (UINT64)b->Media->LastBlock + 1) return -1;
    if (f == 1 || (lba % f == 0 && count % f == 0)) {
        EFI_STATUS st = schreiben
            ? uefi_call_wrapper(b->WriteBlocks, 5, b, b->Media->MediaId, (EFI_LBA)(lba / f), (UINTN)count * 512, buf)
            : uefi_call_wrapper(b->ReadBlocks, 5, b, b->Media->MediaId, (EFI_LBA)(lba / f), (UINTN)count * 512, buf);
        return EFI_ERROR(st) ? -1 : 0;
    }
    if (!bio_puffer) { bio_puffer = AllocatePool(BIO_PUFFER); if (!bio_puffer) return -1; }
    UINT8* p = buf;
    while (count) {
        UINT64 nb = lba / f; UINT32 off = (UINT32)(lba % f);
        UINT32 n = f - off; if (n > count) n = count;
        if (EFI_ERROR(uefi_call_wrapper(b->ReadBlocks, 5, b, b->Media->MediaId, (EFI_LBA)nb, (UINTN)bs, bio_puffer))) return -1;
        if (schreiben) {
            CopyMem(bio_puffer + off * 512, p, n * 512);
            if (EFI_ERROR(uefi_call_wrapper(b->WriteBlocks, 5, b, b->Media->MediaId, (EFI_LBA)nb, (UINTN)bs, bio_puffer))) return -1;
        } else CopyMem(p, bio_puffer + off * 512, n * 512);
        p += n * 512; lba += n; count -= n;
    }
    return 0;
}
static UINT64 bio_512(EFI_BLOCK_IO* b) { return ((UINT64)b->Media->LastBlock + 1) * (b->Media->BlockSize / 512 ? b->Media->BlockSize / 512 : 1); }

/* Rueckgabe: DE_ZIEL, oder -1 (kein BlockIO/kein Medium), -2 (Sektorgroesse nicht unterstuetzt). */
int dp_efi_ziel_setzen(EFI_HANDLE partition) {
    EFI_GUID g = EFI_BLOCK_IO_PROTOCOL_GUID;
    EFI_BLOCK_IO* b = NULL;
    de_ziel = NULL; de_cache_n = 0;
    if (EFI_ERROR(uefi_call_wrapper(BS->HandleProtocol, 3, partition, &g, (void**)&b)) || !b || !b->Media || !b->Media->MediaPresent) return -1;
    if (b->Media->BlockSize < 512 || b->Media->BlockSize % 512 || b->Media->BlockSize > BIO_PUFFER) return -2;
    if (!de_cache) de_cache = AllocatePool(DE_CACHE_SEKT * 512);
    if (!de_cache) return -1;
    de_ziel = b;
    return DE_ZIEL;
}
void dp_efi_ziel_frei(void) { de_ziel = NULL; de_cache_n = 0; if (de_cache) { FreePool(de_cache); de_cache = NULL; } }
int dp_efi_ziel_schreibgeschuetzt(void) { return de_ziel ? (de_ziel->Media->ReadOnly ? 1 : 0) : 1; }

static int ziel_lesen(uint32_t lba, uint32_t count, void* buf) {
    UINT64 gesamt = bio_512(de_ziel);
    if ((UINT64)lba + count > gesamt) return -1;
    UINT8* aus = buf;
    while (count) {
        if (count > DE_CACHE_SEKT) {   /* grosse Zugriffe am Cache vorbei */
            return bio_rw(de_ziel, lba, count, aus, 0);
        }
        UINT64 chunk = (UINT64)lba & ~(UINT64)(DE_CACHE_SEKT - 1);
        if (!de_cache_n || de_cache_start != chunk) {
            UINT64 n = gesamt - chunk; if (n > DE_CACHE_SEKT) n = DE_CACHE_SEKT;
            if (bio_rw(de_ziel, chunk, (uint32_t)n, de_cache, 0) != 0) { de_cache_n = 0; return -1; }
            de_cache_start = chunk; de_cache_n = (UINTN)n;
        }
        UINTN ab = (UINTN)(lba - chunk), n = de_cache_n - ab;
        if (n > count) n = count;
        CopyMem(aus, de_cache + ab * 512, n * 512);
        aus += n * 512; lba += (uint32_t)n; count -= (uint32_t)n;
    }
    return 0;
}

/* Speicher und Hilfsfunktionen, die kernel/fat32.c und scandisk.c erwarten */
void* kmalloc(size_t n) { return AllocatePool(n); }
void kfree(void* p) { if (p) FreePool(p); }
void timer_lebenszeichen(void) {}
void serial_debug_putc(char c) { (void)c; }

int ata_read_sectors(int drive, uint64_t lba, uint32_t count, void* buf) {
    if (drive == DE_ZIEL) return de_ziel ? ziel_lesen(lba, count, buf) : -1;
    if (drive < 0 || (UINTN)drive >= de_n) return -1;
    return bio_rw(de_bio[drive], lba, count, buf, 0);
}
int ata_write_sectors(int drive, uint64_t lba, uint32_t count, const void* buf) {
    if (drive == DE_ZIEL) {
        if (!de_ziel || de_ziel->Media->ReadOnly) return -1;
        if ((UINT64)lba + count > bio_512(de_ziel)) return -1;
        de_cache_n = 0;
        if (bio_rw(de_ziel, lba, count, (void*)buf, 1) != 0) return -1;
        uefi_call_wrapper(de_ziel->FlushBlocks, 1, de_ziel);
        return 0;
    }
    if (drive < 0 || (UINTN)drive >= de_n) return -1;
    EFI_BLOCK_IO* b = de_bio[drive];
    if (b->Media->ReadOnly) return -1;
    if (bio_rw(b, lba, count, (void*)buf, 1) != 0) return -1;
    uefi_call_wrapper(b->FlushBlocks, 1, b);
    return 0;
}

/* ---------- Backend ---------- */
void dpb_puts(const char* t) {
    CHAR16 w[2]; 
    for (; *t; t++) {
        if (*t == '\n') Print(L"\n"); else { w[0] = (unsigned char)*t; w[1] = 0; Print(L"%s", w); }
    }
}

static void platten_suchen(void) {
    EFI_GUID g = EFI_BLOCK_IO_PROTOCOL_GUID;
    UINTN n = 0; EFI_HANDLE* h = NULL;
    de_n = 0;
    if (EFI_ERROR(uefi_call_wrapper(BS->LocateHandleBuffer, 5, ByProtocol, &g, NULL, &n, &h)) || !h) return;
    for (UINTN i = 0; i < n && de_n < DE_MAX; i++) {
        EFI_BLOCK_IO* b;
        if (EFI_ERROR(uefi_call_wrapper(BS->HandleProtocol, 3, h[i], &g, (void**)&b)) || !b || !b->Media) continue;
        if (b->Media->LogicalPartition || !b->Media->MediaPresent) continue;
        de_handle[de_n] = h[i]; de_bio[de_n] = b; de_n++;
    }
    FreePool(h);
}

static EFI_DEVICE_PATH* dp_pfad(EFI_HANDLE h) {
    EFI_GUID g = DEVICE_PATH_PROTOCOL; EFI_DEVICE_PATH* p = NULL;
    if (EFI_ERROR(uefi_call_wrapper(BS->HandleProtocol, 3, h, &g, (void**)&p))) return NULL;
    return p;
}
static UINTN dp_laenge_ohne_ende(EFI_DEVICE_PATH* p) {
    UINTN l = 0;
    while (!(p->Type == 0x7F && p->SubType == 0xFF)) { UINTN nl = p->Length[0] | (p->Length[1] << 8); if (nl < 4) break; l += nl; p = (EFI_DEVICE_PATH*)((UINT8*)p + nl); }
    return l;
}
/* Startsektor der eigenen Partition (HARDDRIVE-Knoten im Geraetepfad) */
static UINT64 eigener_start(void) {
    EFI_DEVICE_PATH* p = de_eigenes ? dp_pfad(de_eigenes) : NULL;
    while (p && !(p->Type == 0x7F && p->SubType == 0xFF)) {
        if (p->Type == 4 && p->SubType == 1) return ((HARDDRIVE_DEVICE_PATH*)p)->PartitionStart;
        UINTN nl = p->Length[0] | (p->Length[1] << 8); if (nl < 4) break;
        p = (EFI_DEVICE_PATH*)((UINT8*)p + nl);
    }
    return (UINT64)-1;
}
static int eigene_platte(UINTN i) {
    EFI_DEVICE_PATH* d = dp_pfad(de_handle[i]); EFI_DEVICE_PATH* e = de_eigenes ? dp_pfad(de_eigenes) : NULL;
    if (!d || !e) return 0;
    UINTN l = dp_laenge_ohne_ende(d);
    return l > 0 && CompareMem(d, e, l) == 0;
}

int dpb_bestaetigung(int stufe) { (void)stufe; return 1; }

int dpb_platten(struct dp_platte* out, int max) {
    platten_suchen();
    int n = 0;
    for (UINTN i = 0; i < de_n && n < max; i++) {
        struct dp_platte* p = &out[n++];
        const char* pre = "disk"; int k = 0; while (pre[k]) { p->name[k] = pre[k]; k++; }
        p->name[k++] = (char)('0' + (int)i / 10 % 10); p->name[k++] = (char)('0' + (int)i % 10); p->name[k] = 0;
        p->sektoren = bio_512(de_bio[i]);        /* 512-Byte-Einheiten wie im Kernel */
        p->sektorgroesse = 512;
        p->nativ = de_bio[i]->Media->BlockSize;
        p->drive = (int)i;
        p->ist_system = eigene_platte(i);
    }
    return n;
}

int dpb_partition_belegt(const struct dp_platte* p, uint64_t start_lba, char* grund, int max) {
    UINT32 f = de_bio[p->drive]->Media->BlockSize / 512; if (!f) f = 1;
    if (p->ist_system && eigener_start() != (UINT64)-1 && eigener_start() * f == start_lba) {
        const char* t = "das ist die eigene Systempartition (von hier wurde der Bootmanager gestartet)";
        int i = 0; while (t[i] && i < max - 1) { grund[i] = t[i]; i++; } grund[i] = 0;
        return 1;
    }
    if (de_bio[p->drive]->Media->ReadOnly) {
        const char* t = "der Datentraeger ist schreibgeschuetzt";
        int i = 0; while (t[i] && i < max - 1) { grund[i] = t[i]; i++; } grund[i] = 0;
        return 1;
    }
    return 0;
}

int dpb_assign(const struct dp_platte* p, uint64_t s, char b, char* m, int max) { (void)p; (void)s; (void)b; (void)m; (void)max; return -1; }
int dpb_remove(char b, char* m, int max) { (void)b; (void)m; (void)max; return -1; }
void dpb_list_volume(void) { dpb_puts("Hier gibt es keine Laufwerksbuchstaben - 'vols' (ausserhalb von diskpart) zeigt die Dateisysteme.\n"); }

/* Firmware-Treiber mit den Platten neu verbinden, damit neue Partitionen/Dateisysteme als Laufwerke auftauchen. */
void dpb_rescan(void) {
    platten_suchen();
    for (UINTN i = 0; i < de_n; i++) uefi_call_wrapper(BS->ConnectController, 4, de_handle[i], NULL, NULL, TRUE);
}

/* gpt.c: echte Sektorgroesse (die GPT steht in Sektor 1 des Datentraegers, bei 4Kn also bei Byte 4096) */
uint32_t blockdev_nativ_sektor(int drive) {
    if (drive == DE_ZIEL) return de_ziel ? de_ziel->Media->BlockSize : 512;
    if (drive < 0 || (UINTN)drive >= de_n) return 512;
    return de_bio[drive]->Media->BlockSize;
}
