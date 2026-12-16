/* SPDX-License-Identifier: MPL-2.0
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "fat32.h"
#include "trim.h"
#include "io.h"
#include "ata.h"
#include "string.h"
#include "console.h"
#include "serial.h"
#include "dma.h"

/* Kleinschreibung fuer Namensvergleiche wie Windows: ASCII und Latin-1 (Ae/ae usw.), nicht nur A-Z */
static uint8_t klein_latin1(uint8_t c) {
    if (c >= 'A' && c <= 'Z') return (uint8_t)(c + 32);
    if (c >= 0xC0 && c <= 0xDE && c != 0xD7) return (uint8_t)(c + 32);
    return c;
}


static struct fat32_fs fs;

/* Zwischengespeicherte Anzahl freier Cluster fuer FSInfo (Leistungsfix): fat32_update_fsinfo() zaehlte frueher bei
 * JEDEM Aufruf die komplette FAT (auf einem grossen USB-Stick viele MB Lesen = Sekunden Stillstand pro Datei).
 * Jetzt: einmal pro Einhaengen zaehlen, danach in fat32_set_cluster() (der einzigen Stelle, die die FAT aendert)
 * mitfuehren. Wird bei jedem Einhaengen verworfen. */
#define fi_zaehler_gueltig (fs.fi_zaehler_gueltig)
#define fi_zaehler_frei    (fs.fi_zaehler_frei)

/* Kettenzeiger (Leistungsfix): fat32_read_file()/fat32_write_file() liefen bei JEDEM Aufruf die Clusterkette vom Dateianfang
 * bis zur Position ab -- ein FAT-Sektor-Lesezugriff pro Cluster, also quadratisch ueber eine ganze Datei (4 MB = Minuten,
 * auf USB-Sticks praktisch ein Einfrieren). Gemerkt wird der zuletzt benutzte Cluster samt Index in der Kette; jede
 * Aenderung an der FAT ausserhalb des eigenen Verlaengerns (fat32_set_cluster) verwirft ihn. */
/* Erweiterung (Nov 2026, Linux-Abbild in 256-MB-Teildateien): EINE gemerkte Position reichte nicht -- das ext2 der
 * Linux-Laufzeit springt zwischen sechs Teildateien und innerhalb davon vor und zurueck; jeder Ruecksprung lief die Kette
 * vom Anfang ab (bis 65536 Schritte je 4-KB-Block, Steam-Entpacken = minutenlanger Stillstand unter der Kernel-Sperre).
 * Jetzt: bis zu KK_DATEIEN Dateien, je zuletzt benutzter Cluster + Stuetzpunkte alle KK_ABSTAND Cluster.
 * Gueltig bleibt das nur, solange die FAT nicht ausserhalb des eigenen Verlaengerns geaendert wird (wie bisher). */
#ifdef FAT32_OHNE_PORTIO
#define KK_DATEIEN 1
#define KK_PUNKTE 16
#else
#define KK_DATEIEN 8
#define KK_PUNKTE 4096
#endif
#define KK_ABSTAND 32
static struct kk { int gueltig; int drive; uint64_t plba; uint32_t first, idx, cluster; uint64_t benutzt; uint32_t punkt[KK_PUNKTE]; } kk[KK_DATEIEN];
static uint64_t kk_takt;
static struct { int gueltig; uint32_t idx, cluster; } kette;   /* Ergebnis der letzten Suche (kette_passt -> kette.cluster/idx) */
static uint32_t fi_geschrieben; static int fi_geschrieben_gueltig;   /* zuletzt in FSInfo geschriebener Freiwert */
static int fi_geschrieben_drive = -1; static uint64_t fi_geschrieben_plba;   /* ... und fuer welches Dateisystem */
static int kette_schonend = 0;   /* 1 = gerade eigenes Verlaengern in write_file: Karte bleibt gueltig */
static void kette_alle_vergessen(void) { for (int i = 0; i < KK_DATEIEN; i++) kk[i].gueltig = 0; kette.gueltig = 0; }
static struct kk* kk_suchen(uint32_t first, int anlegen) {
    struct kk* alt = &kk[0];
    for (int i = 0; i < KK_DATEIEN; i++) {
        if (kk[i].gueltig && kk[i].first == first && kk[i].drive == fs.drive && kk[i].plba == fs.partition_lba) { kk[i].benutzt = ++kk_takt; return &kk[i]; }
        if (!kk[i].gueltig || kk[i].benutzt < alt->benutzt) alt = &kk[i];
    }
    if (!anlegen) return 0;
    memset(alt, 0, sizeof *alt);
    alt->gueltig = 1; alt->drive = fs.drive; alt->plba = fs.partition_lba; alt->first = first; alt->idx = 0; alt->cluster = first; alt->benutzt = ++kk_takt;
    return alt;
}
/* Bester bekannter Startpunkt <= skip; 1 = gefunden (kette.idx/kette.cluster) */
static int kette_passt(uint32_t first, uint32_t skip) {
    struct kk* k = kk_suchen(first, 0); if (!k) return 0;
    uint32_t bi = 0, bc = 0; int da = 0;
    if (k->idx <= skip && k->cluster) { bi = k->idx; bc = k->cluster; da = 1; }
    int32_t p = (int32_t)(skip / KK_ABSTAND);
    if (p >= KK_PUNKTE) p = KK_PUNKTE - 1;
    for (; p >= 0; p--) {   /* naechster bekannter Stuetzpunkt unterhalb von skip, falls naeher als die letzte Position */
        if (da && (uint32_t)p * KK_ABSTAND <= bi) break;
        if (k->punkt[p]) { bi = (uint32_t)p * KK_ABSTAND; bc = k->punkt[p]; da = 1; break; }
    }
    if (!da) return 0;
    kette.gueltig = 1; kette.idx = bi; kette.cluster = bc;
    return 1;
}
static void kette_merken(uint32_t first, uint32_t idx, uint32_t cluster) {
    struct kk* k = kk_suchen(first, 1);
    k->idx = idx; k->cluster = cluster;
    if (idx % KK_ABSTAND == 0 && idx / KK_ABSTAND < KK_PUNKTE) k->punkt[idx / KK_ABSTAND] = cluster;
}
static int fs_mounted = 0;

/* FAT-Sektor-Cache (Leistungsfix, Installer-Kopie): next_cluster/set_cluster/alloc lasen fuer JEDEN Cluster mehrfach
 * denselben FAT-Sektor neu von der Platte (bei USB-Sticks je ein kompletter Bulk-Umlauf). Ein Sektor (128 Eintraege)
 * wird jetzt gemerkt; set_cluster schreibt weiterhin sofort in alle FAT-Kopien (Write-Through), der Cache ist also nie
 * "schmutziger" als die Platte. Alle FAT-Schreibzugriffe laufen ueber fat32_set_cluster; fat32_mount() leert ihn. */
static uint8_t  fc_buf[512];
static uint64_t fc_lba;
static int      fc_drive = -1;   /* Nov 2026: auch das Laufwerk gehoert zum Schluessel - zwei FAT32-Partitionen auf
                                  * VERSCHIEDENEN Platten mit gleichem Start (z. B. beide bei 1 MB) haben ihre FAT an
                                  * derselben LBA; ohne das bekam die zweite den FAT-Sektor der ersten (zerrissene Ketten
                                  * beim Kopieren zwischen ihnen, gefunden beim Installer-Test) */
static int      fc_ok = 0;
static int fat_sektor_lesen(uint64_t lba) {
    if (fc_ok && fc_lba == lba && fc_drive == fs.drive) return 0;
    fc_ok = 0;
    if (ata_read_sectors(fs.drive, lba, 1, fc_buf) != 0) return -1;
    fc_lba = lba; fc_drive = fs.drive; fc_ok = 1;
    return 0;
}

int fat32_mount(int drive, uint64_t partition_lba) {
    fc_ok = 0;
    memset(&fs, 0, sizeof(fs));
    fs.drive = drive;
    fs.partition_lba = partition_lba;

    /* Boot-Sektor lesen */
    if (ata_read_sectors(drive, partition_lba, 1, fs.sector_buf) != 0) {
        return -1;
    }

    struct fat32_bpb* bpb = (struct fat32_bpb*)fs.sector_buf;

    /* Validierung */
    /* Nov 2026: 512..4096 Byte pro Sektor ("4Kn"-Platten). Die Plattenschicht arbeitet in 512-Byte-Einheiten -
     * alle Sektorangaben aus dem Bootsektor werden hier umgerechnet, der Rest des Treibers bleibt bei 512. */
    uint32_t bps = bpb->bytes_per_sector;
    if (bps != 512 && bps != 1024 && bps != 2048 && bps != 4096) return -1;
    uint32_t f = bps / 512;
    if (bpb->num_fats == 0) return -1;
    if (bpb->fat_size_32 == 0) return -1;

    /* Parameter extrahieren */
    fs.sectors_per_cluster = bpb->sectors_per_cluster * f;
    fs.bytes_per_cluster = fs.sectors_per_cluster * 512;
    fs.fat_size = bpb->fat_size_32 * f;
    fs.root_cluster = bpb->root_cluster;

    fs.fat_start_lba = partition_lba + (uint64_t)bpb->reserved_sectors * f;
    fs.data_start_lba = fs.fat_start_lba + (bpb->num_fats * fs.fat_size);

    /* Phase 5.12: Angaben, die zum Schreiben gebraucht werden */
    fs.num_fats      = bpb->num_fats;
    fs.total_sectors = bpb->total_sectors_32 * f;
    fs.fsinfo_lba    = bpb->fs_info_sector
                       ? (partition_lba + (uint64_t)bpb->fs_info_sector * f) : 0;
    fs.free_hint     = 2;

    /* Cluster bis 64 KB (Spezifikation: hoechstens 32 KB, einige Systeme schreiben 64 KB). Verzeichnisse laufen in
     * Bloecken zu hoechstens 4 KB (db_* unten), Dateien in Stuecken zu hoechstens 4 KB oder als zusammenhaengender Lauf. */
    if (fs.sectors_per_cluster == 0 || (fs.sectors_per_cluster & (fs.sectors_per_cluster - 1)) || fs.bytes_per_cluster > 65536) return -1;

    uint32_t data_sectors = fs.total_sectors - (bpb->reserved_sectors * f +
                            bpb->num_fats * fs.fat_size);
    fs.total_clusters = data_sectors / fs.sectors_per_cluster;

    kette_alle_vergessen();
    fi_zaehler_gueltig = 0; fi_geschrieben_gueltig = 0;   /* anderes/neu eingehaengtes Dateisystem: Zaehlung ungueltig */
    fs_mounted = 1;
    return 0;
}

struct fat32_fs* fat32_get_fs(void) {
    return fs_mounted ? &fs : 0;
}

/* ═══════════════════════════════════════════════════════════
 * Phase 5.12 — Sicherheitsschicht
 * ═══════════════════════════════════════════════════════════ */

static int write_enabled = 0;

void fat32_enable_write(int enabled) { write_enabled = enabled ? 1 : 0; }
int  fat32_write_enabled(void)       { return write_enabled; }

/* Fuer ScanDisk — siehe fat32.h. */
uint32_t fat32_root_cluster_lesen(void)   { return fs.root_cluster; }
#ifndef FAT32_OHNE_PORTIO   /* nicht im UEFI-Bootmanager */
static uint64_t cluster_to_lba(uint32_t cluster);
/* TRIM (Dez 2026): freie Cluster (FAT-Eintrag 0) dem Laufwerk als unbelegt melden. Liest die FAT in 32-Sektor-Stuecken.
 * *gemeldet = Sektoren (512 Byte). Rueckgabe wie ata_trim(): 0, -1 Fehler, -2 Geraet kann kein TRIM. */
int fat32_trim(uint64_t* gemeldet) {
    if (gemeldet) *gemeldet = 0;
    if (!ata_trim_unterstuetzt(fs.drive)) return -2;
    static uint8_t puffer[32 * 512];
    struct trim_bereich t[64]; int m = 0; uint64_t summe = 0;
    uint32_t lauf_start = 0, lauf_n = 0, letzter = fs.total_clusters + 2;
    for (uint32_t sektor = 0; sektor < fs.fat_size; sektor += 32) {
        uint32_t rest = fs.fat_size - sektor, n = rest < 32 ? rest : 32;
        if (ata_read_sectors(fs.drive, fs.fat_start_lba + sektor, n, puffer) != 0) return -1;
        uint32_t* e = (uint32_t*)puffer;
        for (uint32_t s = 0; s < n * 128; s++) {
            uint32_t c = sektor * 128 + s;
            if (c < 2) continue;
            if (c >= letzter) goto ende;
            if ((e[s] & 0x0FFFFFFF) == 0) { if (!lauf_n) lauf_start = c; lauf_n++; continue; }
            if (!lauf_n) continue;
            t[m].lba = cluster_to_lba(lauf_start); t[m].anzahl = (uint64_t)lauf_n * fs.sectors_per_cluster;
            summe += t[m].anzahl; m++; lauf_n = 0;
            if (m == 64) { int r = ata_trim(fs.drive, t, m); if (r != 0) return r; m = 0; }
        }
    }
ende:
    if (lauf_n) { t[m].lba = cluster_to_lba(lauf_start); t[m].anzahl = (uint64_t)lauf_n * fs.sectors_per_cluster; summe += t[m].anzahl; m++; }
    if (m > 0) { int r = ata_trim(fs.drive, t, m); if (r != 0) return r; }
    if (gemeldet) *gemeldet = summe;
    return 0;
}

#endif

uint32_t fat32_total_clusters_lesen(void) { return fs.total_clusters; }

/* Freie Cluster (fuer die Laufwerksanzeige im Explorer). Rein lesend, funktioniert auch bei gesperrtem
 * Schreiben. Nutzt den gepflegten Zaehler (siehe fi_zaehler_*); ist er noch nicht gueltig, wird die FAT
 * einmal gelesen (in grossen Haeppchen, siehe fat32_update_fsinfo). 0xFFFFFFFF = nicht ermittelbar. */
