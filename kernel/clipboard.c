/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "clipboard.h"
#include "heap.h"
#include "string.h"
#include "zeichensatz.h"
#include "widgets.h"
#include "keyboard.h"
#include "timer.h"

/*
 * Siehe clipboard.h. Ein einziger statischer Zustand fuer den
 * ganzen Kernel — genau wie bei einem echten Betriebssystem gibt es
 * nur EINE Zwischenablage, nicht eine pro Fenster.
 *
 * Kein Sperrmechanismus (kein Lock): Maus-/Tastatur-Ereignisse und
 * damit auch alle Aufrufe hierher laufen ausschliesslich aus der
 * Hauptschleife (kernel.c), nie aus einem Interrupt-Handler direkt
 * und nie aus einem anderen Task heraus — siehe wm_handle_mouse()/
 * wm_handle_key(). Passt zum Rest des Fenstersystems, das ebenfalls
 * ohne Sperren auskommt.
 */

enum clipboard_typ { CLIPBOARD_LEER = 0, CLIPBOARD_TEXT, CLIPBOARD_BILD, CLIPBOARD_DATEI };

static enum clipboard_typ typ = CLIPBOARD_LEER;
static char* text_puffer = 0;
static char* utf8_puffer = 0;   /* Nov 2026: derselbe Text als UTF-8 (Browser); text_puffer bleibt Latin-1 fuer die uebrigen Programme */
static uint32_t* bild_puffer = 0;
static int32_t bild_breite = 0;
static int32_t bild_hoehe = 0;

/* Datei/Ordner-Liste — statisches Array statt kmalloc: die
 * Obergrenze (CLIPBOARD_DATEI_MAX) ist klein genug, dass sich
 * dynamisches Nachfassen pro Eintrag nicht lohnt, und erspart uns
 * die Fehlerpfade fuer "mitten in der Liste ist der Speicher voll". */
struct clipboard_datei_eintrag {
    char pfad[260];
    char name[256];
    int  ist_ordner;
};
static struct clipboard_datei_eintrag datei_liste[CLIPBOARD_DATEI_MAX];
static int datei_anzahl = 0;
static int datei_ausschneiden = 0;

static void clipboard_intern_leeren(void) {
    if (text_puffer) { kfree(text_puffer); text_puffer = 0; }
    if (utf8_puffer) { kfree(utf8_puffer); utf8_puffer = 0; }
    if (bild_puffer) { kfree(bild_puffer); bild_puffer = 0; }
    typ = CLIPBOARD_LEER;
    bild_breite = 0;
    bild_hoehe = 0;
    datei_anzahl = 0;
    datei_ausschneiden = 0;
}

void clipboard_leeren(void) {
    clipboard_intern_leeren();
}

void clipboard_text_setzen(const char* text) {
    clipboard_intern_leeren();
    if (!text) return;

    size_t len = strlen(text);
    text_puffer = (char*)kmalloc(len + 1);
    if (!text_puffer) return;   /* Speicher voll — Zwischenablage bleibt leer */

    for (size_t i = 0; i <= len; i++) text_puffer[i] = text[i];
    typ = CLIPBOARD_TEXT;
}

const char* clipboard_text_lesen(void) {
    return (typ == CLIPBOARD_TEXT) ? text_puffer : 0;
}

/* UTF-8-Text (Browser): die uebrigen Programme bekommen ihn als Latin-1 (nicht darstellbare Zeichen ersetzt) */
void clipboard_text_setzen_utf8(const char* text) {
    clipboard_intern_leeren();
    if (!text) return;
    size_t len = strlen(text);
    char* l1 = (char*)kmalloc(len + 1);
    char* u8 = (char*)kmalloc(len + 1);
    if (!l1 || !u8) { if (l1) kfree(l1); if (u8) kfree(u8); return; }
    zs_utf8_nach_latin1(text, l1, (int)len + 1);
    memcpy(u8, text, len + 1);
    text_puffer = l1; utf8_puffer = u8; typ = CLIPBOARD_TEXT;
}
/* Text als UTF-8: das Original, wenn er aus dem Browser kam, sonst aus Latin-1 umgesetzt (einmal, dann gemerkt) */
const char* clipboard_text_lesen_utf8(void) {
    if (typ != CLIPBOARD_TEXT || !text_puffer) return 0;
    if (utf8_puffer) return utf8_puffer;
    size_t len = strlen(text_puffer);
    utf8_puffer = (char*)kmalloc(len * 3 + 1);
    if (!utf8_puffer) return text_puffer;
    zs_latin1_nach_utf8(text_puffer, utf8_puffer, (int)(len * 3 + 1));
    return utf8_puffer;
}

