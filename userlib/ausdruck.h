/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef AUSDRUCK_H
#define AUSDRUCK_H

/*
 * ausdruck.h — Formel-Auswerter (Header-only) fuer Plotter und Tabellenkalkulation.
 *
 *   Zahlen:        12  3.5  1e-3   (Dezimalpunkt; Komma/Semikolon trennen Argumente)
 *   Operatoren:    + - * / ^ (rechtsassoziativ, bindet staerker als Minus: -2^2 = -4)
 *   Vergleiche:    < > <= >= = <>   (Ergebnis 1 oder 0)
 *   Konstanten:    pi  e   Variable: x
 *   Funktionen:    sin cos tan asin acos atan atan2 sinh cosh tanh sqrt wurzel abs exp ln log
 *                  log10 log2 floor ceil round(x[,stellen]) sign min max pow mod
 *                  wenn(bed,dann,sonst) / if
 *   Zellbezuege:   A1, b12 (nur wenn der Aufrufer eine Zell-Funktion setzt)
 *   Bereiche:      A1:B5 als Argument von summe/sum, mittel/avg, min, max, anzahl/count, produkt
 *
 * Fehlercodes in ctx->fehler: 1 Syntax, 2 unbekannter Name, 3 Zirkelbezug, 4 Division durch 0.
 */

#include "w95math.h"

#define AD_OK 0
#define AD_SYNTAX 1
#define AD_NAME 2
#define AD_ZIRKEL 3
#define AD_DIV0 4

struct ad_ctx {
    const char* s;
    int pos;
    int fehler;
    double x;                                              /* Wert der Variablen x */
    double (*zelle)(void* user, int spalte, int zeile, int* fehler);   /* optional */
    void* user;
    int tiefe;
};

static double ad_vergleich(struct ad_ctx* c);

static inline void ad_blank(struct ad_ctx* c) { while (c->s[c->pos] == ' ') c->pos++; }
static inline int ad_klein(int ch) { return (ch >= 'A' && ch <= 'Z') ? ch + 32 : ch; }
static inline int ad_buchstabe(int ch) { return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || ch == '_'; }
static inline int ad_ziffer(int ch) { return ch >= '0' && ch <= '9'; }

static inline void ad_fehler(struct ad_ctx* c, int code) { if (!c->fehler) c->fehler = code; }

/* Name (klein geschrieben) lesen; Rueckgabe Laenge */
static inline int ad_name(struct ad_ctx* c, char* out, int max) {
    int n = 0;
    while ((ad_buchstabe(c->s[c->pos]) || ad_ziffer(c->s[c->pos])) && n < max - 1) out[n++] = (char)ad_klein(c->s[c->pos++]);
    out[n] = 0;
    return n;
}

static inline int ad_gleich(const char* a, const char* b) { while (*a && *a == *b) { a++; b++; } return *a == *b; }

/* "a1"/"ab12" als Zellbezug lesen (Name mit Buchstaben + Ziffern). Spalte 0-basiert, Zeile 0-basiert. */
static inline int ad_zellbezug(const char* n, int* sp, int* ze) {
    int i = 0, s = 0;
    if (!ad_buchstabe(n[0]) || n[0] == '_') return 0;
    while (ad_buchstabe(n[i])) { s = s * 26 + (n[i] - 'a' + 1); i++; if (i > 2) return 0; }
    if (!ad_ziffer(n[i])) return 0;
    int z = 0;
    while (ad_ziffer(n[i])) { z = z * 10 + (n[i] - '0'); i++; if (z > 100000) return 0; }
    if (n[i] || z < 1) return 0;
    *sp = s - 1; *ze = z - 1;
    return 1;
}