uint32_t fat32_freie_cluster_lesen(void) {
    if (fi_zaehler_gueltig) return fi_zaehler_frei;
    static uint8_t puffer[32 * 512];
    uint32_t frei = 0, letzter = fs.total_clusters + 2;
    for (uint32_t sektor = 0; sektor < fs.fat_size; sektor += 32) {
        uint32_t rest = fs.fat_size - sektor;
        uint32_t n = rest < 32 ? rest : 32;
        if (ata_read_sectors(fs.drive, fs.fat_start_lba + sektor, n, puffer) != 0) return 0xFFFFFFFFu;
        uint32_t* e = (uint32_t*)puffer;
        for (uint32_t s = 0; s < n; s++) {
            for (uint32_t i = 0; i < 128; i++) {
                uint32_t c = (sektor + s) * 128 + i;
                if (c < 2) continue;
                if (c >= letzter) goto fertig;
                if ((e[s * 128 + i] & 0x0FFFFFFF) == 0) frei++;
            }
        }
    }
fertig:
    fi_zaehler_frei = frei;
    fi_zaehler_gueltig = 1;
    return frei;
}
uint32_t fat32_bytes_pro_cluster_lesen(void) { return fs.bytes_per_cluster; }

/* Vergleicht die erste FAT-Kopie gegen alle weiteren (siehe
 * fs.num_fats) und meldet abweichende Cluster-Nummern zurueck.
 * In fat32.c belassen statt in scandisk.c, weil es auf die privaten
 * Low-Level-Felder von fs zugreift (fat_start_lba, fat_size,
 * num_fats, drive) — dieselbe Kapselungs-Ueberlegung wie beim
 * Rest dieser Datei. Liest in Haeppchen von 32 Sektoren (siehe
 * fat32_update_fsinfo() fuer dieselbe, dort schon bewaehrte
 * Performance-Lektion — auf einem langsamen Laufwerk waeren
 * einzelne Sektor-Lesevorgaenge pro Vergleich viel zu langsam). */
int fat32_fat_kopien_vergleichen(uint32_t* out_abweichende_cluster, int max_anzahl) {
    if (fs.num_fats < 2) return 0;   /* nur eine Kopie — nichts zu vergleichen */

    #define SCANDISK_FAT_BATCH 32
    static uint8_t puffer_a[SCANDISK_FAT_BATCH * 512];
    static uint8_t puffer_b[SCANDISK_FAT_BATCH * 512];

    int gefunden = 0;

    for (uint32_t sektor = 0; sektor < fs.fat_size; sektor += SCANDISK_FAT_BATCH) {
        uint32_t verbleibend = fs.fat_size - sektor;
        uint32_t batch = (verbleibend < SCANDISK_FAT_BATCH) ? verbleibend : SCANDISK_FAT_BATCH;

        if (ata_read_sectors(fs.drive, fs.fat_start_lba + sektor, batch, puffer_a) != 0) return -1;
        if (ata_read_sectors(fs.drive, fs.fat_start_lba + fs.fat_size + sektor, batch, puffer_b) != 0) return -1;

        uint32_t* eintraege_a = (uint32_t*)puffer_a;
        uint32_t* eintraege_b = (uint32_t*)puffer_b;
        uint32_t eintraege_im_batch = batch * 128;   /* 512 Byte / 4 Byte pro Eintrag */

        for (uint32_t i = 0; i < eintraege_im_batch; i++) {
            uint32_t cluster = sektor * 128 + i;
            if (cluster >= fs.total_clusters + 2) break;

            uint32_t wert_a = eintraege_a[i] & 0x0FFFFFFF;
            uint32_t wert_b = eintraege_b[i] & 0x0FFFFFFF;
            if (wert_a != wert_b) {
                if (gefunden < max_anzahl) out_abweichende_cluster[gefunden] = cluster;
                gefunden++;
            }
        }
    }
    #undef SCANDISK_FAT_BATCH

    return gefunden;
}

/*
 * Jeder Schreibzugriff laeuft hier durch.
 *
 * Geprueft wird, ob die Ziel-LBA INNERHALB der gemounteten Partition
 * liegt. Das ist kein Widerspruch zur Regel "der Nutzer hat das
 * letzte Wort": Wenn ein Rechenfehler den Zugriff auf Sektor 0
 * lenkt, hat das System den Wunsch des Nutzers NICHT erfuellt.
 * Die Pruefung sorgt dafuer, dass wirklich passiert, was gemeint war.
 *
 * Wer bewusst ausserhalb schreiben will, nimmt den Rohzugriff
 * (Warnstufe 6) — das ist dann eine Entscheidung, kein Versehen.
 */
/* Zaehlt jeden Schreibversuch auf den Datentraeger (auch fehlgeschlagene). ScanDisk/Defrag geben die Kernel-Sperre zwischendurch frei und
 * erkennen daran, dass ein anderer Task waehrenddessen geschrieben hat. Schreibzugriffe an fat32.c vorbei (Rohzugriff) zaehlen nicht. */
volatile uint32_t g_fat32_schreibzaehler = 0;
uint32_t fat32_schreibzaehler(void) { return g_fat32_schreibzaehler; }

static int fat_write(uint64_t lba, uint32_t count, const void* buf) {
    g_fat32_schreibzaehler++;
    if (!write_enabled) return -1;
    if (!fs_mounted)    return -1;

    if (lba < fs.partition_lba) return -1;
    if (fs.total_sectors) {
        uint64_t ende = fs.partition_lba + fs.total_sectors;
        if (lba + count > ende) return -1;
    }

    return ata_write_sectors(fs.drive, lba, count, buf);
}

#define FAT_LAUF_MAX (256u * 1024u)

/* Cluster-Nummer → LBA-Sektor */
static uint64_t cluster_to_lba(uint32_t cluster) {
    return fs.data_start_lba + (uint64_t)(cluster - 2) * fs.sectors_per_cluster;
}

int fat32_read_cluster(uint32_t cluster, void* buf) {
    if (cluster < 2) return -1;
    uint64_t lba = cluster_to_lba(cluster);
    return ata_read_sectors(fs.drive, lba, fs.sectors_per_cluster, buf);
}

int fat32_write_cluster(uint32_t cluster, const void* buf) {
    g_fat32_schreibzaehler++;
    if (cluster < 2) return -1;
    if (!write_enabled) return -1;
    uint64_t lba = cluster_to_lba(cluster);
    return ata_write_sectors(fs.drive, lba, fs.sectors_per_cluster, buf);
}

/* Nächsten Cluster aus der FAT lesen */
uint32_t fat32_next_cluster(uint32_t cluster) {
    /* Welcher Sektor in der FAT? */
    uint32_t fat_offset = cluster * 4;
    uint64_t fat_sector = fs.fat_start_lba + (fat_offset / 512);
    uint32_t entry_offset = fat_offset % 512;

    if (fat_sektor_lesen(fat_sector) != 0) {
        return 0x0FFFFFFF;
    }

    uint32_t next = *(uint32_t*)(fc_buf + entry_offset);
    next &= 0x0FFFFFFF;  /* Obere 4 Bits ignorieren */

    return next;
}

/* FAT-Eintrag schreiben */
int fat32_set_cluster(uint32_t cluster, uint32_t value) {
    if (cluster < 2 || cluster >= fs.total_clusters + 2) return -1;

    uint32_t fat_offset   = cluster * 4;
    uint32_t sector_index = fat_offset / 512;
    uint32_t entry_offset = fat_offset % 512;

    uint64_t fat_sector = fs.fat_start_lba + sector_index;

    if (fat_sektor_lesen(fat_sector) != 0)
        return -1;

    uint32_t* entry = (uint32_t*)(fc_buf + entry_offset);
    if (!kette_schonend) kette_alle_vergessen();
    if (fi_zaehler_gueltig) {
        uint32_t alt = *entry & 0x0FFFFFFF, neu = value & 0x0FFFFFFF;
        if (alt == 0 && neu != 0 && fi_zaehler_frei > 0) fi_zaehler_frei--;
        else if (alt != 0 && neu == 0) fi_zaehler_frei++;
    }
    *entry = (*entry & 0xF0000000) | (value & 0x0FFFFFFF);

    /* ── In ALLE FAT-Kopien schreiben ──
     * FAT32 hat ueblicherweise zwei. Wird nur eine gepflegt, meldet
     * fsck.vfat spaeter Fehler — und Windows repariert womoeglich
     * in die falsche Richtung. */
    uint8_t kopien = fs.num_fats ? fs.num_fats : 1;
    for (uint8_t i = 0; i < kopien; i++) {
        uint64_t lba = fs.fat_start_lba + (i * fs.fat_size) + sector_index;
        if (fat_write(lba, 1, fc_buf) != 0) { fc_ok = 0; return -1; }
    }

    return 0;
}

/* Freien Cluster finden und allokieren */
static uint32_t alloc_intern(int nullen) {
    if (!write_enabled) return 0;

    /* Ab dem zuletzt gefundenen freien Cluster suchen, dann von
     * vorn. Spart bei vollen Dateisystemen viel Zeit. */
    uint32_t start = (fs.free_hint >= 2) ? fs.free_hint : 2;

    for (uint32_t runde = 0; runde < 2; runde++) {
    for (uint32_t c = (runde == 0 ? start : 2); c < fs.total_clusters + 2; c++) {
        uint32_t val = fat32_next_cluster(c);
        if (val == 0) {
            /* Frei! Als Ende markieren */
            fat32_set_cluster(c, 0x0FFFFFFF);

            /* Cluster nullen — Rueckgabewert PRUEFEN (siehe derselbe
             * Fund/Fix bei fat32_create_entry() weiter unten, Phase 9
             * Schritt 6): schlaegt das Nullen fehl, bliebe der Cluster
             * trotzdem als "belegt, ab jetzt benutzbar" zurueckgemeldet
             * — mit Muellinhalt statt Nullen, und der Aufrufer haette
             * keine Chance, das zu bemerken. */
            int fehler = 0;
            if (nullen) {
                /* Ein Schreibvorgang je bis zu 8 Sektoren statt je Sektor einzeln. */
                static uint8_t zeros[4096];   /* statisch: bleibt Nullen, wird nie beschrieben */
                uint64_t lba = cluster_to_lba(c);
                for (uint32_t i = 0; i < fs.sectors_per_cluster; ) {
                    uint32_t t = fs.sectors_per_cluster - i;
                    if (t > 8) t = 8;
                    if (fat_write(lba + i, t, zeros) != 0) { fehler = 1; break; }
                    i += t;
                }
            }
            if (fehler) return 0;
            fs.free_hint = c + 1;      /* naechste Suche startet hier */
            return c;
        }
    }
    }
    return 0;  /* Kein freier Cluster */
}

uint32_t fat32_alloc_cluster(void) { return alloc_intern(1); }

/* 8.3 Namenskonvertierung */
void fat32_name_to_8_3(const char* name, char* out) {
    memset(out, ' ', 11);

    int i = 0, o = 0;

    /* Name (max 8 Zeichen) */
    while (name[i] && name[i] != '.' && o < 8) {
        char c = name[i];
        if (c >= 'a' && c <= 'z') c -= 32;  /* Uppercase */
        out[o++] = c;
        i++;
    }

    /* Extension suchen */
    while (name[i] && name[i] != '.') i++;
    if (name[i] == '.') {
        i++;
        o = 8;
        while (name[i] && o < 11) {
            char c = name[i];
            if (c >= 'a' && c <= 'z') c -= 32;
            out[o++] = c;
            i++;
        }
    }
}

/* 8.3-Kurzname zur Anzeige. Nov 2026: wie Windows - so wie gespeichert (Grossbuchstaben); klein nur, wenn das
 * NT-Byte (Offset 12) es verlangt: 0x08 = Name klein, 0x10 = Endung klein (setzen Windows, Linux und mtools fuer
 * Namen wie "kernel.bin"). Frueher wurde jeder Kurzname klein angezeigt ("K.BIN" erschien als "k.bin"). */
void fat32_8_3_anzeige(const char* fat_name, uint8_t nt, char* out) {
    int o = 0;
    for (int i = 0; i < 8 && fat_name[i] != ' '; i++) {
        char c = fat_name[i];
        if (i == 0 && (uint8_t)c == 0x05) c = (char)0xE5;   /* 0x05 steht fuer ein echtes 0xE5 am Anfang */
        if ((nt & 0x08) && c >= 'A' && c <= 'Z') c += 32;
        out[o++] = c;
    }
    if (fat_name[8] != ' ') {
        out[o++] = '.';
        for (int i = 8; i < 11 && fat_name[i] != ' '; i++) {
            char c = fat_name[i];
            if ((nt & 0x10) && c >= 'A' && c <= 'Z') c += 32;
            out[o++] = c;
        }
    }
    out[o] = 0;
}

/* aeltere Aufrufer (defrag): klein wie bisher */
void fat32_8_3_to_name(const char* fat_name, char* out) { fat32_8_3_anzeige(fat_name, 0x18, out); }

/* Kann name (Gross/Klein egal) ueberhaupt ein 8.3-Kurzname sein? "." und ".." ja. Sonst wuerde fat32_name_to_8_3()
 * kuerzen: "notepad.elf.BAT" -> "NOTEPAD ELF" und faelschlich NOTEPAD.ELF treffen. Solche Namen nur ueber den langen Namen. */
static int kurzname_moeglich(const char* name) {
    if (name[0] == '.' && (name[1] == 0 || (name[1] == '.' && name[2] == 0))) return 1;
    int punkte = 0, vor = 0, nach = 0;
    for (int i = 0; name[i]; i++) {
        if (name[i] == '.') { punkte++; continue; }
        if (punkte) nach++; else vor++;
    }
    return punkte <= 1 && vor >= 1 && vor <= 8 && nach <= 3;
}

/* ═══════════════════════════════════════════════════════════
 * Verzeichnis-Bloecke (Nov 2026): Cluster bis 64 KB
 *
 * Frueher arbeiteten alle Verzeichnis-Funktionen mit einem 4-KB-Puffer pro Cluster, und fat32_mount() lehnte
 * groessere Cluster ab - FAT32-Datentraeger mit 8/16/32/64-KB-Clustern (Windows-formatierte Sticks ab 8 GB,
 * SD-Karten bis 32 GB, Kameras) liessen sich nicht einhaengen. Jetzt laufen Verzeichnisse in Bloecken von hoechstens
 * 4 KB: eine Block-Kennung ist (Block im Cluster << 28) | Cluster. Bei Clustern bis 4 KB ist die Kennung genau die
 * Clusternummer (alles wie vorher). Gueltig ist eine Kennung nur innerhalb der Verzeichnis-Funktionen; nach aussen
 * gehen Cluster-Kennungen nur ueber fat32_list_dir_ex()/fat32_finde_ort() (out_cluster) und kommen ueber
 * fat32_verzeichnisblock_lesen/_schreiben() zurueck (ScanDisk).
 * ═══════════════════════════════════════════════════════════ */
