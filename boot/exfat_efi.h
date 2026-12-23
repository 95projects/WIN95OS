/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * exFAT fuer Loader (bootx64.c) und Bootmanager (bootmgr.c) - nur lesend.
 *
 * Installationsart "EFI + exFAT": die EFI-Systempartition (FAT32) enthaelt nur die Startdateien, KERNEL.BIN,
 * KERNEL.SUM und alles andere liegen auf einer exFAT-Partition DESSELBEN Datentraegers. UEFI-Firmware kann exFAT
 * in der Regel nicht lesen; deshalb bringen Loader und Bootmanager mit kernel/exfat.c (EXFAT_EXTERN) einen eigenen
 * Leser mit. Er stellt die Partition als gewoehnliches EFI_FILE_PROTOCOL bereit, so dass der vorhandene Code
 * (Open/Read/GetInfo/Close) unveraendert damit arbeitet. Der Loader bindet nur lesend ein (EFI_WRITE_PROTECTED).
 * Nov 2026: Mit EXF_SCHREIBEN (Bootmanager) auch schreibend - Anlegen, Schreiben, Loeschen, Umbenennen, Groesse setzen;
 * damit gehen dessen Rettungsfunktionen (Pruefsumme erneuern, Sicherung zurueckspielen) auch bei "EFI + exFAT".
 *
 * Genau einmal pro EFI-Programm einbinden (definiert ex_ext_* fuer kernel/exfat.c).
 */
#ifndef EXFAT_EFI_H
#define EXFAT_EFI_H

#include "../kernel/exfat.h"

#define EXF_MAX_VOL 8
#ifndef EXF_DISKPART_VERSATZ
#define EXF_DISKPART_VERSATZ 1000   /* muss zu MKFS_EXFAT_VERSATZ in kernel/mkfs_fat32.c passen */
#endif
#define EXF_PUFFER_SEK 64

static EFI_BLOCK_IO_PROTOCOL* exf_bio[EXF_MAX_VOL];
static struct exfat_vol* exf_vol[EXF_MAX_VOL];
static EFI_HANDLE exf_handle[EXF_MAX_VOL];
static int exf_anzahl;
static UINT8* exf_puffer;   /* seitenausgerichtet (IoAlign der Firmware) */

#ifdef EXF_MIT_DISKPART
/* Bootmanager: diskpart "format fs=exfat" schreibt ueber dessen Plattenzugriff (boot/diskpart_efi.c); die Laufwerks-
 * nummern kommen dort mit EXF_DISKPART_VERSATZ an (siehe mkfs_formatieren). Die eingebundenen Partitionen bleiben
 * nur lesbar. */
int ata_read_sectors(int drive, uint64_t lba, uint32_t count, void* buf);
int ata_write_sectors(int drive, uint64_t lba, uint32_t count, const void* buf);
#endif
/* exfat.c zaehlt in 512-Byte-Einheiten; die Partition kann echte Bloecke zu 4096 Byte haben ("4Kn", Nov 2026).
 * exf_rw() rechnet um: ganze Bloecke gehen am Stueck ueber exf_puffer, angeschnittene werden gelesen, geaendert und
 * zurueckgeschrieben. */
