/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * batch.c — Batchdateien (.BAT / .CMD)
 *
 * Zeilenweiser Interpreter. Er laeuft NICHT in einer Schleife, sondern wird
 * von batch_tick() (Hauptschleife) in kleinen Schritten vorangetrieben:
 *   - die Oberflaeche bleibt bedienbar,
 *   - Rueckfragen der Warnstufen/Kontenrechte (asynchron) werden abgewartet,
 *   - Esc bricht jede Batchdatei ab.
 *
 * Alles, was nicht Batch-eigen ist (dir, del, copy, ...), geht unveraendert
 * durch die Eingabeaufforderung — damit gelten dort auch Warnstufen und
 * Kontenrechte genau wie bei Handeingabe.
 *
 * Bekannte Grenzen (bewusst, siehe BATCH_STATUS.md):
 *   - keine Klammerbloecke ( ... ) und kein "else"
 *   - kein "for /f", "setlocal" ist wirkungslos, Variablen sind global
 *   - %ERRORLEVEL% ist eine Naeherung (siehe shell_errorlevel in shell.c)
 */

#include "batch.h"
#include "shell.h"
#include "vfs.h"
#include "wm.h"
#include "string.h"

#define B_CTX    12
#define B_SLOTS  4
#define B_DATEI  16384
#define B_ZEILE  256
#define B_VARS   32
#define B_FQ     32

struct ctx {
    char* buf;
    int   len;
    int   pos;
    int   slot;             /* -1 = Unterprogramm (call :marke) */
    char  arg[10][64];      /* %0..%9 */
    char  alle[200];        /* %* */
};

static struct ctx stk[B_CTX];
static int  tiefe = 0;
static char puffer[B_SLOTS][B_DATEI];
static int  slots_belegt = 0;

static int  echo_an = 1;
static int  warte_taste = 0;
static unsigned zufall = 12345;

static char v_name[B_VARS][32];
static char v_wert[B_VARS][128];
static int  v_n = 0;

/* Warteschlange fuer "for": die Rumpfzeilen laufen nacheinander */
static char fq[B_FQ][B_ZEILE];
static int  fq_n = 0, fq_i = 0, fq_tiefe = 0;

/* ─── kleine Helfer ─── */

static char kl(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }

static int gleich_ci(const char* a, const char* b) {
    while (*a && *b) { if (kl(*a) != kl(*b)) return 0; a++; b++; }
    return *a == *b;
}

static void kopie(char* d, int max, const char* s) {
    int i = 0;
    while (s[i] && i < max - 1) { d[i] = s[i]; i++; }
    d[i] = 0;
}

static void anhaengen(char* d, int max, const char* s) {
    int i = (int)strlen(d);
    while (*s && i < max - 1) d[i++] = *s++;
    d[i] = 0;
}

static int ist_leer(char c) { return c == ' ' || c == '\t'; }

static const char* ueberspringe(const char* p) {
    while (ist_leer(*p)) p++;
    return p;
}

static int zahl_lesen(const char* s) {
    s = ueberspringe(s);
    int neg = 0, v = 0;
    if (*s == '-') { neg = 1; s++; }
    while (*s >= '0' && *s <= '9') { v = v * 10 + (*s - '0'); s++; }
    return neg ? -v : v;
}

static void zahl_text(int v, char* out) {
    char t[16]; int n = 0, neg = 0;
    unsigned u;
    if (v < 0) { neg = 1; u = (unsigned)(-v); } else u = (unsigned)v;
    if (u == 0) t[n++] = '0';
    while (u > 0) { t[n++] = (char)('0' + u % 10); u /= 10; }
    int p = 0;
    if (neg) out[p++] = '-';
    while (n > 0) out[p++] = t[--n];
    out[p] = 0;
}

/* Wort bis zum naechsten Leerzeichen; Rueckgabe: Zeiger hinter Wort + Leerzeichen */
static const char* wort(const char* s, char* w, int max) {
    s = ueberspringe(s);
    int i = 0;
    while (*s && !ist_leer(*s)) { if (i < max - 1) w[i++] = *s; s++; }
    w[i] = 0;
    return ueberspringe(s);
}

/* Teil, wie er geschrieben wurde: "..." mit Leerzeichen bleibt ein Stueck.
 * stopp_gleich: bei "==" enden (fuer if a==b). */
static const char* stueck(const char* s, char* w, int max, int stopp_gleich) {
    s = ueberspringe(s);
    int i = 0;
    if (*s == '"') {
        if (i < max - 1) w[i++] = *s;
        s++;
        while (*s && *s != '"') { if (i < max - 1) w[i++] = *s; s++; }
        if (*s == '"') { if (i < max - 1) w[i++] = *s; s++; }
    } else {
        while (*s && !ist_leer(*s)) {
            if (stopp_gleich && s[0] == '=' && s[1] == '=') break;
            if (i < max - 1) w[i++] = *s;
            s++;
        }
    }
    w[i] = 0;
    return ueberspringe(s);
}

