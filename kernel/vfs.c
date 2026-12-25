/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "timer.h"
#include "vfs.h"
#include "geraetekrypto.h"
#include "fat32.h"
#include "string.h"
#include "console.h"
#include "netz_vfs.h"
#include "exfat.h"
#include "rofs.h"
#include "ata.h"

/*
 * VFS — Virtual File System
 *
 * Übersetzt Pfade wie "C:\DOCS\README.TXT" in FAT32-Operationen.
 * Phase 3: nur ein Laufwerk (C:), nur FAT32.
 */

static struct vfs_file open_files[VFS_MAX_OPEN];
static struct vfs_dir  open_dirs[VFS_MAX_DIRS];

/*
 * Sperre gegen einen Nebenlaeufigkeits-Bug (gefunden bei Phase 6,
 * "rawdir zeigt beim ersten Aufruf falsche Daten"):
 *
 * fat32.c benutzt fs.sector_buf/fs.cluster_buf als GEMEINSAME,
 * globale Zwischenspeicher fuer praktisch jede Lese- und
 * Schreiboperation — ohne jede Absicherung. Bei aktivem
 * verdraengendem Multitasking kann ein Task mitten in einem
 * Lesevorgang unterbrochen werden; laeuft in der Zwischenzeit ein
 * anderer Task (z.B. der Explorer im Hintergrund) eine eigene
 * FAT32-Operation, ueberschreibt der denselben Puffer, bevor der
 * erste Task fertig gelesen hat.
 *
 * Einfachste korrekte Absicherung auf einem Einzelkern-System ohne
 * SMP: Interrupts kurz abschalten, waehrend eine Operation laeuft
 * — dann kann ueberhaupt kein Task-Wechsel dazwischenfunken (der
 * hier verwendete Scheduler schaltet ausschliesslich per
 * Timer-Interrupt um). Gleiches Muster wie in keyboard.c bereits
 * etabliert: Flags sichern, cli, arbeiten, nur wenn Interrupts
 * vorher an waren wieder mit sti anschalten.
 *
 * Keine Verschachtelung noetig: keine der gesperrten Funktionen
 * ruft eine andere gesperrte Funktion auf (geprueft).
 */
/* Nicht mehr static — cmd_rawdir() in shell.c braucht dieselbe
 * Sperre, weil es fuer die Rohanzeige absichtlich an vfs.c vorbei
 * direkt fat32.c aufruft. */
uint64_t vfs_lock_flags;

void vfs_lock(void) {
    __asm__ volatile("pushfq; pop %0; cli" : "=r"(vfs_lock_flags));
}

void vfs_unlock(void) {
    if (vfs_lock_flags & 0x200) __asm__ volatile("sti");
}

/* ─── Mehrere Laufwerke (C:, D:, ...) ───
 *
 * fat32.c kennt nur EINEN globalen Zustand (die statische "fs" in
 * fat32.c, erreichbar ueber fat32_get_fs()) — kein Umbau von fat32.c
 * selbst noetig, um mehrere Laufwerke zu unterstuetzen: stattdessen
 * wird der komplette fat32_fs-Zustand (nur ein paar KB, siehe
 * fat32.h) hier zwischengespeichert und vor jeder Operation
 * hinein-/herauskopiert — "welches Laufwerk gerade im globalen fs
 * steht" wechselt, fat32.c selbst merkt den Unterschied nicht. Sicher
 * auf einem Einzelkern-System ohne echte Nebenlaeufigkeit (siehe
 * vfs_lock()-Kommentar oben — genau dieselbe Grundannahme).
 *
 * Vorher: jeder Pfad mit einem ANDEREN Buchstaben als "C" wurde
 * STILLSCHWEIGEND auf C: umgeleitet (resolve_path() ueberlas den
 * Buchstaben nur, benutzte ihn nie) — ein "D:\DATEI.TXT" waere ohne
 * Fehlermeldung als "C:\DATEI.TXT" behandelt worden. */

struct vfs_laufwerk {
    int gemountet;
    char buchstabe;           /* 'C', 'D', ... */
    uint64_t partition_lba;   /* Startsektor der Partition (fuer diskpart: 'ist eingehaengt') */
    int ata_drive;            /* ata_*_sectors()-Laufwerksnummer —
                               * 0-3 echtes ATA, 4+ USB (siehe ata.h) */
    struct fat32_fs fs_stand;   /* eigener Zustand, waehrend ein
                                 * ANDERES Laufwerk aktiv ist */

    /* Netzwerkordner-Plan, Schritt C — Alternative zu ata_drive/
     * fs_stand: statt eines lokalen FAT32-Laufwerks ein Netzwerkordner-
     * Server (netzwerkordner.c) auf einem anderen Rechner. Genau EINES
     * von beidem gilt pro Eintrag (ist_netzlaufwerk entscheidet), nie
     * beides gleichzeitig — ata_drive/fs_stand bleiben bei einem
     * Netzlaufwerk schlicht ungenutzt (0-initialisiert). */
    int ist_netzlaufwerk;
    struct netdev* netz_dev;
    uint8_t netz_ip[4];
    uint16_t netz_port;

    /* exFAT (Nov 2026): ex != 0 -> dieses Laufwerk laeuft ueber exfat.c, fs_stand bleibt ungenutzt */
    struct exfat_vol* ex;
    /* Dez 2026: NTFS/ext2/3/4, nur lesend (rofs.c); ro != 0 -> weder fat32-Zustand noch Schreibzugriff */
    struct rofs_vol* ro;
};

static struct vfs_laufwerk laufwerke[VFS_MAX_LAUFWERKE];
static char esp_umleitung;   /* siehe esp_pfad() */
static int aktives_laufwerk_idx = -1;   /* welcher Eintrag gerade im
                                         * globalen fat32.c-"fs" steht,
                                         * -1 = noch keiner */

void vfs_init(void) {
    memset(open_files, 0, sizeof(open_files));
    memset(open_dirs, 0, sizeof(open_dirs));
    memset(laufwerke, 0, sizeof(laufwerke));
    aktives_laufwerk_idx = -1;
    netz_vfs_init();
}


static int laufwerk_index_finden(char buchstabe) {
    for (int i = 0; i < VFS_MAX_LAUFWERKE; i++) {
        if (laufwerke[i].gemountet && laufwerke[i].buchstabe == buchstabe) return i;
    }
    return -1;
}

/* Dafuer sorgen, dass Laufwerk idx gerade im globalen fat32.c-Zustand
 * steht — kopiert bei Bedarf den vorherigen aktiven Stand weg und den
 * gewuenschten rein. idx muss ein GEMOUNTETER Index sein. */
static void laufwerk_aktivieren(int idx) {
    if (idx == aktives_laufwerk_idx) return;
    if (laufwerke[idx].ro) return;   /* kein fat32-Zustand: den globalen Stand nicht anfassen */
    struct fat32_fs* live = fat32_get_fs();
    if (!live) return;
    if (aktives_laufwerk_idx >= 0) {
        laufwerke[aktives_laufwerk_idx].fs_stand = *live;
    }
    *live = laufwerke[idx].fs_stand;
    aktives_laufwerk_idx = idx;
}

/* Fuer Werkzeuge, die direkt auf dem globalen fat32.c-Zustand arbeiten (scandisk):
 * macht "buchstabe" zum aktiven Laufwerk. Jede spaetere VFS-Operation auf einem
 * anderen Laufwerk schaltet von selbst wieder um. 0 = ok, -1 = nicht gemountet. */
int vfs_laufwerk_fat32_aktivieren(char buchstabe) {
    if (buchstabe >= 'a' && buchstabe <= 'z') buchstabe -= 32;
    vfs_lock();
    int idx = laufwerk_index_finden(buchstabe);
    /* exFAT- und Netzlaufwerke haben keinen fat32-Zustand: NICHT umschalten (frueher wurde ein leerer Stand
     * geladen, und ScanDisk/Defrag arbeiteten danach auf einem fremden FAT32-Laufwerk weiter) */
    int r = idx < 0 ? -1 : (laufwerke[idx].ex || laufwerke[idx].ro || laufwerke[idx].ist_netzlaufwerk) ? -2 : 0;
    if (r == 0) laufwerk_aktivieren(idx);
    vfs_unlock();
    return r;
}

/* Nov 2026: Schreiben auf diesem Laufwerk erlaubt? exFAT: je Datentraeger (exfat_nur_lesen), FAT32: der
 * Schalter des FAT32-Treibers (gilt fuer alle FAT32-Laufwerke gemeinsam), Netzlaufwerk: der Server entscheidet (1). */
int vfs_laufwerk_beschreibbar(char buchstabe) {
    if (buchstabe >= 'a' && buchstabe <= 'z') buchstabe -= 32;
    int idx = laufwerk_index_finden(buchstabe);
    if (idx < 0) return 0;
    if (laufwerke[idx].ist_netzlaufwerk) return 1;
    if (laufwerke[idx].ro) return 0;   /* NTFS/ext: nur lesend */
    if (laufwerke[idx].ex) return !exfat_nur_lesen(laufwerke[idx].ex);
    return fat32_write_enabled();
}
/* TRIM (Dez 2026): freie Bereiche eines Laufwerks der SSD melden (nur auf Befehl). *sektoren = gemeldete 512-Byte-Sektoren.
 * 0 ok; -1 Fehler; -2 Geraet kann kein TRIM (USB, Karte, IDE, Netz, NTFS/ext); -3 Laufwerk verschluesselt (Muster freier
 * Bereiche bliebe sichtbar - wird nicht gemacht); -4 Schreiben gesperrt. */
int vfs_trim(char buchstabe, uint64_t* sektoren) {
    if (sektoren) *sektoren = 0;
    if (buchstabe >= 'a' && buchstabe <= 'z') buchstabe -= 32;
    vfs_lock();
    int idx = laufwerk_index_finden(buchstabe);
    int r = -1;
    if (idx >= 0 && !laufwerke[idx].ist_netzlaufwerk && !laufwerke[idx].ro) {
        if (gk_aktiv && gk_k_status(laufwerke[idx].ata_drive, (uint32_t)laufwerke[idx].partition_lba, 0).code != GK_ST_NORMAL) r = -3;
        else if (laufwerke[idx].ex) r = exfat_nur_lesen(laufwerke[idx].ex) ? -4 : exfat_trim(laufwerke[idx].ex, sektoren);
        else if (!fat32_write_enabled()) r = -4;
        else { laufwerk_aktivieren(idx); r = fat32_trim(sektoren); }
    } else if (idx >= 0) r = -2;
    vfs_unlock();
    return r;
}
/* exFAT-Datentraeger eines Laufwerks (ScanDisk/Defrag), 0 = kein exFAT */
struct exfat_vol* vfs_laufwerk_exfat(char buchstabe) {
    if (buchstabe >= 'a' && buchstabe <= 'z') buchstabe -= 32;
    int idx = laufwerk_index_finden(buchstabe);
    return idx >= 0 ? laufwerke[idx].ex : 0;
}
/* 1 = auf v ist die Datei mit diesem Eintrag (Elternordner p_erster, Eintrag index) gerade geoeffnet (Defrag laesst sie liegen) */
int vfs_ex_offen(struct exfat_vol* v, uint32_t p_erster, uint32_t index) {
    for (int i = 0; i < VFS_MAX_OPEN; i++) {
        struct vfs_file* f = &open_files[i];
        if (!f->in_use || f->drive < 0 || f->drive >= VFS_MAX_LAUFWERKE || laufwerke[f->drive].ex != v) continue;
        if (!f->ex.ist_wurzel && f->ex.p_erster == p_erster && f->ex.index == index) return 1;
    }
    return 0;
}