int clipboard_ist_text(void) {
    return typ == CLIPBOARD_TEXT;
}

void clipboard_bild_setzen(const uint32_t* quelle, int32_t stride,
                           int32_t x0, int32_t y0,
                           int32_t breite, int32_t hoehe) {
    clipboard_intern_leeren();
    if (!quelle || breite <= 0 || hoehe <= 0) return;

    bild_puffer = (uint32_t*)kmalloc((size_t)breite * (size_t)hoehe * sizeof(uint32_t));
    if (!bild_puffer) return;   /* Speicher voll — Zwischenablage bleibt leer */

    for (int32_t y = 0; y < hoehe; y++) {
        for (int32_t x = 0; x < breite; x++) {
            bild_puffer[y * breite + x] = quelle[(y0 + y) * stride + (x0 + x)];
        }
    }
    bild_breite = breite;
    bild_hoehe = hoehe;
    typ = CLIPBOARD_BILD;
}

const uint32_t* clipboard_bild_lesen(int32_t* breite, int32_t* hoehe) {
    if (typ != CLIPBOARD_BILD) return 0;
    if (breite) *breite = bild_breite;
    if (hoehe) *hoehe = bild_hoehe;
    return bild_puffer;
}

int clipboard_ist_bild(void) {
    return typ == CLIPBOARD_BILD;
}

void clipboard_dateien_start(int ausschneiden) {
    clipboard_intern_leeren();
    datei_anzahl = 0;
    datei_ausschneiden = ausschneiden ? 1 : 0;
    typ = CLIPBOARD_DATEI;
}

int clipboard_datei_hinzufuegen(const char* voller_pfad, const char* name,
                                int ist_ordner) {
    if (typ != CLIPBOARD_DATEI) return -1;   /* clipboard_dateien_start() fehlt */
    if (!voller_pfad || !name) return -1;
    if (datei_anzahl >= CLIPBOARD_DATEI_MAX) return -1;

    struct clipboard_datei_eintrag* e = &datei_liste[datei_anzahl];
    strcpy(e->pfad, voller_pfad);
    strcpy(e->name, name);
    e->ist_ordner = ist_ordner ? 1 : 0;
    datei_anzahl++;
    return 0;
}

int clipboard_datei_anzahl(void) {
    return (typ == CLIPBOARD_DATEI) ? datei_anzahl : 0;
}

const char* clipboard_datei_pfad(int index) {
    if (typ != CLIPBOARD_DATEI || index < 0 || index >= datei_anzahl) return 0;
    return datei_liste[index].pfad;
}

const char* clipboard_datei_name(int index) {
    if (typ != CLIPBOARD_DATEI || index < 0 || index >= datei_anzahl) return 0;
    return datei_liste[index].name;
}

int clipboard_datei_ist_ordner(int index) {
    if (typ != CLIPBOARD_DATEI || index < 0 || index >= datei_anzahl) return 0;
    return datei_liste[index].ist_ordner;
}

int clipboard_datei_ist_ausschneiden(void) {
    return (typ == CLIPBOARD_DATEI) ? datei_ausschneiden : 0;
}

int clipboard_ist_datei(void) {
    return typ == CLIPBOARD_DATEI && datei_anzahl > 0;
}

/* Anbindung der Textfelder (widgets.c) an Tastatur und Zwischenablage im Kernel */
int wg_hook_mods(void) { return (keyboard_ctrl_gehalten() ? 1 : 0) | (keyboard_shift_gehalten() ? 2 : 0); }
uint64_t wg_hook_ticks(void) { return timer_get_ticks(); }
void wg_hook_zw_setzen(const char* t) { clipboard_text_setzen(t); }
const char* wg_hook_zw_lesen(void) { return clipboard_ist_text() ? clipboard_text_lesen() : 0; }
