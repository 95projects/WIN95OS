/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "dialog.h"
#include "schutz.h"
#include "sprache.h"
#include "widgets.h"
#include "vfs.h"
#include "wm.h"
#include "framebuffer.h"
#include "string.h"
#include "timer.h"
#include "konten.h"
#include "profil.h"

/*
 * Siehe dialog.h fuer die Architektur-Begruendung (asynchron statt
 * der im Plan vorgeschlagenen synchronen API).
 */

#define DIALOG_W 320
#define DIALOG_H 320
#define DIALOG_MAX_EINTRAEGE 48

enum dialog_modus { DIALOG_OEFFNEN, DIALOG_SPEICHERN, DIALOG_ORDNER };

struct dialog_eintrag {
    char name[64];
    int  ist_ordner;
};

static int dialog_win_id = -1;
WM_ID_REG(dialog_win_id)
static enum dialog_modus dialog_modus;
static char dialog_ordner[260];
static char dialog_filter[64];   /* z.B. ".TXT" oder ".MP4;.AVI" — nur Endungen, siehe dialog_filter_setzen() */

static struct dialog_eintrag dialog_eintraege[DIALOG_MAX_EINTRAEGE];
static const char* dialog_zeilen[DIALOG_MAX_EINTRAEGE];
static int dialog_anzahl = 0;
static struct wg_liste dialog_liste;

static struct wg_textfeld dialog_dateiname_feld;
static const char* dialog_meldung = "";

static void (*dialog_callback)(int bestaetigt, const char* pfad) = 0;

/* Fuer die Ueberschreiben-Warnung (Warnstufe 1) — der volle Pfad
 * muss ueberleben, bis warnung_pruefen() seinen Callback ruft. */
static char dialog_pending_pfad[280];

/* Doppelklick-Erkennung in der Liste, gleiches Prinzip wie bei den
 * Desktop-Icons (desktop.c). */
static uint64_t dialog_letzter_klick_tick = 0;
static int dialog_letzter_klick_index = -1;

/* ─── Hilfsfunktionen ─── */

static int dialog_text_an(char* buf, int pos, const char* t, int max) {
    t = tr(t);
    while (*t && pos < max - 1) buf[pos++] = *t++;
    buf[pos] = 0;
    return pos;
}

static char dialog_klein(char c) {
    if (c >= 'a' && c <= 'z') return (char)(c - 'a' + 'A');
    return c;
}

/* Nimmt "*.TXT" (oder aehnliches) entgegen und merkt sich nur die
 * Endung (".TXT") fuer den Endungs-Vergleich beim Auflisten. Ein
 * NULL- oder Stern-Filter ("*.*"/"*"/"") heisst "alles anzeigen". */
static void dialog_filter_setzen(const char* filter) {
    dialog_filter[0] = 0;
    if (!filter || !filter[0]) return;

    int n = 0;
    const char* p = filter;
    while (*p) {
        const char* punkt = 0;
        for (; *p && *p != ';'; p++) if (*p == '.') punkt = p;
        if (!punkt || punkt[1] == '*' || punkt[1] == 0 || punkt[1] == ';') { dialog_filter[0] = 0; return; }   /* "*.*" o.ae. -> alles */
        if (n && n < (int)sizeof(dialog_filter) - 1) dialog_filter[n++] = ';';
        for (const char* q = punkt; q < p && n < (int)sizeof(dialog_filter) - 1; q++) dialog_filter[n++] = *q;
        if (*p == ';') p++;
    }
    dialog_filter[n] = 0;
}

static int dialog_endet_auf_filter(const char* name) {
    if (!dialog_filter[0]) return 1;   /* kein Filter -> alles passt */

    int nlen = (int)strlen(name);
    for (const char* f = dialog_filter; *f; ) {
        int flen = 0;
        while (f[flen] && f[flen] != ';') flen++;
        if (flen <= nlen) {
            int i = 0;
            while (i < flen && dialog_klein(name[nlen - flen + i]) == dialog_klein(f[i])) i++;
            if (i == flen) return 1;
        }
        f += flen;
        if (*f == ';') f++;
    }
    return 0;
}

