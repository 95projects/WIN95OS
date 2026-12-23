/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "defrag.h"
#include "fat32.h"
#include "heap.h"
#include "string.h"
#include "vfs.h"
#include "exfat.h"

/*
 * Siehe defrag.h fuer die Einordnung und das Sicherheitsprinzip.
 */

#define DEFRAG_MAX_TIEFE 32   /* dieselbe Sicherheitsgrenze wie bei
                               * fat32_create_entry()/scandisk.c */

/* Zwischenhalt (siehe defrag.h). Zwischen zwei Dateien ist der Zustand der Platte in sich stimmig; die Verzeichnisdurchlaeufe hier halten
 * aber Positionen im Speicher, die ein fremder Schreibzugriff (Datei anlegen/loeschen) ungueltig machen wuerde. Deshalb wird nach jeder
 * Pause verglichen: hat ausser uns jemand geschrieben, bricht die Defragmentierung ab -- kein Weitermachen auf veraltetem Stand. */
static struct defrag_status* status;
void (*defrag_zwischenhalt)(void) = 0;
static uint32_t g_erwartet;
static int g_abbruch;
static uint32_t g_eintraege;
static void pause_punkt(int erzwingen) {
    if (g_abbruch) return;
    if (!erzwingen && (++g_eintraege & 3) != 0) return;   /* alle 4 Eintraege: jeder list_dir kann ein Plattenzugriff sein */
    if (!defrag_zwischenhalt) return;
    g_erwartet = fat32_schreibzaehler();   /* eigene Schreibzugriffe bis hierhin zaehlen mit */
    defrag_zwischenhalt();
    if (fat32_schreibzaehler() != g_erwartet) { g_abbruch = 1; if (status) status->abgebrochen_fremd = 1; }
}

static uint32_t naechste_freie_position;
static uint32_t gesamt_clusters;

/* Erste zusammenhaengende Strecke von `laenge` WIRKLICH freien Clustern (in der FAT unbelegt) ab (mindestens) pos. Gibt den ersten Cluster
 * der Strecke zurueck, 0 wenn es keine gibt. "wirklich frei" ueberspringt ganz natuerlich alles, was noch legitim belegt ist (allen voran die
 * Wurzelverzeichnis-Cluster, die wir bewusst nie anfassen, siehe defrag.h).
 *
 * KORREKTUR (SMP-Phase 1, Rechnertest tools/scandisk_test): fruehere Fassung lieferte nur den ERSTEN freien Cluster. datei_verschieben()
 * reserviert aber `laenge` Cluster ab dort und ueberschrieb dabei die FAT-Eintraege jedes dort belegten Clusters -- fremder Dateien oder der
 * eigenen Kette (Beispiel: Datei auf 4-5, freier Cluster 3 -> Reservierung 3-4 zerstoert die Kette der Datei selbst). Jetzt muss die ganze
 * Strecke frei sein. */
static uint32_t freie_strecke_ab(uint32_t pos, uint32_t laenge) {
    uint32_t ende = gesamt_clusters + 2;
    uint32_t lauf = 0;
    for (uint32_t c = pos; c < ende; c++) {
        /* Jeder fat32_next_cluster() kann ein Plattenzugriff sein: ohne Pausen hielt diese Suche die Kernel-Sperre im QEMU-Test 55 s lang
         * (Ressourcenmonitor: "Halten max"). Bei Abbruch durch fremden Schreibzugriff: keine Strecke (g_abbruch ist gesetzt). */
        if ((c & 0x7F) == 0) { pause_punkt(1); if (g_abbruch) return 0; }
        if (fat32_next_cluster(c) == 0) {
            if (++lauf == laenge) return c - laenge + 1;
        } else {
            lauf = 0;
        }
    }
    return 0;
}

