/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * oeffnen_mit.c — "Oeffnen mit"-Fenster und gemerkte Dateizuordnungen (siehe oeffnen_mit.h).
 *
 * Programmliste: eingebaute Programme, die eine Datei oeffnen koennen (Editor, Paint, WordPad, Medienwiedergabe, Videoplayer, Browser),
 * alle .ELF aus \Programme und alle Programme installierter Pakete. Eine Kennung beschreibt den Eintrag:
 *   "K:<Name>"  eingebautes Programm,   "E:<Pfad>"  ELF-Datei (volle Pfadangabe wie im Dateisystem).
 */
#include <stdint.h>
#include "oeffnen_mit.h"
#include "wm.h"
#include "widgets.h"
#include "framebuffer.h"
#include "string.h"
#include "vfs.h"
#include "paket.h"
#include "elf.h"
#include "programme.h"
#include "paint.h"
#include "medienwiedergabe.h"
#include "videoplayer.h"
#include "registry.h"

#define ZUORDNUNG_SCHLUESSEL "HKCU\\Software\\Win95OS\\Dateizuordnung"
#define OM_BREITE 360
#define OM_HOEHE  372
#define OM_ELF_MAX 40
#define OM_KERN_N 6
#define OM_MAX (OM_KERN_N + OM_ELF_MAX + PAKET_MAX)

static const struct { const char* name; void (*oeffnen)(const char*); } om_kern[OM_KERN_N] = {
    { "Editor",           programm_notepad_open_pfad },
    { "Paint",            programm_paint_open_pfad },
    { "WordPad",          programm_wordpad_open_pfad },
    { "Medienwiedergabe", programm_medienwiedergabe_open_pfad },
    { "Videoplayer",      programm_videoplayer_open_pfad },
    { "Browser",          programm_browser_open_pfad },
};

static int om_win = -1;
WM_ID_REG(om_win)
static struct wg_liste om_liste;
static const char* om_eintraege[OM_MAX];
static char om_zeilen[OM_MAX][48];
static char om_kennung[OM_MAX][264];
static int om_anzahl;
static char om_pfad[260];          /* Datei, die geoeffnet werden soll */
static char om_endung[16];         /* ".XYZ" in Grossbuchstaben, "" = keine Endung */
static int om_immer;               /* Haekchen "Immer ..." */
static int om_unbekannt;           /* Fenster kam von selbst (keine Zuordnung bekannt) */

static void om_endung_von(const char* name, char* out, int max) {
    out[0] = 0;
    int n = (int)strlen(name), p = -1;
    for (int i = n - 1; i >= 0; i--) { if (name[i] == '\\') break; if (name[i] == '.') { p = i; break; } }
    if (p < 0 || p == n - 1 || n - p >= max) return;
    int q = 0;
    for (int i = p; i < n && q < max - 1; i++) { char c = name[i]; if (c >= 'a' && c <= 'z') c = (char)(c - 32); out[q++] = c; }
    out[q] = 0;
}

static void om_elf_starten(const char* elf, const char* datei) {
    int r = elf_load_and_run_arg(elf, elf, datei);
    if (r == ELF_ERR_ABGESICHERT) {
        programm_hinweis_open("Oeffnen mit", "Im Abgesicherten/Offline-Modus koennen", "keine Benutzerprogramme gestartet werden.", "");
    } else if (r < 0) {
        programm_hinweis_open("Oeffnen mit", "Das Programm liess sich nicht starten.", elf_fehlertext(r), elf);
    }
}

/* Kennung ausfuehren. 1 = gestartet (bzw. Fehler angezeigt), 0 = Kennung unbrauchbar (Programm gibt es nicht mehr). */
static int om_kennung_starten(const char* k, const char* datei) {
    if (k[0] == 'K' && k[1] == ':') {
        for (int i = 0; i < OM_KERN_N; i++) if (strcmp(k + 2, om_kern[i].name) == 0) { om_kern[i].oeffnen(datei); return 1; }
        return 0;
    }
    if (k[0] == 'E' && k[1] == ':') {
        if (!vfs_exists(k + 2)) return 0;
        om_elf_starten(k + 2, datei);
        return 1;
    }
    return 0;
}

/* Dez 2026: gemerkte Zuordnung nur nachsehen (fuer das Dateisymbol im Explorer), ohne zu starten.
 * 1 = gefunden: kennung = "K:<eingebautes Programm>" oder "E:<Pfad>". */
int oeffnen_mit_zuordnung_kennung(const char* name, char* kennung, int max) {
    char endung[16]; om_endung_von(name, endung, sizeof endung);
    if (!endung[0] || max < 4) return 0;
    uint32_t typ = 0, len = 0;
    if (reg_wert_lesen(ZUORDNUNG_SCHLUESSEL, endung, &typ, kennung, (uint32_t)max - 2, &len) != REG_OK || typ != REG_SZ || len < 3) return 0;
    kennung[len < (uint32_t)max - 1 ? len : (uint32_t)max - 1] = 0;
    return 1;
}

