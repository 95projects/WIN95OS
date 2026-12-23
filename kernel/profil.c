/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "profil.h"
#include "config.h"
#include "vfs.h"
#include "desktop.h"
#include "schnellstart.h"
#include "mouse.h"
#include "cursor.h"
#include "keyboard.h"
#include "wm.h"
#include "framebuffer.h"
#include "string.h"

static struct warnstufen aktuelle_warnstufen = {{1, 1, 1, 1, 1, 1}};
static enum farbdarstellung aktuelle_farbdarstellung = FARBDARSTELLUNG_AUTO;

struct warnstufen* profil_warnstufen(void) {
    return &aktuelle_warnstufen;
}

void profil_farbdarstellung_setzen(enum farbdarstellung modus) {
    aktuelle_farbdarstellung = modus;
    if (modus == FARBDARSTELLUNG_BGRA) fb_set_swap_rb(0);
    else if (modus == FARBDARSTELLUNG_RGB) fb_set_swap_rb(1);
    /* AUTO: fb_swap_rb bewusst NICHT anfassen — bleibt auf dem, was
     * beim Boot automatisch erkannt wurde. */
}

enum farbdarstellung profil_farbdarstellung_lesen(void) {
    return aktuelle_farbdarstellung;
}

void profil_ordner_pfad(const char* name, char* out, int out_max) {
    const char* praefix = "C:\\BENUTZER\\";
    int pos = 0;
    while (praefix[pos] && pos < out_max - 1) { out[pos] = praefix[pos]; pos++; }

    int i = 0;
    while (name[i] && pos < out_max - 1) { out[pos++] = name[i]; i++; }

    if (pos < out_max - 1) out[pos++] = '\\';
    out[pos] = 0;
}

/* Baut "<profil_ordner><dateiname>" — profil_ordner muss bereits
 * mit einem Backslash enden (wie von profil_ordner_pfad geliefert). */
static void datei_pfad(const char* profil_ordner, const char* dateiname,
                       char* out, int out_max) {
    int pos = 0;
    while (profil_ordner[pos] && pos < out_max - 1) { out[pos] = profil_ordner[pos]; pos++; }
    int i = 0;
    while (dateiname[i] && pos < out_max - 1) { out[pos++] = dateiname[i]; i++; }
    out[pos] = 0;
}

/* Baut "ICON_<NAME>_X" bzw. "..._Y" — von Hand statt sprintf() (das
 * gibt es in diesem Freestanding-Kernel nicht). */
static void icon_schluessel(const char* iconname, char achse, char* out, int out_max) {
    const char* praefix = "ICON_";
    int pos = 0;
    while (praefix[pos] && pos < out_max - 1) { out[pos] = praefix[pos]; pos++; }
    int i = 0;
    while (iconname[i] && pos < out_max - 1) { out[pos++] = iconname[i]; i++; }
    if (pos < out_max - 2) { out[pos++] = '_'; out[pos++] = achse; }
    out[pos] = 0;
}

static void warnstufe_schluessel(int index, char* out, int out_max) {
    const char* praefix = "WARNSTUFE_";
    int pos = 0;
    while (praefix[pos] && pos < out_max - 1) { out[pos] = praefix[pos]; pos++; }
    if (pos < out_max - 1) out[pos++] = '1' + (char)index;   /* index 0..5 -> '1'..'6' */
    out[pos] = 0;
}

/* "VERKNUEPFUNG_<index>_<feld>" — bis zu zwei Ziffern (MAX_ICONS in
 * desktop.c liegt bei 24, ein Byte reicht da nicht immer). */
static void verknuepfung_schluessel(int index, const char* feld, char* out, int out_max) {
    const char* praefix = "VERKNUEPFUNG_";
    int pos = 0;
    while (praefix[pos] && pos < out_max - 1) { out[pos] = praefix[pos]; pos++; }

    if (index >= 10 && pos < out_max - 1) out[pos++] = '0' + (char)(index / 10);
    if (pos < out_max - 1) out[pos++] = '0' + (char)(index % 10);
    if (pos < out_max - 1) out[pos++] = '_';

    int fi = 0;
    while (feld[fi] && pos < out_max - 1) out[pos++] = feld[fi++];
    out[pos] = 0;
}

