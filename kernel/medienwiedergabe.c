/* SPDX-License-Identifier: MPL-2.0
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "medienwiedergabe.h"
#include "wav.h"
#include "wm.h"
#include "widgets.h"
#include "framebuffer.h"
#include "dialog.h"
#include "task.h"
#include "string.h"
#include "vfs.h"

/* Siehe medienwiedergabe.h fuer die Einordnung. */

#define MW_W 320
#define MW_H 140

enum mw_status {
    MW_LEER = 0,     /* noch keine Datei gewaehlt */
    MW_BEREIT,       /* Datei gewaehlt, steht am Anfang */
    MW_SPIELT,
    MW_PAUSE,
    MW_FERTIG,       /* bis zum Ende durchgelaufen */
    MW_FEHLER,
};

static int mw_win_id = -1;
WM_ID_REG(mw_win_id)
static char mw_pfad[VFS_MAX_PATH] = "";
static char mw_dateiname[64] = "";     /* nur der Anzeigename, ohne Pfad */
static char mw_fehlertext[64] = "";

static struct wav_wiedergabe mw_wg;
static uint32_t mw_dauer_ms = 0;       /* per wav_info() beim Oeffnen ermittelt */

/* enum mw_status, aber als int: von der Hintergrund-Task UND dem
 * Klick-Handler geschrieben, "volatile" waere hier zwar sauberer,
 * aber im Rest dieses Kernels (siehe scandisk_laeuft in programme.c)
 * wird bei genau diesem Task-Kommunikations-Muster bewusst darauf
 * verzichtet — ein int ist auf x86-64 ohnehin atomar lesbar. */
static int mw_status = MW_LEER;
static int mw_soll_pause = 0;
static int mw_soll_stop = 0;
static int mw_task_laeuft = 0;

/* Kleine gebundene Kopie — siehe systemklaenge.c fuer dieselbe
 * Ueberlegung (string.h hat kein strncpy()). */
static void text_gebunden_kopieren(char* ziel, const char* quelle, int max) {
    int i = 0;
    if (quelle) {
        while (quelle[i] && i < max - 1) { ziel[i] = quelle[i]; i++; }
    }
    ziel[i] = 0;
}

static void mw_dateiname_aus_pfad(void) {
    const char* letzter = mw_pfad;
    for (const char* p = mw_pfad; *p; p++) {
        if (*p == '\\' || *p == '/') letzter = p + 1;
    }
    text_gebunden_kopieren(mw_dateiname, letzter, (int)sizeof(mw_dateiname));
}

/* mm:ss — laenger als 99:59 kommt bei Systemklaengen/kurzen Stuecken
 * praktisch nicht vor; wird dann einfach auf 99:59 gedeckelt statt
 * die Anzeige zu verzerren. */
static void mw_zeit_formatieren(uint32_t ms, char* out) {
    uint32_t sek = ms / 1000u;
    uint32_t min = sek / 60u;
    sek = sek % 60u;
    if (min > 99) { min = 99; sek = 59; }
    out[0] = (char)('0' + (min / 10));
    out[1] = (char)('0' + (min % 10));
    out[2] = ':';
    out[3] = (char)('0' + (sek / 10));
    out[4] = (char)('0' + (sek % 10));
    out[5] = 0;
}

static void mw_hintergrund_entry(void) {
    for (;;) {
        if (mw_soll_stop) break;
        if (mw_soll_pause) { task_yield(); continue; }
        int r = wav_wiedergabe_schritt(&mw_wg);
        if (r == 0) break;
    }
    wav_wiedergabe_schliessen(&mw_wg);
    mw_status = mw_soll_stop ? MW_BEREIT : MW_FERTIG;
    mw_soll_stop = 0;
    mw_soll_pause = 0;
    mw_task_laeuft = 0;
    task_exit();
}

/* Gemeinsamer Kern fuer "Datei..."-Knopf UND den Explorer-
 * Doppelklick-Weg (programm_medienwiedergabe_open_pfad(), fuer .WAV-
 * Dateien, siehe explorer.c). */
