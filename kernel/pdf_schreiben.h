/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef PDF_SCHREIBEN_H
#define PDF_SCHREIBEN_H

#include <stdint.h>

/*
 * Minimaler PDF-Erzeuger (Phase 9.5, Drucker-Abschnitt)
 *
 * Baut aus einem Klartext-Puffer (wie Notepad/WordPad ihn im
 * Speicher halten) ein gueltiges, einfaches PDF-Dokument — reine
 * Courier-Schrift (Standard-14-Schriftart, in jedem PDF-Betrachter/
 * -Drucker ohne Einbetten vorhanden), eine feste Schriftgroesse,
 * automatischer Seitenumbruch. Kein echtes Layout (keine
 * Absatzformatierung, kein Fett/Kursiv aus WordPad — siehe
 * PHASE9_5_STATUS.md fuer die volle Liste bewusster
 * Vereinfachungen), aber ein technisch echtes, von jedem PDF-fähigen
 * Drucker/Betrachter lesbares Dokument, keine Attrappe.
 *
 * Wird gebraucht, weil "IPP Everywhere"/AirPrint-Drucker rohen Text
 * ueblicherweise nicht akzeptieren — nur PDF, JPEG oder PWG-Raster
 * (siehe drucker_ipp.h). PDF ist von den dreien das einzige, das sich
 * von Hand ohne Bildkompression sinnvoll erzeugen laesst.
 */

#define PDF_MAX_ZEILEN        400   /* Obergrenze an Textzeilen insgesamt */
#define PDF_ZEILEN_PRO_SEITE  60
#define PDF_MAX_SEITEN        ((PDF_MAX_ZEILEN + PDF_ZEILEN_PRO_SEITE - 1) / PDF_ZEILEN_PRO_SEITE)
#define PDF_MAX_SPALTEN       90    /* Zeichen pro Zeile, laengere werden abgeschnitten */

/* Erzeugt ein PDF aus 'text' (Zeilenumbrueche '\n') in 'ausgabe'
 * (bis zu ausgabe_max Byte). Gibt die tatsaechliche Groesse zurueck,
 * oder -1 wenn der Puffer zu klein war (kein Teil-PDF wird
 * geschrieben — lieber ehrlich fehlschlagen als ein kaputtes
 * Dokument liefern). Zeilen/Seiten ueber PDF_MAX_ZEILEN/_SEITEN
 * hinaus werden abgeschnitten (dokumentierte Grenze, wie an
 * anderer Stelle im Projekt ueblich). */
int pdf_aus_text(const char* text, int text_len, uint8_t* ausgabe, uint32_t ausgabe_max);

/* PDF aus Seitenbildern (0x00RRGGBB, Zeile fuer Zeile), je Seite auf A4 eingepasst.
 * beginnen -> seite (je Seite) -> ende (Laenge, b->buf gehoert dann dem Aufrufer und wird mit kfree freigegeben) */
#define PDF_BILD_MAX_SEITEN 300
#define PDF_BILD_MAX_OBJ    (3 + 3 * PDF_BILD_MAX_SEITEN)
struct pdf_bau { uint8_t* buf; uint32_t len, cap; int seiten; uint32_t* off; int fehler; };
/* Seitengroesse in pt (hoch: 595 x 842 = A4); gilt fuer alle folgenden Seiten. <200: zurueck auf A4. */
void pdf_bild_seitenformat(int breite_pt, int hoehe_pt);
int  pdf_bild_beginnen(struct pdf_bau* b);
int  pdf_bild_seite(struct pdf_bau* b, const uint32_t* px, int w, int h);
int  pdf_bild_ende(struct pdf_bau* b);
void pdf_bild_verwerfen(struct pdf_bau* b);

#endif /* PDF_SCHREIBEN_H */