void profil_ordner_sicherstellen(const char* name) {
    if (!vfs_exists("C:\\BENUTZER")) {
        vfs_mkdir("C:\\BENUTZER");
    }

    char ordner[260];
    profil_ordner_pfad(name, ordner, sizeof(ordner));

    /* Ohne den abschliessenden Backslash fuer den mkdir/exists-
     * Aufruf auf den Ordner SELBST — resolve_path() behandelt einen
     * trailing Backslash als "hinein navigieren" (fuer vfs_opendir
     * gedacht), nicht als "diesen Namen anlegen/pruefen". Innerhalb
     * einer Datei wie DESKTOP.DAT wird der Backslash dagegen
     * gebraucht (siehe datei_pfad oben), daher zwei Varianten. */
    char ordner_ohne_slash[260];
    int len = (int)strlen(ordner);
    if (len > 0 && ordner[len - 1] == '\\') len--;
    memcpy(ordner_ohne_slash, ordner, len);
    ordner_ohne_slash[len] = 0;

    if (!vfs_exists(ordner_ohne_slash)) {
        vfs_mkdir(ordner_ohne_slash);
    }

    char eigene[280];
    datei_pfad(ordner, "EIGENE", eigene, sizeof(eigene));
    if (!vfs_exists(eigene)) {
        vfs_mkdir(eigene);
    }

    /* Portable Programme nur fuer diesen Benutzer: C:\BENUTZER\<Name>\Programme(Be) */
    char prog[280];
    datei_pfad(ordner, "Programme(Be)", prog, sizeof(prog));
    if (!vfs_exists(prog)) {
        vfs_mkdir(prog);
    }

    /* TEMP-Ordner fuer die Programme dieses Benutzers: C:\BENUTZER\<Name>\TEMP(B) (siehe tempordner.h) */
    char temp[280];
    datei_pfad(ordner, "TEMP(B)", temp, sizeof(temp));
    if (!vfs_exists(temp)) {
        vfs_mkdir(temp);
    }
}

static void kurz_schluessel(char art, int i, char* out) {
    int p = 0; out[p++] = art;
    if (i >= 10) out[p++] = (char)('0' + i / 10);
    out[p++] = (char)('0' + i % 10); out[p] = 0;
}

