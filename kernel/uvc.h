/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef UVC_H
#define UVC_H

#include <stdint.h>
#include "usb.h"

/*
 * USB-Video-Class-Kamera (UVC 1.0/1.1/1.5, Webcams) — Bildstrom fuer Programme (KAMERA.ELF).
 *
 * Unterstuetzt: Formate MJPEG und unkomprimiertes YUY2 (YUYV 4:2:2), alle vom Geraet gemeldeten
 * Aufloesungen/Bildraten, Isochron-Streaming an xHCI (High-Speed- und SuperSpeed-Kameras).
 * Bis zu zwei Kameras (hinten/vorne, nach USB-Anschluss unterschieden); es streamt immer nur eine.
 * NICHT: Bulk-Streaming-Kameras, H.264/Frame-Based, Helligkeit/Fokus/Zoom-Regler, das Mikrofon der Kamera
 * (USB-Audio-Aufnahme), EHCI/OHCI/UHCI (keine Isochron-IN-Unterstuetzung dort).
 */

#define UVC_FMT_MJPEG 1
#define UVC_FMT_YUY2  2

struct uvc_modus_info {
    uint32_t w, h;
    uint32_t format;          /* UVC_FMT_* */
    uint32_t n_fps;           /* 1..6 */
    uint32_t fps[6];          /* absteigend sortiert */
};

#define KAM_MAX    2
#define KAM_HINTEN 0
#define KAM_VORNE  1
struct uvc_info {             /* wie struct kam_info in userlib/w95lib.h */
    int32_t rolle, anzahl, aktiv, standard, spiegel, hat_mikro;
    char name[48];
};
int  uvc_anzahl(void);
int  uvc_info(int rolle, struct uvc_info* o);        /* -1 = keine Kamera in dieser Rolle */
int  uvc_waehlen(int rolle);                         /* fuer den aufrufenden Prozess; stoppt den Strom der anderen */
int  uvc_vertauschen(void);                          /* 0 gespeichert, 1 gilt ohne Speichern, -1 keine Kamera */
int  uvc_spiegel_setzen(int rolle, int an);
int  uvc_standard_lesen(void);
int  uvc_standard_setzen(int rolle);
uint8_t uvc_adresse(int andere);                     /* USB-Adresse der gewaehlten bzw. anderen Kamera, 0 = keine */
void uvc_prozess_ende(uint64_t cr3);

int  uvc_geraet_pruefen(struct usb_geraet* g);      /* 1 = uebernommen */
void uvc_geraet_entfernt(struct usb_geraet* g);
void uvc_tick(void);                                /* aus der Hauptschleife: Pakete abholen, Bilder zusammensetzen */

int  uvc_verfuegbar(void);
const char* uvc_name(void);
int  uvc_modus_anzahl(void);
int  uvc_modus_lesen(int i, struct uvc_modus_info* m);   /* 0 = ok, -1 = kein solcher Modus */
int  uvc_oeffnen(int modus, int fps);               /* 0 = ok, <0 Fehler */
void uvc_schliessen(void);
/* Neuestes Bild kopieren, falls seine Nummer > *seq. Rueckgabe: Bytes (0 = nichts Neues, <0 Fehler).
 * Setzt *seq, *format, *w, *h. */
int  uvc_bild(void* ziel, uint32_t max, uint32_t* seq, uint32_t* format, uint32_t* w, uint32_t* h);
uint32_t uvc_verworfen(void);                       /* Diagnose: verworfene (defekte) Bilder seit dem Oeffnen */

#endif