static int exf_puffer_holen(void) {
    if (exf_puffer) return 0;
    EFI_PHYSICAL_ADDRESS a = 0;
    if (EFI_ERROR(uefi_call_wrapper(BS->AllocatePages, 4, AllocateAnyPages, EfiLoaderData,
                                    (EXF_PUFFER_SEK * 512) / 4096, &a))) return -1;
    exf_puffer = (UINT8*)(UINTN)a;
    return 0;
}
static int exf_rw(EFI_BLOCK_IO_PROTOCOL* b, uint64_t lba, uint32_t n, UINT8* p, int schreiben) {
    UINT32 bs = b->Media->BlockSize, f = bs / 512;
    if (bs < 512 || bs % 512 || bs > EXF_PUFFER_SEK * 512) return -1;
    while (n) {
        UINT64 nb = lba / f; UINT32 off = (UINT32)(lba % f), k;   /* k: 512er-Einheiten in diesem Schritt */
        if (off == 0 && n >= f) { k = n - n % f; if (k > EXF_PUFFER_SEK) k = EXF_PUFFER_SEK - EXF_PUFFER_SEK % f; }
        else { k = f - off; if (k > n) k = n; }
        UINT32 bloecke = (off + k + f - 1) / f;
        if (nb + bloecke - 1 > b->Media->LastBlock) return -1;
        int ganz = (off == 0 && k % f == 0);
        if (!schreiben || !ganz)
            if (EFI_ERROR(uefi_call_wrapper(b->ReadBlocks, 5, b, b->Media->MediaId, (EFI_LBA)nb, (UINTN)bloecke * bs, exf_puffer))) return -1;
        if (schreiben) {
            CopyMem(exf_puffer + off * 512, p, (UINTN)k * 512);
            if (EFI_ERROR(uefi_call_wrapper(b->WriteBlocks, 5, b, b->Media->MediaId, (EFI_LBA)nb, (UINTN)bloecke * bs, exf_puffer))) return -1;
        } else CopyMem(p, exf_puffer + off * 512, (UINTN)k * 512);
        p += (UINTN)k * 512; lba += k; n -= k;
    }
    return 0;
}
int ex_ext_lesen(int drive, uint64_t lba, uint32_t n, void* buf) {
#ifdef EXF_MIT_DISKPART
    if (drive >= EXF_DISKPART_VERSATZ) return ata_read_sectors(drive - EXF_DISKPART_VERSATZ, lba, n, buf);
#endif
    if (drive < 0 || drive >= exf_anzahl || exf_puffer_holen()) return -1;
    return exf_rw(exf_bio[drive], lba, n, (UINT8*)buf, 0);
}
int ex_ext_schreiben(int drive, uint64_t lba, uint32_t n, const void* buf) {
#ifdef EXF_MIT_DISKPART
    if (drive >= EXF_DISKPART_VERSATZ) return ata_write_sectors(drive - EXF_DISKPART_VERSATZ, lba, n, buf);
#endif
#ifdef EXF_SCHREIBEN
    if (drive < 0 || drive >= exf_anzahl || exf_puffer_holen()) return -1;
    if (exf_bio[drive]->Media->ReadOnly) return -1;
    return exf_rw(exf_bio[drive], lba, n, (UINT8*)buf, 1);
#else
    (void)drive; (void)lba; (void)n; (void)buf; return -1;
#endif
}
void* ex_ext_alloc(uint64_t n) {
    void* p = 0;
    if (EFI_ERROR(uefi_call_wrapper(BS->AllocatePool, 3, EfiLoaderData, (UINTN)n, &p))) return 0;
    SetMem(p, (UINTN)n, 0);
    return p;
}
void ex_ext_frei(void* p) { if (p) uefi_call_wrapper(BS->FreePool, 1, p); }

/* ───── Datei-/Ordnerobjekt ───── */
struct exf_datei {
    EFI_FILE_PROTOCOL p;      /* muss vorne stehen */
    int vol;
    struct exfat_obj o;
    UINT64 pos;
    UINT32 zustand;           /* Ordner: Lesestelle fuer exfat_naechster() */
    char pfad[260];           /* ab Stamm, ohne fuehrenden '\' */
    char name[256];
};

static void exf_fat_zeit(UINT16 d, UINT16 z, EFI_TIME* t) {
    SetMem(t, sizeof(*t), 0);
    t->Year = (UINT16)(1980 + (d >> 9)); t->Month = (UINT8)((d >> 5) & 15); t->Day = (UINT8)(d & 31);
    t->Hour = (UINT8)(z >> 11); t->Minute = (UINT8)((z >> 5) & 63); t->Second = (UINT8)((z & 31) * 2);
    if (!t->Month) t->Month = 1;
    if (!t->Day) t->Day = 1;
    t->TimeZone = EFI_UNSPECIFIED_TIMEZONE;
}