static void ohne_anfuehrung(char* s) {
    int n = (int)strlen(s);
    if (n >= 2 && s[0] == '"' && s[n - 1] == '"') {
        for (int i = 0; i < n - 2; i++) s[i] = s[i + 1];
        s[n - 2] = 0;
    }
}

static void rechts_kuerzen(char* s) {
    int n = (int)strlen(s);
    while (n > 0 && (ist_leer(s[n - 1]) || s[n - 1] == '\r')) s[--n] = 0;
}

/* ─── Variablen ─── */

static int var_suche(const char* name) {
    for (int i = 0; i < v_n; i++) if (gleich_ci(v_name[i], name)) return i;
    return -1;
}

static const char* var_wert(const char* name) {
    int i = var_suche(name);
    return i >= 0 ? v_wert[i] : 0;
}

static int var_setzen(const char* name, const char* wert) {
    int i = var_suche(name);
    if (!wert[0]) {                       /* loeschen */
        if (i >= 0) {
            v_n--;
            if (i != v_n) { kopie(v_name[i], 32, v_name[v_n]); kopie(v_wert[i], 128, v_wert[v_n]); }
        }
        return 1;
    }
    if (i < 0) {
        if (v_n >= B_VARS) return 0;
        i = v_n++;
        kopie(v_name[i], 32, name);
    }
    kopie(v_wert[i], 128, wert);
    return 1;
}

/* ─── Pfadteile fuer %~dp0 usw. ─── */

static void pfadteile(const char* v, int d, int p, int n, int x, int f, char* out, int max) {
    out[0] = 0;
    if (f) { shell_pfad_aufloesen(v, out); return; }
    int len = (int)strlen(v);
    int start = 0;
    if (len >= 2 && v[1] == ':') start = 2;
    int letzter = -1, punkt = -1;
    for (int i = start; i < len; i++) {
        if (v[i] == '\\' || v[i] == '/') { letzter = i; punkt = -1; }
        else if (v[i] == '.') punkt = i;
    }
    char t[260];
    if (d && start == 2) { t[0] = v[0]; t[1] = ':'; t[2] = 0; anhaengen(out, max, t); }
    if (p && letzter >= 0) {
        int k = 0;
        for (int i = start; i <= letzter && k < 258; i++) t[k++] = v[i];
        t[k] = 0;
        anhaengen(out, max, t);
    }
    int ns = letzter + 1;
    if (ns < start) ns = start;
    int ne = (punkt >= 0) ? punkt : len;
    if (n) {
        int k = 0;
        for (int i = ns; i < ne && k < 258; i++) t[k++] = v[i];
        t[k] = 0;
        anhaengen(out, max, t);
    }
    if (x && punkt >= 0) {
        int k = 0;
        for (int i = punkt; i < len && k < 258; i++) t[k++] = v[i];
        t[k] = 0;
        anhaengen(out, max, t);
    }
}

/* ─── %-Ersetzung ─── */

static int name_zeichen(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
}