/* Position merken, Name lesen und pruefen ob Zellbezug; sonst zuruecksetzen */
static inline int ad_versuche_zelle(struct ad_ctx* c, int* sp, int* ze) {
    int alt = c->pos; char nm[16];
    if (!ad_buchstabe(c->s[c->pos])) return 0;
    ad_name(c, nm, 16);
    if (ad_zellbezug(nm, sp, ze)) return 1;
    c->pos = alt;
    return 0;
}

static inline double ad_zahl_lesen(struct ad_ctx* c) {
    const char* ende;
    double v = w_strtod_ex(c->s + c->pos, &ende, 0);   /* Komma = Argumenttrenner, Dezimalpunkt */
    if (ende == c->s + c->pos) { ad_fehler(c, AD_SYNTAX); return 0; }
    c->pos = (int)(ende - c->s);
    return v;
}

/* Aggregat ueber Argumente (Bereiche oder Ausdruecke). art: 0 summe 1 mittel 2 min 3 max 4 anzahl 5 produkt */
static inline double ad_aggregat(struct ad_ctx* c, int art) {
    double sum = 0, prod = 1, mn = 0, mx = 0; int n = 0;
    for (;;) {
        ad_blank(c);
        int sp1, ze1, alt = c->pos;
        double w; int hat = 0;
        if (c->zelle && ad_versuche_zelle(c, &sp1, &ze1)) {
            ad_blank(c);
            if (c->s[c->pos] == ':') {
                c->pos++; ad_blank(c);
                int sp2, ze2;
                if (!ad_versuche_zelle(c, &sp2, &ze2)) { ad_fehler(c, AD_SYNTAX); return 0; }
                int s0 = sp1 < sp2 ? sp1 : sp2, s1 = sp1 < sp2 ? sp2 : sp1, z0 = ze1 < ze2 ? ze1 : ze2, z1 = ze1 < ze2 ? ze2 : ze1;
                for (int z = z0; z <= z1; z++) for (int s = s0; s <= s1; s++) {
                    int f = 0; double v = c->zelle(c->user, s, z, &f);
                    if (f == -1) continue;                 /* leere Zelle zaehlt nicht */
                    if (f) { ad_fehler(c, f); return 0; }
                    if (n == 0) mn = mx = v;
                    if (v < mn) mn = v;
                    if (v > mx) mx = v;
                    sum += v; prod *= v; n++;
                }
                hat = 2;
            } else { c->pos = alt; }
        }
        if (!hat) {
            w = ad_vergleich(c);
            if (c->fehler) return 0;
            if (n == 0) mn = mx = w;
            if (w < mn) mn = w;
            if (w > mx) mx = w;
            sum += w; prod *= w; n++;
        }
        ad_blank(c);
        if (c->s[c->pos] == ';' || c->s[c->pos] == ',') { c->pos++; continue; }
        break;
    }
    switch (art) {
        case 0: return sum;
        case 1: return n ? sum / n : 0;
        case 2: return mn;
        case 3: return mx;
        case 4: return n;
        default: return prod;
    }
}

