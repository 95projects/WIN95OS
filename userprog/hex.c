/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * hex.c — Hex-Editor fuer Win95OS.
 *
 * Dateien bis 1 GB, soweit der Arbeitsspeicher reicht (Puffer per sys_alloc, waechst). Zwei Spalten: Hex und Text; Tab
 * wechselt die aktive Spalte. Einfuegen/Ueberschreiben (Einfg), Loeschen (Entf,
 * Rueck), Auswahl (Shift+Pfeile oder Maus ziehen), Kopieren/Einfuegen,
 * Rueckgaengig, Suchen (Text oder Hex), Gehe zu Adresse, Dateninspektor.
 *
 * Tasten:
 *   Pfeile, Bild hoch/runter, Pos1/Ende   bewegen (Strg+Pos1/Ende = Dateianfang/-ende)
 *   Tab             Hex <-> Text-Spalte      Einfg   Einfuegen <-> Ueberschreiben
 *   0-9 A-F / Zeichen  schreiben             Entf / Rueck   Byte(s) loeschen
 *   Shift+Pfeile    Auswahl                  Strg+A   alles auswaehlen
 *   Strg+C / X / V  Kopieren / Ausschneiden / Einfuegen
 *   Strg+Z          Rueckgaengig             Strg+O / S / W   Oeffnen / Speichern / Speichern unter
 *   Strg+N          Neue (leere) Datei       Strg+G   Gehe zu (hex)
 *   Strg+F          Suchen (Tab: Text/Hex)   Strg+R   Weitersuchen
 *
 * Jede Taste gibt es auch als Knopf in der Werkzeugleiste oben (userlib/leiste.h) —
 * ein Knopf ruft dieselbe taste()-Funktion auf wie die Tastatur.
 */
#include "w95lib.h"
#include "w95math.h"
#include "dateidialog.h"
#include "leiste.h"

#define KLIENT_B 640
#define LH LK_H(2)              /* Werkzeugleiste: 2 Zeilen */
#define KLIENT_H (460 + LH)

#define START_CAP (16u * 1024u * 1024u)     /* erster Puffer; waechst bei groesseren Dateien */
#define MAXDATEI (1024u * 1024u * 1024u)    /* die Datei liegt ganz im Arbeitsspeicher */
#define LUFT 4096u
#define KLIPP_MAX (1024u * 1024u)
#define ZEILEN 20
#define KOPF_Y (4 + LH)
#define ROW_Y0 (24 + LH)
#define ROW_H 16
#define X_ADR 8
#define X_HEX 88
#define X_TXT 496
#define INSP_Y (349 + LH)
#define STAT_Y (418 + LH)

static int win;
static uint8_t* buf;          /* Dateipuffer (cap + etwas Luft), letzte Zuteilung: kann hinten wachsen */
static uint32_t cap;
static uint8_t* klipp;
static uint32_t klipp_len;
static uint32_t len;
static uint32_t cur;
static int nib;               /* 1 = hohes Halbbyte schon geschrieben */
static int pane;              /* 0 Hex, 1 Text */
static int einfuegen;         /* 1 = Einfuegemodus */
static int64_t sel_a = -1;    /* Anker der Auswahl, -1 = keine */
static uint32_t oben;         /* erste sichtbare Zeile */
static int geaendert;
static int abgeschnitten;     /* Datei nicht vollstaendig gelesen: Speichern gesperrt */
static char pfad[260];
static char meldung[80];
static int dirty = 1;
static int schliessen_warnung;

/* Suche */
static char such_text[64];
static uint8_t such_bytes[32];
static int such_n;
static int such_hex;
static int such_treffer = -1;     /* Anfang des letzten Treffers */
static int prompt;                /* 0 aus, 1 gehe zu, 2 suchen */
static int hat_auswahl(void);
static char prompt_text[64];

/* ───────────── Rueckgaengig ───────────── */
struct undo { uint32_t pos; uint8_t alt, neu, art; uint16_t gruppe; };   /* art 0 setzen, 1 einfuegen, 2 loeschen */
#define UNDO_MAX 8192
static struct undo ulog[UNDO_MAX];
static int un_n;
static uint16_t gruppe;
static void neue_gruppe(void) { gruppe++; }

static void un_push(uint32_t pos, uint8_t alt, uint8_t neu, uint8_t art) {
    if (un_n == UNDO_MAX) {
        for (int i = 0; i < UNDO_MAX / 2; i++) ulog[i] = ulog[i + UNDO_MAX / 2];
        un_n = UNDO_MAX / 2;
    }
    ulog[un_n].pos = pos; ulog[un_n].alt = alt; ulog[un_n].neu = neu; ulog[un_n].art = art; ulog[un_n].gruppe = gruppe;
    un_n++;
}

/* Puffer auf mindestens "noetig" Bytes bringen. sys_alloc haengt hinten an den bisherigen Speicher an. */
static int platz_fuer(uint32_t noetig) {
    if (noetig <= cap) return 1;
    if (noetig > MAXDATEI) return 0;
    uint32_t dazu = (noetig - cap + 0x3FFFFFu) & ~0x3FFFFFu;      /* in Schritten von 4 MB */
    uint8_t* p = (uint8_t*)sys_alloc(dazu / 4096);
    if (p != buf + cap + LUFT) return 0;
    cap += dazu;
    return 1;
}

static void bytes_einfuegen(uint32_t pos, uint8_t v) {
    uint32_t i = len;
    while (i >= pos + 8) { uint64_t w; __builtin_memcpy(&w, buf + i - 8, 8); __builtin_memcpy(buf + i - 7, &w, 8); i -= 8; }
    while (i > pos) { buf[i] = buf[i - 1]; i--; }
    buf[pos] = v; len++;
}
static void byte_entfernen(uint32_t pos) {
    uint32_t i = pos;
    while (i + 9 <= len) { uint64_t w; __builtin_memcpy(&w, buf + i + 1, 8); __builtin_memcpy(buf + i, &w, 8); i += 8; }
    while (i + 1 < len) { buf[i] = buf[i + 1]; i++; }
    len--;
}

