/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * WordPad: Oberflaeche. Dokument, Grenzen und Dateiformate stehen in wpdoc.c (auf dem Host getestet).
 *
 * Fett/Kursiv/Unterstrichen und Schriftgroesse wirken auf die Markierung, sonst auf das als Naechstes Getippte.
 * Ausrichtung und Aufzaehlung wirken auf alle Absaetze der Markierung. Lange Absaetze brechen am Fensterrand um.
 * Schrift: Liberation Sans (TrueType, text.c); fehlt sie, die eingebaute Schrift in der gewaehlten Groesse.
 * Regel: nichts geht stillschweigend verloren - jede Kuerzung beim Laden, Einfuegen oder Speichern wird gemeldet.
 */
#include <stdint.h>
#include <stddef.h>
#include "wpdoc.h"
#include "programme.h"
#include "wm.h"
#include "widgets.h"
#include "cursor.h"
#include "framebuffer.h"
#include "font.h"
#include "text.h"
#include "wfont.h"
#include "vfs.h"
#include "dialog.h"
#include "drucker_ui.h"
#include "keyboard.h"
#include "mouse.h"
#include "timer.h"
#include "heap.h"
#include "string.h"
#include "sprache.h"

#define WP_W 660
#define WP_H 460
#define WP_FENSTER_MAX 4
#define WP_UNDO_MAX 64
#define WP_UNDO_BYTES (6L * 1024 * 1024)
#define WP_DATEI_MAX (4L * 1024 * 1024)
#define WP_EINZUG 28               /* Einrueckung der Aufzaehlung in Pixeln */

/* Befehle: Menue, Knoepfe und Tastenkuerzel laufen alle ueber wp_befehl() */
enum { B_NEU = 1, B_OEFFNEN, B_SPEICHERN, B_SPEICHERN_UNTER, B_DRUCKEN, B_BEENDEN, B_UEBER,
       B_ZURUECK, B_AUSSCHNEIDEN, B_KOPIEREN, B_EINFUEGEN, B_ALLES, B_SUCHEN, B_WEITER,
       B_FETT, B_KURSIV, B_UNTER, B_LINKS, B_MITTE, B_RECHTS, B_PUNKTE, B_KLEINER, B_GROESSER, B_PT_EINGABE,
       B_PT = 100 /* B_PT + Groesse */ };

struct wl { int s, e, abs, x, y, h, asc, pt; };             /* eine Bildschirmzeile; y = Lage im Dokument */
struct snap { uint8_t* m; long bytes; int len, nab, cur, anker, geaendert; };
enum pend { P_NICHTS, P_NEU, P_OEFFNEN, P_SCHLIESSEN };

struct wp_z {
    int win;
    struct wpd d;
    struct wpd_info info;                  /* Art der Datei und was beim Laden fehlte */
    char pfad[260];
    int geaendert, verlust;                /* verlust: beim Laden nicht alles uebernommen (Original nicht still ersetzen) */
    int cur, anker, wunsch_x;
    uint8_t akt_at, akt_pt;
    struct wl* zl; int nzl, capzl, breite, neu;
    int oben, rows, zeige, sb_zieh;
    int32_t ax, ay; uint32_t aw, ah;       /* Textflaeche beim letzten Zeichnen */
    uint32_t* bild; long bild_n;
    struct snap undo[WP_UNDO_MAX]; int nundo; long undo_bytes;
    int letzte_art, letzte_cur; uint64_t letzte_zeit;
    enum pend pend;
    char ziel[260]; enum wpd_art ziel_art; int zugesagt;   /* laufendes Speichern */
};
static struct wp_z slots[WP_FENSTER_MAX] = { { .win = -1 }, { .win = -1 }, { .win = -1 }, { .win = -1 } };
static struct wp_z* dialog_z;              /* fuer wen Oeffnen/Speichern/Groesse offen ist */
static struct wp_z* such_z;                /* Ziel von Suchen und Ersetzen */

static void speichern(struct wp_z* z);
static void speichern_unter(struct wp_z* z);
static void speichern_pruefen(struct wp_z* z);
static void oeffnen(struct wp_z* z);
static void suchen_oeffnen(struct wp_z* z);
static void weitersuchen(struct wp_z* z);
static void pend_ausfuehren(struct wp_z* z);

static struct wp_z* von_fenster(int id) {
    for (int i = 0; i < WP_FENSTER_MAX; i++) if (slots[i].win == id) return &slots[i];
    return 0;
}
static int lebt(const struct wp_z* z) { return z && z->win >= 0 && z->d.t; }

static int an_s(char* b, int pos, int max, const char* s) { while (*s && pos < max - 1) b[pos++] = *s++; b[pos] = 0; return pos; }
static int an_z(char* b, int pos, int max, long v) {
    char t[24]; int n = 0; if (v < 0) v = 0;
    do { t[n++] = (char)('0' + v % 10); v /= 10; } while (v);
    while (n && pos < max - 1) b[pos++] = t[--n];
    b[pos] = 0; return pos;
}
static void hinweis(const char* z1, const char* z2, const char* z3) { programm_hinweis_open("WordPad", z1, z2, z3); }

static const char* name_von(const char* pfad) {
    const char* n = pfad;
    for (int i = 0; pfad[i]; i++) if (pfad[i] == '\\') n = pfad + i + 1;
    return n;
}
static int endet(const char* s, const char* e) {
    int n = (int)strlen(s), m = (int)strlen(e);
    if (n < m) return 0;
    for (int i = 0; i < m; i++) { char c = s[n - m + i]; if (c >= 'a' && c <= 'z') c = (char)(c - 32); if (c != e[i]) return 0; }
    return 1;
}
static enum wpd_art art_aus_name(const char* p) { return endet(p, ".RTF") ? WPD_ART_RTF : endet(p, ".TXT") ? WPD_ART_TXT : WPD_ART_WPD; }

static void titel(struct wp_z* z) {
    char t[96]; int p = an_s(t, 0, sizeof t, "WordPad - ");
    an_s(t, p, sizeof t, z->pfad[0] ? name_von(z->pfad) : tr("Unbenannt"));
    if (z->win >= 0) wm_set_title(z->win, t);
}

/* ═══ Schrift ═══ */

static int schrift(void) { static int f = -1; if (f < 0) { int id = txt_system_familie("arial", 5); f = id >= 2 ? id : 0; } return f; }
static int px_von(int pt) { return (pt * 4 + 1) / 3; }
static int stil_von(uint8_t at) { return ((at & WPD_FETT) ? 1 : 0) | ((at & WPD_KURSIV) ? 2 : 0); }
static int u8(unsigned char c, char* b) {
    if (c == 0x80) { b[0] = (char)0xE2; b[1] = (char)0x82; b[2] = (char)0xAC; b[3] = 0; return 3; }
    if (c >= 128) { b[0] = (char)(0xC0 | (c >> 6)); b[1] = (char)(0x80 | (c & 0x3F)); b[2] = 0; return 2; }
    b[0] = (char)c; b[1] = 0; return 1;
}
/* Vorschub in 1/16 Pixel, gemerkt */
static int adv(unsigned char c, int pt, uint8_t at) {
    static struct { uint32_t k; int w; } merk[4096];
    if (c == '\t') return 16 * px_von(pt) * 3;
    uint32_t k = 1u | ((uint32_t)c << 1) | ((uint32_t)pt << 9) | ((uint32_t)stil_von(at) << 17);
    uint32_t h = (k * 2654435761u) >> 20;
    if (merk[h].k != k) {
        char b[4]; int n = u8(c, b);
        merk[h].w = (int)txt_breite16(b, 0, n, px_von(pt), schrift(), stil_von(at), 0, 0);
        merk[h].k = k;
    }
    return merk[h].w;
}
static int breite16(const struct wp_z* z, int a, int e) {
    int w = 0;
    for (int i = a; i < e; i++) w += adv((unsigned char)z->d.t[i], z->d.pt[i], z->d.at[i]);
    return w;
}

/* ═══ Umbruch ═══ */

