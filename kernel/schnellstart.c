/* SPDX-License-Identifier: MPL-2.0
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "schnellstart.h"
#include "framebuffer.h"
#include "wm.h"
#include "config.h"
#include "string.h"
#include "programme.h"
#include "elf.h"
#include "konten.h"
#include "profil.h"
#include "pe_icon.h"

#define SQ_X0      (54 + 6)      /* rechts neben dem Start-Knopf (START_BTN_W = 54 in wm.c) */
#define SQ_ZELLE   22
#define SQ_GRIFF   6
#define SQ_ICON    16

static struct schnell_eintrag eintraege[SCHNELL_MAX];
static int anzahl = 0;
static int sichtbar = 1;

static void kopie(char* ziel, int max, const char* q) {
    int i = 0; while (q && q[i] && i < max - 1) { ziel[i] = q[i]; i++; } ziel[i] = 0;
}

void schnellstart_speichern(void) {
    const char* wer = konten_aktueller_benutzer();
    if (wer && wer[0]) profil_speichern(wer);
}

void schnellstart_standard(void) {
    anzahl = 0; sichtbar = 1;
    schnellstart_hinzufuegen(SQ_PROGRAMM, "Explorer", "Explorer");
    schnellstart_hinzufuegen(SQ_PROGRAMM, "Browser", "Browser");
    schnellstart_hinzufuegen(SQ_DESKTOP, "Desktop anzeigen", "");
}

int  schnellstart_anzahl(void) { return anzahl; }
const struct schnell_eintrag* schnellstart_eintrag(int i) { return (i >= 0 && i < anzahl) ? &eintraege[i] : 0; }
int  schnellstart_sichtbar(void) { return sichtbar; }
void schnellstart_sichtbar_setzen(int an) { sichtbar = an ? 1 : 0; wm_mark_dirty(); schnellstart_speichern(); }

int schnellstart_hinzufuegen(int art, const char* name, const char* ziel) {
    if (art < SQ_PROGRAMM || art > SQ_DESKTOP || !name || !name[0]) return -1;
    if (art != SQ_DESKTOP && (!ziel || !ziel[0])) return -1;
    for (int i = 0; i < anzahl; i++)                        /* kein Doppeleintrag */
        if (eintraege[i].art == art && strcmp(eintraege[i].ziel, ziel ? ziel : "") == 0) { sichtbar = 1; wm_mark_dirty(); return 1; }
    if (anzahl >= SCHNELL_MAX) return 0;
    eintraege[anzahl].art = art;
    kopie(eintraege[anzahl].name, SCHNELL_NAME, name);
    kopie(eintraege[anzahl].ziel, SCHNELL_ZIEL, ziel ? ziel : "");
    anzahl++;
    sichtbar = 1;
    wm_mark_dirty();
    return 1;
}

static void entfernen(int i) {
    if (i < 0 || i >= anzahl) return;
    for (int k = i; k < anzahl - 1; k++) eintraege[k] = eintraege[k + 1];
    anzahl--;
    wm_mark_dirty();
    schnellstart_speichern();
}

/* ─── Zeichnen ─── */
static uint32_t griff_x_ende(void) { return SQ_X0 + SQ_GRIFF + (uint32_t)anzahl * SQ_ZELLE; }

uint32_t schnellstart_breite(void) {
    if (!sichtbar) return 0;
    return SQ_GRIFF + (uint32_t)anzahl * SQ_ZELLE + SQ_GRIFF + 2;
}

static void griff(uint32_t x, uint32_t ty) {      /* senkrechter Griff: zwei erhabene Linien wie bei Windows 98 */
    fb_draw_vline(x, ty + 4, 28 - 8, 0x00FFFFFF);
    fb_draw_vline(x + 1, ty + 4, 28 - 8, 0x00808080);
    fb_draw_vline(x + 3, ty + 4, 28 - 8, 0x00FFFFFF);
    fb_draw_vline(x + 4, ty + 4, 28 - 8, 0x00808080);
}

static uint32_t farbe_fuer(const char* s) {
    static const uint32_t pal[] = { 0x00000080, 0x00006060, 0x00800000, 0x00606000, 0x00600060, 0x00004080 };
    uint32_t h = 7; while (*s) h = h * 31 + (uint8_t)*s++;
    return pal[h % 6];
}