static int platz(void) { return platz_fuer(len + 1); }

static void op_setzen(uint32_t pos, uint8_t v) { such_treffer = -1; un_push(pos, buf[pos], v, 0); buf[pos] = v; geaendert = 1; }
static void op_einfuegen(uint32_t pos, uint8_t v) { such_treffer = -1; un_push(pos, 0, v, 1); bytes_einfuegen(pos, v); geaendert = 1; }
static void op_loeschen(uint32_t pos) { such_treffer = -1; un_push(pos, buf[pos], 0, 2); byte_entfernen(pos); geaendert = 1; }

static void rueckgaengig(void) {
    such_treffer = -1;
    if (un_n == 0) { w95_strcpy(meldung, "Nichts zum Rueckgaengigmachen."); return; }
    uint16_t g = ulog[un_n - 1].gruppe;
    while (un_n > 0 && ulog[un_n - 1].gruppe == g) {
        struct undo* u = &ulog[--un_n];
        if (u->art == 0) buf[u->pos] = u->alt;
        else if (u->art == 1) byte_entfernen(u->pos);
        else bytes_einfuegen(u->pos, u->alt);
        cur = u->pos;
    }
    if (cur > len) cur = len;
    nib = 0; sel_a = -1; geaendert = 1;
}

/* ───────────── Auswahl ───────────── */
static int hat_auswahl(void) { return sel_a >= 0 && (uint32_t)sel_a != cur; }
static void auswahl_bereich(uint32_t* a, uint32_t* b) {   /* [a, b) */
    uint32_t x = (uint32_t)sel_a, y = cur;
    if (sel_a < 0) { *a = cur; *b = cur; return; }
    if (x <= y) { *a = x; *b = y + 1; } else { *a = y; *b = x + 1; }
    if (*b > len) *b = len;
    if (*a > len) *a = len;
}

/* ───────────── Hilfsfunktionen ───────────── */
static char hexz(int v) { return (char)(v < 10 ? '0' + v : 'A' + v - 10); }
static int hexwert(int c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}
static int u64_text(char* b, uint64_t v) {
    char t[24]; int l = 0, p = 0;
    if (v == 0) t[l++] = '0';
    while (v) { t[l++] = (char)('0' + v % 10); v /= 10; }
    while (l) b[p++] = t[--l];
    b[p] = 0; return p;
}
static int i64_text(char* b, int64_t v) {
    if (v < 0) { b[0] = '-'; return 1 + u64_text(b + 1, (uint64_t)0 - (uint64_t)v); }
    return u64_text(b, (uint64_t)v);
}
static void anhaengen(char* d, const char* s) { int n = 0; while (d[n]) n++; int i = 0; while (s[i] && n < 120) d[n++] = s[i++]; d[n] = 0; }
static uint64_t lies_le(uint32_t pos, int n) { uint64_t v = 0; for (int i = n - 1; i >= 0; i--) v = (v << 8) | buf[pos + (uint32_t)i]; return v; }

static void text_msg(const char* t) { w95_strcpy(meldung, t); dirty = 1; }

/* ───────────── Datei laden / speichern ───────────── */
static void neu_datei(void) {
    len = 0; cur = 0; oben = 0; nib = 0; sel_a = -1; geaendert = 0; un_n = 0; abgeschnitten = 0;
    pfad[0] = 0; such_treffer = -1;
}

static int datei_laden(const char* p) {
    int fd = file_open(p);
    if (fd < 0) { text_msg("Datei konnte nicht geoeffnet werden."); return 0; }
    /* ganz oder gar nicht: eine halb geladene Datei wuerde beim Speichern den Rest verlieren */
    int64_t groesse = file_groesse64(fd);
    if (groesse < 0) { file_close(fd); text_msg("Datei konnte nicht gelesen werden."); return 0; }
    if (groesse > (int64_t)MAXDATEI) { file_close(fd); text_msg("Datei ist groesser als 1 GB - nicht geoeffnet."); return 0; }
    if (!platz_fuer((uint32_t)groesse)) { file_close(fd); text_msg("Nicht genug Arbeitsspeicher fuer diese Datei."); return 0; }
    uint32_t n = 0;
    while (n < (uint32_t)groesse) {
        uint32_t chunk = (uint32_t)groesse - n > 65536 ? 65536 : (uint32_t)groesse - n;
        int r = file_read(fd, buf + n, chunk);
        if (r <= 0) break;
        n += (uint32_t)r;
    }
    file_close(fd);
    int trunc = n < (uint32_t)groesse;
    len = n; cur = 0; oben = 0; nib = 0; sel_a = -1; geaendert = 0; un_n = 0; abgeschnitten = trunc; such_treffer = -1;
    w95_strcpy(pfad, p);
    text_msg(trunc ? "Lesefehler: nicht vollstaendig geladen - Speichern gesperrt." : "Geladen.");
    return 1;
}

static int datei_speichern(const char* p) {
    if (abgeschnitten) { text_msg("Speichern gesperrt: Datei wurde nicht vollstaendig geladen."); return 0; }
    file_delete(p);
    if (file_create(p) != 0) { text_msg("Fehler beim Anlegen - Daten noch im Speicher!"); return 0; }
    int fd = file_open(p);
    if (fd < 0) { text_msg("Fehler beim Oeffnen - Daten noch im Speicher!"); return 0; }
    uint32_t n = 0;
    while (n < len) {
        uint32_t chunk = len - n > 65536 ? 65536 : len - n;
        int r = file_write(fd, buf + n, chunk);
        if (r <= 0) { file_close(fd); text_msg("Schreibfehler - Daten noch im Speicher!"); return 0; }
        n += (uint32_t)r;
    }
    file_close(fd);
    struct dir_eintrag st;
    if (file_stat(p, &st) != 0 || st.groesse != len) { text_msg("Warnung: Dateigroesse nach dem Speichern stimmt nicht."); return 0; }
    w95_strcpy(pfad, p);
    geaendert = 0;
    text_msg("Gespeichert.");
    return 1;
}