static int zeile_neu(struct wp_z* z, struct wl* l) {
    if (z->nzl >= z->capzl) {
        int nc = z->capzl ? z->capzl * 2 : 256;
        struct wl* n = (struct wl*)kmalloc((size_t)nc * sizeof *n);
        if (!n) return -1;
        if (z->nzl) memcpy(n, z->zl, (size_t)z->nzl * sizeof *n);
        if (z->zl) kfree(z->zl);
        z->zl = n; z->capzl = nc;
    }
    z->zl[z->nzl++] = *l;
    return 0;
}
static void umbrechen(struct wp_z* z, int breite) {
    if (!z->neu && z->breite == breite && z->nzl) return;
    z->breite = breite; z->neu = 0; z->nzl = 0;
    const char* t = z->d.t;
    int i = 0, abs = 0, y = 0;
    for (;;) {
        int ende = i; while (ende < z->d.len && t[ende] != '\n') ende++;
        uint8_t f = z->d.ab[abs];
        int einzug = (f & WPD_PUNKT) ? WP_EINZUG : 0;
        int b = breite - einzug; if (b < 40) b = 40;
        int s = i;
        do {
            int k = s, w = 0, leer = -1, maxpt = 0;
            while (k < ende) {
                int a = adv((unsigned char)t[k], z->d.pt[k], z->d.at[k]);
                if (k > s && w + a > b * 16 && t[k] != ' ') break;
                w += a; if (t[k] == ' ' || t[k] == '\t') leer = k + 1;
                k++;
            }
            if (k < ende && leer > s) k = leer;
            int sicht = k; while (sicht > s && t[sicht - 1] == ' ') sicht--;
            for (int j = s; j < k; j++) if (z->d.pt[j] > maxpt) maxpt = z->d.pt[j];
            if (!maxpt) maxpt = k < z->d.len ? z->d.pt[k] : z->akt_pt;
            int px = px_von(maxpt), wpx = (breite16(z, s, sicht) + 15) / 16;
            struct wl l = { s, k, abs, einzug, y, px * 5 / 4, txt_aufstieg_f(px, schrift(), 0), maxpt };
            if ((f & WPD_AUSR) == WPD_MITTE && wpx < b) l.x += (b - wpx) / 2;
            else if ((f & WPD_AUSR) == WPD_RECHTS && wpx < b) l.x += b - wpx;
            if (zeile_neu(z, &l) != 0) return;
            y += l.h; s = k;
        } while (s < ende);
        if (ende >= z->d.len) break;
        i = ende + 1; abs++;
    }
}
static int zeile_von(const struct wp_z* z, int pos) {
    int lo = 0, hi = z->nzl - 1;
    while (lo < hi) { int m = (lo + hi + 1) / 2; if (z->zl[m].s <= pos) lo = m; else hi = m - 1; }
    return lo;
}
/* Ist das Zeilenende zugleich Absatzende? */
static int absatzende(const struct wp_z* z, int k) { return k + 1 >= z->nzl || z->zl[k + 1].abs != z->zl[k].abs; }
static int pos_bei_x(const struct wp_z* z, int k, int px) {
    const struct wl* l = &z->zl[k];
    int x16 = l->x * 16, i;
    for (i = l->s; i < l->e; i++) {
        int a = adv((unsigned char)z->d.t[i], z->d.pt[i], z->d.at[i]);
        if (px * 16 < x16 + a / 2) break;
        x16 += a;
    }
    if (i == l->e && !absatzende(z, k) && i > l->s) i--;
    return i;
}
static int x_von(const struct wp_z* z, int k, int pos) { return z->zl[k].x + breite16(z, z->zl[k].s, pos) / 16; }
static int oben_max(const struct wp_z* z, int hoehe) {
    int k = z->nzl, h = 0;
    while (k > 0 && h + z->zl[k - 1].h <= hoehe) h += z->zl[--k].h;
    return k < z->nzl ? k : (z->nzl ? z->nzl - 1 : 0);
}

/* ═══ Rueckgaengig ═══ */

static void undo_leeren(struct wp_z* z) {
    for (int i = 0; i < z->nundo; i++) kfree(z->undo[i].m);
    z->nundo = 0; z->undo_bytes = 0; z->letzte_art = 0;
}
static void undo_aeltesten_weg(struct wp_z* z) {
    z->undo_bytes -= z->undo[0].bytes; kfree(z->undo[0].m);
    for (int i = 1; i < z->nundo; i++) z->undo[i - 1] = z->undo[i];
    z->nundo--;
}
/* Stand vor einer Aenderung merken. art 1 = Tippen, 2 = Ruecktaste/Entf: eine Folge ergibt einen Schritt. */
static void merken(struct wp_z* z, int art) {
    uint64_t jetzt = timer_get_ticks();
    if (art && art == z->letzte_art && z->cur == z->letzte_cur && jetzt - z->letzte_zeit < 150 && z->nundo) { z->letzte_zeit = jetzt; return; }
    z->letzte_art = art; z->letzte_zeit = jetzt;
    long n = z->d.len, bytes = 3 * n + z->d.nab + 1;
    while (z->nundo && (z->nundo >= WP_UNDO_MAX || z->undo_bytes + bytes > WP_UNDO_BYTES)) undo_aeltesten_weg(z);
    struct snap s = { (uint8_t*)kmalloc((size_t)bytes), bytes, z->d.len, z->d.nab, z->cur, z->anker, z->geaendert };
    if (!s.m) { undo_leeren(z); hinweis("Zu wenig Arbeitsspeicher:", "Diese Aenderung laesst sich nicht", "rueckgaengig machen."); return; }
    memcpy(s.m, z->d.t, (size_t)n); memcpy(s.m + n, z->d.at, (size_t)n); memcpy(s.m + 2 * n, z->d.pt, (size_t)n);
    memcpy(s.m + 3 * n, z->d.ab, (size_t)z->d.nab);
    z->undo[z->nundo++] = s; z->undo_bytes += bytes;
}
static void zurueck(struct wp_z* z) {
    if (!z->nundo) return;
    struct snap s = z->undo[--z->nundo];
    long n = s.len;
    memcpy(z->d.t, s.m, (size_t)n); memcpy(z->d.at, s.m + n, (size_t)n); memcpy(z->d.pt, s.m + 2 * n, (size_t)n);
    memset(z->d.ab, 0, WPD_MAX_ABS); memcpy(z->d.ab, s.m + 3 * n, (size_t)s.nab);
    z->d.len = s.len; z->d.t[s.len] = 0; z->d.nab = s.nab;
    z->cur = s.cur; z->anker = s.anker; z->geaendert = s.geaendert;
    z->undo_bytes -= s.bytes; kfree(s.m);
    z->letzte_art = 0; z->neu = 1; z->zeige = 1;
}

/* ═══ Bearbeiten ═══ */

static int markiert(const struct wp_z* z, int* a, int* e) {
    *a = z->cur < z->anker ? z->cur : z->anker;
    *e = z->cur < z->anker ? z->anker : z->cur;
    return *a != *e;
}
/* Format der Werkzeugleiste aus der Umgebung der Schreibmarke (wie in Windows) */
static void format_uebernehmen(struct wp_z* z) {
    int c = z->cur;
    if (c > 0 && z->d.t[c - 1] != '\n') { z->akt_at = z->d.at[c - 1]; z->akt_pt = z->d.pt[c - 1]; }
    else if (c < z->d.len) { z->akt_at = z->d.at[c]; z->akt_pt = z->d.pt[c]; }
}
static void geaendert(struct wp_z* z) { z->geaendert = 1; z->neu = 1; z->zeige = 1; z->wunsch_x = -1; }