/* Verschiebt eine Datei/ein Verzeichnis (start_cluster, laenge
 * Cluster lang) an eine neue, zusammenhaengende Stelle ab
 * neuer_start. Siehe defrag.h fuer die Sicherheits-Reihenfolge.
 * Gibt 0 bei Erfolg zurueck, -1 bei einem Fehlschlag (Original dabei
 * garantiert unveraendert). */
static int datei_verschieben(uint32_t dir_cluster, const char* name,
                             uint32_t start_cluster, uint32_t laenge,
                             uint32_t dateigroesse, uint32_t neuer_start) {
    /* 1. Neue Kette reservieren — noch von NICHTS referenziert, im
     * schlimmsten Fall (Abbruch genau hier) hoechstens eine spaeter
     * per ScanDisk erkennbare verlorene Kette, nie Datenverlust. */
    for (uint32_t i = 0; i < laenge; i++) {
        uint32_t c = neuer_start + i;
        uint32_t naechster = (i + 1 < laenge) ? (neuer_start + i + 1) : 0x0FFFFFFF;
        if (fat32_set_cluster(c, naechster) != 0) {
            /* Aufraeumen, was schon reserviert wurde. */
            for (uint32_t j = 0; j < i; j++) fat32_set_cluster(neuer_start + j, 0);
            return -1;
        }
    }

    /* 2. Cluster-fuer-Cluster kopieren UND sofort verifizieren. */
    /* Cluster bis 64 KB (fat32.c, Nov 2026): Puffer in Clustergroesse */
    static uint8_t quell_puffer[65536];
    static uint8_t vergleichs_puffer[65536];
    uint32_t alter_cluster = start_cluster;

    for (uint32_t i = 0; i < laenge; i++) {
        uint32_t neuer_cluster = neuer_start + i;

        if (fat32_read_cluster(alter_cluster, quell_puffer) != 0) goto fehlschlag;
        if (fat32_write_cluster(neuer_cluster, quell_puffer) != 0) goto fehlschlag;
        if (fat32_read_cluster(neuer_cluster, vergleichs_puffer) != 0) goto fehlschlag;
        if (memcmp(quell_puffer, vergleichs_puffer, fat32_bytes_pro_cluster_lesen()) != 0) goto fehlschlag;

        status->cluster_verschoben++;
        alter_cluster = fat32_next_cluster(alter_cluster);
        continue;

    fehlschlag:
        /* Original ist bis hierhin komplett unangetastet — nur die
         * eben reservierte NEUE Kette wieder freigeben. */
        for (uint32_t j = 0; j < laenge; j++) fat32_set_cluster(neuer_start + j, 0);
        return -1;
    }

    /* 3. Verzeichniseintrag umbiegen — DER Punkt, an dem die neue
     * Kette "echt" wird. */
    if (fat32_update_entry(dir_cluster, name, neuer_start, dateigroesse) != 0) {
        for (uint32_t j = 0; j < laenge; j++) fat32_set_cluster(neuer_start + j, 0);
        return -1;
    }

    /* 4. Erst JETZT die alte Kette freigeben. */
    fat32_free_chain(start_cluster);

    status->dateien_verschoben++;
    return 0;
}