static void symbol(uint32_t x, uint32_t y, const struct schnell_eintrag* e) {
    if (e->art == SQ_DESKTOP) {                    /* Schreibtisch mit Stift */
        fb_fill_rect(x + 1, y + 1, 14, 11, 0x00008080);
        fb_draw_rect(x + 1, y + 1, 14, 11, 0x00000000);
        fb_fill_rect(x + 5, y + 12, 6, 2, 0x00808080);
        fb_fill_rect(x + 3, y + 14, 10, 1, 0x00808080);
        fb_fill_rect(x + 3, y + 3, 4, 4, 0x00FFFFFF);
        fb_draw_rect(x + 3, y + 3, 4, 4, 0x00000000);
        return;
    }
    if (e->art == SQ_PROGRAMM && strcmp(e->ziel, "Explorer") == 0) {   /* Ordner */
        fb_fill_rect(x + 1, y + 3, 6, 2, 0x0000CCFF);
        fb_fill_rect(x + 1, y + 4, 14, 10, 0x0000DDFF);
        fb_draw_rect(x + 1, y + 4, 14, 10, 0x00008080);
        return;
    }
    if (e->art == SQ_PROGRAMM && strcmp(e->ziel, "Browser") == 0) {    /* Kugel */
        fb_fill_rect(x + 2, y + 2, 12, 12, 0x00FF8000);
        fb_fill_rect(x + 3, y + 3, 10, 10, 0x000060D0);
        fb_fill_rect(x + 5, y + 5, 4, 3, 0x0000A000);
        fb_fill_rect(x + 9, y + 8, 3, 3, 0x0000A000);
        fb_draw_rect(x + 2, y + 2, 12, 12, 0x00000000);
        return;
    }
    if (e->art == SQ_PROGRAMM && strcmp(e->ziel, "Eingabeaufforderung") == 0) {
        fb_fill_rect(x + 1, y + 2, 14, 12, 0x00000000);
        fb_draw_rect(x + 1, y + 2, 14, 12, 0x00C0C0C0);
        fb_draw_hline(x + 3, y + 6, 4, 0x00C0C0C0);
        fb_draw_hline(x + 3, y + 9, 3, 0x00C0C0C0);
        return;
    }
    if (e->art == SQ_ELF && pe_icon_ist_exe(e->ziel)) {                 /* Windows-Programm: eigenes Symbol aus der .EXE */
        const uint32_t* px = pe_icon_16(e->ziel);
        if (px) { pe_icon_zeichnen(px, 16, (int32_t)x, (int32_t)y); return; }
    }
    /* allgemein: kleines Fenster, Titelleistenfarbe je Name */
    fb_fill_rect(x + 1, y + 2, 14, 12, 0x00C0C0C0);
    fb_draw_rect(x + 1, y + 2, 14, 12, 0x00000000);
    fb_fill_rect(x + 2, y + 3, 12, 3, farbe_fuer(e->name));
    fb_fill_rect(x + 2, y + 7, 12, 6, 0x00FFFFFF);
    fb_draw_hline(x + 4, y + 9, 7, 0x00808080);
    fb_draw_hline(x + 4, y + 11, 5, 0x00808080);
}

void schnellstart_zeichnen(uint32_t ty) {
    if (!sichtbar) return;
    griff(SQ_X0, ty);
    for (int i = 0; i < anzahl; i++)
        symbol(SQ_X0 + SQ_GRIFF + (uint32_t)i * SQ_ZELLE + 2, ty + (28 - SQ_ICON) / 2, &eintraege[i]);
    griff(griff_x_ende(), ty);
}

/* ─── Treffer ─── */
static int treffer(int32_t mx, int32_t my, uint32_t ty) {
    if (!sichtbar) return -1;
    if (my < (int32_t)(ty + 2) || my >= (int32_t)(ty + 28 - 2)) return -1;
    int32_t rel = mx - (int32_t)(SQ_X0 + SQ_GRIFF);
    if (rel < 0) return -1;
    int i = rel / SQ_ZELLE;
    return (i >= 0 && i < anzahl) ? i : -1;
}

static void starten(int i) {
    if (i < 0 || i >= anzahl) return;
    const struct schnell_eintrag* e = &eintraege[i];
    if (e->art == SQ_PROGRAMM) { programme_starten_nach_name(e->ziel); return; }
    if (e->art == SQ_DESKTOP) { wm_desktop_anzeigen(); return; }
    int r = programm_run_elf(e->ziel);
    if (r == ELF_ERR_ABGESICHERT) programm_hinweis_open(e->name, "Im Abgesicherten/Offline-Modus koennen", "keine Benutzerprogramme gestartet werden.", "");
    else if (r < 0) programm_hinweis_open(e->name, "Das Programm liess sich nicht starten.", elf_fehlertext(r), "");
}

