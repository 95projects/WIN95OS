/* SPDX-License-Identifier: MPL-2.0
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * archiv.c — Archive: ZIP, 7z, GZ, TGZ/TAR.GZ, TAR, ISO-Abbilder und FAT-Disketten-/Festplattenabbilder ansehen und entpacken.
 *
 * Das Archiv wird nur gelesen. Man sieht die Ordner und Dateien, kann eine Datei ansehen (Text oder Hex, die ersten 64 KB)
 * und markierte Eintraege oder alles in einen Ordner neben dem Archiv entpacken: <Ordner des Archivs>\<Name des Archivs>\.
 * Mehrteilige Dateien NAME.001, NAME.002 ... werden als eine Datei gelesen (z. B. die Teile eines grossen ISO-Downloads).
 *
 * Tasten (jede auch als Knopf oben):
 *   Strg+O  Archiv oeffnen          Pfeile, Bild hoch/runter, Pos1/Ende   bewegen
 *   Enter   Ordner oeffnen / Datei ansehen (Doppelklick ebenso)           Rueck   eine Ebene hoch
 *   Leertaste / Einfg   markieren   Strg+A   alles markieren              Esc     Ansicht schliessen / Entpacken abbrechen
 *   Strg+E  Markierte (oder den gewaehlten Eintrag) entpacken             Strg+U  das ganze Archiv entpacken
 *   Strg+D  gewaehlte Datei mit dem zugeordneten Programm oeffnen (wird dazu in den TEMP-Ordner entpackt)
 *   H       in der Ansicht: Text <-> Hex
 * Nicht unterstuetzt: Verschluesselung, ZIP-Verfahren ausser Gespeichert/Deflate, 7z mit PPMd/BZip2/BCJ2/AES, BZ2/XZ/RAR, einzelne Dateien ab 4 GB.
 */
#include "w95lib.h"
#include "dateidialog.h"
#include "leiste.h"
#include "archiv.h"

#define KLIENT_B 760   /* 760: Platz fuer alle Knoepfe der Leiste in einer Zeile (mit "Mit Programm") */
#define LH LK_H(1)
#define KLIENT_H (460 + LH)
#define ROW_H 16
#define ZEILEN 22
#define Y_PFAD (LH + 4)
#define Y_KOPF (LH + 22)
#define Y_LISTE (LH + 40)
#define Y_STAT (LH + 398)
#define MAXE 20000
#define MAXV 20000

struct sicht { char name[100]; int idx; uint64_t gr; uint8_t dir, mark, mark0; };

static int win;
static struct ar AR;
static struct ar_eintrag* E;
static struct sicht* V;
static int nv, wahl, oben;
static char cwd[AR_NAME];            /* aktueller Ordner im Archiv, ohne '/' am Ende */
static char apfad[260];              /* Pfad der geoeffneten Datei */
static int offen;                    /* Archiv geoeffnet */
static char meld[200];
static int dirty = 1;
static int mode;                     /* 0 Liste, 1 Ansicht */
static int busy;                     /* Entpacken laeuft */
static int zu;                       /* Fenster soll schliessen */
static uint8_t* selv;                /* Auswahl fuer Entpacken */

/* mehrteilige Datei */
static struct { int fd[8]; uint64_t start[9]; int np; } R;

static void melden(const char* t) { ar_scopy(meld, t, sizeof meld); dirty = 1; }
static int rd_lies(void* u, uint64_t off, void* b, uint32_t n) {
    (void)u; uint8_t* p = (uint8_t*)b; uint32_t got = 0;
    while (got < n) {
        int t = 0; while (t + 1 < R.np && off >= R.start[t + 1]) t++;
        if (off >= R.start[R.np]) break;
        uint64_t po = off - R.start[t]; uint64_t rest = R.start[t + 1] - off; uint32_t k = n - got; if ((uint64_t)k > rest) k = (uint32_t)rest;
        if (file_seek64(R.fd[t], (int64_t)po, 0) < 0) return -1;   /* 64 Bit: Teile/Abbilder ueber 2 GB (exFAT) */
        int r = file_read(R.fd[t], p + got, k); if (r <= 0) break;
        got += (uint32_t)r; off += (uint64_t)r;
    }
    return (int)got;
}
static void rd_zu(void) { for (int i = 0; i < R.np; i++) file_close(R.fd[i]); R.np = 0; }
static int rd_oeffnen(const char* pfad, uint64_t* gesamt) {
    rd_zu(); R.start[0] = 0;
    char p[264]; ar_scopy(p, pfad, sizeof p); int n = ar_len(p);
    int teile = (n > 4 && p[n - 4] == '.' && p[n - 3] == '0' && p[n - 2] == '0' && p[n - 1] == '1');
    for (int i = 0; i < 8; i++) {
        if (i > 0) { if (!teile) break; p[n - 1] = (char)('1' + i); }
        struct dir_eintrag de; if (file_stat(p, &de) != 0) break;
        int fd = file_open(p); if (fd < 0) break;
        uint64_t gr = de.groesse;
        if (de.groesse == 0xFFFFFFFFu) { int64_t g = file_groesse64(fd); if (g > 0) gr = (uint64_t)g; }   /* ueber 4 GB (exFAT) */
        R.fd[R.np] = fd; R.start[R.np + 1] = R.start[R.np] + gr; R.np++;
        if (!teile) break;
    }
    if (!R.np) return 0;
    *gesamt = R.start[R.np]; return 1;
}

