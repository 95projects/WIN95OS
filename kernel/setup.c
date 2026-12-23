/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "paket.h"
#include "setup.h"
#include "installer.h"
#include "installer_copy.h"
#include "sprache.h"
#include "installer_boot.h"
#include "mkfs_fat32.h"
#include "exfat.h"
#include "gpt.h"
#include "vfs.h"
#include "widgets.h"
#include "wm.h"
#include "framebuffer.h"
#include "programme.h"
#include "string.h"
#include "serial.h"
#include "blockdev.h"

/* ═══════════════════════════════════════════
 * Installations-Assistent (Phase 9, Schritt 3) — siehe setup.h.
 * ═══════════════════════════════════════════ */

#define SETUP_W 440
#define SETUP_WIN_H 380

enum setup_schritt {
    SETUP_WILLKOMMEN,
    SETUP_DATENTRAEGER,
    SETUP_PARTITIONEN,    /* optional: Partitionen der Zielplatte loeschen/anlegen (auch fuer Windows/Linux) */
    SETUP_ART,
    SETUP_GROESSE,
    SETUP_METHODE,        /* Partitionierungsmethode: Standard (eine FAT32-Partition) oder EFI + exFAT, Expertenmodus */
    SETUP_ZUSAMMENFASSUNG,
    SETUP_INSTALLIEREN,   /* Schritt 8: laeuft synchron, mit Fortschritts-
                          * anzeige (Dateiname+Prozent), siehe
                          * setup_installation_ausfuehren() */
    SETUP_FERTIG,         /* echter Erfolg — vorher (Schritte 4-7 fehlten
                          * noch) stand hier nur ein "noch nicht
                          * umgesetzt"-Hinweis */
    SETUP_FEHLGESCHLAGEN  /* siehe setup_fehler_text */
};

static int setup_win_id = -1;
WM_ID_REG(setup_win_id)
static enum setup_schritt setup_schritt = SETUP_WILLKOMMEN;

static struct installer_uebersicht setup_platten;
static int setup_platten_geladen = 0;
static int setup_gewaehlte_platte = -1;      /* Index in setup_platten.platten */
static uint32_t setup_ziel_nativ(void) {
    if (setup_gewaehlte_platte < 0 || setup_gewaehlte_platte >= setup_platten.anzahl) return 512;
    return blockdev_nativ_sektor(setup_platten.platten[setup_gewaehlte_platte].ata_drive);
}
static int setup_ganze_platte = 1;           /* 1 = ganze Platte, 0 = freier Platz */
static int setup_loesch_frage = 0;           /* Schritt Art: Rueckfrage "ganze Platte loeschen?" offen */
static struct wg_textfeld setup_groesse_feld;
static uint64_t setup_max_frei_sektoren = 0; /* groesster freier Bereich der gewaehlten Platte */
static uint64_t setup_max_frei_start_lba = 0; /* dessen Start-LBA, siehe setup_groesster_freier_bereich() */
static const char* setup_meldung = "";

/* ─── Partitionierungsmethode ───
 * 0 = Standard: eine FAT32-Partition fuer alles (wie bisher; Dateien ueber 4 GB werden aufgeteilt).
 * 1 = EFI + exFAT: kleine EFI-Systempartition (FAT32, nur Startdateien, im System D:) und eine exFAT-Partition
 *     mit KERNEL.BIN, Programmen und Daten (C:). Loader/Bootmanager lesen exFAT selbst (boot/exfat_efi.h).
 * Expertenmodus: Groessen selbst festlegen (Standard: FAT32-Groesse; EFI + exFAT: beide Partitionen). */
/* FAT32 braucht mind. 65525 Cluster. Bei 512 Byte pro Sektor reichen 33 MB; Platten mit 4096 Byte pro Sektor ("4Kn")
 * haben Cluster ab 4 KB, dort sind es mind. 257 MB (Windows legt dort 260 MB an). */
static uint32_t setup_ziel_nativ(void);
#define SETUP_ESP_STANDARD_MB (setup_ziel_nativ() >= 4096 ? 260 : 100)
#define SETUP_ESP_MIN_MB (setup_ziel_nativ() >= 4096 ? 257 : 33)
#define SETUP_DATEN_MIN_MB 64
#define SETUP_FAT32_MAX_MB 2097151ULL   /* FAT32: 2^32 Sektoren zu 512 Byte = 2 TB */
static int setup_methode = 0;
static int setup_experte = 0;
static struct wg_textfeld setup_fat_feld, setup_esp_feld, setup_ex_feld;
static int setup_feld = 0;         /* aktives Feld im Expertenmodus: 0 = FAT32 bzw. EFI, 1 = exFAT */

/* ─── Schritt 8: echte Installation (Partitionieren/Formatieren/
 * Kopieren/Bootfaehig-Machen) — Zustand fuer die Fortschrittsanzeige
 * und ein eventuelles Fehlerbild. ─── */
static const char* setup_phase_text = "";
static const char* setup_fehler_text = "";
static char setup_fehler_puffer[96] = "";  /* fuer den einen dynamisch
                                            * zusammengesetzten Fehlertext
                                            * ("Fehler bei Datei: ...") —
                                            * alle anderen sind feste
                                            * Literale, siehe unten */
static struct installer_kopier_status setup_kopier_status;
static int setup_fallback_kopiert = 0;
static int setup_fallback_konflikt = 0;
static struct installer_pruefung setup_pruefung;   /* Ergebnis der Pruefung nach dem Kopieren */

/* ─── Kleine Text-Hilfsfunktionen (string.h hat kein sprintf/strcat) ─── */

static int text_anhaengen(char* ziel, int pos, int max, const char* quelle) {
    int i = 0;
    while (quelle[i] && pos < max - 1) { ziel[pos++] = quelle[i++]; }
    ziel[pos] = 0;
    return pos;
}

static void uint64_zu_text(uint64_t w, char* out) {
    char tmp[24]; int n = 0;
    if (w == 0) { out[0] = '0'; out[1] = 0; return; }
    while (w > 0 && n < 24) { tmp[n++] = (char)('0' + (int)(w % 10)); w /= 10; }
    int i = 0;
    while (n > 0) out[i++] = tmp[--n];
    out[i] = 0;
}

/* Sektoren (immer 512 Byte, siehe gpt.h) in einen kurzen "12 GB"/
 * "480 MB"-Text. Rundet ab — fuer eine Anzeige-Groessenordnung reicht
 * das, echte Byte-Genauigkeit braucht hier niemand. */
static void groesse_zu_text(uint64_t sektoren, char* out, int max) {
    uint64_t mb = (sektoren * 512ULL) / (1024ULL * 1024ULL);
    char zahl[24];
    int pos;
    if (mb >= 10240) {
        uint64_zu_text(mb / 1024, zahl);
        pos = text_anhaengen(out, 0, max, zahl);
        text_anhaengen(out, pos, max, " GB");
    } else if (mb >= 1024) {   /* Nov 2026: eine Nachkommastelle - "1 GB" fuer 1,5 GB oder 1,9 GB war irrefuehrend */
        uint64_t z = (mb * 10) / 1024;
        uint64_zu_text(z / 10, zahl);
        pos = text_anhaengen(out, 0, max, zahl);
        pos = text_anhaengen(out, pos, max, ".");
        uint64_zu_text(z % 10, zahl);
        pos = text_anhaengen(out, pos, max, zahl);
        text_anhaengen(out, pos, max, " GB");
    } else {
        uint64_zu_text(mb ? mb : 1, zahl);
        pos = text_anhaengen(out, 0, max, zahl);
        text_anhaengen(out, pos, max, " MB");
    }
}

/* Text -> Zahl, fuer das Groessen-Textfeld. Keine Dezimalstellen,
 * keine Vorzeichen -- fuer eine GB-Zahl reicht das. Nicht-Ziffern
 * brechen die Eingabe ab (Ergebnis bis dahin), leerer Text -> 0. */
/* Nutzbare Groesse (MB) des groessten freien Bereichs NACH Ausrichtung
 * des Starts auf 1 MiB (2048 Sektoren) - exakt wie bei der Installation. */
static uint64_t setup_max_frei_mb(void) {
    if (setup_max_frei_sektoren == 0) return 0;
    uint64_t start = (setup_max_frei_start_lba + 2047ULL) & ~2047ULL;
    uint64_t ende = setup_max_frei_start_lba + setup_max_frei_sektoren;  /* exklusiv */
    if (start >= ende) return 0;
    return (ende - start) / 2048ULL;
}

static uint64_t text_zu_uint64(const char* text);
static uint64_t setup_bedarf_mb(void);
static uint64_t setup_bedarf_gespeichert(void);   /* nur lesen, rechnet nie (Zeichnen darf keine Dateien durchsuchen) */
/* Fuer Win95OS verfuegbare MB: ganze Platte (nach 1-MB-Ausrichtung und GPT-Sicherung am Ende) bzw. die im Schritt
 * "Groesse" gewaehlte Menge im freien Bereich */
static uint64_t setup_gesamt_mb(void) {
    if (!setup_ganze_platte) return text_zu_uint64(setup_groesse_feld.text);
    const struct installer_platte* p = &setup_platten.platten[setup_gewaehlte_platte];
    if (p->sektoren < 2048 + 34 + 2048) return 0;
    return (p->sektoren - 2048 - 34) / 2048;
}

static uint64_t text_zu_uint64(const char* text) {
    uint64_t w = 0;
    for (int i = 0; text[i]; i++) {
        if (text[i] < '0' || text[i] > '9') break;
        w = w * 10 + (uint64_t)(text[i] - '0');
    }
    return w;
}

/* out_start_lba (darf NULL sein): Start-LBA des groessten freien
 * Bereichs — Schritt 8 braucht das, um die neue Partition dort platzieren
 * zu koennen (Schritt 3 kannte bisher nur die Groesse fuer die Anzeige). */
static uint64_t setup_groesster_freier_bereich(const struct installer_platte* p,
                                               uint64_t* out_start_lba) {
    if (!p->gpt.gueltig) return 0;
    uint64_t max_sekt = 0;
    uint64_t max_start = 0;
    for (int i = 0; i < p->gpt.anzahl_freie_bereiche; i++) {
        uint64_t sekt = p->gpt.freie_bereiche[i].end_lba - p->gpt.freie_bereiche[i].start_lba + 1;
        if (sekt > max_sekt) { max_sekt = sekt; max_start = p->gpt.freie_bereiche[i].start_lba; }
    }
    if (out_start_lba) *out_start_lba = max_start;
    return max_sekt;
}

/* ─── Schritt "Partitionen verwalten" ───
 * Zeigt die GPT-Partitionen und freien Bereiche der gewaehlten Platte. Loeschen und Anlegen werden SOFORT auf den
 * Datentraeger geschrieben (mit Rueckfrage beim Loeschen) - der Schritt ist ein Werkzeug, nicht Teil der Installation.
 * Angelegte Partitionen fuer Windows/Linux bleiben unformatiert: NTFS/ext4 legt deren eigene Installation an.
 * Platten ohne GPT: auf Wunsch eine leere GPT-Tabelle anlegen (mit Rueckfrage, die bisherige Tabelle geht verloren). */