/* ───────────── Zeichnen ───────────── */
static const char* dateiname_kurz(void) {
    int n = (int)w95_strlen(pfad), p = n;
    while (p > 0 && pfad[p - 1] != '\\') p--;
    return pfad[0] ? pfad + p : "(unbenannt)";
}

static void byte_xy(uint32_t i, int sp, int* x, int* y) {
    uint32_t zeile = i / 16, s = i % 16;
    *y = ROW_Y0 + (int)(zeile - oben) * ROW_H;
    if (sp == 0) *x = X_HEX + (int)s * 24 + (s >= 8 ? 8 : 0);
    else *x = X_TXT + (int)s * 8;
}

static void byte_zeichnen(uint32_t i, int sp, uint32_t hg, uint32_t fg) {
    if (i >= len + 1) return;
    uint32_t z = i / 16;
    if (z < oben || z >= oben + ZEILEN) return;
    int x, y; byte_xy(i, sp, &x, &y);
    if (sp == 0) {
        char t[3];
        if (i < len) { t[0] = hexz(buf[i] >> 4); t[1] = hexz(buf[i] & 15); } else { t[0] = ' '; t[1] = ' '; }
        t[2] = 0;
        gfx_fill_rect(win, x - 1, y, 18, ROW_H, hg);
        gfx_draw_text(win, x, y, t, fg);
    } else {
        char t[2]; t[1] = 0;
        t[0] = i < len ? ((buf[i] >= 32 && buf[i] < 127) ? (char)buf[i] : '.') : ' ';
        gfx_fill_rect(win, x, y, 8, ROW_H, hg);
        gfx_draw_text(win, x, y, t, fg);
    }
}

static void inspektor(void) {
    gfx_fill_rect(win, 4, INSP_Y - 2, KLIENT_B - 8, 66, COLOR_GREY);
    gfx_draw_bevel(win, 4, INSP_Y - 2, KLIENT_B - 8, 66, 0);
    char z[128];
    if (cur >= len) { gfx_draw_text(win, 12, INSP_Y + 2, "Dateninspektor: (hinter dem Dateiende)", COLOR_DARK_GREY); return; }
    uint32_t r = len - cur;
    /* Zeile 1: 8 Bit */
    z[0] = 0;
    anhaengen(z, "8 Bit:  u "); { char t[24]; u64_text(t, buf[cur]); anhaengen(z, t); }
    anhaengen(z, "   s "); { char t[24]; i64_text(t, (int8_t)buf[cur]); anhaengen(z, t); }
    anhaengen(z, "   bin ");
    { char t[10]; for (int i = 0; i < 8; i++) t[i] = (buf[cur] >> (7 - i)) & 1 ? '1' : '0'; t[8] = 0; anhaengen(z, t); }
    gfx_draw_text(win, 12, INSP_Y + 2, z, COLOR_BLACK);
    /* Zeile 2: 16 / 32 Bit */
    z[0] = 0;
    if (r >= 2) { anhaengen(z, "16 Bit: u "); char t[24]; u64_text(t, lies_le(cur, 2)); anhaengen(z, t); anhaengen(z, "  s "); i64_text(t, (int16_t)lies_le(cur, 2)); anhaengen(z, t); }
    if (r >= 4) { char t[24]; anhaengen(z, "   32 Bit: u "); u64_text(t, lies_le(cur, 4)); anhaengen(z, t); anhaengen(z, "  s "); i64_text(t, (int32_t)lies_le(cur, 4)); anhaengen(z, t); }
    gfx_draw_text(win, 12, INSP_Y + 18, z[0] ? z : "16/32 Bit: -", COLOR_BLACK);
    /* Zeile 3: 64 Bit, Gleitkomma */
    z[0] = 0;
    if (r >= 8) { char t[40]; anhaengen(z, "64 Bit: u "); u64_text(t, lies_le(cur, 8)); anhaengen(z, t); anhaengen(z, "  s "); i64_text(t, (int64_t)lies_le(cur, 8)); anhaengen(z, t); }
    gfx_draw_text(win, 12, INSP_Y + 34, z[0] ? z : "64 Bit: -", COLOR_BLACK);
    z[0] = 0;
    if (r >= 4) {
        uint32_t bits = (uint32_t)lies_le(cur, 4); float f; w95_memcpy(&f, &bits, 4);
        char t[40]; anhaengen(z, "float "); w_dtoa(t, (double)f, 6, 1); anhaengen(z, t);
    }
    if (r >= 8) {
        uint64_t bits = lies_le(cur, 8); double d; w95_memcpy(&d, &bits, 8);
        char t[40]; anhaengen(z, "   double "); w_dtoa(t, d, 8, 1); anhaengen(z, t);
    }
    gfx_draw_text(win, 12, INSP_Y + 48, z[0] ? z : "float/double: -", COLOR_BLACK);
}

static int k_einfg(void) { return einfuegen; }
static int k_ausw(void) { return hat_auswahl(); }
static int k_nur_ohne_prompt(void) { return !prompt; }
static int k_ohne_prompt_ausw(void) { return !prompt && hat_auswahl(); }
/* Jeder Knopf = eine Taste (siehe Tastenliste oben). Waehrend der Eingabe in der Statuszeile (Suchen /
 * Gehe zu) sind die Knoepfe aus; die Eingabe schliesst man mit Eingabe oder Esc. */