/* Markierung (oder Stelle) durch s ersetzen. Passt nicht alles hinein, wird das gemeldet. */
static int ersetzen(struct wp_z* z, int a, int e, const char* s, const uint8_t* at, const uint8_t* pt, int n) {
    int k = wpd_ersetzen(&z->d, a, e, s, at, pt, z->akt_at, z->akt_pt, n);
    z->cur = z->anker = a + k; z->letzte_cur = z->cur;
    geaendert(z);
    if (k < n) {
        char z2[80]; int p = an_z(z2, 0, sizeof z2, k); p = an_s(z2, p, sizeof z2, tr(" von ")); p = an_z(z2, p, sizeof z2, n); an_s(z2, p, sizeof z2, tr(" Zeichen uebernommen."));
        hinweis("Das Dokument ist voll (Grenze: 262144", "Zeichen oder 10000 Absaetze).", z2);
    }
    return k;
}
static void tippen(struct wp_z* z, char c) {
    int a, e, hat = markiert(z, &a, &e);
    int abs = wpd_absatz(&z->d, a);
    if (c == '\n' && !hat && (z->d.ab[abs] & WPD_PUNKT) && (a == 0 || z->d.t[a - 1] == '\n') && (a >= z->d.len || z->d.t[a] == '\n')) {
        merken(z, 0); z->d.ab[abs] &= (uint8_t)~WPD_PUNKT; geaendert(z); return;      /* leerer Punkt: Aufzaehlung beenden */
    }
    merken(z, hat || c == '\n' ? 0 : 1);
    ersetzen(z, a, e, &c, 0, 0, 1);
}
static void loeschen(struct wp_z* z, int rueckwaerts) {
    int a, e, hat = markiert(z, &a, &e);
    if (!hat) {
        if (rueckwaerts) {
            int abs = wpd_absatz(&z->d, a);
            if ((z->d.ab[abs] & WPD_PUNKT) && (a == 0 || z->d.t[a - 1] == '\n')) { merken(z, 0); z->d.ab[abs] &= (uint8_t)~WPD_PUNKT; geaendert(z); return; }
            if (a <= 0) return;
            a--;
        } else { if (e >= z->d.len) return; e++; }
    }
    merken(z, hat ? 0 : 2);
    ersetzen(z, a, e, "", 0, 0, 0);
}
static int kopieren(struct wp_z* z) {
    int a, e;
    if (!markiert(z, &a, &e)) return 0;
    char c = z->d.t[e]; z->d.t[e] = 0; wg_hook_zw_setzen(z->d.t + a); z->d.t[e] = c;
    if (!wg_hook_zw_lesen()) { hinweis("Zu wenig Arbeitsspeicher:", "Nichts wurde kopiert.", 0); return 0; }
    return 1;
}
static void einfuegen(struct wp_z* z) {
    const char* q = wg_hook_zw_lesen();
    if (!q || !*q) return;
    long n = (long)strlen(q); if (n > WPD_MAX_ZEICHEN + 1) n = WPD_MAX_ZEICHEN + 1;   /* mehr passt nie: ersetzen() meldet es */
    char* b = (char*)kmalloc((size_t)n + 1);
    if (!b) { hinweis("Zu wenig Arbeitsspeicher:", "Nichts wurde eingefuegt.", 0); return; }
    long m = 0, weg = 0;
    for (long i = 0; q[i] && m < n; i++) {
        unsigned char c = (unsigned char)q[i];
        if (c == '\r') continue;
        if ((c < 32 && c != '\n' && c != '\t') || c == 127 || (c > 128 && c < 160)) { weg++; continue; }
        b[m++] = (char)c;
    }
    int a, e; markiert(z, &a, &e);
    merken(z, 0);
    int k = ersetzen(z, a, e, b, 0, 0, (int)m);
    kfree(b);
    if (weg && k == m) { char t[80]; int p = an_z(t, 0, sizeof t, weg); an_s(t, p, sizeof t, tr(" Steuerzeichen ausgelassen.")); hinweis("Eingefuegt.", t, 0); }
}
static void zeichenformat(struct wp_z* z, uint8_t bit) {
    int a, e;
    if (!markiert(z, &a, &e)) { z->akt_at ^= bit; return; }
    int alle = 1; for (int i = a; i < e; i++) if (z->d.t[i] != '\n' && !(z->d.at[i] & bit)) alle = 0;
    merken(z, 0);
    for (int i = a; i < e; i++) if (z->d.t[i] != '\n') z->d.at[i] = (uint8_t)(alle ? z->d.at[i] & ~bit : z->d.at[i] | bit);
    z->akt_at = (uint8_t)(alle ? z->akt_at & ~bit : z->akt_at | bit);
    int c = z->cur, k = z->anker; geaendert(z); z->cur = c; z->anker = k;
}
static void groesse(struct wp_z* z, int pt) {
    if (pt < WPD_PT_MIN) pt = WPD_PT_MIN;
    if (pt > WPD_PT_MAX) pt = WPD_PT_MAX;
    z->akt_pt = (uint8_t)pt;
    int a, e;
    if (markiert(z, &a, &e)) { merken(z, 0); for (int i = a; i < e; i++) z->d.pt[i] = (uint8_t)pt; geaendert(z); }
    else if (z->cur < z->d.len && z->d.t[z->cur] == '\n' && (z->cur == 0 || z->d.t[z->cur - 1] == '\n')) { merken(z, 0); z->d.pt[z->cur] = (uint8_t)pt; geaendert(z); }
    else z->neu = 1;
}
static const uint8_t stufen[] = { 8, 9, 10, 11, 12, 14, 16, 18, 20, 24, 28, 36, 48, 72, 96 };
static void groesse_stufe(struct wp_z* z, int richtung) {
    int pt = z->akt_pt, n = (int)sizeof stufen;
    if (richtung > 0) { for (int i = 0; i < n; i++) if (stufen[i] > pt) { groesse(z, stufen[i]); return; } }
    else { for (int i = n - 1; i >= 0; i--) if (stufen[i] < pt) { groesse(z, stufen[i]); return; } }
}
/* wert: WPD_LINKS/MITTE/RECHTS oder WPD_PUNKT (umschalten) fuer alle Absaetze der Markierung */
static void absatzformat(struct wp_z* z, int wert) {
    int a, e; markiert(z, &a, &e);
    int p = wpd_absatz(&z->d, a), q = wpd_absatz(&z->d, e > a && z->d.t[e - 1] == '\n' ? e - 1 : e);
    int alle = 1; for (int i = p; i <= q; i++) if (!(z->d.ab[i] & WPD_PUNKT)) alle = 0;
    merken(z, 0);
    for (int i = p; i <= q; i++) {
        if (wert == WPD_PUNKT) z->d.ab[i] = (uint8_t)(alle ? z->d.ab[i] & ~WPD_PUNKT : z->d.ab[i] | WPD_PUNKT);
        else z->d.ab[i] = (uint8_t)((z->d.ab[i] & ~WPD_AUSR) | wert);
    }
    int c = z->cur, k = z->anker; geaendert(z); z->cur = c; z->anker = k;
}

/* ═══ Drucken ═══ */

static void drucken(struct wp_z* z) {
    long max = (long)z->d.len * 3 + (long)z->d.nab * 6 + 8, n = 0;
    char* t = (char*)kmalloc((size_t)max);
    uint8_t* at = (uint8_t*)kmalloc((size_t)max);
    uint8_t* pt = (uint8_t*)kmalloc((size_t)max);
    uint8_t* au = (uint8_t*)kmalloc((size_t)z->d.nab);
    if (!t || !at || !pt || !au) hinweis("Zu wenig Arbeitsspeicher", "fuer den Druckauftrag.", 0);
    else {
        int abs = 0, neu = 1;
        for (int i = 0; i <= z->d.len; i++) {
            if (neu) {
                neu = 0; au[abs] = (uint8_t)(z->d.ab[abs] & WPD_AUSR);
                if (z->d.ab[abs] & WPD_PUNKT) {
                    static const char punkt[] = "\xE2\x80\xA2  ";
                    for (int k = 0; punkt[k]; k++) { t[n] = punkt[k]; at[n] = 0; pt[n] = i < z->d.len ? z->d.pt[i] : WPD_PT; n++; }
                }
            }
            if (i == z->d.len) break;
            if (z->d.t[i] == '\n') { t[n] = '\n'; at[n] = 0; pt[n] = z->d.pt[i]; n++; abs++; neu = 1; continue; }
            char b[4]; int m = u8((unsigned char)z->d.t[i], b);
            for (int k = 0; k < m; k++) { t[n] = b[k]; at[n] = z->d.at[i]; pt[n] = z->d.pt[i]; n++; }
        }
        t[n] = 0;
        druckdialog_text_fmt("WordPad", t, (int)n, at, pt, au, z->d.nab);
    }
    if (t) kfree(t);
    if (at) kfree(at);
    if (pt) kfree(pt);
    if (au) kfree(au);
}

/* ═══ Abfragefenster (ungespeichert, gekuerzt geladen, TXT ohne Format) ═══ */

static int frage_win = -1;
WM_ID_REG(frage_win)
static struct wp_z* frage_z;
static char frage_t[3][120];
static const char* frage_k[3];
static void (*frage_cb)(struct wp_z*, int);