#define SP_ZEILEN_MAX 16
#define SP_SICHTBAR 8
#define SP_ZEILE_H 18
#define SP_LISTE_Y 46
struct sp_zeile { int frei; int idx; uint64_t start, ende; };
static struct sp_zeile sp_zeilen[SP_ZEILEN_MAX];
static int sp_anzahl = 0;
static int sp_wahl = -1;          /* Zeile in sp_zeilen, -1 = keine */
static int sp_modus = 0;          /* 0 Liste, 1 Loeschen bestaetigen, 2 Anlegen, 3 leere GPT bestaetigen */
static int sp_typ = 0;            /* 0 Windows (Basisdaten), 1 Linux, 2 Linux-Swap */
static struct wg_textfeld sp_groesse_feld;
static const char* sp_meldung = "";
static const char* sp_meldung2 = "";   /* zweite Zeile: Grund aus gpt.c (eigene Uebersetzung) */

static void sp_zeilen_bauen(const struct installer_platte* p) {
    sp_anzahl = 0;
    if (!p->gpt.gueltig) return;
    for (int i = 0; i < p->gpt.anzahl_partitionen && sp_anzahl < SP_ZEILEN_MAX; i++) {
        struct sp_zeile* z = &sp_zeilen[sp_anzahl++];
        z->frei = 0; z->idx = i; z->start = p->gpt.partitionen[i].start_lba; z->ende = p->gpt.partitionen[i].end_lba;
    }
    for (int i = 0; i < p->gpt.anzahl_freie_bereiche && sp_anzahl < SP_ZEILEN_MAX; i++) {
        uint64_t s = p->gpt.freie_bereiche[i].start_lba, e = p->gpt.freie_bereiche[i].end_lba;
        if (e < s || e - s + 1 < 2048) continue;   /* unter 1 MB: nur Ausrichtungsluecken */
        struct sp_zeile* z = &sp_zeilen[sp_anzahl++];
        z->frei = 1; z->idx = i; z->start = s; z->ende = e;
    }
    for (int a = 1; a < sp_anzahl; a++) {   /* nach Lage auf der Platte */
        struct sp_zeile k = sp_zeilen[a]; int b = a - 1;
        while (b >= 0 && sp_zeilen[b].start > k.start) { sp_zeilen[b + 1] = sp_zeilen[b]; b--; }
        sp_zeilen[b + 1] = k;
    }
}
static const char* sp_typname(enum gpt_partitionstyp t) {
    switch (t) {
    case GPT_TYP_ESP: return "EFI-System";
    case GPT_TYP_MS_BASIC_DATA: return "Basisdaten";   /* Windows, FAT32, exFAT - laengerer Name passt nicht in die Spalte */
    case GPT_TYP_MS_RESERVIERT: return "Microsoft reserviert";
    case GPT_TYP_WINDOWS_WIEDERHERSTELLUNG: return "Windows-Wiederherst.";
    case GPT_TYP_LINUX: return "Linux";
    case GPT_TYP_LINUX_SWAP: return "Linux-Swap";
    default: return "Unbekannter Typ";
    }
}
static char sp_buchstabe(const struct installer_platte* p, uint64_t start) {   /* als Laufwerk eingehaengt? */
    for (char b = 'C'; b <= 'Z'; b++)
        if (vfs_laufwerk_gemountet(b) && vfs_laufwerk_ata_drive(b) == p->ata_drive && (uint64_t)vfs_laufwerk_partition_lba(b) == start) return b;
    return 0;
}
static void sp_neu_lesen(struct installer_platte* p) {
    gpt_lesen(p->ata_drive, &p->gpt);
    sp_zeilen_bauen(p);
    sp_wahl = -1;
}
static void sp_fehler_setzen(const char* vor, const char* f) { sp_meldung = vor; sp_meldung2 = f ? f : ""; }
static uint64_t sp_frei_mb(const struct sp_zeile* z) {   /* nutzbar nach Ausrichtung auf 1 MB */
    uint64_t s = (z->start + 2047ULL) & ~2047ULL;
    return s > z->ende ? 0 : (z->ende - s + 1) / 2048ULL;
}

static void setup_schliessen(void) {
    if (setup_win_id >= 0) {
        wm_destroy_window(setup_win_id);
        setup_win_id = -1;
        wm_modal_aufheben();
    }
    /* Egal ob abgebrochen, erfolgreich installiert oder fehlgeschlagen —
     * das LAUFENDE Live-System selbst (C:, von dem gerade gebootet
     * wurde) hat weder Schritt 3 noch die echte Installation (Schritt 8)
     * je angefasst — geschrieben wird ausschliesslich auf die vom
     * Nutzer gewaehlte ZIEL-Platte, nie auf die Boot-Platte (siehe
     * installer.h: ist_bootmedium wird nie als Ziel angeboten). Es gibt
     * hier also weiterhin keine SYSTEM.DAT auf C:, und es geht genau
     * wie beim "Live-System ausprobieren"-Weg in der Startauswahl mit
     * der Ersteinrichtung weiter — ein erfolgreich installiertes System
     * sieht der Nutzer erst nach einem manuellen Neustart (siehe
     * SETUP_FERTIG-Hinweis). */
    programm_live_weiter();
}

/* ─── Zeichnen ─── */