/* Schreib-Selbsttest ueber das VFS (fuer exFAT; FAT32 hat fat32_write_selftest()): legt "<LW>:\\W95TEST.TMP" an,
 * schreibt 8 KB Muster, liest zurueck, vergleicht und loescht die Datei wieder. 0 = bestanden. */
int vfs_selbsttest_schreiben(char buchstabe) {
    char pfad[] = "C:\\W95TEST.TMP"; pfad[0] = buchstabe;
    static uint8_t a[8192], b[8192];
    for (int i = 0; i < (int)sizeof a; i++) a[i] = (uint8_t)(i * 7 + 13);
    vfs_delete(pfad);
    if (vfs_create(pfad) != 0) return -1;
    int r = -1, fd = vfs_open(pfad);
    if (fd >= 0) {
        if (vfs_write(fd, a, sizeof a) == (int)sizeof a && vfs_seek(fd, 0, 0) == 0 && vfs_read(fd, b, sizeof b) == (int)sizeof b
            && memcmp(a, b, sizeof a) == 0) r = 0;
        vfs_close(fd);
    }
    if (vfs_delete(pfad) != 0) r = -1;
    return r;
}

/* Schreibschutz setzen (an=1) oder aufheben. FAT32: schaltet den gemeinsamen Schalter des Treibers. 0 = ok. */
/* Zahl der offenen Dateien auf diesem Laufwerk (vor dem Formatieren geprueft) */
int vfs_laufwerk_offene(char buchstabe) {
    if (buchstabe >= 'a' && buchstabe <= 'z') buchstabe -= 32;
    int idx = laufwerk_index_finden(buchstabe), n = 0;
    if (idx < 0) return 0;
    for (int i = 0; i < VFS_MAX_OPEN; i++) if (open_files[i].in_use && open_files[i].drive == idx) n++;
    return n;
}

int vfs_laufwerk_schreibschutz(char buchstabe, int an) {
    if (buchstabe >= 'a' && buchstabe <= 'z') buchstabe -= 32;
    int idx = laufwerk_index_finden(buchstabe);
    if (idx < 0 || laufwerke[idx].ist_netzlaufwerk) return -1;
    if (laufwerke[idx].ex) exfat_nur_lesen_setzen(laufwerke[idx].ex, an);
    else fat32_enable_write(!an);
    return 0;
}

int vfs_laufwerk_mounten(char buchstabe, int ata_drive, uint64_t partition_lba) {
    if (laufwerk_index_finden(buchstabe) >= 0) return -1;   /* Buchstabe schon vergeben */

    int idx = -1;
    for (int i = 0; i < VFS_MAX_LAUFWERKE; i++) {
        if (!laufwerke[i].gemountet) { idx = i; break; }
    }
    if (idx < 0) return -1;   /* VFS_MAX_LAUFWERKE erreicht */

    /* exFAT? (Bootsektor mit "EXFAT   ") - eigener Treiber, kein fat32-Zustand */
    {
        static uint8_t bs[512];
        if (ata_read_sectors(ata_drive, partition_lba, 1, bs) == 0 && exfat_ist_exfat(bs)) {
            struct exfat_vol* v = 0;
            if (exfat_mounten(ata_drive, partition_lba, &v) != 0) return -1;
            memset(&laufwerke[idx], 0, sizeof(laufwerke[idx]));
            laufwerke[idx].gemountet = 1;
            laufwerke[idx].buchstabe = buchstabe;
            laufwerke[idx].ata_drive = ata_drive;
            laufwerke[idx].partition_lba = partition_lba;
            laufwerke[idx].ex = v;
            return 0;
        }
    }

    /* NTFS / ext2/3/4 (Dez 2026): eigene Nur-Lese-Treiber */
    {
        struct rofs_vol* rv = 0;
        if (rofs_mounten(ata_drive, partition_lba, &rv) == 0) {
            memset(&laufwerke[idx], 0, sizeof(laufwerke[idx]));
            laufwerke[idx].gemountet = 1;
            laufwerke[idx].buchstabe = buchstabe;
            laufwerke[idx].ata_drive = ata_drive;
            laufwerke[idx].partition_lba = partition_lba;
            laufwerke[idx].ro = rv;
            return 0;
        }
    }

    /* fat32_mount() schreibt direkt in den globalen fat32.c-Zustand —
     * den ggf. aktiven Stand vorher sichern, sonst geht er verloren. */
    if (aktives_laufwerk_idx >= 0) {
        laufwerke[aktives_laufwerk_idx].fs_stand = *fat32_get_fs();
    }
    if (fat32_mount(ata_drive, partition_lba) != 0) {
        aktives_laufwerk_idx = -1;   /* globaler Stand jetzt unbekannt/ungueltig */
        return -1;
    }

    laufwerke[idx].gemountet = 1;
    laufwerke[idx].buchstabe = buchstabe;
    laufwerke[idx].ata_drive = ata_drive;
    laufwerke[idx].partition_lba = partition_lba;
    laufwerke[idx].ist_netzlaufwerk = 0;
    laufwerke[idx].ex = 0;
    laufwerke[idx].ro = 0;
    laufwerke[idx].fs_stand = *fat32_get_fs();
    aktives_laufwerk_idx = idx;
    return 0;
}

int vfs_netzlaufwerk_mounten(char buchstabe, struct netdev* dev, const uint8_t server_ip[4], uint16_t server_port) {
    if (laufwerk_index_finden(buchstabe) >= 0) return -1;   /* Buchstabe schon vergeben */

    int idx = -1;
    for (int i = 0; i < VFS_MAX_LAUFWERKE; i++) {
        if (!laufwerke[i].gemountet) { idx = i; break; }
    }
    if (idx < 0) return -1;   /* VFS_MAX_LAUFWERKE erreicht */

    /* Kein fat32_mount()/aktives_laufwerk_idx-Umschalten noetig — ein
     * Netzlaufwerk hat keinen lokalen fat32_fs-Zustand, siehe struct
     * vfs_laufwerk. */
    memset(&laufwerke[idx], 0, sizeof(laufwerke[idx]));
    laufwerke[idx].gemountet = 1;
    laufwerke[idx].buchstabe = buchstabe;
    laufwerke[idx].ist_netzlaufwerk = 1;
    laufwerke[idx].netz_dev = dev;
    for (int i = 0; i < 4; i++) laufwerke[idx].netz_ip[i] = server_ip[i];
    laufwerke[idx].netz_port = server_port;
    return 0;
}

void vfs_laufwerk_aushaengen(char buchstabe) {
    int idx = laufwerk_index_finden(buchstabe);
    if (idx < 0) return;
    if (aktives_laufwerk_idx == idx) aktives_laufwerk_idx = -1;
    if (buchstabe == esp_umleitung) esp_umleitung = 0;   /* EFI-Partition ausgehaengt: keine Umleitung mehr */
    if (laufwerke[idx].ex) { vfs_lock(); exfat_freigeben(laufwerke[idx].ex); laufwerke[idx].ex = 0; vfs_unlock(); }
    if (laufwerke[idx].ro) { vfs_lock(); laufwerke[idx].ro->ops->freigeben(laufwerke[idx].ro); laufwerke[idx].ro = 0; vfs_unlock(); }
    laufwerke[idx].gemountet = 0;
}

int vfs_netzlaufwerk_info(char buchstabe, uint8_t ip_out[4], uint16_t* port_out) {
    int idx = laufwerk_index_finden(buchstabe);
    if (idx < 0 || !laufwerke[idx].ist_netzlaufwerk) return 0;
    if (ip_out) for (int i = 0; i < 4; i++) ip_out[i] = laufwerke[idx].netz_ip[i];
    if (port_out) *port_out = laufwerke[idx].netz_port;
    return 1;
}

int vfs_laufwerk_gemountet(char buchstabe) {
    return laufwerk_index_finden(buchstabe) >= 0;
}

int vfs_laufwerk_ata_drive(char buchstabe) {
    int idx = laufwerk_index_finden(buchstabe);
    if (idx < 0 || laufwerke[idx].ist_netzlaufwerk) return -1;
    return laufwerke[idx].ata_drive;
}

int64_t vfs_laufwerk_partition_lba(char buchstabe) {
    int idx = laufwerk_index_finden(buchstabe);
    if (idx < 0 || laufwerke[idx].ist_netzlaufwerk) return -1;
    return (int64_t)laufwerke[idx].partition_lba;
}

int vfs_laufwerke_auflisten(char* out, int max) {
    int n = 0;
    for (int i = 0; i < VFS_MAX_LAUFWERKE && n < max; i++) {
        if (laufwerke[i].gemountet) out[n++] = laufwerke[i].buchstabe;
    }
    return n;
}

int vfs_laufwerk_platz(char buchstabe, uint64_t* gesamt, uint64_t* frei) {
    if (buchstabe >= 'a' && buchstabe <= 'z') buchstabe -= 32;
    vfs_lock();
    int idx = laufwerk_index_finden(buchstabe);
    int r = -1;
    if (idx >= 0 && laufwerke[idx].ro) {
        uint64_t g = 0, f = 0;
        r = laufwerke[idx].ro->ops->platz(laufwerke[idx].ro, &g, &f);
        if (gesamt) *gesamt = g;
        if (frei) *frei = f;
    } else if (idx >= 0 && laufwerke[idx].ex) {
        r = exfat_platz(laufwerke[idx].ex, gesamt, frei);
    } else if (idx >= 0 && !laufwerke[idx].ist_netzlaufwerk) {
        laufwerk_aktivieren(idx);
        uint32_t fr = fat32_freie_cluster_lesen();
        uint32_t ges = fat32_total_clusters_lesen();
        uint32_t bpc = fat32_bytes_pro_cluster_lesen();
        if (fr != 0xFFFFFFFFu && bpc) {
            if (gesamt) *gesamt = (uint64_t)ges * bpc;
            if (frei)   *frei   = (uint64_t)fr * bpc;
            r = 0;
        }
    }
    vfs_unlock();
    return r;
}