/* "C:\BENUTZER\<angemeldeter Name>\EIGENE" — derselbe Startordner
 * wie "Dokumente" (programm_dokumente_open in programme.c). Faellt
 * auf C:\ zurueck, falls niemand angemeldet ist. */
static void dialog_startordner(char* out, int max) {
    const char* wer = konten_aktueller_benutzer();
    if (!wer[0]) {
        dialog_text_an(out, 0, "C:\\", max);
        return;
    }

    char basis[260];
    profil_ordner_pfad(wer, basis, sizeof(basis));   /* endet mit '\' */
    int pos = dialog_text_an(out, 0, basis, max);
    dialog_text_an(out, pos, "EIGENE", max);
}

static void dialog_liste_aufbauen(void) {
    dialog_anzahl = 0;

    /* ".." nur anbieten, wenn wir nicht schon im Wurzelverzeichnis
     * sind (Pfad ist dann exakt "C:\" o.ae., Laenge 3). */
    if (strlen(dialog_ordner) > 3) {
        int i = 0;
        while (dialog_ordner[i]) i++;
        dialog_eintraege[dialog_anzahl].name[0] = '.';
        dialog_eintraege[dialog_anzahl].name[1] = '.';
        dialog_eintraege[dialog_anzahl].name[2] = 0;
        dialog_eintraege[dialog_anzahl].ist_ordner = 1;
        dialog_anzahl++;
    }

    int dh = vfs_opendir(dialog_ordner);
    if (dh >= 0) {
        struct vfs_dirent eintrag;

        /* Erst Ordner (damit sie oben in der Liste stehen) */
        while (dialog_anzahl < DIALOG_MAX_EINTRAEGE && vfs_readdir(dh, &eintrag) == 0) {
            if (!(eintrag.attributes & 0x10)) continue;
            if (strcmp(eintrag.name, ".") == 0 || strcmp(eintrag.name, "..") == 0) continue;

            int j = 0;
            while (eintrag.name[j] && j < 63) {
                dialog_eintraege[dialog_anzahl].name[j] = eintrag.name[j]; j++;
            }
            dialog_eintraege[dialog_anzahl].name[j] = 0;
            dialog_eintraege[dialog_anzahl].ist_ordner = 1;
            dialog_anzahl++;
        }
        vfs_closedir(dh);
    }

    /* Zweiter Durchlauf: Dateien, die zum Filter passen */
    dh = vfs_opendir(dialog_ordner);
    if (dh >= 0) {
        struct vfs_dirent eintrag;
        while (dialog_anzahl < DIALOG_MAX_EINTRAEGE && vfs_readdir(dh, &eintrag) == 0) {
            if (eintrag.attributes & 0x10) continue;   /* Ordner schon erledigt */
            if (!dialog_endet_auf_filter(eintrag.name)) continue;

            int j = 0;
            while (eintrag.name[j] && j < 63) {
                dialog_eintraege[dialog_anzahl].name[j] = eintrag.name[j]; j++;
            }
            dialog_eintraege[dialog_anzahl].name[j] = 0;
            dialog_eintraege[dialog_anzahl].ist_ordner = 0;
            dialog_anzahl++;
        }
        vfs_closedir(dh);
    }

    for (int i = 0; i < dialog_anzahl; i++) {
        dialog_zeilen[i] = dialog_eintraege[i].name;
    }
    wg_liste_init(&dialog_liste, dialog_zeilen, dialog_anzahl);
    dialog_letzter_klick_index = -1;
    dialog_letzter_klick_tick = 0;
}

/* Baut den Pfad EINE Ebene ueber dialog_ordner (fuer "..") */
static void dialog_ordner_hoch(void) {
    int len = (int)strlen(dialog_ordner);
    /* Abschliessenden Backslash ueberspringen, falls vorhanden */
    if (len > 0 && dialog_ordner[len - 1] == '\\') len--;
    /* Bis zum vorherigen Backslash zurueckgehen */
    while (len > 0 && dialog_ordner[len - 1] != '\\') len--;
    if (len < 3) len = 3;   /* nicht unter "C:\" rutschen */
    dialog_ordner[len] = 0;
}