static void setup_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    (void)id;
    fb_fill_rect(x, y, w, h, WG_HINTERGRUND);

    uint32_t knopf_y = y + h - 12 - WG_KNOPF_H;
    uint32_t weiter_x = x + w - 12 - 130;

    switch (setup_schritt) {
    case SETUP_WILLKOMMEN:
        wg_text(x + 12, y + 8, "Willkommen bei Win95OS Setup", 0);
        wg_text(x + 12, y + 30, "Dieser Assistent installiert Win95OS auf", 1);
        wg_text(x + 12, y + 44, "Ihrem Computer.", 1);
        wg_text(x + 12, y + 66, "Version 1.0", 1);
        wg_knopf(x + 12, knopf_y, 90, WG_KNOPF_H, "Abbrechen", 0, 1);
        wg_knopf(weiter_x, knopf_y, 130, WG_KNOPF_H, "Weiter", 0, 1);
        break;

    case SETUP_DATENTRAEGER: {
        wg_text(x + 12, y + 8, "Datentraeger waehlen", 0);
        uint32_t zy = y + 32;
        for (int i = 0; i < setup_platten.anzahl; i++) {
            struct installer_platte* p = &setup_platten.platten[i];
            char zeile[64];
            char groesse[16];
            groesse_zu_text(p->sektoren, groesse, sizeof(groesse));
            int pos = text_anhaengen(zeile, 0, sizeof(zeile), p->name);
            pos = text_anhaengen(zeile, pos, sizeof(zeile), " - ");
            pos = text_anhaengen(zeile, pos, sizeof(zeile), groesse);
            if (p->ist_bootmedium) {
                text_anhaengen(zeile, pos, sizeof(zeile), " (Installationsmedium)");
            }
            wg_punkt(x + 16, zy, zeile, i == setup_gewaehlte_platte, !p->ist_bootmedium);
            zy += 22;
        }
        if (setup_platten.anzahl == 0) {
            wg_text(x + 16, zy, "Keine Datentraeger gefunden.", 1);
        }
        if (setup_meldung[0]) wg_text(x + 12, y + h - 44, setup_meldung, 0);
        wg_knopf(x + 12, knopf_y, 90, WG_KNOPF_H, "Zurueck", 0, 1);
        wg_knopf(weiter_x, knopf_y, 130, WG_KNOPF_H, "Weiter", 0, 1);
        break;
    }

    case SETUP_PARTITIONEN: {
        struct installer_platte* p = &setup_platten.platten[setup_gewaehlte_platte];
        wg_text(x + 12, y + 8, "Partitionen verwalten (optional)", 0);
        if (!p->gpt.gueltig) {
            wg_text(x + 12, y + 30, "Dieser Datentraeger hat keine GPT-Partitionstabelle", 1);
            wg_text(x + 12, y + 43, "(leer oder MBR). Win95OS kann darauf nur die ganze", 1);
            wg_text(x + 12, y + 56, "Platte verwenden oder eine leere GPT-Tabelle anlegen.", 1);
            if (sp_modus == 3) {
                wg_text(x + 12, y + 84, "Leere GPT-Tabelle anlegen? Alle vorhandenen", 0);
                wg_text(x + 12, y + 97, "Partitionen auf dieser Platte gehen verloren.", 0);
                wg_knopf(x + 12, y + 118, 130, WG_KNOPF_H, "Ja, anlegen", 0, 1);
                wg_knopf(x + 150, y + 118, 110, WG_KNOPF_H, "Abbrechen", 0, 1);
            } else {
                wg_knopf(x + 12, y + 84, 200, WG_KNOPF_H, "Leere GPT-Tabelle anlegen", 0, 1);
            }
        } else {
            wg_text(x + 12, y + 26, "Aenderungen werden sofort auf den Datentraeger geschrieben.", 1);
            for (int i = 0; i < sp_anzahl && i < SP_SICHTBAR; i++) {
                const struct sp_zeile* z = &sp_zeilen[i];
                int32_t zy = (int32_t)y + SP_LISTE_Y + i * SP_ZEILE_H;
                wg_punkt(x + 16, zy, "", i == sp_wahl, 1);
                char gr[16]; groesse_zu_text(z->ende - z->start + 1, gr, sizeof(gr));
                if (z->frei) {
                    wg_text(x + 36, zy, "Freier Bereich", 1);
                } else {
                    const struct gpt_partition* gp = &p->gpt.partitionen[z->idx];
                    char nr[8]; uint64_zu_text((uint64_t)z->idx + 1, nr);
                    wg_text(x + 36, zy, nr, 0);
                    wg_text(x + 56, zy, sp_typname(gp->typ), 0);
                    char lw = sp_buchstabe(p, z->start);
                    /* Name hoechstens 12 Zeichen, sonst lief er ueber den Fensterrand ("Linux files") */
                    if (lw) { char t[4] = { lw, ':', 0, 0 }; wg_text(x + 312, zy, t, 1); }
                    else if (gp->name[0]) { char nm[16]; int k = 0; for (; gp->name[k] && k < 12; k++) nm[k] = gp->name[k]; if (gp->name[k]) nm[11] = '~'; nm[k] = 0; wg_text(x + 312, zy, nm, 1); }
                }
                wg_text(x + 232, zy, gr, 0);
            }
            if (sp_anzahl > SP_SICHTBAR) wg_text(x + 36, y + SP_LISTE_Y + SP_SICHTBAR * SP_ZEILE_H, "(weitere Eintraege nicht angezeigt)", 1);
            int32_t ay = (int32_t)y + SP_LISTE_Y + SP_SICHTBAR * SP_ZEILE_H + 16;
            int gew_part = sp_wahl >= 0 && !sp_zeilen[sp_wahl].frei, gew_frei = sp_wahl >= 0 && sp_zeilen[sp_wahl].frei;
            if (sp_modus == 1) {
                wg_text(x + 12, ay, "Ausgewaehlte Partition loeschen? Alle Daten", 0);
                wg_text(x + 12, ay + 13, "darauf gehen verloren.", 0);
                wg_knopf(x + 12, ay + 32, 130, WG_KNOPF_H, "Ja, loeschen", 0, 1);
                wg_knopf(x + 150, ay + 32, 110, WG_KNOPF_H, "Abbrechen", 0, 1);
            } else if (sp_modus == 2) {
                wg_text(x + 12, ay, "Neue Partition (wird nicht formatiert):", 0);
                wg_punkt(x + 16, ay + 18, "Windows", sp_typ == 0, 1);
                wg_punkt(x + 130, ay + 18, "Linux", sp_typ == 1, 1);
                wg_punkt(x + 230, ay + 18, "Linux-Swap", sp_typ == 2, 1);
                wg_text(x + 12, ay + 44, "Groesse in MB:", 0);
                wg_textfeld_zeichnen(&sp_groesse_feld, x + 150, ay + 40, 100);
                wg_knopf(x + 12, ay + 66, 130, WG_KNOPF_H, "Anlegen", 0, 1);
                wg_knopf(x + 150, ay + 66, 110, WG_KNOPF_H, "Abbrechen", 0, 1);
            } else {
                wg_knopf(x + 12, ay, 130, WG_KNOPF_H, "Loeschen", 0, gew_part);
                wg_knopf(x + 150, ay, 130, WG_KNOPF_H, "Anlegen...", 0, gew_frei);
            }
        }
        if (sp_meldung[0]) wg_text(x + 12, knopf_y - (sp_meldung2[0] ? 34 : 20), sp_meldung, 0);
        if (sp_meldung2[0]) wg_text(x + 12, knopf_y - 20, sp_meldung2, 1);
        wg_knopf(x + 12, knopf_y, 90, WG_KNOPF_H, "Zurueck", 0, 1);
        wg_knopf(weiter_x, knopf_y, 130, WG_KNOPF_H, "Weiter", 0, 1);
        break;
    }

    case SETUP_ART: {
        struct installer_platte* p = &setup_platten.platten[setup_gewaehlte_platte];
        if (setup_loesch_frage) {
            /* Dez 2026: Rueckfrage bei "Ganze Platte" - alles auf der Platte geht verloren; danach geht es normal weiter */
            wg_text(x + 12, y + 8, "Wirklich die ganze Platte loeschen?", 0);
            char zeile[64];
            int pos = text_anhaengen(zeile, 0, sizeof(zeile), p->name);
            pos = text_anhaengen(zeile, pos, sizeof(zeile), " (");
            char gr[16]; groesse_zu_text(p->sektoren, gr, sizeof(gr));
            pos = text_anhaengen(zeile, pos, sizeof(zeile), gr);
            text_anhaengen(zeile, pos, sizeof(zeile), ")");
            wg_text(x + 12, y + 40, zeile, 1);
            wg_text(x + 12, y + 66, "Alle Partitionen und Daten auf dieser", 1);
            wg_text(x + 12, y + 79, "Platte werden geloescht. Das laesst sich", 1);
            wg_text(x + 12, y + 92, "nicht rueckgaengig machen.", 1);
            wg_knopf(x + 12, knopf_y, 90, WG_KNOPF_H, "Abbrechen", 0, 1);
            wg_knopf(weiter_x, knopf_y, 130, WG_KNOPF_H, "Ja, loeschen", 0, 1);
            break;
        }
        wg_text(x + 12, y + 8, "Art der Installation waehlen", 0);
        wg_punkt(x + 16, y + 34, "Ganze Platte verwenden", setup_ganze_platte, 1);
        wg_text(x + 40, y + 52, "Vorhandene Daten auf dieser Platte gehen", 1);
        wg_text(x + 40, y + 65, "dabei verloren.", 1);

        if (setup_max_frei_sektoren > 0) {
            wg_punkt(x + 16, y + 90, "Freien Speicherplatz nutzen", !setup_ganze_platte, 1);
            char freitext[48];
            int pos = text_anhaengen(freitext, 0, sizeof(freitext), "Verfuegbar: ");
            char gr[16]; groesse_zu_text(setup_max_frei_sektoren, gr, sizeof(gr));
            pos = text_anhaengen(freitext, pos, sizeof(freitext), gr);
            (void)pos;
            wg_text(x + 40, y + 108, freitext, 1);
        } else {
            wg_gruppe(x + 12, y + 90, w - 24, 130, "Kein freier Speicherplatz");
            /* Jede Zeile ein ganzer Satz: tr() uebersetzt zeilenweise, ueber Zeilen laufende Saetze werden falsch */
            wg_text(x + 22, y + 108, "Auf diesem Datentraeger ist kein Platz frei.", 1);
            wg_text(x + 22, y + 121, "Win95OS verkleinert keine Partitionen.", 1);
            wg_text(x + 22, y + 141, "Windows: Datentraegerverwaltung oeffnen,", 1);
            wg_text(x + 22, y + 154, "Laufwerk rechts anklicken, Volume verkleinern.", 1);
            wg_text(x + 22, y + 167, "Linux: z. B. mit GParted verkleinern.", 1);
            wg_text(x + 22, y + 187, "Danach den Installer neu starten.", 1);
        }
        (void)p;
        wg_knopf(x + 12, knopf_y, 90, WG_KNOPF_H, "Zurueck", 0, 1);
        wg_knopf(weiter_x, knopf_y, 130, WG_KNOPF_H, "Weiter", 0, 1);
        break;
    }

    case SETUP_GROESSE: {
        wg_text(x + 12, y + 8, "Groesse festlegen", 0);
        char hinweis[48];
        int pos = text_anhaengen(hinweis, 0, sizeof(hinweis), "Verfuegbar: ");
        char gr[16]; groesse_zu_text(setup_max_frei_sektoren, gr, sizeof(gr));
        pos = text_anhaengen(hinweis, pos, sizeof(hinweis), gr);
        (void)pos;
        wg_text(x + 12, y + 30, hinweis, 1);
        {   /* Echte Untergrenze: der berechnete Platzbedarf (mit Linux-Dateien mehr als 1 GB), mindestens 64 MB */
            char mt[80]; char z[24]; uint64_t bed = setup_bedarf_gespeichert(); if (bed < 64) bed = 64;
            int mp = text_anhaengen(mt, 0, sizeof mt, tr("Groesse fuer Win95OS in MB (min. "));
            uint64_zu_text(bed, z); mp = text_anhaengen(mt, mp, sizeof mt, z);
            text_anhaengen(mt, mp, sizeof mt, "):");
            wg_text(x + 12, y + 52, mt, 0);
        }
        wg_textfeld_zeichnen(&setup_groesse_feld, x + 12, y + 72, 100);
        if (setup_meldung[0]) wg_text(x + 12, y + 100, setup_meldung, 0);
        wg_knopf(x + 12, knopf_y, 90, WG_KNOPF_H, "Zurueck", 0, 1);
        wg_knopf(weiter_x, knopf_y, 130, WG_KNOPF_H, "Weiter", 0, 1);
        break;
    }

    case SETUP_METHODE: {
        wg_text(x + 12, y + 8, "Partitionierungsmethode", 0);
        wg_punkt(x + 16, y + 32, "Standard: eine FAT32-Partition", setup_methode == 0, 1);
        wg_text(x + 40, y + 50, "Startdateien, System und Daten zusammen.", 1);
        wg_text(x + 40, y + 63, "Dateien ueber 4 GB werden aufgeteilt.", 1);
        wg_punkt(x + 16, y + 86, "EFI-Partition + exFAT-Partition", setup_methode == 1, 1);
        wg_text(x + 40, y + 104, "Startdateien auf kleiner EFI-Partition (D:),", 1);
        wg_text(x + 40, y + 117, "System und Daten auf exFAT (C:).", 1);
        wg_text(x + 40, y + 130, "Dateien ueber 4 GB ohne Aufteilen.", 1);
        wg_haekchen(x + 16, y + 154, "Expertenmodus (Groessen selbst festlegen)", setup_experte, 1);
        if (setup_experte) {
            if (setup_methode == 0) {
                wg_text(x + 16, y + 182, "FAT32-Partition in MB:", 0);
                setup_fat_feld.aktiv = 1;
                wg_textfeld_zeichnen(&setup_fat_feld, x + 312, y + 178, 96);
            } else {
                wg_text(x + 16, y + 182, setup_ziel_nativ() >= 4096 ? "EFI-Partition in MB (Standard: 260):" : "EFI-Partition in MB (Standard: 100):", 0);
                setup_esp_feld.aktiv = setup_feld == 0; setup_ex_feld.aktiv = setup_feld == 1;
                wg_textfeld_zeichnen(&setup_esp_feld, x + 312, y + 178, 96);
                wg_text(x + 16, y + 208, "exFAT-Partition in MB:", 0);
                wg_textfeld_zeichnen(&setup_ex_feld, x + 312, y + 204, 96);
            }
        }
        {
            char vt[48]; char zahl[24]; uint64_zu_text(setup_gesamt_mb(), zahl);
            int pos = text_anhaengen(vt, 0, sizeof(vt), "Verfuegbar: ");
            pos = text_anhaengen(vt, pos, sizeof(vt), zahl);
            text_anhaengen(vt, pos, sizeof(vt), " MB");
            wg_text(x + 16, y + 234, vt, 1);
            if (setup_methode == 0 && setup_gesamt_mb() > SETUP_FAT32_MAX_MB)
                wg_text(x + 16, y + 248, "FAT32 nutzt davon hoechstens 2 TB, der Rest bleibt frei.", 1);
        }
        if (setup_meldung[0]) wg_text(x + 12, knopf_y - 20, setup_meldung, 0);
        wg_knopf(x + 12, knopf_y, 90, WG_KNOPF_H, "Zurueck", 0, 1);
        wg_knopf(weiter_x, knopf_y, 130, WG_KNOPF_H, "Weiter", 0, 1);
        break;
    }

    case SETUP_ZUSAMMENFASSUNG: {
        struct installer_platte* p = &setup_platten.platten[setup_gewaehlte_platte];
        wg_text(x + 12, y + 8, "Zusammenfassung", 0);

        char zeile[64];
        int pos = text_anhaengen(zeile, 0, sizeof(zeile), "Ziel: ");
        pos = text_anhaengen(zeile, pos, sizeof(zeile), p->name);
        pos = text_anhaengen(zeile, pos, sizeof(zeile), " (");
        char gr[16]; groesse_zu_text(p->sektoren, gr, sizeof(gr));
        pos = text_anhaengen(zeile, pos, sizeof(zeile), gr);
        text_anhaengen(zeile, pos, sizeof(zeile), ")");
        wg_text(x + 12, y + 32, zeile, 1);

        wg_text(x + 12, y + 54, "Folgende Aenderungen wuerden vorgenommen:", 0);
        if (setup_ganze_platte) {
            wg_text(x + 22, y + 74, "- Die gesamte Platte wird neu partitioniert", 1);
            wg_text(x + 22, y + 87, "  und formatiert (alle vorhandenen Daten", 1);
            wg_text(x + 22, y + 100, "  gehen verloren).", 1);
        } else {
            char groesse_zeile[48];
            pos = text_anhaengen(groesse_zeile, 0, sizeof(groesse_zeile), "- Neue Partition im freien Bereich, ");
            char gtxt[16]; uint64_zu_text(text_zu_uint64(setup_groesse_feld.text), gtxt);
            pos = text_anhaengen(groesse_zeile, pos, sizeof(groesse_zeile), gtxt);
            text_anhaengen(groesse_zeile, pos, sizeof(groesse_zeile), " MB");
            wg_text(x + 22, y + 74, groesse_zeile, 1);
            wg_text(x + 22, y + 87, "- Vorhandene Partitionen bleiben unveraendert", 1);
        }
        {
            char mz[64]; char a[24], b[24]; int pos;
            if (setup_methode == 0) {
                uint64_zu_text(setup_experte ? text_zu_uint64(setup_fat_feld.text) : (setup_gesamt_mb() > SETUP_FAT32_MAX_MB ? SETUP_FAT32_MAX_MB : setup_gesamt_mb()), a);
                pos = text_anhaengen(mz, 0, sizeof(mz), "- Eine FAT32-Partition, ");
                pos = text_anhaengen(mz, pos, sizeof(mz), a);
                text_anhaengen(mz, pos, sizeof(mz), " MB");
                wg_text(x + 22, y + 113, mz, 1);
            } else {
                uint64_zu_text(text_zu_uint64(setup_esp_feld.text), a);
                uint64_zu_text(text_zu_uint64(setup_ex_feld.text), b);
                pos = text_anhaengen(mz, 0, sizeof(mz), "- EFI-Partition ");
                pos = text_anhaengen(mz, pos, sizeof(mz), a);
                pos = text_anhaengen(mz, pos, sizeof(mz), " MB, exFAT ");
                pos = text_anhaengen(mz, pos, sizeof(mz), b);
                text_anhaengen(mz, pos, sizeof(mz), " MB");
                wg_text(x + 22, y + 113, mz, 1);
            }
        }
        wg_text(x + 12, y + 140, "Ab hier koennte der Vorgang nicht mehr", 1);
        wg_text(x + 12, y + 153, "rueckgaengig gemacht werden.", 1);

        wg_knopf(x + 12, knopf_y, 90, WG_KNOPF_H, "Zurueck", 0, 1);
        wg_knopf(weiter_x, knopf_y, 130, WG_KNOPF_H, "Jetzt installieren", 0, 1);
        break;
    }

    case SETUP_INSTALLIEREN: {
        wg_text(x + 12, y + 8, "Installation laeuft...", 0);
        wg_text(x + 12, y + 32, setup_phase_text, 1);
        if (setup_kopier_status.bytes_gesamt > 0) {
            /* Nur der Dateiname (nach dem letzten '\'), nicht der volle
             * Pfad — der ist auf der schmalen Fensterbreite schnell
             * abgeschnitten und der Pfad selbst ist fuer den Nutzer
             * ohnehin uninteressant, "welche Datei gerade dran ist"
             * reicht laut Plan-Abschnitt 8. */
            const char* voll = setup_kopier_status.datei;
            const char* kurz = voll;
            for (const char* q = voll; *q; q++) if (*q == '\\') kurz = q + 1;
            wg_text(x + 12, y + 54, kurz, 1);

            uint64_t prozent = (setup_kopier_status.bytes_kopiert * 100ULL) /
                               (setup_kopier_status.bytes_gesamt ? setup_kopier_status.bytes_gesamt : 1ULL);
            char ptext[8];
            uint64_zu_text(prozent, ptext);
            char zeile[16];
            int pos = text_anhaengen(zeile, 0, sizeof(zeile), ptext);
            text_anhaengen(zeile, pos, sizeof(zeile), "%");
            wg_text(x + 12, y + 74, zeile, 1);
        }
        wg_text(x + 12, y + h - 30, "Bitte warten - nicht ausschalten.", 1);
        break;
    }

    case SETUP_FERTIG:
        wg_text(x + 12, y + 8, "Installation abgeschlossen", 0);
        wg_text(x + 12, y + 32, setup_pruefung.abweichung ? "Win95OS wurde installiert (mit Warnung)." : "Win95OS wurde erfolgreich installiert.", 1);
        wg_text(x + 12, y + 52, "Bitte neu starten, um von der neuen", 1);
        wg_text(x + 12, y + 65, "Installation zu booten.", 1);
        if (setup_fallback_konflikt) {
            wg_text(x + 12, y + 87, "Hinweis: EFI\\BOOT\\BOOTX64.EFI existierte", 1);
            wg_text(x + 12, y + 100, "auf dem Ziel bereits (z.B. Windows) und", 1);
            wg_text(x + 12, y + 113, "wurde NICHT ueberschrieben.", 1);
        } else if (setup_fallback_kopiert) {
            wg_text(x + 12, y + 87, "Der Firmware-Standardpfad wurde zusaetzlich", 1);
            wg_text(x + 12, y + 100, "belegt (Ruecksicherung fuer den Boot-Eintrag).", 1);
        }
        if (setup_pruefung.abweichung) {
            wg_text(x + 12, y + 130, "Pruefsumme stimmt nicht:", 0);
            wg_text(x + 12, y + 145, setup_pruefung.datei, 1);
            wg_text(x + 12, y + 158, "passt nach dem Kopieren nicht zu ihrer", 1);
            wg_text(x + 12, y + 171, "Pruefsumme (Schreibfehler oder defektes", 1);
            wg_text(x + 12, y + 184, "Medium moeglich). Der Start kann misslingen.", 1);
            wg_text(x + 12, y + 197, "Beim Start fragt das System nach.", 1);
        } else if (setup_pruefung.geprueft > 0) {
            wg_text(x + 12, y + 130, "Kernel und Startprogramm wurden nach dem", 1);
            wg_text(x + 12, y + 143, "Kopieren geprueft: in Ordnung.", 1);
        }
        wg_knopf(weiter_x, knopf_y, 130, WG_KNOPF_H, "Schliessen", 0, 1);
        break;

    case SETUP_FEHLGESCHLAGEN:
        wg_text(x + 12, y + 8, "Installation fehlgeschlagen", 0);
        wg_text(x + 12, y + 32, setup_fehler_text, 1);
        wg_text(x + 12, y + 60, "Es wurde soweit installiert, wie es kam -", 1);
        wg_text(x + 12, y + 73, "bereits kopierte Dateien bleiben auf dem", 1);
        wg_text(x + 12, y + 86, "Ziel liegen. Ein erneuter Versuch ueberschreibt", 1);
        wg_text(x + 12, y + 99, "sie einfach wieder.", 1);
        wg_knopf(weiter_x, knopf_y, 130, WG_KNOPF_H, "Schliessen", 0, 1);
        break;
    }
}