int oeffnen_mit_zuordnung_starten(const char* voller_pfad, const char* name) {
    char k[270];
    if (!oeffnen_mit_zuordnung_kennung(name, k, sizeof k)) return 0;
    return om_kennung_starten(k, voller_pfad);
}

static void om_zuordnung_merken(const char* endung, const char* kennung) {
    reg_key_erstellen("HKCU\\Software\\Win95OS");
    reg_key_erstellen(ZUORDNUNG_SCHLUESSEL);
    reg_wert_setzen(ZUORDNUNG_SCHLUESSEL, endung, REG_SZ, kennung, (uint32_t)strlen(kennung) + 1);
}

static void om_eintrag(const char* anzeige, const char* kennung) {
    if (om_anzahl >= OM_MAX) return;
    int j = 0; while (anzeige[j] && j < 47) { om_zeilen[om_anzahl][j] = anzeige[j]; j++; }
    om_zeilen[om_anzahl][j] = 0;
    j = 0; while (kennung[j] && j < 263) { om_kennung[om_anzahl][j] = kennung[j]; j++; }
    om_kennung[om_anzahl][j] = 0;
    om_eintraege[om_anzahl] = om_zeilen[om_anzahl];
    om_anzahl++;
}

static void om_liste_aufbauen(void) {
    om_anzahl = 0;
    for (int i = 0; i < OM_KERN_N; i++) { char k[80] = "K:"; int n = 2; for (const char* s = om_kern[i].name; *s && n < 78; s++) k[n++] = *s; k[n] = 0; om_eintrag(om_kern[i].name, k); }
    int dh = vfs_opendir("\\Programme");
    if (dh >= 0) {
        struct vfs_dirent e; int n_elf = 0;
        while (n_elf < OM_ELF_MAX && vfs_readdir(dh, &e) == 0) {
            if (e.attributes & 0x10) continue;
            int l = (int)strlen(e.name);
            if (l < 5 || e.name[l - 4] != '.' || (e.name[l - 3] | 32) != 'e' || (e.name[l - 2] | 32) != 'l' || (e.name[l - 1] | 32) != 'f') continue;
            char anz[48]; int q = 0; while (q < l - 4 && q < 47) { anz[q] = e.name[q]; q++; } anz[q] = 0;
            char k[270] = "E:\\Programme\\"; int n = (int)strlen(k); for (int i = 0; e.name[i] && n < 268; i++) k[n++] = e.name[i]; k[n] = 0;
            om_eintrag(anz, k); n_elf++;
        }
        vfs_closedir(dh);
    }
    {   /* portable Programme nur fuer den aktuellen Benutzer */
        char ben[VFS_MAX_PATH];
        int dh2 = programm_portable_benutzerordner(ben, sizeof ben) ? vfs_opendir(ben) : -1;
        if (dh2 >= 0) {
            struct vfs_dirent e; int n_b = 0;
            while (n_b < OM_ELF_MAX && vfs_readdir(dh2, &e) == 0) {
                if (e.attributes & 0x10) continue;
                int l = (int)strlen(e.name);
                if (l < 5 || e.name[l - 4] != '.' || (e.name[l - 3] | 32) != 'e' || (e.name[l - 2] | 32) != 'l' || (e.name[l - 1] | 32) != 'f') continue;
                char anz[48]; int q = 0; while (q < l - 4 && q < 47 - 5) { anz[q] = e.name[q]; q++; }
                const char* marke = " (Be)"; for (int m = 0; marke[m]; m++) anz[q++] = marke[m];
                anz[q] = 0;
                char k[270] = "E:"; int n = 2; for (int i = 0; ben[i] && n < 250; i++) k[n++] = ben[i];
                k[n++] = '\\'; for (int i = 0; e.name[i] && n < 268; i++) k[n++] = e.name[i]; k[n] = 0;
                om_eintrag(anz, k); n_b++;
            }
            vfs_closedir(dh2);
        }
    }
    static paket_prog pp[PAKET_MAX];
    int np = paket_programme(pp, PAKET_MAX);
    for (int i = 0; i < np; i++) {
        const char* marke = pp[i].bereich ? PAKET_MARKE_B : PAKET_MARKE;
        char anz[48]; int q = 0; int maxn = 47 - (int)strlen(marke);
        while (pp[i].titel[q] && q < maxn) { anz[q] = pp[i].titel[q]; q++; }
        for (int m = 0; marke[m]; m++) anz[q++] = marke[m];
        anz[q] = 0;
        char k[270] = "E:"; int n = 2; for (int a = 0; pp[i].pfad[a] && n < 268; a++) k[n++] = pp[i].pfad[a]; k[n] = 0;
        om_eintrag(anz, k);
    }
    wg_liste_init(&om_liste, om_eintraege, om_anzahl);
}

