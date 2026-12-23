/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "textedit.h"
#include "keyboard.h"
#include "widgets.h"
#include "string.h"

void te_position(const char* buf, int len, int cols, int idx, int* zeile, int* spalte) {
    int r = 0, c = 0;
    if (idx > len) idx = len;
    for (int i = 0; i < idx; i++) {
        if (buf[i] == '\n') { c = 0; r++; continue; }
        c++;
        if (c >= cols) { c = 0; r++; }
    }
    *zeile = r; *spalte = c;
}

int te_index(const char* buf, int len, int cols, int zeile, int spalte) {
    int r = 0, c = 0, best = -1;
    if (zeile < 0) return 0;
    for (int i = 0; i <= len; i++) {
        if (r == zeile && c <= spalte) best = i;
        if (r > zeile) break;
        if (i == len) break;
        if (buf[i] == '\n') { c = 0; r++; continue; }
        c++;
        if (c >= cols) { c = 0; r++; }
    }
    return best < 0 ? len : best;
}

int te_markiert(const struct te_zustand* t, int* von, int* bis) {
    int a = *t->anker, e = *t->cur;
    if (a == e || a < 0 || a > *t->len) return 0;
    if (a > e) { int x = a; a = e; e = x; }
    if (von) *von = a;
    if (bis) *bis = e;
    return 1;
}

static void setze(struct te_zustand* t, int cur, int anker) {
    if (cur < 0) cur = 0;
    if (cur > *t->len) cur = *t->len;
    if (anker < 0) anker = 0;
    if (anker > *t->len) anker = *t->len;
    *t->cur = cur; *t->anker = anker;
}
static int nl_vor(const char* buf, int pos) { int n = 0; for (int i = 0; i < pos; i++) if (buf[i] == '\n') n++; return n; }
static int nl_gesamt(const struct te_zustand* t) { return nl_vor(t->buf, *t->len); }
/* Bereich [a,e) entfernen (Text, Format, Absatzformate) */
static void bereich_weg(struct te_zustand* t, int a, int e) {
    if (t->absatz) {
        int n = nl_vor(t->buf, a), m = 0;
        for (int i = a; i < e; i++) if (t->buf[i] == '\n') m++;
        if (m) { for (int k = n + 1; k + m < t->absatz_n; k++) t->absatz[k] = t->absatz[k + m]; for (int k = t->absatz_n - m; k < t->absatz_n; k++) if (k > n) t->absatz[k] = 0; }
    }
    for (int i = a; i + (e - a) <= *t->len; i++) { t->buf[i] = t->buf[i + (e - a)]; if (t->attr) t->attr[i] = t->attr[i + (e - a)]; }
    *t->len -= e - a; t->buf[*t->len] = 0;
}
static int auswahl_weg(struct te_zustand* t) {
    int a, e;
    if (!te_markiert(t, &a, &e)) return 0;
    bereich_weg(t, a, e);
    setze(t, a, a);
    return 1;
}
static int einfuegen(struct te_zustand* t, char c) {
    if (*t->len >= t->cap - 1) return 0;
    if (c == '\n' && t->absatz && nl_gesamt(t) >= t->absatz_n - 1) return 0;
    if (c == '\n' && t->absatz) { int n = nl_vor(t->buf, *t->cur); for (int k = t->absatz_n - 1; k > n + 1; k--) t->absatz[k] = t->absatz[k - 1]; if (n + 1 < t->absatz_n) t->absatz[n + 1] = t->absatz[n]; }
    for (int i = *t->len; i > *t->cur; i--) { t->buf[i] = t->buf[i - 1]; if (t->attr) t->attr[i] = t->attr[i - 1]; }
    t->buf[*t->cur] = c; if (t->attr) t->attr[*t->cur] = t->attr_neu; (*t->len)++; t->buf[*t->len] = 0;
    setze(t, *t->cur + 1, *t->cur + 1);
    return 1;
}
static int wort(char c) { return c != ' ' && c != '\t' && c != '\n'; }