/* ─── Schritt 8: die eigentliche Installation ─── */

/* Zeichnet das Fenster JETZT, synchron — nicht erst beim naechsten
 * Hauptschleifen-Durchlauf. Die ganze Installation laeuft in einem
 * einzigen Aufruf (setup_installation_ausfuehren(), von einem
 * Knopfdruck aus), es gibt kein Multitasking im WM selbst — ohne
 * diesen direkten Aufruf wuerde das Fenster erst nach Abschluss der
 * gesamten Arbeit neu gezeichnet, die Fortschrittsanzeige aus
 * PHASE9_PLAN.md Abschnitt 8 waere unsichtbar. wm_update() ist exakt
 * das, was die Hauptschleife bei einem "dirty"-Frame auch aufruft
 * (siehe kernel.c); fb_present() zeigt es dann wirklich an (Doppel-
 * pufferung, siehe framebuffer.c). Bewusst OHNE cursor_hide()/
 * cursor_draw() wie in der Hauptschleife — der Mauszeiger bleibt
 * waehrend der Installation einfach unsichtbar/stehen, kosmetisch
 * unschoen, aber harmlos, und einfacher als die Cursor-Kompositing-
 * Logik hier zu duplizieren. */
static void setup_jetzt_zeichnen(void) {
    wm_mark_dirty();   /* Dez 2026: ohne das blieb waehrend des Kopierens "Partitionierung..." stehen (kein Dateiname/Prozent) */
    wm_update();
    fb_present();
}

static void setup_kopier_fortschritt(const struct installer_kopier_status* status) {
    static int zaehler = 0;
    static char letzte_datei[VFS_MAX_PATH] = "";

    setup_kopier_status = *status;

    /* Nicht bei JEDEM 16-KB-Block neu zeichnen (das waere bei
     * KERNEL.BIN allein schon ueber 200 volle Fensterzeichnungen) —
     * nur wenn sich der Dateiname aendert oder alle paar Bloecke, das
     * reicht fuer eine fluessig wirkende Prozentanzeige. Dieselbe
     * "nicht pro kleiner Einheit, sondern gebuendelt"-Lektion wie schon
     * bei der 16-KB-Blockgroesse selbst (installer_copy.c) und beim
     * FSInfo-Update (fat32.c, Schritt 7). */
    int datei_gewechselt = strcmp(letzte_datei, status->datei) != 0;
    if (datei_gewechselt) {
        int i = 0;
        while (status->datei[i] && i < (int)sizeof(letzte_datei) - 1) {
            letzte_datei[i] = status->datei[i]; i++;
        }
        letzte_datei[i] = 0;
    }
    zaehler++;
    if (datei_gewechselt || (zaehler % 8) == 0) {
        setup_jetzt_zeichnen();
    }
}

/* Fuehrt die komplette Installation synchron aus: Partitionieren
 * (gpt_schreiben(), Schritt 5) -> Formatieren (mkfs_fat32_formatieren(),
 * Schritt 4) -> Dateien kopieren (installer_copy.h, Schritt 6) ->
 * bootfaehig machen (installer_boot.h, Schritt 7). Setzt am Ende
 * setup_schritt auf SETUP_FERTIG oder SETUP_FEHLGESCHLAGEN (mit
 * setup_fehler_text). Bricht bei jedem Fehler sofort ab, mit klarem
 * Grund — genau die "Abbruch mit klarem Dateinamen"-Vorgabe aus
 * PHASE9_PLAN.md Abschnitt 8. */
static void setup_aushaengen(char ziel_laufwerk, char efi_laufwerk) {
    vfs_laufwerk_aushaengen(ziel_laufwerk);
    if (efi_laufwerk != ziel_laufwerk) vfs_laufwerk_aushaengen(efi_laufwerk);
}

