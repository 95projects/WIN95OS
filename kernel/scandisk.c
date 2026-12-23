/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "scandisk.h"
#include "fat32.h"
#include "heap.h"
#include "string.h"
#include "timer.h"
#include "vfs.h"

/*
 * Siehe scandisk.h fuer die Einordnung.
 */

#define SCANDISK_MAX_TIEFE 32   /* dieselbe Sicherheitsgrenze wie bei
                                 * fat32_create_entry() diese Session
                                 * schon einmal — siehe dort */

static struct scandisk_problem* problem_liste;
static int problem_anzahl;
static int problem_max;
static uint8_t* besucht;          /* ein Byte pro Cluster: 0 = nicht
                                   * gesehen, 1 = gesehen */
static uint32_t gesamt_clusters;

/* Wem gehoert die Kette, die gerade durchlaufen wird (fuer die Reparatur, siehe struct scandisk_problem)? */
static struct {
    uint32_t cluster; int32_t slot; uint32_t groesse; uint8_t ordner; char name[13];
} besitzer;

/* "NAME    EXT" -> "NAME.EXT" (ziel: mindestens 13 Zeichen) */
static void name83_formatieren(const char* name83, char* ziel) {
    int p = 0;
    if (name83) {
        for (int i = 0; i < 8 && name83[i] != ' '; i++) ziel[p++] = name83[i];
        if (name83[8] != ' ') {
            ziel[p++] = '.';
            for (int i = 8; i < 11 && name83[i] != ' '; i++) ziel[p++] = name83[i];
        }
    }
    ziel[p] = 0;
}

static void besitzer_setzen(uint32_t cluster, int32_t slot, uint32_t groesse, uint8_t ordner, const char* name83) {
    besitzer.cluster = cluster; besitzer.slot = slot; besitzer.groesse = groesse; besitzer.ordner = ordner;
    name83_formatieren(name83, besitzer.name);
}

static void zahl_anhaengen(char* ziel, int* pos, int max, uint32_t wert) {
    char rev[12]; int ri = 0;
    if (wert == 0) rev[ri++] = '0';
    while (wert > 0) { rev[ri++] = (char)('0' + wert % 10); wert /= 10; }
    while (ri > 0 && *pos < max - 1) ziel[(*pos)++] = rev[--ri];
    ziel[*pos] = 0;
}

static void text_anhaengen(char* ziel, int* pos, const char* text, int max) {
    int i = 0;
    while (text[i] && *pos < max - 1) ziel[(*pos)++] = text[i++];
    ziel[*pos] = 0;
}

static uint32_t g_vorgaenger, g_kette_gueltig;   /* vom Aufrufer (kette_durchlaufen) vor problem_melden() gesetzt */

static void problem_melden(enum scandisk_problem_typ typ, uint32_t cluster, uint32_t laenge,
                           const char* text_vorspann) {
    if (problem_anzahl >= problem_max) { problem_anzahl++; return; }   /* trotzdem weiterzaehlen,
        * damit der Rueckgabewert am Ende die ECHTE Gesamtzahl zeigt,
        * genau wie bei manifest_pruefen() */

    struct scandisk_problem* p = &problem_liste[problem_anzahl];
    p->typ = typ;
    p->cluster = cluster;
    p->laenge = laenge;
    p->vorgaenger = 0; p->kette_gueltig = 0; p->eintrag_cluster = 0; p->eintrag_slot = 0;
    p->eintrag_groesse = 0; p->eintrag_ordner = 0; p->dateiname[0] = 0;
    if (typ == SCANDISK_QUERVERWEIS || typ == SCANDISK_UNGUELTIGE_REFERENZ) {
        p->vorgaenger = g_vorgaenger; p->kette_gueltig = g_kette_gueltig;
        p->eintrag_cluster = besitzer.cluster; p->eintrag_slot = besitzer.slot;
        p->eintrag_groesse = besitzer.groesse; p->eintrag_ordner = besitzer.ordner;
        for (int i = 0; i < 13; i++) p->dateiname[i] = besitzer.name[i];
    }

    int pos = 0;
    text_anhaengen(p->beschreibung, &pos, text_vorspann, SCANDISK_BESCHREIBUNG_LAENGE);
    zahl_anhaengen(p->beschreibung, &pos, SCANDISK_BESCHREIBUNG_LAENGE, cluster);
    if (laenge > 0) {
        text_anhaengen(p->beschreibung, &pos, " (", SCANDISK_BESCHREIBUNG_LAENGE);
        zahl_anhaengen(p->beschreibung, &pos, SCANDISK_BESCHREIBUNG_LAENGE, laenge);
        text_anhaengen(p->beschreibung, &pos, " Cluster)", SCANDISK_BESCHREIBUNG_LAENGE);
    }

    problem_anzahl++;
}

