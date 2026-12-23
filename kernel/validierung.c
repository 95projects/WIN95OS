/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Formularvalidierung nach HTML (Constraint Validation API): required, type=email/url/number/date/..., pattern, minlength/maxlength,
 * min/max/step, setCustomValidity. Meldungen deutsch (tr() uebersetzt), sachlich: sie sagen, was verlangt ist. */
#include "validierung.h"
#include "formular.h"
#include "string.h"
#include "utf8.h"
#include "sprache.h"

int (*val_muster_fn)(const char* muster, const char* wert);

static const char* A(struct dom_node* n, const char* nm) { return dom_attribut_holen(n, nm); }
static int gleich_ci(const char* a, const char* b) {
    for (; *a && *b; a++, b++) { char x = *a, y = *b; if (x >= 'A' && x <= 'Z') x += 32; if (y >= 'A' && y <= 'Z') y += 32; if (x != y) return 0; }
    return *a == *b;
}
static int ist_ws(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f'; }

/* ── Zahlen ── */
static int zahl_lesen(const char* s, double* out) {      /* gueltige Gleitkommazahl nach HTML (ohne Leerraum, kein '+') */
    const char* p = s; int neg = 0;
    if (*p == '-') { neg = 1; p++; }
    if (!(*p >= '0' && *p <= '9') && !(*p == '.' && p[1] >= '0' && p[1] <= '9')) return 0;
    double v = 0; while (*p >= '0' && *p <= '9') { v = v * 10 + (*p - '0'); p++; }
    if (*p == '.') { p++; if (!(*p >= '0' && *p <= '9')) return 0; double f = 0.1; while (*p >= '0' && *p <= '9') { v += (*p - '0') * f; f /= 10; p++; } }
    if (*p == 'e' || *p == 'E') {
        p++; int en = 0; if (*p == '-') { en = 1; p++; } else if (*p == '+') p++;
        if (!(*p >= '0' && *p <= '9')) return 0;
        int e = 0; while (*p >= '0' && *p <= '9') { if (e < 400) e = e * 10 + (*p - '0'); p++; }
        while (e-- > 0) v = en ? v / 10 : v * 10;
    }
    if (*p) return 0;
    *out = neg ? -v : v; return 1;
}
static void zahl_text(double v, char* o, int max) {       /* kurz: ganze Zahl oder bis 6 Nachkommastellen */
    int n = 0; if (v < 0) { o[n++] = '-'; v = -v; }
    double r = v; unsigned long long g = (unsigned long long)r; double fr = r - (double)g;
    char t[24]; int tn = 0; if (!g) t[tn++] = '0'; while (g && tn < 22) { t[tn++] = (char)('0' + g % 10); g /= 10; }
    while (tn && n < max - 2) o[n++] = t[--tn];
    int fz = (int)(fr * 1000000 + 0.5);
    if (fz >= 1000000) fz = 999999;
    if (fz > 0 && n < max - 8) { o[n++] = '.'; char f[6]; for (int i = 5; i >= 0; i--) { f[i] = (char)('0' + fz % 10); fz /= 10; } int e = 6; while (e > 0 && f[e - 1] == '0') e--; for (int i = 0; i < e; i++) o[n++] = f[i]; }
    o[n] = 0;
}

/* ── Datum und Zeit ── */
static long long tage_ab_1970(long long y, int m, int d) {
    y -= m <= 2; long long era = (y >= 0 ? y : y - 399) / 400; long long yoe = y - era * 400;
    long long doy = (153LL * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1; long long doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}
static int tage_im_monat(long long y, int m) { static const int t[] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 }; if (m == 2 && ((y % 4 == 0 && y % 100 != 0) || y % 400 == 0)) return 29; return t[m - 1]; }
static int ziffern(const char** p, int min, int max, long long* v) {
    int n = 0; long long x = 0; while (**p >= '0' && **p <= '9' && n < max) { x = x * 10 + (**p - '0'); (*p)++; n++; }
    if (n < min) return 0; *v = x; return 1;
}
static int datum_lesen(const char** p, long long* tage, long long* monate) {   /* YYYY-MM-DD, Monate = Monatszaehler */
    long long y, m, d; const char* q = *p; const char* s = q; int n = 0; y = 0; while (*s >= '0' && *s <= '9') { y = y * 10 + (*s - '0'); s++; n++; }
    if (n < 4 || y < 1 || y > 275760) return 0; q = s; if (*q != '-') return 0; q++;
    if (!ziffern(&q, 2, 2, &m) || m < 1 || m > 12) return 0; if (*q != '-') return 0; q++;
    if (!ziffern(&q, 2, 2, &d) || d < 1 || d > tage_im_monat(y, (int)m)) return 0;
    *tage = tage_ab_1970(y, (int)m, (int)d); *monate = (y - 1970) * 12 + (m - 1); *p = q; return 1;
}
static int zeit_lesen(const char** p, double* sek) {
    long long h, mi, s = 0; const char* q = *p; double fr = 0;
    if (!ziffern(&q, 2, 2, &h) || h > 23 || *q != ':') return 0; q++;
    if (!ziffern(&q, 2, 2, &mi) || mi > 59) return 0;
    if (*q == ':') { q++; if (!ziffern(&q, 2, 2, &s) || s > 59) return 0; if (*q == '.') { q++; int n = 0; double f = 0.1; while (*q >= '0' && *q <= '9' && n < 3) { fr += (*q - '0') * f; f /= 10; q++; n++; } if (!n) return 0; } }
    *sek = (double)(h * 3600 + mi * 60 + s) + fr; *p = q; return 1;
}
/* Wert nach "Einheiten" des Typs (siehe oben); 0 = nicht lesbar */
static int zeit_wert(const char* typ, const char* v, double* out) {
    const char* p = v; long long tg, mo; double sk;
    if (gleich_ci(typ, "date")) { if (!datum_lesen(&p, &tg, &mo) || *p) return 0; *out = (double)tg; return 1; }
    if (gleich_ci(typ, "month")) { long long y, m; const char* s = p; int n = 0; y = 0; while (*s >= '0' && *s <= '9') { y = y * 10 + (*s - '0'); s++; n++; } if (n < 4 || y < 1) return 0; p = s; if (*p != '-') return 0; p++; if (!ziffern(&p, 2, 2, &m) || m < 1 || m > 12 || *p) return 0; *out = (double)((y - 1970) * 12 + m - 1); return 1; }
    if (gleich_ci(typ, "week")) { long long y, w; const char* s = p; int n = 0; y = 0; while (*s >= '0' && *s <= '9') { y = y * 10 + (*s - '0'); s++; n++; } if (n < 4 || y < 1) return 0; p = s; if (*p != '-' || p[1] != 'W') return 0; p += 2; if (!ziffern(&p, 2, 2, &w) || w < 1 || w > 53 || *p) return 0;
        long long j4 = tage_ab_1970(y, 1, 4); int wt = (int)(((j4 % 7) + 7 + 3) % 7);   /* 0 = Montag */
        long long mo1 = j4 - wt; *out = (double)((mo1 + (w - 1) * 7) / 7); return 1; }
    if (gleich_ci(typ, "time")) { if (!zeit_lesen(&p, &sk) || *p) return 0; *out = sk; return 1; }
    if (gleich_ci(typ, "datetime-local")) { if (!datum_lesen(&p, &tg, &mo)) return 0; if (*p != 'T') return 0; p++; if (!zeit_lesen(&p, &sk) || *p) return 0; *out = (double)tg * 86400.0 + sk; return 1; }
    return 0;
}
static int ist_zeittyp(const char* t) { return gleich_ci(t, "date") || gleich_ci(t, "month") || gleich_ci(t, "week") || gleich_ci(t, "time") || gleich_ci(t, "datetime-local"); }

/* ── Felder ── */
static const char* typ_von(struct dom_node* n) {
    if (!strcmp(n->tag, "input")) { const char* t = A(n, "type"); return t && t[0] ? t : "text"; }
    return strcmp(n->tag, "textarea") ? "select" : "textarea";
}
static int vorfahr_tag(struct dom_node* n, const char* tag) { for (n = n->eltern; n; n = n->eltern) if (n->typ == DOM_ELEMENT && !strcmp(n->tag, tag)) return 1; return 0; }

int val_pruefbar(struct dom_node* n) {
    if (!n || n->typ != DOM_ELEMENT) return 0;
    if (!strcmp(n->tag, "input")) {
        const char* t = typ_von(n);
        if (gleich_ci(t, "hidden") || gleich_ci(t, "button") || gleich_ci(t, "submit") || gleich_ci(t, "reset") || gleich_ci(t, "image")) return 0;
    } else if (strcmp(n->tag, "select") && strcmp(n->tag, "textarea")) return 0;
    if (A(n, "disabled") || vorfahr_tag(n, "datalist")) return 0;
    return 1;
}

static void anhaengen(char* msg, int max, const char* s) { int n = (int)strlen(msg); while (*s && n < max - 1) msg[n++] = *s++; msg[n] = 0; }
static void zahl_an(char* msg, int max, long long v) { char t[24]; int n = 0; if (v < 0) { anhaengen(msg, max, "-"); v = -v; } if (!v) t[n++] = '0'; while (v) { t[n++] = (char)('0' + v % 10); v /= 10; } char o[24]; int k = 0; while (n) o[k++] = t[--n]; o[k] = 0; anhaengen(msg, max, o); }

static int hat_radio_wahl(struct dom_node* n, struct dom_node* w, const char* name, struct dom_node* form) {
    if (!w) return 0;
    if (w->typ == DOM_ELEMENT && !strcmp(w->tag, "input")) {
        const char* t = A(w, "type"), *nm = A(w, "name");
        if (t && gleich_ci(t, "radio") && nm && !strcmp(nm, name) && form_formular_von(w) == form && form_haken_lesen(w)) return 1;
    }
    for (struct dom_node* k = w->erstes_kind; k; k = k->naechstes_geschwister) if (hat_radio_wahl(n, k, name, form)) return 1;
    return 0;
}
static struct dom_node* wurzel(struct dom_node* n) { while (n->eltern) n = n->eltern; return n; }

int val_hat_bereich(struct dom_node* n) {
    if (!n || n->typ != DOM_ELEMENT || strcmp(n->tag, "input")) return 0;
    const char* t = typ_von(n);
    if (!(gleich_ci(t, "number") || gleich_ci(t, "range") || ist_zeittyp(t))) return 0;
    return (A(n, "min") || A(n, "max")) && !A(n, "disabled") && !A(n, "readonly");
}

unsigned val_flags(struct dom_node* n, char* msg, int max) {
    unsigned f = 0; if (msg && max) msg[0] = 0;
    if (!n || n->typ != DOM_ELEMENT) return 0;
    const char* cv = A(n, "data-w95-cv");
    if (cv && cv[0]) { f |= VAL_EIGEN; if (msg) anhaengen(msg, max, cv); return f; }
    if (!val_pruefbar(n)) return 0;
    const char* t = typ_von(n);
    int ro = A(n, "readonly") != 0;
    int art_haken = gleich_ci(t, "checkbox"), art_radio = gleich_ci(t, "radio"), art_sel = !strcmp(n->tag, "select");
    const char* v = form_wert_lesen(n); if (!v) v = "";
    int leer = !v[0];
    /* Pflichtfeld */
    if (A(n, "required") && !ro) {
        int fehlt = 0;
        if (art_haken) fehlt = !form_haken_lesen(n);
        else if (art_radio) { const char* nm = A(n, "name"); fehlt = nm && nm[0] ? !hat_radio_wahl(n, wurzel(n), nm, form_formular_von(n)) : !form_haken_lesen(n); }
        else if (art_sel) { fehlt = leer && !A(n, "multiple"); }
        else fehlt = leer;
        if (fehlt) {
            f |= VAL_FEHLT;
            if (msg) anhaengen(msg, max, art_haken ? tr("Dieses Kontrollkaestchen muss aktiviert sein.") : art_radio ? tr("Eine dieser Optionen muss ausgewaehlt sein.") :
                                         art_sel ? tr("Ein Eintrag der Liste muss ausgewaehlt sein.") : gleich_ci(t, "file") ? tr("Eine Datei muss ausgewaehlt sein.") : tr("Dieses Feld muss ausgefuellt werden."));
            return f;
        }
    }
    if (art_haken || art_radio || art_sel || leer || !strcmp(t, "file") || gleich_ci(t, "color") || gleich_ci(t, "range")) return f;
    /* Typ */
    char w[1024]; { int i = 0; const char* s = v; while (ist_ws(*s)) s++; while (*s && i < (int)sizeof w - 1) w[i++] = *s++; while (i && ist_ws(w[i - 1])) i--; w[i] = 0; }
    int tl = !strcmp(n->tag, "textarea") ? 0 : 1; (void)tl;
    double zahl = 0; int hat_zahl = 0;
    if (gleich_ci(t, "email")) {
        /* mehrere Adressen nur mit multiple, sonst eine */
        const char* s = w; int ok = 1, hat_at = 0;
        const char* a = s; int mehr = A(n, "multiple") != 0;
        while (1) {
            const char* e = a; while (*e && !(mehr && *e == ',')) e++;
            const char* x = a; while (x < e && ist_ws(*x)) x++; const char* y = e; while (y > x && ist_ws(y[-1])) y--;
            int at = -1, cnt = 0; for (const char* q = x; q < y; q++) if (*q == '@') { if (at < 0) at = (int)(q - x); cnt++; }
            if (cnt) hat_at = 1;
            if (cnt != 1 || at < 1 || x + at + 1 >= y) ok = 0;
            else {
                for (const char* q = x; q < x + at; q++) { unsigned char c = (unsigned char)*q; if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || strchr(".!#$%&'*+/=?^_`{|}~-", c))) ok = 0; }
                const char* d = x + at + 1; int lab = 0, llen = 0;
                for (const char* q = d; q <= y; q++) {
                    if (q == y || *q == '.') { if (!llen || llen > 63 || q[-1] == '-' || d[lab] == '-') ok = 0; lab = (int)(q - d) + 1; llen = 0; if (q == y) break; continue; }
                    unsigned char c = (unsigned char)*q; if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '-')) ok = 0; llen++;
                }
            }
            if (!*e) break; a = e + 1;
        }
        if (!ok) { f |= VAL_TYP; if (msg) anhaengen(msg, max, hat_at ? tr("Die E-Mail-Adresse ist ungueltig.") : tr("Die E-Mail-Adresse muss ein @-Zeichen enthalten.")); return f; }
    } else if (gleich_ci(t, "url")) {
        const char* p = w; int ok = 0;
        if ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z')) { p++; while ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || *p == '+' || *p == '-' || *p == '.') p++; if (*p == ':' && p[1]) ok = 1; }
        for (const char* q = w; *q; q++) if (ist_ws(*q)) ok = 0;
        if (!ok) { f |= VAL_TYP; if (msg) anhaengen(msg, max, tr("Eine gueltige Adresse (URL) ist erforderlich.")); return f; }
    } else if (gleich_ci(t, "number")) {
        if (!zahl_lesen(w, &zahl)) { f |= VAL_EINGABE; if (msg) anhaengen(msg, max, tr("Eine Zahl ist erforderlich.")); return f; }
        hat_zahl = 1;
    } else if (ist_zeittyp(t)) {
        if (!zeit_wert(t, w, &zahl)) { f |= VAL_EINGABE; if (msg) anhaengen(msg, max, tr("Ein gueltiger Wert im Format des Feldes ist erforderlich (z. B. 2026-11-27 oder 14:30).")); return f; }
        hat_zahl = 1;
    }
    /* Laenge: nur fuer Textfelder, nur bei Eingaben des Nutzers (hier: Wert vorhanden) */
    if (!strcmp(n->tag, "textarea") || gleich_ci(t, "text") || gleich_ci(t, "search") || gleich_ci(t, "tel") || gleich_ci(t, "email") || gleich_ci(t, "url") || gleich_ci(t, "password")) {
        int ul = utf8_u16_laenge(v, (int)strlen(v));
        const char* ml = A(n, "maxlength"); const char* nl = A(n, "minlength");
        if (ml && ml[0] >= '0' && ml[0] <= '9') { long long m = 0; for (const char* q = ml; *q >= '0' && *q <= '9'; q++) m = m * 10 + (*q - '0'); if (ul > m) { f |= VAL_ZULANG; if (msg) { anhaengen(msg, max, tr("Hoechstens ")); zahl_an(msg, max, m); anhaengen(msg, max, tr(" Zeichen sind erlaubt (aktuell ")); zahl_an(msg, max, ul); anhaengen(msg, max, ")."); } return f; } }
        if (nl && nl[0] >= '0' && nl[0] <= '9' && form_nutzer_geaendert(n)) { long long m = 0; for (const char* q = nl; *q >= '0' && *q <= '9'; q++) m = m * 10 + (*q - '0'); if (ul < m) { f |= VAL_ZUKURZ; if (msg) { anhaengen(msg, max, tr("Mindestens ")); zahl_an(msg, max, m); anhaengen(msg, max, tr(" Zeichen sind erforderlich (aktuell ")); zahl_an(msg, max, ul); anhaengen(msg, max, ")."); } return f; } }
    }
    /* Muster */
    if (!strcmp(n->tag, "input") && (gleich_ci(t, "text") || gleich_ci(t, "search") || gleich_ci(t, "tel") || gleich_ci(t, "email") || gleich_ci(t, "url") || gleich_ci(t, "password"))) {
        const char* pm = A(n, "pattern");
        if (pm && pm[0] && val_muster_fn && val_muster_fn(pm, v) == 0) {
            f |= VAL_MUSTER; if (msg) { anhaengen(msg, max, tr("Die Eingabe passt nicht zum geforderten Format.")); const char* ti = A(n, "title"); if (ti && ti[0]) { anhaengen(msg, max, " "); anhaengen(msg, max, ti); } }
            return f;
        }
    }
    /* Bereich und Schritt */
    if (hat_zahl && (gleich_ci(t, "number") || ist_zeittyp(t))) {
        double mn = 0, mx = 0; int hmn = 0, hmx = 0; const char* sa = A(n, "min"); const char* sb = A(n, "max");
        if (sa && sa[0]) hmn = gleich_ci(t, "number") ? zahl_lesen(sa, &mn) : zeit_wert(t, sa, &mn);
        if (sb && sb[0]) hmx = gleich_ci(t, "number") ? zahl_lesen(sb, &mx) : zeit_wert(t, sb, &mx);
        if (hmn && zahl < mn) { f |= VAL_UNTER; if (msg) { anhaengen(msg, max, tr("Der Wert muss mindestens ")); anhaengen(msg, max, sa); anhaengen(msg, max, tr(" sein.")); } return f; }
        if (hmx && zahl > mx) { f |= VAL_UEBER; if (msg) { anhaengen(msg, max, tr("Der Wert darf hoechstens ")); anhaengen(msg, max, sb); anhaengen(msg, max, tr(" sein.")); } return f; }
        const char* st = A(n, "step");
        if (!(st && gleich_ci(st, "any"))) {
            double schritt = gleich_ci(t, "time") || gleich_ci(t, "datetime-local") ? 60 : 1; double sv;
            if (st && zahl_lesen(st, &sv) && sv > 0) schritt = sv;
            double basis = 0; const char* va = A(n, "value");
            if (hmn) basis = mn; else if (va && va[0]) { double b; if (gleich_ci(t, "number") ? zahl_lesen(va, &b) : zeit_wert(t, va, &b)) basis = b; }
            double q = (zahl - basis) / schritt, r = q - (double)(long long)(q + (q < 0 ? -0.5 : 0.5));
            if (r < 0) r = -r;
            if (r > 1e-7) {
                f |= VAL_SCHRITT;
                if (msg) {
                    if (gleich_ci(t, "number")) {
                        long long k = (long long)((zahl - basis) / schritt); if ((zahl - basis) < 0) k--;
                        double lo = basis + (double)k * schritt, hi = lo + schritt; char a1[40], a2[40]; zahl_text(lo, a1, sizeof a1); zahl_text(hi, a2, sizeof a2);
                        anhaengen(msg, max, tr("Der Wert ist nicht erlaubt; die naechsten gueltigen Werte sind ")); anhaengen(msg, max, a1); anhaengen(msg, max, tr(" und ")); anhaengen(msg, max, a2); anhaengen(msg, max, ".");
                    } else anhaengen(msg, max, tr("Der Wert passt nicht zur erlaubten Schrittweite."));
                }
                return f;
            }
        }
    }
    (void)hat_zahl;
    return f;
}