static void expandieren(const struct ctx* c, const char* in, char* out, int max) {
    int o = 0, i = 0;
    out[0] = 0;
#define ANF(s) do { const char* _s = (s); while (*_s && o < max - 1) out[o++] = *_s++; out[o] = 0; } while (0)
    while (in[i] && o < max - 1) {
        if (in[i] != '%') { out[o++] = in[i++]; out[o] = 0; continue; }
        char n1 = in[i + 1];
        if (n1 == '%') { out[o++] = '%'; out[o] = 0; i += 2; continue; }
        if (n1 >= '0' && n1 <= '9') { ANF(c->arg[n1 - '0']); i += 2; continue; }
        if (n1 == '*') { ANF(c->alle); i += 2; continue; }
        if (n1 == '~') {
            int j = i + 2, d = 0, p = 0, n = 0, x = 0, f = 0, buchst = 0;
            while (in[j] && !(in[j] >= '0' && in[j] <= '9')) {
                char b = kl(in[j]);
                if (b == 'd') d = 1; else if (b == 'p') p = 1; else if (b == 'n') n = 1;
                else if (b == 'x') x = 1; else if (b == 'f') f = 1; else break;
                buchst++; j++;
            }
            if (in[j] >= '0' && in[j] <= '9') {
                char t[260], u[260];
                kopie(t, sizeof t, c->arg[in[j] - '0']);
                if (!buchst) { ohne_anfuehrung(t); ANF(t); }
                else { ohne_anfuehrung(t); pfadteile(t, d, p, n, x, f, u, sizeof u); ANF(u); }
                i = j + 1;
                continue;
            }
            out[o++] = '%'; out[o] = 0; i++;
            continue;
        }
        /* %NAME% */
        int k = i + 1;
        while (name_zeichen(in[k])) k++;
        if (k > i + 1 && in[k] == '%') {
            char nm[40]; int l = k - i - 1;
            if (l > 38) l = 38;
            for (int q = 0; q < l; q++) nm[q] = in[i + 1 + q];
            nm[l] = 0;
            if (gleich_ci(nm, "errorlevel")) { char t[16]; zahl_text(shell_errorlevel, t); ANF(t); }
            else if (gleich_ci(nm, "cd")) { ANF(shell_aktueller_pfad()); }
            else if ((gleich_ci(nm, "temp") || gleich_ci(nm, "tmp")) && !var_wert(nm)) { ANF("C:\\TEMP"); }   /* tempordner.h; mit set ueberschreibbar */
            else if (gleich_ci(nm, "random")) {
                zufall = zufall * 1103515245u + 12345u;
                char t[16]; zahl_text((int)((zufall >> 16) & 0x7FFF), t); ANF(t);
            } else { const char* w = var_wert(nm); if (w) ANF(w); }
            i = k + 1;
            continue;
        }
        out[o++] = '%'; out[o] = 0; i++;
    }
#undef ANF
}

/* ─── Ausdruecke fuer set /a ─── */

static const char* ep;
static int ep_fehler;
static long ausdruck(void);

static void ep_skip(void) { while (ist_leer(*ep)) ep++; }

static long atom(void) {
    ep_skip();
    if (*ep == '(') { ep++; long v = ausdruck(); ep_skip(); if (*ep == ')') ep++; else ep_fehler = 1; return v; }
    if (*ep == '-') { ep++; return -atom(); }
    if (*ep == '+') { ep++; return atom(); }
    if (*ep >= '0' && *ep <= '9') {
        long v = 0;
        while (*ep >= '0' && *ep <= '9') { v = v * 10 + (*ep - '0'); ep++; }
        return v;
    }
    if (name_zeichen(*ep)) {
        char nm[40]; int l = 0;
        while (name_zeichen(*ep)) { if (l < 38) nm[l++] = *ep; ep++; }
        nm[l] = 0;
        const char* w = var_wert(nm);
        return w ? zahl_lesen(w) : 0;
    }
    ep_fehler = 1;
    return 0;
}

static long punkt(void) {
    long v = atom();
    for (;;) {
        ep_skip();
        char o = *ep;
        if (o != '*' && o != '/' && o != '%') return v;
        ep++;
        long r = atom();
        if (o == '*') v *= r;
        else if (r == 0) { ep_fehler = 2; return 0; }
        else if (o == '/') v /= r;
        else v %= r;
    }
}

static long ausdruck(void) {
    long v = punkt();
    for (;;) {
        ep_skip();
        char o = *ep;
        if (o != '+' && o != '-') return v;
        ep++;
        long r = punkt();
        v = (o == '+') ? v + r : v - r;
    }
}

/* ─── Kontext-Verwaltung ─── */

static void ende_ausgabe(void) {
    if (shell_fenster_id() >= 0) shell_prompt_zeigen();
}

static void ctx_pop(void) {
    if (tiefe <= 0) return;
    tiefe--;
    if (stk[tiefe].slot >= 0 && slots_belegt > 0) slots_belegt--;
    if (fq_n > 0 && tiefe < fq_tiefe) { fq_n = fq_i = 0; }
    if (tiefe == 0) { fq_n = fq_i = 0; warte_taste = 0; ende_ausgabe(); }
}

static void alles_beenden(void) {
    tiefe = 0; slots_belegt = 0; fq_n = fq_i = 0; warte_taste = 0;
}

static void fehler(const char* text, const char* zeile) {
    shell_ausgabe_zeile(text);
    if (zeile && zeile[0]) { shell_ausgabe("  Zeile: "); shell_ausgabe_zeile(zeile); }
    shell_errorlevel = 1;
}

static void abbruch(const char* text, const char* zeile) {
    fehler(text, zeile);
    shell_ausgabe_zeile("Batchdatei abgebrochen.");
    alles_beenden();
    ende_ausgabe();
}