/* Alle Quellen der Installation (Dateien und Ordner auf C:) -- fuer die Kopie UND fuer die Platzpruefung vorher. */
static const char* quellen[160];
static int setup_quellen_sammeln(void) {
    quellen[0] = "C:\\KERNEL.BIN"; quellen[1] = "C:\\WIN95OS"; quellen[2] = "C:\\Programme";
    int quellen_anzahl = 3;
    /* KERNEL.SUM (Pruefsumme, boot/pruefsumme.h) wandert mit; fehlt sie, ist das kein Fehler. */
    if (vfs_exists("C:\\KERNEL.SUM")) quellen[quellen_anzahl++] = "C:\\KERNEL.SUM";
    if (vfs_exists("C:\\TREIBER")) quellen[quellen_anzahl++] = "C:\\TREIBER";
    /* Programmpakete (.PKG) und bereits installierte Programme (paket.h) wandern mit, wenn es sie gibt */
    if (vfs_exists("C:\\Pakete")) quellen[quellen_anzahl++] = "C:\\Pakete";
    if (vfs_exists("C:" PAKET_ORDNER)) quellen[quellen_anzahl++] = "C:" PAKET_ORDNER;
    /* Datenordner der installierten Programme (Rekorde, Mods ...) */
    if (vfs_exists("C:" PAKET_DATEN)) quellen[quellen_anzahl++] = "C:" PAKET_DATEN;
    /* Benutzerordner (Profile, Programme(I_Bx64), Daten(Be), Programme(Be)): Programme "nur fuer den aktuellen Benutzer" liegen hier */
    if (vfs_exists("C:\\BENUTZER")) quellen[quellen_anzahl++] = "C:\\BENUTZER";
    /* Linux-Wurzelordner \LINUX (Dateien neben dem Abbild), wenn vorhanden */
    if (vfs_exists("C:\\LINUX")) quellen[quellen_anzahl++] = "C:\\LINUX";
    /* Linux-Dateisystem fuer den Linux-Emulator: \LINUX.000, .001, ... (in Teile zerlegtes Abbild), wenn vorhanden.
     * Das Abbild waechst zur Laufzeit um weitere Teile (linux_ext.c), deshalb alle bis zur ersten Luecke, nicht nur zehn. */
    static char linux_teile[140][16];
    for (int li = 0; li < 140; li++) {
        char* n = linux_teile[li]; const char* b = "C:\\LINUX."; int k = 0; while (b[k]) { n[k] = b[k]; k++; }
        n[k++] = (char)('0' + li / 100); n[k++] = (char)('0' + (li / 10) % 10); n[k++] = (char)('0' + li % 10); n[k] = 0;
        if (!vfs_exists(n)) break;
        quellen[quellen_anzahl++] = n;
    }
    return quellen_anzahl;
}

/* Nov 2026: Platzbedarf der Installation in MB. Vorher verlangte der Installer nur 64 MB je Partition; mit Kernel,
 * Programmen und Linux-Dateisystem (~1,6 GB) brach eine zu kleine Partition erst mitten im Kopieren ab.
 * Bedarf = Dateien + je Datei ein halber 64-KB-Cluster Verschnitt (groesste Clustergroesse bei FAT32/exFAT im
 * Installer) + 1 % Verwaltung (FAT/Bitmap, Ordner) + 64 MB Reserve (TEMP, Benutzerordner, erste Einstellungen).
 * 0 = konnte nicht ermittelt werden (dann wird nicht blockiert, die Kopie meldet einen Fehler selbst). */
static uint64_t setup_bedarf_cache = 0;
static int setup_bedarf_ermittelt = 0;
static uint64_t setup_bedarf_mb(void) {
    if (setup_bedarf_ermittelt) return setup_bedarf_cache;
    setup_bedarf_ermittelt = 1;
    int n = setup_quellen_sammeln();
    uint64_t bytes = 0; int dateien = 0;
    if (installer_kopie_groesse_ermitteln(quellen, n, &bytes, &dateien) != 0) return 0;
    uint64_t b = bytes + (uint64_t)dateien * 32768ULL;
    b += b / 100;
    setup_bedarf_cache = (b + 1048575ULL) / 1048576ULL + 64;
    return setup_bedarf_cache;
}
static uint64_t setup_bedarf_gespeichert(void) { return setup_bedarf_ermittelt ? setup_bedarf_cache : 0; }

/* Meldung "zu wenig Platz" (Teile einzeln uebersetzt, die Zahlen bleiben) */
static char setup_platz_puffer[160];
static const char* setup_platz_meldung(uint64_t bedarf, uint64_t vorhanden) {
    char z[24]; int p = 0;
    p = text_anhaengen(setup_platz_puffer, p, sizeof setup_platz_puffer, tr("Zu wenig Platz: noetig "));
    uint64_zu_text(bedarf, z); p = text_anhaengen(setup_platz_puffer, p, sizeof setup_platz_puffer, z);
    p = text_anhaengen(setup_platz_puffer, p, sizeof setup_platz_puffer, tr(" MB, vorhanden nur "));
    uint64_zu_text(vorhanden, z); p = text_anhaengen(setup_platz_puffer, p, sizeof setup_platz_puffer, z);
    text_anhaengen(setup_platz_puffer, p, sizeof setup_platz_puffer, " MB.");
    return setup_platz_puffer;
}

/* Schritte 4-6: Dateien nach ziel_laufwerk kopieren, Startdateien nach efi_laufwerk (bei "Standard" dasselbe
 * Laufwerk), Kopie pruefen. Setzt setup_schritt (FERTIG oder FEHLGESCHLAGEN) und haengt beide Laufwerke aus. */
static void setup_kopieren_und_booten(char ziel_laufwerk, char efi_laufwerk) {
    /* ─── 4. Dateien kopieren ─── */
    setup_phase_text = "Kopiere Dateien...";
    setup_jetzt_zeichnen();

    /* C:\TREIBER (eigene, vom Nutzer aufs Live-Medium gelegte Treiber,
     * siehe treiber_laden.c) ist OPTIONAL — die meisten Live-Medien
     * haben ihn gar nicht. Nur mit aufnehmen, wenn er tatsaechlich
     * existiert: installer_kopie_groesse_ermitteln() bricht sonst
     * (vfs_stat() schlaegt fehl) die GESAMTE Groessenermittlung ab,
     * auch fuer die anderen, immer vorhandenen Quellen. */
    int quellen_anzahl = setup_quellen_sammeln();
    for (int qi = 0; qi < quellen_anzahl; qi++) {
        serial_print(COM1, "[SETUP] Quelle: "); serial_print(COM1, quellen[qi]); serial_print(COM1, "\n");
    }

    uint64_t bytes_gesamt = 0;
    int dateien_gesamt = 0;
    if (installer_kopie_groesse_ermitteln(quellen, quellen_anzahl, &bytes_gesamt, &dateien_gesamt) != 0) {
        setup_fehler_text = "Groesse der zu kopierenden Dateien konnte nicht ermittelt werden.";
        setup_schritt = SETUP_FEHLGESCHLAGEN;
        setup_aushaengen(ziel_laufwerk, efi_laufwerk);
        return;
    }
    setup_kopier_status.bytes_gesamt = bytes_gesamt;
    setup_kopier_status.dateien_gesamt = dateien_gesamt;

    if (installer_kopie_ausfuehren(quellen, quellen_anzahl, ziel_laufwerk, &setup_kopier_status,
                                   setup_kopier_fortschritt) != 0) {
        /* Genau die vom Plan verlangte Fehlermeldung: welche Datei. */
        int pos = text_anhaengen(setup_fehler_puffer, 0, sizeof(setup_fehler_puffer),
                                 "Fehler bei Datei: ");
        text_anhaengen(setup_fehler_puffer, pos, sizeof(setup_fehler_puffer),
                       setup_kopier_status.fehler_datei);
        setup_fehler_text = setup_fehler_puffer;
        setup_schritt = SETUP_FEHLGESCHLAGEN;
        setup_aushaengen(ziel_laufwerk, efi_laufwerk);
        return;
    }
    if (installer_leere_ordner_anlegen(ziel_laufwerk) != 0) {
        setup_fehler_text = "BENUTZER\\/TEMP\\ konnten auf dem Ziel nicht angelegt werden.";
        setup_schritt = SETUP_FEHLGESCHLAGEN;
        setup_aushaengen(ziel_laufwerk, efi_laufwerk);
        return;
    }

    /* ─── 5. Bootfaehig machen ─── */
    setup_phase_text = "Boot-Eintrag wird vorbereitet...";
    setup_jetzt_zeichnen();

    if (installer_bootfaehig_machen(efi_laufwerk, &setup_fallback_kopiert,
                                    &setup_fallback_konflikt) != 0) {
        setup_fehler_text = "Bootfaehig machen fehlgeschlagen (BOOTX64.EFI/SETBOOT.REQ).";
        setup_schritt = SETUP_FEHLGESCHLAGEN;
        setup_aushaengen(ziel_laufwerk, efi_laufwerk);
        return;
    }

    /* ─── 6. Kopie pruefen (Pruefsummen, boot/pruefsumme.h) ───
     * Liest Kernel und Loader von der Zielplatte zurueck. Ein Treffer macht die Installation
     * nicht ungueltig: die Fertig-Seite warnt nur, der Nutzer entscheidet. */
    setup_phase_text = "Kopie wird geprueft...";
    setup_jetzt_zeichnen();
    installer_kopie_pruefen_getrennt(ziel_laufwerk, efi_laufwerk, &setup_pruefung);

    setup_aushaengen(ziel_laufwerk, efi_laufwerk);
    setup_schritt = SETUP_FERTIG;
}