#define DB_MAX 4096u
static uint32_t db_bytes(void) { return fs.bytes_per_cluster < DB_MAX ? fs.bytes_per_cluster : DB_MAX; }
#define DB_EINTRAEGE ((int)(db_bytes() / 32))
static uint32_t db_cluster(uint32_t id) { return id & 0x0FFFFFFFu; }
static uint64_t db_lba(uint32_t id) { return cluster_to_lba(id & 0x0FFFFFFFu) + (uint64_t)(id >> 28) * (DB_MAX / 512); }
static int db_lesen(uint32_t id, void* buf) {
    if (db_cluster(id) < 2) return -1;
    return ata_read_sectors(fs.drive, db_lba(id), db_bytes() / 512, buf);
}
static int db_schreiben(uint32_t id, const void* buf) {
    if (db_cluster(id) < 2) return -1;
    return fat_write(db_lba(id), db_bytes() / 512, buf);
}
/* Naechster Block: im selben Cluster, sonst erster Block des Folge-Clusters (dann ggf. Ende-Kennung >= 0x0FFFFFF8) */
static uint32_t db_naechster(uint32_t id) {
    uint32_t b = (id >> 28) + 1;
    if ((uint64_t)b * DB_MAX < fs.bytes_per_cluster) return db_cluster(id) | (b << 28);
    return fat32_next_cluster(db_cluster(id));
}
int fat32_verzeichnisblock_lesen(uint32_t id, void* buf) { return db_lesen(id, buf); }        /* buf: 4096 Byte */
int fat32_verzeichnisblock_schreiben(uint32_t id, const void* buf) { g_fat32_schreibzaehler++; return db_schreiben(id, buf); }
uint32_t fat32_verzeichnisblock_bytes(void) { return db_bytes(); }

/* Eintrag in einem Verzeichnis suchen */
int fat32_find_entry(uint32_t dir_cluster, const char* name,
                     struct fat32_dir_entry* out_entry) {
    if (!kurzname_moeglich(name)) return -1;
    char fat_name[11];
    fat32_name_to_8_3(name, fat_name);

    uint32_t cluster = dir_cluster;

    while (db_cluster(cluster) < 0x0FFFFFF8) {
        uint8_t buf[4096];
        if (db_lesen(cluster, buf) != 0) return -1;

        int entries = DB_EINTRAEGE;

        for (int i = 0; i < entries; i++) {
            struct fat32_dir_entry* entry = (struct fat32_dir_entry*)(buf + i * 32);

            if (entry->name[0] == 0x00) break;  /* Luecke im Cluster: im naechsten Cluster weitersuchen */  /* Ende */
            if (((uint8_t)entry->name[0]) == 0xE5) continue;   /* Gelöscht */
            if (entry->attributes == 0x0F) continue; /* LFN-Eintrag */
            if (entry->attributes == 0x08) continue; /* Volume Label */

            if (memcmp(entry->name, fat_name, 11) == 0) {
                memcpy(out_entry, entry, sizeof(struct fat32_dir_entry));
                return 0;
            }
        }

        cluster = db_naechster(cluster);
    }

    return -1;  /* Nicht gefunden */
}

/* Verzeichniseinträge auflisten (Index-basiert) */
/*
 * Verzeichniseintrag Nummer index holen.
 *
 * WICHTIG — hier lag eine Falle:
 *
 * Diese Funktion zaehlt LOGISCH: Sie ueberspringt LFN-Eintraege
 * und liefert den n-ten ECHTEN Eintrag. fat32_get_long_name()
 * erwartet dagegen den PHYSISCHEN Platz im Cluster.
 *
 * Sobald lange Dateinamen im Spiel sind, sind das verschiedene
 * Zahlen — und dann wird der lange Name beim falschen Eintrag
 * gesucht. Ergebnis: Ordner erscheinen unter ihrem Kurznamen,
 * und lange Namen tauchen an fremder Stelle als Datei auf.
 *
 * Deshalb gibt diese Fassung zusaetzlich Cluster und Platz
 * zurueck. Ein Verzeichnis kann ueber mehrere Cluster gehen —
 * der Cluster gehoert also mit dazu.
 */
/* Hinweis fuer fat32_get_long_name(): Cluster des gerade gelieferten Eintrags + der Cluster davor (0 = erster). */
static uint32_t lfn_hint_c, lfn_hint_p;

int fat32_list_dir_ex(uint32_t dir_cluster, int index,
                      struct fat32_dir_entry* out_entry,
                      uint32_t* out_cluster, int* out_slot) {
    uint32_t cluster = dir_cluster;
    uint32_t vorher = 0;
    int current = 0;
    int start_i = 0;

    /* Fortsetzen (Nov 2026): vfs_readdir() fragt Eintrag 0, 1, 2 ... nacheinander ab. Frueher begann jede Abfrage
     * wieder am Ordneranfang - bei n Eintraegen rund n*n/2 Eintraege bzw. viele Blockzugriffe. Die zuletzt gelieferte
     * Stelle wird gemerkt und gilt, solange seither nichts geschrieben wurde (Schreibzaehler). */
    static struct { int gueltig; int drive; uint64_t plba; uint32_t dir, blk, vorher, zaehler; int index, slot; } cur;
    if (cur.gueltig && cur.drive == fs.drive && cur.plba == fs.partition_lba && cur.dir == dir_cluster &&
        cur.zaehler == g_fat32_schreibzaehler && cur.index < index) {
        cluster = cur.blk; vorher = cur.vorher; current = cur.index + 1; start_i = cur.slot + 1;
    }

    while (db_cluster(cluster) >= 2 && db_cluster(cluster) < 0x0FFFFFF8) {
        uint8_t buf[4096];
        if (db_lesen(cluster, buf) != 0) return -1;

        int entries = DB_EINTRAEGE;

        for (int i = start_i; i < entries; i++) {
            struct fat32_dir_entry* entry =
                (struct fat32_dir_entry*)(buf + i * 32);

            if (entry->name[0] == 0x00) break;  /* Luecke im Cluster: im naechsten Cluster weitersuchen */             /* Ende */
            if (((uint8_t)entry->name[0]) == 0xE5) continue;   /* geloescht */
            if (entry->attributes == 0x0F) continue;           /* LFN */
            if (entry->attributes == 0x08) continue;           /* Volume Label */

            if (current >= 8) {
                /* Diagnose: ab dem 9. "echten" Eintrag ist bei einem
                 * frisch angelegten Verzeichnis mit nur "." , ".." und
                 * einem neuen Ordner/einer neuen Datei etwas faul —
                 * entweder echte Nutzdaten (unwahrscheinlich bei einer
                 * Handvoll Testeintraegen) oder Muell, der nicht als
                 * Ende (0x00) erkannt wird. Nur die ersten paar
                 * Vorkommen zeigen, um das Log nicht zu fluten. */
                static int diag_gemeldet = 0;   /* insgesamt hoechstens 8 Zeilen: jede kostet auf einem echten COM-Anschluss ~10 ms unter der Kernel-Sperre */
                if (current < 12 && diag_gemeldet < 8) {
                    diag_gemeldet++;
                    char zeile[80]; int p = 0;
                    const char* hex = "0123456789ABCDEF";
                    const char* txt = "[fat32] list_dir_ex: unerwarteter Eintrag #"; int j = 0;
                    while (txt[j]) zeile[p++] = txt[j++];
                    zeile[p++] = hex[(current >> 4) & 0xF];
                    zeile[p++] = hex[current & 0xF];
                    const char* txt2 = " erste Bytes: "; j = 0;
                    while (txt2[j]) zeile[p++] = txt2[j++];
                    for (int b = 0; b < 11; b++) {
                        zeile[p++] = hex[(entry->name[b] >> 4) & 0xF];
                        zeile[p++] = hex[entry->name[b] & 0xF];
                        zeile[p++] = ' ';
                    }
                    zeile[p] = 0;
                    serial_debug_print(zeile);
                    serial_debug_putc('\n');
                }
            }

            if (current == index) {
                memcpy(out_entry, entry, sizeof(struct fat32_dir_entry));
                if (out_cluster) *out_cluster = cluster;
                if (out_slot)    *out_slot = i;
                lfn_hint_c = cluster; lfn_hint_p = vorher;
                cur.gueltig = 1; cur.drive = fs.drive; cur.plba = fs.partition_lba; cur.dir = dir_cluster;
                cur.blk = cluster; cur.vorher = vorher; cur.zaehler = g_fat32_schreibzaehler; cur.index = index; cur.slot = i;
                return 0;
            }
            current++;
        }
        start_i = 0;

        vorher = cluster;
        cluster = db_naechster(cluster);
    }

    return -1;
}

int fat32_list_dir(uint32_t dir_cluster, int index,
                   struct fat32_dir_entry* out_entry) {
    return fat32_list_dir_ex(dir_cluster, index, out_entry, 0, 0);
}

/* Datei lesen (ab offset, count Bytes) */
int fat32_read_file(uint32_t first_cluster, uint32_t offset,
                    void* buf, uint32_t count) {
    uint8_t* dest = (uint8_t*)buf;
    uint32_t cluster = first_cluster;
    uint32_t bytes_read = 0;

    /* Zum richtigen Cluster springen */
    uint32_t skip_clusters = offset / fs.bytes_per_cluster;
    uint32_t cluster_offset = offset % fs.bytes_per_cluster;

    uint32_t idx = 0;
    if (kette_passt(first_cluster, skip_clusters)) { cluster = kette.cluster; idx = kette.idx; }
    for (; idx < skip_clusters; idx++) {
        cluster = fat32_next_cluster(cluster);
        if (cluster >= 0x0FFFFFF8) return 0;
        if ((idx + 1) % KK_ABSTAND == 0) kette_merken(first_cluster, idx + 1, cluster);
    }

    /* Lesen */
    while (bytes_read < count && cluster < 0x0FFFFFF8) {
        /* Nov 2026: liegen mehrere ganze Cluster hintereinander auf der Platte, in EINEM Befehl
         * lesen (bis 256 KB, ueber einen zusammenhaengenden DMA-Puffer - AHCI braucht physisch
         * zusammenhaengenden Speicher, Aufrufer-Puffer koennen Benutzerseiten sein). Frueher
         * ein Befehl je Cluster (4 KB): bei NVMe/USB kostete das den Grossteil der Zeit. */
        if ((bytes_read > 0 || cluster_offset == 0) && count - bytes_read >= 2 * fs.bytes_per_cluster &&
            fs.bytes_per_cluster && fs.bytes_per_cluster <= FAT_LAUF_MAX / 2) {
            static uint8_t* lauf_puf = 0;
            static int lauf_versucht = 0;
            if (!lauf_puf && !lauf_versucht) { lauf_versucht = 1; lauf_puf = (uint8_t*)dma_alloc(FAT_LAUF_MAX, 4096); }
            if (lauf_puf) {
                uint32_t maxn = (count - bytes_read) / fs.bytes_per_cluster;
                if (maxn > FAT_LAUF_MAX / fs.bytes_per_cluster) maxn = FAT_LAUF_MAX / fs.bytes_per_cluster;
                uint32_t n = 1, letzter = cluster, naechster = fat32_next_cluster(cluster);
                while (n < maxn && naechster == letzter + 1) { letzter = naechster; n++; naechster = fat32_next_cluster(letzter); }
                if (n >= 2) {
                    if (ata_read_sectors(fs.drive, cluster_to_lba(cluster), n * fs.sectors_per_cluster, lauf_puf) != 0) return bytes_read;
                    memcpy(dest + bytes_read, lauf_puf, n * fs.bytes_per_cluster);
                    bytes_read += n * fs.bytes_per_cluster;
                    idx += n - 1;
                    kette_merken(first_cluster, idx, letzter);
                    idx++;
                    cluster = naechster;
                    continue;
                }
            }
        }
        uint8_t cbuf[4096];
        kette_merken(first_cluster, idx, cluster);

        uint32_t start = (bytes_read == 0) ? cluster_offset : 0;
        uint32_t avail = fs.bytes_per_cluster - start;
        uint32_t to_copy = count - bytes_read;
        if (to_copy > avail) to_copy = avail;

        /* in Stuecken von hoechstens 4 KB (Cluster bis 64 KB) - nur die betroffenen Sektoren lesen */
        for (uint32_t pos = start, ende = start + to_copy; pos < ende; ) {
            uint32_t st = pos & ~(sizeof cbuf - 1), sl = fs.bytes_per_cluster - st;
            if (sl > sizeof cbuf) sl = sizeof cbuf;
            if (ata_read_sectors(fs.drive, cluster_to_lba(cluster) + st / 512, sl / 512, cbuf) != 0) return bytes_read;
            uint32_t k = (ende < st + sl ? ende : st + sl) - pos;
            memcpy(dest + bytes_read, cbuf + (pos - st), k);
            bytes_read += k; pos += k;
        }

        cluster = fat32_next_cluster(cluster);
        idx++;
    }

    return bytes_read;
}