/* Eine Cluster-Kette ab start durchlaufen, jeden gueltigen Cluster in
 * besucht[] markieren. Meldet QUERVERWEIS, wenn ein Cluster schon
 * markiert war (und bricht DANN die Kette an dieser Stelle ab — der
 * Rest gehoert ja schon zu einer anderen, bereits durchlaufenen
 * Kette), und UNGUELTIGE_REFERENZ, wenn ein Cluster ausserhalb des
 * gueltigen Bereichs liegt. Sicherheitsgrenze gegen eine zirkulaere
 * Kette (waere selbst schon ein Strukturfehler, den QUERVERWEIS aber
 * ohnehin abfangen wuerde, sobald die Kette sich selbst wieder
 * erreicht — diese Grenze ist nur ein zusaetzliches Netz). */
/* Zwischenhalt: ScanDisk gibt die Kernel-Sperre regelmaessig frei (Haken setzt programme.c), damit Timer/Maus/Tastatur nicht warten.
 * ScanDisk liest nur. Hat sich der Datentraeger waehrenddessen veraendert (fat32_schreibzaehler), sind die Zwischenergebnisse
 * unbrauchbar (ein neu angelegte Datei kaeme als "verlorene Kette" heraus): die Pruefung bricht ab und liefert -2. */
void (*scandisk_zwischenhalt)(void) = 0;
static uint32_t g_zaehler0;
static int g_geaendert;
static uint32_t g_schritte;
static int pause_punkt(uint32_t maske) {
    if ((++g_schritte & maske) != 0) return g_geaendert;
    if (scandisk_zwischenhalt) {
        scandisk_zwischenhalt();
        if (fat32_schreibzaehler() != g_zaehler0) g_geaendert = 1;
    }
    return g_geaendert;
}

static void kette_durchlaufen(uint32_t start) {
    uint32_t cluster = start;
    uint32_t schritte = 0;
    uint32_t vorher = 0;

    while (cluster >= 2 && cluster < 0x0FFFFFF8) {
        if (++schritte > gesamt_clusters + 1) return;   /* Sicherheitsnetz */
        if (pause_punkt(0x3F)) return;
        g_vorgaenger = vorher; g_kette_gueltig = schritte - 1;

        if (cluster >= gesamt_clusters + 2) {
            problem_melden(SCANDISK_UNGUELTIGE_REFERENZ, cluster, 0,
                          "Kette zeigt auf ungueltigen Cluster ");
            return;
        }
        if (besucht[cluster]) {
            problem_melden(SCANDISK_QUERVERWEIS, cluster, 0,
                          "Cluster wird von mehreren Ketten referenziert: ");
            return;
        }
        besucht[cluster] = 1;

        vorher = cluster;
        cluster = fat32_next_cluster(cluster);
        if (cluster == 1) {   /* 1 ist als FAT-Wert nicht erlaubt (wuerde die Kette sonst stillschweigend enden lassen) */
            g_vorgaenger = vorher; g_kette_gueltig = schritte;
            problem_melden(SCANDISK_UNGUELTIGE_REFERENZ, cluster, 0, "Kette zeigt auf ungueltigen Cluster ");
            return;
        }
    }
}

/* Ein Verzeichnis rekursiv durchlaufen: eigene Kette markieren, dann
 * jeden Eintrag pruefen — Unterverzeichnisse rekursiv, Dateien ueber
 * kette_durchlaufen(). */