int vfs_laufwerk_cluster(char buchstabe) {
    if (buchstabe >= 'a' && buchstabe <= 'z') buchstabe -= 32;
    vfs_lock();
    int idx = laufwerk_index_finden(buchstabe);
    int r = -1;
    if (idx >= 0 && laufwerke[idx].ro) r = (int)laufwerke[idx].ro->ops->cluster_bytes(laufwerke[idx].ro);
    else if (idx >= 0 && laufwerke[idx].ex) r = (int)exfat_cluster_bytes(laufwerke[idx].ex);
    else if (idx >= 0 && !laufwerke[idx].ist_netzlaufwerk) {
        laufwerk_aktivieren(idx);
        r = (int)fat32_bytes_pro_cluster_lesen();
    }
    vfs_unlock();
    return r;
}

const char* vfs_laufwerk_dateisystem(char buchstabe) {
    if (buchstabe >= 'a' && buchstabe <= 'z') buchstabe -= 32;
    int idx = laufwerk_index_finden(buchstabe);
    if (idx < 0) return 0;
    if (laufwerke[idx].ist_netzlaufwerk) return "NETZ";
    if (laufwerke[idx].ro) return laufwerke[idx].ro->ops->name;
    return laufwerke[idx].ex ? "exFAT" : "FAT32";
}

/* Nov 2026: Datentraegerbezeichnung und Seriennummer (GetVolumeInformation). FAT32: aus dem Bootsektor
 * (Offset 0x43/0x47), exFAT: Bezeichnung aus dem Stammordner, Seriennummer aus dem Bootsektor (Offset 100).
 * 0 = ok; bez leer = keine Bezeichnung. */
int vfs_laufwerk_bezeichnung(char buchstabe, char* bez, int max, uint32_t* seriennr) {
    static uint8_t s0[4096];
    if (max > 0) bez[0] = 0;
    if (seriennr) *seriennr = 0;
    if (buchstabe >= 'a' && buchstabe <= 'z') buchstabe -= 32;
    vfs_lock();
    int idx = laufwerk_index_finden(buchstabe);
    if (idx < 0 || laufwerke[idx].ist_netzlaufwerk) { vfs_unlock(); return -1; }
    if (laufwerke[idx].ro) { laufwerke[idx].ro->ops->bezeichnung(laufwerke[idx].ro, bez, max); vfs_unlock(); return 0; }
    int r = ata_read_sectors(laufwerke[idx].ata_drive, laufwerke[idx].partition_lba, 1, s0);
    if (r == 0 && laufwerke[idx].ex) {
        if (seriennr) *seriennr = (uint32_t)s0[100] | ((uint32_t)s0[101] << 8) | ((uint32_t)s0[102] << 16) | ((uint32_t)s0[103] << 24);
        exfat_bezeichnung(laufwerke[idx].ex, bez, max);
    } else if (r == 0 && s0[510] == 0x55 && s0[511] == 0xAA && s0[0x42] == 0x29) {
        if (seriennr) *seriennr = (uint32_t)s0[0x43] | ((uint32_t)s0[0x44] << 8) | ((uint32_t)s0[0x45] << 16) | ((uint32_t)s0[0x46] << 24);
        int n = 11; while (n > 0 && s0[0x47 + n - 1] == ' ') n--;
        if (!(n == 7 && memcmp(s0 + 0x47, "NO NAME", 7) == 0))
            for (int i = 0; i < n && i < max - 1; i++) { bez[i] = (char)s0[0x47 + i]; bez[i + 1] = 0; }
    }
    vfs_unlock();
    return r == 0 ? 0 : -1;
}

uint64_t vfs_max_dateigroesse(const char* path) {
    char b = 'C';
    if (path && path[0] && path[1] == ':') b = path[0];
    const char* fs = vfs_laufwerk_dateisystem(b);
    if (fs && fs[0] == 'F') return 0xFFFFFFFFull;   /* FAT32: 4 GB - 1 Byte */
    return ~0ull;
}

int vfs_platz_fuer_pfad(const char* path, uint64_t* frei) {
    char b = 'C';
    if (path[0] && path[1] == ':') b = path[0];
    return vfs_laufwerk_platz(b, 0, frei);
}

uint64_t vfs_baum_bedarf(const char* path, uint32_t cluster) {
    struct vfs_dirent info;
    if (cluster == 0 || vfs_stat(path, &info) != 0) return 0;
    if (!(info.attributes & VFS_ATTR_DIRECTORY))
        return (info.groesse + cluster - 1) / cluster * cluster;
    uint64_t summe = cluster;   /* der Ordner selbst */
    int dh = vfs_opendir(path);
    if (dh < 0) return summe;
    struct vfs_dirent e;
    while (vfs_readdir(dh, &e) == 0) {
        if (strcmp(e.name, ".") == 0 || strcmp(e.name, "..") == 0) continue;
        char unter[VFS_MAX_PATH];
        int p = 0;
        while (path[p] && p < 200) { unter[p] = path[p]; p++; }
        if (p > 0 && unter[p - 1] != '\\') unter[p++] = '\\';
        for (int i = 0; e.name[i] && p < VFS_MAX_PATH - 2; i++) unter[p++] = e.name[i];
        unter[p] = 0;
        if (e.attributes & VFS_ATTR_DIRECTORY) summe += vfs_baum_bedarf(unter, cluster);
        else summe += (e.groesse + cluster - 1) / cluster * cluster;
    }
    vfs_closedir(dh);
    return summe;
}

/* Wie resolve_path()s Laufwerksbuchstaben-Erkennung (erste paar
 * Zeilen dort) — bewusst hier NOCH EINMAL, statt resolve_path()
 * selbst um eine Netzlaufwerk-Pruefung zu erweitern: resolve_path()
 * macht danach ausschliesslich FAT32-spezifische Dinge
 * (laufwerk_aktivieren() -> fat32_get_fs() auf einem Netzlaufwerk
 * ungueltig/gefaehrlich, siehe struct vfs_laufwerk), und jede der
 * vfs_*_impl()-Funktionen unten muss VOR resolve_path() (bzw. vor
 * jedem anderen Zugriff auf f->drive/open_dirs[].drive) wissen, ob
 * sie stattdessen zu netz_vfs.c abzweigen soll — genau das macht
 * dieser Helfer, unabhaengig und risikofrei fuer den bestehenden,
 * getesteten FAT32-Pfad. */
static int netzlaufwerk_ermitteln(const char* path, int* idx_out) {
    char buchstabe = 'C';
    if (path[0] && path[1] == ':') buchstabe = path[0];
    if (buchstabe >= 'a' && buchstabe <= 'z') buchstabe -= 32;

    int idx = laufwerk_index_finden(buchstabe);
    if (idx < 0 || !laufwerke[idx].ist_netzlaufwerk) return 0;
    if (idx_out) *idx_out = idx;
    return 1;
}

/* Installationsart "EFI + exFAT": C:\EFI\... liegt auf der EFI-Systempartition (Buchstabe in esp_umleitung).
 * Alle Pfad-Funktionen leiten "C:\EFI", "\EFI" (ohne Buchstabe = C:) dorthin um - Anzeige-, Wiederherstellungs- und
 * Sicherungs-Code muss davon nichts wissen. */
void vfs_esp_umleitung_setzen(char buchstabe) { esp_umleitung = buchstabe; }
char vfs_esp_umleitung(void) { return esp_umleitung; }
/* Umleitungen fuer Dateien, deren Umzug noch nicht gelungen ist (umzug.c): Zugriffe auf den neuen Ort gehen an den
 * alten. Nur C:, nur bis zum naechsten Start. */
#define UMLEITUNG_MAX 96
static struct { char neu[96], alt[96]; } umleitungen[UMLEITUNG_MAX];
static int umleitung_anzahl;

void vfs_umleitung_setzen(const char* neu, const char* alt) {
    if (umleitung_anzahl >= UMLEITUNG_MAX || strlen(neu) >= 96 || strlen(alt) >= 96) return;
    for (int i = 0; i < umleitung_anzahl; i++) if (strcmp(umleitungen[i].neu, neu) == 0) return;
    memcpy(umleitungen[umleitung_anzahl].neu, neu, strlen(neu) + 1);
    memcpy(umleitungen[umleitung_anzahl].alt, alt, strlen(alt) + 1);
    umleitung_anzahl++;
}

/* Passt "path" auf eine Umleitung (gleich oder darunter)? Dann steht der alte Ort in puffer. */
static int umleitung_anwenden(const char* path, char* puffer) {
    const char* p = path;
    if (p[0] && p[1] == ':') { if (p[0] != 'C' && p[0] != 'c') return 0; p += 2; }
    for (int i = 0; i < umleitung_anzahl; i++) {
        const char* m = umleitungen[i].neu + 2;   /* ohne "C:" */
        int k = 0;
        for (; m[k] && p[k]; k++) {
            char x = m[k], y = p[k];
            if (x >= 'a' && x <= 'z') x -= 32;
            if (y >= 'a' && y <= 'z') y -= 32;
            if (x != y) break;
        }
        if (m[k] || (p[k] && p[k] != '\\' && p[k] != '/')) continue;
        int n = 0;
        for (const char* a = umleitungen[i].alt; *a && n < VFS_MAX_PATH - 1; a++) puffer[n++] = *a;
        for (const char* r = p + k; *r && n < VFS_MAX_PATH - 1; r++) puffer[n++] = *r;
        puffer[n] = 0;
        return 1;
    }
    return 0;
}

static const char* esp_pfad(const char* path, char* puffer) {
    if (path && umleitung_anzahl && umleitung_anwenden(path, puffer)) return puffer;
    if (!esp_umleitung || !path) return path;
    const char* p = path;
    if (p[0] && p[1] == ':') { if (p[0] != 'C' && p[0] != 'c') return path; p += 2; }
    if (*p != '\\' && *p != '/') return path;
    const char* q = p + 1;
    if (!((q[0] == 'E' || q[0] == 'e') && (q[1] == 'F' || q[1] == 'f') && (q[2] == 'I' || q[2] == 'i'))) return path;
    if (q[3] && q[3] != '\\' && q[3] != '/') return path;
    int n = 0; puffer[n++] = esp_umleitung; puffer[n++] = ':';
    for (; *p && n < VFS_MAX_PATH - 1; p++) puffer[n++] = *p;
    puffer[n] = 0;
    return puffer;
}