/* ─── Zeichnen/Ereignisse ─── */

static void dialog_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    (void)id; (void)h;
    fb_fill_rect(x, y, w, h, WG_HINTERGRUND);

    wg_text(x + 8, y + 4, "Suchen in:", 0);
    wg_text(x + 80, y + 4, dialog_ordner, 1);

    wg_liste_zeichnen(&dialog_liste, x + 8, y + 20, w - 16, 150);

    wg_text(x + 8, y + 178, "Dateiname:", 0);
    wg_textfeld_zeichnen(&dialog_dateiname_feld, x + 8, y + 194, w - 16);

    if (dialog_meldung[0]) wg_text(x + 8, y + 222, dialog_meldung, 0);

    const char* haupt_text = (dialog_modus == DIALOG_SPEICHERN) ? "Speichern" : "Oeffnen";
    wg_knopf(x + 60,  y + h - 12 - WG_KNOPF_H, 90, WG_KNOPF_H, haupt_text, 0, 1);
    wg_knopf(x + 170, y + h - 12 - WG_KNOPF_H, 90, WG_KNOPF_H, "Abbrechen", 0, 1);
}

static void dialog_abbrechen(int id) {
    void (*cb)(int, const char*) = dialog_callback;
    wm_destroy_window(id);
    dialog_win_id = -1;
    dialog_callback = 0;
    if (cb) cb(0, "");
}

/* Wird gerufen, sobald eine noetige Ueberschreiben-Warnung
 * beantwortet ist (oder sofort, wenn keine Warnung noetig war). */
static void dialog_speichern_bestaetigt(int bestaetigt) {
    if (!bestaetigt) {
        /* Zurueck zum Dialog, NICHT schliessen — der Nutzer wollte
         * die Datei offenbar doch nicht ueberschreiben. */
        return;
    }

    void (*cb)(int, const char*) = dialog_callback;
    int id = dialog_win_id;
    wm_destroy_window(id);
    dialog_win_id = -1;
    dialog_callback = 0;
    if (cb) cb(1, dialog_pending_pfad);
}

/* Pfad aus angezeigtem Ordner und eingetipptem Namen: "X:\..." gilt wie eingegeben, "\..." auf dem Laufwerk des
 * angezeigten Ordners, sonst relativ zum angezeigten Ordner. Ergebnis in dialog_pending_pfad. */
static void dialog_pfad_aus_eingabe(void) {
    const char* t = dialog_dateiname_feld.text;
    int pos = 0;
    if (t[0] && t[1] == ':') {
        dialog_text_an(dialog_pending_pfad, 0, t, sizeof(dialog_pending_pfad));
        return;
    }
    if (t[0] == '\\') {
        if (dialog_ordner[0] && dialog_ordner[1] == ':') { dialog_pending_pfad[0] = dialog_ordner[0]; dialog_pending_pfad[1] = ':'; pos = 2; }
        dialog_pending_pfad[pos] = 0;
        dialog_text_an(dialog_pending_pfad, pos, t, sizeof(dialog_pending_pfad));
        return;
    }
    pos = dialog_text_an(dialog_pending_pfad, 0, dialog_ordner, sizeof(dialog_pending_pfad));
    if (pos > 0 && dialog_pending_pfad[pos - 1] != '\\') { dialog_pending_pfad[pos++] = '\\'; dialog_pending_pfad[pos] = 0; }
    dialog_text_an(dialog_pending_pfad, pos, t, sizeof(dialog_pending_pfad));
}

/* Ist die Eingabe ein Ordner, zeigt der Dialog ihn an (wie unter Windows), statt ihn als Datei zu nehmen. */
static int dialog_eingabe_ist_ordner(void) {
    struct vfs_dirent de;
    if (vfs_stat(dialog_pending_pfad, &de) != 0 || !(de.attributes & VFS_ATTR_DIRECTORY)) {
        int n = (int)strlen(dialog_pending_pfad);
        if (!(n == 3 && dialog_pending_pfad[1] == ':')) return 0;   /* "D:\" hat keinen Verzeichniseintrag */
    }
    dialog_text_an(dialog_ordner, 0, dialog_pending_pfad, sizeof(dialog_ordner));
    wg_textfeld_init(&dialog_dateiname_feld, "");
    dialog_meldung = "";
    dialog_liste_aufbauen();
    wm_mark_dirty();
    return 1;
}