static inline double ad_primaer(struct ad_ctx* c) {
    ad_blank(c);
    int ch = c->s[c->pos];
    if (ch == '(') {
        c->pos++;
        double v = ad_vergleich(c);
        ad_blank(c);
        if (c->s[c->pos] != ')') { ad_fehler(c, AD_SYNTAX); return 0; }
        c->pos++;
        return v;
    }
    if (ad_ziffer(ch) || ch == '.') return ad_zahl_lesen(c);
    if (!ad_buchstabe(ch)) { ad_fehler(c, AD_SYNTAX); return 0; }

    char nm[16]; ad_name(c, nm, 16);
    ad_blank(c);
    if (c->s[c->pos] == '(') {
        c->pos++;
        double r = 0;
        if (ad_gleich(nm, "summe") || ad_gleich(nm, "sum")) r = ad_aggregat(c, 0);
        else if (ad_gleich(nm, "mittel") || ad_gleich(nm, "avg") || ad_gleich(nm, "average")) r = ad_aggregat(c, 1);
        else if (ad_gleich(nm, "min")) r = ad_aggregat(c, 2);
        else if (ad_gleich(nm, "max")) r = ad_aggregat(c, 3);
        else if (ad_gleich(nm, "anzahl") || ad_gleich(nm, "count")) r = ad_aggregat(c, 4);
        else if (ad_gleich(nm, "produkt") || ad_gleich(nm, "product")) r = ad_aggregat(c, 5);
        else {
            double a[3] = {0, 0, 0}; int na = 0;
            ad_blank(c);
            if (c->s[c->pos] != ')') {
                for (;;) {
                    double v = ad_vergleich(c);
                    if (na < 3) a[na++] = v;
                    ad_blank(c);
                    if (c->s[c->pos] == ';' || c->s[c->pos] == ',') { c->pos++; continue; }
                    break;
                }
            }
            if (c->fehler) return 0;
            if (ad_gleich(nm, "sin")) r = w_sin(a[0]);
            else if (ad_gleich(nm, "cos")) r = w_cos(a[0]);
            else if (ad_gleich(nm, "tan")) r = w_tan(a[0]);
            else if (ad_gleich(nm, "asin")) r = w_asin(a[0]);
            else if (ad_gleich(nm, "acos")) r = w_acos(a[0]);
            else if (ad_gleich(nm, "atan")) r = w_atan(a[0]);
            else if (ad_gleich(nm, "atan2")) r = w_atan2(a[0], a[1]);
            else if (ad_gleich(nm, "sinh")) r = w_sinh(a[0]);
            else if (ad_gleich(nm, "cosh")) r = w_cosh(a[0]);
            else if (ad_gleich(nm, "tanh")) r = w_tanh(a[0]);
            else if (ad_gleich(nm, "sqrt") || ad_gleich(nm, "wurzel")) r = a[0] < 0 ? w_nan() : w_sqrt(a[0]);
            else if (ad_gleich(nm, "abs")) r = w_fabs(a[0]);
            else if (ad_gleich(nm, "exp")) r = w_exp(a[0]);
            else if (ad_gleich(nm, "ln")) r = w_log(a[0]);
            else if (ad_gleich(nm, "log") || ad_gleich(nm, "log10")) r = w_log10(a[0]);
            else if (ad_gleich(nm, "log2")) r = w_log2(a[0]);
            else if (ad_gleich(nm, "floor") || ad_gleich(nm, "abrunden")) r = w_floor(a[0]);
            else if (ad_gleich(nm, "ceil") || ad_gleich(nm, "aufrunden")) r = w_ceil(a[0]);
            else if (ad_gleich(nm, "round") || ad_gleich(nm, "runden")) {
                double f = w_pow(10.0, na > 1 ? a[1] : 0);
                double t = a[0] * f; r = (t < 0 ? -w_floor(-t + 0.5) : w_floor(t + 0.5)) / f;
            }
            else if (ad_gleich(nm, "sign")) r = a[0] > 0 ? 1 : (a[0] < 0 ? -1 : 0);
            else if (ad_gleich(nm, "pow") || ad_gleich(nm, "potenz")) r = w_pow(a[0], a[1]);
            else if (ad_gleich(nm, "mod") || ad_gleich(nm, "rest")) { if (a[1] == 0) { ad_fehler(c, AD_DIV0); return 0; } r = w_fmod(a[0], a[1]); }
            else if (ad_gleich(nm, "wenn") || ad_gleich(nm, "if")) r = a[0] != 0 ? a[1] : a[2];
            else { ad_fehler(c, AD_NAME); return 0; }
        }
        ad_blank(c);
        if (c->s[c->pos] != ')') { ad_fehler(c, AD_SYNTAX); return 0; }
        c->pos++;
        return r;
    }
    if (ad_gleich(nm, "pi")) return W_PI;
    if (ad_gleich(nm, "e")) return W_E;
    if (ad_gleich(nm, "x") || ad_gleich(nm, "ans")) return c->x;   /* ans = x (Rechner: letztes Ergebnis) */
    int sp, ze;
    if (c->zelle && ad_zellbezug(nm, &sp, &ze)) {
        int f = 0; double v = c->zelle(c->user, sp, ze, &f);
        if (f > 0) { ad_fehler(c, f); return 0; }
        return f == -1 ? 0.0 : v;                  /* leere Zelle = 0 */
    }
    ad_fehler(c, AD_NAME);
    return 0;
}