static void verzeichnis_durchlaufen(uint32_t dir_cluster, int tiefe) {
    if (tiefe > SCANDISK_MAX_TIEFE) return;

    kette_durchlaufen(dir_cluster);   /* Besitzer: vom Aufrufer gesetzt (Eintrag dieses Ordners; beim Wurzelverzeichnis keiner) */

    struct fat32_dir_entry entry;
    uint32_t ort_cluster; int ort_slot;
    for (int index = 0; fat32_list_dir_ex(dir_cluster, index, &entry, &ort_cluster, &ort_slot) == 0; index++) {
        if ((index & 63) == 0) timer_lebenszeichen();   /* lange Pruefung != Haenger (Notbremse, timer.c) */
        if (pause_punkt(0x3)) return;
        if ((uint8_t)entry.name[0] == 0x00) break;              /* Ende */
        if ((uint8_t)entry.name[0] == 0xE5) continue;            /* geloescht */
        if (entry.attributes == 0x0F) continue;                  /* LFN */
        if (entry.attributes & 0x08) continue;                   /* Volume Label */
        if (entry.name[0] == '.') continue;                      /* "." / ".." — sonst Endlosschleife */

        uint32_t kind_cluster = ((uint32_t)entry.first_cluster_high << 16) | entry.first_cluster_low;
        if (kind_cluster == 0) continue;   /* leere Datei, kein Cluster belegt */

        besitzer_setzen(ort_cluster, ort_slot, entry.file_size, (entry.attributes & 0x10) ? 1 : 0, entry.name);
        if (kind_cluster == 1 || kind_cluster >= gesamt_clusters + 2) {
            /* Startcluster im Eintrag ausserhalb des gueltigen Bereichs (auch Ende-Markierungen wie 0x0FFFFFFF gehoeren nicht
             * in einen Startcluster) - kette_durchlaufen() wuerde so einen Wert stillschweigend als "Kettenende" behandeln. */
            g_vorgaenger = 0; g_kette_gueltig = 0;
            problem_melden(SCANDISK_UNGUELTIGE_REFERENZ, kind_cluster, 0, "Eintrag zeigt auf ungueltigen Cluster ");
            continue;
        }
        if (entry.attributes & 0x10) {
            verzeichnis_durchlaufen(kind_cluster, tiefe + 1);
        } else {
            kette_durchlaufen(kind_cluster);
        }
    }
}

int scandisk_pruefen(struct scandisk_problem* out, int max_anzahl) {
    gesamt_clusters = fat32_total_clusters_lesen();
    if (gesamt_clusters == 0) return -1;

    besucht = (uint8_t*)kmalloc(gesamt_clusters + 2);
    if (!besucht) return -1;
    memset(besucht, 0, gesamt_clusters + 2);

    problem_liste = out;
    problem_anzahl = 0;
    problem_max = max_anzahl;
    g_zaehler0 = fat32_schreibzaehler();
    g_geaendert = 0;
    g_schritte = 0;

    /* 1. Verzeichnisbaum durchlaufen — markiert jeden erreichbaren
     * Cluster, meldet Querverweise/ungueltige Referenzen unterwegs. */
    besitzer_setzen(0, 0, 0, 1, 0);
    verzeichnis_durchlaufen(fat32_root_cluster_lesen(), 0);
    if (g_geaendert) { kfree(besucht); besucht = 0; return -2; }

    /* 2. Verlorene Ketten: in der FAT belegt, aber nie besucht.
     * Nur den JEWEILIGEN KETTENANFANG melden (ein Cluster, dessen
     * VORGAENGER entweder das Wurzelverzeichnis-Aequivalent "niemand"
     * ist — also: nicht selbst schon als Teil einer anderen
     * verlorenen Kette gezaehlt) — sonst wuerde eine 10-Cluster-lange
     * verlorene Kette als 10 einzelne Probleme erscheinen. */
    uint8_t* in_verlorener_kette_gezaehlt = (uint8_t*)kmalloc(gesamt_clusters + 2);
    if (!in_verlorener_kette_gezaehlt) { kfree(besucht); besucht = 0; return -1; }
    memset(in_verlorener_kette_gezaehlt, 0, gesamt_clusters + 2);

    for (uint32_t c = 2; c < gesamt_clusters + 2; c++) {
        if ((c & 0x3FFF) == 0) timer_lebenszeichen();
        if (pause_punkt(0x3F)) { kfree(in_verlorener_kette_gezaehlt); kfree(besucht); besucht = 0; return -2; }
        if (besucht[c]) continue;
        if (in_verlorener_kette_gezaehlt[c]) continue;

        uint32_t eintrag = fat32_next_cluster(c);
        if (eintrag == 0) continue;   /* wirklich frei, kein Problem */

        /* Kettenanfang gefunden — komplette Laenge zaehlen. */
        uint32_t laenge = 0;
        uint32_t lauf = c;
        uint32_t schritte = 0;
        while (lauf >= 2 && lauf < gesamt_clusters + 2 && !besucht[lauf]
              && !in_verlorener_kette_gezaehlt[lauf]) {
            if (++schritte > gesamt_clusters + 1) break;   /* Sicherheitsnetz */
            if (pause_punkt(0x3F)) { kfree(in_verlorener_kette_gezaehlt); kfree(besucht); besucht = 0; return -2; }
            in_verlorener_kette_gezaehlt[lauf] = 1;
            laenge++;
            lauf = fat32_next_cluster(lauf);
        }

        problem_melden(SCANDISK_VERLORENE_KETTE, c, laenge, "Verlorene Kette ab Cluster ");
    }

    /* 3. FAT-Kopien vergleichen. */
    uint32_t fat_abweichungen[SCANDISK_MAX_PROBLEME];
    int fat_anzahl = fat32_fat_kopien_vergleichen(fat_abweichungen, SCANDISK_MAX_PROBLEME);
    if (fat_anzahl > 0) {
        int zu_melden = fat_anzahl;
        if (zu_melden > SCANDISK_MAX_PROBLEME) zu_melden = SCANDISK_MAX_PROBLEME;
        for (int i = 0; i < zu_melden; i++) {
            problem_melden(SCANDISK_FAT_ABWEICHUNG, fat_abweichungen[i], 0,
                          "FAT-Kopien stimmen nicht ueberein bei Cluster ");
        }
    }

    kfree(in_verlorener_kette_gezaehlt);
    kfree(besucht);
    besucht = 0;
    if (fat32_schreibzaehler() != g_zaehler0) return -2;   /* auch zwischen dem letzten Zwischenhalt und jetzt kann geschrieben worden sein */
    /* (weiter wie vorher:) siehe scandisk_reparieren(): benutzt nur noch
                    * gesamt_clusters (bleibt gueltig), nicht mehr
                    * besucht selbst */

    return problem_anzahl;
}