/* Datei schreiben */
int fat32_write_file(uint32_t first_cluster, uint32_t offset,
                     const void* buf, uint32_t count) {
    const uint8_t* src = (const uint8_t*)buf;
    uint32_t cluster = first_cluster;
    uint32_t bytes_written = 0;

    /* Zum richtigen Cluster navigieren */
    uint32_t skip = offset / fs.bytes_per_cluster;
    uint32_t cluster_offset = offset % fs.bytes_per_cluster;

    uint32_t widx = 0;
    int frisch = 0;   /* Cluster eben ohne Nullen belegt: Inhalt vor dem Ueberschreiben als Nullen behandeln */
    if (kette_passt(first_cluster, skip)) { cluster = kette.cluster; widx = kette.idx; }
    kette_schonend = 1;
    int belegt = 0;   /* nur wenn Cluster belegt wurden, muss FSInfo am Ende aufgefrischt werden */
    for (; widx < skip; widx++) {
        uint32_t next = fat32_next_cluster(cluster);
        if (next >= 0x0FFFFFF8) {
            /* Neuen Cluster allokieren */
            next = fat32_alloc_cluster();
            if (next == 0) { kette_schonend = 0; if (belegt) fat32_update_fsinfo(); return bytes_written; }
            fat32_set_cluster(cluster, next);
            belegt = 1;
        }
        cluster = next;
        if ((widx + 1) % KK_ABSTAND == 0) kette_merken(first_cluster, widx + 1, cluster);
    }
    kette_schonend = 0;

    /* Schreiben */
    while (bytes_written < count) {
        uint8_t cbuf[4096];

        uint32_t start = (bytes_written == 0) ? cluster_offset : 0;
        uint32_t avail = fs.bytes_per_cluster - start;
        uint32_t to_write = count - bytes_written;
        if (to_write > avail) to_write = avail;

        /* In Stuecken von hoechstens 4 KB (Cluster bis 64 KB). Voll ueberschriebenes Stueck: kein Lesen noetig.
         * Frisch belegter Cluster: was nicht beschrieben wird, ist Null (wie frueher durch das Nullen beim Belegen) -
         * dafuer werden auch die Stuecke vor/hinter dem Schreibbereich genullt geschrieben. */
        uint32_t von = frisch ? 0 : start, bis = frisch ? fs.bytes_per_cluster : start + to_write;
        int stueck_fehler = 0;
        for (uint32_t st = von & ~(sizeof cbuf - 1); st < bis && !stueck_fehler; st += sizeof cbuf) {
            uint32_t sl = fs.bytes_per_cluster - st; if (sl > sizeof cbuf) sl = sizeof cbuf;
            uint32_t a = start > st ? start : st, e = start + to_write < st + sl ? start + to_write : st + sl;
            if (frisch) memset(cbuf, 0, sl);
            else if (!(a == st && e == st + sl)) { if (ata_read_sectors(fs.drive, cluster_to_lba(cluster) + st / 512, sl / 512, cbuf) != 0) stueck_fehler = 1; }
            if (stueck_fehler) break;
            if (e > a) memcpy(cbuf + (a - st), src + bytes_written + (a - start), e - a);
            if (fat_write(cluster_to_lba(cluster) + st / 512, sl / 512, cbuf) != 0) stueck_fehler = 1;
        }
        frisch = 0;

        /* Rueckgabewert PRUEFEN (derselbe Fund wie bei
         * fat32_create_entry()/fat32_alloc_cluster(), Phase 9 Schritt 6):
         * schlaegt dieser eine Cluster-Schreibvorgang fehl, sofort mit
         * dem bisher WIRKLICH geschriebenen bytes_written abbrechen,
         * statt so zu tun, als waere auch dieser Block angekommen —
         * genau der Fall, den vfs_kopieren_baum()/installer_copy.c
         * ueber "vfs_write() != n" abfangen soll, was ohne diese
         * Pruefung hier gar nicht moeglich waere. */
        if (stueck_fehler) { if (belegt) fat32_update_fsinfo(); return bytes_written; }

        bytes_written += to_write;
        kette_merken(first_cluster, widx, cluster);

        if (bytes_written < count) {
            kette_schonend = 1;
            uint32_t next = fat32_next_cluster(cluster);
            if (next >= 0x0FFFFFF8) {
                next = alloc_intern(0);   /* wird gleich ganz oder (Rest = Nullen) beschrieben */
                if (next == 0) { kette_schonend = 0; if (belegt) fat32_update_fsinfo(); return bytes_written; }
                fat32_set_cluster(cluster, next);
                frisch = 1; belegt = 1;
            }
            kette_schonend = 0;
            cluster = next;
            widx++;
        }
    }

    /* FSInfo auffrischen (Phase 9 Schritt 7 gefunden, siehe
     * PHASE9_STATUS.md): fat32_write_named()/fat32_delete()/
     * fat32_delete_lang()/fat32_mkdir()/fat32_rename() aktualisieren
     * FSInfo alle schon nach ihrer jeweiligen Operation — nur dieser
     * Pfad hier (der eigentliche vfs_write()-Schreibstrom, ueber den
     * z.B. installer_copy.c/installer_boot.c jede kopierte Datei
     * schreiben) tat es bisher NICHT, obwohl er ueber
     * fat32_alloc_cluster() genauso neue Cluster belegt. Sichtbar
     * wurde die Luecke erst beim fsck.fat-Test einer frisch von der
     * Installationsroutine beschriebenen Zielplatte (Z:) — dort
     * behauptete FSInfo weiterhin den Freiplatz vom Formatieren, obwohl
     * laengst Dateien draufgeschrieben waren ("Free cluster summary
     * wrong"). Auf der Boot-Platte C: fiel das nie auf, weil kernel.c
     * dort ohnehin einmalig beim Mounten fat32_update_fsinfo() aufruft
     * — das kaschiert die Luecke dort, behebt sie aber nicht wirklich.
     *
     * Bewusst NUR hier am Ende der ganzen Datei, nicht in
     * fat32_alloc_cluster() selbst: dort waere es ein voller FAT-Scan
     * PRO EINZELNEM CLUSTER — bei einer mehrere MB grossen Datei
     * (KERNEL.BIN) waere das dieselbe Kategorie Performance-Falle wie
     * schon bei der Blockgroesse in installer_copy.c (siehe dort) und
     * bei fat32_update_fsinfo()/mkfs_fat32.c's nullen_schreiben()
     * (PHASE9_STATUS.md). Ein Aufruf pro fertig geschriebener Datei
     * passt zum bereits etablierten Muster der anderen
     * fat32_update_fsinfo()-Aufrufstellen (je einer pro abgeschlossener
     * Operation, nicht pro Cluster). Nur auf dem Erfolgspfad noetig:
     * bricht die Schleife oben vorzeitig ab, ist das ohnehin ein
     * Fehlerfall, den der Aufrufer (installer_copy.c ueber
     * "vfs_write() != n") als Abbruch behandelt.
     *
     * fat32_create_entry() bleibt bewusst unangetastet: es allokiert
     * nur in zwei Randfaellen ueberhaupt einen Cluster (neuer Ordner,
     * oder "Verzeichnis erweitern" wenn ein Ordner-Cluster schon voll
     * ist) — der erste Fall ist ueber fat32_mkdir() bereits abgedeckt
     * (das ruft fat32_update_fsinfo() selbst schon auf), der zweite ist
     * ein seltener Randfall, der die FSInfo-Zahl hoechstens um einen
     * einzigen Cluster verfehlen liesse. Das laesst PHASE9_STATUS.md
     * bewusst offen, statt fat32_create_entry() risikoreich anzufassen
     * — dieselbe Abwaegung "Punktfix vs. Risiko" wie beim
     * mkfs_fat32.c-Cluster-Limit.
     *
     * Nov 2026: nur noch, wenn dieser Aufruf wirklich Cluster belegt hat. Reines Ueberschreiben (das ext2-Abbild der
     * Linux-Laufzeit schreibt 4-KB-Bloecke in vorab angelegte Teildateien) aendert den Freiplatz nicht; vorher kostete
     * jeder Block zwei zusaetzliche Sektorzugriffe (FSInfo lesen + schreiben) plus eine Protokollzeile. */
    if (belegt || (fi_zaehler_gueltig && (!fi_geschrieben_gueltig || fi_geschrieben != fi_zaehler_frei || fi_geschrieben_drive != fs.drive || fi_geschrieben_plba != fs.partition_lba))) fat32_update_fsinfo();

    return bytes_written;
}

static void fat_now(uint16_t* datum, uint16_t* zeit);
/* Neuen Verzeichniseintrag erstellen */
int fat32_create_entry(uint32_t dir_cluster, const char* name,
                       uint8_t attributes, uint32_t* out_cluster) {
    char fat_name[11];
    fat32_name_to_8_3(name, fat_name);

    uint32_t cluster = dir_cluster;

    /* Sicherheitsgrenze gegen eine Endlosschleife: normalerweise wird
     * spaetestens im NEU angelegten Cluster (Schritt "Verzeichnis
     * erweitern" unten) ein freier Eintrag gefunden — ein frisch
     * genullter Cluster hat entry->name[0]==0 in JEDEM Slot. Sollte
     * das Zurücklesen eines gerade erst beschriebenen Clusters aus
     * irgendeinem Grund nicht den frischen (genullten) Inhalt liefern
     * (z.B. eine Unstimmigkeit im Lese-nach-Schreiben-Verhalten eines
     * Laufwerks), wuerde diese Schleife sonst fuer immer neue Cluster
     * anhaengen, ohne je einen freien Eintrag zu finden — genau das
     * beobachtete Einfrieren beim Anlegen eines Ordners/einer Datei
     * auf dem USB-Stick.
     *
     * Absichtlich klein (20, nicht fs.total_clusters+1 wie im ersten
     * Versuch) — bei einem Stick mit tausenden Clustern haette die
     * alte Grenze zwar irgendwann aufgehoert, aber erst nach einer
     * Weile, die sich fuer den Nutzer immer noch wie ein Einfrieren
     * anfuehlt (Maus/Tastatur reagieren waehrenddessen nicht, siehe
     * Ruecksprache — die Schleife steckt synchron in genau diesem
     * einen Tastendruck-Aufruf fest, bevor je wieder neue Eingabe
     * abgefragt wird). Ein reales Verzeichnis braucht niemals auch
     * nur annaehernd 20 zusaetzliche Cluster fuer EINEN neuen
     * Eintrag. */
    /* Nov 2026: Die Grenze zaehlt nur noch ANGEHAENGTE Cluster. Vorher zaehlte sie jeden durchlaufenen Block - ein
     * Ordner mit mehr als 20 Bloecken (etwa 2500 Eintraege, bei langen Namen etwa 500 Dateien) nahm dann keine neue
     * 8.3-Datei mehr an. Das Durchlaufen selbst begrenzt die FAT32-Hoechstgroesse eines Ordners (65536 Eintraege =
     * 512 Bloecke zu 4 KB), mit Reserve. */
    uint32_t sicherheitszaehler = 0;
    uint32_t max_durchlaeufe = 20;
    uint32_t bloecke = 0;
    int frisch = 0;

    while (db_cluster(cluster) < 0x0FFFFFF8) {
        if (++bloecke > 1024) {
            serial_debug_print("[fat32] create_entry: Ordner zu gross oder Kette fehlerhaft.\n");
            return -1;
        }

        uint8_t buf[4096];
        if (db_lesen(cluster, buf) != 0) return -1;

        if (frisch) {
            /* Nur ab dem zweiten Durchlauf interessant — der erste
             * Cluster ist meist ein schon laenger existierendes
             * Verzeichnis, da koennen belegte Eintraege normal sein.
             * Ab dem zweiten Durchlauf sind wir in einem CLUSTER, den
             * fat32_alloc_cluster() gerade erst genullt haben sollte —
             * diese ersten Bytes zeigen, ob das Zurücklesen wirklich
             * die frischen Nullen liefert oder etwas anderes. */
            char zeile[64]; int p = 0;
            const char* txt = "[fat32]   frisch gelesen, erste Bytes: "; int j = 0;
            while (txt[j]) zeile[p++] = txt[j++];
            const char* hex = "0123456789ABCDEF";
            for (int b = 0; b < 8; b++) {
                zeile[p++] = hex[(buf[b] >> 4) & 0xF];
                zeile[p++] = hex[buf[b] & 0xF];
                zeile[p++] = ' ';
            }
            zeile[p] = 0;
            serial_debug_print(zeile);
            serial_debug_putc('\n');
        }

        int entries = DB_EINTRAEGE;

        for (int i = 0; i < entries; i++) {
            struct fat32_dir_entry* entry = (struct fat32_dir_entry*)(buf + i * 32);

            /* Freien oder gelöschten Eintrag suchen */
            if (entry->name[0] == 0x00 || ((uint8_t)entry->name[0]) == 0xE5) {
                /* Neuen Cluster für die Datei allokieren */
                uint32_t new_cluster = 0;
                if (attributes & 0x10) {
                    /* Verzeichnis: braucht einen Cluster für . und .. */
                    new_cluster = fat32_alloc_cluster();
                    if (new_cluster == 0) return -1;
                }

                memset(entry, 0, 32);
                memcpy(entry->name, fat_name, 11);
                entry->attributes = attributes;
                {   /* Nov 2026: Datum/Zeit gleich beim Anlegen (Ordner bekamen sonst nie welche: "1980-00-00") */
                    uint16_t d, z; fat_now(&d, &z);
                    entry->creation_date = d; entry->creation_time = z;
                    entry->write_date = d; entry->write_time = z; entry->last_access_date = d;
                }
                entry->first_cluster_high = (new_cluster >> 16) & 0xFFFF;
                entry->first_cluster_low = new_cluster & 0xFFFF;
                entry->file_size = 0;

                /* Zurückschreiben — Rueckgabewert PRUEFEN. Frueher wurde
                 * er ignoriert: schlug fat_write() fehl (z.B. weil
                 * write_enabled noch 0 ist), meldete diese Funktion
                 * trotzdem Erfolg (Rueckgabe 0), obwohl auf der Platte
                 * gar nichts passiert war — der Aufrufer glaubte dann,
                 * eine Datei angelegt zu haben, und ein direkt
                 * anschliessendes vfs_open() fand sie nicht. Gefunden
                 * beim Testen von installer_kopie_ausfuehren() (Phase 9,
                 * Schritt 6), siehe PHASE9_STATUS.md — dort kam der
                 * eigentliche Ausloeser (Testhaken lief vor
                 * fat32_enable_write(1)) hinzu, aber dieser Fehler hier
                 * ist unabhaengig davon real: JEDER fehlgeschlagene
                 * fat_write() an dieser Stelle wurde bislang als Erfolg
                 * gemeldet, auf jedem Laufwerk. */
                                if (db_schreiben(cluster, buf) != 0) return -1;

                if (out_cluster) *out_cluster = new_cluster;
                return 0;
            }
        }

        uint32_t next = db_naechster(cluster);
        if (db_cluster(next) >= 0x0FFFFFF8) {
            /* Verzeichnis erweitern */
            if (++sicherheitszaehler > max_durchlaeufe) {
                serial_debug_print("[fat32] create_entry: Sicherheitsgrenze erreicht, "
                                   "kein freier Eintrag gefunden.\n");
                return -1;   /* siehe Kommentar oben - lieber ehrlich scheitern als einfrieren */
            }
            next = fat32_alloc_cluster();
            if (next == 0) return -1;
            if (fat32_set_cluster(db_cluster(cluster), next) != 0) return -1;
            frisch = 1;
        }
        cluster = next;
    }

    return -1;
}

/* ═══════════════════════════════════════════════════════════
 * Phase 5.12 — Schreiben vervollständigt
 * ═══════════════════════════════════════════════════════════ */

#include "rtc.h"

/* Datum und Uhrzeit im FAT-Format aus der Echtzeituhr */
static void fat_now(uint16_t* datum, uint16_t* zeit) {
    struct rtc_time t;
    rtc_read(&t);

    /* Datum: Bit 15-9 Jahr seit 1980, 8-5 Monat, 4-0 Tag */
    int jahr = (int)t.year - 1980;
    if (jahr < 0)   jahr = 0;
    if (jahr > 127) jahr = 127;
    *datum = (uint16_t)((jahr << 9) | ((t.month & 0x0F) << 5)
                        | (t.day & 0x1F));

    /* Zeit: Bit 15-11 Stunde, 10-5 Minute, 4-0 Sekunde/2 */
    *zeit = (uint16_t)(((t.hours & 0x1F) << 11) | ((t.minutes & 0x3F) << 5)
                       | ((t.seconds / 2) & 0x1F));
}