static void mw_datei_laden(const char* pfad) {
    /* Falls gerade etwas laeuft: stoppen und auf das Schliessen
     * warten waere hier unnoetig kompliziert (Callback kann nicht
     * blockieren, siehe dialog.h) — ein Dateiwechsel waehrend der
     * Wiedergabe ist ohnehin ein seltener Sonderfall. Einfacher,
     * ehrlicher Weg: Wechsel erst erlauben, wenn nichts mehr laeuft. */
    if (mw_task_laeuft) return;

    text_gebunden_kopieren(mw_pfad, pfad, (int)sizeof(mw_pfad));
    mw_dateiname_aus_pfad();

    uint32_t dauer = 0;
    enum wav_fehler f = wav_info(mw_pfad, &dauer);
    if (f != WAV_OK) {
        mw_status = MW_FEHLER;
        const char* txt = "Datei nicht lesbar.";
        switch (f) {
            case WAV_FEHLER_FORMAT:    txt = "Kein gueltiges WAV-Format."; break;
            case WAV_FEHLER_NICHT_PCM: txt = "Keine PCM-Daten (z.B. komprimiert)."; break;
            case WAV_FEHLER_BITTIEFE:  txt = "Nicht 16 Bit."; break;
            default: break;
        }
        text_gebunden_kopieren(mw_fehlertext, txt, (int)sizeof(mw_fehlertext));
        mw_dauer_ms = 0;
        wm_mark_dirty();
        return;
    }

    mw_dauer_ms = dauer;
    mw_status = MW_BEREIT;
    wm_mark_dirty();
}

static void mw_oeffnen_callback(int bestaetigt, const char* pfad) {
    if (!bestaetigt) return;
    mw_datei_laden(pfad);
}

static void mw_datei_oeffnen(void) {
    dialog_datei_oeffnen("*.WAV", mw_oeffnen_callback);
}

static void mw_abspielen(void) {
    if (mw_status == MW_BEREIT || mw_status == MW_FERTIG) {
        if (mw_task_laeuft) return;   /* sollte nicht vorkommen, siehe Status-Uebergaenge */
        enum wav_fehler f = wav_wiedergabe_oeffnen(&mw_wg, mw_pfad);
        if (f != WAV_OK) {
            mw_status = MW_FEHLER;
            const char* txt = (f == WAV_FEHLER_HARDWARE) ? "Keine Audio-Hardware verfuegbar." : "Datei kann nicht mehr geoeffnet werden.";
            text_gebunden_kopieren(mw_fehlertext, txt, (int)sizeof(mw_fehlertext));
            return;
        }
        mw_soll_pause = 0;
        mw_soll_stop = 0;
        int tid = task_create_kernel("mw_bg", mw_hintergrund_entry);
        if (tid < 0) {
            wav_wiedergabe_schliessen(&mw_wg);
            mw_status = MW_FEHLER;
            text_gebunden_kopieren(mw_fehlertext, "Kein freier Task-Platz.", (int)sizeof(mw_fehlertext));
            return;
        }
        mw_task_laeuft = 1;
        mw_status = MW_SPIELT;
    } else if (mw_status == MW_PAUSE) {
        mw_soll_pause = 0;
        mw_status = MW_SPIELT;
    }
}

static void mw_pausieren(void) {
    if (mw_status == MW_SPIELT) {
        mw_soll_pause = 1;
        mw_status = MW_PAUSE;
    }
}

static void mw_stoppen(void) {
    if (mw_status == MW_SPIELT || mw_status == MW_PAUSE) {
        mw_soll_stop = 1;
        mw_soll_pause = 0;   /* Task muss weiterlaufen koennen, um
                              * soll_stop zu bemerken — sonst bleibt
                              * sie im pausierten task_yield() haengen */
    }
}

static const char* mw_status_text(void) {
    switch (mw_status) {
        case MW_LEER:   return "Keine Datei geoeffnet.";
        case MW_BEREIT: return "Bereit.";
        case MW_SPIELT: return "Wird abgespielt...";
        case MW_PAUSE:  return "Angehalten.";
        case MW_FERTIG: return "Fertig.";
        case MW_FEHLER: return mw_fehlertext;
        default:        return "";
    }
}