static void args_eintragen(struct ctx* c, const char* args) {
    for (int i = 1; i < 10; i++) c->arg[i][0] = 0;
    kopie(c->alle, sizeof c->alle, args ? args : "");
    const char* p = args ? args : "";
    for (int i = 1; i < 10; i++) {
        p = ueberspringe(p);
        if (!*p) break;
        int n = 0;
        if (*p == '"') {
            c->arg[i][n++] = *p++;
            while (*p && *p != '"' && n < 62) c->arg[i][n++] = *p++;
            if (*p == '"') { c->arg[i][n++] = '"'; p++; }
            while (*p && !ist_leer(*p)) p++;
        } else {
            while (*p && !ist_leer(*p) && *p != ',' && *p != ';') { if (n < 63) c->arg[i][n++] = *p; p++; }
            if (*p == ',' || *p == ';') p++;
        }
        c->arg[i][n] = 0;
    }
}

/* Marke suchen; setzt *pos hinter die Markenzeile */
static int marke_suchen(const struct ctx* c, const char* name, int* pos) {
    char ziel[64];
    while (*name == ':') name++;
    int n = 0;
    while (name[n] && !ist_leer(name[n]) && n < 62) { ziel[n] = name[n]; n++; }
    ziel[n] = 0;
    int i = 0;
    while (i < c->len) {
        int z0 = i;
        while (i < c->len && c->buf[i] != '\n') i++;
        int z1 = i;
        if (i < c->len) i++;
        int p = z0;
        while (p < z1 && ist_leer(c->buf[p])) p++;
        if (p < z1 && c->buf[p] == ':' && !(p + 1 < z1 && c->buf[p + 1] == ':')) {
            p++;
            while (p < z1 && ist_leer(c->buf[p])) p++;
            char m[64]; int k = 0;
            while (p < z1 && !ist_leer(c->buf[p]) && c->buf[p] != '\r' && k < 62) m[k++] = c->buf[p++];
            m[k] = 0;
            if (gleich_ci(m, ziel)) { *pos = i; return 1; }
        }
    }
    return 0;
}

/* Datei laden und als neuen Kontext ablegen */
static int datei_push(const char* pfad, const char* args) {
    if (tiefe >= B_CTX || slots_belegt >= B_SLOTS) {
        shell_ausgabe_zeile("Zu viele ineinander aufgerufene Batchdateien.");
        shell_errorlevel = 1;
        return -1;
    }
    int fd = vfs_open(pfad);
    if (fd < 0) {
        shell_ausgabe("Datei nicht gefunden: ");
        shell_ausgabe_zeile(pfad);
        shell_errorlevel = 1;
        return -1;
    }
    char* b = puffer[slots_belegt];
    int len = 0, r;
    while (len < B_DATEI && (r = vfs_read(fd, b + len, (size_t)(B_DATEI - len))) > 0) len += r;
    int zu_gross = 0;
    if (len >= B_DATEI) {
        char probe;
        if (vfs_read(fd, &probe, 1) > 0) zu_gross = 1;
    }
    vfs_close(fd);
    if (zu_gross) {
        shell_ausgabe_zeile("Batchdatei zu gross (hoechstens 16 KB).");
        shell_errorlevel = 1;
        return -1;
    }
    struct ctx* c = &stk[tiefe];
    c->buf = b; c->len = len; c->pos = 0; c->slot = slots_belegt;
    kopie(c->arg[0], sizeof c->arg[0], pfad);
    args_eintragen(c, args);
    slots_belegt++;
    tiefe++;
    return 0;
}

/* ─── Platzhalter fuer for ─── */

static int passt(const char* m, const char* s) {
    if (!*m) return !*s;
    if (*m == '*') {
        for (;;) { if (passt(m + 1, s)) return 1; if (!*s) return 0; s++; }
    }
    if (!*s) return 0;
    if (*m == '?' || kl(*m) == kl(*s)) return passt(m + 1, s + 1);
    return 0;
}

static void fq_ablegen(const char* rumpf, char var, const char* item) {
    if (fq_n >= B_FQ) return;
    char* d = fq[fq_n];
    int o = 0;
    for (int i = 0; rumpf[i] && o < B_ZEILE - 1; i++) {
        if (rumpf[i] == '%' && rumpf[i + 1] == var) {
            for (int k = 0; item[k] && o < B_ZEILE - 1; k++) d[o++] = item[k];
            i++;
        } else d[o++] = rumpf[i];
    }
    d[o] = 0;
    fq_n++;
}