/* exFAT-Laufwerk? Dann *v und *rest (Pfad ohne "X:") setzen. */
static int exlaufwerk(const char* path, int* idx_out, struct exfat_vol** v, const char** rest) {
    char buchstabe = 'C'; const char* p = path;
    if (path[0] && path[1] == ':') { buchstabe = path[0]; p += 2; }
    if (buchstabe >= 'a' && buchstabe <= 'z') buchstabe -= 32;
    int idx = laufwerk_index_finden(buchstabe);
    if (idx < 0 || !laufwerke[idx].ex) return 0;
    if (idx_out) *idx_out = idx;
    *v = laufwerke[idx].ex; *rest = p;
    return 1;
}
/* NTFS/ext-Laufwerk? Dann *v und *rest (Pfad ohne "X:") setzen. */
static int rolaufwerk(const char* path, int* idx_out, struct rofs_vol** v, const char** rest) {
    char buchstabe = 'C'; const char* p = path;
    if (path[0] && path[1] == ':') { buchstabe = path[0]; p += 2; }
    if (buchstabe >= 'a' && buchstabe <= 'z') buchstabe -= 32;
    int idx = laufwerk_index_finden(buchstabe);
    if (idx < 0 || !laufwerke[idx].ro) return 0;
    if (idx_out) *idx_out = idx;
    *v = laufwerke[idx].ro; *rest = p;
    return 1;
}
/* Unix-Zeit -> FAT-Datum/Uhrzeit (UTC) */
static void unix_zu_fat(uint32_t t, uint16_t* datum, uint16_t* zeit) {
    if (!t) { *datum = 0; *zeit = 0; return; }
    uint32_t tage = t / 86400, rest = t % 86400;
    int64_t z = (int64_t)tage + 719468;
    int64_t era = z / 146097; uint32_t doe = (uint32_t)(z - era * 146097);
    uint32_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int64_t y = (int64_t)yoe + era * 400;
    uint32_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    uint32_t mp = (5 * doy + 2) / 153;
    uint32_t d = doy - (153 * mp + 2) / 5 + 1;
    uint32_t m = mp < 10 ? mp + 3 : mp - 9;
    if (m <= 2) y++;
    if (y < 1980) { *datum = 0x21; *zeit = 0; return; }
    *datum = (uint16_t)(((y - 1980) << 9) | (m << 5) | d);
    *zeit = (uint16_t)(((rest / 3600) << 11) | (((rest % 3600) / 60) << 5) | ((rest % 60) / 2));
}
static void ro_dirent(struct vfs_dirent* e, const char* name, const struct rofs_obj* o) {
    if (name) { int i = 0; for (; name[i] && i < VFS_MAX_NAME - 1; i++) e->name[i] = name[i]; e->name[i] = 0; }
    e->groesse = o->ist_ordner ? 0 : o->size;
    e->size = e->groesse > 0xFFFFFFFFull ? 0xFFFFFFFFu : (uint32_t)e->groesse;
    e->attributes = (uint8_t)(o->attr & 0x37);
    unix_zu_fat(o->unix_zeit, &e->date, &e->time);
    e->erstellt = ((uint32_t)e->date << 16) | e->time; e->zugriff = e->date;
}
/* exFAT: Eltern-Ordner und letzten Namen eines Pfads ermitteln. 0 = ok (name leer = Stammordner) */
static int ex_eltern(struct exfat_vol* v, const char* rest, struct exfat_obj* eltern, char* name) {
    char teil[VFS_MAX_PATH]; int l = 0;
    while (rest[l] && l < VFS_MAX_PATH - 1) { teil[l] = rest[l]; l++; }
    teil[l] = 0;
    while (l > 0 && (teil[l - 1] == '\\' || teil[l - 1] == '/')) teil[--l] = 0;
    int k = l; while (k > 0 && teil[k - 1] != '\\' && teil[k - 1] != '/') k--;
    int n = 0; for (int i = k; teil[i] && n < VFS_MAX_NAME - 1; i++) name[n++] = teil[i];
    name[n] = 0;
    teil[k] = 0;
    return exfat_suchen(v, teil, eltern);
}
static void ex_dirent(struct vfs_dirent* e, const char* name, const struct exfat_obj* o) {
    if (name) { int i = 0; for (; name[i] && i < VFS_MAX_NAME - 1; i++) e->name[i] = name[i]; e->name[i] = 0; }
    e->groesse = (o->attr & 0x10) ? 0 : o->laenge;
    e->size = e->groesse > 0xFFFFFFFFull ? 0xFFFFFFFFu : (uint32_t)e->groesse;
    e->attributes = o->attr; e->date = o->datum; e->time = o->zeit;
    e->erstellt = 0; e->zugriff = 0;
}

/*
 * Pfad parsen: "C:\ORDNER\DATEI.TXT" → Komponenten
 * Gibt den Cluster des Elternverzeichnisses und den Dateinamen zurück.
 * out_laufwerk_idx (falls nicht NULL): welcher Mount-Tabellen-Eintrag
 * (siehe oben) durch den Laufwerksbuchstaben ausgewaehlt wurde — die
 * Aufrufer merken sich das in vfs_file.drive/vfs_dir.drive, damit
 * spaetere Operationen (Lesen/Schreiben/Weiterblaettern) wissen,
 * welches Laufwerk sie vor jedem Zugriff aktivieren muessen.
 */
static int resolve_path(const char* path, uint32_t* parent_cluster,
                        char* filename, int* out_laufwerk_idx) {
    /* Laufwerksbuchstabe lesen (nicht nur ueberspringen wie frueher!)
     * und das passende Laufwerk aktivieren. Kein Buchstabe im Pfad
     * (z.B. "\ORDNER\..." ohne "C:") faellt auf C: zurueck, falls
     * gemountet — historisches Verhalten, viele interne Aufrufe
     * uebergeben Pfade ohne Laufwerksbuchstabe. */
    char buchstabe = 'C';
    const char* p = path;
    if (p[0] && p[1] == ':') { buchstabe = p[0]; p += 2; }
    if (buchstabe >= 'a' && buchstabe <= 'z') buchstabe -= 32;   /* Gross-/Kleinschreibung */

    int idx = laufwerk_index_finden(buchstabe);
    if (idx < 0) return -1;   /* Laufwerksbuchstabe nicht gemountet */
    if (laufwerke[idx].ro) return -1;   /* NTFS/ext: nur ueber die ro-Zweige, nie ueber FAT32 */
    laufwerk_aktivieren(idx);
    if (out_laufwerk_idx) *out_laufwerk_idx = idx;

    struct fat32_fs* fs = fat32_get_fs();
    if (!fs) return -1;

    /*
     * Ergebnispuffer leeren — wichtig!
     *
     * Endet der Pfad auf einen Backslash (etwa "C:\Programme\",
     * wie ihn der Explorer beim Wechseln in einen Ordner baut),
     * wird die letzte Komponente als Verzeichnis behandelt und
     * hier gar nichts hineingeschrieben.
     *
     * Ohne diese Zeile stand dann Datenmuell vom Stack darin.
     * vfs_opendir() prueft auf einen leeren Namen, fand aber
     * Muell und suchte nach einem Eintrag mit sinnlosem Namen —
     * Ergebnis: "Kein Dateisystem" im Explorer, obwohl in der
     * Eingabeaufforderung alles ging (dort werden Pfade ohne
     * abschliessenden Backslash uebergeben).
     */
    if (filename) filename[0] = 0;

    if (*p == '\\' || *p == '/') p++;

    uint32_t cluster = fs->root_cluster;
    *parent_cluster = cluster;

    /* Pfad Komponente für Komponente durchgehen */
    while (*p) {
        /* Nächste Komponente extrahieren */
        char component[VFS_MAX_NAME];
        int len = 0;
        while (*p && *p != '\\' && *p != '/' && len < VFS_MAX_NAME - 1) {
            component[len++] = *p++;
        }
        component[len] = 0;

        if (*p == '\\' || *p == '/') {
            p++;

            /* Noch mehr Pfad übrig → das ist ein Verzeichnis */
            struct fat32_dir_entry entry;
            if (fat32_find_any(cluster, component, &entry) != 0) {
                return -1;  /* Verzeichnis nicht gefunden */
            }
            if (!(entry.attributes & 0x10)) {
                return -1;  /* Ist kein Verzeichnis */
            }
            cluster = ((uint32_t)entry.first_cluster_high << 16) |
                      entry.first_cluster_low;
            *parent_cluster = cluster;
        } else {
            /* Letzte Komponente = Dateiname */
            int i = 0;
            while (component[i] && i < VFS_MAX_NAME - 1) {
                filename[i] = component[i];
                i++;
            }
            filename[i] = 0;
        }
    }

    return 0;
}

static int vfs_open_impl(const char* path) {
    /* Freien Slot finden — 0/1/2 bleiben fuer stdin/stdout/stderr
     * reserviert (POSIX-Konvention), genau wie SYS_WRITE fd==1 fest
     * als "Konsole" behandelt (siehe syscall.c). Ohne diese Reser-
     * vierung konnte eine ganz normale, ueber vfs_open() geoeffnete
     * Datei zufaellig die Nummer 1 bekommen — jeder Schreibversuch
     * darauf landete dann still auf der Konsole statt auf der Platte
     * (kein Fehler, file_write() meldete sogar Erfolg). Gefunden beim
     * Debuggen von Minesweeper — dem ersten Userspace-Programm, das
     * ueberhaupt eine Datei schreibt. */
    int fd = -1;
    for (int i = 3; i < VFS_MAX_OPEN; i++) {
        if (!open_files[i].in_use) { fd = i; break; }
    }
    if (fd < 0) return -1;

    int netz_idx;
    if (netzlaufwerk_ermitteln(path, &netz_idx)) {
        uint64_t groesse;
        if (netz_vfs_open(fd, laufwerke[netz_idx].netz_dev, laufwerke[netz_idx].netz_ip,
                          laufwerke[netz_idx].netz_port, path, &groesse) != 0) return -1;

        struct vfs_file* f = &open_files[fd];
        memset(f, 0, sizeof(*f));
        f->in_use = 1;
        f->size = groesse;
        f->position = 0;
        f->attributes = 0;
        f->drive = netz_idx;
        int len = strlen(path);
        if (len >= VFS_MAX_PATH) len = VFS_MAX_PATH - 1;
        memcpy(f->path, path, len);
        f->path[len] = 0;
        return fd;
    }

    {
        struct rofs_vol* rv; const char* rrest; int ri;
        if (rolaufwerk(path, &ri, &rv, &rrest)) {
            struct vfs_file* f = &open_files[fd];
            memset(f, 0, sizeof(*f));
            if (rv->ops->suchen(rv, rrest, &f->ro) != 0 || f->ro.ist_ordner) return -1;
            f->in_use = 1; f->size = f->ro.size; f->attributes = (uint8_t)(f->ro.attr & 0x37); f->drive = ri;
            int len = strlen(path); if (len >= VFS_MAX_PATH) len = VFS_MAX_PATH - 1;
            memcpy(f->path, path, len); f->path[len] = 0;
            return fd;
        }
    }
    {
        struct exfat_vol* v; const char* rest; int xi;
        if (exlaufwerk(path, &xi, &v, &rest)) {
            struct vfs_file* f = &open_files[fd];
            memset(f, 0, sizeof(*f));
            if (exfat_suchen(v, rest, &f->ex) != 0) return -1;
            f->in_use = 1; f->size = f->ex.laenge; f->attributes = f->ex.attr; f->drive = xi;
            int len = strlen(path); if (len >= VFS_MAX_PATH) len = VFS_MAX_PATH - 1;
            memcpy(f->path, path, len); f->path[len] = 0;
            return fd;
        }
    }

    uint32_t parent;
    char filename[VFS_MAX_NAME];
    int laufwerk_idx = -1;

    if (resolve_path(path, &parent, filename, &laufwerk_idx) != 0) return -1;

    struct fat32_dir_entry entry;
    if (fat32_find_any(parent, filename, &entry) != 0) return -1;

    struct vfs_file* f = &open_files[fd];
    memset(f, 0, sizeof(*f));
    f->in_use = 1;
    f->first_cluster = ((uint32_t)entry.first_cluster_high << 16) |
                       entry.first_cluster_low;
    f->size = entry.file_size;
    f->position = 0;
    f->current_cluster = f->first_cluster;
    f->attributes = entry.attributes;
    f->drive = laufwerk_idx;

    int len = strlen(path);
    if (len >= VFS_MAX_PATH) len = VFS_MAX_PATH - 1;
    memcpy(f->path, path, len);
    f->path[len] = 0;

    return fd;
}