/* Installationsart "EFI + exFAT": EFI-Systempartition (FAT32, nur Startdateien) + exFAT-Partition (System, Daten) */
static void setup_installation_exfat(void) {
    struct installer_platte* p = &setup_platten.platten[setup_gewaehlte_platte];
    int drive = p->ata_drive;
    uint64_t esp_mb = text_zu_uint64(setup_esp_feld.text), ex_mb = text_zu_uint64(setup_ex_feld.text);

    setup_phase_text = "Partitioniere...";
    setup_jetzt_zeichnen();
    uint64_t esp_start, letzt;
    if (setup_ganze_platte) { esp_start = 2048; letzt = p->sektoren - 34; }
    else {
        esp_start = (setup_max_frei_start_lba + 2047ULL) & ~2047ULL;
        letzt = setup_max_frei_start_lba + setup_max_frei_sektoren - 1;
    }
    uint64_t esp_ende = esp_start + esp_mb * 2048ULL - 1;
    uint64_t ex_start = esp_ende + 1;
    uint64_t ex_ende = ex_start + ex_mb * 2048ULL - 1;
    if (ex_ende > letzt) ex_ende = letzt;
    if (esp_ende >= letzt || ex_ende + 1 < ex_start + SETUP_DATEN_MIN_MB * 2048ULL) {
        setup_fehler_text = "Nicht genug Platz fuer beide Partitionen.";
        setup_schritt = SETUP_FEHLGESCHLAGEN;
        return;
    }
    if (setup_ganze_platte) {
        struct gpt_write_partition t[2];
        t[0].typ = GPT_TYP_ESP; t[0].start_lba = esp_start; t[0].end_lba = esp_ende; t[0].name = "W95EFI";
        t[1].typ = GPT_TYP_MS_BASIC_DATA; t[1].start_lba = ex_start; t[1].end_lba = ex_ende; t[1].name = "WIN95OS";
        if (gpt_schreiben(drive, p->sektoren, t, 2) != 0) {
            setup_fehler_text = "Partitionstabelle konnte nicht geschrieben werden.";
            setup_schritt = SETUP_FEHLGESCHLAGEN;
            return;
        }
    } else {
        const char* f = 0;
        if (gpt_partition_hinzufuegen(drive, GPT_TYP_ESP, esp_start, esp_ende, "W95EFI", &f) != 0 ||
            gpt_partition_hinzufuegen(drive, GPT_TYP_MS_BASIC_DATA, ex_start, ex_ende, "WIN95OS", &f) != 0) {
            static char puf[128];
            int k = text_anhaengen(puf, 0, sizeof(puf), "Partitionstabelle: ");
            text_anhaengen(puf, k, sizeof(puf), f ? f : "Fehler");
            setup_fehler_text = puf;
            setup_schritt = SETUP_FEHLGESCHLAGEN;
            return;
        }
    }

    setup_phase_text = "Formatiere...";
    setup_jetzt_zeichnen();
    if (mkfs_fat32_formatieren(drive, esp_start, (uint32_t)(esp_ende - esp_start + 1), "W95EFI") != 0) {
        setup_fehler_text = "Formatieren der EFI-Partition fehlgeschlagen.";
        setup_schritt = SETUP_FEHLGESCHLAGEN;
        return;
    }
    exfat_format_sektor = blockdev_nativ_sektor(drive);
    if (exfat_formatieren(drive, ex_start, ex_ende - ex_start + 1, "WIN95OS", 0) != 0) {
        setup_fehler_text = "Formatieren der exFAT-Partition fehlgeschlagen.";
        setup_schritt = SETUP_FEHLGESCHLAGEN;
        return;
    }

    char ziel = 0, efi = 0;
    for (char b = 'Z'; b >= 'D'; b--) if (!vfs_laufwerk_gemountet(b)) { if (!ziel) ziel = b; else { efi = b; break; } }
    if (!ziel || !efi || vfs_laufwerk_mounten(ziel, drive, ex_start) != 0) {
        setup_fehler_text = "exFAT-Partition konnte nicht eingehaengt werden.";
        setup_schritt = SETUP_FEHLGESCHLAGEN;
        return;
    }
    if (vfs_laufwerk_mounten(efi, drive, esp_start) != 0) {
        vfs_laufwerk_aushaengen(ziel);
        setup_fehler_text = "EFI-Partition konnte nicht eingehaengt werden.";
        setup_schritt = SETUP_FEHLGESCHLAGEN;
        return;
    }
    setup_kopieren_und_booten(ziel, efi);
}

static void setup_installation_ausfuehren(void) {
    struct installer_platte* p = &setup_platten.platten[setup_gewaehlte_platte];
    int drive = p->ata_drive;
    uint64_t gesamt_sektoren = p->sektoren;

    setup_fallback_kopiert = 0;
    setup_fallback_konflikt = 0;
    setup_pruefung.geprueft = 0; setup_pruefung.abweichung = 0; setup_pruefung.datei[0] = 0;
    setup_kopier_status.bytes_gesamt = 0;   /* Fortschrittsanzeige erst ab dem Kopierschritt */

    if (setup_methode == 1) { setup_installation_exfat(); return; }

    /* ─── 1. Partitionstabelle bauen und schreiben ─── */
    setup_phase_text = "Partitioniere...";
    setup_jetzt_zeichnen();

    struct gpt_write_partition partitionen[GPT_MAX_PARTITIONEN];
    int anzahl = 0;
    int nur_hinzufuegen = 0;
    uint64_t esp_start_lba, esp_end_lba;

    if (setup_ganze_platte) {
        /* Deckungsgleich mit gpt_schreiben()s eigener Berechnung des
         * nutzbaren Bereichs bei der hier verwendeten Standardgroesse
         * (128 Eintraege a 128 Byte = 32 Sektoren): LBA 2..33 primaere
         * Tabelle, LBA 34 der erste nutzbare Sektor; symmetrisch am
         * Ende die Sicherungskopie. gpt_schreiben() prueft das ohnehin
         * nochmal selbst — diese Werte muessen nur "im gueltigen
         * Bereich" liegen, nicht exakt treffen. */
        esp_start_lba = 34;
        esp_end_lba = gesamt_sektoren - 34;
        if (setup_experte) {   /* Expertenmodus: FAT32-Partition mit eigener Groesse, Start auf 1 MB ausgerichtet */
            esp_start_lba = 2048;
            uint64_t ende = esp_start_lba + text_zu_uint64(setup_fat_feld.text) * 2048ULL - 1;
            if (ende < esp_end_lba) esp_end_lba = ende;
        }
        partitionen[0].typ = GPT_TYP_ESP;
        partitionen[0].start_lba = esp_start_lba;
        partitionen[0].end_lba = esp_end_lba;
        partitionen[0].name = "WIN95OS";
        anzahl = 1;
    } else {
        /* Freier Platz neben vorhandenen Systemen (Windows!): die
         * vorhandene Tabelle wird NICHT neu geschrieben, sondern nur um
         * einen Eintrag ergaenzt (gpt_partition_hinzufuegen) - alle
         * anderen Eintraege, die Disk-GUID und die Attribute bleiben
         * byteidentisch. */
        uint64_t gewuenschte_sektoren = text_zu_uint64(setup_experte ? setup_fat_feld.text : setup_groesse_feld.text) * 2048ULL;  /* MB */
        uint64_t frei_end_lba = setup_max_frei_start_lba + setup_max_frei_sektoren - 1;

        /* Start auf 1 MiB (2048 Sektoren) ausrichten, wie Windows. */
        esp_start_lba = (setup_max_frei_start_lba + 2047ULL) & ~2047ULL;
        if (esp_start_lba > frei_end_lba) esp_start_lba = setup_max_frei_start_lba;
        esp_end_lba = esp_start_lba + gewuenschte_sektoren - 1;
        if (esp_end_lba > frei_end_lba) esp_end_lba = frei_end_lba;  /* nie ueber den freien Bereich hinaus */
        nur_hinzufuegen = 1;
    }

    if (nur_hinzufuegen) {
        const char* gpt_fehler = 0;
        if (gpt_partition_hinzufuegen(drive, GPT_TYP_ESP, esp_start_lba, esp_end_lba,
                                      "WIN95OS", &gpt_fehler) != 0) {
            static char gpt_fehler_puffer[128];
            const char* pre = "Partitionstabelle unveraendert: ";
            int k = 0;
            for (; pre[k] && k < 60; k++) gpt_fehler_puffer[k] = pre[k];
            for (int m = 0; gpt_fehler && gpt_fehler[m] && k < 126; m++, k++) gpt_fehler_puffer[k] = gpt_fehler[m];
            gpt_fehler_puffer[k] = 0;
            setup_fehler_text = gpt_fehler_puffer;
            setup_schritt = SETUP_FEHLGESCHLAGEN;
            return;
        }
    } else if (gpt_schreiben(drive, gesamt_sektoren, partitionen, anzahl) != 0) {
        setup_fehler_text = "Partitionstabelle konnte nicht geschrieben werden.";
        setup_schritt = SETUP_FEHLGESCHLAGEN;
        return;
    }

    /* ─── 2. Neue Partition formatieren ─── */
    setup_phase_text = "Formatiere...";
    setup_jetzt_zeichnen();

    uint64_t esp_sektoren_gesamt = esp_end_lba - esp_start_lba + 1;
    /* FAT32 zaehlt Sektoren mit 32 Bit: hoechstens 2 TB je Partition (der Schritt "Partitionierungsmethode" sagt das
     * vorher). Die Lage auf der Platte ist dagegen frei (64-Bit-LBA, Nov 2026). */
    if (esp_sektoren_gesamt > 0xFFFFFFFFULL) esp_sektoren_gesamt = 0xFFFFFFFFULL;

    if (mkfs_fat32_formatieren(drive, esp_start_lba,
                               (uint32_t)esp_sektoren_gesamt, "WIN95OS") != 0) {
        setup_fehler_text = "Formatieren der neuen Partition fehlgeschlagen.";
        setup_schritt = SETUP_FEHLGESCHLAGEN;
        return;
    }

    /* ─── 3. Als Laufwerk einhaengen ─── */
    char ziel_laufwerk = 0;
    for (char b = 'Z'; b >= 'D'; b--) {
        if (!vfs_laufwerk_gemountet(b)) { ziel_laufwerk = b; break; }
    }
    if (ziel_laufwerk == 0 ||
        vfs_laufwerk_mounten(ziel_laufwerk, drive, esp_start_lba) != 0) {
        setup_fehler_text = "Neu formatierte Partition konnte nicht eingehaengt werden.";
        setup_schritt = SETUP_FEHLGESCHLAGEN;
        return;
    }

    setup_kopieren_und_booten(ziel_laufwerk, ziel_laufwerk);
}

/* ─── Weiter/Zurueck-Logik ─── */

/* Felder des Methoden-Schritts mit Standardwerten fuellen (bei jedem Betreten, Groesse kann sich geaendert haben) */
static void setup_methode_vorbereiten(void) {
    uint64_t ges = setup_gesamt_mb();
    char t[24];
    uint64_zu_text(ges > SETUP_FAT32_MAX_MB ? SETUP_FAT32_MAX_MB : ges, t); wg_textfeld_init(&setup_fat_feld, t);
    uint64_zu_text(SETUP_ESP_STANDARD_MB, t); wg_textfeld_init(&setup_esp_feld, t);
    uint64_zu_text(ges > SETUP_ESP_STANDARD_MB ? ges - SETUP_ESP_STANDARD_MB : 0, t); wg_textfeld_init(&setup_ex_feld, t);
    setup_feld = 0;
}