static void for_aufbauen(const char* r, const char* zeile) {
    r = ueberspringe(r);
    int lflag = 0;
    if (r[0] == '/' && kl(r[1]) == 'l') { lflag = 1; r = ueberspringe(r + 2); }
    else if (r[0] == '/') { fehler("for: diese Form wird nicht unterstuetzt (nur 'for %%x in (...)' und 'for /l').", zeile); return; }
    if (fq_i < fq_n) { fehler("for darf nicht verschachtelt werden.", zeile); return; }
    if (r[0] != '%' || !r[1]) { fehler("for: Syntax: for %%x in (Liste) do Befehl", zeile); return; }
    char var = r[1];
    r = ueberspringe(r + 2);
    char w[8];
    r = wort(r, w, sizeof w);
    if (!gleich_ci(w, "in") || *r != '(') { fehler("for: Syntax: for %%x in (Liste) do Befehl", zeile); return; }
    r++;
    char liste[200]; int ln = 0;
    while (*r && *r != ')') { if (ln < 198) liste[ln++] = *r; r++; }
    liste[ln] = 0;
    if (*r != ')') { fehler("for: ')' fehlt.", zeile); return; }
    r = ueberspringe(r + 1);
    r = wort(r, w, sizeof w);
    if (!gleich_ci(w, "do") || !*r) { fehler("for: 'do Befehl' fehlt.", zeile); return; }
    const char* rumpf = r;

    fq_n = fq_i = 0;
    fq_tiefe = tiefe;
    if (lflag) {
        int a = zahl_lesen(liste);
        const char* p = liste;
        while (*p && *p != ',') p++;
        int s = (*p == ',') ? zahl_lesen(++p) : 1;
        while (*p && *p != ',') p++;
        int e = (*p == ',') ? zahl_lesen(p + 1) : a;
        if (s == 0) { fehler("for /l: Schrittweite 0.", zeile); return; }
        for (int v = a; (s > 0 ? v <= e : v >= e); v += s) {
            if (fq_n >= B_FQ) { shell_ausgabe_zeile("for: nur die ersten 32 Durchlaeufe."); break; }
            char t[16]; zahl_text(v, t);
            fq_ablegen(rumpf, var, t);
        }
        return;
    }
    const char* p = liste;
    while (*p) {
        while (*p == ' ' || *p == '\t' || *p == ',' || *p == ';') p++;
        if (!*p) break;
        char item[128]; int n = 0;
        while (*p && *p != ' ' && *p != '\t' && *p != ',' && *p != ';') { if (n < 126) item[n++] = *p; p++; }
        item[n] = 0;
        int platz = 0;
        for (int i = 0; item[i]; i++) if (item[i] == '*' || item[i] == '?') platz = 1;
        if (!platz) {
            if (fq_n >= B_FQ) { shell_ausgabe_zeile("for: nur die ersten 32 Eintraege."); break; }
            fq_ablegen(rumpf, var, item);
            continue;
        }
        /* Platzhalter: Ordner + Muster trennen */
        int sl = -1;
        for (int i = 0; item[i]; i++) if (item[i] == '\\' || item[i] == '/') sl = i;
        char vorn[128]; char muster[64];
        for (int i = 0; i <= sl; i++) vorn[i] = item[i];
        vorn[sl + 1] = 0;
        kopie(muster, sizeof muster, item + sl + 1);
        char dirpfad[260];
        if (sl >= 0) {
            char tmp[128]; kopie(tmp, sizeof tmp, vorn);
            shell_pfad_aufloesen(tmp, dirpfad);
        } else {
            kopie(dirpfad, sizeof dirpfad, shell_aktueller_pfad());
        }
        int dh = vfs_opendir(dirpfad);
        if (dh < 0) continue;
        struct vfs_dirent e;
        while (vfs_readdir(dh, &e) == 0) {
            if (e.attributes & VFS_ATTR_DIRECTORY) continue;
            if (!passt(muster, e.name)) continue;
            if (fq_n >= B_FQ) { shell_ausgabe_zeile("for: nur die ersten 32 Treffer."); break; }
            char voll[200];
            kopie(voll, sizeof voll, vorn);
            anhaengen(voll, sizeof voll, e.name);
            fq_ablegen(rumpf, var, voll);
        }
        vfs_closedir(dh);
    }
}

/* ─── if ─── */

static void zeile_ausfuehren(char* z);