static inline double ad_potenz(struct ad_ctx* c);
static inline double ad_unaer(struct ad_ctx* c) {
    ad_blank(c);
    if (c->s[c->pos] == '-') { c->pos++; return -ad_unaer(c); }
    if (c->s[c->pos] == '+') { c->pos++; return ad_unaer(c); }
    return ad_potenz(c);
}
static inline double ad_potenz(struct ad_ctx* c) {
    double b = ad_primaer(c);
    ad_blank(c);
    if (c->s[c->pos] == '^') {
        c->pos++;
        double e = ad_unaer(c);
        return w_pow(b, e);
    }
    return b;
}
static inline double ad_term(struct ad_ctx* c) {
    double v = ad_unaer(c);
    for (;;) {
        ad_blank(c);
        int op = c->s[c->pos];
        if (op == '*') { c->pos++; v *= ad_unaer(c); }
        else if (op == '/') {
            c->pos++; double d = ad_unaer(c);
            if (d == 0.0) { ad_fehler(c, AD_DIV0); return 0; }
            v /= d;
        } else return v;
        if (c->fehler) return 0;
    }
}
static inline double ad_summe(struct ad_ctx* c) {
    double v = ad_term(c);
    for (;;) {
        ad_blank(c);
        int op = c->s[c->pos];
        if (op == '+') { c->pos++; v += ad_term(c); }
        else if (op == '-') { c->pos++; v -= ad_term(c); }
        else return v;
        if (c->fehler) return 0;
    }
}
static double ad_vergleich(struct ad_ctx* c) {
    if (++c->tiefe > 60) { ad_fehler(c, AD_SYNTAX); c->tiefe--; return 0; }
    double v = ad_summe(c);
    ad_blank(c);
    int a = c->s[c->pos], b = c->s[c->pos + 1];
    int op = 0, l = 1;
    if (a == '<' && b == '=') { op = 3; l = 2; }
    else if (a == '>' && b == '=') { op = 4; l = 2; }
    else if (a == '<' && b == '>') { op = 6; l = 2; }
    else if (a == '<') op = 1;
    else if (a == '>') op = 2;
    else if (a == '=') op = 5;
    if (op && !c->fehler) {
        c->pos += l;
        double w = ad_summe(c);
        switch (op) {
            case 1: v = v < w; break; case 2: v = v > w; break; case 3: v = v <= w; break;
            case 4: v = v >= w; break; case 5: v = (w_fabs(v - w) < 1e-12 * (1 + w_fabs(w))); break; default: v = !(w_fabs(v - w) < 1e-12 * (1 + w_fabs(w))); break;
        }
    }
    c->tiefe--;
    return v;
}

/* Ganze Zeichenkette auswerten; Rueckgabe ctx->fehler (0 = ok), Ergebnis in *out. */
static inline int ad_auswerten(const char* text, double x, double* out,
                               double (*zelle)(void*, int, int, int*), void* user) {
    struct ad_ctx c; c.s = text; c.pos = 0; c.fehler = 0; c.x = x; c.zelle = zelle; c.user = user; c.tiefe = 0;
    double v = ad_vergleich(&c);
    ad_blank(&c);
    if (!c.fehler && c.s[c.pos] != 0) c.fehler = AD_SYNTAX;
    *out = v;
    return c.fehler;
}

#endif