/* Verzeichniseintrag einer Datei nach einer Kuerzung anpassen: Groesse (oder, wenn schon der erste Cluster
 * unbrauchbar war, Startcluster 0 und Groesse 0 = leere Datei). Prueft vorher, dass an dieser Stelle noch derselbe
 * Eintrag steht. */
static int eintrag_anpassen(const struct scandisk_problem* p, int leer, uint32_t neue_groesse) {
    if (p->eintrag_cluster < 2 || p->eintrag_slot < 0) return -1;
    uint8_t buf[4096];   /* ein Verzeichnis-Block (hoechstens 4 KB, auch bei grossen Clustern) */
    if (fat32_verzeichnisblock_lesen(p->eintrag_cluster, buf) != 0) return -1;
    if (p->eintrag_slot * 32 + 32 > (int)fat32_verzeichnisblock_bytes()) return -1;
    struct fat32_dir_entry* e = (struct fat32_dir_entry*)(buf + p->eintrag_slot * 32);
    char name[13]; name83_formatieren(e->name, name);
    for (int i = 0; i < 13; i++) { if (name[i] != p->dateiname[i]) return -1; if (!name[i]) break; }
    if (((e->attributes & 0x10) ? 1 : 0) != p->eintrag_ordner) return -1;
    if (leer) { e->first_cluster_high = 0; e->first_cluster_low = 0; e->file_size = 0; }
    else if (!p->eintrag_ordner && e->file_size > neue_groesse) e->file_size = neue_groesse;
    else return 0;   /* Groesse passt schon */
    return fat32_verzeichnisblock_schreiben(p->eintrag_cluster, buf);
}

/* QUERVERWEIS und UNGUELTIGE_REFERENZ: die Kette hinter dem letzten GUELTIGEN Cluster abschneiden (dessen FAT-Eintrag
 * wird zur Ende-Markierung). Bei einem Querverweis behaelt die ANDERE Kette den gemeinsamen Cluster - verkuerzt wird die,
 * die der Durchlauf als zweite fand. Danach die Groesse der Datei im Verzeichniseintrag angleichen.
 * Ist schon der erste Cluster der Kette das Problem, wird die Datei zur leeren Datei (nur bei Dateien moeglich; bei einem
 * Ordner oder unbekanntem Eintrag: -1, nichts wird veraendert). */
static int kette_kuerzen(const struct scandisk_problem* p) {
    if (p->vorgaenger >= 2) {
        if (fat32_set_cluster(p->vorgaenger, 0x0FFFFFFF) != 0) return -1;
        if (p->eintrag_cluster >= 2 && !p->eintrag_ordner) {
            uint32_t neu = p->kette_gueltig * fat32_bytes_pro_cluster_lesen();
            if (eintrag_anpassen(p, 0, neu) != 0) return -1;
        }
        return 0;
    }
    if (p->eintrag_cluster >= 2 && !p->eintrag_ordner) return eintrag_anpassen(p, 1, 0);
    return -1;
}