static void groesse_text(uint64_t v, char* o) {
    o[0] = 0;
    if (v < 10000) { ar_zahl(o, v, 24); ar_sapp(o, " B", 24); return; }
    const char* u = " KB"; uint64_t d = 1024;
    if (v >= (1ull << 30)) { u = " GB"; d = 1ull << 30; } else if (v >= (1ull << 20)) { u = " MB"; d = 1ull << 20; }
    uint64_t ganz = v / d, rest = (v % d) * 10 / d;
    ar_zahl(o, ganz, 24); if (d > 1024 && ganz < 100) { ar_sapp(o, ",", 24); ar_zahl(o, rest, 24); } ar_sapp(o, u, 24);
}

/* ───────────── Ansicht der Liste ───────────── */
static int gleich_ci(const char* a, const char* b) {
    for (;; a++, b++) { char x = *a, y = *b; if (x >= 'A' && x <= 'Z') x = (char)(x + 32); if (y >= 'A' && y <= 'Z') y = (char)(y + 32); if (x != y) return x < y ? -1 : 1; if (!x) return 0; }
}
static int vgl(int a, int b) {
    if (V[a].dir != V[b].dir) return V[a].dir ? -1 : 1;
    return gleich_ci(V[a].name, V[b].name);
}
static void ansicht_bauen(void) {
    nv = 0; int pl = ar_len(cwd); char pre[AR_NAME]; ar_scopy(pre, cwd, sizeof pre); if (pl) { ar_sapp(pre, "/", sizeof pre); pl++; }
    for (int i = 0; i < AR.n && nv < MAXV; i++) {
        const char* nm = E[i].name; int k = 0; while (k < pl && nm[k] == pre[k]) k++;
        if (k < pl) continue;
        const char* rest = nm + pl; if (!rest[0]) continue;
        int sl = 0; while (rest[sl] && rest[sl] != '/') sl++;
        int ist_dir = rest[sl] == '/' || E[i].ordner;
        char kn[100]; int kl = sl > 99 ? 99 : sl; for (int q = 0; q < kl; q++) kn[q] = rest[q]; kn[kl] = 0;
        int ex = -1;
        if (ist_dir) for (int v = 0; v < nv; v++) if (V[v].dir && !w95_strcmp(V[v].name, kn)) { ex = v; break; }
        if (ex >= 0) { if (rest[sl] == 0) V[ex].idx = i; continue; }
        struct sicht* s = &V[nv++]; ar_scopy(s->name, kn, sizeof s->name); s->dir = (uint8_t)ist_dir; s->mark = 0;
        s->idx = rest[sl] == 0 ? i : -1; s->gr = ist_dir ? 0 : E[i].groesse;
    }
    static int ord[MAXV]; for (int i = 0; i < nv; i++) ord[i] = i;
    for (int gap = nv / 2; gap > 0; gap /= 2) for (int i = gap; i < nv; i++) { int t = ord[i], j = i; while (j >= gap && vgl(ord[j - gap], t) > 0) { ord[j] = ord[j - gap]; j -= gap; } ord[j] = t; }
    static struct sicht* T; if (!T) T = (struct sicht*)sys_alloc(((uint64_t)MAXV * sizeof(struct sicht) + 4095) / 4096);
    if (T) { for (int i = 0; i < nv; i++) T[i] = V[ord[i]]; for (int i = 0; i < nv; i++) V[i] = T[i]; }
    wahl = 0; oben = 0;
}