static int knopf_b(const char* s) { return (int)wg_text_breite(s) + 20; }
static void frage_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    (void)id;
    fb_fill_rect(x, y, w, h, WG_HINTERGRUND);
    for (int i = 0; i < 3; i++) wg_text(x + 10, y + 10 + i * 18, frage_t[i], 0);
    int bx = 10;
    for (int i = 0; i < 3; i++) { wg_knopf(x + bx, y + h - 12 - WG_KNOPF_H, (uint32_t)knopf_b(frage_k[i]), WG_KNOPF_H, frage_k[i], 0, 1); bx += knopf_b(frage_k[i]) + 8; }
}
static void frage_schliessen(int wahl) {
    void (*cb)(struct wp_z*, int) = frage_cb;
    if (frage_win >= 0) wm_destroy_window(frage_win);
    frage_win = -1; frage_cb = 0;
    if (cb && lebt(frage_z)) cb(frage_z, wahl);
}
static void frage_event(int id, int type, int p1, int p2) {
    if (type == WM_EVENT_CLOSE) { frage_schliessen(2); return; }
    if (type != WM_EVENT_CLICK) return;
    int32_t ox, oy, cx, cy; uint32_t cw, ch;
    wm_client_offset(id, &ox, &oy); wm_get_client_rect(id, &cx, &cy, &cw, &ch);
    int bx = 10;
    for (int i = 0; i < 3; i++) {
        if (wg_knopf_getroffen(bx, (int32_t)ch - 12 - WG_KNOPF_H, (uint32_t)knopf_b(frage_k[i]), WG_KNOPF_H, p1 - ox, p2 - oy)) { frage_schliessen(i); return; }
        bx += knopf_b(frage_k[i]) + 8;
    }
}
/* Knopf 3 ist immer "Abbrechen" (= auch das Schliessen-Kreuz) */
static int fragen(struct wp_z* z, const char* z1, const char* z2, const char* z3, const char* k1, const char* k2, void (*cb)(struct wp_z*, int)) {
    if (frage_win >= 0) { wm_focus_window(frage_win); return -1; }     /* nur eine Abfrage gleichzeitig */
    frage_z = z; frage_cb = cb;
    an_s(frage_t[0], 0, sizeof frage_t[0], z1); an_s(frage_t[1], 0, sizeof frage_t[1], z2); an_s(frage_t[2], 0, sizeof frage_t[2], z3);
    frage_k[0] = k1; frage_k[1] = k2; frage_k[2] = "Abbrechen";
    int w = knopf_b(k1) + knopf_b(k2) + knopf_b(frage_k[2]) + 16 + 20;
    for (int i = 0; i < 3; i++) { int b = (int)wg_text_breite(frage_t[i]) + 20; if (b > w) w = b; }
    if (w < 300) w = 300;
    frage_win = wm_create_window("WordPad", 160, 120, (uint32_t)(w + 8), 150, 0);
    if (frage_win < 0) { frage_cb = 0; hinweis("Die Abfrage liess sich nicht", "oeffnen. Nichts wurde geaendert.", 0); return -1; }
    wm_set_paint_callback(frage_win, frage_paint);
    wm_set_event_callback(frage_win, frage_event);
    return 0;
}

/* ═══ Neu, Oeffnen, Speichern ═══ */

static void zuruecksetzen(struct wp_z* z) {
    wpd_leeren(&z->d);
    memset(&z->info, 0, sizeof z->info);
    z->pfad[0] = 0; z->geaendert = 0; z->verlust = 0;
    z->cur = z->anker = 0; z->wunsch_x = -1; z->akt_at = 0; z->akt_pt = WPD_PT;
    z->oben = 0; z->neu = 1; z->sb_zieh = 0;
    undo_leeren(z);
}
static void laden(struct wp_z* z, const char* pfad) {
    struct vfs_dirent de;
    long gross = vfs_stat(pfad, &de) == 0 ? (long)de.size : -1;
    int fd = gross >= 0 ? vfs_open(pfad) : -1;
    long will = gross < WP_DATEI_MAX ? gross : WP_DATEI_MAX, n = 0;
    char* b = fd >= 0 ? (char*)kmalloc((size_t)will + 1) : 0;
    if (b) while (n < will) { int r = vfs_read(fd, b + n, (int)(will - n)); if (r <= 0) break; n += r; }
    if (fd >= 0) vfs_close(fd);
    if (!b || n < will) {
        if (b) kfree(b);
        hinweis("Datei konnte nicht", "geladen werden.", 0);
        return;
    }
    b[n] = 0;
    zuruecksetzen(z);
    wpd_laden(&z->d, b, n, &z->info);
    kfree(b);
    if (gross > n) z->info.zeichen_weg += gross - n;
    an_s(z->pfad, 0, sizeof z->pfad, pfad);
    z->cur = z->anker = 0;
    format_uebernehmen(z);
    titel(z);
    z->verlust = z->info.zeichen_weg || z->info.ersetzt || z->info.ohne;
    if (z->verlust) {
        char z1[120] = "", z2[120] = "";
        int p = 0;
        if (z->info.zeichen_weg) { p = an_z(z1, p, sizeof z1, z->info.zeichen_weg); p = an_s(z1, p, sizeof z1, tr(" Zeichen passen nicht mehr hinein. ")); }
        if (z->info.ersetzt) { p = an_z(z1, p, sizeof z1, z->info.ersetzt); an_s(z1, p, sizeof z1, tr(" Zeichen ersetzt.")); }
        static const struct { int bit; const char* name; } was[] = { { WPD_OHNE_BILDER, "Bilder" }, { WPD_OHNE_TABELLEN, "Tabellen" },
            { WPD_OHNE_EFFEKTE, "Farben/Effekte" }, { WPD_OHNE_SCHRIFT, "Schriftarten" }, { WPD_OHNE_KOPF, "Kopfzeilen/Objekte" } };
        int q = 0;
        for (int i = 0; i < 5; i++) if (z->info.ohne & was[i].bit) { q = an_s(z2, q, sizeof z2, q ? ", " : tr("Nicht uebernommen: ")); q = an_s(z2, q, sizeof z2, tr(was[i].name)); }
        hinweis(z1[0] ? z1 : z2, z1[0] ? z2 : "", "Die Datei selbst ist unveraendert.");
    }
    wm_mark_dirty();
}

/* Erst vollstaendig daneben schreiben, dann das Original ersetzen */
static int datei_schreiben(const char* pfad, const char* b, long n) {
    char tmp[264]; int p = an_s(tmp, 0, sizeof tmp, pfad); an_s(tmp, p, sizeof tmp, "~");
    if (vfs_exists(tmp)) vfs_delete(tmp);
    if (vfs_create(tmp) != 0) return -1;
    int fd = vfs_open(tmp);
    long g = 0;
    if (fd >= 0) {
        while (g < n) { int r = vfs_write(fd, b + g, (int)(n - g)); if (r <= 0) break; g += r; }
        vfs_close(fd);
    }
    if (fd < 0 || g != n) { vfs_delete(tmp); return -1; }
    if (vfs_exists(pfad) && vfs_delete(pfad) != 0) { vfs_delete(tmp); return -1; }
    if (vfs_rename(tmp, name_von(pfad)) != 0) return -2;
    return 0;
}
static void schreiben(struct wp_z* z) {
    struct wpd_info art = z->info;
    if (z->ziel_art != z->info.art || !z->pfad[0]) { art.utf8 = art.bom = art.crlf = 0; }
    art.art = z->ziel_art;
    char* b = 0; long n = 0;
    int r = wpd_schreiben(&z->d, &art, &b, &n) == 0 ? datei_schreiben(z->ziel, b, n) : -1;
    if (b) kfree(b);
    if (r != 0) {
        if (r == -2) hinweis("Umbenennen fehlgeschlagen. Der Inhalt", "steht in der Datei mit ~ am Ende:", z->ziel);
        else hinweis("Datei konnte nicht", "gespeichert werden.", 0);
        z->pend = P_NICHTS;
        return;
    }
    an_s(z->pfad, 0, sizeof z->pfad, z->ziel);
    z->info = art; z->info.zeichen_weg = z->info.ersetzt = 0; z->info.ohne = 0;
    z->geaendert = 0; z->verlust = 0; z->letzte_art = 0;
    for (int i = 0; i < z->nundo; i++) z->undo[i].geaendert = 1;
    titel(z);
    pend_ausfuehren(z);
}
static void frage_verlust(struct wp_z* z, int wahl) {
    if (wahl == 0) speichern_unter(z);
    else if (wahl == 1) { z->zugesagt |= 1; speichern_pruefen(z); }
    else z->pend = P_NICHTS;
}
static void frage_txt(struct wp_z* z, int wahl) {
    if (wahl == 0) {                                    /* als .WPD: gleicher Name, andere Endung */
        int n = (int)strlen(z->ziel);
        if (n >= 4) an_s(z->ziel, n - 4, sizeof z->ziel, ".WPD");
        z->ziel_art = WPD_ART_WPD;
        if (vfs_exists(z->ziel)) { an_s(z->pfad, 0, sizeof z->pfad, z->ziel); speichern_unter(z); }   /* vorhandene Datei: im Dialog entscheiden */
        else schreiben(z);
    } else if (wahl == 1) { z->zugesagt |= 2; speichern_pruefen(z); }
    else z->pend = P_NICHTS;
}
static void speichern_pruefen(struct wp_z* z) {
    if (z->verlust && !(z->zugesagt & 1) && strcmp(z->ziel, z->pfad) == 0) {
        if (fragen(z, tr("Beim Oeffnen wurde nicht alles uebernommen."), tr("Speichern ersetzt das Original durch"), tr("diese Fassung."),
                   "Anderer Name...", "Ersetzen", frage_verlust) != 0) z->pend = P_NICHTS;
        return;
    }
    if (z->ziel_art == WPD_ART_TXT && !(z->zugesagt & 2) && wpd_hat_format(&z->d)) {
        if (fragen(z, tr(".TXT speichert nur den Text."), tr("Fett, Groesse, Ausrichtung und so"), tr("weiter gehen in der Datei verloren."),
                   "Als .WPD", "Als .TXT", frage_txt) != 0) z->pend = P_NICHTS;
        return;
    }
    schreiben(z);
}
static void speichern_cb(int ok, const char* pfad) {
    struct wp_z* z = dialog_z;
    if (!lebt(z)) return;
    if (!ok) { z->pend = P_NICHTS; return; }
    an_s(z->ziel, 0, sizeof z->ziel - 8, pfad);
    const char* n = name_von(z->ziel);
    int punkt = 0; for (int i = 0; n[i]; i++) if (n[i] == '.') punkt = 1;
    if (!punkt) an_s(z->ziel, (int)strlen(z->ziel), sizeof z->ziel, ".WPD");
    else if (!endet(z->ziel, ".WPD") && !endet(z->ziel, ".RTF") && !endet(z->ziel, ".TXT")) {
        z->pend = P_NICHTS; hinweis("Nicht gespeichert: WordPad speichert", "nur .WPD, .RTF und .TXT.", 0); return;
    }
    z->ziel_art = art_aus_name(z->ziel); z->zugesagt = 0;
    speichern_pruefen(z);
}
static void speichern_unter(struct wp_z* z) {
    dialog_z = z;
    static char vorschlag[96];
    if (!z->pfad[0]) an_s(vorschlag, 0, sizeof vorschlag, "UNBENANNT.WPD");
    else {
        an_s(vorschlag, 0, sizeof vorschlag - 8, name_von(z->pfad));
        if (z->verlust) {                               /* anderer Name als das Original */
            int n = (int)strlen(vorschlag), p = n; while (p > 0 && vorschlag[p] != '.') p--;
            char end[16]; an_s(end, 0, sizeof end, p ? vorschlag + p : ".WPD");
            if (!p) p = n;
            p = an_s(vorschlag, p, sizeof vorschlag, "-2"); an_s(vorschlag, p, sizeof vorschlag, end);
        }
    }
    dialog_datei_speichern("*.WPD;*.RTF;*.TXT", vorschlag, speichern_cb);
}
static void speichern(struct wp_z* z) {
    if (!z->pfad[0]) { speichern_unter(z); return; }
    an_s(z->ziel, 0, sizeof z->ziel, z->pfad);
    z->ziel_art = z->info.art; z->zugesagt = 0;
    speichern_pruefen(z);
}
static void oeffnen_cb(int ok, const char* pfad) {
    if (ok && lebt(dialog_z)) laden(dialog_z, pfad);
}
static void oeffnen(struct wp_z* z) { dialog_z = z; dialog_datei_oeffnen("*.WPD;*.RTF;*.TXT", oeffnen_cb); }