/* ───── exFAT (Nov 2026) ───── */
#ifndef SCANDISK_OHNE_EXFAT   /* Bootmanager: nur FAT32 (kein VFS, exFAT ohne Pruefcode) */
static uint32_t g_ex_stand;   /* exfat_schreibzaehler() nach der Pruefung bzw. nach der letzten eigenen Reparatur */
static int g_ex_gueltig;

static void ex_beschreiben(struct scandisk_problem* p) {
    const struct exfat_problem* e = &p->ex; int pos = 0; char* b = p->beschreibung; const int M = SCANDISK_BESCHREIBUNG_LAENGE;
    b[0] = 0;
    switch (e->typ) {
    case EXP_VERLOREN:
        if (e->cluster) { text_anhaengen(b, &pos, "Verlorene Cluster ab ", M); zahl_anhaengen(b, &pos, M, e->cluster); }
        else text_anhaengen(b, &pos, "Weitere verlorene Cluster", M);
        text_anhaengen(b, &pos, " (", M); zahl_anhaengen(b, &pos, M, e->anzahl); text_anhaengen(b, &pos, " Cluster)", M); return;
    case EXP_BELEGT_ALS_FREI:
        if (e->cluster) { text_anhaengen(b, &pos, "Benutzt, aber als frei markiert: ab ", M); zahl_anhaengen(b, &pos, M, e->cluster); }
        else text_anhaengen(b, &pos, "Weitere benutzte, als frei markierte", M);
        text_anhaengen(b, &pos, " (", M); zahl_anhaengen(b, &pos, M, e->anzahl); text_anhaengen(b, &pos, " Cluster)", M); return;
    case EXP_QUERVERWEIS:     text_anhaengen(b, &pos, "Querverweis bei Cluster ", M); zahl_anhaengen(b, &pos, M, e->cluster); text_anhaengen(b, &pos, ": ", M); break;
    case EXP_UNGUELTIG:       text_anhaengen(b, &pos, "Ungueltiger Cluster ", M); zahl_anhaengen(b, &pos, M, e->cluster); text_anhaengen(b, &pos, ": ", M); break;
    case EXP_KETTE_ZU_KURZ:   text_anhaengen(b, &pos, "Kette kuerzer als die Datei: ", M); break;
    case EXP_KETTE_ZU_LANG:   text_anhaengen(b, &pos, "Kette laenger als die Datei: ", M); break;
    case EXP_SATZ_PRUEFSUMME: text_anhaengen(b, &pos, "Pruefsumme des Eintrags falsch: ", M); break;
    case EXP_SATZ_KAPUTT:     text_anhaengen(b, &pos, "Beschaedigter Verzeichniseintrag Nr. ", M); zahl_anhaengen(b, &pos, M, e->index); return;
    case EXP_EINTRAG_VERWAIST:text_anhaengen(b, &pos, "Verwaister Verzeichniseintrag Nr. ", M); zahl_anhaengen(b, &pos, M, e->index); return;
    case EXP_GUELTIG_ZU_GROSS:text_anhaengen(b, &pos, "Gueltige Laenge > Dateilaenge: ", M); break;
    case EXP_BOOT_PRUEFSUMME: text_anhaengen(b, &pos, "Pruefsumme des Bootbereichs falsch", M); return;
    case EXP_BOOT_SICHERUNG:  text_anhaengen(b, &pos, "Sicherungskopie des Bootbereichs weicht ab", M); return;
    default:                  text_anhaengen(b, &pos, "Unbekanntes Problem", M); return;
    }
    text_anhaengen(b, &pos, e->name[0] ? e->name : "?", M);
}

static int ex_max, ex_n; static struct scandisk_problem* ex_out; static char ex_lw;
static void ex_melde(void* ctx, const struct exfat_problem* e) {
    (void)ctx;
    if (ex_n < ex_max) {
        struct scandisk_problem* p = &ex_out[ex_n];
        memset(p, 0, sizeof *p);
        p->typ = SCANDISK_EXFAT; p->cluster = e->cluster; p->laenge = e->anzahl; p->lw = ex_lw; p->ex = *e;
        ex_beschreiben(p);
    }
    ex_n++;
}
static void ex_pause(void) { if (scandisk_zwischenhalt) scandisk_zwischenhalt(); timer_lebenszeichen(); }

