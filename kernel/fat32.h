/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef FAT32_H
#define FAT32_H

#include <stdint.h>

/*
 * FAT32 Dateisystem-Treiber
 *
 * Liest und schreibt FAT32-formatierte Partitionen.
 *
 * FAT32 Struktur:
 *   Sektor 0:        Boot Sector (BPB — BIOS Parameter Block)
 *   Reserved Sectors: Meist 32 Sektoren
 *   FAT Region:      File Allocation Table (2 Kopien)
 *   Data Region:     Cluster mit Verzeichnissen und Dateidaten
 *
 * Cluster-Kette:
 *   Jeder FAT-Eintrag (32 Bit) zeigt auf den nächsten Cluster.
 *   0x0FFFFFF8+ = Ende der Kette
 *   0x00000000  = Freier Cluster
 */

/* FAT32 Boot Sector / BPB */
struct fat32_bpb {
    uint8_t  jump[3];
    char     oem_name[8];
    uint16_t bytes_per_sector;
    uint8_t  sectors_per_cluster;
    uint16_t reserved_sectors;
    uint8_t  num_fats;
    uint16_t root_entry_count;     /* 0 für FAT32 */
    uint16_t total_sectors_16;     /* 0 für FAT32 */
    uint8_t  media_type;
    uint16_t fat_size_16;          /* 0 für FAT32 */
    uint16_t sectors_per_track;
    uint16_t num_heads;
    uint32_t hidden_sectors;
    uint32_t total_sectors_32;

    /* FAT32-spezifisch */
    uint32_t fat_size_32;          /* Sektoren pro FAT */
    uint16_t ext_flags;
    uint16_t fs_version;
    uint32_t root_cluster;         /* Erster Cluster des Root-Verzeichnisses */
    uint16_t fs_info_sector;
    uint16_t backup_boot_sector;
    uint8_t  reserved[12];
    uint8_t  drive_number;
    uint8_t  reserved1;
    uint8_t  boot_signature;
    uint32_t volume_serial;
    char     volume_label[11];
    char     fs_type[8];           /* "FAT32   " */
} __attribute__((packed));

/* FAT32 Verzeichniseintrag (32 Bytes) */
struct fat32_dir_entry {
    char     name[11];             /* 8.3 Format (DATEI   TXT) */
    uint8_t  attributes;
    uint8_t  nt_reserved;
    uint8_t  creation_time_tenths;
    uint16_t creation_time;
    uint16_t creation_date;
    uint16_t last_access_date;
    uint16_t first_cluster_high;   /* Obere 16 Bit */
    uint16_t write_time;
    uint16_t write_date;
    uint16_t first_cluster_low;    /* Untere 16 Bit */
    uint32_t file_size;
} __attribute__((packed));

/* FAT32 Dateisystem-Kontext */
struct fat32_fs {
    int      drive;                /* ATA-Laufwerk */
    uint64_t partition_lba;        /* Start-Sektor der Partition (64 Bit: Partitionen hinter 2 TB) */
    uint64_t fat_start_lba;        /* Erster Sektor der FAT */
    uint64_t data_start_lba;       /* Erster Sektor der Daten-Region */
    uint32_t root_cluster;
    uint32_t sectors_per_cluster;
    uint32_t bytes_per_cluster;
    uint32_t fat_size;             /* Sektoren pro FAT */
    uint32_t total_clusters;
    uint8_t  sector_buf[512];      /* Temporärer Sektor-Buffer */
    uint8_t  cluster_buf[4096];    /* Puffer fuer EINEN Verzeichnis-Block (hoechstens 4 KB, siehe db_* in fat32.c) */
    /* ── Ab Phase 5.12 ── */
    uint8_t  num_fats;             /* Anzahl FAT-Kopien (meist 2) */
    uint32_t total_sectors;        /* Sektoren der Partition */
    uint64_t fsinfo_lba;           /* FSInfo-Sektor, 0 = keiner */
    uint32_t free_hint;            /* Wo die Suche nach freien Clustern beginnt */
    int      fi_zaehler_gueltig;   /* Freizaehler fuer FSInfo (siehe fat32.c) -- gehoert zum Dateisystem, wird mit dem Zustand umgeschaltet */
    uint32_t fi_zaehler_frei;
};

int  fat32_mount(int drive, uint64_t partition_lba);
int  fat32_read_cluster(uint32_t cluster, void* buf);   /* ganzer Cluster: buf braucht fat32_bytes_pro_cluster_lesen() Byte (bis 64 KB) */
/* Verzeichnis-Bloecke (hoechstens 4 KB; Kennung aus fat32_list_dir_ex()/fat32_finde_ort() out_cluster) */
int      fat32_verzeichnisblock_lesen(uint32_t id, void* buf);
int      fat32_verzeichnisblock_schreiben(uint32_t id, const void* buf);
uint32_t fat32_verzeichnisblock_bytes(void);
uint32_t fat32_next_cluster(uint32_t cluster);
int  fat32_trim(uint64_t* gemeldet);   /* freie Cluster als unbelegt melden (SSD): 0, -1, -2 = kein TRIM */
int  fat32_find_entry(uint32_t dir_cluster, const char* name,
                      struct fat32_dir_entry* out_entry);