static void om_schliessen(int id) { wm_destroy_window(id); om_win = -1; wm_mark_dirty(); }

static void om_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    (void)id;
    fb_fill_rect(x, y, w, h, WG_HINTERGRUND);
    int32_t ty = (int32_t)y + 8;
    if (om_unbekannt) { wg_text((int32_t)x + 8, ty, "Fuer diese Dateiendung ist kein Programm hinterlegt.", 0); ty += 16; }
    wg_text((int32_t)x + 8, ty, "Datei:", 0);
    {   /* Dateiname (ohne Ordner), gekuerzt */
        const char* nm = om_pfad; for (const char* s = om_pfad; *s; s++) if (*s == '\\') nm = s + 1;
        char z[40]; int q = 0; while (nm[q] && q < 36) { z[q] = nm[q]; q++; } if (nm[q]) { z[q - 1] = '.'; z[q - 2] = '.'; } z[q] = 0;
        wg_text((int32_t)x + 64, ty, z, 0);
    }
    ty += 18;
    wg_text((int32_t)x + 8, ty, "Programm waehlen:", 0);
    int32_t ly = ty + 16;
    wg_liste_zeichnen(&om_liste, (int32_t)x + 8, (int32_t)y + (ly - (int32_t)y), w - 16, (uint32_t)((int32_t)h - (ly - (int32_t)y) - 72));
    wg_haekchen((int32_t)x + 8, (int32_t)y + (int32_t)h - 62, "Immer dieses Programm fuer diese Dateiendung verwenden", om_immer, om_endung[0] != 0);
    wg_knopf((int32_t)x + 8, (int32_t)y + (int32_t)h - 32, 100, WG_KNOPF_H, "Oeffnen", 0, om_liste.ausgewaehlt >= 0);
    wg_knopf((int32_t)x + (int32_t)w - 108, (int32_t)y + (int32_t)h - 32, 100, WG_KNOPF_H, "Abbrechen", 0, 1);
}

static void om_ausfuehren(int id) {
    int sel = om_liste.ausgewaehlt;
    if (sel < 0 || sel >= om_anzahl) return;
    char kennung[264], pfad[260];
    strcpy(kennung, om_kennung[sel]); strcpy(pfad, om_pfad);
    char endung[16]; strcpy(endung, om_endung); int immer = om_immer && endung[0];
    om_schliessen(id);
    if (om_kennung_starten(kennung, pfad) && immer) om_zuordnung_merken(endung, kennung);
}

static void om_event(int id, int type, int p1, int p2) {
    if (type == WM_EVENT_CLOSE) { om_schliessen(id); return; }
    if (type == WM_EVENT_KEY) { if ((char)p1 == '\n' || (char)p1 == '\r') om_ausfuehren(id); else if ((char)p1 == 27) om_schliessen(id); return; }
    if (type != WM_EVENT_CLICK) return;
    int32_t ox, oy; wm_client_offset(id, &ox, &oy);
    int32_t rx = p1 - ox, ry = p2 - oy;
    int32_t cx, cy; uint32_t cw, ch; wm_get_client_rect(id, &cx, &cy, &cw, &ch); (void)cx; (void)cy;
    int32_t ty = 8 + (om_unbekannt ? 16 : 0) + 18;
    int32_t ly = ty + 16;
    if (wg_liste_klick(&om_liste, 8, ly, cw - 16, (uint32_t)((int32_t)ch - ly - 72), rx, ry) >= 0) { wm_mark_dirty(); return; }
    if (om_endung[0] && wg_haekchen_getroffen(8, (int32_t)ch - 62, "Immer dieses Programm fuer diese Dateiendung verwenden", rx, ry)) { om_immer = !om_immer; wm_mark_dirty(); return; }
    if (om_liste.ausgewaehlt >= 0 && wg_knopf_getroffen(8, (int32_t)ch - 32, 100, WG_KNOPF_H, rx, ry)) { om_ausfuehren(id); return; }
    if (wg_knopf_getroffen((int32_t)cw - 108, (int32_t)ch - 32, 100, WG_KNOPF_H, rx, ry)) om_schliessen(id);
}

void oeffnen_mit_dialog(const char* voller_pfad, const char* name, int unbekannt) {
    if (om_win >= 0) { wm_destroy_window(om_win); om_win = -1; }
    strcpy(om_pfad, voller_pfad);
    om_endung_von(name, om_endung, sizeof om_endung);
    om_immer = 0; om_unbekannt = unbekannt;
    om_liste_aufbauen();
    om_win = wm_create_window("Oeffnen mit", 250, 90, OM_BREITE, OM_HOEHE, 0);
    if (om_win >= 0) {
        wm_set_paint_callback(om_win, om_paint);
        wm_set_event_callback(om_win, om_event);
    }
}