/* EFI_FILE_INFO fuellen. 0 = ok, sonst noetige Groesse in *gr */
static EFI_STATUS exf_info(const struct exfat_obj* o, const char* name, UINTN* gr, void* buf) {
    UINTN l = 0; while (name[l]) l++;
    UINTN noetig = SIZE_OF_EFI_FILE_INFO + (l + 1) * sizeof(CHAR16);
    if (*gr < noetig) { *gr = noetig; return EFI_BUFFER_TOO_SMALL; }
    EFI_FILE_INFO* fi = (EFI_FILE_INFO*)buf;
    SetMem(fi, noetig, 0);
    fi->Size = noetig;
    fi->FileSize = (o->attr & 0x10) ? 0 : o->laenge;
    fi->PhysicalSize = fi->FileSize;
    exf_fat_zeit(o->datum, o->zeit, &fi->ModificationTime);
    fi->CreateTime = fi->ModificationTime; fi->LastAccessTime = fi->ModificationTime;
#ifdef EXF_SCHREIBEN
    fi->Attribute = (o->attr & 0x37);
#else
    fi->Attribute = (o->attr & 0x37) | EFI_FILE_READ_ONLY;   /* nur lesend eingebunden */
#endif
    for (UINTN i = 0; i < l; i++) fi->FileName[i] = (CHAR16)(UINT8)name[i];
    fi->FileName[l] = 0;
    *gr = noetig;
    return EFI_SUCCESS;
}

static EFI_FILE_PROTOCOL exf_vorlage;
static struct exf_datei* exf_neu(int vol) {
    struct exf_datei* d = (struct exf_datei*)ex_ext_alloc(sizeof(struct exf_datei));
    if (!d) return 0;
    d->p = exf_vorlage; d->vol = vol;
    return d;
}