int vfs_open(const char* path) {
    char esp_p[VFS_MAX_PATH]; path = esp_pfad(path, esp_p);
    vfs_lock();
    int r = vfs_open_impl(path);
    vfs_unlock();
    return r;
}

volatile uint32_t vfs_aenderungen;   /* Explorer-Fenster lesen neu, wenn sich der Stand aendert */
void vfs_close(int fd) {
    if (fd < 0 || fd >= VFS_MAX_OPEN || !open_files[fd].in_use) return;
    struct vfs_file* f = &open_files[fd];
    if (f->drive >= 0 && laufwerke[f->drive].ist_netzlaufwerk) {
        netz_vfs_close(fd, laufwerke[f->drive].netz_dev, laufwerke[f->drive].netz_ip,
                      laufwerke[f->drive].netz_port, f->path);
    }
    open_files[fd].in_use = 0;
    if (f->geschrieben) { f->geschrieben = 0; vfs_aenderungen++; }
}

static int vfs_read_impl(int fd, void* buf, size_t count) {
    if (fd < 0 || fd >= VFS_MAX_OPEN || !open_files[fd].in_use) return -1;

    struct vfs_file* f = &open_files[fd];
    if (f->drive >= 0 && laufwerke[f->drive].ist_netzlaufwerk) {
        int n = netz_vfs_read(fd, f->position, buf, (uint32_t)count);
        if (n > 0) f->position += (uint32_t)n;
        return n;
    }
    if (count > 0x40000000u) count = 0x40000000u;
    if (f->drive >= 0 && laufwerke[f->drive].ro) {
        int n = laufwerke[f->drive].ro->ops->lesen(laufwerke[f->drive].ro, &f->ro, f->position, buf, (uint32_t)count);
        if (n > 0) f->position += (uint32_t)n;
        return n;
    }
    if (f->drive >= 0 && laufwerke[f->drive].ex) {
        int n = exfat_lesen(laufwerke[f->drive].ex, &f->ex, f->position, buf, (uint32_t)count);
        if (n > 0) f->position += (uint32_t)n;
        return n;
    }
    if (f->drive >= 0) laufwerk_aktivieren(f->drive);

    /* Nicht über das Dateiende hinaus lesen */
    if (f->position >= f->size) return 0;
    uint64_t remaining = f->size - f->position;
    if (count > remaining) count = (size_t)remaining;
    if (count == 0) return 0;

    int bytes = fat32_read_file(f->first_cluster, (uint32_t)f->position, buf, count);
    if (bytes > 0) f->position += bytes;

    return bytes;
}

int vfs_read(int fd, void* buf, size_t count) {
    vfs_lock();
    int r = vfs_read_impl(fd, buf, count);
    vfs_unlock();
    return r;
}

static int vfs_write_impl(int fd, const void* buf, size_t count) {
    if (fd < 0 || fd >= VFS_MAX_OPEN || !open_files[fd].in_use) return -1;

    struct vfs_file* f = &open_files[fd];
    if (f->drive >= 0 && laufwerke[f->drive].ist_netzlaufwerk) {
        int n = netz_vfs_write(fd, f->position, buf, (uint32_t)count);
        if (n > 0) {
            f->position += (uint32_t)n;
            if (f->position > f->size) f->size = f->position;
        }
        return n;
    }
    if (count > 0x40000000u) count = 0x40000000u;
    if (f->drive >= 0 && laufwerke[f->drive].ro) return -1;   /* nur lesend */
    if (f->drive >= 0 && laufwerke[f->drive].ex) {
        int n = exfat_schreiben(laufwerke[f->drive].ex, &f->ex, f->position, buf, (uint32_t)count);
        if (n > 0) { f->position += (uint32_t)n; f->size = f->ex.laenge; }
        return n;
    }
    if (f->drive >= 0) laufwerk_aktivieren(f->drive);
    /* FAT32: hoechstens 4 GB - 1 Byte */
    if (f->position + count > 0xFFFFFFFFull) {
        if (f->position >= 0xFFFFFFFFull) return -1;
        count = (size_t)(0xFFFFFFFFull - f->position);
    }

    /* Neuen Cluster allokieren falls nötig */
    if (f->first_cluster == 0) {
        f->first_cluster = fat32_alloc_cluster();
        if (f->first_cluster == 0) return -1;
        f->current_cluster = f->first_cluster;
    }

    int bytes = fat32_write_file(f->first_cluster, (uint32_t)f->position, buf, count);
    if (bytes > 0) {
        f->position += bytes;
        if (f->position > f->size) f->size = f->position;

        /* Dateigröße und Startcluster im Verzeichnis aktualisieren.
         * Ohne das erscheint jede Datei als 0 Byte — der Eintrag
         * wird beim Anlegen geschrieben und sonst nie angefasst. */
        uint32_t parent;
        char filename[VFS_MAX_NAME];
        if (resolve_path(f->path, &parent, filename, 0) == 0) {
            fat32_update_entry(parent, filename,
                               f->first_cluster, (uint32_t)f->size);
        }
    }

    return bytes;
}

int vfs_write(int fd, const void* buf, size_t count) {
    if (fd >= 0 && fd < VFS_MAX_OPEN) open_files[fd].geschrieben = 1;
    /* Nov 2026: Position hinter dem Dateiende (vfs_seek erlaubt das jetzt, wie Windows/Linux): die Luecke erst
     * auffuellen - FAT32 mit Nullen, exFAT ueber die gueltige Laenge (dort liest man Nullen). */
    if (fd >= 0 && fd < VFS_MAX_OPEN && open_files[fd].in_use && open_files[fd].position > open_files[fd].size &&
        open_files[fd].drive >= 0 && !laufwerke[open_files[fd].drive].ist_netzlaufwerk && count > 0) {
        uint64_t pos = open_files[fd].position;
        if (vfs_groesse_setzen(fd, pos) != 0) return -1;
        open_files[fd].position = pos;
    }
    vfs_lock();
    int r = vfs_write_impl(fd, buf, count);
    vfs_unlock();
    return r;
}

int vfs_seek(int fd, int64_t offset, int whence) {
    if (fd < 0 || fd >= VFS_MAX_OPEN || !open_files[fd].in_use) return -1;

    struct vfs_file* f = &open_files[fd];
    int64_t new_pos;

    switch (whence) {
        case VFS_SEEK_SET: new_pos = offset; break;
        case VFS_SEEK_CUR: new_pos = (int64_t)f->position + offset; break;
        case VFS_SEEK_END: new_pos = (int64_t)f->size + offset; break;
        default: return -1;
    }

    if (new_pos < 0) return -1;   /* wie Windows (ERROR_NEGATIVE_SEEK) und Linux (EINVAL) */
    /* Nov 2026: hinter das Dateiende ist erlaubt (Windows/Linux); Lesen liefert dort 0 Byte, Schreiben fuellt
     * die Luecke (vfs_write), SetEndOfFile/ftruncate setzen die Groesse. Frueher wurde auf die Groesse begrenzt -
     * "5 GB vorbelegen" (Download-Programme, Steam) ergab dann eine Datei mit 0 Byte. */

    f->position = (uint64_t)new_pos;
    return 0;
}

int64_t vfs_tell(int fd) {
    if (fd < 0 || fd >= VFS_MAX_OPEN || !open_files[fd].in_use) return -1;
    return (int64_t)open_files[fd].position;
}

int64_t vfs_groesse(int fd) {
    if (fd < 0 || fd >= VFS_MAX_OPEN || !open_files[fd].in_use) return -1;
    return (int64_t)open_files[fd].size;
}

int vfs_groesse_setzen(int fd, uint64_t neu) {
    if (fd < 0 || fd >= VFS_MAX_OPEN || !open_files[fd].in_use) return -1;
    struct vfs_file* f = &open_files[fd];
    if (neu == f->size) return 0;
    int r = -1;
    if (f->drive >= 0 && laufwerke[f->drive].ro) return -1;
    if (f->drive >= 0 && laufwerke[f->drive].ex) {
        vfs_lock();
        r = exfat_laenge_setzen(laufwerke[f->drive].ex, &f->ex, neu);   /* laenger: ohne Beschreiben (ValidDataLength) */
        if (r == 0) f->size = neu;
        vfs_unlock();
    } else if (f->drive >= 0 && !laufwerke[f->drive].ist_netzlaufwerk) {
        if (neu > 0xFFFFFFFFull) return -1;   /* FAT32 */
        if (neu < f->size) {
            vfs_lock();
            laufwerk_aktivieren(f->drive);
            uint32_t parent; char name[VFS_MAX_NAME];
            if (resolve_path(f->path, &parent, name, 0) == 0 && name[0]) {
                uint32_t fc = f->first_cluster;
                r = fat32_kuerzen(parent, name, &fc, (uint32_t)neu);
                if (r == 0) { f->first_cluster = fc; f->current_cluster = fc; f->size = neu; }
            }
            vfs_unlock();
        } else {   /* laenger: mit Nullen auffuellen (FAT32 kennt keine "gueltige Laenge") */
            static uint8_t nullen[4096];
            uint64_t pos = f->position; r = 0;
            f->position = f->size;
            while (f->size < neu) {
                uint64_t k = neu - f->size; if (k > sizeof nullen) k = sizeof nullen;
                if (vfs_write(fd, nullen, (size_t)k) != (int)k) { r = -1; break; }
            }
            f->position = pos;
        }
    }
    return r;   /* die Position bleibt (Windows: SetEndOfFile aendert den Dateizeiger nicht) */
}
int vfs_kuerzen(int fd, uint64_t neu) {
    if (fd < 0 || fd >= VFS_MAX_OPEN || !open_files[fd].in_use) return -1;
    if (neu >= open_files[fd].size) return 0;
    return vfs_groesse_setzen(fd, neu);
}

