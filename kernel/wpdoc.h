/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef WPDOC_H
#define WPDOC_H
#include <stdint.h>
#include <stddef.h>
/*
 * WordPad-Dokument ohne Oberflaeche: Text (Latin-1, 0x80 = Euro), Format je Zeichen und je Absatz, Laden und Speichern
 * von .WPD (WPAD2, liest auch WPAD1), .RTF und .TXT. Host-Test: tools/wpdoc_test.c.
 * Regel: beim Laden und Einfuegen geht nichts stillschweigend verloren - alles Weggelassene steht in struct wpd_info
 * bzw. im Rueckgabewert.
 */
#define WPD_MAX_ZEICHEN (256 * 1024)
#define WPD_MAX_ABS     10000

#define WPD_FETT   1
#define WPD_KURSIV 2
#define WPD_UNTER  4
#define WPD_PT     12     /* Vorgabe-Schriftgroesse */
#define WPD_PT_MIN 6
#define WPD_PT_MAX 96

#define WPD_LINKS  0
#define WPD_MITTE  1
#define WPD_RECHTS 2
#define WPD_AUSR   3      /* Maske in ab[] */
#define WPD_PUNKT  4      /* Aufzaehlung */

struct wpd {
    char*    t;           /* len Zeichen, t[len] = 0; Absaetze durch '\n' */
    uint8_t* at;          /* WPD_FETT | WPD_KURSIV | WPD_UNTER je Zeichen */
    uint8_t* pt;          /* Schriftgroesse je Zeichen */
    int      len;
    uint8_t* ab;          /* je Absatz: Ausrichtung | WPD_PUNKT */
    int      nab;         /* Zahl der Absaetze = Zahl der '\n' + 1 */
};

enum wpd_art { WPD_ART_WPD, WPD_ART_RTF, WPD_ART_TXT };

/* Was beim Laden nicht uebernommen wurde (Bitmaske) */
#define WPD_OHNE_BILDER   1
#define WPD_OHNE_TABELLEN 2
#define WPD_OHNE_EFFEKTE  4      /* Farben, Durchstreichen, Hoch-/Tiefstellen, Blocksatz */
#define WPD_OHNE_SCHRIFT  8      /* andere Schriftarten */
#define WPD_OHNE_KOPF     16     /* Kopf-/Fusszeilen, Fussnoten, eingebettete Objekte */

struct wpd_info {
    enum wpd_art art;
    long zeichen_weg;     /* Zeichen, die nicht mehr ins Dokument passten */
    long ersetzt;         /* nicht darstellbare Zeichen (als '?' oder Ersatz uebernommen) */
    int  ohne;            /* WPD_OHNE_* */
    int  utf8, bom, crlf; /* TXT: so wird wieder gespeichert */
};

int  wpd_neu(struct wpd* d);          /* 0 = ok, -1 = kein Speicher */
void wpd_frei(struct wpd* d);
void wpd_leeren(struct wpd* d);

/* Ersetzt [a,e) durch n Zeichen aus s. at/pt je Zeichen oder 0 (dann def_at/def_pt). Rueckgabe: eingefuegte Zeichen;
 * weniger als n = das Dokument ist voll (Zeichen- oder Absatzgrenze). */
int  wpd_ersetzen(struct wpd* d, int a, int e, const char* s, const uint8_t* at, const uint8_t* pt,
                  uint8_t def_at, uint8_t def_pt, int n);
int  wpd_absatz(const struct wpd* d, int pos);          /* Absatz der Textstelle */
int  wpd_hat_format(const struct wpd* d);               /* 1 = etwas, das .TXT nicht speichern kann */

/* Inhalt laden (Art am Inhalt erkannt: "{\rtf", "WPAD1"/"WPAD2", sonst Text) */
void wpd_laden(struct wpd* d, const char* daten, long n, struct wpd_info* info);
/* Speichern in einen neuen kmalloc-Puffer (*aus, *n). ersetzt = Zeichen, die das Format nicht kennt. 0 = ok, -1 = kein Speicher */
int  wpd_schreiben(const struct wpd* d, const struct wpd_info* art, char** aus, long* n);
#endif