static void setup_weiter(int win_id) {
    (void)win_id;
    setup_meldung = "";

    switch (setup_schritt) {
    case SETUP_WILLKOMMEN:
        if (!setup_platten_geladen) {
            installer_platten_ermitteln(&setup_platten);
            setup_platten_geladen = 1;
            setup_gewaehlte_platte = -1;
            for (int i = 0; i < setup_platten.anzahl; i++) {
                if (!setup_platten.platten[i].ist_bootmedium) {
                    setup_gewaehlte_platte = i;
                    break;
                }
            }
        }
        setup_schritt = SETUP_DATENTRAEGER;
        break;

    case SETUP_DATENTRAEGER:
        if (setup_gewaehlte_platte < 0) {
            setup_meldung = "Bitte einen Datentraeger waehlen.";
            break;
        }
        sp_zeilen_bauen(&setup_platten.platten[setup_gewaehlte_platte]);
        sp_wahl = -1; sp_modus = 0; { sp_meldung = ""; sp_meldung2 = ""; }
        setup_schritt = SETUP_PARTITIONEN;
        break;

    case SETUP_PARTITIONEN:
        sp_modus = 0; { sp_meldung = ""; sp_meldung2 = ""; }
        setup_max_frei_sektoren = setup_groesster_freier_bereich(
            &setup_platten.platten[setup_gewaehlte_platte], &setup_max_frei_start_lba);
        /* Vorauswahl: Hat die Platte schon Partitionen und freien Platz, steht "Freien Platz verwenden" vorn - so loescht
         * ein versehentliches "Weiter" nichts. Die Wahl bleibt beim Nutzer. */
        if (setup_max_frei_sektoren == 0) setup_ganze_platte = 1;
        else if (setup_platten.platten[setup_gewaehlte_platte].gpt.gueltig &&
                 setup_platten.platten[setup_gewaehlte_platte].gpt.anzahl_partitionen > 0) setup_ganze_platte = 0;
        setup_schritt = SETUP_ART;
        break;

    case SETUP_ART:
        if (setup_ganze_platte || setup_max_frei_sektoren == 0) {
            setup_ganze_platte = 1;
            /* Rueckfrage, dann geht der Installer ganz normal weiter (Methode, Zusammenfassung ...) */
            if (!setup_loesch_frage) { setup_loesch_frage = 1; break; }
            setup_loesch_frage = 0;
            setup_methode_vorbereiten();
            setup_schritt = SETUP_METHODE;
        } else {
            char vorgabe[16];
            uint64_zu_text(setup_max_frei_mb(), vorgabe);
            wg_textfeld_init(&setup_groesse_feld, vorgabe);
            setup_groesse_feld.aktiv = 1;
            (void)setup_bedarf_mb();   /* einmal berechnen, der Schritt zeigt den Wert als Mindestgroesse */
            setup_schritt = SETUP_GROESSE;
        }
        break;

    case SETUP_GROESSE: {
        uint64_t mb = text_zu_uint64(setup_groesse_feld.text);
        uint64_t max_mb = setup_max_frei_mb();
        if (max_mb < 64) {
            setup_meldung = "Freier Bereich zu klein (mind. 64 MB).";
            break;
        }
        if (mb < 64 || mb > max_mb) {
            setup_meldung = "Bitte 64 MB bis zum verfuegbaren Maximum eingeben.";
            break;
        }
        { uint64_t bedarf = setup_bedarf_mb(); if (bedarf && mb < bedarf) { setup_meldung = setup_platz_meldung(bedarf, mb); break; } }
        setup_methode_vorbereiten();
        setup_schritt = SETUP_METHODE;
        break;
    }

    case SETUP_METHODE: {
        uint64_t ges = setup_gesamt_mb();
        if (setup_methode == 0) {
            uint64_t mb = setup_experte ? text_zu_uint64(setup_fat_feld.text) : (ges > SETUP_FAT32_MAX_MB ? SETUP_FAT32_MAX_MB : ges);
            if (mb < SETUP_DATEN_MIN_MB || mb > ges) { setup_meldung = "FAT32: 64 MB bis zum verfuegbaren Platz eingeben."; break; }
            if (mb > SETUP_FAT32_MAX_MB) { setup_meldung = "FAT32: hoechstens 2097151 MB (2 TB)."; break; }
            { uint64_t bedarf = setup_bedarf_mb(); if (bedarf && mb < bedarf) { setup_meldung = setup_platz_meldung(bedarf, mb); break; } }
        } else {
            if (!setup_experte) {   /* Standardaufteilung */
                char t[24];
                uint64_zu_text(SETUP_ESP_STANDARD_MB, t); wg_textfeld_init(&setup_esp_feld, t);
                uint64_zu_text(ges > SETUP_ESP_STANDARD_MB ? ges - SETUP_ESP_STANDARD_MB : 0, t); wg_textfeld_init(&setup_ex_feld, t);
            }
            uint64_t e = text_zu_uint64(setup_esp_feld.text), d = text_zu_uint64(setup_ex_feld.text);
            if (e < SETUP_ESP_MIN_MB) { setup_meldung = setup_ziel_nativ() >= 4096 ? "EFI-Partition: mindestens 257 MB (Platte mit 4096 Byte pro Sektor)." : "EFI-Partition: mindestens 33 MB."; break; }
            if (d < SETUP_DATEN_MIN_MB) { setup_meldung = "exFAT-Partition: mindestens 64 MB."; break; }
            if (e + d > ges) { setup_meldung = "Beide zusammen sind groesser als der verfuegbare Platz."; break; }
            /* Bei "EFI + exFAT" landen alle Dateien auf der exFAT-Partition (die EFI-Partition bekommt nur die Startdateien). */
            { uint64_t bedarf = setup_bedarf_mb(); if (bedarf && d < bedarf) { setup_meldung = setup_platz_meldung(bedarf, d); break; } }
        }
        setup_schritt = SETUP_ZUSAMMENFASSUNG;
        break;
    }

    case SETUP_ZUSAMMENFASSUNG:
        /* "Jetzt installieren" — Schritt 8: das ist jetzt die echte
         * Installation (Schritte 4-7 zusammengefuehrt), kein Vorschau-
         * Hinweis mehr. setup_installation_ausfuehren() setzt
         * setup_schritt am Ende selbst (FERTIG oder FEHLGESCHLAGEN). */
        setup_schritt = SETUP_INSTALLIEREN;
        wm_mark_dirty();
        setup_installation_ausfuehren();
        break;

    case SETUP_INSTALLIEREN:
        /* Kein Knopf sichtbar waehrend der Installation laeuft (siehe
         * setup_paint()) — dieser Fall wird also praktisch nie erreicht,
         * bleibt aber sicherheitshalber ein no-op statt eines
         * unerwarteten Zustandswechsels. */
        break;

    case SETUP_FERTIG:
    case SETUP_FEHLGESCHLAGEN:
        setup_schliessen();
        break;
    }
    wm_mark_dirty();
}

static void setup_zurueck(void) {
    setup_meldung = "";
    switch (setup_schritt) {
    case SETUP_DATENTRAEGER:  setup_schritt = SETUP_WILLKOMMEN; break;
    case SETUP_PARTITIONEN:   setup_schritt = SETUP_DATENTRAEGER; sp_modus = 0; { sp_meldung = ""; sp_meldung2 = ""; } break;
    case SETUP_ART:
        if (setup_loesch_frage) { setup_loesch_frage = 0; break; }   /* "Abbrechen": zurueck zur Auswahl */
        setup_schritt = SETUP_PARTITIONEN; break;
    case SETUP_GROESSE:       setup_schritt = SETUP_ART; break;
    case SETUP_METHODE:
        setup_schritt = (setup_ganze_platte || setup_max_frei_sektoren == 0) ? SETUP_ART : SETUP_GROESSE;
        break;
    case SETUP_ZUSAMMENFASSUNG:
        setup_schritt = SETUP_METHODE;
        break;
    default: break;
    }
    wm_mark_dirty();
}

/* Klicks im Schritt "Partitionen verwalten" (Koordinaten relativ zur Zeichenflaeche). 1 = verarbeitet. */
static int sp_klick(int32_t rx, int32_t ry) {
    struct installer_platte* p = &setup_platten.platten[setup_gewaehlte_platte];
    const char* f = 0;
    if (!p->gpt.gueltig) {
        if (sp_modus == 3) {
            if (wg_knopf_getroffen(12, 118, 130, WG_KNOPF_H, rx, ry)) {
                if (gpt_schreiben(p->ata_drive, p->sektoren, 0, 0) != 0) { sp_meldung = "GPT-Tabelle konnte nicht geschrieben werden."; sp_meldung2 = ""; }
                else { sp_meldung = "Leere GPT-Tabelle angelegt."; sp_meldung2 = ""; }
                sp_modus = 0; sp_neu_lesen(p); wm_mark_dirty(); return 1;
            }
            if (wg_knopf_getroffen(150, 118, 110, WG_KNOPF_H, rx, ry)) { sp_modus = 0; wm_mark_dirty(); return 1; }
        } else if (wg_knopf_getroffen(12, 84, 200, WG_KNOPF_H, rx, ry)) {
            for (char b = 'C'; b <= 'Z'; b++)
                if (vfs_laufwerk_gemountet(b) && vfs_laufwerk_ata_drive(b) == p->ata_drive) { { sp_meldung = "Partitionen dieser Platte sind eingehaengt - erst aushaengen."; sp_meldung2 = ""; } wm_mark_dirty(); return 1; }
            sp_modus = 3; { sp_meldung = ""; sp_meldung2 = ""; } wm_mark_dirty(); return 1;
        }
        return 0;
    }
    int32_t ay = SP_LISTE_Y + SP_SICHTBAR * SP_ZEILE_H + 16;
    if (sp_modus == 0) {
        for (int i = 0; i < sp_anzahl && i < SP_SICHTBAR; i++) {
            int32_t zy = SP_LISTE_Y + i * SP_ZEILE_H;
            if (ry >= zy - 2 && ry < zy + SP_ZEILE_H - 2 && rx >= 12 && rx < 430) { sp_wahl = i; { sp_meldung = ""; sp_meldung2 = ""; } wm_mark_dirty(); return 1; }
        }
        int gew_part = sp_wahl >= 0 && !sp_zeilen[sp_wahl].frei, gew_frei = sp_wahl >= 0 && sp_zeilen[sp_wahl].frei;
        if (gew_part && wg_knopf_getroffen(12, ay, 130, WG_KNOPF_H, rx, ry)) {
            char lw = sp_buchstabe(p, sp_zeilen[sp_wahl].start);
            if (lw) { { sp_meldung = "Die Partition ist eingehaengt und wird nicht geloescht."; sp_meldung2 = ""; } }
            else { sp_modus = 1; { sp_meldung = ""; sp_meldung2 = ""; } }
            wm_mark_dirty(); return 1;
        }
        if (gew_frei && wg_knopf_getroffen(150, ay, 130, WG_KNOPF_H, rx, ry)) {
            char vorgabe[16]; uint64_zu_text(sp_frei_mb(&sp_zeilen[sp_wahl]), vorgabe);
            wg_textfeld_init(&sp_groesse_feld, vorgabe); sp_groesse_feld.aktiv = 1;
            sp_modus = 2; { sp_meldung = ""; sp_meldung2 = ""; } wm_mark_dirty(); return 1;
        }
        return 0;
    }
    if (sp_modus == 1) {
        if (wg_knopf_getroffen(12, ay + 32, 130, WG_KNOPF_H, rx, ry)) {
            if (gpt_partition_entfernen(p->ata_drive, sp_zeilen[sp_wahl].start, &f) != 0) sp_fehler_setzen("Nicht geloescht: ", f);
            else { sp_meldung = "Partition geloescht."; sp_meldung2 = ""; }
            sp_modus = 0; sp_neu_lesen(p); wm_mark_dirty(); return 1;
        }
        if (wg_knopf_getroffen(150, ay + 32, 110, WG_KNOPF_H, rx, ry)) { sp_modus = 0; wm_mark_dirty(); return 1; }
        return 0;
    }
    if (sp_modus == 2) {
        if (wg_punkt_getroffen(16, ay + 18, "Windows", rx, ry)) { sp_typ = 0; wm_mark_dirty(); return 1; }
        if (wg_punkt_getroffen(130, ay + 18, "Linux", rx, ry)) { sp_typ = 1; wm_mark_dirty(); return 1; }
        if (wg_punkt_getroffen(230, ay + 18, "Linux-Swap", rx, ry)) { sp_typ = 2; wm_mark_dirty(); return 1; }
        if (wg_textfeld_getroffen(150, ay + 40, 100, rx, ry)) { sp_groesse_feld.aktiv = 1; wm_mark_dirty(); return 1; }
        if (wg_knopf_getroffen(12, ay + 66, 130, WG_KNOPF_H, rx, ry)) {
            const struct sp_zeile* z = &sp_zeilen[sp_wahl];
            uint64_t mb = text_zu_uint64(sp_groesse_feld.text), max_mb = sp_frei_mb(z);
            if (mb < 1 || mb > max_mb) { { sp_meldung = "Bitte 1 MB bis zur Groesse des freien Bereichs eingeben."; sp_meldung2 = ""; } wm_mark_dirty(); return 1; }
            uint64_t start = (z->start + 2047ULL) & ~2047ULL, ende = start + mb * 2048ULL - 1;
            if (ende > z->ende) ende = z->ende;
            static const enum gpt_partitionstyp typen[3] = { GPT_TYP_MS_BASIC_DATA, GPT_TYP_LINUX, GPT_TYP_LINUX_SWAP };
            static const char* const namen[3] = { "Basic data partition", "Linux filesystem", "Linux swap" };
            if (gpt_partition_hinzufuegen(p->ata_drive, typen[sp_typ], start, ende, namen[sp_typ], &f) != 0) sp_fehler_setzen("Nicht angelegt: ", f);
            else { sp_meldung = "Partition angelegt (nicht formatiert)."; sp_meldung2 = ""; }
            sp_modus = 0; sp_neu_lesen(p); wm_mark_dirty(); return 1;
        }
        if (wg_knopf_getroffen(150, ay + 66, 110, WG_KNOPF_H, rx, ry)) { sp_modus = 0; wm_mark_dirty(); return 1; }
        return 0;
    }
    return 0;
}