static EFI_STATUS __attribute__((ms_abi)) exf_open(EFI_FILE_PROTOCOL* This, EFI_FILE_PROTOCOL** Neu, CHAR16* Name, UINT64 Modus, UINT64 Attr) {
    (void)Attr;
    struct exf_datei* d = (struct exf_datei*)This;
    if (!Neu || !Name) return EFI_INVALID_PARAMETER;
    /* Pfad zusammensetzen: absolut ab '\', sonst relativ zum Ordner This; "." und ".." aufloesen */
    char voll[520]; UINTN p = 0;
    if (Name[0] != L'\\') { for (UINTN i = 0; d->pfad[i] && p < 258; i++) voll[p++] = d->pfad[i]; if (p) voll[p++] = '\\'; }
    for (UINTN i = 0; Name[i] && p < 518; i++) { CHAR16 c = Name[i]; voll[p++] = c == L'/' ? '\\' : (c < 256 ? (char)c : '?'); }
    voll[p] = 0;
    char norm[260]; UINTN n = 0; UINTN i = 0;
    while (voll[i]) {
        while (voll[i] == '\\') i++;
        if (!voll[i]) break;
        UINTN s = i; while (voll[i] && voll[i] != '\\') i++;
        UINTN l = i - s;
        if (l == 1 && voll[s] == '.') continue;
        if (l == 2 && voll[s] == '.' && voll[s + 1] == '.') { while (n > 0 && norm[n - 1] != '\\') n--; if (n > 0) n--; continue; }
        if (n + l + 2 >= sizeof norm) return EFI_INVALID_PARAMETER;
        if (n) norm[n++] = '\\';
        for (UINTN k = 0; k < l; k++) norm[n++] = voll[s + k];
    }
    norm[n] = 0;
    struct exfat_obj o;
#ifdef EXF_SCHREIBEN
    if (exfat_suchen(exf_vol[d->vol], norm, &o) != 0) {
        if (!(Modus & EFI_FILE_MODE_CREATE) || n == 0) return EFI_NOT_FOUND;
        /* anlegen: Elternordner suchen, Name = letzter Teil */
        UINTN b = n; while (b > 0 && norm[b - 1] != '\\') b--;
        char eltern[260]; UINTN e = b ? b - 1 : 0;
        for (UINTN k = 0; k < e; k++) eltern[k] = norm[k];
        eltern[e] = 0;
        struct exfat_obj eo;
        if (exfat_suchen(exf_vol[d->vol], eltern, &eo) != 0 || !(eo.attr & 0x10)) return EFI_NOT_FOUND;
        if (exfat_anlegen(exf_vol[d->vol], &eo, norm + b, (Attr & EFI_FILE_DIRECTORY) ? 1 : 0, &o) != 0) return EFI_VOLUME_FULL;
        exfat_sync(exf_vol[d->vol]);
    }
    if ((Modus & EFI_FILE_MODE_WRITE) && exf_bio[d->vol]->Media->ReadOnly) return EFI_WRITE_PROTECTED;
#else
    if (exfat_suchen(exf_vol[d->vol], norm, &o) != 0) return (Modus & EFI_FILE_MODE_CREATE) ? EFI_WRITE_PROTECTED : EFI_NOT_FOUND;
    if (Modus & EFI_FILE_MODE_WRITE) return EFI_WRITE_PROTECTED;
#endif
    struct exf_datei* x = exf_neu(d->vol);
    if (!x) return EFI_OUT_OF_RESOURCES;
    x->o = o;
    for (UINTN k = 0; k <= n; k++) x->pfad[k] = norm[k];
    UINTN b = n; while (b > 0 && norm[b - 1] != '\\') b--;
    UINTN k = 0; for (; norm[b + k] && k < 255; k++) x->name[k] = norm[b + k];
    x->name[k] = 0;
    *Neu = &x->p;
    return EFI_SUCCESS;
}
#ifdef EXF_SCHREIBEN
static EFI_STATUS __attribute__((ms_abi)) exf_close(EFI_FILE_PROTOCOL* This) {
    struct exf_datei* d = (struct exf_datei*)This;
    exfat_sync(exf_vol[d->vol]);
    ex_ext_frei(This); return EFI_SUCCESS;
}
static EFI_STATUS __attribute__((ms_abi)) exf_delete(EFI_FILE_PROTOCOL* This) {
    struct exf_datei* d = (struct exf_datei*)This;
    int r = d->pfad[0] ? exfat_loeschen(exf_vol[d->vol], &d->o) : -1;   /* den Stammordner nicht */
    exfat_sync(exf_vol[d->vol]);
    ex_ext_frei(This);
    return r == 0 ? EFI_SUCCESS : EFI_WARN_DELETE_FAILURE;
}
#else
static EFI_STATUS __attribute__((ms_abi)) exf_close(EFI_FILE_PROTOCOL* This) { ex_ext_frei(This); return EFI_SUCCESS; }
static EFI_STATUS __attribute__((ms_abi)) exf_delete(EFI_FILE_PROTOCOL* This) { ex_ext_frei(This); return EFI_WARN_DELETE_FAILURE; }
#endif
static EFI_STATUS __attribute__((ms_abi)) exf_read(EFI_FILE_PROTOCOL* This, UINTN* Groesse, VOID* Puffer) {
    struct exf_datei* d = (struct exf_datei*)This;
    if (!Groesse) return EFI_INVALID_PARAMETER;
    if (d->o.attr & 0x10) {   /* Ordner: naechster Eintrag als EFI_FILE_INFO */
        UINT32 z = d->zustand; char nm[256]; struct exfat_obj k;
        if (exfat_naechster(exf_vol[d->vol], &d->o, &z, nm, sizeof nm, &k) != 0) { *Groesse = 0; return EFI_SUCCESS; }
        EFI_STATUS st = exf_info(&k, nm, Groesse, Puffer);
        if (st == EFI_SUCCESS) d->zustand = z;
        return st;
    }
    if (d->pos >= d->o.laenge) { *Groesse = 0; return EFI_SUCCESS; }
    UINT8* q = (UINT8*)Puffer; UINTN fertig = 0, soll = *Groesse;
    while (fertig < soll) {
        UINTN k = soll - fertig; if (k > 0x10000000) k = 0x10000000;
        int r = exfat_lesen(exf_vol[d->vol], &d->o, d->pos, q + fertig, (uint32_t)k);
        if (r < 0) { *Groesse = fertig; return EFI_DEVICE_ERROR; }
        if (r == 0) break;
        fertig += (UINTN)r; d->pos += (UINT64)r;
    }
    *Groesse = fertig;
    return EFI_SUCCESS;
}
static EFI_STATUS __attribute__((ms_abi)) exf_write(EFI_FILE_PROTOCOL* This, UINTN* Groesse, VOID* Puffer) {
#ifdef EXF_SCHREIBEN
    struct exf_datei* d = (struct exf_datei*)This;
    if (!Groesse) return EFI_INVALID_PARAMETER;
    if (d->o.attr & 0x10) return EFI_UNSUPPORTED;
    if (exf_bio[d->vol]->Media->ReadOnly) { *Groesse = 0; return EFI_WRITE_PROTECTED; }
    const UINT8* q = (const UINT8*)Puffer; UINTN fertig = 0, soll = *Groesse;
    while (fertig < soll) {
        UINTN k = soll - fertig; if (k > 0x10000000) k = 0x10000000;
        int r = exfat_schreiben(exf_vol[d->vol], &d->o, d->pos, q + fertig, (uint32_t)k);
        if (r <= 0) { *Groesse = fertig; return r < 0 ? EFI_DEVICE_ERROR : EFI_VOLUME_FULL; }
        fertig += (UINTN)r; d->pos += (UINT64)r;
    }
    *Groesse = fertig;
    return EFI_SUCCESS;
#else
    (void)This; (void)Puffer; if (Groesse) *Groesse = 0; return EFI_WRITE_PROTECTED;
#endif
}
static EFI_STATUS __attribute__((ms_abi)) exf_getpos(EFI_FILE_PROTOCOL* This, UINT64* Pos) {
    struct exf_datei* d = (struct exf_datei*)This;
    if (d->o.attr & 0x10) return EFI_UNSUPPORTED;
    *Pos = d->pos; return EFI_SUCCESS;
}
static EFI_STATUS __attribute__((ms_abi)) exf_setpos(EFI_FILE_PROTOCOL* This, UINT64 Pos) {
    struct exf_datei* d = (struct exf_datei*)This;
    if (d->o.attr & 0x10) { if (Pos) return EFI_UNSUPPORTED; d->zustand = 0; return EFI_SUCCESS; }
    d->pos = Pos == 0xFFFFFFFFFFFFFFFFULL ? d->o.laenge : Pos;
    return EFI_SUCCESS;
}
static EFI_STATUS __attribute__((ms_abi)) exf_getinfo(EFI_FILE_PROTOCOL* This, EFI_GUID* Typ, UINTN* Groesse, VOID* Puffer) {
    struct exf_datei* d = (struct exf_datei*)This;
    EFI_GUID fi = EFI_FILE_INFO_ID, fsi = EFI_FILE_SYSTEM_INFO_ID, lab = EFI_FILE_SYSTEM_VOLUME_LABEL_ID;
    if (!Typ || !Groesse) return EFI_INVALID_PARAMETER;
    if (CompareGuid(Typ, &fi) == 0) return exf_info(&d->o, d->name, Groesse, Puffer);
    char bz[32]; bz[0] = 0; exfat_bezeichnung(exf_vol[d->vol], bz, sizeof bz);
    UINTN l = 0; while (bz[l]) l++;
    if (CompareGuid(Typ, &fsi) == 0) {
        UINTN noetig = SIZE_OF_EFI_FILE_SYSTEM_INFO + (l + 1) * sizeof(CHAR16);
        if (*Groesse < noetig) { *Groesse = noetig; return EFI_BUFFER_TOO_SMALL; }
        EFI_FILE_SYSTEM_INFO* f = (EFI_FILE_SYSTEM_INFO*)Puffer;
        uint64_t ges = 0, frei = 0; exfat_platz(exf_vol[d->vol], &ges, &frei);
#ifdef EXF_SCHREIBEN
        f->Size = noetig; f->ReadOnly = exf_bio[d->vol]->Media->ReadOnly ? TRUE : FALSE; f->VolumeSize = ges; f->FreeSpace = frei; f->BlockSize = exfat_cluster_bytes(exf_vol[d->vol]);
#else
        f->Size = noetig; f->ReadOnly = TRUE; f->VolumeSize = ges; f->FreeSpace = frei; f->BlockSize = exfat_cluster_bytes(exf_vol[d->vol]);
#endif
        for (UINTN i = 0; i < l; i++) f->VolumeLabel[i] = (CHAR16)(UINT8)bz[i];
        f->VolumeLabel[l] = 0;
        *Groesse = noetig; return EFI_SUCCESS;
    }
    if (CompareGuid(Typ, &lab) == 0) {
        UINTN noetig = (l + 1) * sizeof(CHAR16);
        if (*Groesse < noetig) { *Groesse = noetig; return EFI_BUFFER_TOO_SMALL; }
        CHAR16* q = (CHAR16*)Puffer; for (UINTN i = 0; i < l; i++) q[i] = (CHAR16)(UINT8)bz[i];
        q[l] = 0; *Groesse = noetig; return EFI_SUCCESS;
    }
    return EFI_UNSUPPORTED;
}
static EFI_STATUS __attribute__((ms_abi)) exf_setinfo(EFI_FILE_PROTOCOL* This, EFI_GUID* Typ, UINTN Groesse, VOID* Puffer) {
#ifdef EXF_SCHREIBEN
    /* EFI_FILE_INFO: Groesse (Dateien) und Name (Umbenennen im selben Ordner); Zeiten/Attribute werden uebergangen */
    struct exf_datei* d = (struct exf_datei*)This;
    EFI_GUID fi_g = EFI_FILE_INFO_ID;
    if (!Typ || !Puffer || CompareGuid(Typ, &fi_g) != 0 || Groesse < SIZE_OF_EFI_FILE_INFO) return EFI_UNSUPPORTED;
    if (exf_bio[d->vol]->Media->ReadOnly) return EFI_WRITE_PROTECTED;
    EFI_FILE_INFO* fi = (EFI_FILE_INFO*)Puffer;
    struct exfat_vol* v = exf_vol[d->vol];
    if (!(d->o.attr & 0x10) && fi->FileSize != d->o.laenge) {
        if (exfat_laenge_setzen(v, &d->o, fi->FileSize) != 0) return EFI_VOLUME_FULL;
        if (d->pos > d->o.laenge) d->pos = d->o.laenge;
    }
    char nm[256]; UINTN l = 0;
    for (; fi->FileName[l] && l < 255; l++) nm[l] = fi->FileName[l] < 256 ? (char)fi->FileName[l] : '_';
    nm[l] = 0;
    int gleich = 1; for (UINTN i = 0; i <= l; i++) if (nm[i] != d->name[i]) { gleich = 0; break; }
    if (l && !gleich && d->pfad[0]) {
        char eltern[260]; UINTN b = 0; while (d->pfad[b]) b++;
        while (b > 0 && d->pfad[b - 1] != '\\') b--;
        UINTN e = b ? b - 1 : 0; for (UINTN k = 0; k < e; k++) eltern[k] = d->pfad[k];
        eltern[e] = 0;
        struct exfat_obj eo;
        if (exfat_suchen(v, eltern, &eo) != 0) return EFI_NOT_FOUND;
        if (exfat_umbenennen(v, &eo, &d->o, nm) != 0) return EFI_ACCESS_DENIED;
        for (UINTN k = 0; k <= l; k++) d->name[k] = nm[k];
        UINTN p = b; for (UINTN k = 0; k <= l && p < 259; k++) d->pfad[p++] = nm[k];
        d->pfad[259] = 0;
    }
    exfat_sync(v);
    return EFI_SUCCESS;
#else
    (void)This; (void)Typ; (void)Groesse; (void)Puffer; return EFI_WRITE_PROTECTED;
#endif
}
static EFI_STATUS __attribute__((ms_abi)) exf_flush(EFI_FILE_PROTOCOL* This) {
#ifdef EXF_SCHREIBEN
    exfat_sync(exf_vol[((struct exf_datei*)This)->vol]);
#else
    (void)This;
#endif
    return EFI_SUCCESS;
}