/* Attribute/Zeiten: gemeinsamer Weg fuer FAT32 und exFAT */
static int eintrag_setzen_impl(const char* path, int art, uint8_t attr, uint32_t schreib, uint32_t erstellt, uint32_t zugriff) {
    if (netzlaufwerk_ermitteln(path, 0)) return -1;
    {
        struct exfat_vol* v; const char* rest; struct exfat_obj o;
        if (exlaufwerk(path, 0, &v, &rest)) {
            if (exfat_suchen(v, rest, &o) != 0 || o.ist_wurzel) return -1;
            return art == 0 ? exfat_attribute_setzen(v, &o, attr) : exfat_zeiten_setzen(v, &o, schreib, erstellt, zugriff);
        }
    }
    uint32_t parent; char name[VFS_MAX_NAME];
    if (resolve_path(path, &parent, name, 0) != 0 || !name[0]) return -1;
    return art == 0 ? fat32_attribute_setzen(parent, name, attr) : fat32_zeiten_setzen(parent, name, schreib, erstellt, (uint16_t)(zugriff >> 16));
}
int vfs_attribute_setzen(const char* path, uint8_t attr) {
    char esp_p[VFS_MAX_PATH]; path = esp_pfad(path, esp_p);
    vfs_lock(); int r = eintrag_setzen_impl(path, 0, attr, 0, 0, 0); vfs_unlock(); return r;
}
int vfs_zeiten_setzen(const char* path, uint32_t schreib, uint32_t erstellt, uint32_t zugriff) {
    char esp_p[VFS_MAX_PATH]; path = esp_pfad(path, esp_p);
    vfs_lock(); int r = eintrag_setzen_impl(path, 1, 0, schreib, erstellt, zugriff); vfs_unlock(); return r;
}

/* Laufwerksbuchstabe eines Pfads (ohne Angabe: C) */
static char pfad_laufwerk(const char* p) { char b = (p[0] && p[1] == ':') ? p[0] : 'C'; return (b >= 'a' && b <= 'z') ? (char)(b - 32) : b; }
static int vfs_verschieben_impl(const char* alt, const char* neu) {
    if (pfad_laufwerk(alt) != pfad_laufwerk(neu)) return -1;
    if (netzlaufwerk_ermitteln(alt, 0)) return -1;
    /* Ordner nicht in sich selbst oder einen eigenen Unterordner (Vergleich der Pfade ohne Laufwerk, Gross/klein egal) */
    {
        const char* a = alt[1] == ':' ? alt + 2 : alt; const char* b = neu[1] == ':' ? neu + 2 : neu;
        while (*a == '\\') a++;
        while (*b == '\\') b++;
        int i = 0;
        for (; a[i] && b[i]; i++) { char x = a[i], y = b[i]; if (x >= 'a' && x <= 'z') x -= 32; if (y >= 'a' && y <= 'z') y -= 32; if (x != y) break; }
        if (!a[i] && b[i] == '\\') return -1;
    }
    {
        struct exfat_vol* v; const char* ra; const char* rb;
        if (exlaufwerk(alt, 0, &v, &ra)) {
            exlaufwerk(neu, 0, &v, &rb);
            struct exfat_obj ea, eb, o; char na[VFS_MAX_NAME], nb[VFS_MAX_NAME];
            if (ex_eltern(v, ra, &ea, na) != 0 || !na[0] || ex_eltern(v, rb, &eb, nb) != 0 || !nb[0]) return -1;
            if (exfat_im_ordner(v, &ea, na, &o) != 0) return -1;
            if (ea.erster == eb.erster && ea.ist_wurzel == eb.ist_wurzel) return exfat_umbenennen(v, &ea, &o, nb);
            return exfat_verschieben(v, &o, &eb, nb);
        }
    }
    uint32_t pa, pb; char na[VFS_MAX_NAME], nb[VFS_MAX_NAME];
    if (resolve_path(alt, &pa, na, 0) != 0 || !na[0]) return -1;
    if (resolve_path(neu, &pb, nb, 0) != 0 || !nb[0]) return -1;
    return fat32_verschieben(pa, na, pb, nb);
}
void vfs_pfad_setzen(int fd, const char* pfad) {
    if (fd < 0 || fd >= VFS_MAX_OPEN || !open_files[fd].in_use) return;
    vfs_lock();
    struct vfs_file* f = &open_files[fd];
    int i = 0; for (; pfad[i] && i < VFS_MAX_PATH - 1; i++) f->path[i] = pfad[i];
    f->path[i] = 0;
    if (f->drive >= 0 && laufwerke[f->drive].ex) {   /* exFAT: Lage des Eintragssatzes neu bestimmen */
        struct exfat_vol* v; const char* rest;
        if (exlaufwerk(pfad, 0, &v, &rest)) exfat_suchen(v, rest, &f->ex);
    }
    vfs_unlock();
}
int vfs_verschieben(const char* alt_pfad, const char* neu_pfad) {
    char e1[VFS_MAX_PATH], e2[VFS_MAX_PATH];
    alt_pfad = esp_pfad(alt_pfad, e1); neu_pfad = esp_pfad(neu_pfad, e2);
    vfs_lock(); int r = vfs_verschieben_impl(alt_pfad, neu_pfad); vfs_unlock(); return r;
}

static int vfs_opendir_impl(const char* path) {
    int dh = -1;
    for (int i = 0; i < VFS_MAX_DIRS; i++) {
        if (!open_dirs[i].in_use) { dh = i; break; }
    }
    if (dh < 0) return -1;

    int netz_idx;
    if (netzlaufwerk_ermitteln(path, &netz_idx)) {
        if (netz_vfs_opendir(dh, laufwerke[netz_idx].netz_dev, laufwerke[netz_idx].netz_ip,
                             laufwerke[netz_idx].netz_port, path) != 0) return -1;
        open_dirs[dh].in_use = 1;
        open_dirs[dh].cluster = 0;   /* ungenutzt bei einem Netzlaufwerk */
        open_dirs[dh].entry_index = 0;
        open_dirs[dh].drive = netz_idx;
        return dh;
    }

    {
        struct rofs_vol* rv; const char* rrest; int ri;
        if (rolaufwerk(path, &ri, &rv, &rrest)) {
            memset(&open_dirs[dh], 0, sizeof(open_dirs[dh]));
            if (rv->ops->suchen(rv, rrest, &open_dirs[dh].ro) != 0 || !open_dirs[dh].ro.ist_ordner) return -1;
            open_dirs[dh].in_use = 1; open_dirs[dh].drive = ri;
            return dh;
        }
    }
    {
        struct exfat_vol* v; const char* rest; int xi;
        if (exlaufwerk(path, &xi, &v, &rest)) {
            memset(&open_dirs[dh], 0, sizeof(open_dirs[dh]));
            if (exfat_suchen(v, rest, &open_dirs[dh].ex) != 0 || !(open_dirs[dh].ex.attr & 0x10)) return -1;
            open_dirs[dh].in_use = 1; open_dirs[dh].drive = xi;
            return dh;
        }
    }

    uint32_t cluster;
    int laufwerk_idx = -1;

    /* resolve_path() liefert fuer einen reinen Laufwerks-/Wurzelpfad
     * ("C:\", "D:\" oder auch "" ohne Buchstaben) bereits
     * parent_cluster = Root-Cluster und einen leeren Dateinamen — der
     * fruehere separate Root-Sonderfall hier war nur noetig, weil er
     * den Laufwerksbuchstaben noch gar nicht auswertete. */
    uint32_t parent;
    char dirname[VFS_MAX_NAME];
    dirname[0] = 0;
    if (resolve_path(path, &parent, dirname, &laufwerk_idx) != 0) return -1;

    if (dirname[0] == 0) {
        cluster = parent;
    } else {
        struct fat32_dir_entry entry;
        if (fat32_find_any(parent, dirname, &entry) != 0) return -1;
        if (!(entry.attributes & 0x10)) return -1;
        cluster = ((uint32_t)entry.first_cluster_high << 16) |
                  entry.first_cluster_low;
    }

    open_dirs[dh].in_use = 1;
    open_dirs[dh].cluster = cluster;
    open_dirs[dh].entry_index = 0;
    open_dirs[dh].drive = laufwerk_idx;

    return dh;
}

int vfs_opendir(const char* path) {
    char esp_p[VFS_MAX_PATH]; path = esp_pfad(path, esp_p);
    vfs_lock();
    int r = vfs_opendir_impl(path);
    vfs_unlock();
    return r;
}