/*
 * Cluster-Kette freigeben.
 *
 * Läuft die Kette entlang und setzt jeden Eintrag auf 0. Wichtig:
 * Erst den Nachfolger merken, DANN freigeben — sonst ist der Weg
 * weg, bevor man ihn gehen kann.
 */
uint32_t fat32_free_chain(uint32_t first_cluster) {
    if (!write_enabled)   return 0;
    if (first_cluster < 2) return 0;

    uint32_t cluster = first_cluster;
    uint32_t anzahl  = 0;

    while (cluster >= 2 && cluster < 0x0FFFFFF8) {
        uint32_t next = fat32_next_cluster(cluster);
        if (fat32_set_cluster(cluster, 0) != 0) break;
        anzahl++;

        /* Suchhinweis zurücksetzen — hier ist jetzt Platz */
        if (cluster < fs.free_hint) fs.free_hint = cluster;

        if (next < 2 || next >= 0x0FFFFFF8) break;
        cluster = next;

        /* Notbremse gegen Endlosschleifen bei kaputter FAT */
        if (anzahl > fs.total_clusters) break;
    }

    return anzahl;
}

/*
 * Einen Verzeichniseintrag suchen und ändern.
 *
 * Ohne diese Funktion bleibt die Dateigröße immer 0 — der Eintrag
 * wird beim Anlegen geschrieben, aber nie wieder angefasst.
 */
int fat32_update_entry(uint32_t dir_cluster, const char* name,
                       uint32_t first_cluster, uint32_t file_size) {
    if (!write_enabled) return -1;

    /* Ort ueber die zentrale Suche bestimmen — sie findet auch
     * Eintraege mit langem Namen. Frueher wurde hier nur der
     * 8.3-Name verglichen, und dann schlug das Aktualisieren bei
     * langen Namen still fehl. */
    uint32_t cluster;
    int slot;
    if (fat32_finde_ort(dir_cluster, name, &cluster, &slot) != 0) return -1;

    if (db_lesen(cluster, fs.cluster_buf) != 0) return -1;

    struct fat32_dir_entry* e =
        (struct fat32_dir_entry*)(fs.cluster_buf + slot * 32);

    e->first_cluster_high = (first_cluster >> 16) & 0xFFFF;
    e->first_cluster_low  = first_cluster & 0xFFFF;
    e->file_size          = file_size;

    uint16_t datum, zeit;
    fat_now(&datum, &zeit);
    e->write_date       = datum;
    e->write_time       = zeit;
    e->last_access_date = datum;

        return db_schreiben(cluster, fs.cluster_buf);
}


/* Datei anlegen (leer, ohne Cluster — der kommt beim ersten Schreiben) */
int fat32_create_file(uint32_t dir_cluster, const char* name) {
    if (!write_enabled) return -1;

    struct fat32_dir_entry vorhanden;
    if (fat32_find_any(dir_cluster, name, &vorhanden) == 0) {   /* kurz oder lang */
        return -1;             /* gibt es schon */
    }

    uint32_t unbenutzt = 0;
    return fat32_create_entry(dir_cluster, name, 0x20, &unbenutzt);
}

/*
 * Datei anlegen bzw. überschreiben und Inhalt schreiben.
 *
 * Reihenfolge ist bewusst gewählt: erst Daten, dann FAT-Kette,
 * ZULETZT der Verzeichniseintrag. So zeigt bei einem Absturz nie
 * ein Eintrag auf halb geschriebene Daten. Im schlimmsten Fall
 * bleiben belegte Cluster ohne Eintrag übrig — unschön, aber
 * harmlos und mit fsck reparierbar.
 */
int fat32_write_named(uint32_t dir_cluster, const char* name,
                      const void* buf, uint32_t len) {
    if (!write_enabled) return -1;

    struct fat32_dir_entry e;
    uint32_t alt_cluster = 0;

    if (fat32_find_any(dir_cluster, name, &e) == 0) {   /* kurz oder lang */
        alt_cluster = ((uint32_t)e.first_cluster_high << 16)
                      | e.first_cluster_low;
    } else {
        if (fat32_create_entry(dir_cluster, name, 0x20, &alt_cluster) != 0)
            return -1;
        alt_cluster = 0;
    }

    /* Alte Kette freigeben — wir schreiben komplett neu */
    if (alt_cluster >= 2) {
        fat32_free_chain(alt_cluster);
    }

    if (len == 0) {
        return fat32_update_entry(dir_cluster, name, 0, 0);
    }

    /* Ersten Cluster belegen */
    uint32_t first = fat32_alloc_cluster();
    if (first == 0) return -1;

    int geschrieben = fat32_write_file(first, 0, buf, len);
    if (geschrieben < 0) return -1;

    /* Zuletzt: Eintrag mit Größe und Startcluster */
    if (fat32_update_entry(dir_cluster, name, first,
                           (uint32_t)geschrieben) != 0) {
        return -1;
    }

    fat32_update_fsinfo();
    return geschrieben;
}

/* Datei löschen: Eintrag als gelöscht markieren, Kette freigeben */
int fat32_delete(uint32_t dir_cluster, const char* name) {
    if (!write_enabled) return -1;

    /* Ort ueber die zentrale Suche — findet auch lange Namen.
     * Frueher wurde nur der 8.3-Name verglichen, und Loeschen
     * schlug bei langen Namen still fehl. */
    uint32_t cluster;
    int slot;
    if (fat32_finde_ort(dir_cluster, name, &cluster, &slot) != 0) return -1;

    if (db_lesen(cluster, fs.cluster_buf) != 0) return -1;

    struct fat32_dir_entry* e =
        (struct fat32_dir_entry*)(fs.cluster_buf + slot * 32);

    uint32_t datei_cluster =
        ((uint32_t)e->first_cluster_high << 16) | e->first_cluster_low;

    uint8_t pruefsumme = fat32_lfn_checksum(e->name);

    /* Erst den Eintrag entwerten, dann die Cluster freigeben —
     * so zeigt kein gueltiger Eintrag je auf freie Cluster. */
    e->name[0] = (char)0xE5;

    /* Zugehoerige LFN-Eintraege ebenfalls entwerten. Bleiben sie
     * stehen, bemaengelt fsck.vfat das. */
    for (int j = slot - 1; j >= 0; j--) {
        struct fat32_lfn_entry* l =
            (struct fat32_lfn_entry*)(fs.cluster_buf + j * 32);
        if (l->attributes != 0x0F)     break;
        if (l->checksum != pruefsumme) break;
        int letzter = (l->order & 0x40) ? 1 : 0;
        l->order = 0xE5;
        if (letzter) break;
    }

        if (db_schreiben(cluster, fs.cluster_buf) != 0)
        return -1;

    if (datei_cluster >= 2) fat32_free_chain(datei_cluster);

    fat32_update_fsinfo();
    return 0;
}


/*
 * Verzeichnis anlegen — mit "." und ".."
 *
 * Ohne diese beiden Einträge halten Windows und fsck das
 * Verzeichnis für beschädigt.
 */
int fat32_mkdir(uint32_t dir_cluster, const char* name) {
    if (!write_enabled) return -1;

    struct fat32_dir_entry vorhanden;
    if (fat32_find_any(dir_cluster, name, &vorhanden) == 0) return -1;

    uint32_t neu = 0;
    if (fat32_create_long(dir_cluster, name, 0x10, &neu) != 0) return -1;
    if (neu < 2) return -1;

    /* Cluster mit "." und ".." füllen */
    memset(fs.cluster_buf, 0, db_bytes());   /* erster Block; der Rest des Clusters ist beim Belegen genullt worden */

    uint16_t datum, zeit;
    fat_now(&datum, &zeit);

    struct fat32_dir_entry* punkt =
        (struct fat32_dir_entry*)fs.cluster_buf;
    memset(punkt->name, ' ', 11);
    punkt->name[0] = '.';
    punkt->attributes = 0x10;
    punkt->first_cluster_high = (neu >> 16) & 0xFFFF;
    punkt->first_cluster_low  = neu & 0xFFFF;
    punkt->write_date = datum;
    punkt->write_time = zeit;

    struct fat32_dir_entry* punkt2 =
        (struct fat32_dir_entry*)(fs.cluster_buf + 32);
    memset(punkt2->name, ' ', 11);
    punkt2->name[0] = '.';
    punkt2->name[1] = '.';
    punkt2->attributes = 0x10;
    /* Zeigt auf das Elternverzeichnis. Ist das die Wurzel,
     * muss hier laut Spezifikation 0 stehen — nicht die
     * tatsächliche Clusternummer der Wurzel. */
    uint32_t eltern = (dir_cluster == fs.root_cluster) ? 0 : dir_cluster;
    punkt2->first_cluster_high = (eltern >> 16) & 0xFFFF;
    punkt2->first_cluster_low  = eltern & 0xFFFF;
    punkt2->write_date = datum;
    punkt2->write_time = zeit;

        if (db_schreiben(neu, fs.cluster_buf) != 0)
        return -1;

    fat32_update_fsinfo();
    return 0;
}

/*
 * FSInfo-Sektor aktualisieren.
 *
 * Enthält die Anzahl freier Cluster und einen Hinweis auf den
 * nächsten freien. Wird das nicht gepflegt, zeigt Windows falsche
 * Werte an — und manche Werkzeuge melden das als Fehler.
 */
int fat32_update_fsinfo(void) {
    if (!write_enabled) return -1;

    {
        char zeile[80]; int p = 0;
        const char* hex = "0123456789ABCDEF";
        const char* txt = "[fat32] update_fsinfo: fat_start_lba="; int j = 0;
        while (txt[j]) zeile[p++] = txt[j++];
        for (int nib = 7; nib >= 0; nib--) zeile[p++] = hex[(int)((fs.fat_start_lba >> (nib * 4)) & 0xF)];
        const char* txt2 = " fat_size="; j = 0;
        while (txt2[j]) zeile[p++] = txt2[j++];
        for (int nib = 7; nib >= 0; nib--) zeile[p++] = hex[(int)((fs.fat_size >> (nib * 4)) & 0xF)];
        zeile[p] = 0;
        serial_debug_print(zeile);
        serial_debug_putc('\n');
    }

    /* Kein FSInfo-Sektor im BPB angegeben? Dann nutzt FAT32 den
     * ueblichen Platz direkt hinter dem Bootsektor. */
    uint64_t lba = fs.fsinfo_lba;
    if (lba == 0) lba = fs.partition_lba + 1;

    if (ata_read_sectors(fs.drive, lba, 1, fs.sector_buf) != 0)
        return -1;

    /* Signaturen prüfen: 0x41615252 am Anfang, 0x61417272 bei 484,
     * 0xAA550000 bei 508.
     *
     * Manche Formatierwerkzeuge (darunter mformat) legen den
     * FSInfo-Sektor gar nicht an — er ist dann komplett mit Nullen
     * gefuellt. In dem Fall bauen wir ihn hier korrekt auf, statt
     * abzubrechen. Das ist keine Reparatur an fremden Daten: Der
     * Sektor ist laut BPB fuer genau diesen Zweck reserviert und
     * enthaelt nichts als einen Zwischenstand. */
    uint32_t sig1 = *(uint32_t*)(fs.sector_buf + 0);
    uint32_t sig2 = *(uint32_t*)(fs.sector_buf + 484);
    uint32_t sig3 = *(uint32_t*)(fs.sector_buf + 508);

    int leer = (sig1 == 0 && sig2 == 0 && sig3 == 0);

    if (leer) {
        /* Sektor neu aufbauen */
        memset(fs.sector_buf, 0, 512);
        *(uint32_t*)(fs.sector_buf + 0)   = 0x41615252;
        *(uint32_t*)(fs.sector_buf + 484) = 0x61417272;
        *(uint32_t*)(fs.sector_buf + 508) = 0xAA550000;
    } else if (sig1 != 0x41615252 || sig2 != 0x61417272) {
        /* Signaturen vorhanden, aber falsch — nicht anfassen */
        return -1;
    }

    /* Freie Cluster zählen — sektorweise, in GROESSEREN Haeppchen statt
     * einzeln.
     *
     * Frueher lief hier fat32_next_cluster() fuer jeden Cluster
     * einzeln. Bei 129.000 Clustern sind das ebenso viele
     * Lesevorgaenge, obwohl in einen Sektor 128 FAT-Eintraege
     * passen. Das brachte es auf rund 1.000 statt 129.000 Zugriffe —
     * fuer ATA schnell genug, um nie aufzufallen. Fuer USB-Massen-
     * speicher (usb_msc.c) ist aber JEDER einzelne dieser ~1.000
     * Zugriffe ein kompletter Bulk-Only-Transport-Umlauf (CBW+Daten+
     * CSW, je mit eigenem Zeitlimit/Wiederholungslogik) — das hat sich
     * beim Anlegen eines Ordners auf einem USB-Stick wie ein
     * Einfrieren angefuehlt (Uhr lief weiter, Eingabe reagierte erst
     * nach sehr langer Zeit wieder — kein Deadlock, nur sehr langsam).
     * Jetzt werden bis zu FAT_BATCH_SEKTOREN auf einmal gelesen (ein
     * einziger Bulk-Transfer deckt mehrere Sektoren ab) — bei 977
     * FAT-Sektoren (0x3D1, wie beim 64-MB-Testabbild) sind das noch
     * ca. 16 statt 977 Bulk-Umlaeufe. */
    uint32_t frei = 0;
    uint32_t letzter = fs.total_clusters + 2;
    int zaehlen = !fi_zaehler_gueltig;
    if (!zaehlen) frei = fi_zaehler_frei;
    #define FAT_BATCH_SEKTOREN 32
    static uint8_t fatbuf[FAT_BATCH_SEKTOREN * 512];

    for (uint32_t sektor = 0; zaehlen && sektor < fs.fat_size; sektor += FAT_BATCH_SEKTOREN) {
        uint32_t verbleibend = fs.fat_size - sektor;
        uint32_t batch = (verbleibend < FAT_BATCH_SEKTOREN) ? verbleibend : FAT_BATCH_SEKTOREN;

        if (ata_read_sectors(fs.drive, fs.fat_start_lba + sektor,
                             batch, fatbuf) != 0) {
            serial_debug_print("[fat32] update_fsinfo: FAT-Sektor-Lesefehler, breche Zaehlung ab.\n");
            zaehlen = 0;   /* unvollstaendige Zaehlung nicht als gueltig merken */
            break;
        }

        uint32_t* eintraege = (uint32_t*)fatbuf;
        int fertig = 0;
        for (uint32_t s = 0; s < batch; s++) {
            for (int i = 0; i < 128; i++) {
                uint32_t c = (sektor + s) * 128 + (uint32_t)i;
                if (c < 2) continue;              /* reserviert */
                if (c >= letzter) { fertig = 1; break; }
                if ((eintraege[s * 128 + (uint32_t)i] & 0x0FFFFFFF) == 0) frei++;
            }
            if (fertig) break;
        }
        if (fertig) break;
    }
    #undef FAT_BATCH_SEKTOREN
    if (zaehlen) { fi_zaehler_frei = frei; fi_zaehler_gueltig = 1; }

    /* sector_buf wurde beim Zaehlen nicht angefasst — die
     * Signaturen von oben stehen also noch drin. */
    *(uint32_t*)(fs.sector_buf + 488) = frei;
    fi_geschrieben = frei; fi_geschrieben_gueltig = 1; fi_geschrieben_drive = fs.drive; fi_geschrieben_plba = fs.partition_lba;
    *(uint32_t*)(fs.sector_buf + 492) = fs.free_hint;

    int ergebnis = fat_write(lba, 1, fs.sector_buf);

    /* Kurzbericht auf die serielle Konsole (im Bootmanager und im Rechnertest: kein rohes Port-Schreiben) */
#ifndef FAT32_OHNE_PORTIO
    {
        const char* hex = "0123456789ABCDEF";
        outb(0x3F8, 'F'); outb(0x3F8, 'S'); outb(0x3F8, 'I');
        outb(0x3F8, '@');
        for (int i = 7; i >= 0; i--)
            outb(0x3F8, hex[(lba >> (i * 4)) & 0xF]);
        outb(0x3F8, ' ');
        outb(0x3F8, 'f'); outb(0x3F8, 'r'); outb(0x3F8, 'e');
        outb(0x3F8, 'i'); outb(0x3F8, '=');
        for (int i = 7; i >= 0; i--)
            outb(0x3F8, hex[(frei >> (i * 4)) & 0xF]);
        outb(0x3F8, ergebnis == 0 ? ' ' : ' ');
        outb(0x3F8, ergebnis == 0 ? 'O' : 'F');
        outb(0x3F8, ergebnis == 0 ? 'K' : 'A');
        outb(0x3F8, '\n');
    }
#endif

    return ergebnis;
}