static void exf_vorlage_fuellen(void) {
    if (exf_vorlage.Open) return;
    exf_vorlage.Revision = EFI_FILE_PROTOCOL_REVISION;
    exf_vorlage.Open = (EFI_FILE_OPEN)exf_open;
    exf_vorlage.Close = (EFI_FILE_CLOSE)exf_close;
    exf_vorlage.Delete = (EFI_FILE_DELETE)exf_delete;
    exf_vorlage.Read = (EFI_FILE_READ)exf_read;
    exf_vorlage.Write = (EFI_FILE_WRITE)exf_write;
    exf_vorlage.GetPosition = (EFI_FILE_GET_POSITION)exf_getpos;
    exf_vorlage.SetPosition = (EFI_FILE_SET_POSITION)exf_setpos;
    exf_vorlage.GetInfo = (EFI_FILE_GET_INFO)exf_getinfo;
    exf_vorlage.SetInfo = (EFI_FILE_SET_INFO)exf_setinfo;
    exf_vorlage.Flush = (EFI_FILE_FLUSH)exf_flush;
}

/* Stammordner von Volume i als EFI_FILE */
static EFI_FILE* exf_stamm(int i) {
    exf_vorlage_fuellen();
    struct exf_datei* d = exf_neu(i);
    if (!d) return 0;
    exfat_stammordner(exf_vol[i], &d->o);
    return &d->p;
}