int scandisk_pruefen_exfat(char laufwerk, struct scandisk_problem* out, int max_anzahl) {
    struct exfat_vol* v = vfs_laufwerk_exfat(laufwerk);
    if (!v) return -1;
    ex_out = out; ex_max = max_anzahl; ex_n = 0; ex_lw = laufwerk; g_ex_gueltig = 0;
    int r = exfat_pruefen(v, ex_pause, ex_melde, 0);
    if (r < 0) return r;
    g_ex_stand = exfat_schreibzaehler(); g_ex_gueltig = 1;
    return ex_n;
}
static int exfat_reparieren_geprueft(const struct scandisk_problem* p) {
    struct exfat_vol* v = vfs_laufwerk_exfat(p->lw);
    if (!v || !g_ex_gueltig) return -1;
    /* Seit der Pruefung hat jemand anderes geschrieben: die Liste kann veraltet sein (z. B. ein "verlorener" Cluster
     * gehoert inzwischen einer neuen Datei). Nichts anfassen - erst neu pruefen. */
    if (exfat_schreibzaehler() != g_ex_stand) { g_ex_gueltig = 0; return -1; }
    int r = exfat_reparieren(v, &p->ex);
    g_ex_stand = exfat_schreibzaehler();
    return r;
}
#else
static int exfat_reparieren_geprueft(const struct scandisk_problem* p) { (void)p; return -1; }
#define exfat_problem_verlust(t) ((void)(t), 1)
#endif

int scandisk_problem_verlust(const struct scandisk_problem* p) {
    if (p->typ == SCANDISK_QUERVERWEIS) return 1;
    if (p->typ == SCANDISK_EXFAT) return exfat_problem_verlust(p->ex.typ);
    return 0;
}
const char* scandisk_art_name(const struct scandisk_problem* p) {
    switch (p->typ) {
    case SCANDISK_VERLORENE_KETTE: return "VERLOREN";
    case SCANDISK_QUERVERWEIS: return "QUERVERWEIS";
    case SCANDISK_UNGUELTIGE_REFERENZ: return "UNGUELTIG";
    case SCANDISK_FAT_ABWEICHUNG: return "FAT-ABW.";
    case SCANDISK_EXFAT:
        switch (p->ex.typ) {
        case EXP_VERLOREN: return "VERLOREN";
        case EXP_BELEGT_ALS_FREI: return "ALS FREI";
        case EXP_QUERVERWEIS: return "QUERVERWEIS";
        case EXP_UNGUELTIG: return "UNGUELTIG";
        case EXP_KETTE_ZU_KURZ: return "ZU KURZ";
        case EXP_KETTE_ZU_LANG: return "ZU LANG";
        case EXP_SATZ_PRUEFSUMME: return "PRUEFSUMME";
        case EXP_SATZ_KAPUTT: return "EINTRAG";
        case EXP_EINTRAG_VERWAIST: return "VERWAIST";
        case EXP_GUELTIG_ZU_GROSS: return "LAENGE";
        case EXP_BOOT_PRUEFSUMME: return "BOOT";
        case EXP_BOOT_SICHERUNG: return "BOOT-KOPIE";
        default: return "?";
        }
    default: return "?";
    }
}

int scandisk_reparieren(const struct scandisk_problem* problem) {
    switch (problem->typ) {
        case SCANDISK_VERLORENE_KETTE: {
            /* Die ganze Kette ab problem->cluster freigeben — sicher,
             * da nachweislich von nichts erreichbarem referenziert. */
            uint32_t cluster = problem->cluster;
            uint32_t schritte = 0;
            while (cluster >= 2 && cluster < 0x0FFFFFF8) {
                if (++schritte > gesamt_clusters + 1) return -1;
                uint32_t naechster = fat32_next_cluster(cluster);
                if (fat32_set_cluster(cluster, 0) != 0) return -1;
                cluster = naechster;
            }
            return 0;
        }

        case SCANDISK_UNGUELTIGE_REFERENZ:
        case SCANDISK_QUERVERWEIS:
            return kette_kuerzen(problem);

        case SCANDISK_EXFAT:
            return exfat_reparieren_geprueft(problem);

        case SCANDISK_FAT_ABWEICHUNG:
            /* fat32_set_cluster() schreibt ohnehin in ALLE Kopien
             * synchron (siehe fat32.c) — den aktuellen (aus Kopie 1
             * gelesenen) Wert einfach erneut "setzen" gleicht damit
             * automatisch alle Kopien wieder an. */
            return fat32_set_cluster(problem->cluster, fat32_next_cluster(problem->cluster));

        default:
            return -1;
    }
}