static void schliessen(struct wp_z* z) {
    int id = z->win; z->win = -1;
    undo_leeren(z);
    wpd_frei(&z->d);
    if (z->zl) kfree(z->zl);
    if (z->bild) kfree(z->bild);
    z->zl = 0; z->nzl = z->capzl = 0; z->bild = 0; z->bild_n = 0;
    wm_destroy_window(id);
}
static void pend_ausfuehren(struct wp_z* z) {
    enum pend a = z->pend;
    z->pend = P_NICHTS;
    if (a == P_NEU) { zuruecksetzen(z); titel(z); wm_mark_dirty(); }
    else if (a == P_OEFFNEN) oeffnen(z);
    else if (a == P_SCHLIESSEN) schliessen(z);
}
static void frage_ungespeichert(struct wp_z* z, int wahl) {
    if (wahl == 0) speichern(z);
    else if (wahl == 1) pend_ausfuehren(z);
    else z->pend = P_NICHTS;
}
static void ungespeichert(struct wp_z* z, enum pend a) {
    z->pend = a;
    if (!z->geaendert) { pend_ausfuehren(z); return; }
    char z1[120]; int p = an_s(z1, 0, sizeof z1, tr("Die Aenderungen an ")); p = an_s(z1, p, sizeof z1, z->pfad[0] ? name_von(z->pfad) : tr("Unbenannt")); an_s(z1, p, sizeof z1, tr(" wurden"));
    if (fragen(z, z1, tr("noch nicht gespeichert."), tr("Moechten Sie sie speichern?"), "Ja", "Nein", frage_ungespeichert) != 0) z->pend = P_NICHTS;
}

/* ═══ Suchen und Ersetzen ═══ */

static int such_win = -1;
WM_ID_REG(such_win)
static struct wg_textfeld such_feld, neu_feld;
static int such_gross;
static char such_meldung[80];

static char klein(char c) {
    unsigned char u = (unsigned char)c;
    if ((u >= 'A' && u <= 'Z') || (u >= 0xC0 && u <= 0xDE && u != 0xD7)) return (char)(u + 32);
    return c;
}
static int passt(const struct wp_z* z, int pos, const char* s, int n) {
    if (pos + n > z->d.len) return 0;
    for (int i = 0; i < n; i++) if (such_gross ? z->d.t[pos + i] != s[i] : klein(z->d.t[pos + i]) != klein(s[i])) return 0;
    return 1;
}
static void weitersuchen(struct wp_z* z) {
    int n = (int)such_feld.laenge, a, e;
    if (!n) { suchen_oeffnen(z); return; }
    markiert(z, &a, &e);
    for (int i = 0; i <= z->d.len; i++) {
        int p = (e + i) % (z->d.len + 1);
        if (passt(z, p, such_feld.text, n)) {
            z->anker = p; z->cur = p + n; z->zeige = 1; format_uebernehmen(z);
            such_meldung[0] = 0; wm_mark_dirty(); return;
        }
    }
    an_s(such_meldung, 0, sizeof such_meldung, tr("Nicht gefunden."));
    if (such_win < 0) hinweis("Nicht gefunden.", 0, 0);
    wm_mark_dirty();
}
/* eine Fundstelle [p, p+n) ersetzen; Format des ersten Zeichens bleibt. Rueckgabe: 1 = vollstaendig */
static int stelle_ersetzen(struct wp_z* z, int p, int n) {
    z->akt_at = z->d.at[p]; z->akt_pt = z->d.pt[p];
    return ersetzen(z, p, p + n, neu_feld.text, 0, 0, (int)neu_feld.laenge) == (int)neu_feld.laenge;
}
static void ersetzen_eins(struct wp_z* z) {
    int n = (int)such_feld.laenge, a, e;
    if (n && markiert(z, &a, &e) && e - a == n && passt(z, a, such_feld.text, n)) { merken(z, 0); if (!stelle_ersetzen(z, a, n)) return; }
    weitersuchen(z);
}
static void ersetzen_alle(struct wp_z* z) {
    int n = (int)such_feld.laenge, anz = 0;
    if (!n) return;
    for (int p = 0; p + n <= z->d.len; ) {
        if (!passt(z, p, such_feld.text, n)) { p++; continue; }
        if (!anz) merken(z, 0);
        if (!stelle_ersetzen(z, p, n)) break;          /* Dokument voll: ersetzen() hat es gemeldet */
        anz++; p += (int)neu_feld.laenge;
    }
    int q = an_z(such_meldung, 0, sizeof such_meldung, anz); an_s(such_meldung, q, sizeof such_meldung, tr(" mal ersetzt."));
    wm_mark_dirty();
}
#define SU_W 400
#define SU_H 190
static const struct { int x, y, w; const char* name; } su_knopf[3] = { { 10, 112, 112, "Weitersuchen" }, { 130, 112, 96, "Ersetzen" }, { 234, 112, 128, "Alle ersetzen" } };
static void such_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    (void)id;
    fb_fill_rect(x, y, w, h, WG_HINTERGRUND);
    wg_text(x + 10, y + 14, "Suchen nach:", 0);
    wg_textfeld_zeichnen(&such_feld, x + 140, y + 10, w - 150);
    wg_text(x + 10, y + 46, "Ersetzen durch:", 0);
    wg_textfeld_zeichnen(&neu_feld, x + 140, y + 42, w - 150);
    wg_haekchen(x + 10, y + 80, "Gross-/Kleinschreibung", such_gross, 1);
    for (int i = 0; i < 3; i++) wg_knopf(x + su_knopf[i].x, y + su_knopf[i].y, (uint32_t)su_knopf[i].w, WG_KNOPF_H, su_knopf[i].name, 0, 1);
    wg_text(x + 10, y + 146, such_meldung, 0);
}
static void such_event(int id, int type, int p1, int p2) {
    if (type == WM_EVENT_CLOSE) { wm_destroy_window(id); such_win = -1; return; }
    if (type == WM_EVENT_KEY) {
        if (p1 == '\t') { int s = such_feld.aktiv; such_feld.aktiv = !s; neu_feld.aktiv = s; wm_mark_dirty(); return; }
        if (p1 == KEY_CODE_F1 + 2) { if (lebt(such_z)) weitersuchen(such_z); return; }
        int r = wg_textfeld_taste(neu_feld.aktiv ? &neu_feld : &such_feld, (char)p1);
        if (r == 2 && lebt(such_z)) weitersuchen(such_z);
        else if (r) { such_meldung[0] = 0; wm_mark_dirty(); }
        return;
    }
    if (type != WM_EVENT_CLICK) return;
    int32_t ox, oy, cx, cy; uint32_t cw, ch;
    wm_client_offset(id, &ox, &oy); wm_get_client_rect(id, &cx, &cy, &cw, &ch);
    int rx = p1 - ox, ry = p2 - oy;
    if (wg_textfeld_getroffen(140, 10, cw - 150, rx, ry)) { such_feld.aktiv = 1; neu_feld.aktiv = 0; }
    else if (wg_textfeld_getroffen(140, 42, cw - 150, rx, ry)) { neu_feld.aktiv = 1; such_feld.aktiv = 0; }
    else if (wg_haekchen_getroffen(10, 80, "Gross-/Kleinschreibung", rx, ry)) such_gross = !such_gross;
    else if (!lebt(such_z)) an_s(such_meldung, 0, sizeof such_meldung, tr("Das Dokument ist geschlossen."));
    else for (int i = 0; i < 3; i++) if (wg_knopf_getroffen(su_knopf[i].x, su_knopf[i].y, (uint32_t)su_knopf[i].w, WG_KNOPF_H, rx, ry)) {
        if (i == 0) weitersuchen(such_z); else if (i == 1) ersetzen_eins(such_z); else ersetzen_alle(such_z);
    }
    wm_mark_dirty();
}
static void suchen_oeffnen(struct wp_z* z) {
    such_z = z; such_meldung[0] = 0;
    int a, e;
    if (markiert(z, &a, &e) && e - a < 120) {          /* markierter Text ist der Vorschlag */
        char c = z->d.t[e]; z->d.t[e] = 0;
        if (!strchr(z->d.t + a, '\n')) wg_textfeld_init(&such_feld, z->d.t + a);
        z->d.t[e] = c;
    }
    such_feld.aktiv = 1; neu_feld.aktiv = 0;
    if (such_win >= 0) { wm_focus_window(such_win); return; }
    such_win = wm_create_window("Suchen und Ersetzen", 220, 140, SU_W, SU_H, 0);
    if (such_win >= 0) {
        wm_cursortasten(such_win);
        wm_set_paint_callback(such_win, such_paint);
        wm_set_event_callback(such_win, such_event);
    }
}