static int sammeln(struct dom_node* n, struct dom_node* ausl, struct dom_node** liste, int max, int z) {
    for (struct dom_node* k = n->erstes_kind; k; k = k->naechstes_geschwister) {
        if (k->typ != DOM_ELEMENT) continue;
        if (val_pruefbar(k) && form_formular_von(k) == ausl && val_flags(k, 0, 0)) { if (z < max) liste[z] = k; z++; }
        z = sammeln(k, ausl, liste, max, z);
    }
    return z;
}
int val_formular(struct dom_node* form, struct dom_node* ausloeser, struct dom_node** liste, int max) {
    (void)ausloeser;
    if (!form || A(form, "novalidate") || (ausloeser && A(ausloeser, "formnovalidate"))) return 0;
    struct dom_node* w = wurzel(form);
    int z = sammeln(w, form, liste, max, 0);
    return z;
}

/* ── Schrittweise Aenderung (Pfeiltasten, stepUp/stepDown) und "jetzt" ── */
#include "rtc.h"
static void civil_von_tage(long long z, long long* y, int* m, int* d) {
    z += 719468; long long era = (z >= 0 ? z : z - 146096) / 146097; long long doe = z - era * 146097;
    long long yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365; long long yy = yoe + era * 400;
    long long doy = doe - (365 * yoe + yoe / 4 - yoe / 100); long long mp = (5 * doy + 2) / 153;
    *d = (int)(doy - (153 * mp + 2) / 5 + 1); *m = (int)(mp < 10 ? mp + 3 : mp - 9); *y = yy + (*m <= 2);
}
static void z2(char* o, int* n, long long v) { o[(*n)++] = (char)('0' + v / 10 % 10); o[(*n)++] = (char)('0' + v % 10); }
static void jahr_an(char* o, int* n, long long y) { char t[12]; int k = 0; if (y < 1000) { for (int i = 0; i < 4 - (y >= 100 ? 3 : y >= 10 ? 2 : 1); i++) o[(*n)++] = '0'; } while (y) { t[k++] = (char)('0' + y % 10); y /= 10; } while (k) o[(*n)++] = t[--k]; }
static void datum_an(char* o, int* n, long long tage) { long long y; int m, d; civil_von_tage(tage, &y, &m, &d); jahr_an(o, n, y); o[(*n)++] = '-'; z2(o, n, m); o[(*n)++] = '-'; z2(o, n, d); }
static void zeit_an(char* o, int* n, long long s, int mit_sek) { z2(o, n, s / 3600 % 24); o[(*n)++] = ':'; z2(o, n, s / 60 % 60); if (mit_sek) { o[(*n)++] = ':'; z2(o, n, s % 60); } }
/* Einheiten-Wert des Typs als Text */
static void einheit_text(const char* t, double v, int mit_sek, char* o) {
    int n = 0;
    if (gleich_ci(t, "date")) datum_an(o, &n, (long long)v);
    else if (gleich_ci(t, "month")) { long long mo = (long long)v; long long y = 1970 + (mo >= 0 ? mo / 12 : -((-mo + 11) / 12)); int m = (int)(mo - (y - 1970) * 12); jahr_an(o, &n, y); o[n++] = '-'; z2(o, &n, m + 1); }
    else if (gleich_ci(t, "week")) {
        long long mo = (long long)v * 7;                         /* Montag der Woche */
        long long don = mo + 3; long long y; int m, d; civil_von_tage(don, &y, &m, &d);
        long long j1 = tage_ab_1970(y, 1, 1); int w = (int)((don - j1) / 7 + 1);
        jahr_an(o, &n, y); o[n++] = '-'; o[n++] = 'W'; z2(o, &n, w);
    }
    else if (gleich_ci(t, "time")) zeit_an(o, &n, (long long)v, mit_sek);
    else if (gleich_ci(t, "datetime-local")) { long long tg = (long long)(v / 86400.0); if (v < 0 && (double)tg * 86400.0 > v) tg--; long long s = (long long)(v - (double)tg * 86400.0); datum_an(o, &n, tg); o[n++] = 'T'; zeit_an(o, &n, s, mit_sek); }
    o[n] = 0;
}
int val_ist_zeittyp(struct dom_node* n) { return n && n->typ == DOM_ELEMENT && !strcmp(n->tag, "input") && ist_zeittyp(typ_von(n)); }
int val_jetzt(const char* t, char* out, int max) {
    struct rtc_time r; rtc_read(&r); if (max < 24) return 0;
    long long tg = tage_ab_1970(r.year, r.month, r.day); long long s = r.hours * 3600 + r.minutes * 60 + r.seconds;
    double v;
    if (gleich_ci(t, "date")) v = (double)tg; else if (gleich_ci(t, "month")) v = (double)((r.year - 1970) * 12 + r.month - 1);
    else if (gleich_ci(t, "week")) { long long mo = tg - ((tg % 7 + 7 + 3) % 7); v = (double)(mo / 7); }
    else if (gleich_ci(t, "time")) v = (double)s; else if (gleich_ci(t, "datetime-local")) v = (double)tg * 86400.0 + (double)s; else return 0;
    einheit_text(t, v, 0, out); return 1;
}
int val_schritt(struct dom_node* n, int dir, char* out, int max) {
    if (!n || n->typ != DOM_ELEMENT || strcmp(n->tag, "input") || max < 40) return 0;
    const char* t = typ_von(n); int zahlentyp = gleich_ci(t, "number");
    if (!zahlentyp && !ist_zeittyp(t)) return 0;
    const char* st = A(n, "step"); if (st && gleich_ci(st, "any")) st = 0;
    double schritt = gleich_ci(t, "time") || gleich_ci(t, "datetime-local") ? 60 : 1, sv;
    if (st && zahl_lesen(st, &sv) && sv > 0) schritt = sv;
    const char* v = form_wert_lesen(n); double x = 0; int hat = 0;
    if (v && v[0]) hat = zahlentyp ? zahl_lesen(v, &x) : zeit_wert(t, v, &x);
    double mn = 0, mx = 0; int hmn = 0, hmx = 0; const char* sa = A(n, "min"); const char* sb = A(n, "max");
    if (sa && sa[0]) hmn = zahlentyp ? zahl_lesen(sa, &mn) : zeit_wert(t, sa, &mn);
    if (sb && sb[0]) hmx = zahlentyp ? zahl_lesen(sb, &mx) : zeit_wert(t, sb, &mx);
    if (!hat) {                                              /* leer: Zahl 0, Datum/Zeit jetzt */
        if (!zahlentyp) { char j[40]; if (val_jetzt(t, j, sizeof j) && zeit_wert(t, j, &x)) hat = 1; }
        if (!hat) x = 0;
    }
    double basis = hmn ? mn : 0;
    if (!hmn) { const char* va = A(n, "value"); double b; if (va && va[0] && (zahlentyp ? zahl_lesen(va, &b) : zeit_wert(t, va, &b))) basis = b; }
    double q = (x - basis) / schritt, qr = (double)(long long)(q + (q < 0 ? -0.5 : 0.5)); double neu;
    if ((q - qr) < 1e-7 && (qr - q) < 1e-7) neu = basis + (qr + dir) * schritt;        /* auf dem Raster: eine Stufe weiter */
    else { double fl = (double)(long long)q; if (q < 0 && fl > q) fl -= 1; neu = basis + (dir > 0 ? fl + 1 : fl) * schritt; }   /* neben dem Raster: auf die naechste Stufe */
    if (hmx && neu > mx) { neu = basis + (double)(long long)((mx - basis) / schritt) * schritt; if (neu > mx) neu = mx; }
    if (hmn && neu < mn) neu = mn;
    if (zahlentyp) zahl_text(neu, out, max); else einheit_text(t, neu, schritt < 60 && (gleich_ci(t, "time") || gleich_ci(t, "datetime-local")), out);
    return 1;
}