/* Wie fat32_list_dir, liefert aber zusaetzlich den Cluster und
 * den physischen Platz des Eintrags — beides wird gebraucht, um
 * den langen Namen dazu zu finden. */
int  fat32_list_dir_ex(uint32_t dir_cluster, int index,
                       struct fat32_dir_entry* out_entry,
                       uint32_t* out_cluster, int* out_slot);

int  fat32_list_dir(uint32_t dir_cluster, int index,
                    struct fat32_dir_entry* out_entry);
int  fat32_read_file(uint32_t first_cluster, uint32_t offset,
                     void* buf, uint32_t count);
uint32_t fat32_alloc_cluster(void);
int  fat32_write_file(uint32_t first_cluster, uint32_t offset,
                      const void* buf, uint32_t count);
int  fat32_create_entry(uint32_t dir_cluster, const char* name,
                        uint8_t attributes, uint32_t* out_cluster);

/* ═══ Phase 5.12: Schreiben ═══ */

/* Schreibsperre. Nach dem Mounten ist Schreiben AUS.
 * Muss bewusst freigeschaltet werden. */
void fat32_enable_write(int enabled);
int  fat32_write_enabled(void);

/* Fuer ScanDisk (Systemwerkzeuge) — Lesezugriff auf den aktuell
 * aktiven Laufwerkszustand (siehe vfs.c: laufwerk_aktivieren(), der
 * globale fs-Zustand wird pro Laufwerk ein-/ausgetauscht — diese
 * Getter liefern also immer den Stand des GERADE aktiven Laufwerks,
 * genau wie alle anderen fat32_*-Funktionen auch). */
uint32_t fat32_root_cluster_lesen(void);
uint32_t fat32_total_clusters_lesen(void);
uint32_t fat32_freie_cluster_lesen(void);      /* 0xFFFFFFFF = unbekannt */
uint32_t fat32_bytes_pro_cluster_lesen(void);

/* Rohe Cluster-Daten an eine ABSOLUTE Cluster-Nummer schreiben —
 * Gegenstueck zu fat32_read_cluster(). Fuer Defragmentierung
 * (Systemwerkzeuge): Dateiinhalte muessen an eine neue Stelle
 * kopiert werden koennen, OHNE ueber first_cluster+offset zu gehen
 * (fat32_write_file()) — die neue Stelle hat ja noch gar keinen
 * gueltigen Verzeichniseintrag, solange der Kopiervorgang nicht
 * abgeschlossen und verifiziert ist (siehe Sicherheits-Ueberlegung
 * in defrag.c). */
int fat32_write_cluster(uint32_t cluster, const void* buf);

/* Vergleicht die FAT-Kopien und meldet abweichende Cluster-Nummern
 * (bis zu max_anzahl) — siehe fat32.c fuer die Begruendung, warum das
 * hier statt in scandisk.c implementiert ist. Gibt die GESAMTZAHL
 * gefundener Abweichungen zurueck (kann groesser als max_anzahl sein,
 * genau wie bei manifest_pruefen() — der Aufrufer sieht am
 * Rueckgabewert, ob abgeschnitten wurde), oder -1 bei einem Lesefehler. */
int fat32_fat_kopien_vergleichen(uint32_t* out_abweichende_cluster, int max_anzahl);

/* FAT-Eintrag direkt setzen — war bisher intern (static), jetzt
 * oeffentlich, WEIL ScanDisk echte Struktur-Reparaturen braucht
 * (verlorene Cluster freigeben, eine Kette an einer ungueltigen
 * Stelle sauber abschneiden). Bewusst kein Schutz vor Missbrauch
 * ausserhalb von ScanDisk — siehe die generelle Ring-0-Haltung
 * dieses Projekts (Phase 8.6, PHASE8_6_PLAN.md Abschnitt 2):
 * Sorgfalt beim Aufrufer, nicht Speicherschutz im Kernel. */
int fat32_set_cluster(uint32_t cluster, uint32_t value);

/* Selbsttest: schreibt ein Muster in einen Cluster, liest zurück,
 * vergleicht. Muss bestehen, bevor man dem Treiber traut.
 * Rückgabe: 1 = bestanden, 0 = fehlgeschlagen. */
int  fat32_write_selftest(void);

/* Cluster-Kette freigeben. Rückgabe: Anzahl freigegebener Cluster. */
uint32_t fat32_free_chain(uint32_t first_cluster);

/* Verzeichniseintrag aktualisieren (Größe, Startcluster, Datum).
 * Sucht den Eintrag anhand des Namens im angegebenen Verzeichnis. */