/* ═══ Befehle ═══ */

static void pt_eingabe(const char* t) {
    int v = 0; for (int i = 0; t[i] >= '0' && t[i] <= '9' && v < 1000; i++) v = v * 10 + (t[i] - '0');
    if (!lebt(dialog_z)) return;
    if (v < WPD_PT_MIN || v > WPD_PT_MAX) { hinweis("Moeglich sind Groessen von 6 bis 96.", 0, 0); return; }
    groesse(dialog_z, v);
    wm_mark_dirty();
}
static void wp_befehl(struct wp_z* z, int b) {
    if (b >= B_PT) groesse(z, b - B_PT);
    else switch (b) {
        case B_NEU: ungespeichert(z, P_NEU); break;
        case B_OEFFNEN: ungespeichert(z, P_OEFFNEN); break;
        case B_SPEICHERN: z->pend = P_NICHTS; speichern(z); break;
        case B_SPEICHERN_UNTER: z->pend = P_NICHTS; speichern_unter(z); break;
        case B_DRUCKEN: drucken(z); break;
        case B_BEENDEN: ungespeichert(z, P_SCHLIESSEN); break;
        case B_UEBER: programm_about_open(); break;
        case B_ZURUECK: zurueck(z); format_uebernehmen(z); break;
        case B_AUSSCHNEIDEN: if (kopieren(z)) loeschen(z, 0); break;
        case B_KOPIEREN: kopieren(z); break;
        case B_EINFUEGEN: einfuegen(z); break;
        case B_ALLES: z->anker = 0; z->cur = z->d.len; break;
        case B_SUCHEN: suchen_oeffnen(z); break;
        case B_WEITER: such_z = z; weitersuchen(z); break;
        case B_FETT: zeichenformat(z, WPD_FETT); break;
        case B_KURSIV: zeichenformat(z, WPD_KURSIV); break;
        case B_UNTER: zeichenformat(z, WPD_UNTER); break;
        case B_LINKS: absatzformat(z, WPD_LINKS); break;
        case B_MITTE: absatzformat(z, WPD_MITTE); break;
        case B_RECHTS: absatzformat(z, WPD_RECHTS); break;
        case B_PUNKTE: absatzformat(z, WPD_PUNKT); break;
        case B_KLEINER: groesse_stufe(z, -1); break;
        case B_GROESSER: groesse_stufe(z, 1); break;
        case B_PT_EINGABE: {
            char v[8]; an_z(v, 0, sizeof v, z->akt_pt);
            dialog_z = z;
            programm_eingabe_open("Schriftgroesse", "Groesse (6 bis 96):", v, pt_eingabe, 0);
            break;
        }
        default: break;
    }
    wm_mark_dirty();
}

/* ═══ Werkzeugleiste ═══ */

static const int leiste[] = { B_NEU, B_OEFFNEN, B_SPEICHERN, B_DRUCKEN, 0, B_AUSSCHNEIDEN, B_KOPIEREN, B_EINFUEGEN, 0, B_ZURUECK, B_SUCHEN, -1,
                              B_FETT, B_KURSIV, B_UNTER, 0, B_KLEINER, B_PT_EINGABE, B_GROESSER, 0, B_LINKS, B_MITTE, B_RECHTS, B_PUNKTE };
#define LEISTE_N ((int)(sizeof leiste / sizeof leiste[0]))
#define LEISTE_KH 22
struct knopf { int b, x, y, w, an, aktiv; const char* text; };

/* Lage aller Knoepfe bei Fensterbreite w (bricht um). Rueckgabe: Hoehe der Leiste */
static int leiste_bauen(struct wp_z* z, int w, struct knopf* k, int* n) {
    static char pt[12];
    int a = an_z(pt, 0, sizeof pt, z->akt_pt); an_s(pt, a, sizeof pt, " pt");
    int x = 4, y = 3, m = 0, se, sa;
    int abs = wpd_absatz(&z->d, z->cur); uint8_t f = z->d.ab[abs];
    int hat = markiert(z, &sa, &se);
    for (int i = 0; i < LEISTE_N; i++) {
        int b = leiste[i];
        if (b == -1) { x = 4; y += LEISTE_KH + 2; continue; }
        if (b == 0) { x += 8; continue; }
        const char* t = ""; int an = 0, aktiv = 1;
        switch (b) {
            case B_NEU: t = "Neu"; break;                  case B_OEFFNEN: t = "Oeffnen"; break;
            case B_SPEICHERN: t = "Speichern"; break;      case B_DRUCKEN: t = "Drucken"; break;
            case B_AUSSCHNEIDEN: t = "Ausschneiden"; aktiv = hat; break;
            case B_KOPIEREN: t = "Kopieren"; aktiv = hat; break;
            case B_EINFUEGEN: t = "Einfuegen"; aktiv = wg_hook_zw_lesen() != 0; break;
            case B_ZURUECK: t = "Rueckgaengig"; aktiv = z->nundo > 0; break;
            case B_SUCHEN: t = "Suchen"; break;
            case B_FETT: t = "Fett"; an = z->akt_at & WPD_FETT; break;
            case B_KURSIV: t = "Kursiv"; an = z->akt_at & WPD_KURSIV; break;
            case B_UNTER: t = "Unterstrichen"; an = z->akt_at & WPD_UNTER; break;
            case B_KLEINER: t = "-"; break;                case B_PT_EINGABE: t = pt; break;
            case B_GROESSER: t = "+"; break;
            case B_LINKS: t = "Links"; an = (f & WPD_AUSR) == WPD_LINKS; break;
            case B_MITTE: t = "Mitte"; an = (f & WPD_AUSR) == WPD_MITTE; break;
            case B_RECHTS: t = "Rechts"; an = (f & WPD_AUSR) == WPD_RECHTS; break;
            case B_PUNKTE: t = "Liste"; an = f & WPD_PUNKT; break;
        }
        int bw = (int)wg_text_breite(t) + 14; if (bw < 24) bw = 24;
        if (x + bw > w - 4 && x > 4) { x = 4; y += LEISTE_KH + 2; }
        k[m].b = b; k[m].x = x; k[m].y = y; k[m].w = bw; k[m].an = an != 0; k[m].aktiv = aktiv; k[m].text = t; m++;
        x += bw + 2;
    }
    *n = m;
    return y + LEISTE_KH + 4;
}