static const lk_t KNOEPFE[] = {
    { "Neu", 'n', MOD_STRG, 0, k_nur_ohne_prompt }, { "Oeffnen", 'o', MOD_STRG, 0, k_nur_ohne_prompt },
    { "Speichern", 's', MOD_STRG, 0, k_nur_ohne_prompt }, { "Unter...", 'w', MOD_STRG, 0, k_nur_ohne_prompt },
    LK_TRENNER,
    { "Zurueck", 'z', MOD_STRG, 0, k_nur_ohne_prompt },
    LK_TRENNER,
    { "Kopieren", 'c', MOD_STRG, 0, k_ohne_prompt_ausw }, { "Ausschn.", 'x', MOD_STRG, 0, k_ohne_prompt_ausw },
    { "Einfuegen", 'v', MOD_STRG, 0, k_nur_ohne_prompt }, { "Alles", 'a', MOD_STRG, 0, k_nur_ohne_prompt },
    { "Loeschen", KEY_ENTF, 0, 0, k_nur_ohne_prompt },
    LK_TRENNER,
    { "Suchen", 'f', MOD_STRG, 0, k_nur_ohne_prompt }, { "Weiter", 'r', MOD_STRG, 0, k_nur_ohne_prompt },
    { "Gehe zu", 'g', MOD_STRG, 0, k_nur_ohne_prompt },
    LK_TRENNER,
    { "Einfg", KEY_EINFG, 0, k_einfg, k_nur_ohne_prompt }, { "Hex/Text", '\t', 0, 0, k_nur_ohne_prompt },
    { "Anfang", KEY_POS1, MOD_STRG, 0, k_nur_ohne_prompt }, { "Ende", KEY_ENDE, MOD_STRG, 0, k_nur_ohne_prompt },
};
#define NK LK_N(KNOEPFE)

static void zeichnen(void) {
    gfx_fill_rect(win, 0, 0, KLIENT_B, KLIENT_H, COLOR_GREY);
    leiste_zeichnen(win, KNOEPFE, NK, KLIENT_B);
    /* Kopf */
    gfx_draw_text(win, X_ADR, KOPF_Y, "Adresse", COLOR_NAVY);
    for (int s = 0; s < 16; s++) {
        char t[3]; t[0] = hexz(s >> 4); t[1] = hexz(s & 15); t[2] = 0;
        gfx_draw_text(win, X_HEX + s * 24 + (s >= 8 ? 8 : 0), KOPF_Y, t, COLOR_NAVY);
    }
    gfx_draw_text(win, X_TXT, KOPF_Y, "Text", COLOR_NAVY);
    /* Flaeche */
    zeiger_bereich(4, ROW_Y0 - 2, KLIENT_B - 8 - 14, ZEILEN * ROW_H + 4, ZG_TEXT);
    gfx_fill_rect(win, 4, ROW_Y0 - 2, KLIENT_B - 8 - 14, ZEILEN * ROW_H + 4, COLOR_WHITE);
    gfx_draw_bevel(win, 4, ROW_Y0 - 2, KLIENT_B - 8 - 14, ZEILEN * ROW_H + 4, 0);
    uint32_t zeilen_gesamt = len / 16 + 1;
    uint32_t a = 0, b = 0;
    int sel = hat_auswahl();
    if (sel) auswahl_bereich(&a, &b);
    for (int zi = 0; zi < ZEILEN; zi++) {
        uint32_t z = oben + (uint32_t)zi;
        if (z >= zeilen_gesamt) break;
        uint32_t basis = z * 16;
        int y = ROW_Y0 + zi * ROW_H;
        char t[12];
        for (int i = 0; i < 8; i++) t[i] = hexz((int)((basis >> (28 - 4 * i)) & 15));
        t[8] = 0;
        gfx_draw_text(win, X_ADR, y, t, COLOR_DARK_GREY);
        for (int s = 0; s < 16; s++) {
            uint32_t i = basis + (uint32_t)s;
            if (i >= len) break;
            int in_sel = sel && i >= a && i < b;
            uint32_t fg = in_sel ? COLOR_WHITE : COLOR_BLACK;
            if (in_sel) { byte_zeichnen(i, 0, COLOR_NAVY, fg); byte_zeichnen(i, 1, COLOR_NAVY, fg); }
            else {
                int x; int yy; byte_xy(i, 0, &x, &yy);
                char h[3]; h[0] = hexz(buf[i] >> 4); h[1] = hexz(buf[i] & 15); h[2] = 0;
                int treffer = such_treffer >= 0 && (int64_t)i >= such_treffer && (int64_t)i < such_treffer + such_n;
                if (treffer) { byte_zeichnen(i, 0, rgb(255, 230, 120), COLOR_BLACK); byte_zeichnen(i, 1, rgb(255, 230, 120), COLOR_BLACK); }
                else {
                    gfx_draw_text(win, x, y, h, (s & 1) ? rgb(0, 0, 150) : COLOR_BLACK);
                    char c[2]; c[0] = (buf[i] >= 32 && buf[i] < 127) ? (char)buf[i] : '.'; c[1] = 0;
                    gfx_draw_text(win, X_TXT + s * 8, y, c, buf[i] >= 32 && buf[i] < 127 ? COLOR_BLACK : COLOR_DARK_GREY);
                }
            }
        }
    }
    /* Cursor: aktive Spalte voll, andere als Umriss */
    if (cur / 16 >= oben && cur / 16 < oben + ZEILEN) {
        int x, y;
        for (int sp = 0; sp < 2; sp++) {
            byte_xy(cur, sp, &x, &y);
            if (sp == pane) {
                byte_zeichnen(cur, sp, rgb(255, 128, 0), COLOR_BLACK);
                if (sp == 0 && cur < len && nib) {   /* hohes Halbbyte steht schon */
                    gfx_draw_rect(win, x + 8, y, 9, ROW_H, COLOR_RED);
                } else if (sp == 0) {
                    gfx_draw_rect(win, x - 1, y, 10, ROW_H, COLOR_RED);
                }
            } else {
                int w = sp == 0 ? 18 : 8;
                gfx_draw_rect(win, sp == 0 ? x - 1 : x, y, w, ROW_H, rgb(255, 128, 0));
            }
        }
    }
    /* Bildlaufleiste */
    {
        int sx = KLIENT_B - 18, sy = ROW_Y0 - 2, sh = ZEILEN * ROW_H + 4;
        gfx_fill_rect(win, sx, sy, 14, sh, COLOR_LIGHT_GREY);
        gfx_draw_bevel(win, sx, sy, 14, sh, 0);
        int kh = sh - 4;
        if (zeilen_gesamt > ZEILEN) {
            kh = (int)((uint64_t)(sh - 4) * ZEILEN / zeilen_gesamt); if (kh < 12) kh = 12;
            int ky = sy + 2 + (int)((uint64_t)(sh - 4 - kh) * oben / (zeilen_gesamt - ZEILEN));
            gfx_fill_rect(win, sx + 2, ky, 10, kh, COLOR_GREY);
            gfx_draw_bevel(win, sx + 2, ky, 10, kh, 1);
        } else {
            gfx_fill_rect(win, sx + 2, sy + 2, 10, kh, COLOR_GREY);
        }
    }
    inspektor();
    /* Statuszeile */
    gfx_fill_rect(win, 0, STAT_Y - 2, KLIENT_B, KLIENT_H - STAT_Y + 2, COLOR_GREY);
    if (prompt) {
        char z[120]; z[0] = 0;
        anhaengen(z, prompt == 1 ? "Gehe zu (hex): " : (such_hex ? "Suche HEX: " : "Suche Text: "));
        anhaengen(z, prompt_text); anhaengen(z, "_");
        gfx_draw_text(win, 8, STAT_Y, z, COLOR_BLACK);
        if (prompt == 2) gfx_draw_text(win, KLIENT_B - 150, STAT_Y, "Tab: Text/Hex  Esc", COLOR_DARK_GREY);
    } else {
        char z[128]; z[0] = 0; char t[24];
        anhaengen(z, dateiname_kurz()); if (geaendert) anhaengen(z, " *");
        anhaengen(z, "  |  ");
        u64_text(t, len); anhaengen(z, t); anhaengen(z, " Byte  |  Pos ");
        for (int i = 0; i < 8; i++) t[i] = hexz((int)((cur >> (28 - 4 * i)) & 15));
        t[8] = 0; anhaengen(z, t);
        anhaengen(z, einfuegen ? "  EINFG" : "  UEBER"); anhaengen(z, pane ? "  TEXT" : "  HEX");
        if (hat_auswahl()) { uint32_t x, y; auswahl_bereich(&x, &y); anhaengen(z, "  Auswahl "); u64_text(t, y - x); anhaengen(z, t); }
        gfx_draw_text(win, 8, STAT_Y, z, COLOR_BLACK);
    }
    if (meldung[0] && !prompt) {
        gfx_draw_text(win, 8, STAT_Y + 18, meldung, rgb(160, 0, 0));
    }
}