/* ── Hilfen fuer den Kalender (browser.c) ── */
void val_monat_info(int y, int m, int* erster_wochentag, int* tage) {      /* m = 1..12; Wochentag 0 = Montag */
    long long tg = tage_ab_1970(y, m, 1); *erster_wochentag = (int)(((tg % 7) + 7 + 3) % 7); *tage = tage_im_monat(y, m);
}
void val_format(const char* typ, int y, int m, int d, int hh, int mi, char* out) {
    long long tg = tage_ab_1970(y, m, d); double v;
    if (gleich_ci(typ, "date")) v = (double)tg;
    else if (gleich_ci(typ, "month")) v = (double)((y - 1970) * 12 + m - 1);
    else if (gleich_ci(typ, "week")) { long long mo = tg - ((tg % 7 + 7 + 3) % 7); v = (double)(mo / 7); }
    else if (gleich_ci(typ, "time")) v = (double)(hh * 3600 + mi * 60);
    else v = (double)tg * 86400.0 + hh * 3600.0 + mi * 60.0;
    einheit_text(typ, v, 0, out);
}
/* Wert lesen: y/m/d/hh/mi (nicht vorhandene Teile bleiben unveraendert); 1 = gueltiger Wert */
int val_zerlegen(const char* typ, const char* v, int* y, int* m, int* d, int* hh, int* mi) {
    double x; if (!v || !v[0] || !zeit_wert(typ, v, &x)) return 0;
    if (gleich_ci(typ, "time")) { *hh = (int)(x / 3600) % 24; *mi = (int)(x / 60) % 60; return 1; }
    if (gleich_ci(typ, "month")) { long long mo = (long long)x; long long yy = 1970 + (mo >= 0 ? mo / 12 : -((-mo + 11) / 12)); *y = (int)yy; *m = (int)(mo - (yy - 1970) * 12) + 1; *d = 1; return 1; }
    long long tg = (long long)(x); if (gleich_ci(typ, "datetime-local")) { tg = (long long)(x / 86400.0); if (x < 0 && (double)tg * 86400.0 > x) tg--; long long s = (long long)(x - (double)tg * 86400.0); *hh = (int)(s / 3600); *mi = (int)(s / 60 % 60); }
    else if (gleich_ci(typ, "week")) tg = (long long)x * 7;
    long long yy; int mm, dd; civil_von_tage(tg, &yy, &mm, &dd); *y = (int)yy; *m = mm; *d = dd; return 1;
}