/* ───────────── Ansicht (Text / Hex) ───────────── */
#define PV_MAX 65536
static uint8_t* pv; static uint32_t pv_n; static int pv_hex, pv_zeile, pv_total; static char pv_name[100]; static uint64_t pv_gr;
static int pv_cb(void* u, const uint8_t* d, uint32_t n) { (void)u; if (pv_n + n > PV_MAX) n = PV_MAX - pv_n; ar_cpy(pv + pv_n, d, n); pv_n += n; return pv_n >= PV_MAX; }
static int pv_ist_text(void) {
    if (!pv_n) return 1; uint32_t m = pv_n < 4096 ? pv_n : 4096, bad = 0;
    for (uint32_t i = 0; i < m; i++) { uint8_t c = pv[i]; if (c == 0) return 0; if (c < 32 && c != '\n' && c != '\r' && c != '\t' && c != 12 && c != 27) bad++; }
    return bad * 20 < m;
}
static char pv_zl[6000][84]; static int pv_zn;
static void pv_umbrechen(void) {
    pv_zn = 0;
    if (pv_hex) {
        for (uint32_t o = 0; o < pv_n && pv_zn < 6000; o += 16) {
            char* z = pv_zl[pv_zn++]; int c = 0; static const char H[] = "0123456789ABCDEF";
            for (int s = 28; s >= 0; s -= 4) z[c++] = H[(o >> s) & 15];
            z[c++] = ' '; z[c++] = ' ';
            for (uint32_t k = 0; k < 16; k++) { if (o + k < pv_n) { z[c++] = H[pv[o + k] >> 4]; z[c++] = H[pv[o + k] & 15]; } else { z[c++] = ' '; z[c++] = ' '; } z[c++] = ' '; if (k == 7) z[c++] = ' '; }
            z[c++] = ' ';
            for (uint32_t k = 0; k < 16 && o + k < pv_n; k++) { uint8_t b = pv[o + k]; z[c++] = (b >= 32 && b != 127) ? (char)b : '.'; }
            z[c] = 0;
        }
    } else {
        int c = 0; char* z = pv_zl[pv_zn++]; 
        for (uint32_t i = 0; i < pv_n; i++) {
            uint8_t b = pv[i];
            if (b == '\r') continue;
            if (b == '\n' || c >= 78) { z[c] = 0; if (pv_zn >= 6000) return; z = pv_zl[pv_zn++]; c = 0; if (b == '\n') continue; }
            if (b == '\t') { do { if (c < 78) z[c++] = ' '; } while (c & 3); continue; }
            z[c++] = (b >= 32 && b != 127) ? (char)b : '.';
        }
        z[c] = 0;
    }
}
static void ansehen(int v) {
    struct sicht* s = &V[v]; if (s->idx < 0 || s->dir) return;
    if (!pv) pv = (uint8_t*)sys_alloc((PV_MAX + 4095) / 4096);
    if (!pv) { melden("Kein Speicher fuer die Ansicht."); return; }
    pv_n = 0; AR.fehler[0] = 0;
    int r = ar_lesen(&AR, s->idx, pv_cb, 0, 0, PV_MAX);
    if (r == -1 && pv_n == 0) { melden(AR.fehler[0] ? AR.fehler : "Der Eintrag liess sich nicht lesen."); return; }
    ar_scopy(pv_name, s->name, sizeof pv_name); pv_gr = s->gr; pv_hex = !pv_ist_text(); pv_zeile = 0;
    pv_umbrechen(); mode = 1; dirty = 1; meld[0] = 0;
    if (r == -1) melden(AR.fehler);
}

/* ───────────── Entpacken ───────────── */
static char ziel[260];
static int ex_fd = -1, ex_idx, ex_abbr, ex_voll, ex_n_ok, ex_n_skip, ex_n_bad;
static uint64_t ex_summe, ex_gesamt_b, ex_stand; static uint64_t ex_t0, ex_zeichnen_t;
static char ex_aktuell[100]; static char ex_grund[200];
static void ex_merke(const char* was, const char* pf) { if (ex_grund[0]) return; ar_scopy(ex_grund, was, sizeof ex_grund); ar_sapp(ex_grund, pf, sizeof ex_grund); }