/*
 * Selbsttest — muss bestehen, bevor man dem Treiber traut.
 *
 * Belegt einen Cluster, schreibt ein Muster hinein, liest zurück,
 * vergleicht, gibt wieder frei. Prüft damit in einem Rutsch:
 * Adressierung, Laufwerkserkennung, FAT-Verwaltung und Datenweg.
 */
int fat32_write_selftest(void) {
    if (!fs_mounted) return 0;

    int war_an = write_enabled;
    write_enabled = 1;

    int ok = 0;
    uint32_t c = fat32_alloc_cluster();

    if (c >= 2) {
        static uint8_t raus[4096];
        static uint8_t rein[4096];

        uint32_t n = fs.bytes_per_cluster < sizeof raus ? fs.bytes_per_cluster : sizeof raus;   /* erster Teil des Clusters */
        for (uint32_t i = 0; i < n; i++)
            raus[i] = (uint8_t)((i * 7) ^ 0xA5);

        uint64_t lba = cluster_to_lba(c);
        if (fat_write(lba, n / 512, raus) == 0 &&
            ata_read_sectors(fs.drive, lba, n / 512, rein) == 0) {

            ok = 1;
            for (uint32_t i = 0; i < n; i++) {
                if (rein[i] != raus[i]) { ok = 0; break; }
            }
        }

        fat32_free_chain(c);
    }

    write_enabled = war_an;
    return ok;
}

/* ═══════════════════════════════════════════════════════════
 * Lange Dateinamen (LFN)
 *
 * Vor dem normalen 8.3-Eintrag stehen zusaetzliche Eintraege mit
 * dem langen Namen. Alte Systeme ignorieren sie, weil das Attribut
 * 0x0F fuer sie unbrauchbar aussieht.
 *
 * Jeder LFN-Eintrag fasst 13 Zeichen in UTF-16. Die Eintraege
 * stehen RUECKWAERTS vor dem 8.3-Eintrag — der mit Nummer 1
 * direkt davor:
 *
 *   [LFN 3 | 0x40]  "e.txt"
 *   [LFN 2]         "ufsliste"
 *   [LFN 1]         "Einka"
 *   [8.3]           EINKAU~1 TXT
 * ═══════════════════════════════════════════════════════════ */

/*
 * Pruefsumme ueber die elf Bytes des 8.3-Namens (ohne Punkt,
 * mit Leerzeichen aufgefuellt).
 *
 * Haeufigste Fehlerquelle bei LFN: Stimmt sie nicht, verwirft
 * Windows die Eintraege stillschweigend und zeigt nur den
 * Kurznamen. Kein Fehler, keine Meldung — es geht einfach nicht.
 */
uint8_t fat32_lfn_checksum(const char* name83) {
    uint8_t sum = 0;
    for (int i = 0; i < 11; i++) {
        sum = (uint8_t)(((sum & 1) ? 0x80 : 0) + (sum >> 1)
                        + (uint8_t)name83[i]);
    }
    return sum;
}

/* Laenge eines Namens ermitteln */
static int name_len(const char* s) {
    int n = 0;
    while (s[n] && n < FAT32_MAX_NAME) n++;
    return n;
}

/* Namen: UTF-8 fuer Zeichen ab U+0100, ein Byte (Latin-1) darunter - wie es die Oberflaeche anzeigt (font_utf8_glyph). */
#define LFN_U16_MAX 128
/* Name (gemischt) -> UTF-16; Rueckgabe Anzahl Einheiten, -1 = zu lang */
static int name_nach_utf16(const char* s, uint16_t* o, int max) {
    int n = 0;
    for (int i = 0; s[i]; ) {
        unsigned char c = (unsigned char)s[i];
        uint32_t cp = c; int l = 1;
        if (c >= 0xC2 && c <= 0xF4) {
            int need = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : 2;
            uint32_t v = c & (need == 2 ? 0x1F : need == 3 ? 0x0F : 0x07); int k = 1;
            for (; k < need; k++) { unsigned char d = (unsigned char)s[i + k]; if ((d & 0xC0) != 0x80) break; v = (v << 6) | (d & 0x3F); }
            if (k == need && v >= 0x100 && v <= 0x10FFFF && !(v >= 0xD800 && v <= 0xDFFF)) { cp = v; l = need; }
        }
        i += l;
        if (cp >= 0x10000) { if (n + 2 > max) return -1; cp -= 0x10000; o[n++] = (uint16_t)(0xD800 | (cp >> 10)); o[n++] = (uint16_t)(0xDC00 | (cp & 0x3FF)); }
        else { if (n + 1 > max) return -1; o[n++] = (uint16_t)cp; }
    }
    return n;
}
/* UTF-16 -> Name (gemischt); schneidet an Zeichengrenzen ab; Rueckgabe Laenge in Byte */
static int utf16_nach_name(const uint16_t* u, int n, char* out, int max) {
    int o = 0;
    for (int i = 0; i < n; i++) {
        uint32_t cp = u[i];
        if (cp >= 0xD800 && cp < 0xDC00 && i + 1 < n && u[i + 1] >= 0xDC00 && u[i + 1] < 0xE000) { cp = 0x10000 + ((cp - 0xD800) << 10) + (u[i + 1] - 0xDC00); i++; }
        char t[4]; int l;
        if (cp < 0x100) { t[0] = (char)cp; l = 1; }
        else if (cp < 0x800) { t[0] = (char)(0xC0 | (cp >> 6)); t[1] = (char)(0x80 | (cp & 63)); l = 2; }
        else if (cp < 0x10000) { t[0] = (char)(0xE0 | (cp >> 12)); t[1] = (char)(0x80 | ((cp >> 6) & 63)); t[2] = (char)(0x80 | (cp & 63)); l = 3; }
        else { t[0] = (char)(0xF0 | (cp >> 18)); t[1] = (char)(0x80 | ((cp >> 12) & 63)); t[2] = (char)(0x80 | ((cp >> 6) & 63)); t[3] = (char)(0x80 | (cp & 63)); l = 4; }
        if (o + l > max) break;
        for (int k = 0; k < l; k++) out[o++] = t[k];
    }
    return o;
}

/* Ist der Name bereits ein gueltiger 8.3-Name? Dann kein LFN noetig. */
static int passt_in_8_3(const char* name) {
    int punkte = 0, vor = 0, nach = 0;
    int gesehen_punkt = 0;

    for (int i = 0; name[i]; i++) {
        char c = name[i];
        if (c == '.') {
            punkte++;
            gesehen_punkt = 1;
            continue;
        }
        /* Kleinbuchstaben und Leerzeichen erzwingen LFN */
        if (c == ' ') return 0;
        if (c >= 'a' && c <= 'z') return 0;
        if ((unsigned char)c >= 0x80) return 0;     /* Umlaute/Unicode: immer langer Name */
        if (gesehen_punkt) nach++; else vor++;
    }

    if (punkte > 1) return 0;
    if (vor > 8 || nach > 3) return 0;
    if (vor == 0) return 0;
    return 1;
}

/*
 * Kurznamen aus einem langen Namen erzeugen: EINKAU~1.TXT
 *
 * nummer ist die Zahl hinter der Tilde. Existiert der Name schon,
 * ruft der Aufrufer erneut mit der naechsten Nummer auf.
 */
static void kurzname_erzeugen(const char* lang, int nummer, char* out) {
    memset(out, ' ', 11);

    /* Erweiterung suchen: letzter Punkt */
    int len = name_len(lang);
    int punkt = -1;
    for (int i = len - 1; i > 0; i--) {
        if (lang[i] == '.') { punkt = i; break; }
    }

    /* Basis: bis zu 6 gueltige Zeichen */
    int o = 0;
    for (int i = 0; i < len && o < 6; i++) {
        if (punkt >= 0 && i >= punkt) break;
        char c = lang[i];
        if (c == ' ' || c == '.') continue;
        if (c >= 'a' && c <= 'z') c -= 32;
        /* Verbotene Zeichen ersetzen */
        if (c < '!' || c == '"' || c == '*' || c == '+' || c == ',' ||
            c == '/' || c == ':' || c == ';' || c == '<' || c == '=' ||
            c == '>' || c == '?' || c == '[' || c == '\\' || c == ']' ||
            c == '|') {
            c = '_';
        }
        out[o++] = c;
    }
    if (o == 0) { out[0] = '_'; o = 1; }

    /* Tilde und Nummer: ab ~10 bleibt weniger Platz fuer die Basis (Basis + "~" + Ziffern <= 8 Zeichen) */
    char ziffern[6]; int zn = 0; { int v = nummer; char t[6]; int tn = 0; do { t[tn++] = (char)('0' + v % 10); v /= 10; } while (v && tn < 5); while (tn) ziffern[zn++] = t[--tn]; }
    if (o > 7 - zn) o = 7 - zn;
    out[o++] = '~';
    for (int i = 0; i < zn; i++) out[o++] = ziffern[i];

    /* Erweiterung */
    if (punkt >= 0) {
        int e = 8;
        for (int i = punkt + 1; i < len && e < 11; i++) {
            char c = lang[i];
            if (c >= 'a' && c <= 'z') c -= 32;
            out[e++] = c;
        }
    }
}

/* Existiert dieser 8.3-Name im Verzeichnis schon? */
static int kurzname_belegt(uint32_t dir_cluster, const char* name83) {
    uint32_t cluster = dir_cluster;

    while (db_cluster(cluster) >= 2 && db_cluster(cluster) < 0x0FFFFFF8) {
        uint8_t buf[4096];
        if (db_lesen(cluster, buf) != 0) return 0;

        int eintraege = DB_EINTRAEGE;
        for (int i = 0; i < eintraege; i++) {
            struct fat32_dir_entry* e =
                (struct fat32_dir_entry*)(buf + i * 32);

            if (e->name[0] == 0x00) break;  /* Luecke im Cluster: im naechsten Cluster weitersuchen */
            if ((uint8_t)e->name[0] == 0xE5) continue;
            if (e->attributes == 0x0F)        continue;
            if (e->attributes == 0x08) continue;    /* Datentraegername (Volume Label) */

            int gleich = 1;
            for (int k = 0; k < 11; k++)
                if (e->name[k] != name83[k]) { gleich = 0; break; }
            if (gleich) return 1;
        }
        cluster = db_naechster(cluster);
    }
    return 0;
}

/* Ein Zeichen aus einem LFN-Eintrag holen (Position 0-12) */
static uint16_t lfn_zeichen_lesen(struct fat32_lfn_entry* l, int pos) {
    if (pos < 5)  return l->name1[pos];
    if (pos < 11) return l->name2[pos - 5];
    return l->name3[pos - 11];
}

/* Ein Zeichen in einen LFN-Eintrag schreiben */
static void lfn_zeichen_setzen(struct fat32_lfn_entry* l, int pos,
                               uint16_t wert) {
    if (pos < 5)       l->name1[pos] = wert;
    else if (pos < 11) l->name2[pos - 5] = wert;
    else               l->name3[pos - 11] = wert;
}

/*
 * n zusammenhaengende freie Eintraege im Verzeichnis finden.
 *
 * Liefert Cluster und Index des ERSTEN freien Eintrags.
 * Reicht der Platz nicht, wird das Verzeichnis verlaengert.
 */