static int vfs_readdir_impl(int dh, struct vfs_dirent* entry) {
    if (dh < 0 || dh >= VFS_MAX_DIRS || !open_dirs[dh].in_use) return -1;
    if (open_dirs[dh].drive >= 0 && laufwerke[open_dirs[dh].drive].ist_netzlaufwerk) {
        return netz_vfs_readdir(dh, entry);
    }
    if (open_dirs[dh].drive >= 0 && laufwerke[open_dirs[dh].drive].ro) {
        struct rofs_obj o; char name[VFS_MAX_NAME];
        struct rofs_vol* rv = laufwerke[open_dirs[dh].drive].ro;
        if (rv->ops->naechster(rv, &open_dirs[dh].ro, &open_dirs[dh].entry_index, name, VFS_MAX_NAME, &o) != 0) return -1;
        ro_dirent(entry, name, &o);
        return 0;
    }
    if (open_dirs[dh].drive >= 0 && laufwerke[open_dirs[dh].drive].ex) {
        struct exfat_obj o; char name[VFS_MAX_NAME];
        if (exfat_naechster(laufwerke[open_dirs[dh].drive].ex, &open_dirs[dh].ex, &open_dirs[dh].entry_index, name, VFS_MAX_NAME, &o) != 0) return -1;
        ex_dirent(entry, name, &o);
        { uint32_t er = 0, zu = 0; if (exfat_zeiten_lesen(laufwerke[open_dirs[dh].drive].ex, &o, &er, &zu) == 0) { entry->erstellt = er; entry->zugriff = (uint16_t)(zu >> 16); } }
        return 0;
    }
    if (open_dirs[dh].drive >= 0) laufwerk_aktivieren(open_dirs[dh].drive);

    struct fat32_dir_entry fat_entry;
    uint32_t gefunden_cluster = 0;
    int gefunden_slot = 0;

    /* Die erweiterte Fassung liefert auch Cluster und physischen
     * Platz — beides wird gebraucht, um den langen Namen zu
     * finden. Frueher wurde hier der LOGISCHE Index an
     * fat32_get_long_name() gereicht, das aber den PHYSISCHEN
     * erwartet. Sobald LFN-Eintraege dazwischenlagen, passten
     * die Zahlen nicht mehr zusammen. */
    int result = fat32_list_dir_ex(open_dirs[dh].cluster,
                                   open_dirs[dh].entry_index,
                                   &fat_entry,
                                   &gefunden_cluster, &gefunden_slot);

    if (result != 0) return -1;

    /*
     * Namen ermitteln — erst den langen versuchen.
     *
     * Ohne das zeigt jede Auflistung nur den 8.3-Kurznamen. Ein
     * Verzeichnis namens PROGRAMME (9 Zeichen) erscheint dann als
     * PROGRA~1, obwohl der richtige Name im Dateisystem steht.
     */
    if (!fat32_get_long_name(gefunden_cluster, gefunden_slot,
                             entry->name, VFS_MAX_NAME)) {
        fat32_8_3_anzeige(fat_entry.name, fat_entry.nt_reserved, entry->name);
    }

    entry->size = fat_entry.file_size;
    entry->groesse = fat_entry.file_size;
    entry->attributes = fat_entry.attributes;
    entry->date = fat_entry.write_date;
    entry->time = fat_entry.write_time;
    entry->erstellt = ((uint32_t)fat_entry.creation_date << 16) | fat_entry.creation_time;
    entry->zugriff = fat_entry.last_access_date;

    open_dirs[dh].entry_index++;
    return 0;
}

int vfs_readdir(int dh, struct vfs_dirent* entry) {
    vfs_lock();
    int r = vfs_readdir_impl(dh, entry);
    vfs_unlock();
    return r;
}

void vfs_closedir(int dh) {
    if (dh < 0 || dh >= VFS_MAX_DIRS || !open_dirs[dh].in_use) return;
    if (open_dirs[dh].drive >= 0 && laufwerke[open_dirs[dh].drive].ist_netzlaufwerk) {
        netz_vfs_closedir(dh);
    }
    open_dirs[dh].in_use = 0;
}

static int vfs_exists_impl(const char* path) {
    int netz_idx;
    if (netzlaufwerk_ermitteln(path, &netz_idx)) {
        return netz_vfs_exists(laufwerke[netz_idx].netz_dev, laufwerke[netz_idx].netz_ip,
                               laufwerke[netz_idx].netz_port, path);
    }

    {
        struct exfat_vol* v; const char* rest; struct exfat_obj o;
        if (exlaufwerk(path, 0, &v, &rest)) return exfat_suchen(v, rest, &o) == 0;
    }
    {
        struct rofs_vol* rv; const char* rrest; struct rofs_obj ro;
        if (rolaufwerk(path, 0, &rv, &rrest)) return rv->ops->suchen(rv, rrest, &ro) == 0;
    }

    uint32_t parent;
    char filename[VFS_MAX_NAME];
    if (resolve_path(path, &parent, filename, 0) != 0) return 0;

    struct fat32_dir_entry entry;
    return (fat32_find_any(parent, filename, &entry) == 0);
}

int vfs_exists(const char* path) {
    char esp_p[VFS_MAX_PATH]; path = esp_pfad(path, esp_p);
    vfs_lock();
    int r = vfs_exists_impl(path);
    vfs_unlock();
    return r;
}

static int vfs_stat_impl(const char* path, struct vfs_dirent* out) {
    int netz_idx;
    if (netzlaufwerk_ermitteln(path, &netz_idx)) {
        return netz_vfs_stat(laufwerke[netz_idx].netz_dev, laufwerke[netz_idx].netz_ip,
                             laufwerke[netz_idx].netz_port, path, out);
    }

    {
        struct rofs_vol* rv; const char* rrest; struct rofs_obj ro;
        if (rolaufwerk(path, 0, &rv, &rrest)) {
            if (rv->ops->suchen(rv, rrest, &ro) != 0) return -1;
            const char* nm = rrest; for (const char* q = rrest; *q; q++) if ((*q == '\\' || *q == '/') && q[1]) nm = q + 1;
            char name[VFS_MAX_NAME]; int n = 0;
            while (*nm && *nm != '\\' && *nm != '/' && n < VFS_MAX_NAME - 1) name[n++] = *nm++;
            name[n] = 0;
            ro_dirent(out, name, &ro);
            return 0;
        }
    }
    {
        struct exfat_vol* v; const char* rest; struct exfat_obj o;
        if (exlaufwerk(path, 0, &v, &rest)) {
            if (exfat_suchen(v, rest, &o) != 0) return -1;
            struct exfat_obj e; char name[VFS_MAX_NAME];
            if (ex_eltern(v, rest, &e, name) != 0) name[0] = 0;
            ex_dirent(out, name, &o);
            { uint32_t er = 0, zu = 0; if (exfat_zeiten_lesen(v, &o, &er, &zu) == 0) { out->erstellt = er; out->zugriff = (uint16_t)(zu >> 16); } }
            return 0;
        }
    }

    uint32_t parent;
    char filename[VFS_MAX_NAME];
    if (resolve_path(path, &parent, filename, 0) != 0) return -1;

    struct fat32_dir_entry entry;
    if (fat32_find_any(parent, filename, &entry) != 0) return -1;

    /* Name wie gesucht (der lange Name; frueher stand hier der 8.3-Kurzname) */
    { int i = 0; for (; filename[i] && i < VFS_MAX_NAME - 1; i++) out->name[i] = filename[i]; out->name[i] = 0; }
    if (!out->name[0]) fat32_8_3_anzeige(entry.name, entry.nt_reserved, out->name);
    out->size = entry.file_size;
    out->groesse = entry.file_size;
    out->attributes = entry.attributes;
    out->date = entry.write_date;
    out->time = entry.write_time;
    out->erstellt = ((uint32_t)entry.creation_date << 16) | entry.creation_time;
    out->zugriff = entry.last_access_date;
    return 0;
}

int vfs_stat(const char* path, struct vfs_dirent* out) {
    char esp_p[VFS_MAX_PATH]; path = esp_pfad(path, esp_p);
    vfs_lock();
    int r = vfs_stat_impl(path, out);
    vfs_unlock();
    return r;
}

static int vfs_create_impl(const char* path) {
    int netz_idx;
    if (netzlaufwerk_ermitteln(path, &netz_idx)) {
        return netz_vfs_create(laufwerke[netz_idx].netz_dev, laufwerke[netz_idx].netz_ip,
                               laufwerke[netz_idx].netz_port, path);
    }

    {
        struct exfat_vol* v; const char* rest; struct exfat_obj e; char name[VFS_MAX_NAME];
        if (exlaufwerk(path, 0, &v, &rest)) {
            if (ex_eltern(v, rest, &e, name) != 0 || !name[0]) return -1;
            return exfat_anlegen(v, &e, name, 0, 0);
        }
    }

    uint32_t parent;
    char filename[VFS_MAX_NAME];
    if (resolve_path(path, &parent, filename, 0) != 0) return -1;
    return fat32_create_long(parent, filename, 0x20, 0);
}

int vfs_create(const char* path) {
    vfs_aenderungen++;
    char esp_p[VFS_MAX_PATH]; path = esp_pfad(path, esp_p);
    vfs_lock();
    int r = vfs_create_impl(path);
    vfs_unlock();
    return r;
}

static int vfs_mkdir_impl(const char* path) {
    int netz_idx;
    if (netzlaufwerk_ermitteln(path, &netz_idx)) {
        return netz_vfs_mkdir(laufwerke[netz_idx].netz_dev, laufwerke[netz_idx].netz_ip,
                              laufwerke[netz_idx].netz_port, path);
    }

    {
        struct exfat_vol* v; const char* rest; struct exfat_obj e; char name[VFS_MAX_NAME];
        if (exlaufwerk(path, 0, &v, &rest)) {
            if (ex_eltern(v, rest, &e, name) != 0 || !name[0]) return -1;
            return exfat_anlegen(v, &e, name, 1, 0);
        }
    }

    uint32_t parent;
    char filename[VFS_MAX_NAME];
    if (resolve_path(path, &parent, filename, 0) != 0) return -1;

    /* fat32_mkdir() statt fat32_create_entry(): Es legt
     * zusaetzlich die Eintraege "." und ".." im neuen
     * Verzeichnis an. Ohne die halten Windows und fsck.vfat
     * das Verzeichnis fuer beschaedigt. */
    return fat32_mkdir(parent, filename);
}

int vfs_mkdir(const char* path) {
    vfs_aenderungen++;
    char esp_p[VFS_MAX_PATH]; path = esp_pfad(path, esp_p);
    vfs_lock();
    int r = vfs_mkdir_impl(path);
    vfs_unlock();
    return r;
}

static int vfs_delete_impl(const char* path) {
    int netz_idx;
    if (netzlaufwerk_ermitteln(path, &netz_idx)) {
        return netz_vfs_delete(laufwerke[netz_idx].netz_dev, laufwerke[netz_idx].netz_ip,
                               laufwerke[netz_idx].netz_port, path);
    }

    {
        struct exfat_vol* v; const char* rest; struct exfat_obj o;
        if (exlaufwerk(path, 0, &v, &rest)) {
            if (exfat_suchen(v, rest, &o) != 0 || o.ist_wurzel) return -1;
            return exfat_loeschen(v, &o);
        }
    }

    uint32_t parent;
    char name[VFS_MAX_NAME];
    name[0] = 0;

    if (resolve_path(path, &parent, name, 0) != 0) return -1;
    if (name[0] == 0) return -1;

    /*
     * Ist es ein Verzeichnis? Dann darf es nur weg, wenn es leer
     * ist. Sonst wuerden seine Dateien zu verwaisten Clustern —
     * fsck.vfat wuerde das zu Recht bemaengeln.
     */
    struct fat32_dir_entry e;
    if (fat32_find_any(parent, name, &e) == 0) {
        if (e.attributes & 0x10) {
            uint32_t inhalt = ((uint32_t)e.first_cluster_high << 16)
                              | e.first_cluster_low;
            if (inhalt >= 2) {
                int leer = fat32_dir_ist_leer(inhalt);
                if (leer == 0) return -2;    /* nicht leer */
                if (leer < 0)  return -1;
            }
        }
    }

    /* fat32_delete() entwertet den Eintrag UND gibt die
     * Cluster-Kette frei (seit Phase 5.12). */
    return fat32_delete(parent, name);
}