/* ───────────── Bewegen ───────────── */
static void sichtbar(void) {
    uint32_t z = cur / 16;
    if (z < oben) oben = z;
    if (z >= oben + ZEILEN) oben = z - ZEILEN + 1;
}

static void bewegen(int64_t ziel, int mit_shift) {
    if (ziel < 0) ziel = 0;
    if (ziel > (int64_t)len) ziel = len;
    if (mit_shift) { if (sel_a < 0) sel_a = cur; }
    else sel_a = -1;
    cur = (uint32_t)ziel; nib = 0;
    sichtbar();
}

/* ───────────── Suchen ───────────── */
static int such_vorbereiten(void) {
    such_n = 0;
    if (such_hex) {
        int hi = -1;
        for (int i = 0; such_text[i]; i++) {
            int v = hexwert(such_text[i]);
            if (v < 0) { if (such_text[i] == ' ') continue; return 0; }
            if (hi < 0) hi = v; else { if (such_n < 32) such_bytes[such_n++] = (uint8_t)(hi * 16 + v); hi = -1; }
        }
        if (hi >= 0) return 0;
    } else {
        for (int i = 0; such_text[i] && such_n < 32; i++) such_bytes[such_n++] = (uint8_t)such_text[i];
    }
    return such_n > 0;
}

static void weitersuchen(void) {
    if (such_n <= 0) { text_msg("Erst mit Suchen (Strg+F) einen Suchbegriff eingeben."); return; }
    uint32_t start = such_treffer >= 0 ? (uint32_t)such_treffer + 1 : cur;
    if (such_treffer < 0 && start < len) start = cur;   /* erster Lauf: ab Cursor */
    for (int durchlauf = 0; durchlauf < 2; durchlauf++) {
        uint32_t von = durchlauf == 0 ? start : 0;
        uint32_t bis = durchlauf == 0 ? len : (start < len ? start + (uint32_t)such_n : len);
        if (bis > len) bis = len;
        for (uint32_t i = von; i + (uint32_t)such_n <= bis; i++) {
            int ok = 1;
            for (int k = 0; k < such_n; k++) if (buf[i + (uint32_t)k] != such_bytes[k]) { ok = 0; break; }
            if (ok) {
                such_treffer = (int)i; sel_a = -1; cur = i; nib = 0; sichtbar();
                text_msg(durchlauf ? "Treffer (vom Anfang weitergesucht)." : "Treffer.");
                return;
            }
        }
    }
    such_treffer = -1;
    text_msg("Nicht gefunden.");
}

