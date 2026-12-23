/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "mkfs_fat32.h"
#include "fat32.h"
#include "ata.h"
#include "rtc.h"
#include "string.h"
#include "serial.h"
#include "exfat.h"
#include "blockdev.h"

/* Nov 2026 - "4Kn"-Platten: das Dateisystem bekommt die echte Sektorgroesse (bis 4096 Byte) in den Bootsektor, alle
 * Sektorangaben darin sind in dieser Einheit. Geschrieben wird weiter in 512-Byte-Einheiten (ata.c rechnet um). */
#define MKFS_MAX_SEKTOR 4096u

/* FAT32-Mindestgroesse laut Microsoft-Spezifikation (fatgen103): ein
 * Datentraeger mit weniger als 65525 Clustern ist FAT12/FAT16, nicht
 * FAT32 — ein FAT32-Header darauf waere fuer andere Systeme (allen
 * voran Windows) nicht lesbar. Lieber ehrlich ablehnen als ein
 * technisch-falsches Dateisystem erzeugen (siehe PHASE9_PLAN.md,
 * Abschnitt 5: "Eine falsche Wahl macht das Dateisystem fuer Windows
 * unlesbar"). */
#define MKFS_FAT32_MIN_CLUSTER 65525u

#define MKFS_FAT32_RESERVED_SECTORS 32u
#define MKFS_FAT32_NUM_FATS         2u
#define MKFS_FAT32_ROOT_CLUSTER     2u
#define MKFS_FAT32_FSINFO_SEKTOR    1u
#define MKFS_FAT32_BACKUP_BOOT      6u

/* FAT-Groesse (Sektoren pro Kopie) — die Standardformel aus
 * Microsofts fatgen103.doc, Abschnitt "BPB_FATSz32 berechnen".
 * Dieselbe Formel verwendet praktisch jedes existierende
 * FAT32-Formatierungswerkzeug (u.a. mkfs.fat), keine eigene
 * Naeherung. */
static uint32_t fat_groesse_berechnen(uint32_t sektoren_anzahl,
                                       uint32_t sektoren_pro_cluster, uint32_t bps) {
    uint64_t tmp1 = (uint64_t)sektoren_anzahl - MKFS_FAT32_RESERVED_SECTORS;
    uint64_t tmp2 = ((uint64_t)(bps / 2) * sektoren_pro_cluster + MKFS_FAT32_NUM_FATS) / 2;   /* bps 512: 256*spc */
    return (uint32_t)((tmp1 + tmp2 - 1) / tmp2);
}

/* Clustergroesse waehlen (Nov 2026): wie Windows nach Partitionsgroesse - bis 8 GB 4 KB, bis 16 GB 8 KB,
 * bis 32 GB 16 KB, darueber 32 KB (MKFS_FAT32_MAX_CLUSTER). fat32.c verarbeitet Cluster bis 64 KB (Verzeichnisse
 * blockweise ueber db_lesen/db_schreiben); die frueher hier noetige Kappung bei 4 KB wegen fester 4-KB-Puffer im
 * Treiber entfaellt damit - mit 4-KB-Clustern waere eine 2-TB-Partition auch ueber der FAT32-Hoechstzahl von
 * 0x0FFFFFF5 Clustern gelandet und fuer andere Systeme ungueltig gewesen.
 * Unterschreitet die Wunschgroesse die FAT32-Mindestzahl von 65525 Clustern (kleine Partitionen wie die
 * 100-MB-ESP), geht es schrittweise auf kleinere Cluster bis 512 Byte zurueck, statt ein technisch ungueltiges
 * FAT32 zu erzeugen (Fund mit fsck.vfat an einem 100-MB-Testabbild, siehe PHASE9_STATUS.md). */