int vfs_delete(const char* path) {
    vfs_aenderungen++;
    char esp_p[VFS_MAX_PATH]; path = esp_pfad(path, esp_p);
    vfs_lock();
    int r = vfs_delete_impl(path);
    vfs_unlock();
    return r;
}

/*
 * Eintrag umbenennen.
 *
 * Aendert nur den Verzeichniseintrag — Inhalt und Startcluster
 * bleiben. Funktioniert deshalb auch bei Ordnern und braucht
 * keinen freien Platz auf dem Datentraeger.
 *
 * Beide Pfade muessen im selben Verzeichnis liegen; Verschieben
 * ist etwas anderes und noch nicht vorgesehen.
 */
static int vfs_rename_impl(const char* alt_pfad, const char* neuer_name) {
    int netz_idx;
    if (netzlaufwerk_ermitteln(alt_pfad, &netz_idx)) {
        return netz_vfs_rename(laufwerke[netz_idx].netz_dev, laufwerke[netz_idx].netz_ip,
                               laufwerke[netz_idx].netz_port, alt_pfad, neuer_name);
    }

    {
        struct exfat_vol* v; const char* rest; struct exfat_obj e, o; char name[VFS_MAX_NAME];
        if (exlaufwerk(alt_pfad, 0, &v, &rest)) {
            if (ex_eltern(v, rest, &e, name) != 0 || !name[0]) return -1;
            if (exfat_im_ordner(v, &e, name, &o) != 0) return -1;
            /* neuer_name darf ein voller Pfad sein: nur der letzte Teil zaehlt (selber Ordner) */
            const char* nn = neuer_name; for (const char* q = neuer_name; *q; q++) if (*q == '\\' || *q == '/') nn = q + 1;
            return exfat_umbenennen(v, &e, &o, nn);
        }
    }

    uint32_t parent;
    char alt_name[VFS_MAX_NAME];
    alt_name[0] = 0;

    if (resolve_path(alt_pfad, &parent, alt_name, 0) != 0) return -1;
    if (alt_name[0] == 0) return -1;

    return fat32_rename(parent, alt_name, neuer_name);
}

int vfs_rename(const char* alt_pfad, const char* neuer_name) {
    vfs_aenderungen++;
    char esp_p[VFS_MAX_PATH]; alt_pfad = esp_pfad(alt_pfad, esp_p);
    vfs_lock();
    int r = vfs_rename_impl(alt_pfad, neuer_name);
    vfs_unlock();
    return r;
}

/*
 * Kopieren/Loeschen ganzer Baeume — fuer Explorer-Ausschneiden/
 * Kopieren/Einfuegen (Kontextmenue + Strg+C/X/V).
 *
 * Beide bauen nur auf der oeffentlichen VFS-API auf (vfs_open/
 * vfs_read/vfs_write/vfs_opendir/vfs_readdir/vfs_mkdir/vfs_delete),
 * nehmen also selbst KEIN vfs_lock() — das uebernehmen schon die
 * einzelnen Aufrufe darunter, genau wie es explorer.c an anderer
 * Stelle (neuer_ordner_angelegt() etc.) auch macht.
 */

/* Unterpfad = ordner + "\" + name, von Hand zusammengesetzt (kein
 * sprintf() in diesem Freestanding-Kernel — selbes Muster wie
 * explorer.c:pfad_im_ordner()). */
static void vfs_baum_unterpfad(const char* ordner, const char* name, char* out) {
    int p = 0;
    while (ordner[p] && p < 200) { out[p] = ordner[p]; p++; }
    if (p > 0 && out[p - 1] != '\\') out[p++] = '\\';
    int i = 0;
    while (name[i] && p < VFS_MAX_PATH - 2) out[p++] = name[i++];
    out[p] = 0;
}

int  vfs_kopie_pruefen = 0;
char vfs_pruef_fehler_datei[VFS_MAX_PATH];
int  vfs_pruef_fehler_anzahl = 0;

/* 0 = beide Dateien gleich lang und bitgleich, -1 = Unterschied oder Lesefehler. */
int vfs_dateien_vergleichen(const char* a, const char* b) {
    static uint8_t pa[8192], pb[8192];
    int fa = vfs_open(a);
    if (fa < 0) return -1;
    int fb = vfs_open(b);
    if (fb < 0) { vfs_close(fa); return -1; }
    int ergebnis = 0;
    for (;;) {
        int na = vfs_read(fa, pa, sizeof(pa));
        int nb = vfs_read(fb, pb, sizeof(pb));
        if (na < 0 || nb < 0 || na != nb) { ergebnis = -1; break; }
        if (na == 0) break;
        if (memcmp(pa, pb, (size_t)na) != 0) { ergebnis = -1; break; }
        timer_lebenszeichen();
    }
    vfs_close(fa);
    vfs_close(fb);
    return ergebnis;
}

/* Eine einzelne Datei kopieren (kein Ordner!). In 512-Byte-Bloecken,
 * damit auch groessere Dateien ohne riesigen Stack-Puffer klappen. */
int vfs_zu_gross_fuer_ziel = 0;   /* letzte Kopie scheiterte, weil das Ziel (FAT32) keine Dateien ueber 4 GB kann */

static int vfs_kopieren_datei(const char* quelle, const char* ziel) {
    int fd_in = vfs_open(quelle);
    if (fd_in < 0) return -1;
    if ((uint64_t)vfs_groesse(fd_in) > vfs_max_dateigroesse(ziel)) {   /* z. B. 5-GB-Datei von exFAT auf einen FAT32-Stick */
        vfs_close(fd_in);
        vfs_zu_gross_fuer_ziel = 1;
        return -1;
    }

    if (vfs_create(ziel) != 0) {
        vfs_close(fd_in);
        return -1;
    }

    int fd_out = vfs_open(ziel);
    if (fd_out < 0) {
        vfs_close(fd_in);
        return -1;
    }

    /* 16 KB statt 512 Byte (wie installer_copy.c): 32x weniger Aufrufe, auf USB-Sticks deutlich schneller.
     * timer_lebenszeichen() je Block: ein langes Kopieren darf die Notbremse (timer.c) nicht ausloesen. */
    static uint8_t puffer[262144];   /* Nov 2026: 256 KB - grosse Lesungen werden in fat32.c am Stueck gelesen */
    int fehler = 0;
    int n;
    while ((n = vfs_read(fd_in, puffer, sizeof(puffer))) > 0) {
        if (vfs_write(fd_out, puffer, (size_t)n) != n) { fehler = 1; break; }
        timer_lebenszeichen();
    }
    if (n < 0) fehler = 1;

    vfs_close(fd_in);
    vfs_close(fd_out);
    if (fehler) return -1;

    /* Optional (Explorer > Extras > Kopien pruefen): Kopie zuruecklesen und mit dem Original vergleichen.
     * Eine abweichende Kopie wird entfernt und als Fehler gemeldet (die Quelle bleibt unberuehrt, auch
     * bei "Ausschneiden"). */
    if (vfs_kopie_pruefen && vfs_dateien_vergleichen(quelle, ziel) != 0) {
        int k = 0;
        while (ziel[k] && k < VFS_MAX_PATH - 1) { vfs_pruef_fehler_datei[k] = ziel[k]; k++; }
        vfs_pruef_fehler_datei[k] = 0;
        vfs_pruef_fehler_anzahl++;
        vfs_delete(ziel);
        return -1;
    }
    return 0;
}

/* Datei ODER Ordner rekursiv kopieren. Bei Ordnern wird das Ziel
 * angelegt und der Inhalt Eintrag fuer Eintrag nachgebildet. */
int vfs_kopieren_baum(const char* quelle, const char* ziel) {
    struct vfs_dirent info;
    if (vfs_stat(quelle, &info) != 0) return -1;

    if (!(info.attributes & VFS_ATTR_DIRECTORY)) {
        return vfs_kopieren_datei(quelle, ziel);
    }

    if (vfs_mkdir(ziel) != 0) return -1;

    int dh = vfs_opendir(quelle);
    if (dh < 0) return -1;

    struct vfs_dirent e;
    int fehler = 0;
    while (vfs_readdir(dh, &e) == 0) {
        if (strcmp(e.name, ".") == 0 || strcmp(e.name, "..") == 0) continue;

        char unterquelle[VFS_MAX_PATH];
        char unterziel[VFS_MAX_PATH];
        vfs_baum_unterpfad(quelle, e.name, unterquelle);
        vfs_baum_unterpfad(ziel, e.name, unterziel);

        if (vfs_kopieren_baum(unterquelle, unterziel) != 0) { fehler = 1; break; }
    }
    vfs_closedir(dh);

    return fehler ? -1 : 0;
}

/* Datei ODER Ordner rekursiv loeschen — Gegenstueck zu
 * vfs_kopieren_baum(), fuer "Ausschneiden": erst an den neuen Ort
 * kopieren, dann hier die Quelle komplett entfernen. vfs_delete()
 * allein weigert sich bei nicht-leeren Ordnern (Absicht dort!) —
 * hier ist das Leeren vorher gewollt. */
int vfs_loeschen_baum(const char* pfad) {
    struct vfs_dirent info;
    if (vfs_stat(pfad, &info) != 0) return -1;

    if (info.attributes & VFS_ATTR_DIRECTORY) {
        /* Loeschen waehrend des Lesens verschiebt die Eintraege (der Lesezeiger ueberspringt Nachbarn): darum Durchgaenge,
         * jeweils mit frisch geoeffnetem Ordner, bis nichts mehr drin ist. Ohne Fortschritt in einem Durchgang: Fehler. */
        for (;;) {
            int dh = vfs_opendir(pfad);
            if (dh < 0) return -1;
            struct vfs_dirent e;
            int geloescht = 0, uebrig = 0, fehler = 0;
            while (vfs_readdir(dh, &e) == 0) {
                if (strcmp(e.name, ".") == 0 || strcmp(e.name, "..") == 0) continue;
                char unterpfad[VFS_MAX_PATH];
                vfs_baum_unterpfad(pfad, e.name, unterpfad);
                if (vfs_loeschen_baum(unterpfad) != 0) { fehler = 1; break; }
                geloescht++;
            }
            vfs_closedir(dh);
            if (fehler) return -1;
            if (geloescht == 0) break;     /* nichts mehr gefunden */
            (void)uebrig;
        }
    }

    return vfs_delete(pfad);
}