/* ───────────── Bearbeiten ───────────── */
static void auswahl_loeschen(void) {
    uint32_t a, b; auswahl_bereich(&a, &b);
    if (b <= a) return;
    neue_gruppe();
    if (b - a > UNDO_MAX / 2) { un_n = 0; }
    int merken = (b - a) <= UNDO_MAX / 2;
    for (uint32_t i = b; i > a; i--) {
        if (merken) un_push(i - 1, buf[i - 1], 0, 2);
        byte_entfernen(i - 1);
    }
    geaendert = 1;
    cur = a; sel_a = -1; nib = 0;
    if (!merken) text_msg("Geloescht (Rueckgaengig bei so grosser Auswahl nicht moeglich).");
}

/* Systemweite Zwischenablage: die Bytes als Hex-Text ("41 42 43"), bis 16 KB Bytes */
static char hex_zw[65537], hex_zw_gemerkt[65537];
static void hex_spiegeln(void) {
    static const char* hz = "0123456789ABCDEF";
    uint32_t n = klipp_len < 21000 ? klipp_len : 21000, p = 0;
    for (uint32_t i = 0; i < n; i++) { if (i) hex_zw_gemerkt[p++] = ' '; hex_zw_gemerkt[p++] = hz[klipp[i] >> 4]; hex_zw_gemerkt[p++] = hz[klipp[i] & 15]; }
    hex_zw_gemerkt[p] = 0;
    zwischenablage_text_setzen(hex_zw_gemerkt);
}
/* Fremder Text aus der Ablage: nur Hex-Ziffern und Leerraum -> Bytes, sonst die Zeichen selbst als Bytes */
static void hex_zw_holen(void) {
    int n = zwischenablage_text_lesen(hex_zw, 65536);
    if (n <= 0) return;
    hex_zw[n] = 0;
    for (int i = 0; ; i++) { if (hex_zw[i] != hex_zw_gemerkt[i]) break; if (!hex_zw[i]) return; }   /* eigener Spiegel: klipp gilt */
    int nur_hex = 1, ziff = 0;
    for (int i = 0; i < n; i++) { char c = hex_zw[i]; int h = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); if (h) ziff++; else if (c != ' ' && c != '\n' && c != '\r' && c != '\t') nur_hex = 0; }
    if (nur_hex && ziff >= 2 && (ziff % 2) == 0) {
        uint32_t m = 0; int hi = -1;
        for (int i = 0; i < n; i++) {
            char c = hex_zw[i]; int v = (c >= '0' && c <= '9') ? c - '0' : (c >= 'a' && c <= 'f') ? c - 'a' + 10 : (c >= 'A' && c <= 'F') ? c - 'A' + 10 : -1;
            if (v < 0) continue;
            if (hi < 0) hi = v; else { if (m < KLIPP_MAX) klipp[m++] = (uint8_t)(hi * 16 + v); hi = -1; }
        }
        klipp_len = m;
    } else {
        uint32_t m = 0;
        for (int i = 0; i < n; i++) if (hex_zw[i] != '\r') klipp[m++] = (uint8_t)hex_zw[i];
        klipp_len = m;
    }
}

static void kopieren(void) {
    uint32_t a, b; auswahl_bereich(&a, &b);
    if (b <= a) { text_msg("Keine Auswahl."); return; }
    if (b - a > KLIPP_MAX) { text_msg("Auswahl groesser als 1 MB."); return; }
    w95_memcpy(klipp, buf + a, b - a); klipp_len = b - a;
    hex_spiegeln();
    text_msg("Kopiert.");
}

static void einfuegen_aus_klipp(void) {
    hex_zw_holen();
    if (klipp_len == 0) { text_msg("Zwischenablage leer."); return; }
    neue_gruppe();
    if (hat_auswahl()) auswahl_loeschen();
    uint32_t n = klipp_len;
    if (einfuegen || cur >= len) {
        if (!platz_fuer(len + n)) { text_msg("Zu gross fuer den Arbeitsspeicher."); return; }
        for (uint32_t i = 0; i < n; i++) op_einfuegen(cur + i, klipp[i]);
    } else {
        uint32_t ueber = len - cur < n ? len - cur : n;
        for (uint32_t i = 0; i < ueber; i++) op_setzen(cur + i, klipp[i]);
        for (uint32_t i = ueber; i < n; i++) { if (!platz()) break; op_einfuegen(cur + i, klipp[i]); }
    }
    cur += n; nib = 0; sel_a = -1; sichtbar();
    text_msg("Eingefuegt.");
}

static void byte_schreiben_ascii(uint8_t c) {
    neue_gruppe();
    if (hat_auswahl()) auswahl_loeschen();
    if (cur >= len || einfuegen) { if (!platz()) { text_msg("Kein Speicher mehr zum Einfuegen."); return; } op_einfuegen(cur, c); }
    else op_setzen(cur, c);
    cur++; nib = 0; sel_a = -1; sichtbar();
}

static void nibble_schreiben(int v) {
    if (nib == 0) {
        neue_gruppe();
        if (hat_auswahl()) auswahl_loeschen();
        if (cur >= len || einfuegen) { if (!platz()) { text_msg("Kein Speicher mehr zum Einfuegen."); return; } op_einfuegen(cur, (uint8_t)(v << 4)); }
        else op_setzen(cur, (uint8_t)((buf[cur] & 0x0F) | (v << 4)));
        nib = 1; sel_a = -1;
    } else {
        op_setzen(cur, (uint8_t)((buf[cur] & 0xF0) | v));
        nib = 0; cur++; sichtbar();
    }
}