/* ─── Ereignisse ─── */

static void setup_event(int id, int type, int p1, int p2) {
    if (type == WM_EVENT_CLOSE) {
        setup_schliessen();
        return;
    }

    if (type == WM_EVENT_KEY) {
        if (setup_schritt == SETUP_PARTITIONEN && sp_modus == 2) {
            int r = wg_textfeld_taste(&sp_groesse_feld, (char)p1);
            if (r == 1) { { sp_meldung = ""; sp_meldung2 = ""; } wm_mark_dirty(); }
            return;
        }
        if (setup_schritt == SETUP_METHODE) {
            if (!setup_experte) return;
            if (p1 == '\t' && setup_methode == 1) { setup_feld = !setup_feld; wm_mark_dirty(); return; }
            struct wg_textfeld* f = setup_methode == 0 ? &setup_fat_feld : (setup_feld == 0 ? &setup_esp_feld : &setup_ex_feld);
            int r = wg_textfeld_taste(f, (char)p1);
            if (r == 2) setup_weiter(id);
            else if (r == 1) { setup_meldung = ""; wm_mark_dirty(); }
            return;
        }
        if (setup_schritt != SETUP_GROESSE) return;
        int r = wg_textfeld_taste(&setup_groesse_feld, (char)p1);
        if (r == 2) setup_weiter(id);
        else if (r == 1) { setup_meldung = ""; wm_mark_dirty(); }
        return;
    }

    if (type != WM_EVENT_CLICK) return;

    int32_t ox, oy;
    wm_client_offset(id, &ox, &oy);
    int32_t rx = p1 - ox;
    int32_t ry = p2 - oy;

    int32_t cx, cy; uint32_t cw, ch;
    wm_get_client_rect(id, &cx, &cy, &cw, &ch);
    (void)cx; (void)cy;

    int32_t knopf_ly = (int32_t)ch - 12 - WG_KNOPF_H;
    int32_t weiter_lx = (int32_t)cw - 12 - 130;

    if (setup_schritt == SETUP_DATENTRAEGER) {
        uint32_t zy = 32;
        for (int i = 0; i < setup_platten.anzahl; i++) {
            struct installer_platte* p = &setup_platten.platten[i];
            char zeile[64];
            char groesse[16];
            groesse_zu_text(p->sektoren, groesse, sizeof(groesse));
            int pos = text_anhaengen(zeile, 0, sizeof(zeile), p->name);
            pos = text_anhaengen(zeile, pos, sizeof(zeile), " - ");
            pos = text_anhaengen(zeile, pos, sizeof(zeile), groesse);
            if (p->ist_bootmedium) text_anhaengen(zeile, pos, sizeof(zeile), " (Installationsmedium)");
            if (!p->ist_bootmedium && wg_punkt_getroffen(16, (int32_t)zy, zeile, rx, ry)) {
                setup_gewaehlte_platte = i;
                wm_mark_dirty();
                return;
            }
            zy += 22;
        }
    } else if (setup_schritt == SETUP_PARTITIONEN) {
        if (sp_klick(rx, ry)) return;
    } else if (setup_schritt == SETUP_ART && !setup_loesch_frage) {
        if (wg_punkt_getroffen(16, 34, "Ganze Platte verwenden", rx, ry)) {
            setup_ganze_platte = 1; wm_mark_dirty(); return;
        }
        if (setup_max_frei_sektoren > 0 &&
            wg_punkt_getroffen(16, 90, "Freien Speicherplatz nutzen", rx, ry)) {
            setup_ganze_platte = 0; wm_mark_dirty(); return;
        }
    } else if (setup_schritt == SETUP_GROESSE) {
        if (wg_textfeld_getroffen(12, 72, 100, rx, ry)) {
            setup_groesse_feld.aktiv = 1; wm_mark_dirty(); return;
        }
    } else if (setup_schritt == SETUP_METHODE) {
        if (wg_punkt_getroffen(16, 32, "Standard: eine FAT32-Partition", rx, ry)) { setup_methode = 0; setup_meldung = ""; wm_mark_dirty(); return; }
        if (wg_punkt_getroffen(16, 86, "EFI-Partition + exFAT-Partition", rx, ry)) { setup_methode = 1; setup_meldung = ""; wm_mark_dirty(); return; }
        if (wg_haekchen_getroffen(16, 154, "Expertenmodus (Groessen selbst festlegen)", rx, ry)) {
            setup_experte = !setup_experte; setup_meldung = "";
            if (!setup_experte) setup_methode_vorbereiten();   /* Standardwerte gelten wieder */
            wm_mark_dirty(); return;
        }
        if (setup_experte && wg_textfeld_getroffen(312, 178, 96, rx, ry)) { setup_feld = 0; wm_mark_dirty(); return; }
        if (setup_experte && setup_methode == 1 && wg_textfeld_getroffen(312, 204, 96, rx, ry)) { setup_feld = 1; wm_mark_dirty(); return; }
    }

    /* Willkommen: [Abbrechen][Weiter] statt [Zurueck][Weiter] */
    if (setup_schritt == SETUP_WILLKOMMEN) {
        if (wg_knopf_getroffen(12, knopf_ly, 90, WG_KNOPF_H, rx, ry)) {
            setup_schliessen();
            return;
        }
    } else if (setup_schritt != SETUP_INSTALLIEREN && setup_schritt != SETUP_FERTIG &&
              setup_schritt != SETUP_FEHLGESCHLAGEN) {
        if (wg_knopf_getroffen(12, knopf_ly, 90, WG_KNOPF_H, rx, ry)) {
            setup_zurueck();
            return;
        }
    }

    if (wg_knopf_getroffen(weiter_lx, knopf_ly, 130, WG_KNOPF_H, rx, ry)) {
        setup_weiter(id);
        return;
    }
}

/* ─── Oeffnen ─── */

void setup_assistent_open(void) {
    /* DIAGNOSE (2026-09-27, siehe Chat-Verlauf "Installer Fenster
     * oeffnet sich nicht"): auf echter Hardware kam nach Klick auf
     * "Installieren" in der Startauswahl gar kein Setup-Fenster --
     * erster echter Maus-Test dieses Wegs ueberhaupt (siehe
     * PHASE9_STATUS.md: GUI-Klicktests waren bisher nur QEMU-
     * Codereview, echte Maus-Klicks nie verifiziert). Ohne
     * Reproduktion in dieser Sandbox erstmal sichtbar machen, WAS
     * genau passiert, statt zu raten. */
    serial_debug_print("[setup] setup_assistent_open() aufgerufen, setup_win_id=");
    serial_debug_put_hex((uint32_t)setup_win_id, 8);
    serial_debug_putc('\n');

    if (setup_win_id >= 0) {
        serial_debug_print("[setup] War schon offen -- nur fokussiert.\n");
        wm_focus_window(setup_win_id);
        return;
    }

    setup_schritt = SETUP_WILLKOMMEN;
    setup_bedarf_ermittelt = 0;   /* Platzbedarf bei jedem Oeffnen neu ermitteln */
    setup_platten_geladen = 0;
    setup_gewaehlte_platte = -1;
    setup_ganze_platte = 1;
    setup_loesch_frage = 0;
    setup_max_frei_sektoren = 0;
    setup_meldung = "";

    uint32_t fb_w = fb_get_width();
    uint32_t fb_h = fb_get_height();
    int32_t px = (fb_w > SETUP_W) ? (int32_t)((fb_w - SETUP_W) / 2) : 20;
    int32_t py = (fb_h > SETUP_WIN_H) ? (int32_t)((fb_h - SETUP_WIN_H) / 2) : 20;

    setup_win_id = wm_create_window("Win95OS Setup", px, py, SETUP_W, SETUP_WIN_H, WF_NO_MIN_MAX);
    serial_debug_print("[setup] wm_create_window() ergab id=");
    serial_debug_put_hex((uint32_t)setup_win_id, 8);
    serial_debug_putc('\n');
    if (setup_win_id >= 0) {
        wm_set_paint_callback(setup_win_id, setup_paint);
        wm_set_event_callback(setup_win_id, setup_event);
        wm_modal_setzen(setup_win_id);
        serial_debug_print("[setup] Fenster erstellt und modal gesetzt.\n");
    } else {
        serial_debug_print("[setup] FEHLGESCHLAGEN -- kein freier Fenster-Slot?\n");
    }
}