static void if_ausfuehren(const char* r, const char* zeile) {
    int ci = 0, nicht = 0, wahr = 0;
    r = ueberspringe(r);
    if (r[0] == '/' && kl(r[1]) == 'i' && (ist_leer(r[2]) || !r[2])) { ci = 1; r = ueberspringe(r + 2); }
    char w[64];
    const char* q = wort(r, w, sizeof w);
    if (gleich_ci(w, "not")) { nicht = 1; r = q; }
    q = wort(r, w, sizeof w);
    if (gleich_ci(w, "exist")) {
        char t[200], pf[260];
        r = stueck(q, t, sizeof t, 0);
        ohne_anfuehrung(t);
        shell_pfad_aufloesen(t, pf);
        wahr = t[0] && vfs_exists(pf);
    } else if (gleich_ci(w, "defined")) {
        char t[64];
        r = wort(q, t, sizeof t);
        wahr = var_suche(t) >= 0;
    } else if (gleich_ci(w, "errorlevel")) {
        char t[16];
        r = wort(q, t, sizeof t);
        wahr = shell_errorlevel >= zahl_lesen(t);
    } else {
        char t1[128], t2[128], op[8];
        r = stueck(r, t1, sizeof t1, 1);
        int num = 1, o = 0;
        if (r[0] == '=' && r[1] == '=') { o = 0; r = ueberspringe(r + 2); num = 0; }
        else {
            r = wort(r, op, sizeof op);
            if (gleich_ci(op, "equ")) o = 1; else if (gleich_ci(op, "neq")) o = 2;
            else if (gleich_ci(op, "lss")) o = 3; else if (gleich_ci(op, "leq")) o = 4;
            else if (gleich_ci(op, "gtr")) o = 5; else if (gleich_ci(op, "geq")) o = 6;
            else { fehler("if: Syntax: if [not] exist|defined|errorlevel ... | a==b | a equ b", zeile); return; }
        }
        r = stueck(r, t2, sizeof t2, 0);
        if (!num) {
            wahr = ci ? gleich_ci(t1, t2) : (strcmp(t1, t2) == 0);
        } else {
            int a = zahl_lesen(t1), b = zahl_lesen(t2);
            switch (o) {
                case 1: wahr = a == b; break; case 2: wahr = a != b; break;
                case 3: wahr = a < b;  break; case 4: wahr = a <= b; break;
                case 5: wahr = a > b;  break; default: wahr = a >= b; break;
            }
        }
    }
    if (nicht) wahr = !wahr;
    if (!*r) return;
    if (!wahr) return;
    char kopiert[B_ZEILE];
    kopie(kopiert, sizeof kopiert, r);
    zeile_ausfuehren(kopiert);
}

/* ─── set ─── */

static void set_ausfuehren(const char* r, const char* zeile) {
    r = ueberspringe(r);
    if (!*r) {
        for (int i = 0; i < v_n; i++) {
            shell_ausgabe(v_name[i]); shell_ausgabe("="); shell_ausgabe_zeile(v_wert[i]);
        }
        return;
    }
    if (r[0] == '/' && kl(r[1]) == 'p') { fehler("set /p wird nicht unterstuetzt.", zeile); return; }
    if (r[0] == '/' && kl(r[1]) == 'a') {
        ep = r + 2;
        for (;;) {
            ep_skip();
            char nm[40]; int l = 0;
            while (name_zeichen(*ep)) { if (l < 38) nm[l++] = *ep; ep++; }
            nm[l] = 0;
            ep_skip();
            char op = 0;
            if ((*ep == '+' || *ep == '-' || *ep == '*' || *ep == '/' || *ep == '%') && ep[1] == '=') { op = *ep; ep += 2; }
            else if (*ep == '=') ep++;
            else { fehler("set /a: Syntax: set /a NAME=Ausdruck", zeile); return; }
            ep_fehler = 0;
            long v = ausdruck();
            if (ep_fehler == 2) { fehler("Division durch Null.", zeile); return; }
            if (ep_fehler || !l) { fehler("set /a: Ausdruck nicht lesbar.", zeile); return; }
            if (op) {
                const char* alt = var_wert(nm);
                long a = alt ? zahl_lesen(alt) : 0;
                if (op == '+') v = a + v; else if (op == '-') v = a - v; else if (op == '*') v = a * v;
                else if (v == 0) { fehler("Division durch Null.", zeile); return; }
                else if (op == '/') v = a / v; else v = a % v;
            }
            char t[16]; zahl_text((int)v, t);
            if (!var_setzen(nm, t)) { fehler("Zu viele Variablen (hoechstens 32).", zeile); return; }
            ep_skip();
            if (*ep == ',') { ep++; continue; }
            break;
        }
        return;
    }
    char buf[200];
    kopie(buf, sizeof buf, r);
    if (buf[0] == '"') { ohne_anfuehrung(buf); }
    char* gl = buf;
    while (*gl && *gl != '=') gl++;
    if (!*gl) {                          /* set NAME -> alle mit diesem Anfang */
        int n = 0, l = (int)strlen(buf);
        for (int i = 0; i < v_n; i++) {
            int ok = 1;
            for (int k = 0; k < l; k++) if (kl(v_name[i][k]) != kl(buf[k])) { ok = 0; break; }
            if (ok) { shell_ausgabe(v_name[i]); shell_ausgabe("="); shell_ausgabe_zeile(v_wert[i]); n++; }
        }
        if (!n) { shell_ausgabe("Umgebungsvariable "); shell_ausgabe(buf); shell_ausgabe_zeile(" nicht definiert."); shell_errorlevel = 1; }
        return;
    }
    *gl = 0;
    if (!buf[0]) { fehler("set: Variablenname fehlt.", zeile); return; }
    if (!var_setzen(buf, gl + 1)) fehler("Zu viele Variablen (hoechstens 32).", zeile);
}