static void san_komponente(char* d, const char* s, int n) {
    int o = 0; for (int i = 0; i < n && o < 60; i++) { char c = s[i]; if (c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|' || (unsigned char)c < 32) c = '_'; d[o++] = c; }
    while (o > 0 && (d[o - 1] == ' ' || d[o - 1] == '.')) o--; d[o] = 0;
}
/* Pfad im Archiv -> sicherer Pfad unter ziel; legt die Ordner an. mit_datei=0: der ganze Name ist ein Ordner */
static int zielpfad(const char* name, char* out, int mit_datei) {
    ar_scopy(out, ziel, 260); const char* p = name;
    while (*p) {
        int l = 0; while (p[l] && p[l] != '/') l++;
        char k[64]; san_komponente(k, p, l);
        int punkte = (k[0] == 0);
        if (!punkte) {
            int n = ar_len(out); if (n < 258 && out[n - 1] != '\\') { out[n++] = '\\'; out[n] = 0; }
            if (n + ar_len(k) > 250) return 0;
            ar_sapp(out, k, 260);
            int letzt = (p[l] == 0);
            if (!letzt || !mit_datei) dir_create(out);
        }
        p += l; if (*p == '/') p++;
    }
    return 1;
}
static void ex_pumpe(int erzwingen) {
    uint64_t t = sys_get_ticks();
    if (!erzwingen && t - ex_zeichnen_t < 25) return;
    ex_zeichnen_t = t;
    struct event e;
    while (evt_poll(&e)) {
        if (e.type == EVT_CLOSE) { ex_abbr = 1; zu = 1; }
        else if (e.type == EVT_KEY && e.param1 == 27) ex_abbr = 1;
        else if (e.type == EVT_REDRAW) dirty = 1;
    }
    dirty = 1;
}
static void zeichnen(void);
static int ev_beginn(void* u, int i) {
    (void)u; ex_idx = i; struct ar_eintrag* e = &AR.e[i];
    ar_scopy(ex_aktuell, e->name, sizeof ex_aktuell);
    char p[260];
    if (e->ordner) { zielpfad(e->name, p, 0); return 1; }
    if (e->groesse >= 0xFFFFFFFFull) { ex_n_skip++; return 1; }
    if (!zielpfad(e->name, p, 1)) { ex_merke("Pfad zu lang: ", e->name); ex_n_skip++; return 1; }
    file_delete(p);
    if (file_create(p) != 0) { ex_merke("Nicht anlegbar: ", p); ex_n_bad++; return 1; }
    ex_fd = file_open(p); if (ex_fd < 0) { ex_merke("Nicht zu oeffnen: ", p); ex_n_bad++; return 1; }
    ex_stand = 0; ex_pumpe(1); if (ex_abbr) { file_close(ex_fd); ex_fd = -1; return -1; }
    return 0;
}
static int ev_daten(void* u, const uint8_t* d, uint32_t n) {
    (void)u;
    if (ex_fd >= 0 && n) { int w = file_write(ex_fd, d, n); if (w != (int)n) { ex_voll = 1; ex_abbr = 1; return 1; } }
    ex_summe += n; ex_stand += n; ex_pumpe(0);
    return ex_abbr;
}
static void ev_ende(void* u, int i, int ok) {
    (void)u; (void)i;
    if (ex_fd >= 0) { file_close(ex_fd); ex_fd = -1; }
    if (ok) ex_n_ok++; else { ex_n_bad++; char p[260]; if (zielpfad(AR.e[i].name, p, 1)) file_delete(p); }
}
static void zielordner_bestimmen(void) {
    char b[260]; ar_scopy(b, apfad, sizeof b);
    int n = ar_len(b), sl = -1; for (int i = 0; i < n; i++) if (b[i] == '\\') sl = i;
    char name[100]; ar_scopy(name, b + sl + 1, sizeof name);
    int l = ar_len(name);
    static const char* ex[] = { ".tar.gz", ".tgz", ".zip", ".gz", ".tar", ".iso", ".img", ".ima", ".flp", ".001", ".vfd", ".dsk", ".bin", ".7z" };
    int gekuerzt = 0;
    for (int k = 0; k < 14; k++) { int el = ar_len(ex[k]); if (l > el) { int ok = 1; for (int j = 0; j < el; j++) { char c = name[l - el + j]; if (c >= 'A' && c <= 'Z') c = (char)(c + 32); if (c != ex[k][j]) { ok = 0; break; } } if (ok) { name[l - el] = 0; gekuerzt = 1; break; } } }
    char k[64]; san_komponente(k, name, ar_len(name)); if (!k[0]) ar_scopy(k, "Entpackt", sizeof k);
    if (!gekuerzt) ar_sapp(k, "_entpackt", sizeof k);        /* sonst gaebe es den Namen der Archivdatei selbst */
    if (sl < 0) b[0] = 0; else b[sl] = 0;
    if (!b[0]) ar_scopy(b, "C:", sizeof b);
    ar_scopy(ziel, b, sizeof ziel); ar_sapp(ziel, "\\", sizeof ziel); ar_sapp(ziel, k, sizeof ziel);
}
static void markierung_in_auswahl(int alles) {
    for (int i = 0; i < AR.n; i++) selv[i] = 0;
    if (alles) { for (int i = 0; i < AR.n; i++) selv[i] = 1; return; }
    int any = 0; for (int v = 0; v < nv; v++) if (V[v].mark) any = 1;
    for (int v = 0; v < nv; v++) {
        if (any ? !V[v].mark : v != wahl) continue;
        char voll[AR_NAME]; ar_scopy(voll, cwd, sizeof voll); if (cwd[0]) ar_sapp(voll, "/", sizeof voll); ar_sapp(voll, V[v].name, sizeof voll);
        int fl = ar_len(voll);
        if (!V[v].dir) { if (V[v].idx >= 0) selv[V[v].idx] = 1; continue; }
        for (int i = 0; i < AR.n; i++) { const char* nm = AR.e[i].name; int k = 0; while (k < fl && nm[k] == voll[k]) k++; if (k == fl && (nm[k] == '/' || nm[k] == 0)) selv[i] = 1; }
    }
}
static void entpacken(int alles) {
    if (!offen) { melden("Zuerst ein Archiv oeffnen (Strg+O)."); return; }
    markierung_in_auswahl(alles);
    int n = 0; ex_gesamt_b = 0; for (int i = 0; i < AR.n; i++) if (selv[i]) { n++; if (!AR.e[i].ordner) ex_gesamt_b += AR.e[i].groesse; }
    if (!n) { melden("Nichts zum Entpacken."); return; }
    zielordner_bestimmen();
    dir_create(ziel);
    ex_abbr = ex_voll = ex_n_ok = ex_n_skip = ex_n_bad = 0; ex_grund[0] = 0; ex_summe = 0; ex_fd = -1; ex_t0 = sys_get_ticks(); ex_aktuell[0] = 0;
    busy = 1; ex_pumpe(1);
    struct ar_ev ev = { ev_beginn, ev_daten, ev_ende, 0 };
    AR.fehler[0] = 0;
    int r = ar_alle(&AR, selv, &ev);
    if (ex_fd >= 0) { file_close(ex_fd); ex_fd = -1; }
    busy = 0; dirty = 1;
    char t[200]; t[0] = 0;
    if (ex_voll) ar_scopy(t, "Abgebrochen: Der Datentraeger ist voll oder nicht beschreibbar.", sizeof t);
    else if (r == -2 || ex_abbr) { ar_scopy(t, "Abgebrochen nach ", sizeof t); ar_zahl(t, (uint64_t)ex_n_ok, 200); ar_sapp(t, " Datei(en).", sizeof t); }
    else {
        ar_zahl(t, (uint64_t)ex_n_ok, 200); ar_sapp(t, " entpackt nach ", sizeof t); ar_sapp(t, ziel, sizeof t);
        if (ex_n_skip) { ar_sapp(t, "; uebersprungen: ", sizeof t); ar_zahl(t, (uint64_t)ex_n_skip, 200); }
        if (ex_n_bad) { ar_sapp(t, "; Fehler: ", sizeof t); ar_zahl(t, (uint64_t)ex_n_bad, 200); if (AR.fehler[0]) { ar_sapp(t, " - ", sizeof t); ar_sapp(t, AR.fehler, sizeof t); } else if (ex_grund[0]) { ar_sapp(t, " - ", sizeof t); ar_sapp(t, ex_grund, sizeof t); } }
    }
    melden(t);
}

/* Gewaehlte Datei in den TEMP-Ordner entpacken (<TEMP>\<Name des Archivs>\<Pfad im Archiv>) und mit dem
   zugeordneten Programm oeffnen, wie ein Doppelklick im Explorer. Die Kopie bleibt dort, bis TEMP geleert wird. */
static int k_liste(void);
static void mit_programm_oeffnen(void) {
    if (!k_liste()) return;
    struct sicht* s = &V[wahl];
    if (s->dir || s->idx < 0) { melden("Nur Dateien lassen sich mit einem Programm oeffnen."); return; }
    char t[260];
    if (temp_ordner(t, sizeof t) <= 0) { melden("Der TEMP-Ordner ist nicht verfuegbar."); return; }
    zielordner_bestimmen();   /* ziel = <Ordner des Archivs>\<Name>; davon nur den Namen nehmen */
    int n = ar_len(ziel), sl = -1; for (int i = 0; i < n; i++) if (ziel[i] == '\\') sl = i;
    char name[100]; ar_scopy(name, ziel + sl + 1, sizeof name);
    ar_scopy(ziel, t, sizeof ziel); ar_sapp(ziel, "\\", sizeof ziel); ar_sapp(ziel, name, sizeof ziel);
    dir_create(ziel);
    for (int i = 0; i < AR.n; i++) selv[i] = 0;
    selv[s->idx] = 1;
    ex_gesamt_b = AR.e[s->idx].groesse;
    ex_abbr = ex_voll = ex_n_ok = ex_n_skip = ex_n_bad = 0; ex_grund[0] = 0; ex_summe = 0; ex_fd = -1; ex_t0 = sys_get_ticks(); ex_aktuell[0] = 0;
    busy = 1; ex_pumpe(1);
    struct ar_ev ev = { ev_beginn, ev_daten, ev_ende, 0 };
    AR.fehler[0] = 0;
    int r = ar_alle(&AR, selv, &ev);
    if (ex_fd >= 0) { file_close(ex_fd); ex_fd = -1; }
    busy = 0; dirty = 1;
    if (ex_voll) { melden("Abgebrochen: Der Datentraeger ist voll oder nicht beschreibbar."); return; }
    if (r == -2 || ex_abbr) { melden("Abgebrochen."); return; }
    if (ex_n_ok != 1) { melden(AR.fehler[0] ? AR.fehler : ex_grund[0] ? ex_grund : "Die Datei liess sich nicht entpacken."); return; }
    char p[260];
    if (!zielpfad(AR.e[s->idx].name, p, 1)) { melden("Pfad zu lang."); return; }
    int o = datei_mit_programm_oeffnen(p);
    char m[300]; m[0] = 0;
    if (o == 0) { ar_scopy(m, "Geoeffnet (Kopie in ", sizeof m); ar_sapp(m, p, sizeof m); ar_sapp(m, ")", sizeof m); melden(m); }
    else if (o == -2) melden("Keine Berechtigung, die Datei zu oeffnen.");
    else melden("Die Datei liess sich nicht oeffnen.");
}

/* ───────────── Oeffnen ───────────── */
static void archiv_laden(const char* pfad) {
    uint64_t gr; if (!rd_oeffnen(pfad, &gr)) { melden("Datei konnte nicht geoeffnet werden."); return; }
    ar_scopy(apfad, pfad, sizeof apfad);
    const char* hint = apfad; for (const char* q = apfad; *q; q++) if (*q == '\\') hint = q + 1;
    int r = ar_oeffnen(&AR, rd_lies, 0, gr, E, MAXE, hint);
    if (r <= 0) { offen = 0; nv = 0; melden(AR.fehler[0] ? AR.fehler : "Das Format wurde nicht erkannt."); rd_zu(); return; }
    offen = 1; cwd[0] = 0; mode = 0; ansicht_bauen(); meld[0] = 0;
    if (AR.fehler[0]) melden(AR.fehler);
    else if (AR.abgeschnitten) melden("Sehr viele Eintraege: nur die ersten 20000 werden angezeigt.");
    char t[40]; groesse_text(gr, t); (void)t;
    dirty = 1;
}
static void aktion_oeffnen(void) {
    char p[260]; ar_scopy(p, apfad[0] ? apfad : "C:\\", sizeof p);
    int r = datei_dialog(win, KLIENT_B, KLIENT_H, 0, "Archiv oeffnen", "ZIP;7Z;GZ;TGZ;TAR;ISO;IMG;IMA;FLP;VFD;DSK;001", p);
    if (r < 0) { zu = 1; return; }
    if (r > 0) archiv_laden(p);
    dirty = 1;
}

/* ───────────── Tasten ───────────── */
static int k_off(void) { return offen && !busy; }
static int k_ans(void) { return mode == 1; }
static int k_liste(void) { return offen && mode == 0 && nv > 0; }
static void hoch(void) {
    if (mode == 1) { mode = 0; return; }
    int n = ar_len(cwd); if (!n) return;
    while (n > 0 && cwd[n - 1] != '/') n--;
    if (n > 0) n--; cwd[n] = 0; ansicht_bauen();
}
static void oeffne_wahl(void) {
    if (!k_liste()) return; struct sicht* s = &V[wahl];
    if (s->dir) { if (cwd[0]) ar_sapp(cwd, "/", sizeof cwd); ar_sapp(cwd, s->name, sizeof cwd); ansicht_bauen(); }
    else ansehen(wahl);
}
static void bewegen(int d) {
    if (mode == 1) { pv_zeile += d; int mx = pv_zn - ZEILEN; if (mx < 0) mx = 0; if (pv_zeile < 0) pv_zeile = 0; if (pv_zeile > mx) pv_zeile = mx; return; }
    if (!nv) return; wahl += d; if (wahl < 0) wahl = 0; if (wahl >= nv) wahl = nv - 1;
    if (wahl < oben) oben = wahl; if (wahl >= oben + ZEILEN) oben = wahl - ZEILEN + 1;
}
static void taste(int c, int mod) {
    int strg = (mod & MOD_STRG) != 0; int lc = (c >= 'A' && c <= 'Z') ? c + 32 : c;
    if (busy) return;
    dirty = 1;
    if (strg && lc >= 'a' && lc <= 'z') {
        switch (lc) {
            case 'o': aktion_oeffnen(); return;
            case 'e': entpacken(0); return;
            case 'u': entpacken(1); return;
            case 'd': mit_programm_oeffnen(); return;
            case 'a': if (mode == 0) for (int i = 0; i < nv; i++) V[i].mark = 1; return;
        }
        return;
    }
    switch (c) {
        case KEY_HOCH: bewegen(-1); return;
        case KEY_RUNTER: bewegen(1); return;
        case 0x0B: bewegen(-ZEILEN); return;
        case 0x0C: bewegen(ZEILEN); return;
        case KEY_POS1: bewegen(-100000); return;
        case KEY_ENDE: bewegen(100000); return;
        case '\n': case '\r': if (mode == 0) oeffne_wahl(); return;
        case '\b': hoch(); return;
        case 27: if (mode == 1) mode = 0; return;
        case ' ': case KEY_EINFG: if (k_liste()) { V[wahl].mark = !V[wahl].mark; bewegen(1); } return;
        case 'h': case 'H': if (mode == 1) { pv_hex = !pv_hex; pv_zeile = 0; pv_umbrechen(); } return;
    }
}

static const lk_t KNOEPFE[] = {
    { "Oeffnen", 'o', MOD_STRG, 0, 0 },
    LK_TRENNER,
    { "Hoch", '\b', 0, 0, k_off },
    { "Ansehen", '\n', 0, 0, k_liste },
    { "Text/Hex", 'h', 0, 0, k_ans },
    LK_TRENNER,
    { "Markieren", ' ', 0, 0, k_liste },
    { "Alles", 'a', MOD_STRG, 0, k_liste },
    LK_TRENNER,
    { "Entpacken", 'e', MOD_STRG, 0, k_off },
    { "Alles entpacken", 'u', MOD_STRG, 0, k_off },
    { "Mit Programm", 'd', MOD_STRG, 0, k_liste },
};
#define NK LK_N(KNOEPFE)

/* ───────────── Zeichnen ───────────── */
static void kuerzen(char* d, const char* s, int maxz) {
    int n = ar_len(s); if (n <= maxz) { ar_scopy(d, s, maxz + 1); return; }
    d[0] = '.'; d[1] = '.'; d[2] = '.'; ar_scopy(d + 3, s + n - (maxz - 3), maxz - 2);
}
static struct auswahlrahmen gb;          /* Auswahlrechteck (y im Listeninhalt: Zeile * ROW_H) */
static void zeichnen(void) {
    gfx_fill_rect(win, 0, 0, KLIENT_B, KLIENT_H, COLOR_GREY);
    leiste_zeichnen(win, KNOEPFE, NK, KLIENT_B);
    char t[300];
    if (busy) {
        gfx_fill_rect(win, 0, LH, KLIENT_B, KLIENT_H - LH, COLOR_GREY);
        gfx_draw_text(win, 12, LH + 30, "Entpacke ...  (Esc bricht ab)", COLOR_BLACK);
        kuerzen(t, ziel, 70); gfx_draw_text(win, 12, LH + 56, t, COLOR_DARK_GREY);
        kuerzen(t, ex_aktuell, 70); gfx_draw_text(win, 12, LH + 76, t, COLOR_BLACK);
        int bw = KLIENT_B - 40; int fill = ex_gesamt_b ? (int)(ex_summe * (uint64_t)bw / ex_gesamt_b) : 0; if (fill > bw) fill = bw;
        gfx_draw_bevel(win, 20, LH + 110, bw, 20, 0); gfx_fill_rect(win, 22, LH + 112, fill > 4 ? fill - 4 : 0, 16, COLOR_NAVY);
        char a[24], b[24]; groesse_text(ex_summe, a); groesse_text(ex_gesamt_b, b);
        ar_scopy(t, a, sizeof t); ar_sapp(t, " von ", sizeof t); ar_sapp(t, b, sizeof t); ar_sapp(t, "   Dateien: ", sizeof t); ar_zahl(t, (uint64_t)ex_n_ok, 300);
        gfx_draw_text(win, 20, LH + 140, t, COLOR_BLACK);
        gfx_flush(); return;
    }
    if (mode == 1) {
        gfx_draw_bevel(win, 4, Y_PFAD - 2, KLIENT_B - 8, 20, 0);
        ar_scopy(t, pv_name, sizeof t); ar_sapp(t, "   ", sizeof t); { char g[24]; groesse_text(pv_gr, g); ar_sapp(t, g, sizeof t); }
        if (pv_gr > PV_MAX) ar_sapp(t, "  (erste 64 KB)", sizeof t);
        ar_sapp(t, pv_hex ? "  [Hex]" : "  [Text]", sizeof t); kuerzen(t, t, 76);
        gfx_draw_text(win, 8, Y_PFAD, t, COLOR_BLACK);
        gfx_fill_rect(win, 4, Y_KOPF + 2, KLIENT_B - 8, ZEILEN * ROW_H + 20, COLOR_WHITE); gfx_draw_bevel(win, 4, Y_KOPF + 2, KLIENT_B - 8, ZEILEN * ROW_H + 20, 0);
        for (int i = 0; i < ZEILEN && pv_zeile + i < pv_zn; i++) gfx_draw_text(win, 8, Y_KOPF + 8 + i * ROW_H, pv_zl[pv_zeile + i], COLOR_BLACK);
        gfx_draw_text(win, 8, Y_STAT + 2, "Esc oder Rueck: zurueck zur Liste   H: Text/Hex", COLOR_DARK_GREY);
        gfx_flush(); return;
    }
    gfx_draw_bevel(win, 4, Y_PFAD - 2, KLIENT_B - 8, 20, 0);
    if (offen) { ar_scopy(t, apfad, sizeof t); ar_sapp(t, "  >  /", sizeof t); ar_sapp(t, cwd, sizeof t); kuerzen(t, t, (KLIENT_B - 16) / 8); }
    else ar_scopy(t, "Kein Archiv geoeffnet.", sizeof t);
    gfx_draw_text(win, 8, Y_PFAD, t, COLOR_BLACK);
    gfx_fill_rect(win, 4, Y_KOPF, KLIENT_B - 8, 16, COLOR_GREY);
    gfx_draw_text(win, 28, Y_KOPF, "Name", COLOR_DARK_GREY); gfx_draw_text(win, KLIENT_B - 160, Y_KOPF, "Groesse", COLOR_DARK_GREY);
    gfx_fill_rect(win, 4, Y_LISTE - 2, KLIENT_B - 8, ZEILEN * ROW_H + 4, COLOR_WHITE); gfx_draw_bevel(win, 4, Y_LISTE - 2, KLIENT_B - 8, ZEILEN * ROW_H + 4, 0);
    if (!offen) {
        gfx_draw_text(win, 16, Y_LISTE + 8, "Strg+O oder Knopf Oeffnen: ein Archiv waehlen.", COLOR_BLACK);
        gfx_draw_text(win, 16, Y_LISTE + 28, "ZIP, 7z, GZ, TGZ / TAR.GZ, TAR, ISO und FAT-Abbilder (Diskette, Festplatte).", COLOR_DARK_GREY);
    } else if (!nv) gfx_draw_text(win, 16, Y_LISTE + 8, "(leer)", COLOR_DARK_GREY);
    for (int i = 0; i < ZEILEN && oben + i < nv; i++) {
        struct sicht* s = &V[oben + i]; int y = Y_LISTE + i * ROW_H; int sel = (oben + i == wahl);
        if (sel) gfx_fill_rect(win, 6, y, KLIENT_B - 12, ROW_H, COLOR_NAVY);
        uint32_t fg = sel ? COLOR_WHITE : COLOR_BLACK;
        if (s->mark) gfx_draw_text(win, 8, y, "*", sel ? COLOR_YELLOW : COLOR_RED);
        gfx_draw_text(win, 20, y, s->dir ? "[D]" : "   ", fg);
        kuerzen(t, s->name, 52); gfx_draw_text(win, 52, y, t, fg);
        if (!s->dir) { char g[24]; groesse_text(s->gr, g); gfx_draw_text(win, KLIENT_B - 24 - 8 * ar_len(g), y, g, fg); }
    }
    if (gb.aktiv) {   /* Inhalts- in Fensterkoordinaten umrechnen */
        struct auswahlrahmen z = gb; int dy = Y_LISTE - oben * ROW_H; z.ay += dy; z.my += dy;
        gummi_zeichnen(win, &z, 6, Y_LISTE, KLIENT_B - 20, ZEILEN * ROW_H);
    }
    if (nv > ZEILEN) {
        int sh = ZEILEN * ROW_H; int th = sh * ZEILEN / nv; if (th < 12) th = 12; int ty = Y_LISTE + (sh - th) * oben / (nv - ZEILEN);
        gfx_fill_rect(win, KLIENT_B - 14, Y_LISTE, 8, sh, COLOR_GREY); gfx_fill_rect(win, KLIENT_B - 14, ty, 8, th, COLOR_DARK_GREY);
    }
    if (offen) { ar_scopy(t, AR.info, sizeof t); ar_sapp(t, ", ", sizeof t); ar_zahl(t, (uint64_t)AR.n, 300); ar_sapp(t, " Eintraege", sizeof t); gfx_draw_text(win, 8, Y_STAT + 2, t, COLOR_BLACK); }
    if (meld[0]) { kuerzen(t, meld, 76); gfx_draw_text(win, 8, Y_STAT + 20, t, COLOR_DARK_GREY); }
    gfx_flush();
}

/* ───────────── Maus ───────────── */
static int letzt_i = -1; static uint64_t letzt_t;
static int name_ende(int v) { int n = ar_len(V[v].name); if (n > 52) n = 52; return 52 + n * 8 + 2; }
static void gummi_markieren(void) {
    for (int v = 0; v < nv; v++) V[v].mark = (uint8_t)(ar_trifft(&gb, 4, v * ROW_H, name_ende(v) - 4, ROW_H) || (gb.strg && V[v].mark0));
}
static void klick(int x, int y) {
    if (busy) return;
    if (y < LH) { int c, m; if (leiste_klick(KNOEPFE, NK, KLIENT_B, x, y, &c, &m)) taste(c, m); dirty = 1; return; }
    if (mode != 0 || !offen) return;
    if (y >= Y_LISTE && y < Y_LISTE + ZEILEN * ROW_H && x < KLIENT_B - 14) {
        int i = oben + (y - Y_LISTE) / ROW_H;
        if (i >= nv || x > name_ende(i)) {
            /* Freie Flaeche (unter den Zeilen oder rechts vom Namen): Auswahlrechteck beginnen, Strg haelt die Markierung */
            gummi_druecken(&gb, x, (y - Y_LISTE) + oben * ROW_H);
            if (!gb.strg && i >= nv) for (int v = 0; v < nv; v++) V[v].mark = 0;
            for (int v = 0; v < nv; v++) V[v].mark0 = V[v].mark;
            dirty = 1;
            if (i >= nv) return;
        }
        uint64_t t = sys_get_ticks(); int dbl = (i == letzt_i && t - letzt_t < 40);
        wahl = i; letzt_i = i; letzt_t = t; dirty = 1;
        if (x < 20) { V[i].mark = !V[i].mark; return; }
        if (dbl) { letzt_i = -1; oeffne_wahl(); }
    }
}

static void bewegt(int x, int y) {
    if (busy || mode != 0 || !offen) return;
    int r = gummi_bewegen(&gb, x, (y - Y_LISTE) + oben * ROW_H);
    if (r == 0) return;
    if (r > 0) {
        if (y < Y_LISTE && oben > 0) oben--;                                   /* Selbstlauf am Rand */
        else if (y >= Y_LISTE + ZEILEN * ROW_H && oben + ZEILEN < nv) oben++;
        gb.my = (y - Y_LISTE) + oben * ROW_H;
        gummi_markieren();
    }
    dirty = 1;
}

void _start(void) {
    win = win_create("Archive", 20, 8, KLIENT_B + 6, KLIENT_H + 24);
    if (win < 0) sys_exit();
    E = (struct ar_eintrag*)sys_alloc(((uint64_t)MAXE * sizeof(struct ar_eintrag) + 4095) / 4096);
    V = (struct sicht*)sys_alloc(((uint64_t)MAXV * sizeof(struct sicht) + 4095) / 4096);
    selv = (uint8_t*)sys_alloc(((uint64_t)MAXE + 4095) / 4096);
    if (!E || !V || !selv) {
        gfx_fill_rect(win, 0, 0, KLIENT_B, KLIENT_H, COLOR_GREY);
        gfx_draw_text(win, 10, 10, "Kein Speicher fuer das Programm Archive.", COLOR_RED);
        gfx_flush();
        struct event e; while (evt_wait(&e)) if (e.type == EVT_CLOSE) break;
        win_destroy(win); sys_exit();
    }
    ar7_speicher(sys_alloc((56u << 20) / 4096), 56u << 20);       /* 7z: Tabellen, Verzeichnispuffer, Woerterbuch (nicht im statischen Bereich: ab ca. 4 MB BSS laedt das System das Programm nicht mehr) */
    { char a[264]; if (start_arg(a, 264) > 0) archiv_laden(a); }
    struct event e;
    while (!zu) {
        evt_wait(&e);
        do {
            if (e.type == EVT_CLOSE) zu = 1;
            else if (e.type == EVT_REDRAW) dirty = 1;
            else if (e.type == EVT_KEY) taste(e.param1, e.param2);
            else if (e.type == EVT_CLICK) klick(e.param1, e.param2);
            else if (e.type == EVT_MOVE) bewegt(e.param1, e.param2);
            else if (e.type == EVT_SCROLL) { bewegen(e.param1 * 3); dirty = 1; }
        } while (!zu && evt_poll(&e));
        if (dirty && !zu) { zeichnen(); dirty = 0; }
    }
    rd_zu();
    win_destroy(win);
    sys_exit();
}
