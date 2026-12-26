/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef DRUCKAUFTRAG_H
#define DRUCKAUFTRAG_H
#include <stdint.h>
/* Liefert Seite nr (ab 0) als Bild w*h (0x00RRGGBB) in px; Rueckgabe: benutzte Hoehe (<= h, letzte Seite oft kuerzer), 0 = keine Seite mehr */
typedef int (*druck_seite_fn)(void* ctx, int nr, uint32_t* px, int w, int h);
/* PDF mit einem Bild je Seite (A4). 0 = ok (*pdf mit kfree freigeben), -1 = zu wenig Speicher */
int druck_pdf_erzeugen(int seiten, int w, int h, druck_seite_fn fn, void* ctx, uint8_t** pdf, uint32_t* n);
/* An den Drucker: USB (PCL-Raster) oder Netzwerk (IPP mit PDF). 0 = gesendet; m bekommt immer eine Meldung */
int druck_drucken(int seiten, int w, int h, druck_seite_fn fn, void* ctx, char* m, int max);
/* PWG-Raster (image/pwg-raster) mit einem Bild je Seite, A4. farbe: 1 = sRGB, 0 = sGray. 0 = ok (*buf mit kfree freigeben) */
int druck_pwg_erzeugen(int seiten, int w, int h, druck_seite_fn fn, void* ctx, int dpi, int farbe, uint8_t** buf, uint32_t* n);
/* Text an den konfigurierten Netzwerkdrucker (IPP): PDF oder, wenn der Drucker nur Raster kann, PWG-Raster. 0 = gesendet; m bekommt immer eine Meldung */
int druck_text_ipp(const char* text, int len, char* m, int max);
/* Nov 2026: Ziel, Optionen und mehr Formate */
#include "drucker_ipp.h"
/* Ziel der naechsten Auftraege: Index der Druckerliste, DV_ZIEL_STANDARD (-1) oder DV_ZIEL_USB (-2) (siehe drucker_liste.h) */
void druck_ziel_waehlen(int idx);
/* Optionen (Kopien, Duplex, Farbe, Papier, Ausrichtung, Seitenbereich); NULL = Vorgaben. Gilt bis zum naechsten Aufruf. */
void druck_optionen_setzen(const struct druck_opt* o);
/* Apple-URF (image/urf), wie druck_pwg_erzeugen */
int druck_urf_erzeugen(int seiten, int w, int h, druck_seite_fn fn, void* ctx, int dpi, int farbe, uint8_t** buf, uint32_t* n);
/* Text mit Zeilenumbruch und TrueType-Schrift auf Seiten setzen und drucken (proportional: Sans, sonst Mono). 0 = gesendet */
int druck_text(const char* text, int len, int proportional, char* m, int max);

/* Ein Druckauftrag, wie ihn ein Programm dem Druckdialog uebergibt. fn liefert Seite nr (ab 0) als Bild w x h (siehe oben). Der Dialog ruft
 * gueltig(ctx) vor jedem Zugriff (0 = Dokument nicht mehr da, z. B. Seite im Browser gewechselt) und frei(ctx) genau einmal am Ende.
 * relayout (nur Text): neu umbrechen, wenn Papier oder Ausrichtung wechseln; setzt seiten/w/h neu. auto_quer: Bild ist breiter als hoch. */
struct druck_job {
    char titel[48];
    int seiten, w, h;
    druck_seite_fn fn; void* ctx;
    int (*gueltig)(void* ctx);
    void (*frei)(void* ctx);
    int (*relayout)(struct druck_job* j, const struct druck_opt* o);
    int auto_quer;
    const uint8_t* roh; uint32_t roh_n;   /* Originaldokument (PDF), wenn der Auftrag unveraendert daraus besteht; gehoert ctx */
};
int  druck_job_senden(const struct druck_job* j, const struct druck_opt* o, int ziel, char* m, int max);
int  druck_job_vorschau(const struct druck_job* j, int nr, const struct druck_opt* o, uint32_t* out, int bw, int bh);
/* wie druck_job_text, mit Zeichen-Attributen (1 fett, 2 kursiv, 4 gross; je Byte) und Absatz-Ausrichtung (0 links, 1 Mitte, 2 rechts) */
int  druck_job_text_fmt(struct druck_job* j, const char* titel, const char* text, int len, const uint8_t* attrib, const uint8_t* groesse, const uint8_t* ausricht, int nabs, int proportional);
int  druck_job_text(struct druck_job* j, const char* titel, const char* text, int len, int proportional);
void druck_job_frei(struct druck_job* j);
#endif