/* ─── eine (schon ersetzte) Zeile ausfuehren ─── */

static int ci_anfang(const char* s, const char* w) {
    int n = (int)strlen(w);
    for (int i = 0; i < n; i++) if (kl(s[i]) != kl(w[i])) return 0;
    return 1;
}

static void zeile_ausfuehren(char* z) {
    z = (char*)ueberspringe(z);
    rechts_kuerzen(z);
    int stumm = 0;
    while (*z == '@') { stumm = 1; z = (char*)ueberspringe(z + 1); }
    if (!*z) return;
    if (z[0] == ':') return;                          /* Marke / :: Kommentar */
    if (echo_an && !stumm) shell_ausgabe_prompt_zeile(z);

    if (z[0] == '(' || z[0] == ')' || ci_anfang(z, "else ")) {
        abbruch("Klammerbloecke und 'else' werden nicht unterstuetzt.", z);
        return;
    }
    int zl = (int)strlen(z);
    if (zl > 0 && z[zl - 1] == '(') {
        abbruch("Klammerbloecke werden nicht unterstuetzt.", z);
        return;
    }

    char w[64];
    const char* r;
    /* echo. echo: echo/ */
    if (ci_anfang(z, "echo") && (z[4] == '.' || z[4] == ':' || z[4] == '/')) {
        char t[B_ZEILE] = "echo ";
        anhaengen(t, sizeof t, z + 5);
        int umleitung = 0;
        for (int i = 5; t[i]; i++) if (t[i] == '>') umleitung = 1;
        if (umleitung) { shell_zeile_ausfuehren(t); }
        else shell_ausgabe_zeile(z + 5);
        return;
    }
    r = wort(z, w, sizeof w);

    if (gleich_ci(w, "rem")) return;
    if (gleich_ci(w, "setlocal") || gleich_ci(w, "endlocal")) return;

    if (gleich_ci(w, "echo")) {
        if (!*r) { shell_ausgabe_zeile(echo_an ? "ECHO ist ein." : "ECHO ist aus."); return; }
        if (gleich_ci(r, "on")) { echo_an = 1; return; }
        if (gleich_ci(r, "off")) { echo_an = 0; return; }
        int umleitung = 0;
        for (int i = 0; r[i]; i++) if (r[i] == '>') umleitung = 1;
        if (umleitung) { shell_zeile_ausfuehren(z); return; }
        shell_ausgabe_zeile(r);
        return;
    }
    if (gleich_ci(w, "goto")) {
        if (!*r) { abbruch("goto: Sprungmarke fehlt.", z); return; }
        struct ctx* c = &stk[tiefe - 1];
        char m[64]; wort(r, m, sizeof m);
        const char* mm = m; while (*mm == ':') mm++;
        if (gleich_ci(mm, "eof")) { ctx_pop(); return; }
        int pos;
        if (!marke_suchen(c, m, &pos)) { abbruch("Die Sprungmarke wurde nicht gefunden.", z); return; }
        c->pos = pos;
        if (fq_n > 0 && tiefe == fq_tiefe) fq_n = fq_i = 0;
        return;
    }
    if (gleich_ci(w, "set")) { set_ausfuehren(r, z); return; }
    if (gleich_ci(w, "if")) { if_ausfuehren(r, z); return; }
    if (gleich_ci(w, "for")) { for_aufbauen(r, z); return; }
    if (gleich_ci(w, "shift")) {
        struct ctx* c = &stk[tiefe - 1];
        for (int i = 0; i < 9; i++) kopie(c->arg[i], sizeof c->arg[i], c->arg[i + 1]);
        c->arg[9][0] = 0;
        return;
    }
    if (gleich_ci(w, "pause")) {
        if (!*r) shell_ausgabe("Weiter mit beliebiger Taste . . . ");
        warte_taste = 1;
        return;
    }
    if (gleich_ci(w, "title")) {
        if (shell_fenster_id() >= 0) wm_set_title(shell_fenster_id(), r);
        return;
    }
    if (gleich_ci(w, "exit")) {
        char o[16];
        const char* r2 = wort(r, o, sizeof o);
        if (gleich_ci(o, "/b")) {
            shell_errorlevel = *r2 ? zahl_lesen(r2) : 0;
            ctx_pop();
            return;
        }
        shell_zeile_ausfuehren(z);                       /* schliesst das Fenster */
        return;
    }
    if (gleich_ci(w, "call")) {
        if (!*r) { fehler("call: Datei oder :Marke fehlt.", z); return; }
        if (r[0] == ':') {
            struct ctx* c = &stk[tiefe - 1];
            char m[64];
            const char* rest = wort(r, m, sizeof m);
            int pos;
            if (tiefe >= B_CTX) { fehler("Zu viele ineinander aufgerufene Unterprogramme.", z); return; }
            if (!marke_suchen(c, m, &pos)) { fehler("Die Sprungmarke wurde nicht gefunden.", z); return; }
            struct ctx* n = &stk[tiefe];
            n->buf = c->buf; n->len = c->len; n->pos = pos; n->slot = -1;
            kopie(n->arg[0], sizeof n->arg[0], m);
            args_eintragen(n, rest);
            tiefe++;
            return;
        }
        shell_zeile_ausfuehren(r);
        return;
    }
    if (gleich_ci(w, "start")) {
        if (!*r) { fehler("start: Datei fehlt.", z); return; }
        char t[200], pf[260];
        const char* rest = stueck(r, t, sizeof t, 0);
        (void)rest;
        ohne_anfuehrung(t);
        shell_pfad_aufloesen(t, pf);
        extern void explorer_datei_oeffnen(const char* voller_pfad, const char* name);
        if (vfs_exists(pf)) explorer_datei_oeffnen(pf, t);
        else { char b[B_ZEILE] = "run "; anhaengen(b, sizeof b, r); shell_zeile_ausfuehren(b); }
        return;
    }
    /* alles andere: die Eingabeaufforderung (inkl. Warnstufen/Rechte) */
    shell_zeile_ausfuehren(z);
}