/* ═══ Zeichnen und Eingabe ═══ */

static void maus(int ctx, int art, int32_t mx, int32_t my) {
    struct wp_z* z = von_fenster(ctx);
    if (!lebt(z) || !z->nzl) return;
    int y = my - z->ay - 2 + z->zl[z->oben].y;
    int k = z->oben;
    if (my < z->ay) k = z->oben > 0 ? z->oben - 1 : 0;
    else while (k + 1 < z->nzl && y >= z->zl[k].y + z->zl[k].h) k++;
    int p = pos_bei_x(z, k, mx - z->ax - 4);
    if (art == 0 && !keyboard_shift_gehalten()) z->anker = p;
    z->cur = p; z->wunsch_x = -1; z->letzte_art = 0;
    if (art) z->zeige = 1;
    format_uebernehmen(z);
    wm_mark_dirty();
}

static void malen_text(struct wp_z* z, int aw, int ah) {
    struct canvas cv = { z->bild, aw, ah, 0, 0, aw, ah };
    for (long i = 0; i < (long)aw * ah; i++) z->bild[i] = 0x00FFFFFF;
    int sa, se; if (!markiert(z, &sa, &se)) sa = se = 0;
    int y0 = z->zl[z->oben].y - 2;
    int ck = zeile_von(z, z->cur);
    for (int k = z->oben; k < z->nzl && z->zl[k].y - y0 < ah; k++) {
        const struct wl* l = &z->zl[k];
        int yy = l->y - y0, x16 = (4 + l->x) * 16;
        if ((z->d.ab[l->abs] & WPD_PUNKT) && (k == 0 || z->zl[k - 1].abs != l->abs)) {
            int bx = 4 + l->x - 16, by = yy + l->h / 2 - 3;
            for (int j = 0; j < 6; j++) for (int i = 0; i < 6; i++) if (!((i == 0 || i == 5) && (j == 0 || j == 5))) cv_misch(&cv, bx + i, by + j, 0, 255);
        }
        for (int i = l->s; i < l->e; i++) {
            unsigned char c = (unsigned char)z->d.t[i];
            int w16 = adv(c, z->d.pt[i], z->d.at[i]), x = x16 / 16, b = (x16 + w16) / 16 - x;
            int mk = i >= sa && i < se;
            uint32_t fg = mk ? 0x00FFFFFF : 0x00000000;
            if (x < aw && b > 0) {
                if (mk) for (int j = 0; j < l->h; j++) for (int q = 0; q < b; q++) cv_misch(&cv, x + q, yy + j, 0x00000080, 255);
                int px = px_von(z->d.pt[i]);
                if (c != ' ' && c != '\t' && c != 0xA0) {
                    char u[4]; int n = u8(c, u);
                    txt_zeichnen(&cv, x, yy + l->asc - txt_aufstieg_f(px, schrift(), 0), u, 0, n, px, schrift(),
                                 (z->d.at[i] & WPD_FETT) ? 1 : 0, (z->d.at[i] & WPD_KURSIV) ? 1 : 0, 0, 0, 1, fg);
                }
                if (z->d.at[i] & WPD_UNTER) {
                    int d = px / 16 + 1, uy = yy + l->asc + 2;
                    for (int j = 0; j < d; j++) for (int q = 0; q < b; q++) cv_misch(&cv, x + q, uy + j, fg, 255);
                }
            }
            x16 += w16;
        }
        if (l->e < z->d.len && z->d.t[l->e] == '\n' && l->e >= sa && l->e < se)      /* markierter Zeilenumbruch */
            for (int j = 0; j < l->h; j++) for (int q = 0; q < 6; q++) cv_misch(&cv, x16 / 16 + q, yy + j, 0x00000080, 255);
        if (k == ck && sa == se && (timer_get_ticks() / 50) % 2 == 0) {
            int cx = 4 + x_von(z, k, z->cur);
            if (cx > aw - 2) cx = aw - 2;
            for (int j = 0; j < l->h; j++) { cv_misch(&cv, cx, yy + j, 0, 255); cv_misch(&cv, cx + 1, yy + j, 0, 255); }
        }
    }
}

static void wp_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    struct wp_z* z = von_fenster(id);
    if (!lebt(z)) return;
    if (z->cur > z->d.len) z->cur = z->d.len;
    if (z->anker > z->d.len) z->anker = z->d.len;
    fb_fill_rect(x, y, w, h, WG_HINTERGRUND);
    struct knopf k[LEISTE_N]; int nk;
    int lh = leiste_bauen(z, (int)w, k, &nk);
    for (int i = 0; i < nk; i++) wg_knopf((int32_t)x + k[i].x, (int32_t)y + k[i].y, (uint32_t)k[i].w, LEISTE_KH, k[i].text, k[i].an, k[i].aktiv);
    if ((int)h <= lh + 8 || w < WG_ROLLBALKEN_B + 40) return;
    int aw = (int)w - WG_ROLLBALKEN_B, ah = (int)h - lh;
    z->ax = (int32_t)x; z->ay = (int32_t)y + lh; z->aw = (uint32_t)aw; z->ah = (uint32_t)ah;
    umbrechen(z, aw - 8);
    if (!z->nzl) return;
    int mo = oben_max(z, ah - 4);
    if (z->zeige) {                                     /* Schreibmarke sichtbar halten */
        int ck = zeile_von(z, z->cur);
        if (ck < z->oben) z->oben = ck;
        else {
            if (z->oben >= z->nzl) z->oben = z->nzl - 1;
            while (z->oben < ck && z->zl[ck].y + z->zl[ck].h - z->zl[z->oben].y > ah - 4) z->oben++;
        }
        z->zeige = 0;
    }
    if (z->oben > mo) z->oben = mo;
    if (z->oben < 0) z->oben = 0;
    z->rows = z->nzl - mo;
    if ((long)aw * ah > z->bild_n) {
        if (z->bild) kfree(z->bild);
        z->bild_n = (long)aw * ah;
        z->bild = (uint32_t*)kmalloc((size_t)z->bild_n * 4);
        if (!z->bild) z->bild_n = 0;
    }
    wg_zeiger_bereich((int32_t)x, z->ay, aw, ah, CURSOR_TEXT);
    wg_maus_flaeche((int32_t)x, z->ay, aw, ah, maus, id);
    if (z->bild) { malen_text(z, aw, ah); fb_blit_rgb((int32_t)x, z->ay, z->bild, (uint32_t)aw, (uint32_t)ah); }
    else wg_text((int32_t)x + 8, z->ay + 8, "Zu wenig Arbeitsspeicher fuer die Anzeige.", 0);
    wg_rollbalken_zeichnen((int32_t)x + aw, z->ay, (uint32_t)ah, z->nzl, z->rows, z->oben);
}

static void bewegt(struct wp_z* z, int neu, int umsch) {
    if (neu < 0) neu = 0;
    if (neu > z->d.len) neu = z->d.len;
    z->cur = neu;
    if (!umsch) z->anker = neu;
    z->zeige = 1; z->letzte_art = 0;
    format_uebernehmen(z);
}
static int wortzeichen(char c) { return c != ' ' && c != '\t' && c != '\n'; }