/* ───────────── Prompt (Gehe zu / Suchen) ───────────── */
static void prompt_ok(void) {
    if (prompt == 1) {
        uint32_t v = 0; int n = 0; int rel = 0;
        const char* p = prompt_text;
        if (*p == '+') { rel = 1; p++; }
        for (; *p; p++) { int h = hexwert(*p); if (h < 0) { n = 0; break; } v = (v << 4) | (uint32_t)h; n++; }
        if (n == 0) { text_msg("Ungueltige Adresse."); }
        else { int64_t z = rel ? (int64_t)cur + v : (int64_t)v; bewegen(z, 0); text_msg(z > (int64_t)len ? "Hinter das Dateiende - ans Ende gesetzt." : "Gesprungen."); }
    } else if (prompt == 2) {
        w95_strcpy(such_text, prompt_text);
        if (!such_vorbereiten()) { text_msg(such_hex ? "Ungueltige Hex-Folge (Paare, z.B. 4D 5A)." : "Leerer Suchbegriff."); such_n = 0; }
        else { such_treffer = -1; weitersuchen(); }
    }
    prompt = 0;
}

static void prompt_taste(int c) {
    int n = (int)w95_strlen(prompt_text);
    if (c == 27) { prompt = 0; return; }
    if (c == '\n' || c == '\r') { prompt_ok(); return; }
    if (c == '\b') { if (n) prompt_text[n - 1] = 0; return; }
    if (c == '\t' && prompt == 2) { such_hex = !such_hex; return; }
    if (c >= 32 && c < 127 && n < 60) { prompt_text[n] = (char)c; prompt_text[n + 1] = 0; }
}

static void prompt_starten(int art) {
    prompt = art; prompt_text[0] = 0;
    if (art == 2) w95_strcpy(prompt_text, such_text);
}

/* ───────────── Datei-Aktionen ───────────── */
static int bestaetigen_verwerfen(void) {
    if (!geaendert) return 1;
    if (schliessen_warnung) return 1;
    schliessen_warnung = 1;
    text_msg("Ungespeicherte Aenderungen! Dasselbe nochmal = verwerfen.");
    return 0;
}

static void aktion_oeffnen(void) {
    if (!bestaetigen_verwerfen()) return;
    schliessen_warnung = 0;
    char p[260]; w95_strcpy(p, pfad[0] ? pfad : "C:\\WIN95OS");
    int r = datei_dialog(win, KLIENT_B, KLIENT_H, 0, "Datei oeffnen", 0, p);
    if (r < 0) { win_destroy(win); sys_exit(); }
    if (r == 1) datei_laden(p);
    dirty = 1;
}

static void aktion_speichern_unter(void) {
    char p[260]; w95_strcpy(p, pfad[0] ? pfad : "C:\\WIN95OS");
    int r = datei_dialog(win, KLIENT_B, KLIENT_H, 1, "Speichern unter", 0, p);
    if (r < 0) { win_destroy(win); sys_exit(); }
    if (r == 1) datei_speichern(p);
    dirty = 1;
}

static void aktion_speichern(void) {
    if (!pfad[0]) aktion_speichern_unter();
    else datei_speichern(pfad);
}

/* ───────────── Tastatur ───────────── */
static void taste(int c, int mod) {
    int strg = (mod & MOD_STRG) != 0, shift = (mod & MOD_SHIFT) != 0;
    meldung[0] = 0;
    if (prompt) { prompt_taste(c); dirty = 1; return; }
    int lc = (c >= 'A' && c <= 'Z') ? c + 32 : c;
    dirty = 1;
    if (strg && lc >= 'a' && lc <= 'z') {
        switch (lc) {
            case 'o': aktion_oeffnen(); return;
            case 's': if (shift) aktion_speichern_unter(); else aktion_speichern(); return;
            case 'w': aktion_speichern_unter(); return;
            case 'n': if (bestaetigen_verwerfen()) { neu_datei(); schliessen_warnung = 0; text_msg("Neue Datei."); } return;
            case 'g': prompt_starten(1); return;
            case 'f': prompt_starten(2); return;
            case 'r': weitersuchen(); return;
            case 'z': rueckgaengig(); sichtbar(); return;
            case 'c': kopieren(); return;
            case 'x': kopieren(); if (hat_auswahl()) auswahl_loeschen(); sichtbar(); return;
            case 'v': einfuegen_aus_klipp(); return;
            case 'a': if (len) { sel_a = 0; cur = len - 1; nib = 0; sichtbar(); } return;
        }
        return;
    }
    schliessen_warnung = 0;
    switch (c) {
        case KEY_LINKS:  bewegen((int64_t)cur - 1, shift); return;
        case KEY_RECHTS: bewegen((int64_t)cur + 1, shift); return;
        case KEY_HOCH:   bewegen((int64_t)cur - 16, shift); return;
        case KEY_RUNTER: bewegen((int64_t)cur + 16, shift); return;
        case 0x0B:       bewegen((int64_t)cur - 16 * ZEILEN, shift); return;
        case 0x0C:       bewegen((int64_t)cur + 16 * ZEILEN, shift); return;
        case KEY_POS1:   bewegen(strg ? 0 : (int64_t)(cur / 16 * 16), shift); return;
        case KEY_ENDE:   bewegen(strg ? (int64_t)len : (int64_t)(cur / 16 * 16 + 15), shift); return;
        case '\t':       pane = !pane; nib = 0; return;
        case KEY_EINFG:  einfuegen = !einfuegen; nib = 0; return;
        case 27:         sel_a = -1; nib = 0; return;
        case KEY_ENTF:
            if (hat_auswahl()) auswahl_loeschen();
            else if (cur < len) { neue_gruppe(); op_loeschen(cur); nib = 0; }
            sichtbar(); return;
        case '\b':
            if (hat_auswahl()) auswahl_loeschen();
            else if (cur > 0) { neue_gruppe(); cur--; op_loeschen(cur); nib = 0; }
            sichtbar(); return;
    }
    if (pane == 0) {
        int v = hexwert(c);
        if (v >= 0) nibble_schreiben(v);
    } else if (c >= 32 && c < 127) {
        byte_schreiben_ascii((uint8_t)c);
    }
}