void profil_laden(const char* name) {
    char ordner[260];
    profil_ordner_pfad(name, ordner, sizeof(ordner));

    char pfad[280];

    /* Zuerst den Desktop auf die vier eingebauten Symbole zuruecksetzen: sonst blieben die Verknuepfungen des vorher
     * angemeldeten Benutzers stehen und wuerden beim naechsten Speichern in dieses Profil geschrieben. */
    desktop_init();

    /* DESKTOP.DAT — Icon-Positionen */
    datei_pfad(ordner, "DESKTOP.DAT", pfad, sizeof(pfad));
    struct config_datei dcfg;
    int dcfg_geladen = (config_laden(pfad, &dcfg) == 0);
    if (dcfg_geladen) {
        int anzahl = desktop_icon_anzahl();
        for (int i = 0; i < anzahl; i++) {
            const char* iname = desktop_icon_name(i);
            if (!iname) continue;

            char sx[40], sy[40];
            icon_schluessel(iname, 'X', sx, sizeof(sx));
            icon_schluessel(iname, 'Y', sy, sizeof(sy));

            int32_t alt_x, alt_y;
            desktop_icon_position_lesen(i, &alt_x, &alt_y);

            int32_t x = (int32_t)config_wert_zahl(&dcfg, sx, alt_x);
            int32_t y = (int32_t)config_wert_zahl(&dcfg, sy, alt_y);
            desktop_icon_position_setzen(iname, x, y);
        }

        /* Zusaetzliche Verknuepfungen (Desktop-Verknuepfungen fuer
         * beliebige Programme/.ELF-Dateien, siehe desktop.c) — anders
         * als die vier eingebauten Icons oben werden diese komplett
         * neu angelegt, nicht nur positioniert, da es sie ohne diese
         * Datei gar nicht gaebe. */
        int v_anzahl = (int)config_wert_zahl(&dcfg, "VERKNUEPFUNGEN_ANZAHL", 0);
        for (int i = 0; i < v_anzahl; i++) {
            char k_typ[32], k_name[32], k_pfad[32], k_x[32], k_y[32];
            verknuepfung_schluessel(i, "TYP", k_typ, sizeof(k_typ));
            verknuepfung_schluessel(i, "NAME", k_name, sizeof(k_name));
            verknuepfung_schluessel(i, "PFAD", k_pfad, sizeof(k_pfad));
            verknuepfung_schluessel(i, "X", k_x, sizeof(k_x));
            verknuepfung_schluessel(i, "Y", k_y, sizeof(k_y));

            int typ = (int)config_wert_zahl(&dcfg, k_typ, 0);
            const char* vname = config_wert(&dcfg, k_name);
            const char* vpfad = config_wert(&dcfg, k_pfad);
            int32_t vx = (int32_t)config_wert_zahl(&dcfg, k_x, 20);
            int32_t vy = (int32_t)config_wert_zahl(&dcfg, k_y, 15);

            char kv[12], kp[12];
            kurz_schluessel('V', i, kv); kurz_schluessel('P', i, kp);
            const char* z = config_wert(&dcfg, kv);
            if (z) {                                   /* neues, kurzes Format: eine Zeile je Verknuepfung */
                int32_t werte[3] = { 0, 20, 15 };
                for (int f = 0; f < 3; f++) {
                    int minus = (*z == '-'); if (minus) z++;
                    int32_t n = 0; while (*z >= '0' && *z <= '9') n = n * 10 + (*z++ - '0');
                    werte[f] = minus ? -n : n;
                    if (*z == ',') z++;
                }
                typ = werte[0]; vx = werte[1]; vy = werte[2]; vname = z;
                vpfad = config_wert(&dcfg, kp);
            }
            if (!vname || !vname[0]) continue;

            int neuer_index = desktop_icon_anzahl();
            int ok;
            if (typ == 1) {
                ok = vpfad && desktop_verknuepfung_hinzufuegen_elf(vpfad, vname);
            } else {
                ok = desktop_verknuepfung_hinzufuegen(vname);
            }
            if (ok) desktop_icon_position_nach_index(neuer_index, vx, vy);
        }
    } else {
        /* Datei fehlt komplett — allererstes Login fuer dieses
         * Profil. Eine Browser-Verknuepfung von Anfang an auf den
         * Desktop legen (auf Wunsch so eingerichtet) — kein Zwang:
         * loescht der Benutzer sie spaeter, steht das dann explizit
         * (VERKNUEPFUNGEN_ANZAHL=0) in der beim naechsten Speichern
         * neu geschriebenen DESKTOP.DAT und sie kommt nicht wieder. */
        desktop_verknuepfung_hinzufuegen("Browser");
    }
    /* Datei fehlt (erstes Login): eingebaute Icons bleiben bei ihren
     * aktuellen Standardpositionen — kein Fehler, das ist der
     * Normalfall. */

    /* FARBEN.DAT — Hintergrundfarbe und Farbdarstellung */
    datei_pfad(ordner, "FARBEN.DAT", pfad, sizeof(pfad));
    struct config_datei fcfg;
    if (config_laden(pfad, &fcfg) == 0) {
        int64_t farbe = config_wert_zahl(&fcfg, "HINTERGRUND",
                                         (int64_t)wm_desktop_farbe_lesen());
        wm_desktop_farbe_setzen((uint32_t)farbe);
        wm_fensterschatten_setzen((int)config_wert_zahl(&fcfg, "FENSTER_SCHATTEN", wm_fensterschatten_lesen()));
        { int fp = (int)config_wert_zahl(&fcfg, "FENSTER_PUFFER", wm_fensterpuffer_lesen()); if (fp != wm_fensterpuffer_lesen()) wm_fensterpuffer_setzen(fp); }

        /* "AUTO" (Vorgabe, auch wenn der Schluessel fehlt): die
         * beim Boot automatisch erkannte Einstellung unangetastet
         * lassen. Nur bei einem expliziten "BGRA"/"RGB" wird
         * fb_set_swap_rb() ueberhaupt aufgerufen — sonst wuerde ein
         * Profil ohne diese Einstellung stillschweigend die
         * Auto-Erkennung ueberschreiben. */
        const char* fd = config_wert(&fcfg, "FARBDARSTELLUNG");
        if (fd && strcmp(fd, "BGRA") == 0) {
            profil_farbdarstellung_setzen(FARBDARSTELLUNG_BGRA);
        } else if (fd && strcmp(fd, "RGB") == 0) {
            profil_farbdarstellung_setzen(FARBDARSTELLUNG_RGB);
        } else {
            profil_farbdarstellung_setzen(FARBDARSTELLUNG_AUTO);
        }
    }

    /* SCHNELL.DAT — Schnellstartleiste (ohne Datei: Vorgabe) */
    datei_pfad(ordner, "SCHNELL.DAT", pfad, sizeof(pfad));
    {
        static struct config_datei scfg;
        if (config_laden(pfad, &scfg) == 0) schnellstart_aus_config(&scfg);
        else schnellstart_standard();
    }

    /* WARNUNG.DAT — Warnstufen */
    datei_pfad(ordner, "WARNUNG.DAT", pfad, sizeof(pfad));
    struct config_datei wcfg;
    if (config_laden(pfad, &wcfg) == 0) {
        for (int i = 0; i < WARNSTUFEN_ANZAHL; i++) {
            char schluessel[16];
            warnstufe_schluessel(i, schluessel, sizeof(schluessel));
            aktuelle_warnstufen.stufe[i] =
                (int)config_wert_zahl(&wcfg, schluessel,
                                      aktuelle_warnstufen.stufe[i]);
        }
    }

    /* Sitzungsbindung fuer Stufe 6 (Plan Abschnitt 6.1): "Nach einem
     * Neustart wieder aktiv, auch wenn abgeschaltet." Absichtlich
     * NACH dem Laden erzwungen, nicht beim Speichern unterdrueckt —
     * WARNUNG.DAT darf ehrlich festhalten, dass der Nutzer sie
     * abgeschaltet hatte, nur wirkt das eben nur bis zum naechsten
     * Neustart. "Rausholen, benutzen, weglegen." */
    aktuelle_warnstufen.stufe[5] = 1;

    /* EINGABE.DAT — Maus- und Tastatur-Einstellungen (Phase 6,
     * Schritt 15). Im Plan (Abschnitt 8) nicht ausdruecklich
     * aufgefuehrt — dort werden nur WARNUNG.DAT/FARBEN.DAT/
     * DESKTOP.DAT genannt. Als vierte Profildatei ergaenzt, gleiches
     * Format, gleicher Ordner. */
    datei_pfad(ordner, "EINGABE.DAT", pfad, sizeof(pfad));
    struct config_datei icfg;
    if (config_laden(pfad, &icfg) == 0) {
        int geschw = (int)config_wert_zahl(&icfg, "MAUS_GESCHWINDIGKEIT",
                                           mouse_geschwindigkeit_lesen());
        mouse_geschwindigkeit_setzen(geschw);

        int haende = (int)config_wert_zahl(&icfg, "MAUS_HAENDIGKEIT",
                                           mouse_haende_tauschen_lesen());
        mouse_haende_tauschen_setzen(haende);

        cursor_groesse_setzen((int)config_wert_zahl(&icfg, "MAUS_ZEIGERGROESSE", cursor_groesse_lesen()));
        cursor_schatten_setzen((int)config_wert_zahl(&icfg, "MAUS_ZEIGERSCHATTEN", cursor_schatten_lesen()));

        int doppelklick = (int)config_wert_zahl(&icfg, "MAUS_DOPPELKLICK",
                                                desktop_doppelklick_zeit_lesen());
        desktop_doppelklick_zeit_setzen(doppelklick);

        int wiederholrate = (int)config_wert_zahl(&icfg, "TASTATUR_WIEDERHOLRATE",
                                                  keyboard_wiederholrate_lesen());
        /* Nur anwenden, wenn tatsaechlich ein Wert in der Datei
         * stand — sonst wuerde bei jedem Login unnoetig ein
         * PS/2-Befehl geschickt (harmlos, aber ueberfluessig). */
        if (config_wert(&icfg, "TASTATUR_WIEDERHOLRATE")) {
            keyboard_wiederholrate_setzen((uint8_t)wiederholrate);
        }
    }
}