static int freie_eintraege_finden(uint32_t dir_cluster, int anzahl,
                                  uint32_t* out_cluster, int* out_index) {
    uint32_t cluster = dir_cluster;
    int eintraege = DB_EINTRAEGE;

    while (db_cluster(cluster) >= 2 && db_cluster(cluster) < 0x0FFFFFF8) {
        uint8_t buf[4096];
        if (db_lesen(cluster, buf) != 0) return -1;

        int lauf = 0, start = -1;

        for (int i = 0; i < eintraege; i++) {
            struct fat32_dir_entry* e =
                (struct fat32_dir_entry*)(buf + i * 32);

            int frei = (e->name[0] == 0x00 ||
                        (uint8_t)e->name[0] == 0xE5);

            if (frei) {
                if (lauf == 0) start = i;
                lauf++;
                if (lauf >= anzahl) {
                    *out_cluster = cluster;
                    *out_index   = start;
                    return 0;
                }
            } else {
                lauf = 0;
                start = -1;
            }
        }

        /* Dez 2026: Der Eintrag kommt in einen SPAETEREN Block. Freie Plaetze dieses Blocks, die noch 0x00 tragen, gelten
         * fuer jeden anderen Leser (Windows, Linux, mtools, fsck) als ENDE des Ordners - alles dahinter waere unsichtbar.
         * Beim Kopieren in einen Ordner mit ~120 langen Namen fehlten so 20 Dateien (der Eintrag mit 2 Plaetzen passte
         * nicht mehr in den einen Rest-Platz des Blocks, rutschte in den naechsten, der Rest-Platz blieb 0x00). Darum
         * hier als "geloescht" (0xE5) kennzeichnen. */
        {
            int geaendert = 0;
            for (int i = 0; i < eintraege; i++) {
                struct fat32_dir_entry* e = (struct fat32_dir_entry*)(buf + i * 32);
                if (e->name[0] == 0x00) { e->name[0] = (char)0xE5; geaendert = 1; }
            }
            if (geaendert && db_schreiben(cluster, buf) != 0) return -1;
        }

        uint32_t next = db_naechster(cluster);
        if (db_cluster(next) >= 0x0FFFFFF8) {
            /* Verzeichnis verlaengern */
            next = fat32_alloc_cluster();
            if (next == 0) return -1;
            if (fat32_set_cluster(db_cluster(cluster), next) != 0) return -1;
            /* Frischer Cluster ist genullt -> alles frei */
            *out_cluster = next;
            *out_index   = 0;
            return 0;
        }
        cluster = next;
    }

    return -1;
}

/*
 * Datei oder Verzeichnis mit langem Namen anlegen.
 */
int fat32_create_long(uint32_t dir_cluster, const char* langname,
                      uint8_t attributes, uint32_t* out_cluster) {
    if (!write_enabled) return -1;

    int len = name_len(langname);
    if (len == 0 || len >= FAT32_MAX_NAME) return -1;
    uint16_t u16[LFN_U16_MAX];
    int ulen = name_nach_utf16(langname, u16, LFN_U16_MAX - 1);
    if (ulen <= 0) return -1;

    /* Passt der Name direkt in 8.3? Dann kein LFN noetig. */
    if (passt_in_8_3(langname)) {
        return fat32_create_entry(dir_cluster, langname,
                                  attributes, out_cluster);
    }

    /* Freien Kurznamen finden: NAME~1, ~2, ~3 ... */
    char kurz[11];
    int nummer = 1;
    do {
        kurzname_erzeugen(langname, nummer, kurz);
        if (!kurzname_belegt(dir_cluster, kurz)) break;
        nummer++;
    } while (nummer < 1000);
    if (nummer >= 1000) return -1;

    uint8_t pruef = fat32_lfn_checksum(kurz);

    /* Wie viele LFN-Eintraege? 13 Zeichen je Eintrag, aufgerundet */
    int lfn_anzahl = (ulen + 12) / 13;
    int gesamt = lfn_anzahl + 1;         /* plus 8.3-Eintrag */

    uint32_t cluster;
    int index;
    if (freie_eintraege_finden(dir_cluster, gesamt, &cluster, &index) != 0)
        return -1;

    if (db_lesen(cluster, fs.cluster_buf) != 0) return -1;

    /* ── LFN-Eintraege schreiben, rueckwaerts ──
     * Der Eintrag mit der hoechsten Nummer steht zuerst. */
    for (int n = 0; n < lfn_anzahl; n++) {
        struct fat32_lfn_entry* l = (struct fat32_lfn_entry*)
            (fs.cluster_buf + (index + n) * 32);

        memset(l, 0, 32);

        int nummer_im_namen = lfn_anzahl - n;   /* lfn_anzahl .. 1 */
        l->order = (uint8_t)nummer_im_namen;
        if (n == 0) l->order |= 0x40;           /* letzter Eintrag */

        l->attributes    = 0x0F;
        l->type          = 0;
        l->checksum      = pruef;
        l->first_cluster = 0;

        int basis = (nummer_im_namen - 1) * 13;
        for (int k = 0; k < 13; k++) {
            int pos = basis + k;
            uint16_t z;
            if (pos < ulen)       z = u16[pos];
            else if (pos == ulen) z = 0x0000;    /* Abschluss */
            else                 z = 0xFFFF;     /* Auffuellung */
            lfn_zeichen_setzen(l, k, z);
        }
    }

    /* ── 8.3-Eintrag dahinter ── */
    struct fat32_dir_entry* e = (struct fat32_dir_entry*)
        (fs.cluster_buf + (index + lfn_anzahl) * 32);

    uint32_t neu = 0;
    if (attributes & 0x10) {
        neu = fat32_alloc_cluster();
        if (neu == 0) return -1;
    }

    memset(e, 0, 32);
    memcpy(e->name, kurz, 11);
    e->attributes         = attributes;
    e->first_cluster_high = (neu >> 16) & 0xFFFF;
    e->first_cluster_low  = neu & 0xFFFF;
    e->file_size          = 0;

    uint16_t datum, zeit;
    fat_now(&datum, &zeit);
    e->creation_date  = datum;
    e->creation_time  = zeit;
    e->write_date     = datum;
    e->write_time     = zeit;
    e->last_access_date = datum;

        if (db_schreiben(cluster, fs.cluster_buf) != 0)
        return -1;

    if (out_cluster) *out_cluster = neu;
    return 0;
}

/* LFN-Eintraege ab Platz start rueckwaerts einsammeln. Rueckgabe 1 = Pufferanfang erreicht, ohne dass der
 * letzte Eintrag (0x40) schon gefunden wurde (dann im vorherigen Cluster weitermachen). */
static int lfn_rueckwaerts(const uint8_t* buf, int start, uint8_t erwartet, uint16_t* temp, int* gefunden, int* fertig) {
    for (int i = start; i >= 0; i--) {
        struct fat32_lfn_entry* l = (struct fat32_lfn_entry*)(buf + i * 32);
        if (l->attributes != 0x0F) return 0;
        if (l->checksum != erwartet) return 0;
        int nummer = l->order & 0x3F;
        if (nummer < 1) return 0;
        int basis = (nummer - 1) * 13;
        for (int k = 0; k < 13; k++) {
            uint16_t z = lfn_zeichen_lesen(l, k);
            int pos = basis + k;
            if (pos >= FAT32_MAX_NAME - 1) break;
            if (z == 0x0000 || z == 0xFFFF) continue;
            temp[pos] = z;
            if (pos + 1 > *gefunden) *gefunden = pos + 1;
        }
        if (l->order & 0x40) { *fertig = 1; return 0; }
    }
    return 1;
}

/* Vorgaenger-Cluster im Verzeichnis: wird von den Schleifen, die ein Verzeichnis durchlaufen, vor dem Aufruf von
 * fat32_get_long_name() hinterlegt (Cluster, in dem der Eintrag liegt + der Cluster davor, 0 = erster). */
static uint32_t fat32_vorgaenger_cluster(uint32_t c) {
    return (c != 0 && lfn_hint_c == c) ? lfn_hint_p : 0;
}

/*
 * Langen Namen zu einem 8.3-Eintrag ermitteln.
 *
 * Geht rueckwaerts vom Eintrag aus und sammelt die LFN-Eintraege
 * ein. Die Pruefsumme muss zum 8.3-Namen passen — sonst gehoeren
 * die Eintraege nicht zusammen.
 */
int fat32_get_long_name(uint32_t dir_cluster, int index,
                        char* out, int max_len) {
    if (max_len < 2) return 0;
    out[0] = 0;

    int eintraege = DB_EINTRAEGE;
    if (index < 0 || index >= eintraege) return 0;

    uint8_t buf[4096];
    if (db_lesen(dir_cluster, buf) != 0) return 0;

    struct fat32_dir_entry* ziel =
        (struct fat32_dir_entry*)(buf + index * 32);
    if (ziel->attributes == 0x0F) return 0;
    if (ziel->attributes == 0x08) return 0;   /* Datentraegername (Volume Label) */

    uint8_t erwartet = fat32_lfn_checksum(ziel->name);

    /* Rueckwaerts sammeln. Liegen die LFN-Eintraege teilweise im VORHERIGEN Cluster des Verzeichnisses
     * (der Name beginnt kurz vor einer Clustergrenze), wird dort weitergesucht - sonst kaeme nur die
     * zweite Namenshaelfte an ("...elf" ohne f bzw. nur 13 Zeichen). */
    uint16_t temp[FAT32_MAX_NAME];
    for (int i = 0; i < FAT32_MAX_NAME; i++) temp[i] = 0;
    int gefunden = 0;
    int fertig = 0;
    int weiter = lfn_rueckwaerts(buf, index - 1, erwartet, temp, &gefunden, &fertig);
    if (weiter && !fertig) {
        uint32_t vor = fat32_vorgaenger_cluster(dir_cluster);
        if (vor >= 2) {
            uint8_t buf2[4096];
            if (db_lesen(vor, buf2) == 0)
                lfn_rueckwaerts(buf2, eintraege - 1, erwartet, temp, &gefunden, &fertig);
        }
    }

    if (gefunden == 0) return 0;
    {
        /* Luecken (0x0000/0xFFFF mitten im Namen) sind nicht vorgesehen; sie bleiben wie bisher unbelegt */
        for (int i = 0; i < gefunden; i++) if (temp[i] == 0) temp[i] = '_';
        int o = utf16_nach_name(temp, gefunden, out, max_len - 1);
        out[o] = 0;
    }
    return 1;
}

/*
 * Eintrag anhand des langen Namens suchen.
 *
 * Vergleicht ohne Beachtung der Gross- und Kleinschreibung —
 * so wie es Windows auch tut.
 */
int fat32_find_long(uint32_t dir_cluster, const char* langname,
                    struct fat32_dir_entry* out_entry) {
    uint32_t cluster = dir_cluster;
    int eintraege = DB_EINTRAEGE;

    uint32_t vorher_ = 0;
    while (db_cluster(cluster) >= 2 && db_cluster(cluster) < 0x0FFFFFF8) {
        uint8_t buf[4096];
        if (db_lesen(cluster, buf) != 0) return -1;

        for (int i = 0; i < eintraege; i++) {
            struct fat32_dir_entry* e =
                (struct fat32_dir_entry*)(buf + i * 32);

            if (e->name[0] == 0x00) break;  /* Luecke im Cluster: im naechsten Cluster weitersuchen */
            if ((uint8_t)e->name[0] == 0xE5) continue;
            if (e->attributes == 0x0F)        continue;
            if (e->attributes == 0x08) continue;    /* Datentraegername (Volume Label) */

            char lang[FAT32_MAX_NAME];
            lfn_hint_c = cluster; lfn_hint_p = vorher_;
            if (fat32_get_long_name(cluster, i, lang, sizeof(lang))) {
                int gleich = 1;
                int k = 0;
                for (; lang[k] && langname[k]; k++) {
                    char a = lang[k], b = langname[k];
                    a = (char)klein_latin1((uint8_t)a);
                    b = (char)klein_latin1((uint8_t)b);
                    if (a != b) { gleich = 0; break; }
                }
                if (gleich && lang[k] == 0 && langname[k] == 0) {
                    if (out_entry) memcpy(out_entry, e, 32);
                    return 0;
                }
            }
        }

        vorher_ = cluster;
        cluster = db_naechster(cluster);
    }

    return -1;
}

/*
 * Loeschen mit LFN: alle zugehoerigen LFN-Eintraege ebenfalls
 * entwerten. Bleiben sie stehen, bemaengelt fsck.vfat das.
 */
int fat32_delete_long(uint32_t dir_cluster, const char* langname) {
    if (!write_enabled) return -1;

    uint32_t cluster = dir_cluster;
    int eintraege = DB_EINTRAEGE;

    uint32_t vorher_ = 0;
    while (db_cluster(cluster) >= 2 && db_cluster(cluster) < 0x0FFFFFF8) {
        if (db_lesen(cluster, fs.cluster_buf) != 0) return -1;

        for (int i = 0; i < eintraege; i++) {
            struct fat32_dir_entry* e =
                (struct fat32_dir_entry*)(fs.cluster_buf + i * 32);

            if (e->name[0] == 0x00) break;  /* Luecke im Cluster: im naechsten Cluster weitersuchen */
            if ((uint8_t)e->name[0] == 0xE5) continue;
            if (e->attributes == 0x0F)        continue;
            if (e->attributes == 0x08) continue;    /* Datentraegername (Volume Label) */

            char lang[FAT32_MAX_NAME];
            int passt = 0;

            lfn_hint_c = cluster; lfn_hint_p = vorher_;
            if (fat32_get_long_name(cluster, i, lang, sizeof(lang))) {
                int k = 0, gleich = 1;
                for (; lang[k] && langname[k]; k++) {
                    char a = lang[k], b = langname[k];
                    a = (char)klein_latin1((uint8_t)a);
                    b = (char)klein_latin1((uint8_t)b);
                    if (a != b) { gleich = 0; break; }
                }
                passt = gleich && lang[k] == 0 && langname[k] == 0;
            }

            if (!passt) continue;

            uint32_t datei_cluster =
                ((uint32_t)e->first_cluster_high << 16)
                | e->first_cluster_low;

            uint8_t pruef = fat32_lfn_checksum(e->name);

            /* 8.3-Eintrag entwerten */
            e->name[0] = (char)0xE5;

            /* Zugehoerige LFN-Eintraege rueckwaerts entwerten */
            for (int j = i - 1; j >= 0; j--) {
                struct fat32_lfn_entry* l =
                    (struct fat32_lfn_entry*)(fs.cluster_buf + j * 32);
                if (l->attributes != 0x0F)   break;
                if (l->checksum != pruef)    break;
                int letzter = (l->order & 0x40) ? 1 : 0;
                l->order = 0xE5;
                if (letzter) break;
            }

                        if (db_schreiben(cluster, fs.cluster_buf) != 0)
                return -1;

            if (datei_cluster >= 2) fat32_free_chain(datei_cluster);

            fat32_update_fsinfo();
            return 0;
        }

        vorher_ = cluster;
        cluster = db_naechster(cluster);
    }

    return -1;
}


/*
 * Eintrag suchen — erst als 8.3-Name, dann als langer Name.
 *
 * Warum beides: Werkzeuge wie mtools legen Dateien mit langem
 * Namen an, wenn der Name Kleinbuchstaben enthaelt. Der Kurzname
 * heisst dann womoeglich HELLO~1.ELF statt HELLO.ELF — eine
 * reine 8.3-Suche findet die Datei dann nicht.
 *
 * Rueckgabe: 0 = gefunden.
 */