/* ───── Simple File System auf dem Partitions-Handle (fuer den Bootmanager: Laufwerksliste, Shell) ───── */
struct exf_sfs { EFI_SIMPLE_FILE_SYSTEM_PROTOCOL p; int vol; };
static EFI_STATUS __attribute__((ms_abi)) exf_openvolume(EFI_SIMPLE_FILE_SYSTEM_PROTOCOL* This, EFI_FILE_PROTOCOL** Root) {
    struct exf_sfs* s = (struct exf_sfs*)This;
    EFI_FILE* r = exf_stamm(s->vol);
    if (!r) return EFI_OUT_OF_RESOURCES;
    *Root = r; return EFI_SUCCESS;
}

/* Geraetepfad bis vor den HD()-Knoten (= der Datentraeger); Laenge in Byte, 0 = kein HD()-Knoten */
static UINTN exf_platten_praefix(EFI_DEVICE_PATH* dp, HARDDRIVE_DEVICE_PATH** hd_out) {
    UINT8* anfang = (UINT8*)dp;
    while (dp && !IsDevicePathEnd(dp)) {
        if (DevicePathType(dp) == MEDIA_DEVICE_PATH && DevicePathSubType(dp) == MEDIA_HARDDRIVE_DP) {
            if (hd_out) *hd_out = (HARDDRIVE_DEVICE_PATH*)dp;
            return (UINTN)((UINT8*)dp - anfang);
        }
        dp = NextDevicePathNode(dp);
    }
    return 0;
}