/* ───────────── Maus ───────────── */
static int ziehen;       /* 1 = Auswahl per Maus */
static int leiste_ziehen;

static int trefferbyte(int x, int y, int* sp) {
    if (y < ROW_Y0 || y >= ROW_Y0 + ZEILEN * ROW_H) return -1;
    uint32_t z = oben + (uint32_t)((y - ROW_Y0) / ROW_H);
    int s = -1;
    if (x >= X_HEX - 4 && x < X_TXT - 8) {
        int rel = x - X_HEX; if (rel >= 8 * 24 + 4) rel -= 8;
        s = rel / 24; if (s < 0) s = 0; if (s > 15) s = 15; *sp = 0;
    } else if (x >= X_TXT && x < X_TXT + 128) { s = (x - X_TXT) / 8; *sp = 1; }
    if (s < 0) return -1;
    uint32_t i = z * 16 + (uint32_t)s;
    if (i > len) i = len;
    return (int)i;
}

static void leiste_setzen(int y) {
    uint32_t gesamt = len / 16 + 1;
    if (gesamt <= ZEILEN) return;
    int sh = ZEILEN * ROW_H;
    int rel = y - ROW_Y0; if (rel < 0) rel = 0; if (rel > sh) rel = sh;
    oben = (uint32_t)((uint64_t)rel * (gesamt - ZEILEN) / (uint64_t)sh);
}

static void klick(int x, int y) {
    if (y < LH) {                                   /* Werkzeugleiste */
        int c, m;
        if (!prompt && leiste_klick(KNOEPFE, NK, KLIENT_B, x, y, &c, &m)) taste(c, m);
        dirty = 1; return;
    }
    schliessen_warnung = 0;
    if (x >= KLIENT_B - 18 && y >= ROW_Y0 - 2 && y < ROW_Y0 + ZEILEN * ROW_H + 2) { leiste_ziehen = 1; leiste_setzen(y); dirty = 1; return; }
    int sp = 0;
    int i = trefferbyte(x, y, &sp);
    if (i < 0) return;
    pane = sp;
    if (modifiers() & MOD_SHIFT) { if (sel_a < 0) sel_a = cur; }
    else sel_a = i < (int)len ? i : -1;
    cur = (uint32_t)i; nib = 0;
    ziehen = 1; dirty = 1;
}

static void bewegung(int x, int y) {
    if (!mouse_left_held()) { ziehen = 0; leiste_ziehen = 0; return; }
    if (leiste_ziehen) { leiste_setzen(y); dirty = 1; return; }
    if (!ziehen) return;
    int sp = pane;
    if (y < ROW_Y0 && oben > 0) { oben--; y = ROW_Y0; }
    else if (y >= ROW_Y0 + ZEILEN * ROW_H) { if ((oben + ZEILEN) * 16 <= len) oben++; y = ROW_Y0 + ZEILEN * ROW_H - 1; }
    int i = trefferbyte(x, y, &sp);
    if (i >= 0 && (uint32_t)i != cur) {
        if (sel_a < 0) sel_a = cur;
        cur = (uint32_t)i; nib = 0; dirty = 1;
    }
}

/* ───────────── Start ───────────── */
void _start(void) {
    win = win_create("Hex-Editor", 20, 8, KLIENT_B + 6, KLIENT_H + 24);
    if (win < 0) sys_exit();
    uint64_t seiten = (START_CAP + LUFT + KLIPP_MAX + 4096 + 4095) / 4096;
    uint8_t* mem = (uint8_t*)sys_alloc(seiten);
    if (!mem) {
        gfx_fill_rect(win, 0, 0, KLIENT_B, KLIENT_H, COLOR_GREY);
        gfx_draw_text(win, 10, 10, "Kein Speicher fuer den Hex-Editor.", COLOR_RED);
        gfx_flush();
        struct event e; while (evt_wait(&e)) if (e.type == EVT_CLOSE) break;
        win_destroy(win); sys_exit();
    }
    klipp = mem; buf = mem + KLIPP_MAX + 4096; cap = (uint32_t)(seiten * 4096 - (KLIPP_MAX + 4096) - LUFT);
    neu_datei();
    einfuegen = 0; pane = 0;
    text_msg("Knopf Oeffnen / Strg+O: Datei oeffnen. Eingabe von Hex-Ziffern erzeugt eine neue Datei.");
    {   char a[264];
        if (start_arg(a, 264) > 0) datei_laden(a);   /* Doppelklick im Explorer */
    }

    struct event e;
    int laeuft = 1;
    while (laeuft) {
        evt_wait(&e);
        do {
            if (e.type == EVT_CLOSE) {
                if (geaendert && !schliessen_warnung) { schliessen_warnung = 1; text_msg("Ungespeichert! Fenster nochmal schliessen = verwerfen."); }
                else laeuft = 0;
            }
            else if (e.type == EVT_REDRAW) dirty = 1;
            else if (e.type == EVT_KEY) taste(e.param1, e.param2);
            else if (e.type == EVT_CLICK) klick(e.param1, e.param2);
            else if (e.type == EVT_MOVE) bewegung(e.param1, e.param2);
            else if (e.type == EVT_SCROLL) {   /* Mausrad: 3 Zeilen je Raste */
                int64_t gesamt = (int64_t)(len / 16 + 1), mx = gesamt - ZEILEN; if (mx < 0) mx = 0;
                int64_t n = (int64_t)oben + (int64_t)e.param1 * 3;
                if (n < 0) n = 0;
                if (n > mx) n = mx;
                oben = (uint32_t)n; dirty = 1;
            }
        } while (laeuft && evt_poll(&e));
        if (dirty && laeuft) { zeichnen(); dirty = 0; }
    }
    win_destroy(win);
    sys_exit();
}