int  fat32_update_entry(uint32_t dir_cluster, const char* name,
                        uint32_t first_cluster, uint32_t file_size);

/* Datei anlegen, schreiben, löschen — die bequeme Ebene */
int  fat32_create_file(uint32_t dir_cluster, const char* name);
int  fat32_write_named(uint32_t dir_cluster, const char* name,
                       const void* buf, uint32_t len);
int  fat32_delete(uint32_t dir_cluster, const char* name);
int  fat32_mkdir(uint32_t dir_cluster, const char* name);

/* FSInfo-Sektor aktualisieren (freie Cluster, nächster freier) */
int  fat32_update_fsinfo(void);

/* ═══ Lange Dateinamen (LFN) ═══ */

/* Maximale Laenge, die dieser Treiber verarbeitet */
#define FAT32_MAX_NAME 128

/* LFN-Eintrag (32 Byte, Attribut 0x0F).
 * Steht RUECKWAERTS vor dem zugehoerigen 8.3-Eintrag. */
struct fat32_lfn_entry {
    uint8_t  order;          /* Nummer, letzter Eintrag: | 0x40 */
    uint16_t name1[5];       /* Zeichen 1-5   (UTF-16) */
    uint8_t  attributes;     /* immer 0x0F */
    uint8_t  type;           /* immer 0 */
    uint8_t  checksum;       /* Pruefsumme des 8.3-Namens */
    uint16_t name2[6];       /* Zeichen 6-11 */
    uint16_t first_cluster;  /* immer 0 */
    uint16_t name3[2];       /* Zeichen 12-13 */
} __attribute__((packed));

/* Pruefsumme ueber die 11 Bytes des 8.3-Namens.
 * Stimmt sie nicht, verwirft Windows die LFN-Eintraege stillschweigend. */
uint8_t fat32_lfn_checksum(const char* name83);

/* Datei mit langem Namen anlegen. Erzeugt automatisch einen
 * passenden 8.3-Kurznamen (NAME~1.TXT) und die LFN-Eintraege. */
int fat32_create_long(uint32_t dir_cluster, const char* langname,
                      uint8_t attributes, uint32_t* out_cluster);

/* Langen Namen eines Eintrags ermitteln.
 * index ist die Position des 8.3-Eintrags im Verzeichnis.
 * Rueckgabe: 1 wenn ein LFN gefunden wurde, sonst 0. */
int fat32_get_long_name(uint32_t dir_cluster, int index,
                        char* out, int max_len);

/* Eintrag anhand des LANGEN Namens suchen */
int fat32_find_long(uint32_t dir_cluster, const char* langname,
                    struct fat32_dir_entry* out_entry);

/* Loeschen mit langem Namen — entwertet auch alle LFN-Eintraege */
int fat32_delete_long(uint32_t dir_cluster, const char* langname);

/* Eintrag suchen — erst 8.3, dann langer Name. 0 = gefunden. */
int fat32_find_any(uint32_t dir_cluster, const char* name,
                   struct fat32_dir_entry* out_entry);

/* Physischen Ort eines Eintrags finden — sucht nach 8.3-Namen
 * UND nach langem Namen. 0 = gefunden. */
int fat32_finde_ort(uint32_t dir_cluster, const char* name,
                    uint32_t* out_cluster, int* out_slot);

/* Eintrag umbenennen — aendert nur den Verzeichniseintrag.
 * Funktioniert auch bei Ordnern und braucht keinen freien Platz. */
int fat32_rename(uint32_t dir_cluster, const char* alt, const char* neu);
/* Nov 2026 */
int fat32_verschieben(uint32_t alt_dir, const char* alt, uint32_t neu_dir, const char* neu);
int fat32_attribute_setzen(uint32_t dir, const char* name, uint8_t attr);
int fat32_zeiten_setzen(uint32_t dir, const char* name, uint32_t schreib, uint32_t erstellt, uint16_t zugriff);
int fat32_kuerzen(uint32_t dir, const char* name, uint32_t* first_cluster, uint32_t neue_groesse);

/* Ist ein Verzeichnis leer? ("." und ".." zaehlen nicht)
 * 1 = leer, 0 = enthaelt etwas, -1 = Fehler. */
int fat32_dir_ist_leer(uint32_t dir_cluster);

/* Hilfsfunktionen */
void fat32_name_to_8_3(const char* name, char* out);
void fat32_8_3_anzeige(const char* fat_name, uint8_t nt, char* out);   /* nt = Byte 12 des Eintrags */
void fat32_8_3_to_name(const char* fat_name, char* out);

struct fat32_fs* fat32_get_fs(void);

/* Anzahl der Schreibversuche seit dem Start (siehe fat32.c): ScanDisk/Defrag erkennen damit fremde Schreibzugriffe. */
uint32_t fat32_schreibzaehler(void);

#endif /* FAT32_H */