static void dialog_bestaetigen(int id) {
    if (dialog_modus == DIALOG_ORDNER) {
        /* Ordner waehlen: leeres Feld = der angezeigte Ordner, sonst muss der Name ein Unterordner sein. */
        if (dialog_dateiname_feld.laenge == 0) dialog_text_an(dialog_pending_pfad, 0, dialog_ordner, sizeof(dialog_pending_pfad));
        else {
            dialog_pfad_aus_eingabe();
            struct vfs_dirent de;
            if (vfs_stat(dialog_pending_pfad, &de) != 0 || !(de.attributes & VFS_ATTR_DIRECTORY)) {
                dialog_meldung = "Das ist kein Ordner.";
                wm_mark_dirty();
                return;
            }
        }
        void (*cb)(int, const char*) = dialog_callback;
        wm_destroy_window(id);
        dialog_win_id = -1;
        dialog_callback = 0;
        if (cb) cb(1, dialog_pending_pfad);
        return;
    }
    if (dialog_dateiname_feld.laenge == 0) {
        dialog_meldung = "Bitte einen Dateinamen eingeben.";
        wm_mark_dirty();
        return;
    }

    dialog_pfad_aus_eingabe();
    if (dialog_eingabe_ist_ordner()) return;

    if (dialog_modus == DIALOG_OEFFNEN) {
        if (!vfs_exists(dialog_pending_pfad)) {
            dialog_meldung = "Datei nicht gefunden.";
            wm_mark_dirty();
            return;
        }
        void (*cb)(int, const char*) = dialog_callback;
        wm_destroy_window(id);
        dialog_win_id = -1;
        dialog_callback = 0;
        if (cb) cb(1, dialog_pending_pfad);
        return;
    }

    /* Speichern: existiert die Datei schon, greift Warnstufe 1
     * (Phase 6). Das Dialogfenster bleibt waehrenddessen offen im
     * Hintergrund — genau wie bei der Tippbestaetigung in der
     * Sicherheit-Applet schon so gemacht. */
    /* Existiert die Datei schon (Stufe 1), liegt sie im Systembereich (Stufe 2-4) oder ist der
     * Benutzer Gast ausserhalb des eigenen Profils -> schutz.c fragt nach. */
    {
        int da = vfs_exists(dialog_pending_pfad);
        if (da || schutz_betroffen(dialog_pending_pfad)) {
            schutz_pruefen(da ? SCHUTZ_UEBERSCHREIBEN : SCHUTZ_AENDERN, dialog_pending_pfad, da,
                           dialog_speichern_bestaetigt);
            return;
        }
    }

    dialog_speichern_bestaetigt(1);
}