static void mw_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    (void)id; (void)h;
    fb_fill_rect(x, y, w, h, WG_HINTERGRUND);

    wg_text(x + 8, y + 8, mw_dateiname[0] ? mw_dateiname : "(keine Datei)", 0);
    wg_text(x + 8, y + 24, mw_status_text(), mw_status == MW_FEHLER ? 0 : 1);

    /* Fortschrittsbalken — sunken-Rahmen + Fuellrechteck, gleiches
     * Grundprinzip wie der Akkustand-Balken (wm.c), nur horizontal
     * ueber die volle Breite. */
    int32_t bx = x + 8, by = y + 48;
    uint32_t bw = w - 16, bh = 16;
    fb_draw_bevel_sunken(bx, by, bw, bh);

    uint32_t position_ms = (mw_status == MW_SPIELT || mw_status == MW_PAUSE)
                               ? wav_wiedergabe_position_ms(&mw_wg)
                               : (mw_status == MW_FERTIG ? mw_dauer_ms : 0);
    uint32_t prozent = (mw_dauer_ms > 0) ? (position_ms * 100u) / mw_dauer_ms : 0;
    if (prozent > 100) prozent = 100;
    uint32_t fuell = ((bw - 4) * prozent) / 100u;
    if (fuell > 0) fb_fill_rect(bx + 2, by + 2, fuell, bh - 4, 0x00000080);

    char zeit_akt[6], zeit_ges[6];
    mw_zeit_formatieren(position_ms, zeit_akt);
    mw_zeit_formatieren(mw_dauer_ms, zeit_ges);
    char zeile[16];
    int p = 0;
    for (int i = 0; zeit_akt[i]; i++) zeile[p++] = zeit_akt[i];
    zeile[p++] = ' '; zeile[p++] = '/'; zeile[p++] = ' ';
    for (int i = 0; zeit_ges[i]; i++) zeile[p++] = zeit_ges[i];
    zeile[p] = 0;
    wg_text(x + 8, y + 68, zeile, 1);

    int32_t by2 = y + (int32_t)h - 12 - WG_KNOPF_H;
    wg_knopf(x + 8,   by2, 70, WG_KNOPF_H, "Datei...",   0, 1);
    wg_knopf(x + 84,  by2, 70, WG_KNOPF_H, "Abspielen",  0, mw_status == MW_BEREIT || mw_status == MW_FERTIG || mw_status == MW_PAUSE);
    wg_knopf(x + 160, by2, 70, WG_KNOPF_H, "Pause",      0, mw_status == MW_SPIELT);
    wg_knopf(x + 236, by2, 70, WG_KNOPF_H, "Stopp",      0, mw_status == MW_SPIELT || mw_status == MW_PAUSE);
}

static void mw_event(int id, int type, int p1, int p2) {
    if (type == WM_EVENT_CLOSE) {
        /* Laufende Wiedergabe beim Schliessen sauber stoppen, statt
         * die Hintergrund-Task auf eine verschwundene Anzeige weiter
         * schreiben zu lassen (die Task greift nur auf eigene
         * statische Daten zu, das waere technisch ungefaehrlich, aber
         * unnoetig — kein Grund, sie weiterlaufen zu lassen). */
        if (mw_status == MW_SPIELT || mw_status == MW_PAUSE) mw_stoppen();
        wm_destroy_window(id);
        mw_win_id = -1;
        return;
    }
    if (type != WM_EVENT_CLICK) return;

    int32_t ox, oy;
    wm_client_offset(id, &ox, &oy);
    int32_t rx = p1 - ox, ry = p2 - oy;
    int32_t cx, cy; uint32_t cw, ch;
    wm_get_client_rect(id, &cx, &cy, &cw, &ch);
    (void)cx; (void)cy;

    int32_t by2 = (int32_t)ch - 12 - WG_KNOPF_H;
    if (wg_knopf_getroffen(8, by2, 70, WG_KNOPF_H, rx, ry))   { mw_datei_oeffnen(); wm_mark_dirty(); return; }
    if (wg_knopf_getroffen(84, by2, 70, WG_KNOPF_H, rx, ry))  { mw_abspielen();     wm_mark_dirty(); return; }
    if (wg_knopf_getroffen(160, by2, 70, WG_KNOPF_H, rx, ry)) { mw_pausieren();     wm_mark_dirty(); return; }
    if (wg_knopf_getroffen(236, by2, 70, WG_KNOPF_H, rx, ry)) { mw_stoppen();       wm_mark_dirty(); return; }
    (void)cw;
}

void programm_medienwiedergabe_open(void) {
    if (mw_win_id >= 0) { wm_focus_window(mw_win_id); return; }

    mw_win_id = wm_create_window("Medienwiedergabe", 220, 140, MW_W, MW_H, 0);
    if (mw_win_id >= 0) {
        wm_set_paint_callback(mw_win_id, mw_paint);
        wm_set_event_callback(mw_win_id, mw_event);
    }
}

void programm_medienwiedergabe_open_pfad(const char* pfad) {
    programm_medienwiedergabe_open();
    mw_datei_laden(pfad);
}

void programm_medienwiedergabe_tick(void) {
    if (mw_win_id >= 0 && mw_task_laeuft) wm_mark_dirty();
}