/* ─── Schritt, Takt, Eingabe ─── */

static void schritt(void) {
    char z[B_ZEILE];
    if (fq_i < fq_n && tiefe == fq_tiefe) {
        kopie(z, sizeof z, fq[fq_i++]);
        zeile_ausfuehren(z);
        return;
    }
    if (tiefe == 0) return;
    struct ctx* c = &stk[tiefe - 1];
    if (c->pos >= c->len) { ctx_pop(); return; }
    char roh[B_ZEILE];
    int n = 0;
    while (c->pos < c->len && c->buf[c->pos] != '\n') {
        if (n < B_ZEILE - 1) roh[n++] = c->buf[c->pos];
        c->pos++;
    }
    if (c->pos < c->len) c->pos++;
    roh[n] = 0;
    rechts_kuerzen(roh);
    expandieren(c, roh, z, sizeof z);
    zeile_ausfuehren(z);
}

void batch_tick(void) {
    if (tiefe <= 0) return;
    if (shell_fenster_id() < 0) { batch_abbrechen_still(); return; }
    for (int n = 0; n < 20; n++) {
        if (tiefe <= 0 || warte_taste || shell_async_offen()) break;
        schritt();
    }
}

int batch_aktiv(void) { return tiefe > 0; }

void batch_taste(char c) {
    if (tiefe <= 0) return;
    if (c == 0x1B || c == 0x03) {
        shell_ausgabe_zeile("");
        shell_ausgabe_zeile("Batchvorgang abgebrochen.");
        alles_beenden();
        ende_ausgabe();
        return;
    }
    if (warte_taste) {
        warte_taste = 0;
        shell_ausgabe_zeile("");
    }
}

void batch_abbrechen_still(void) {
    alles_beenden();
    v_n = 0;
}

void batch_starten(const char* pfad, const char* args) {
    int oberste = (tiefe == 0);
    if (oberste) { echo_an = 1; fq_n = fq_i = 0; warte_taste = 0; shell_errorlevel = 0; }
    int r = datei_push(pfad, args ? args : "");
    if (r != 0 && oberste) tiefe = 0;
}

void batch_datei_im_fenster(const char* pfad) {
    shell_open();
    if (batch_aktiv()) return;
    int sl = -1;
    for (int i = 0; pfad[i]; i++) if (pfad[i] == '\\') sl = i;
    if (sl >= 0) {
        char dir[260];
        int n = 0;
        for (int i = 0; i <= sl && i < 258; i++) dir[n++] = pfad[i];
        dir[n] = 0;
        if (n > 3) dir[n - 1] = 0;                  /* "C:\X\" -> "C:\X" */
        shell_verzeichnis_setzen(dir);
    }
    shell_ausgabe_zeile(sl >= 0 ? pfad + sl + 1 : pfad);
    batch_starten(pfad, "");
    if (!batch_aktiv()) shell_prompt_zeigen();
}