static void dialog_event(int id, int type, int p1, int p2) {
    if (type == WM_EVENT_CLOSE) {
        dialog_abbrechen(id);
        return;
    }

    if (type == WM_EVENT_KEY) {
        int r = wg_textfeld_taste(&dialog_dateiname_feld, (char)p1);
        if (r == 2) {
            dialog_bestaetigen(id);
        } else if (r == 1) {
            dialog_meldung = "";
            wm_mark_dirty();
        }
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

    int getroffen = wg_liste_klick(&dialog_liste, 8, 20, cw - 16, 150, rx, ry);
    if (getroffen >= 0) {
        dialog_meldung = "";

        uint64_t jetzt = timer_get_ticks();
        int doppelklick = (dialog_letzter_klick_index == getroffen &&
                           (jetzt - dialog_letzter_klick_tick) < 80);

        if (dialog_eintraege[getroffen].ist_ordner) {
            /* Ordner waehlen: ein Klick uebernimmt den Ordner ins Namensfeld ("Oeffnen" waehlt ihn dann),
             * ein Doppelklick wechselt hinein (das Feld wird wieder leer = der dann angezeigte Ordner). */
            if (dialog_modus == DIALOG_ORDNER)
                wg_textfeld_init(&dialog_dateiname_feld,
                                 (doppelklick || strcmp(dialog_eintraege[getroffen].name, "..") == 0) ? "" : dialog_eintraege[getroffen].name);
            if (doppelklick) {
                if (strcmp(dialog_eintraege[getroffen].name, "..") == 0) {
                    dialog_ordner_hoch();
                } else {
                    int len = (int)strlen(dialog_ordner);
                    if (len > 0 && dialog_ordner[len - 1] != '\\') {
                        dialog_ordner[len++] = '\\';
                        dialog_ordner[len] = 0;
                    }
                    dialog_text_an(dialog_ordner, len,
                                   dialog_eintraege[getroffen].name,
                                   sizeof(dialog_ordner));
                }
                dialog_liste_aufbauen();
            }
        } else {
            /* Datei: Name ins Namensfeld uebernehmen — bei
             * Doppelklick gleich bestaetigen. */
            wg_textfeld_init(&dialog_dateiname_feld, dialog_eintraege[getroffen].name);
            if (doppelklick) {
                dialog_bestaetigen(id);
                return;
            }
        }

        dialog_letzter_klick_index = doppelklick ? -1 : getroffen;
        dialog_letzter_klick_tick = doppelklick ? 0 : jetzt;
        wm_mark_dirty();
        return;
    }

    if (wg_textfeld_getroffen(8, 194, cw - 16, rx, ry)) {
        dialog_dateiname_feld.aktiv = 1;
        wm_mark_dirty();
        return;
    }

    if (wg_knopf_getroffen(60, (int32_t)ch - 12 - WG_KNOPF_H, 90, WG_KNOPF_H, rx, ry)) {
        dialog_bestaetigen(id);
        return;
    }

    if (wg_knopf_getroffen(170, (int32_t)ch - 12 - WG_KNOPF_H, 90, WG_KNOPF_H, rx, ry)) {
        dialog_abbrechen(id);
        return;
    }
}

static void dialog_oeffnen(enum dialog_modus modus, const char* filter,
                           const char* vorschlag,
                           void (*callback)(int bestaetigt, const char* pfad)) {
    if (dialog_win_id >= 0) {
        wm_destroy_window(dialog_win_id);
        dialog_win_id = -1;
    }

    dialog_modus = modus;
    dialog_filter_setzen(filter);
    dialog_startordner(dialog_ordner, sizeof(dialog_ordner));
    dialog_liste_aufbauen();

    wg_textfeld_init(&dialog_dateiname_feld, vorschlag ? vorschlag : "");
    dialog_dateiname_feld.aktiv = 1;
    dialog_meldung = "";
    dialog_callback = callback;

    const char* titel = (modus == DIALOG_SPEICHERN) ? "Speichern unter" : (modus == DIALOG_ORDNER) ? "Ordner auswaehlen" : "Oeffnen";
    dialog_win_id = wm_create_window(titel, 160, 60, DIALOG_W, DIALOG_H, 0);
    if (dialog_win_id >= 0) {
        wm_set_paint_callback(dialog_win_id, dialog_paint);
        wm_set_event_callback(dialog_win_id, dialog_event);
    } else {
        dialog_callback = 0;
        if (callback) callback(0, "");
    }
}

void dialog_datei_oeffnen(const char* filter,
                          void (*callback)(int bestaetigt, const char* pfad)) {
    dialog_oeffnen(DIALOG_OEFFNEN, filter, 0, callback);
}

void dialog_datei_speichern(const char* filter, const char* vorschlag,
                            void (*callback)(int bestaetigt, const char* pfad)) {
    dialog_oeffnen(DIALOG_SPEICHERN, filter, vorschlag, callback);
}

/* Ordner waehlen: zeigt nur Ordner; "Oeffnen" ohne Namen waehlt den angezeigten Ordner. */
void dialog_ordner_waehlen(void (*callback)(int bestaetigt, const char* pfad)) {
    dialog_oeffnen(DIALOG_ORDNER, "*.#", 0, callback);
}