int te_taste(struct te_zustand* t, int c, int strg, int umsch) {
    unsigned char u = (unsigned char)c;
    if (strg && (u | 32) >= 'a' && (u | 32) <= 'z') {
        int a, e;
        switch (u | 32) {
            case 'a': setze(t, *t->len, 0); *t->wunschspalte = -1; return 2;
            case 'c': case 'x': {
                if (!te_markiert(t, &a, &e)) return 0;
                char* k = t->buf; char sichern = k[e]; k[e] = 0; wg_hook_zw_setzen(k + a); k[e] = sichern;
                if ((u | 32) == 'x') { auswahl_weg(t); return 1; }
                return 2;
            }
            case 'v': {
                const char* z = wg_hook_zw_lesen(); if (!z) return 0;
                int ge = auswahl_weg(t);
                for (; *z; z++) { if (*z == '\r') continue; if ((unsigned char)*z < 32 && *z != '\n' && *z != '\t') continue; if (!einfuegen(t, *z)) break; ge = 1; }
                return ge ? 1 : 0;
            }
        }
        return 0;
    }
    if (u == KEY_CODE_LINKS || u == KEY_CODE_RECHTS || u == KEY_CODE_HOCH || u == KEY_CODE_RUNTER || u == KEY_CODE_POS1 || u == KEY_CODE_ENDE) {
        int a, e, neu = *t->cur, hat = te_markiert(t, &a, &e);
        int senkrecht = (u == KEY_CODE_HOCH || u == KEY_CODE_RUNTER);
        if (!umsch && hat && (u == KEY_CODE_LINKS || u == KEY_CODE_RECHTS)) { neu = (u == KEY_CODE_LINKS) ? a : e; setze(t, neu, neu); *t->wunschspalte = -1; return 2; }
        int z, s; te_position(t->buf, *t->len, t->cols, *t->cur, &z, &s);
        if (u == KEY_CODE_LINKS) {
            if (neu > 0) { neu--; if (strg) { while (neu > 0 && !wort(t->buf[neu])) neu--; while (neu > 0 && wort(t->buf[neu - 1])) neu--; } }
        } else if (u == KEY_CODE_RECHTS) {
            if (neu < *t->len) { neu++; if (strg) { while (neu < *t->len && wort(t->buf[neu - 1])) neu++; while (neu < *t->len && !wort(t->buf[neu])) neu++; } }
        } else if (u == KEY_CODE_POS1) {
            neu = strg ? 0 : te_index(t->buf, *t->len, t->cols, z, 0);
        } else if (u == KEY_CODE_ENDE) {
            neu = strg ? *t->len : te_index(t->buf, *t->len, t->cols, z, t->cols);
        } else {
            if (*t->wunschspalte < 0) *t->wunschspalte = s;
            int zz = z + (u == KEY_CODE_RUNTER ? 1 : -1);
            neu = (zz < 0) ? *t->cur : te_index(t->buf, *t->len, t->cols, zz, *t->wunschspalte);
        }
        if (!senkrecht) *t->wunschspalte = -1;
        int anker = umsch ? (hat ? *t->anker : *t->cur) : neu;
        if (neu == *t->cur && anker == *t->anker) return 0;
        setze(t, neu, anker);
        return 2;
    }
    *t->wunschspalte = -1;
    if (u == KEY_CODE_ENTF) {
        if (auswahl_weg(t)) return 1;
        if (*t->cur >= *t->len) return 0;
        bereich_weg(t, *t->cur, *t->cur + 1); setze(t, *t->cur, *t->cur);
        return 1;
    }
    if (c == '\b') {
        if (auswahl_weg(t)) return 1;
        if (*t->cur <= 0) return 0;
        { int c0 = *t->cur; bereich_weg(t, c0 - 1, c0); setze(t, c0 - 1, c0 - 1); }
        return 1;
    }
    if (c == '\r') c = '\n';
    if (u < 32 && c != '\n' && c != '\t') return 0;
    if (u == 127 || (u >= 128 && u < 160 && u != 128)) return 0;
    int ge = auswahl_weg(t);
    if (einfuegen(t, (char)c)) return 1;
    return ge ? 1 : 0;
}

void te_maus(struct te_zustand* t, int zeile, int spalte, int erweitern) {
    int idx = te_index(t->buf, *t->len, t->cols, zeile, spalte);
    int anker = erweitern ? *t->anker : idx;
    setze(t, idx, anker);
    *t->wunschspalte = -1;
}