#define MKFS_FAT32_MAX_CLUSTER   64u          /* Sektoren pro Cluster = 32 KB */
#define MKFS_FAT32_MAX_ANZAHL    0x0FFFFFF5u  /* hoechste Clusterzahl laut Spezifikation */
static uint32_t cluster_layout_waehlen(uint32_t sektoren_anzahl, uint32_t* out_fat_groesse, uint32_t bps) {
    uint64_t mb = (uint64_t)sektoren_anzahl * bps / 1048576u;
    uint32_t wunsch = mb < 8192 ? 8 : (mb < 16384 ? 16 : (mb < 32768 ? 32 : MKFS_FAT32_MAX_CLUSTER));
    wunsch = wunsch * 512 / bps; if (wunsch == 0) wunsch = 1;   /* Wunsch in Byte (4..32 KB) -> Sektoren */
    for (uint32_t spc = wunsch; spc >= 1; spc /= 2) {
        uint32_t fat_groesse = fat_groesse_berechnen(sektoren_anzahl, spc, bps);
        uint64_t belegt = (uint64_t)MKFS_FAT32_RESERVED_SECTORS
                         + (uint64_t)MKFS_FAT32_NUM_FATS * fat_groesse;
        if (belegt >= sektoren_anzahl) continue;
        uint32_t daten_sektoren = sektoren_anzahl - (uint32_t)belegt;
        uint32_t cluster = daten_sektoren / spc;
        if (cluster > MKFS_FAT32_MAX_ANZAHL) return 0;
        if (cluster >= MKFS_FAT32_MIN_CLUSTER) {
            *out_fat_groesse = fat_groesse;
            return spc;
        }
    }
    return 0;
}

/* Sektoren mit Nullen schreiben — fuer FAT-Bereich (bis auf die
 * ersten drei reservierten Eintraege) und Root-Verzeichnis-Cluster.
 * In Haeppchen von 32 Sektoren, dieselbe schon bewaehrte
 * Performance-Lektion wie fat32_update_fsinfo()/
 * fat32_fat_kopien_vergleichen() (siehe dort) — einzelne
 * Sektor-Schreibvorgaenge waeren auf echter Hardware unnoetig
 * langsam, gerade bei einer 32-GB-Partition mit entsprechend
 * grosser FAT. */
#define MKFS_FAT32_BATCH 32u

static int nullen_schreiben(int drive, uint64_t start_lba, uint32_t anzahl) {
    static uint8_t null_puffer[MKFS_FAT32_BATCH * MKFS_FAT32_SEKTORGROESSE];
    memset(null_puffer, 0, sizeof(null_puffer));

    uint32_t geschrieben = 0;
    while (geschrieben < anzahl) {
        uint32_t rest = anzahl - geschrieben;
        uint32_t stapel = (rest < MKFS_FAT32_BATCH) ? rest : MKFS_FAT32_BATCH;
        if (ata_write_sectors(drive, start_lba + geschrieben, stapel, null_puffer) != 0) {
            return -1;
        }
        geschrieben += stapel;
    }
    return 0;
}