void profil_speichern(const char* name) {
    profil_ordner_sicherstellen(name);

    char ordner[260];
    profil_ordner_pfad(name, ordner, sizeof(ordner));

    char pfad[280];

    /* DESKTOP.DAT */
    datei_pfad(ordner, "DESKTOP.DAT", pfad, sizeof(pfad));
    struct config_datei dcfg;
    dcfg.anzahl = 0;
    int anzahl = desktop_icon_anzahl();
    int v_index = 0;
    for (int i = 0; i < anzahl; i++) {
        const char* iname = desktop_icon_name(i);
        if (!iname) continue;

        int32_t x, y;
        desktop_icon_position_lesen(i, &x, &y);

        if (desktop_icon_ist_fest(i)) {
            char sx[40], sy[40];
            icon_schluessel(iname, 'X', sx, sizeof(sx));
            icon_schluessel(iname, 'Y', sy, sizeof(sy));
            config_setzen_zahl(&dcfg, sx, x);
            config_setzen_zahl(&dcfg, sy, y);
        } else {
            /* Verknuepfungen muessen komplett neu erzeugbar sein. Kurz halten: eine Einstellungsdatei hat hoechstens
             * CONFIG_MAX_ZEILEN Zeilen, mit sieben Zeilen je Symbol gingen ab etwa einem Dutzend Eintraege verloren. */
            char kv[12], kp[12], wert[CONFIG_MAX_WERT];
            kurz_schluessel('V', v_index, kv); kurz_schluessel('P', v_index, kp);
            int ist_elf = desktop_icon_ist_elf(i);
            int32_t werte[3] = { ist_elf ? 1 : 0, x, y };
            int p = 0;
            for (int f = 0; f < 3; f++) {
                int32_t n = werte[f]; char z[12]; int m = 0;
                if (n < 0) { wert[p++] = '-'; n = -n; }
                do { z[m++] = (char)('0' + n % 10); n /= 10; } while (n);
                while (m) wert[p++] = z[--m];
                wert[p++] = ',';
            }
            for (const char* q = iname; *q && p < CONFIG_MAX_WERT - 1; q++) wert[p++] = *q;
            wert[p] = 0;
            config_setzen(&dcfg, kv, wert);
            if (ist_elf) {
                const char* vpfad = desktop_icon_programm_pfad(i);
                config_setzen(&dcfg, kp, vpfad ? vpfad : "");
            }
            v_index++;
        }
    }
    config_setzen_zahl(&dcfg, "VERKNUEPFUNGEN_ANZAHL", v_index);
    config_speichern(pfad, &dcfg);

    /* FARBEN.DAT */
    datei_pfad(ordner, "FARBEN.DAT", pfad, sizeof(pfad));
    struct config_datei fcfg;
    fcfg.anzahl = 0;
    config_setzen_zahl(&fcfg, "HINTERGRUND", (int64_t)wm_desktop_farbe_lesen());
    config_setzen_zahl(&fcfg, "FENSTER_SCHATTEN", wm_fensterschatten_lesen());
    config_setzen_zahl(&fcfg, "FENSTER_PUFFER", wm_fensterpuffer_lesen());

    const char* fd_text = "AUTO";
    if (aktuelle_farbdarstellung == FARBDARSTELLUNG_BGRA) fd_text = "BGRA";
    else if (aktuelle_farbdarstellung == FARBDARSTELLUNG_RGB) fd_text = "RGB";
    config_setzen(&fcfg, "FARBDARSTELLUNG", fd_text);

    config_speichern(pfad, &fcfg);

    /* SCHNELL.DAT */
    datei_pfad(ordner, "SCHNELL.DAT", pfad, sizeof(pfad));
    {
        static struct config_datei scfg;
        scfg.anzahl = 0;
        schnellstart_in_config(&scfg);
        config_speichern(pfad, &scfg);
    }

    /* WARNUNG.DAT */
    datei_pfad(ordner, "WARNUNG.DAT", pfad, sizeof(pfad));
    struct config_datei wcfg;
    wcfg.anzahl = 0;
    for (int i = 0; i < WARNSTUFEN_ANZAHL; i++) {
        char schluessel[16];
        warnstufe_schluessel(i, schluessel, sizeof(schluessel));
        config_setzen_zahl(&wcfg, schluessel, aktuelle_warnstufen.stufe[i]);
    }
    config_speichern(pfad, &wcfg);

    /* EINGABE.DAT */
    datei_pfad(ordner, "EINGABE.DAT", pfad, sizeof(pfad));
    struct config_datei icfg;
    icfg.anzahl = 0;
    config_setzen_zahl(&icfg, "MAUS_GESCHWINDIGKEIT", mouse_geschwindigkeit_lesen());
    config_setzen_zahl(&icfg, "MAUS_HAENDIGKEIT", mouse_haende_tauschen_lesen());
    config_setzen_zahl(&icfg, "MAUS_ZEIGERGROESSE", cursor_groesse_lesen());
    config_setzen_zahl(&icfg, "MAUS_ZEIGERSCHATTEN", cursor_schatten_lesen());
    config_setzen_zahl(&icfg, "MAUS_DOPPELKLICK", desktop_doppelklick_zeit_lesen());
    config_setzen_zahl(&icfg, "TASTATUR_WIEDERHOLRATE", keyboard_wiederholrate_lesen());
    config_speichern(pfad, &icfg);
}