int fat32_find_any(uint32_t dir_cluster, const char* name,
                   struct fat32_dir_entry* out_entry) {
    if (fat32_find_entry(dir_cluster, name, out_entry) == 0) return 0;
    return fat32_find_long(dir_cluster, name, out_entry);
}

/*
 * Eintrag umbenennen.
 *
 * Der saubere Weg: Nur der Verzeichniseintrag wird geaendert.
 * Startcluster, Groesse und Inhalt bleiben, wo sie sind.
 *
 * Das ist nicht nur schneller als Kopieren und Loeschen — es
 * funktioniert auch bei Ordnern, deren Inhalt sonst mitwandern
 * muesste, und es scheitert nicht, wenn der Datentraeger voll
 * ist.
 *
 * Vorgehen: alten Eintrag samt seiner LFN-Eintraege entwerten,
 * dann einen neuen Eintrag mit denselben Angaben anlegen.
 *
 * Rueckgabe: 0 = erfolgreich.
 */
/* Umbenennen im selben Ordner: Sonderfall von fat32_verschieben() (seit Nov 2026; vorher eigener Code, der den alten
 * Eintrag VOR dem Anlegen des neuen entwertete, die Aenderungszeit auf "jetzt" setzte, LFN-Teile im vorigen Block
 * stehen liess und eine reine Aenderung der Gross-/Kleinschreibung ablehnte). */
int fat32_verschieben(uint32_t alt_dir, const char* alt, uint32_t neu_dir, const char* neu);
int fat32_rename(uint32_t dir_cluster, const char* alt, const char* neu) {
    return fat32_verschieben(dir_cluster, alt, dir_cluster, neu);
}

/*
 * Ist ein Verzeichnis leer?
 *
 * "." und ".." zaehlen nicht als Inhalt. Wird vor dem Loeschen
 * gebraucht: Ein gefuellter Ordner darf nicht entfernt werden,
 * sonst werden seine Dateien zu verwaisten Clustern.
 *
 * Rueckgabe: 1 = leer, 0 = enthaelt etwas, -1 = Fehler.
 */
int fat32_dir_ist_leer(uint32_t dir_cluster) {
    uint32_t cluster = dir_cluster;

    while (db_cluster(cluster) >= 2 && db_cluster(cluster) < 0x0FFFFFF8) {
        uint8_t buf[4096];
        if (db_lesen(cluster, buf) != 0) return -1;

        int eintraege = DB_EINTRAEGE;
        for (int i = 0; i < eintraege; i++) {
            struct fat32_dir_entry* e =
                (struct fat32_dir_entry*)(buf + i * 32);

            if (e->name[0] == 0x00) return 1;          /* Ende, leer */
            if ((uint8_t)e->name[0] == 0xE5) continue;
            if (e->attributes == 0x0F)        continue;
            if (e->attributes == 0x08) continue;    /* Datentraegername (Volume Label) */

            /* "." und ".." ueberspringen */
            if (e->name[0] == '.') {
                if (e->name[1] == ' ') continue;
                if (e->name[1] == '.' && e->name[2] == ' ') continue;
            }

            return 0;   /* etwas gefunden */
        }

        cluster = db_naechster(cluster);
    }

    return 1;
}

/*
 * Wo genau liegt ein Eintrag?
 *
 * Sucht nach 8.3-Namen UND nach langem Namen und liefert Cluster
 * und physischen Platz zurueck.
 *
 * Warum das gebraucht wird: fat32_delete() und
 * fat32_update_entry() verglichen bisher nur 8.3-Namen. Bei einer
 * Datei mit langem Namen — deren Kurzname etwa DATEI~1.TXT
 * lautet — fanden sie nichts. Loeschen schlug still fehl, und
 * beim Umbenennen wurde der neue Eintrag angelegt, aber nie mit
 * Startcluster und Groesse gefuellt: Die Datei war danach leer
 * und ihre Daten verwaist.
 *
 * Rueckgabe: 0 = gefunden.
 */
int fat32_finde_ort(uint32_t dir_cluster, const char* name,
                    uint32_t* out_cluster, int* out_slot) {
    char gesucht[11];
    fat32_name_to_8_3(name, gesucht);

    uint32_t cluster = dir_cluster;

    uint32_t vorher_ = 0;
    while (db_cluster(cluster) >= 2 && db_cluster(cluster) < 0x0FFFFFF8) {
        uint8_t buf[4096];
        if (db_lesen(cluster, buf) != 0) return -1;

        int eintraege = DB_EINTRAEGE;

        for (int i = 0; i < eintraege; i++) {
            struct fat32_dir_entry* e =
                (struct fat32_dir_entry*)(buf + i * 32);

            if (e->name[0] == 0x00) break;  /* Luecke im Cluster: im naechsten Cluster weitersuchen */             /* Ende */
            if ((uint8_t)e->name[0] == 0xE5) continue;
            if (e->attributes == 0x0F)        continue;    /* LFN */
            if (e->attributes == 0x08) continue;    /* Datentraegername (Volume Label) */

            /* Erst der Kurzname */
            int passt = 1;
            for (int k = 0; k < 11; k++) {
                if (e->name[k] != gesucht[k]) { passt = 0; break; }
            }

            /* Dann der lange Name, ohne Ruecksicht auf Gross-
             * und Kleinschreibung — so wie Windows es tut. */
            if (!passt) {
                char lang[FAT32_MAX_NAME];
                lfn_hint_c = cluster; lfn_hint_p = vorher_;
                if (fat32_get_long_name(cluster, i, lang, sizeof(lang))) {
                    int k = 0, gleich = 1;
                    for (; lang[k] && name[k]; k++) {
                        if (klein_latin1((uint8_t)lang[k]) != klein_latin1((uint8_t)name[k])) { gleich = 0; break; }
                    }
                    passt = gleich && lang[k] == 0 && name[k] == 0;
                }
            }

            if (!passt) continue;

            if (out_cluster) *out_cluster = cluster;
            if (out_slot)    *out_slot = i;
            lfn_hint_c = cluster; lfn_hint_p = vorher_;   /* fuer eintrag_entwerten(): LFN-Teile im Block davor */
            return 0;
        }

        vorher_ = cluster;
        cluster = db_naechster(cluster);
    }

    return -1;
}



/* ═══════════════════════════════════════════════════════════
 * Nov 2026: Verschieben, Attribute, Zeitstempel, Laenge setzen
 * ═══════════════════════════════════════════════════════════ */

/* 8.3-Eintrag (Block blk, Platz slot) und die zugehoerigen LFN-Eintraege als geloescht markieren - auch LFN-Teile,
 * die im Block davor liegen (vor = dessen Kennung, 0 = keiner). Die Cluster der Datei bleiben unberuehrt. */
static int eintrag_entwerten(uint32_t blk, int slot, uint32_t vor) {
    if (db_lesen(blk, fs.cluster_buf) != 0) return -1;
    struct fat32_dir_entry* e = (struct fat32_dir_entry*)(fs.cluster_buf + slot * 32);
    uint8_t pruefsumme = fat32_lfn_checksum(e->name);
    e->name[0] = (char)0xE5;
    int fertig = 0, j;
    for (j = slot - 1; j >= 0; j--) {
        struct fat32_lfn_entry* l = (struct fat32_lfn_entry*)(fs.cluster_buf + j * 32);
        if (l->attributes != 0x0F || l->checksum != pruefsumme) { fertig = 1; break; }
        int letzter = (l->order & 0x40) ? 1 : 0;
        l->order = 0xE5;
        if (letzter) { fertig = 1; break; }
    }
    if (db_schreiben(blk, fs.cluster_buf) != 0) return -1;
    if (fertig || !vor) return 0;
    uint8_t buf[4096];
    if (db_lesen(vor, buf) != 0) return -1;
    for (j = DB_EINTRAEGE - 1; j >= 0; j--) {
        struct fat32_lfn_entry* l = (struct fat32_lfn_entry*)(buf + j * 32);
        if (l->attributes != 0x0F || l->checksum != pruefsumme) break;
        int letzter = (l->order & 0x40) ? 1 : 0;
        l->order = 0xE5;
        if (letzter) break;
    }
    return db_schreiben(vor, buf);
}

/* Eintrag "alt" aus alt_dir als "neu" nach neu_dir bringen (gleiches Dateisystem). Daten-Cluster bleiben, wo sie sind;
 * Attribute und alle Zeitstempel bleiben erhalten. Ordner: ".." zeigt danach auf den neuen Elternordner.
 * Reihenfolge: erst der neue Eintrag, dann der alte entwertet - scheitert das Anlegen, ist nichts verloren.
 * Gleicher Ordner und nur andere Gross-/Kleinschreibung ist erlaubt. Ordner in sich selbst prueft vfs.c (ueber Pfade). */
int fat32_verschieben(uint32_t alt_dir, const char* alt, uint32_t neu_dir, const char* neu) {
    if (!write_enabled) return -1;
    if (!alt || !neu || !alt[0] || !neu[0]) return -1;
    uint32_t ab; int as;
    if (fat32_finde_ort(alt_dir, alt, &ab, &as) != 0) return -1;
    uint32_t vor = fat32_vorgaenger_cluster(ab);
    uint8_t altbuf[4096];
    if (db_lesen(ab, altbuf) != 0) return -1;
    struct fat32_dir_entry alt_e;
    memcpy(&alt_e, altbuf + as * 32, 32);
    uint32_t start = ((uint32_t)alt_e.first_cluster_high << 16) | alt_e.first_cluster_low;

    uint32_t zb; int zs;
    if (fat32_finde_ort(neu_dir, neu, &zb, &zs) == 0 && !(zb == ab && zs == as)) return -1;   /* Ziel gibt es schon */

    uint32_t unbenutzt = 0;
    if (fat32_create_long(neu_dir, neu, alt_e.attributes, &unbenutzt) != 0) return -1;
    if ((alt_e.attributes & 0x10) && unbenutzt >= 2 && unbenutzt != start) fat32_free_chain(unbenutzt);

    if (eintrag_entwerten(ab, as, vor) != 0) return -1;

    if (fat32_finde_ort(neu_dir, neu, &zb, &zs) != 0) return -1;
    if (db_lesen(zb, fs.cluster_buf) != 0) return -1;
    memcpy(fs.cluster_buf + zs * 32 + 11, ((uint8_t*)&alt_e) + 11, 32 - 11);   /* alles ausser dem Namen */
    if (db_schreiben(zb, fs.cluster_buf) != 0) return -1;

    if ((alt_e.attributes & 0x10) && start >= 2 && alt_dir != neu_dir) {
        if (db_lesen(start, fs.cluster_buf) == 0) {
            struct fat32_dir_entry* pp = (struct fat32_dir_entry*)(fs.cluster_buf + 32);
            if (pp->name[0] == '.' && pp->name[1] == '.') {
                uint32_t eltern = (neu_dir == fs.root_cluster) ? 0 : neu_dir;
                pp->first_cluster_high = (uint16_t)(eltern >> 16);
                pp->first_cluster_low  = (uint16_t)eltern;
                db_schreiben(start, fs.cluster_buf);
            }
        }
    }
    fat32_update_fsinfo();
    return 0;
}

/* Eintrag lesen/aendern/schreiben ueber einen Rueckruf */
static int eintrag_aendern(uint32_t dir, const char* name, void (*f)(struct fat32_dir_entry*, const void*), const void* arg) {
    if (!write_enabled) return -1;
    uint32_t b; int sl;
    if (fat32_finde_ort(dir, name, &b, &sl) != 0) return -1;
    if (db_lesen(b, fs.cluster_buf) != 0) return -1;
    f((struct fat32_dir_entry*)(fs.cluster_buf + sl * 32), arg);
    return db_schreiben(b, fs.cluster_buf);
}
static void attr_f(struct fat32_dir_entry* e, const void* a) {
    uint8_t neu = *(const uint8_t*)a;
    e->attributes = (uint8_t)((e->attributes & 0x18) | (neu & 0x27));   /* Ordner/Datentraeger bleiben, gesetzt werden R H S A */
}
/* Attribute setzen: Schreibgeschuetzt 0x01, Versteckt 0x02, System 0x04, Archiv 0x20 */
int fat32_attribute_setzen(uint32_t dir, const char* name, uint8_t attr) { return eintrag_aendern(dir, name, attr_f, &attr); }

struct zeiten_arg { uint32_t schreib, erstellt; uint16_t zugriff; };
static void zeit_f(struct fat32_dir_entry* e, const void* a) {
    const struct zeiten_arg* z = a;
    if (z->schreib)  { e->write_date = (uint16_t)(z->schreib >> 16); e->write_time = (uint16_t)z->schreib; }
    if (z->erstellt) { e->creation_date = (uint16_t)(z->erstellt >> 16); e->creation_time = (uint16_t)z->erstellt; e->creation_time_tenths = 0; }
    if (z->zugriff)  e->last_access_date = z->zugriff;
}
/* Zeitstempel setzen (Datum << 16 | Zeit im FAT-Format; 0 = unveraendert; Zugriff nur Datum) */
int fat32_zeiten_setzen(uint32_t dir, const char* name, uint32_t schreib, uint32_t erstellt, uint16_t zugriff) {
    struct zeiten_arg z = { schreib, erstellt, zugriff };
    return eintrag_aendern(dir, name, zeit_f, &z);
}

/* Datei kuerzen: Kette hinter neue_groesse freigeben, Eintrag anpassen. *first_cluster wird ggf. 0. */
int fat32_kuerzen(uint32_t dir, const char* name, uint32_t* first_cluster, uint32_t neue_groesse) {
    if (!write_enabled) return -1;
    uint32_t c = *first_cluster;
    if (neue_groesse == 0) {
        if (c >= 2) fat32_free_chain(c);
        c = 0;
    } else if (c >= 2) {
        uint32_t anzahl = (neue_groesse + fs.bytes_per_cluster - 1) / fs.bytes_per_cluster;
        uint32_t letzter = c;
        for (uint32_t i = 1; i < anzahl; i++) {
            uint32_t n = fat32_next_cluster(letzter);
            if (n < 2 || n >= 0x0FFFFFF8) break;
            letzter = n;
        }
        uint32_t rest = fat32_next_cluster(letzter);
        if (rest >= 2 && rest < 0x0FFFFFF8) { fat32_set_cluster(letzter, 0x0FFFFFFF); fat32_free_chain(rest); }
    }
    kette_alle_vergessen();
    *first_cluster = c;
    int r = fat32_update_entry(dir, name, c, neue_groesse);
    fat32_update_fsinfo();
    return r;
}