int schnellstart_klick(int32_t mx, int32_t my, uint32_t ty) {
    int i = treffer(mx, my, ty);
    if (i < 0) return 0;
    starten(i);
    return 1;
}

#define SQK_OEFFNEN   1
#define SQK_ENTFERNEN 2
static int kontext_index = -1;
static void kontext_gewaehlt(int id) {
    if (id == SQK_OEFFNEN) starten(kontext_index);
    else if (id == SQK_ENTFERNEN) entfernen(kontext_index);
}

int schnellstart_rechtsklick(int32_t mx, int32_t my, uint32_t ty) {
    int i = treffer(mx, my, ty);
    if (i < 0) return 0;
    kontext_index = i;
    static struct wm_kontext_item menue[4];
    menue[0].label = eintraege[i].name; menue[0].id = 0; menue[0].enabled = 0;
    menue[1].label = "-";               menue[1].id = 0; menue[1].enabled = 0;
    menue[2].label = "Oeffnen";         menue[2].id = SQK_OEFFNEN;   menue[2].enabled = 1;
    menue[3].label = "Entfernen";       menue[3].id = SQK_ENTFERNEN; menue[3].enabled = 1;
    wm_kontext_open(mx, my, menue, 4, kontext_gewaehlt);
    return 1;
}

/* ─── Profil: SCHNELL.DAT ─── */
static void schluessel(char* out, int max, int i, const char* feld) {
    const char* p = "SCHNELL_"; int n = 0;
    while (p[n] && n < max - 1) { out[n] = p[n]; n++; }
    if (i >= 10 && n < max - 1) out[n++] = (char)('0' + i / 10);
    if (n < max - 1) out[n++] = (char)('0' + i % 10);
    if (n < max - 1) out[n++] = '_';
    for (int k = 0; feld[k] && n < max - 1; k++) out[n++] = feld[k];
    out[n] = 0;
}
static void zahl_text(char* out, int v) { out[0] = (char)('0' + v / 10 % 10); out[1] = (char)('0' + v % 10); out[2] = 0; if (v < 10) { out[0] = out[1]; out[1] = 0; } }

void schnellstart_in_config(struct config_datei* cfg) {
    char z[4];
    config_setzen(cfg, "SCHNELL_SICHTBAR", sichtbar ? "1" : "0");
    zahl_text(z, anzahl); config_setzen(cfg, "SCHNELL_ANZAHL", z);
    for (int i = 0; i < anzahl; i++) {
        char k[32];
        zahl_text(z, eintraege[i].art);
        schluessel(k, sizeof k, i, "ART");  config_setzen(cfg, k, z);
        schluessel(k, sizeof k, i, "NAME"); config_setzen(cfg, k, eintraege[i].name);
        schluessel(k, sizeof k, i, "ZIEL"); config_setzen(cfg, k, eintraege[i].ziel);
    }
}

void schnellstart_aus_config(const struct config_datei* cfg) {
    const char* a = config_wert(cfg, "SCHNELL_ANZAHL");
    if (!a) { schnellstart_standard(); return; }       /* Profil ohne Schnellstart-Angaben: Vorgabe */
    int n = 0; while (*a >= '0' && *a <= '9') n = n * 10 + (*a++ - '0');
    if (n > SCHNELL_MAX) n = SCHNELL_MAX;
    anzahl = 0;
    const char* sb = config_wert(cfg, "SCHNELL_SICHTBAR");
    sichtbar = !(sb && sb[0] == '0');
    for (int i = 0; i < n; i++) {
        char k[32];
        schluessel(k, sizeof k, i, "ART");  const char* art = config_wert(cfg, k);
        schluessel(k, sizeof k, i, "NAME"); const char* name = config_wert(cfg, k);
        schluessel(k, sizeof k, i, "ZIEL"); const char* ziel = config_wert(cfg, k);
        if (!art || !name) continue;
        int av = *art - '0';
        if (av < SQ_PROGRAMM || av > SQ_DESKTOP) continue;
        eintraege[anzahl].art = av;
        kopie(eintraege[anzahl].name, SCHNELL_NAME, name);
        kopie(eintraege[anzahl].ziel, SCHNELL_ZIEL, ziel ? ziel : "");
        anzahl++;
    }
}