/* Alle exFAT-Partitionen einbinden (nur einmal). nur_platte != NULL: nur Partitionen desselben Datentraegers wie
 * dieses Handle. installieren = 1: zusaetzlich Simple File System auf dem Handle anbieten (falls es dort keins gibt). */
static void exf_einbinden(EFI_HANDLE nur_platte, int installieren) {
    EFI_GUID bio_g = EFI_BLOCK_IO_PROTOCOL_GUID, sfs_g = EFI_SIMPLE_FILE_SYSTEM_PROTOCOL_GUID;
    UINTN n = 0; EFI_HANDLE* h = 0;
    if (EFI_ERROR(uefi_call_wrapper(BS->LocateHandleBuffer, 5, ByProtocol, &bio_g, NULL, &n, &h)) || !h) return;
    EFI_DEVICE_PATH* eigen_dp = nur_platte ? DevicePathFromHandle(nur_platte) : 0;
    UINTN eigen_l = eigen_dp ? exf_platten_praefix(eigen_dp, 0) : 0;
    static UINT8 s0[4096];
    for (UINTN i = 0; i < n && exf_anzahl < EXF_MAX_VOL; i++) {
        int schon = 0; for (int k = 0; k < exf_anzahl; k++) if (exf_handle[k] == h[i]) schon = 1;
        if (schon) continue;
        EFI_BLOCK_IO_PROTOCOL* b;
        if (EFI_ERROR(uefi_call_wrapper(BS->HandleProtocol, 3, h[i], &bio_g, (void**)&b))) continue;
        if (!b->Media || !b->Media->MediaPresent || (nur_platte && !b->Media->LogicalPartition)   /* auch ein Stick ohne Partitionstabelle */
            || b->Media->BlockSize < 512 || b->Media->BlockSize > 4096 || b->Media->BlockSize % 512) continue;
        if (nur_platte) {
            EFI_DEVICE_PATH* dp = DevicePathFromHandle(h[i]);
            UINTN l = dp ? exf_platten_praefix(dp, 0) : 0;
            if (!l || l != eigen_l || CompareMem(dp, eigen_dp, l) != 0) continue;
        }
        if (EFI_ERROR(uefi_call_wrapper(b->ReadBlocks, 5, b, b->Media->MediaId, (EFI_LBA)0, (UINTN)b->Media->BlockSize, s0))) continue;
        if (!exfat_ist_exfat(s0)) continue;
        int idx = exf_anzahl;
        exf_bio[idx] = b; exf_handle[idx] = h[i]; exf_anzahl++;
        if (exfat_mounten(idx, 0, &exf_vol[idx]) != 0) { exf_anzahl--; continue; }
        if (installieren) {
            void* vorhanden;
            if (EFI_ERROR(uefi_call_wrapper(BS->HandleProtocol, 3, h[i], &sfs_g, &vorhanden))) {
                struct exf_sfs* s = (struct exf_sfs*)ex_ext_alloc(sizeof(struct exf_sfs));
                if (s) {
                    s->p.Revision = EFI_SIMPLE_FILE_SYSTEM_PROTOCOL_REVISION;
                    s->p.OpenVolume = (EFI_VOLUME_OPEN)exf_openvolume;
                    s->vol = idx;
                    EFI_HANDLE hh = h[i];
                    uefi_call_wrapper(BS->InstallProtocolInterface, 4, &hh, &sfs_g, EFI_NATIVE_INTERFACE, &s->p);
                }
            }
        }
    }
    uefi_call_wrapper(BS->FreePool, 1, h);
}