static void taste(struct wp_z* z, int c) {
    int strg = keyboard_ctrl_gehalten(), umsch = keyboard_shift_gehalten();
    if (strg && (c | 32) >= 'a' && (c | 32) <= 'z') {
        int b = 0;
        switch (c | 32) {
            case 'n': b = B_NEU; break;        case 'o': b = B_OEFFNEN; break;   case 's': b = B_SPEICHERN; break;
            case 'p': b = B_DRUCKEN; break;    case 'z': b = B_ZURUECK; break;   case 'x': b = B_AUSSCHNEIDEN; break;
            case 'c': b = B_KOPIEREN; break;   case 'v': b = B_EINFUEGEN; break; case 'a': b = B_ALLES; break;
            case 'f': b = B_FETT; break;       case 'k': b = B_KURSIV; break;    case 'u': b = B_UNTER; break;
            case 'h': b = B_SUCHEN; break;
        }
        if (b) wp_befehl(z, b);
        return;
    }
    if (c == KEY_CODE_F1 + 2) { wp_befehl(z, B_WEITER); return; }
    int a, e, hat = markiert(z, &a, &e);
    if (c == KEY_CODE_LINKS || c == KEY_CODE_RECHTS) {
        int n = z->cur, links = c == KEY_CODE_LINKS;
        if (hat && !umsch) n = links ? a : e;
        else if (links) { if (n > 0) n--; if (strg) { while (n > 0 && !wortzeichen(z->d.t[n])) n--; while (n > 0 && wortzeichen(z->d.t[n - 1])) n--; } }
        else if (n < z->d.len) { n++; if (strg) { while (n < z->d.len && wortzeichen(z->d.t[n - 1])) n++; while (n < z->d.len && !wortzeichen(z->d.t[n])) n++; } }
        bewegt(z, n, umsch); z->wunsch_x = -1;
    } else if (c == KEY_CODE_HOCH || c == KEY_CODE_RUNTER || c == 0x0B || c == 0x0C || c == KEY_CODE_POS1 || c == KEY_CODE_ENDE) {
        if (z->zl) { z->neu = z->neu || 0; umbrechen(z, (int)z->aw - 8); }
        if (!z->nzl) return;
        int k = zeile_von(z, z->cur);
        if (c == KEY_CODE_POS1) { bewegt(z, strg ? 0 : z->zl[k].s, umsch); z->wunsch_x = -1; }
        else if (c == KEY_CODE_ENDE) {
            int n = z->zl[k].e; if (!absatzende(z, k) && n > z->zl[k].s) n--;
            bewegt(z, strg ? z->d.len : n, umsch); z->wunsch_x = -1;
        } else {
            if (z->wunsch_x < 0) z->wunsch_x = x_von(z, k, z->cur);
            int sp = (c == 0x0B || c == 0x0C) ? (z->rows > 1 ? z->rows - 1 : 1) : 1;
            int nk = k + ((c == KEY_CODE_HOCH || c == 0x0B) ? -sp : sp);
            if (nk < 0) nk = 0;
            if (nk >= z->nzl) nk = z->nzl - 1;
            if (nk != k) bewegt(z, pos_bei_x(z, nk, z->wunsch_x), umsch);
        }
    } else if (c == KEY_CODE_ENTF) loeschen(z, 0);
    else if (c == '\b') loeschen(z, 1);
    else {
        if (c == '\r') c = '\n';
        if ((c < 32 && c != '\n' && c != '\t') || c == 127 || (c > 128 && c < 160)) return;
        tippen(z, (char)c);
    }
    wm_mark_dirty();
}

static void wp_event(int id, int type, int p1, int p2) {
    struct wp_z* z = von_fenster(id);
    if (!lebt(z)) return;
    if (type == WM_EVENT_KEY) { taste(z, p1 & 255); return; }
    if (type == WM_EVENT_CLOSE) { ungespeichert(z, P_SCHLIESSEN); return; }
    if (type == WM_EVENT_SCROLL) { z->oben += p1 * 3; if (z->oben < 0) z->oben = 0; wm_mark_dirty(); return; }
    int32_t ox, oy, cx, cy; uint32_t cw, ch;
    wm_client_offset(id, &ox, &oy); wm_get_client_rect(id, &cx, &cy, &cw, &ch);
    int rx = p1 - ox, ry = p2 - oy, ly = (int)ch - (int)z->ah;
    if (type == WM_EVENT_MOVE) {
        if (z->sb_zieh) {
            if (mouse_button_held(MOUSE_LEFT)) { z->oben = wg_rollbalken_ziehen(ly, z->ah, z->nzl, z->rows, z->sb_zieh - 1, ry); wm_mark_dirty(); }
            else z->sb_zieh = 0;
        }
        return;
    }
    if (type != WM_EVENT_CLICK) return;
    int pos = z->oben, zv;
    if (wg_rollbalken_klick((int32_t)z->aw, ly, z->ah, z->nzl, z->rows, 1, &pos, &zv, rx, ry)) {
        z->oben = pos; z->sb_zieh = zv >= 0 ? zv + 1 : 0; wm_mark_dirty(); return;
    }
    struct knopf k[LEISTE_N]; int nk;
    leiste_bauen(z, (int)cw, k, &nk);
    for (int i = 0; i < nk; i++)
        if (k[i].aktiv && wg_knopf_getroffen(k[i].x, k[i].y, (uint32_t)k[i].w, LEISTE_KH, rx, ry)) { wp_befehl(z, k[i].b); return; }
}

static struct wm_menubar menue = {
    .menu_count = 4,
    .menus = {
        { .title = "Datei", .item_count = 8, .items = {
            { "Neu", B_NEU, 1, 0 }, { "Oeffnen...", B_OEFFNEN, 1, 0 }, { "Speichern", B_SPEICHERN, 1, 0 },
            { "Speichern unter...", B_SPEICHERN_UNTER, 1, 0 }, { "-", 0, 0, 0 }, { "Drucken", B_DRUCKEN, 1, 0 },
            { "-", 0, 0, 0 }, { "Beenden", B_BEENDEN, 1, 0 } } },
        { .title = "Bearbeiten", .item_count = 9, .items = {
            { "Rueckgaengig", B_ZURUECK, 1, 0 }, { "-", 0, 0, 0 }, { "Ausschneiden", B_AUSSCHNEIDEN, 1, 0 },
            { "Kopieren", B_KOPIEREN, 1, 0 }, { "Einfuegen", B_EINFUEGEN, 1, 0 }, { "Alles markieren", B_ALLES, 1, 0 },
            { "-", 0, 0, 0 }, { "Suchen und Ersetzen...", B_SUCHEN, 1, 0 }, { "Weitersuchen", B_WEITER, 1, 0 } } },
        { .title = "Format", .item_count = 10, .items = {
            { "Fett", B_FETT, 1, 0 }, { "Kursiv", B_KURSIV, 1, 0 }, { "Unterstrichen", B_UNTER, 1, 0 }, { "-", 0, 0, 0 },
            { "Linksbuendig", B_LINKS, 1, 0 }, { "Zentriert", B_MITTE, 1, 0 }, { "Rechtsbuendig", B_RECHTS, 1, 0 }, { "Aufzaehlung", B_PUNKTE, 1, 0 },
            { "-", 0, 0, 0 }, { "Schriftgroesse...", B_PT_EINGABE, 1, 0 } } },
        { .title = "?", .item_count = 1, .items = { { "Ueber WordPad", B_UEBER, 1, 0 } } }
    }
};
static void menue_klick(int win, int id) {
    struct wp_z* z = von_fenster(win);
    if (lebt(z)) wp_befehl(z, id);
}

static struct wp_z* neues_fenster(void) {
    struct wp_z* z = 0;
    for (int i = 0; i < WP_FENSTER_MAX && !z; i++) if (slots[i].win < 0) z = &slots[i];
    if (!z) { hinweis("Es sind schon 4 Fenster offen", "(mehr gibt es nicht).", 0); return 0; }
    if (!z->d.t && wpd_neu(&z->d) != 0) { hinweis("Zu wenig Arbeitsspeicher", "fuer ein neues Dokument.", 0); return 0; }
    txt_systemschriften_laden();
    zuruecksetzen(z);
    z->pend = P_NICHTS; z->nzl = 0; z->zeige = 0;
    int v = (int)(z - slots) * 28;
    int id = wm_create_window("WordPad", 60 + v, 30 + v, WP_W, WP_H, 0);
    z->win = id;
    if (id < 0) return 0;
    titel(z);
    wm_cursortasten(id);
    wm_set_menubar(id, &menue, menue_klick);
    wm_set_paint_callback(id, wp_paint);
    wm_set_event_callback(id, wp_event);
    wm_redraw_all();
    return z;
}

void programm_wordpad_open(void) { neues_fenster(); }

/* Aus dem Explorer (.WPD, .RTF) und "Oeffnen mit": schon offene Datei nur nach vorn holen */
void programm_wordpad_open_pfad(const char* pfad) {
    for (int i = 0; i < WP_FENSTER_MAX; i++)
        if (slots[i].win >= 0 && strcmp(slots[i].pfad, pfad) == 0) { wm_focus_window(slots[i].win); return; }
    struct wp_z* z = neues_fenster();
    if (z) laden(z, pfad);
}