static void verzeichnis_kompaktieren(uint32_t dir_cluster, int tiefe) {
    if (tiefe > DEFRAG_MAX_TIEFE) return;

    struct fat32_dir_entry entry;
    for (int index = 0; fat32_list_dir(dir_cluster, index, &entry) == 0; index++) {
        pause_punkt(0);
        if (g_abbruch) return;
        if ((uint8_t)entry.name[0] == 0x00) break;
        if ((uint8_t)entry.name[0] == 0xE5) continue;
        if (entry.attributes == 0x0F) continue;
        if (entry.attributes & 0x08) continue;
        if (entry.name[0] == '.') continue;

        uint32_t start = ((uint32_t)entry.first_cluster_high << 16) | entry.first_cluster_low;
        if (start == 0) continue;   /* leere Datei, kein Cluster belegt */

        status->dateien_geprueft++;

        /* Kettenlaenge zaehlen (Sicherheitsnetz gegen eine
         * zirkulaere Kette — dieselbe Grenze wie in scandisk.c). */
        uint32_t laenge = 0;
        uint32_t c = start;
        uint32_t schritte = 0;
        while (c >= 2 && c < 0x0FFFFFF8) {
            if (++schritte > gesamt_clusters + 1) break;
            if ((schritte & 0x7F) == 0) { pause_punkt(1); if (g_abbruch) return; }
            laenge++;
            c = fat32_next_cluster(c);
        }

        char name[13];
        fat32_8_3_to_name(entry.name, name);

        uint32_t neuer_start = start;
        /* Nur NACH VORN verschieben (ziel < start) und nur in eine ganz freie Strecke; passt die Datei in keine Luecke vor ihrer jetzigen
         * Lage, bleibt sie, wo sie ist (Original unveraendert). */
        uint32_t ziel = (laenge > 0) ? freie_strecke_ab(naechste_freie_position, laenge) : 0;

        int fest = (tiefe == 0 && memcmp(entry.name, "TRESOR  W95", 11) == 0);   /* Tresor-Container: Lage wird gemerkt, nicht verschieben */
        if (!fest && ziel != 0 && ziel < start && laenge > 0) {
            if (datei_verschieben(dir_cluster, name, start, laenge, entry.file_size, ziel) == 0) {
                neuer_start = ziel;
            } else {
                status->fehlgeschlagen++;
                /* neuer_start bleibt start — Original unveraendert,
                 * mit der naechsten Datei normal weitermachen. */
            }
        }

        naechste_freie_position = neuer_start + laenge;
        if (neuer_start != start) pause_punkt(1);   /* nach jeder verschobenen Datei */
        if (g_abbruch) return;

        if (entry.attributes & 0x10) {
            /* WICHTIG: mit neuer_start rekursiv weitermachen, nicht
             * mit start — sonst wuerden Kinder eines gerade
             * verschobenen Verzeichnisses an der jetzt freigegebenen
             * ALTEN Stelle gesucht (siehe defrag.h-Kommentar zur
             * Verschiebe-Reihenfolge). */
            verzeichnis_kompaktieren(neuer_start, tiefe + 1);
        }
    }
}

int defrag_ausfuehren(struct defrag_status* out_status) {
    gesamt_clusters = fat32_total_clusters_lesen();
    if (gesamt_clusters == 0) return -1;

    memset(out_status, 0, sizeof(*out_status));
    status = out_status;

    /* Direkt hinter der Wurzelverzeichnis-Position anfangen zu
     * suchen — naechste_freie_stelle_ab() ueberspringt sowieso jeden
     * bereits belegten Cluster (also auch die des Wurzelverzeichnisses
     * selbst, egal wo genau die liegen), das hier ist nur ein
     * sinnvoller Startpunkt, keine Annahme ueber die tatsaechliche
     * Lage. */
    naechste_freie_position = 2;
    g_abbruch = 0;
    g_eintraege = 0;

    verzeichnis_kompaktieren(fat32_root_cluster_lesen(), 0);

    return 0;
}

/* ───── exFAT (Nov 2026) ───── */
static void ex_df_pause(void) { if (defrag_zwischenhalt) defrag_zwischenhalt(); }
int defrag_ausfuehren_exfat(char laufwerk, struct defrag_status* out) {
    memset(out, 0, sizeof *out);
    struct exfat_vol* v = vfs_laufwerk_exfat(laufwerk);
    if (!v) return -1;
    struct exfat_defrag_status st;
    int r = exfat_defrag(v, &st, vfs_ex_offen, ex_df_pause);
    out->dateien_geprueft = st.dateien_geprueft; out->dateien_verschoben = st.dateien_verschoben;
    out->cluster_verschoben = st.cluster_verschoben; out->fehlgeschlagen = st.fehlgeschlagen;
    out->uebersprungen = st.uebersprungen; out->abgebrochen_fremd = st.abgebrochen_fremd;
    return r;
}