/* Systempartition "EFI + exFAT": erste exFAT-Partition auf dem Datentraeger von 'eigen', die \kernel.bin enthaelt.
 * 1 = gefunden (Stamm, GPT-GUID und Start-LBA gesetzt). */
static int __attribute__((unused)) exf_systempartition(EFI_HANDLE eigen, EFI_FILE** stamm, UINT8 guid[16], UINT64* start) {
    exf_einbinden(eigen, 0);
    EFI_DEVICE_PATH* eigen_dp = DevicePathFromHandle(eigen);
    UINTN eigen_l = eigen_dp ? exf_platten_praefix(eigen_dp, 0) : 0;
    if (!eigen_l) return 0;
    for (int i = 0; i < exf_anzahl; i++) {
        EFI_DEVICE_PATH* dp = DevicePathFromHandle(exf_handle[i]);
        HARDDRIVE_DEVICE_PATH* hd = 0;
        UINTN l = dp ? exf_platten_praefix(dp, &hd) : 0;
        if (!l || l != eigen_l || CompareMem(dp, eigen_dp, l) != 0 || !hd) continue;
        struct exfat_obj o;
        if (exfat_suchen(exf_vol[i], "kernel.bin", &o) != 0 || (o.attr & 0x10)) continue;
        EFI_FILE* r = exf_stamm(i);
        if (!r) return 0;
        *stamm = r;
        for (int k = 0; k < 16; k++) guid[k] = hd->SignatureType == 2 ? hd->Signature[k] : 0;
        *start = hd->PartitionStart;
        return hd->SignatureType == 2 ? 1 : 0;
    }
    return 0;
}

#endif