int mkfs_fat32_formatieren(int drive, uint64_t partition_start_lba,
                           uint32_t sektoren_anzahl, const char* volume_label) {
    uint32_t bps = blockdev_nativ_sektor(drive);
    if (bps < 512 || bps > MKFS_MAX_SEKTOR || (bps & (bps - 1))) bps = 512;
    uint32_t f = bps / 512;
    if (partition_start_lba % f) { serial_debug_print("[mkfs_fat32] Partition beginnt nicht auf einem ganzen Sektor.\n"); return -1; }
    sektoren_anzahl /= f;   /* ab hier echte Sektoren */
#define P(x) (partition_start_lba + (uint64_t)(x) * f)
    if (sektoren_anzahl <= MKFS_FAT32_RESERVED_SECTORS) {
        /* Verhindert einen Unterlauf in fat_groesse_berechnen() weiter
         * unten — die eigentliche "ist das ueberhaupt gross genug
         * fuer FAT32"-Pruefung folgt spaeter ueber MKFS_FAT32_MIN_CLUSTER. */
        serial_debug_print("[mkfs_fat32] Partition viel zu klein.\n");
        return -1;
    }

    uint32_t fat_groesse = 0;
    uint32_t sektoren_pro_cluster = cluster_layout_waehlen(sektoren_anzahl, &fat_groesse, bps);
    if (sektoren_pro_cluster == 0) {
        /* Ehrlich ablehnen statt ein Dateisystem zu erzeugen, das
         * sich zwar "FAT32" nennt, aber selbst mit 512-Byte-Clustern
         * die FAT32-Mindestgroesse unterschreitet und damit fuer
         * andere Systeme unlesbar waere (siehe Kommentar bei
         * MKFS_FAT32_MIN_CLUSTER/cluster_layout_waehlen()). */
        serial_debug_print("[mkfs_fat32] Partition zu klein fuer echtes FAT32 (< 65525 Cluster).\n");
        return -1;
    }

    uint32_t daten_sektoren = sektoren_anzahl - MKFS_FAT32_RESERVED_SECTORS
                             - MKFS_FAT32_NUM_FATS * fat_groesse;
    uint32_t gesamt_cluster = daten_sektoren / sektoren_pro_cluster;

    /* ─── Boot-Sektor (BPB) ─── */
    static uint8_t sektor[MKFS_MAX_SEKTOR];
    memset(sektor, 0, sizeof(sektor));
    struct fat32_bpb* bpb = (struct fat32_bpb*)sektor;

    bpb->jump[0] = 0xEB; bpb->jump[1] = 0x58; bpb->jump[2] = 0x90;
    memcpy(bpb->oem_name, "WIN95OS ", 8);
    bpb->bytes_per_sector    = (uint16_t)bps;
    bpb->sectors_per_cluster = (uint8_t)sektoren_pro_cluster;
    bpb->reserved_sectors    = MKFS_FAT32_RESERVED_SECTORS;
    bpb->num_fats            = MKFS_FAT32_NUM_FATS;
    bpb->root_entry_count    = 0;      /* FAT32: Root ist eine Cluster-Kette */
    bpb->total_sectors_16    = 0;      /* Partition ist immer > 65535 Sektoren */
    bpb->media_type          = 0xF8;   /* Festplatte, Standardwert */
    bpb->fat_size_16         = 0;      /* FAT32 nutzt fat_size_32 */
    bpb->sectors_per_track   = 32;     /* CHS-Geometrie wird nirgends mehr
                                        * ausgewertet — harmloser, ueblicher
                                        * Platzhalterwert (wie bei den
                                        * meisten heutigen mkfs-Werkzeugen) */
    bpb->num_heads           = 64;
    bpb->hidden_sectors      = (uint32_t)(partition_start_lba / f);   /* Feld hat 32 Bit; wird von keinem heutigen System ausgewertet */
    bpb->total_sectors_32    = sektoren_anzahl;

    bpb->fat_size_32         = fat_groesse;
    bpb->ext_flags           = 0;      /* beide FAT-Kopien gespiegelt */
    bpb->fs_version          = 0;
    bpb->root_cluster        = MKFS_FAT32_ROOT_CLUSTER;
    bpb->fs_info_sector      = MKFS_FAT32_FSINFO_SEKTOR;
    bpb->backup_boot_sector  = MKFS_FAT32_BACKUP_BOOT;
    /* reserved[12] bleibt 0 */
    bpb->drive_number        = 0x80;   /* "erste Festplatte", Konvention */
    bpb->reserved1           = 0;
    bpb->boot_signature      = 0x29;   /* zeigt an: volume_serial/label/fs_type gueltig */

    struct rtc_time t;
    rtc_read(&t);
    bpb->volume_serial = ((uint32_t)t.year << 16) | ((uint32_t)t.month << 24)
                        | ((uint32_t)t.day << 8) | t.hours
                        | ((uint32_t)t.minutes << 4) | t.seconds;

    char label[11];
    memset(label, ' ', sizeof(label));
    if (volume_label) {
        int i = 0;
        while (i < 11 && volume_label[i]) { label[i] = volume_label[i]; i++; }
    } else {
        memcpy(label, "NO NAME", 7);
    }
    memcpy(bpb->volume_label, label, 11);
    memcpy(bpb->fs_type, "FAT32   ", 8);

    sektor[510] = 0x55;
    sektor[511] = 0xAA;

    if (ata_write_sectors(drive, P(0), f, sektor) != 0) {
        serial_debug_print("[mkfs_fat32] Boot-Sektor konnte nicht geschrieben werden.\n");
        return -1;
    }
    /* Sicherungskopie, wortgleich (siehe PHASE9_PLAN.md Abschnitt 5) */
    if (ata_write_sectors(drive, P(MKFS_FAT32_BACKUP_BOOT), f, sektor) != 0) {
        serial_debug_print("[mkfs_fat32] Sicherungs-Boot-Sektor konnte nicht geschrieben werden.\n");
        return -1;
    }

    /* ─── FSInfo-Sektor ─── */
    static uint8_t fsinfo[MKFS_MAX_SEKTOR];
    memset(fsinfo, 0, sizeof(fsinfo));
    /* Lead-Signatur 0x41615252, little-endian */
    fsinfo[0] = 0x52; fsinfo[1] = 0x52; fsinfo[2] = 0x61; fsinfo[3] = 0x41;
    /* Struct-Signatur 0x61417272 bei Offset 484, little-endian */
    fsinfo[484] = 0x72; fsinfo[485] = 0x72; fsinfo[486] = 0x41; fsinfo[487] = 0x61;
    /* Freie Cluster: alle bis auf den einen fuer das Root-Verzeichnis */
    uint32_t frei = gesamt_cluster - 1;
    fsinfo[488] = (uint8_t)(frei);
    fsinfo[489] = (uint8_t)(frei >> 8);
    fsinfo[490] = (uint8_t)(frei >> 16);
    fsinfo[491] = (uint8_t)(frei >> 24);
    /* Naechster wahrscheinlich freier Cluster: 3 (2 ist das Root-Verzeichnis) */
    fsinfo[492] = 3; fsinfo[493] = 0; fsinfo[494] = 0; fsinfo[495] = 0;
    /* Trail-Signatur 0xAA550000, little-endian, bei Offset 508 */
    fsinfo[508] = 0x00; fsinfo[509] = 0x00; fsinfo[510] = 0x55; fsinfo[511] = 0xAA;

    if (ata_write_sectors(drive, P(MKFS_FAT32_FSINFO_SEKTOR), f, fsinfo) != 0) {
        serial_debug_print("[mkfs_fat32] FSInfo-Sektor konnte nicht geschrieben werden.\n");
        return -1;
    }

    /* Restliche reservierte Sektoren (alle ausser Boot-Sektor,
     * FSInfo und Sicherungs-Boot-Sektor) sauber nullen statt mit
     * Datenmuell vom vorherigen Dateisystem stehen zu lassen. */
    if (nullen_schreiben(drive, P(2), (MKFS_FAT32_BACKUP_BOOT - 2) * f) != 0 ||
        nullen_schreiben(drive, P(MKFS_FAT32_BACKUP_BOOT + 1),
                         (MKFS_FAT32_RESERVED_SECTORS - MKFS_FAT32_BACKUP_BOOT - 1) * f) != 0) {
        serial_debug_print("[mkfs_fat32] Reservierte Sektoren konnten nicht genullt werden.\n");
        return -1;
    }

    /* ─── Beide FAT-Kopien ─── */
    uint64_t fat_start = MKFS_FAT32_RESERVED_SECTORS;   /* echte Sektoren ab Partitionsanfang */

    for (uint32_t kopie = 0; kopie < MKFS_FAT32_NUM_FATS; kopie++) {
        uint64_t basis = fat_start + (uint64_t)kopie * fat_groesse;

        /* Erster FAT-Sektor traegt die drei reservierten Eintraege:
         * FAT[0] = 0x0FFFFFF8 (Media-Typ im unteren Byte gespiegelt),
         * FAT[1] = 0x0FFFFFFF (laut Spezifikation reserviert),
         * FAT[2] = 0x0FFFFFFF (Root-Verzeichnis: genau ein Cluster,
         * also sofort Kettenende — kein Verzeichnis braucht mehr als
         * einen Cluster, solange es leer ist). Rest des Sektors und
         * alle folgenden Sektoren bleiben 0 (= frei). */
        static uint8_t erster_sektor[MKFS_MAX_SEKTOR];
        memset(erster_sektor, 0, sizeof(erster_sektor));
        uint32_t* eintraege = (uint32_t*)erster_sektor;
        eintraege[0] = 0x0FFFFFF8u;
        eintraege[1] = 0x0FFFFFFFu;
        eintraege[2] = 0x0FFFFFFFu;

        if (ata_write_sectors(drive, P(basis), f, erster_sektor) != 0) {
            serial_debug_print("[mkfs_fat32] FAT-Kopie konnte nicht geschrieben werden.\n");
            return -1;
        }
        if (fat_groesse > 1) {
            if (nullen_schreiben(drive, P(basis + 1), (fat_groesse - 1) * f) != 0) {
                serial_debug_print("[mkfs_fat32] FAT-Kopie konnte nicht genullt werden.\n");
                return -1;
            }
        }
    }

    /* ─── Root-Verzeichnis (Cluster 2) ─── */
    uint64_t data_start = fat_start + (uint64_t)MKFS_FAT32_NUM_FATS * fat_groesse;

    if (nullen_schreiben(drive, P(data_start), sektoren_pro_cluster * f) != 0) {
        serial_debug_print("[mkfs_fat32] Root-Verzeichnis konnte nicht genullt werden.\n");
        return -1;
    }

    /* Volume-Label zusaetzlich als Verzeichniseintrag (ATTR_VOLUME_ID)
     * im ersten Slot des Root-Verzeichnisses ablegen — ohne den zeigt
     * z.B. der Windows-Explorer keinen Datentraegernamen an, obwohl
     * er im BPB steht. Kein Muss laut FAT32-Spezifikation, aber ein
     * kleiner, billiger Kompatibilitaetsgewinn. */
    if (volume_label && volume_label[0]) {
        static uint8_t root_sektor[MKFS_MAX_SEKTOR];
        memset(root_sektor, 0, sizeof(root_sektor));
        struct fat32_dir_entry* eintrag = (struct fat32_dir_entry*)root_sektor;
        memcpy(eintrag->name, label, 11);
        eintrag->attributes = 0x08;   /* ATTR_VOLUME_ID */

        uint16_t datum, zeit;
        /* Gleiche Bit-Kodierung wie fat32.c's fat32_datum_zeit_jetzt()
         * (siehe dort) — hier absichtlich eigenstaendig nachgebaut,
         * damit mkfs_fat32.c keine private fat32.c-Funktion braucht. */
        int jahr = (int)t.year - 1980;
        if (jahr < 0) jahr = 0;
        if (jahr > 127) jahr = 127;
        datum = (uint16_t)((jahr << 9) | ((t.month & 0x0F) << 5) | (t.day & 0x1F));
        zeit  = (uint16_t)(((t.hours & 0x1F) << 11) | ((t.minutes & 0x3F) << 5) | ((t.seconds / 2) & 0x1F));
        eintrag->creation_date = datum;
        eintrag->creation_time = zeit;
        eintrag->write_date = datum;
        eintrag->write_time = zeit;

        if (ata_write_sectors(drive, P(data_start), f, root_sektor) != 0) {
            serial_debug_print("[mkfs_fat32] Volume-Label-Eintrag konnte nicht geschrieben werden.\n");
            return -1;
        }
    }

    return 0;
#undef P
}

/* --- Nov 2026: Dateisystem waehlen / erkennen --- */
int mkfs_formatieren(int drive, uint64_t start_lba, uint64_t sektoren, const char* volume_label, int fs) {
#ifdef MKFS_EXFAT_VERSATZ
    /* Bootmanager: exfat.c schreibt dort ueber ex_ext_schreiben(); ab diesem Versatz geht das an diskparts Platten */
    if (fs == MKFS_FS_EXFAT) drive += MKFS_EXFAT_VERSATZ;
#endif
    if (fs == MKFS_FS_EXFAT) {
#ifdef MKFS_EXFAT_VERSATZ
        exfat_format_sektor = blockdev_nativ_sektor(drive - MKFS_EXFAT_VERSATZ);
#else
        exfat_format_sektor = blockdev_nativ_sektor(drive);
#endif
        return exfat_formatieren(drive, start_lba, sektoren, volume_label, 0) == 0 ? 0 : -1;
    }
    if (sektoren > 0xFFFFFFFFull) sektoren = 0xFFFFFFFFull;   /* FAT32: 32-Bit-Sektorzahl im Bootsektor */
    return mkfs_fat32_formatieren(drive, start_lba, (uint32_t)sektoren, volume_label);
}

int mkfs_dateisystem_erkennen(int drive, uint64_t start_lba, char* name, int max) {
    static uint8_t s0[4096];
    if (max > 0) name[0] = 0;
    if (ata_read_sectors(drive, start_lba, 1, s0) != 0) return -1;
    const char* n = "";
    if (s0[510] == 0x55 && s0[511] == 0xAA) {
        if (exfat_ist_exfat(s0)) n = "exFAT";
        else if (memcmp(s0 + 3, "NTFS    ", 8) == 0) n = "NTFS";
        else if (memcmp(s0 + 82, "FAT32   ", 8) == 0) n = "FAT32";
        else if (memcmp(s0 + 54, "FAT16   ", 8) == 0) n = "FAT16";
        else if (memcmp(s0 + 54, "FAT12   ", 8) == 0) n = "FAT12";
    }
    int i = 0; for (; n[i] && i < max - 1; i++) name[i] = n[i];
    if (max > 0) name[i] = 0;
    return 0;
}
