/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * telefon.c — Win95OS Telefon (fest in KERNEL.BIN einkompiliert, siehe kernel/telefon_einbau.c)
 *
 * Drei Bereiche: Anrufen, SMS, Anrufliste. Namen kommen aus dem Adressbuch (C:\BENUTZER\<Name>\KONTAKTE.DAT,
 * nur gelesen). Alles geht ueber das Mobilfunk-Modul (kernel/mobilfunk.c, Syscalls 237-245).
 *
 * Tasten (jeweils auch als Knopf, die Waehltasten ebenfalls):
 *   Strg+1 / Strg+2 / Strg+3   Anrufen / SMS / Anrufliste
 *   Anrufen:   Ziffern * # +  Nummer eingeben     Rueck  letztes Zeichen loeschen
 *              Enter  Waehlen      Strg+H  Auflegen / Abweisen      Strg+A  Annehmen      Strg+D  Details
 *   SMS:       Strg+N  neue SMS    Strg+R  Antworten       Entf (zweimal)  Nachricht loeschen
 *              beim Schreiben: Tab Feld wechseln, Strg+Enter Senden, Esc Abbrechen
 *   Anrufliste: Strg+B  zurueckrufen   Entf (zweimal)  Eintrag loeschen   Strg+L (zweimal)  Liste leeren
 *
 * Ehrlich gesagt (auch in MOBILFUNK_STATUS.md):
 *   - SMS: verschickt wird nur auf Knopfdruck. Gespeichert wird im Klartext in der Datei des Benutzers
 *     (C:\BENUTZER\<Name>\NACHRICHTEN.SMS, eine Zeile je Nachricht). Auf dem Modul wird eine SMS erst geloescht,
 *     nachdem sie sicher gespeichert ist. Unvollstaendige verkettete SMS bleiben auf der SIM.
 *   - Sprache laeuft im Modul (AT-Befehle ATD/ATA/AT+CHUP); Win95OS leitet keinen Ton durch.
 *   - Notrufnummern werden wie jede Nummer gewaehlt; Notrufe sind nicht geprueft.
 *   - Nur gegen den Modem-Simulator getestet, nicht an echter Hardware.
 */
#include "w95lib.h"
#include "leiste.h"
#include "smskern.h"
#include "modem_at.h"

#define KB 520                     /* Breite des Klientenbereichs */
#define MAX_NACHR 200
#define NACHR_TEXT 1412
#define MAX_ANRUFE 100
#define MAX_KONTAKTE 64

/* ───────── kleine Helfer ───────── */
static int tl(const char* s) { int n = 0; while (s[n]) n++; return n; }
static void tc(char* d, const char* s, int max) { int i = 0; while (s[i] && i < max - 1) { d[i] = s[i]; i++; } d[i] = 0; }
static void ta(char* d, const char* s, int max) { int n = tl(d), i = 0; while (s[i] && n < max - 1) d[n++] = s[i++]; d[n] = 0; }
static void tz(char* d, int v, int max) { char b[16]; int n = 0; if (v < 0) { ta(d, "-", max); v = -v; } if (!v) b[n++] = '0'; while (v) { b[n++] = (char)('0' + v % 10); v /= 10; } char o[16]; int k = 0; while (n) o[k++] = b[--n]; o[k] = 0; ta(d, o, max); }
static void tz2(char* d, int v, int max) { if (v < 10) ta(d, "0", max); tz(d, v, max); }
static int tgleich(const char* a, const char* b) { int i = 0; while (a[i] && a[i] == b[i]) i++; return a[i] == b[i]; }
static void t0(void* p, int n) { uint8_t* b = (uint8_t*)p; for (int i = 0; i < n; i++) b[i] = 0; }
static int tkopf(const char* s, const char* k) { int i = 0; while (k[i]) { if (s[i] != k[i]) return 0; i++; } return 1; }

/* ───────── Zustand ───────── */
static int win = -1, LH = 0;
static int bereich = 0;                       /* 0 Anrufen, 1 SMS, 2 Anrufliste */
static int dirty = 1, details = 0;
static char meldung[160]; static int meldung_ok = 0;
static struct mobil_status ms;
static char profil[300];                      /* "C:\BENUTZER\<Name>\" */

/* Adressbuch */
struct kontakt { char name[48], tel[32]; };
static struct kontakt kon[MAX_KONTAKTE]; static int kon_n = 0;

/* Anrufen */
static char nummer[34]; static int nummer_n = 0;
static const char* kon_zeilen[MAX_KONTAKTE]; static char kon_text[MAX_KONTAKTE][72];
static struct wg_liste kon_liste;

/* Nachrichten */
struct nachricht { char art; int status; char stempel[14]; char nr[24]; char text[NACHR_TEXT]; };   /* art 'E' empfangen, 'G' gesendet; status: E 0 ungelesen 1 gelesen, G 1 gesendet 2 teilweise */
static struct nachricht nach[MAX_NACHR]; static int nach_n = 0;
static char nach_pfad[300];
static const char* nl_zeilen[MAX_NACHR]; static char nl_text[MAX_NACHR][84];
static struct wg_liste nach_liste;
static int sms_modus = 0;                     /* 0 Liste, 1 Schreiben */
static char s_nr[34]; static char s_text[SK_TEXT_MAX]; static int s_fokus = 0;   /* Schreiben: 0 Nummer, 1 Text */
static int loesch_warn = -1;
static int sende_kennung = 0, sende_teil = 0, sende_anz = 0, sende_ok = 0; static struct sk_teil sende_teile[SK_TEILE_MAX];
static char sende_nr[34]; static char sende_txt[SK_TEXT_MAX];
static int ref_zaehler = 0;

/* verkettete SMS, die noch nicht vollstaendig sind */
struct teilgruppe { int benutzt, ref, gesamt, da; char nr[24]; char stempel[14]; int idx[SK_TEILE_MAX]; char text[SK_TEILE_MAX][SK_TEIL_TEXT]; };
static struct teilgruppe grp[6];

/* Anrufliste */
struct anruf { char art; char stempel[14]; char nr[34]; int dauer; };    /* art: E angenommen, A gewaehlt, V verpasst, R abgewiesen */
static struct anruf ruf[MAX_ANRUFE]; static int ruf_n = 0;
static char ruf_pfad[300];
static const char* rl_zeilen[MAX_ANRUFE]; static char rl_text[MAX_ANRUFE][84];
static struct wg_liste ruf_liste;
static int alt_anruf = 0, alt_dauer = 0, alt_ein = 0, war_verbunden = 0, selbst_beendet = 0; static char alt_nr[34];

static void melde(const char* t, int ok) { tc(meldung, t, sizeof meldung); meldung_ok = ok; dirty = 1; }

/* ───────── Dateien ───────── */
static int datei_lesen(const char* pfad, char* buf, int max) {
    int fd = file_open(pfad);
    if (fd < 0) return -1;
    int n = 0, r;
    while (n < max - 1 && (r = file_read(fd, buf + n, (size_t)(max - 1 - n))) > 0) n += r;
    file_close(fd);
    buf[n] = 0;
    return n;
}
static int datei_schreiben(const char* pfad, const char* buf, int n) {
    file_delete(pfad);
    if (file_create(pfad) != 0) return -1;
    int fd = file_open(pfad);
    if (fd < 0) return -1;
    int w = file_write(fd, buf, (size_t)n);
    file_close(fd);
    return w == n ? 0 : -1;
}

/* ───────── Adressbuch (nur lesen) ───────── */
static void kontakte_laden(void) {
    static char puf[8192];
    char p[320]; tc(p, profil, sizeof p); ta(p, "KONTAKTE.DAT", sizeof p);
    kon_n = 0;
    if (datei_lesen(p, puf, sizeof puf) <= 0) return;
    char* z = puf;
    while (*z && kon_n < MAX_KONTAKTE) {
        char* e = z; while (*e && *e != '\n') e++;
        char sv = *e; *e = 0;
        char* f[4] = { z, 0, 0, 0 }; int fi = 0;
        for (char* q = z; *q; q++) if (*q == '|' && fi < 3) { *q = 0; f[++fi] = q + 1; }
        if (fi >= 2 && f[0][0] && f[2][0]) { tc(kon[kon_n].name, f[0], sizeof kon[0].name); tc(kon[kon_n].tel, f[2], sizeof kon[0].tel); kon_n++; }
        *e = sv; z = sv ? e + 1 : e;
    }
}
static int ziffern(const char* s, char* o) { int n = 0; for (; *s; s++) if (*s >= '0' && *s <= '9' && n < 30) o[n++] = *s; o[n] = 0; return n; }
/* Name zu einer Nummer (Vergleich ueber die letzten 9 Ziffern, mindestens 7) */
static const char* kontakt_name(const char* nr) {
    char a[32], b[32]; int na = ziffern(nr, a);
    if (na < 7) return 0;
    for (int i = 0; i < kon_n; i++) {
        int nb = ziffern(kon[i].tel, b);
        if (nb < 7) continue;
        int m = na < nb ? na : nb; if (m > 9) m = 9;
        int ok = 1; for (int k = 1; k <= m; k++) if (a[na - k] != b[nb - k]) { ok = 0; break; }
        if (ok) return kon[i].name;
    }
    return 0;
}

/* ───────── Zeitstempel ───────── */
static void stempel_jetzt(char* o) {
    int j, mo, t, h, mi; datum_zeit(&j, &mo, &t, &h, &mi, 0);
    o[0] = 0; char b[16]; b[0] = 0; tz(b, j, 16); ta(o, b, 14); o[0] = o[0];
    b[0] = 0; tz2(b, mo, 16); ta(o, b, 14); b[0] = 0; tz2(b, t, 16); ta(o, b, 14); b[0] = 0; tz2(b, h, 16); ta(o, b, 14); b[0] = 0; tz2(b, mi, 16); ta(o, b, 14);
}
static void stempel_aus(char* o, int j, int mo, int t, int h, int mi) {
    o[0] = 0; char b[16]; b[0] = 0; tz(b, j, 16); ta(o, b, 14);
    b[0] = 0; tz2(b, mo, 16); ta(o, b, 14); b[0] = 0; tz2(b, t, 16); ta(o, b, 14); b[0] = 0; tz2(b, h, 16); ta(o, b, 14); b[0] = 0; tz2(b, mi, 16); ta(o, b, 14);
}
/* "JJJJMMTTHHMM" -> "TT.MM. HH:MM" */
static void stempel_text(const char* s, char* o, int max) {
    o[0] = 0;
    if (tl(s) != 12) { ta(o, "--.--. --:--", max); return; }
    char b[3] = { s[6], s[7], 0 }; ta(o, b, max); ta(o, ".", max);
    b[0] = s[4]; b[1] = s[5]; ta(o, b, max); ta(o, ". ", max);
    b[0] = s[8]; b[1] = s[9]; ta(o, b, max); ta(o, ":", max);
    b[0] = s[10]; b[1] = s[11]; ta(o, b, max);
}

/* ───────── Nachrichten speichern ───────── */
static int esc_an(char* d, int o, int max, const char* s) {
    for (; *s && o + 3 < max; s++) {
        if (*s == '\n') { d[o++] = '\\'; d[o++] = 'n'; }
        else if (*s == '\r') continue;
        else if (*s == '|') { d[o++] = '\\'; d[o++] = 'p'; }
        else if (*s == '\\') { d[o++] = '\\'; d[o++] = '\\'; }
        else d[o++] = *s;
    }
    return o;
}
static void unesc(char* d, const char* s, int max) {
    int o = 0;
    for (; *s && o + 1 < max; s++) {
        if (*s == '\\' && s[1]) { s++; d[o++] = *s == 'n' ? '\n' : *s == 'p' ? '|' : *s; }
        else d[o++] = *s;
    }
    d[o] = 0;
}
static char nach_puf[600000];   /* Datei im Speicher (bis 200 Nachrichten, im schlimmsten Fall doppelt so gross durch Maskierung) */
static int nachrichten_speichern(void) {
    int o = 0; int max = (int)sizeof nach_puf;
    const char* kopf = "WIN95OS-SMS 1\n";
    for (int i = 0; kopf[i]; i++) nach_puf[o++] = kopf[i];
    for (int i = 0; i < nach_n; i++) {
        struct nachricht* n = &nach[i];
        if (o + 64 + tl(n->nr) + 2 * tl(n->text) >= max) return -1;
        nach_puf[o++] = n->art; nach_puf[o++] = '|'; nach_puf[o++] = (char)('0' + n->status); nach_puf[o++] = '|';
        for (int k = 0; n->stempel[k]; k++) nach_puf[o++] = n->stempel[k];
        nach_puf[o++] = '|';
        o = esc_an(nach_puf, o, max, n->nr); nach_puf[o++] = '|';
        o = esc_an(nach_puf, o, max, n->text); nach_puf[o++] = '\n';
    }
    return datei_schreiben(nach_pfad, nach_puf, o);
}
static int nachrichten_laden(void) {
    nach_n = 0;
    int n = datei_lesen(nach_pfad, nach_puf, (int)sizeof nach_puf);
    if (n < 0) return 1;                      /* gibt es noch nicht */
    char* z = nach_puf; int ign = 0;
    if (tkopf(z, "WIN95OS-SMS")) { while (*z && *z != '\n') z++; if (*z) z++; }
    while (*z) {
        char* e = z; while (*e && *e != '\n') e++;
        char sv = *e; *e = 0;
        if (z[0] && z[1] == '|' && z[2] >= '0' && z[2] <= '9' && z[3] == '|' && nach_n < MAX_NACHR) {
            struct nachricht* m = &nach[nach_n];
            m->art = z[0]; m->status = z[2] - '0';
            char* p = z + 4; int k = 0;
            while (*p && *p != '|' && k < 13) m->stempel[k++] = *p++;
            m->stempel[k] = 0;
            if (*p == '|') p++;
            char* q = p; while (*q && *q != '|') q++;
            char sq = *q; *q = 0; unesc(m->nr, p, sizeof m->nr); *q = sq;
            if (*q == '|') q++;
            unesc(m->text, q, sizeof m->text);
            nach_n++;
        } else if (z[0]) ign++;
        *e = sv; z = sv ? e + 1 : e;
    }
    return ign ? -ign : 0;
}

/* ───────── Anrufliste speichern ───────── */
static int anrufe_speichern(void) {
    static char puf[MAX_ANRUFE * 80 + 64]; int o = 0;
    const char* kopf = "WIN95OS-ANRUFE 1\n";
    for (int i = 0; kopf[i]; i++) puf[o++] = kopf[i];
    for (int i = 0; i < ruf_n; i++) {
        struct anruf* a = &ruf[i];
        puf[o++] = a->art; puf[o++] = '|';
        for (int k = 0; a->stempel[k]; k++) puf[o++] = a->stempel[k];
        puf[o++] = '|';
        for (int k = 0; a->nr[k]; k++) puf[o++] = a->nr[k];
        puf[o++] = '|';
        char b[12]; b[0] = 0; tz(b, a->dauer, 12); for (int k = 0; b[k]; k++) puf[o++] = b[k];
        puf[o++] = '\n';
    }
    return datei_schreiben(ruf_pfad, puf, o);
}
static void anrufe_laden(void) {
    static char puf[MAX_ANRUFE * 80 + 64];
    ruf_n = 0;
    if (datei_lesen(ruf_pfad, puf, sizeof puf) <= 0) return;
    char* z = puf;
    if (tkopf(z, "WIN95OS-ANRUFE")) { while (*z && *z != '\n') z++; if (*z) z++; }
    while (*z && ruf_n < MAX_ANRUFE) {
        char* e = z; while (*e && *e != '\n') e++;
        char sv = *e; *e = 0;
        if (z[0] && z[1] == '|') {
            struct anruf* a = &ruf[ruf_n]; t0(a, sizeof *a);
            a->art = z[0]; char* p = z + 2; int k = 0;
            while (*p && *p != '|' && k < 13) a->stempel[k++] = *p++;
            if (*p == '|') p++;
            k = 0; while (*p && *p != '|' && k < 33) a->nr[k++] = *p++;
            if (*p == '|') p++;
            int d = 0; while (*p >= '0' && *p <= '9') d = d * 10 + (*p++ - '0');
            a->dauer = d; ruf_n++;
        }
        *e = sv; z = sv ? e + 1 : e;
    }
}
static void anruf_eintragen(char art, const char* nr, int dauer) {
    if (ruf_n >= MAX_ANRUFE) { for (int i = 1; i < ruf_n; i++) ruf[i - 1] = ruf[i]; ruf_n--; }   /* aeltester Eintrag faellt heraus (Anrufliste, bewusst begrenzt) */
    struct anruf* a = &ruf[ruf_n++]; t0(a, sizeof *a);
    a->art = art; tc(a->nr, nr[0] ? nr : "", sizeof a->nr); a->dauer = dauer; stempel_jetzt(a->stempel);
    if (anrufe_speichern() != 0) melde("Die Anrufliste konnte nicht gespeichert werden.", 0);
    dirty = 1;
}

/* ───────── Listen aufbauen ───────── */
static void kontaktliste_bauen(void) {
    for (int i = 0; i < kon_n; i++) { kon_text[i][0] = 0; tc(kon_text[i], kon[i].name, 24); ta(kon_text[i], "  ", 72); ta(kon_text[i], kon[i].tel, 72); kon_zeilen[i] = kon_text[i]; }
    int sel = kon_liste.ausgewaehlt, er = kon_liste.erster;
    wg_liste_init(&kon_liste, kon_zeilen, kon_n);
    kon_liste.ausgewaehlt = sel < kon_n ? sel : -1; kon_liste.erster = er;
}
static void nachrichtenliste_bauen(void) {
    for (int i = 0; i < nach_n; i++) {
        struct nachricht* n = &nach[nach_n - 1 - i];            /* neueste oben */
        char* t = nl_text[i]; t[0] = 0;
        ta(t, n->art == 'E' ? (n->status ? "  " : "* ") : "> ", 84);
        char zt[20]; stempel_text(n->stempel, zt, 20); ta(t, zt, 84); ta(t, "  ", 84);
        const char* nm = kontakt_name(n->nr); char who[28]; tc(who, nm ? nm : n->nr, 17); ta(t, who, 84);
        ta(t, "  ", 84);
        int l = tl(t); for (int k = 0; n->text[k] && l < 70; k++) { char c = n->text[k]; t[l++] = c == '\n' ? ' ' : c; t[l] = 0; }
        nl_zeilen[i] = t;
    }
    int sel = nach_liste.ausgewaehlt, er = nach_liste.erster;
    wg_liste_init(&nach_liste, nl_zeilen, nach_n);
    nach_liste.ausgewaehlt = sel < nach_n ? sel : (nach_n ? 0 : -1); nach_liste.erster = er;
}
static void anrufliste_bauen(void) {
    for (int i = 0; i < ruf_n; i++) {
        struct anruf* a = &ruf[ruf_n - 1 - i];
        char* t = rl_text[i]; t[0] = 0;
        ta(t, a->art == 'E' ? "Angenommen " : a->art == 'A' ? "Gewaehlt    " : a->art == 'V' ? "Verpasst    " : "Abgewiesen  ", 84);
        char zt[20]; stempel_text(a->stempel, zt, 20); ta(t, zt, 84); ta(t, "  ", 84);
        const char* nm = a->nr[0] ? kontakt_name(a->nr) : 0; char who[28]; tc(who, a->nr[0] ? (nm ? nm : a->nr) : "unbekannt", 20); ta(t, who, 84);
        if (a->dauer > 0) { ta(t, "  ", 84); tz(t, a->dauer / 60, 84); ta(t, ":", 84); tz2(t, a->dauer % 60, 84); }
        rl_zeilen[i] = t;
    }
    int sel = ruf_liste.ausgewaehlt, er = ruf_liste.erster;
    wg_liste_init(&ruf_liste, rl_zeilen, ruf_n);
    ruf_liste.ausgewaehlt = sel < ruf_n ? sel : (ruf_n ? 0 : -1); ruf_liste.erster = er;
}

/* ───────── SMS empfangen ───────── */
static int nachricht_anhaengen(char art, int status, const char* stempel, const char* nr, const char* text) {
    if (nach_n >= MAX_NACHR) return -1;
    struct nachricht* n = &nach[nach_n]; t0(n, sizeof *n);
    n->art = art; n->status = status; tc(n->stempel, stempel, sizeof n->stempel); tc(n->nr, nr, sizeof n->nr); tc(n->text, text, sizeof n->text);
    nach_n++;
    if (nachrichten_speichern() != 0) { nach_n--; return -2; }
    return 0;
}
static void sms_abholen(void) {
    static char hex[420];
    for (int runde = 0; runde < 4; runde++) {
        int idx = -1;
        int l = mobil_sms_holen(hex, (int)sizeof hex, &idx);
        if (l <= 0) return;
        static struct sk_nachricht m;
        int r = sk_deliver_lesen(hex, &m);
        if (r != 0 || m.binaer) continue;                    /* nicht lesbar oder Binaerdaten: bleibt auf dem Modul, nichts wird geloescht */
        char st[14]; stempel_aus(st, m.jahr ? m.jahr : 2000, m.mon, m.tag, m.std, m.min);
        if (!m.verkettet) {
            int e = nachricht_anhaengen('E', 0, st, m.nummer, m.text);
            if (e == 0) mobil_sms_loeschen(idx);
            else if (e == -1) melde("Nachrichtenspeicher voll (200): neue SMS bleibt auf dem Modul.", 0);
            else melde("SMS konnte nicht gespeichert werden: bleibt auf dem Modul.", 0);
            dirty = 1;
            continue;
        }
        /* verkettet: Teil sammeln */
        struct teilgruppe* g = 0;
        for (int i = 0; i < 6; i++) if (grp[i].benutzt && grp[i].ref == m.ref && grp[i].gesamt == m.gesamt && tgleich(grp[i].nr, m.nummer)) g = &grp[i];
        if (!g) { for (int i = 0; i < 6; i++) if (!grp[i].benutzt) { g = &grp[i]; break; } if (!g) continue;
            t0(g, sizeof *g); g->benutzt = 1; g->ref = m.ref; g->gesamt = m.gesamt; tc(g->nr, m.nummer, sizeof g->nr); tc(g->stempel, st, sizeof g->stempel); }
        if (m.gesamt > SK_TEILE_MAX || m.teil > SK_TEILE_MAX) continue;
        int ti = m.teil - 1;
        if (!(g->da & (1 << ti))) { g->da |= 1 << ti; g->idx[ti] = idx; tc(g->text[ti], m.text, SK_TEIL_TEXT); }
        int voll = 1; for (int k = 0; k < g->gesamt; k++) if (!(g->da & (1 << k))) voll = 0;
        if (voll) {
            static char ganz[NACHR_TEXT]; ganz[0] = 0; int o = 0;
            for (int k = 0; k < g->gesamt; k++) for (int c = 0; g->text[k][c] && o + 1 < NACHR_TEXT; c++) ganz[o++] = g->text[k][c];
            ganz[o] = 0;
            int e = nachricht_anhaengen('E', 0, g->stempel, g->nr, ganz);
            if (e == 0) { for (int k = 0; k < g->gesamt; k++) mobil_sms_loeschen(g->idx[k]); g->benutzt = 0; }
            else melde(e == -1 ? "Nachrichtenspeicher voll (200): SMS bleibt auf dem Modul." : "SMS konnte nicht gespeichert werden: bleibt auf dem Modul.", 0);
            dirty = 1;
        }
    }
}

/* ───────── Anrufe beobachten (fuer die Anrufliste) ───────── */
static void anrufe_beobachten(void) {
    int a = ms.anruf;
    if (a == alt_anruf) { if (a) alt_dauer = ms.anruf_dauer_s; return; }
    if (a == 4) war_verbunden = 1;
    if (a != 0) {
        if (alt_anruf == 0) { war_verbunden = (a == 4); alt_ein = (a == 3); selbst_beendet = 0; }
        tc(alt_nr, ms.anruf_nr, sizeof alt_nr);
        alt_dauer = ms.anruf_dauer_s;
    } else {
        char art = alt_ein ? (war_verbunden ? 'E' : (selbst_beendet ? 'R' : 'V')) : 'A';
        anruf_eintragen(art, alt_nr, war_verbunden ? alt_dauer : 0);
        war_verbunden = 0; alt_ein = 0;
    }
    alt_anruf = a;
    dirty = 1;
}

/* ───────── Senden ───────── */
static int senden_aktiv(void) { return sende_kennung != 0; }
static void senden_beginnen(void) {
    char nr[34];
    if (!ms.vorhanden) { melde("Kein Mobilfunkmodul gefunden.", 0); return; }
    if (!ms.sms_senden_frei) { melde("Senden ist nicht moeglich: SIM nicht bereit oder kein Netz.", 0); return; }
    if (senden_aktiv()) return;
    if (!sk_nummer_normieren(s_nr, nr)) { melde("Die Nummer ist ungueltig (Ziffern und ein '+' am Anfang).", 0); s_fokus = 0; return; }
    int n = sk_senden_bauen(nr, s_text, ++ref_zaehler & 255, sende_teile, SK_TEILE_MAX);
    if (n == -3) { melde("Der Text ist leer.", 0); s_fokus = 1; return; }
    if (n == -2) { melde("Der Text ist zu lang (mehr als 10 SMS).", 0); return; }
    if (n < 0) { melde("Nummer oder Text sind ungueltig.", 0); return; }
    sende_anz = n; sende_teil = 0; sende_ok = 0;
    tc(sende_nr, nr, sizeof sende_nr); tc(sende_txt, s_text, sizeof sende_txt);
    sende_kennung = mobil_sms_senden(sende_teile[0].hex, sende_teile[0].tpdu_len);
    if (sende_kennung <= 0) { sende_kennung = 0; melde("Das Modul nimmt die SMS nicht an.", 0); return; }
    melde("Wird gesendet...", 1);
}
static void senden_pruefen(void) {
    if (!sende_kennung) return;
    int code = 0, r = mobil_sms_ergebnis(sende_kennung, &code);
    if (r == 0) return;
    sende_kennung = 0;
    if (r == 1) {
        sende_ok++; sende_teil++;
        if (sende_teil < sende_anz) {
            sende_kennung = mobil_sms_senden(sende_teile[sende_teil].hex, sende_teile[sende_teil].tpdu_len);
            if (sende_kennung <= 0) { sende_kennung = 0; r = 2; code = 0; }
            else return;
        }
    }
    if (r == 1) {                                          /* alles gesendet */
        char st[14]; stempel_jetzt(st);
        int e = nachricht_anhaengen('G', 1, st, sende_nr, sende_txt);
        melde(e == 0 ? "Gesendet." : "Gesendet, aber nicht in der Nachrichtendatei gespeichert.", e == 0);
        t0(s_text, sizeof s_text); s_nr[0] = 0; sms_modus = 0; s_fokus = 0;
        nachrichtenliste_bauen(); nach_liste.ausgewaehlt = 0;
        return;
    }
    char t[160]; t[0] = 0;
    ta(t, "Senden fehlgeschlagen", sizeof t);
    if (code > 0) { ta(t, ": ", sizeof t); ta(t, mat_cms_text(code), sizeof t); ta(t, " (", sizeof t); tz(t, code, sizeof t); ta(t, ")", sizeof t); }
    else if (code == -2) ta(t, ": keine Antwort vom Modul", sizeof t);
    if (sende_ok > 0) { ta(t, ". Teil 1 bis ", sizeof t); tz(t, sende_ok, sizeof t); ta(t, " wurden gesendet.", sizeof t);
        char st[14]; stempel_jetzt(st); nachricht_anhaengen('G', 2, st, sende_nr, sende_txt); nachrichtenliste_bauen(); }
    melde(t, 0);
}

/* ───────── Zeichnen ───────── */
static int zeile_zeichnen(int x, int y, const char* t, uint32_t c) { gfx_draw_text(win, x, y, t, c); return y + 16; }
static void feld_zeichnen(int x, int y, int w, int h, const char* t, int fokus, int zeilen) {
    gfx_fill_rect(win, x, y, w, h, COLOR_WHITE);
    gfx_draw_bevel(win, x, y, w, h, 0);
    int maxz = (w - 8) / 8;
    char z[96]; int zi = 0, yy = y + 3, n = 0;
    for (int i = 0;; i++) {
        char c = t[i];
        int umbruch = (c == '\n') || (zi >= maxz && c);
        if (c == 0 || umbruch) {
            z[zi] = 0;
            if (n < zeilen) { if (c == 0 && fokus) { if (zi + 1 < (int)sizeof z) { z[zi++] = '_'; z[zi] = 0; } } gfx_draw_text(win, x + 4, yy, z, COLOR_BLACK); yy += 16; n++; }
            zi = 0;
            if (c == 0) break;
            if (c == '\n') continue;
        }
        if ((uint8_t)c >= 0x80 && ((uint8_t)c & 0xC0) == 0x80) { if (zi < 94) z[zi++] = c; continue; }   /* UTF-8-Folgebyte: gleiche Zelle */
        if (zi < 94) z[zi++] = c;
    }
}
static const char* sim_text(void) {
    if (!ms.vorhanden) return "Kein Mobilfunkmodul gefunden.";
    switch (ms.sim) {
    case 1: return ms.im_netz ? 0 : "Kein Netz.";
    case 2: return "Die SIM-Karte verlangt die PIN (Systemsteuerung > Mobilfunk).";
    case 3: case 5: return "Die SIM-Karte verlangt den PUK.";
    case 7: return "Keine SIM-Karte eingelegt.";
    default: return "Die SIM-Karte ist nicht bereit.";
    }
}
static void kopfzeile(int y) {
    char t[100]; t[0] = 0;
    const char* s = sim_text();
    if (s) { tc(t, s, sizeof t); }
    else { ta(t, "Netz: ", sizeof t); ta(t, ms.netz[0] ? ms.netz : "verbunden", sizeof t); }
    gfx_draw_text(win, 8, y, t, ms.vorhanden && !s ? COLOR_BLACK : rgb(160, 0, 0));
}
/* Leiste (Knoepfe = Tasten) */
static int a_sms_schreiben(void) { return bereich == 1 && sms_modus == 1; }
static int a_waehlen(void) { return bereich == 0 && ms.vorhanden && ms.sim == 1 && ms.im_netz && ms.anruf == 0 && nummer_n > 0; }
static int a_auflegen(void) { return ms.anruf != 0; }
static int a_annehmen(void) { return ms.anruf == 3; }
static int a_antworten(void) { return bereich == 1 && sms_modus == 0 && nach_n > 0 && nach_liste.ausgewaehlt >= 0 && nach[nach_n - 1 - nach_liste.ausgewaehlt].art == 'E'; }
static int a_senden(void) { return a_sms_schreiben() && !senden_aktiv() && ms.sms_senden_frei; }
static int a_loeschen(void) { return (bereich == 1 && sms_modus == 0 && nach_n > 0) || (bereich == 2 && ruf_n > 0); }
static int a_zurueck(void) { return bereich == 2 && ruf_n > 0 && ruf_liste.ausgewaehlt >= 0; }
static int a_an0(void) { return bereich == 0; }
static int a_an1(void) { return bereich == 1; }
static int a_an2(void) { return bereich == 2; }
static int a_details(void) { return bereich == 0; }
static int a_details_an(void) { return details; }
static int a_neu(void) { return bereich == 1 && sms_modus == 0; }
static int a_abbrechen(void) { return a_sms_schreiben(); }
static int a_leeren(void) { return bereich == 2 && ruf_n > 0; }

static const lk_t K[] = {
    { "Anrufen", '1', MOD_STRG, a_an0, 0 }, { "SMS", '2', MOD_STRG, a_an1, 0 }, { "Anrufliste", '3', MOD_STRG, a_an2, 0 },
    LK_TRENNER,
    { "Anwaehlen", '\n', 0, 0, a_waehlen }, { "Auflegen", 'h', MOD_STRG, 0, a_auflegen }, { "Annehmen", 'a', MOD_STRG, 0, a_annehmen },
    { "Details", 'd', MOD_STRG, a_details_an, a_details },
    LK_TRENNER,
    { "Neue SMS", 'n', MOD_STRG, 0, a_neu }, { "Antworten", 'r', MOD_STRG, 0, a_antworten }, { "Senden", '\n', MOD_STRG, 0, a_senden },
    { "Abbrechen", 27, 0, 0, a_abbrechen },
    LK_TRENNER,
    { "Loeschen", KEY_ENTF, 0, 0, a_loeschen }, { "Zurueckrufen", 'b', MOD_STRG, 0, a_zurueck }, { "Liste leeren", 'l', MOD_STRG, 0, a_leeren },
};

static const char TAST[4][3] = { {'1','2','3'}, {'4','5','6'}, {'7','8','9'}, {'*','0','#'} };
#define PAD_X 8
#define PAD_B 56
#define PAD_H 30

static void bereich0_zeichnen(int y0) {
    gfx_draw_text(win, 8, y0 + 4, "Nummer:", COLOR_BLACK);
    feld_zeichnen(72, y0, 300, 22, nummer, 1, 1);
    const char* nm = nummer_n ? kontakt_name(nummer) : 0;
    if (nm) gfx_draw_text(win, 380, y0 + 4, nm, COLOR_BLACK);
    int y = y0 + 28;
    /* Anrufstatus */
    char t[120]; t[0] = 0;
    if (ms.anruf == 3) { ta(t, "Eingehender Anruf: ", sizeof t); const char* n2 = kontakt_name(ms.anruf_nr); ta(t, ms.anruf_nr[0] ? (n2 ? n2 : ms.anruf_nr) : "Nummer unbekannt", sizeof t); }
    else if (ms.anruf == 1 || ms.anruf == 2) { ta(t, ms.anruf == 1 ? "Waehlt " : "Es klingelt bei ", sizeof t); ta(t, ms.anruf_nr, sizeof t); }
    else if (ms.anruf == 4) { ta(t, "Verbunden mit ", sizeof t); ta(t, ms.anruf_nr, sizeof t); ta(t, "  ", sizeof t); tz(t, ms.anruf_dauer_s / 60, sizeof t); ta(t, ":", sizeof t); tz2(t, ms.anruf_dauer_s % 60, sizeof t); }
    else if (ms.anruf_grund == 2) ta(t, "Letzter Anruf: besetzt.", sizeof t);
    else if (ms.anruf_grund == 3) ta(t, "Letzter Anruf: keine Antwort.", sizeof t);
    else if (ms.anruf_grund == 4) ta(t, "Letzter Anruf: Fehler beim Aufbau.", sizeof t);
    gfx_draw_text(win, 8, y, t, ms.anruf ? rgb(0, 0, 160) : COLOR_BLACK);
    kopfzeile(y + 16);
    y += 40;
    for (int r = 0; r < 4; r++) for (int c = 0; c < 3; c++) { char b[2] = { TAST[r][c], 0 }; wg_knopf(PAD_X + c * (PAD_B + 2), y + r * PAD_H, PAD_B, PAD_H - 2, b, 0, 1); }
    wg_knopf(PAD_X, y + 4 * PAD_H, PAD_B, PAD_H - 2, "+", 0, 1);
    wg_knopf(PAD_X + (PAD_B + 2), y + 4 * PAD_H, PAD_B * 2 + 2, PAD_H - 2, "<-", 0, 1);
    gfx_draw_text(win, 200, y - 2, "Adressbuch:", COLOR_BLACK);
    kontaktliste_bauen();
    wg_liste_zeichnen(&kon_liste, 200, y + 14, 312, 138);
    y += 5 * PAD_H + 6;
    if (details) {
        char d[120]; d[0] = 0; ta(d, "Modul: ", sizeof d); ta(d, ms.modell[0] ? ms.modell : "-", sizeof d); ta(d, "   Signal: ", sizeof d); tz(d, ms.rssi == 99 ? 0 : mat_csq_dbm(ms.rssi), sizeof d); ta(d, " dBm", sizeof d);
        y = zeile_zeichnen(8, y, d, COLOR_BLACK);
        y = zeile_zeichnen(8, y, "Sprache laeuft im Modul (AT-Befehle);", COLOR_BLACK);
        y = zeile_zeichnen(8, y, "Win95OS leitet keinen Ton durch.", COLOR_BLACK);
        y = zeile_zeichnen(8, y, "Nur gegen den Modem-Simulator getestet,", COLOR_BLACK);
        y = zeile_zeichnen(8, y, "nicht an echter Hardware.", COLOR_BLACK);
    }
    y = zeile_zeichnen(8, y, "Notrufnummern werden wie jede Nummer gewaehlt.", rgb(96, 96, 96));
    y = zeile_zeichnen(8, y, "Notrufe sind nicht geprueft.", rgb(96, 96, 96));
}

static void bereich1_zeichnen(int y0) {
    if (sms_modus == 0) {
        nachrichtenliste_bauen();
        if (nach_n == 0) gfx_draw_text(win, 8, y0 + 2, "Keine Nachrichten.", COLOR_BLACK); else gfx_draw_text(win, 8, y0 + 2, "Nachrichten (neueste oben, * = ungelesen, > = gesendet):", COLOR_BLACK);
        wg_liste_zeichnen(&nach_liste, 8, y0 + 20, KB - 16, 160);
        int y = y0 + 186;
        if (nach_liste.ausgewaehlt >= 0 && nach_liste.ausgewaehlt < nach_n) {
            struct nachricht* n = &nach[nach_n - 1 - nach_liste.ausgewaehlt];
            char t[100]; t[0] = 0; ta(t, n->art == 'E' ? "Von: " : "An: ", sizeof t);
            const char* nm = kontakt_name(n->nr); ta(t, nm ? nm : n->nr, sizeof t); ta(t, "  ", sizeof t); ta(t, nm ? n->nr : "", sizeof t);
            if (n->art == 'G' && n->status == 2) ta(t, "  (nur teilweise gesendet)", sizeof t);
            gfx_draw_text(win, 8, y, t, COLOR_BLACK);
            feld_zeichnen(8, y + 18, KB - 16, 84, n->text, 0, 5);
        }
        if (loesch_warn >= 0 && bereich == 1) { gfx_draw_text(win, 8, y0 + 294, "Entf nochmals: die Nachricht wird geloescht", rgb(160, 0, 0)); gfx_draw_text(win, 8, y0 + 310, "(auch ihre Zeile in der Datei).", rgb(160, 0, 0)); }
    } else {
        gfx_draw_text(win, 8, y0 + 4, "An:", COLOR_BLACK);
        feld_zeichnen(40, y0, 260, 22, s_nr, s_fokus == 0, 1);
        const char* nm = s_nr[0] ? kontakt_name(s_nr) : 0; if (nm) gfx_draw_text(win, 308, y0 + 4, nm, COLOR_BLACK);
        gfx_draw_text(win, 8, y0 + 30, "Text:", COLOR_BLACK);
        feld_zeichnen(8, y0 + 48, KB - 16, 118, s_text, s_fokus == 1, 7);
        int z = 0, t = 0, u = 0; char zs[100]; zs[0] = 0;
        if (sk_zaehlen(s_text, &z, &t, &u) == 0) {
            tz(zs, z, sizeof zs); ta(zs, z == 1 ? " Zeichen, " : " Zeichen, ", sizeof zs); tz(zs, t, sizeof zs); ta(zs, t == 1 ? " SMS" : " SMS", sizeof zs);
            ta(zs, u ? " (Unicode: 70 Zeichen je SMS, 67 bei mehreren)" : " (GSM: 160 Zeichen je SMS, 153 bei mehreren)", sizeof zs);
        }
        gfx_draw_text(win, 8, y0 + 172, zs, COLOR_BLACK);
        gfx_draw_text(win, 8, y0 + 192, "Verschickt wird erst mit dem Knopf Senden (Strg+Enter).", rgb(96, 96, 96));
        gfx_draw_text(win, 8, y0 + 208, "Die Nachricht wird im Klartext in der Datei", rgb(96, 96, 96));
        gfx_draw_text(win, 8, y0 + 224, "NACHRICHTEN.SMS des Benutzers gespeichert.", rgb(96, 96, 96));
        if (senden_aktiv()) { char b[60]; b[0] = 0; ta(b, "Wird gesendet: Teil ", sizeof b); tz(b, sende_teil + 1, sizeof b); ta(b, " von ", sizeof b); tz(b, sende_anz, sizeof b); gfx_draw_text(win, 8, y0 + 244, b, rgb(0, 0, 160)); }
    }
}

static void bereich2_zeichnen(int y0) {
    anrufliste_bauen();
    gfx_draw_text(win, 8, y0 + 2, ruf_n ? "Anrufe (neueste oben):" : "Keine Anrufe.", COLOR_BLACK);
    wg_liste_zeichnen(&ruf_liste, 8, y0 + 20, KB - 16, 250);
    if (loesch_warn >= 0 && bereich == 2) gfx_draw_text(win, 8, y0 + 278, loesch_warn == 9999 ? "Strg+L nochmals: die ganze Anrufliste wird geleert." : "Entf nochmals: der Eintrag wird geloescht.", rgb(160, 0, 0));
}

static void neu_zeichnen(void) {
    gfx_fill_rect(win, 0, 0, KB, 640, COLOR_GREY);
    wg_fenster_setzen(win);
    leiste_zeichnen(win, K, LK_N(K), KB);
    int y0 = LH + 6;
    if (bereich == 0) bereich0_zeichnen(y0); else if (bereich == 1) bereich1_zeichnen(y0); else bereich2_zeichnen(y0);
    /* Meldungszeile */
    gfx_draw_bevel(win, 0, LH + 386, KB, 22, 0);
    if (meldung[0]) gfx_draw_text(win, 8, LH + 390, meldung, meldung_ok ? rgb(0, 110, 0) : rgb(160, 0, 0));
    gfx_flush();
}

/* ───────── Eingabe ───────── */
static int utf8_an(char* d, int max, int c) {   /* Zeichen (Latin-1 / Euro) an Text haengen; Rueckgabe 1 wenn angehaengt */
    int cp = c == 0x80 ? 0x20AC : c;
    int n = tl(d);
    char tmp[8]; int k = sk_utf8_an(tmp, 0, 8, (uint32_t)cp); if (k <= 0 || n + k >= max) return 0;
    for (int i = 0; i < k; i++) d[n + i] = tmp[i];
    d[n + k] = 0; return 1;
}
static void utf8_weg(char* d) {
    int n = tl(d); if (!n) return;
    n--; while (n > 0 && ((uint8_t)d[n] & 0xC0) == 0x80) n--;
    d[n] = 0;
}
static void nummer_eingeben(int c) {
    if (c == '\b') { if (nummer_n) nummer[--nummer_n] = 0; return; }
    if ((c >= '0' && c <= '9') || c == '*' || c == '#' || (c == '+' && nummer_n == 0)) { if (nummer_n < 30) { nummer[nummer_n++] = (char)c; nummer[nummer_n] = 0; } }
}
static void waehlen(void) {
    if (!a_waehlen()) { if (!ms.vorhanden) melde("Kein Mobilfunkmodul gefunden.", 0); else if (nummer_n == 0) melde("Keine Nummer eingegeben.", 0); else melde("Waehlen ist nicht moeglich: SIM nicht bereit, kein Netz oder ein Anruf laeuft.", 0); return; }
    if (mat_nummer_ok(nummer)) { if (mobil_anruf(0, nummer) != 0) melde("Das Modul nimmt den Anruf nicht an.", 0); else melde("", 1); }
    else melde("Die Nummer enthaelt unzulaessige Zeichen.", 0);
}
static void sms_loeschen(void) {
    int sel = nach_liste.ausgewaehlt; if (nach_n == 0 || sel < 0 || sel >= nach_n) return;
    if (loesch_warn != sel) { loesch_warn = sel; dirty = 1; return; }
    int i = nach_n - 1 - sel;
    struct nachricht tmp[1]; tmp[0] = nach[i];
    for (int k = i; k + 1 < nach_n; k++) nach[k] = nach[k + 1];
    nach_n--;
    if (nachrichten_speichern() != 0) { for (int k = nach_n; k > i; k--) nach[k] = nach[k - 1]; nach[i] = tmp[0]; nach_n++; melde("Die Nachrichtendatei konnte nicht geschrieben werden: nichts geloescht.", 0); }
    else melde("Nachricht geloescht.", 1);
    loesch_warn = -1; nach_liste.ausgewaehlt = nach_n ? (sel < nach_n ? sel : nach_n - 1) : -1;
}
static void ruf_loeschen(int alle) {
    int sel = ruf_liste.ausgewaehlt;
    if (ruf_n == 0) return;
    if (!alle && (sel < 0 || sel >= ruf_n)) return;
    int marke = alle ? 9999 : sel;
    if (loesch_warn != marke) { loesch_warn = marke; dirty = 1; return; }
    static struct anruf sich[MAX_ANRUFE]; int sn = ruf_n; for (int k = 0; k < ruf_n; k++) sich[k] = ruf[k];
    if (alle) ruf_n = 0; else { int i = ruf_n - 1 - sel; for (int k = i; k + 1 < ruf_n; k++) ruf[k] = ruf[k + 1]; ruf_n--; }
    if (anrufe_speichern() != 0) { for (int k = 0; k < sn; k++) ruf[k] = sich[k]; ruf_n = sn; melde("Die Anrufliste konnte nicht geschrieben werden: nichts geloescht.", 0); }
    else melde(alle ? "Anrufliste geleert." : "Eintrag geloescht.", 1);
    loesch_warn = -1; ruf_liste.ausgewaehlt = ruf_n ? 0 : -1;
}
static void bereich_setzen(int b) { bereich = b; loesch_warn = -1; meldung[0] = 0; dirty = 1; }

static void taste(int c, int mod) {
    int k = (c >= 'A' && c <= 'Z') ? c + 32 : c;
    dirty = 1;
    if (c != KEY_ENTF && !((mod & MOD_STRG) && k == 'l')) loesch_warn = -1;
    if (mod & MOD_STRG) {
        switch (k) {
        case '1': bereich_setzen(0); return;
        case '2': bereich_setzen(1); return;
        case '3': bereich_setzen(2); return;
        case 'h': if (ms.anruf) { selbst_beendet = 1; mobil_anruf(2, 0); } return;
        case 'a': if (ms.anruf == 3) mobil_anruf(1, 0); return;
        case 'd': if (bereich == 0) details = !details; return;
        case 'n': if (a_neu()) { sms_modus = 1; s_fokus = 0; meldung[0] = 0; } return;
        case 'r': if (a_antworten()) { struct nachricht* n = &nach[nach_n - 1 - nach_liste.ausgewaehlt]; tc(s_nr, n->nr, sizeof s_nr); t0(s_text, sizeof s_text); sms_modus = 1; s_fokus = 1; meldung[0] = 0; } return;
        case '\n': case '\r': if (a_sms_schreiben()) senden_beginnen(); return;
        case 'b': if (a_zurueck()) { struct anruf* a = &ruf[ruf_n - 1 - ruf_liste.ausgewaehlt]; tc(nummer, a->nr, sizeof nummer); nummer_n = tl(nummer); bereich_setzen(0); } return;
        case 'l': if (bereich == 2) ruf_loeschen(1); return;
        }
        return;
    }
    if (bereich == 0) {
        if (c == '\n' || c == '\r') { waehlen(); return; }
        if (c == 27) { if (ms.anruf) { selbst_beendet = 1; mobil_anruf(2, 0); } return; }
        if (c == '\b' || c == '*' || c == '#' || c == '+' || (c >= '0' && c <= '9')) { nummer_eingeben(c); meldung[0] = 0; }
        return;
    }
    if (bereich == 1) {
        if (sms_modus == 1) {
            if (c == 27) { if (!senden_aktiv()) { sms_modus = 0; meldung[0] = 0; } return; }
            if (c == '\t') { s_fokus = !s_fokus; return; }
            if (senden_aktiv()) return;
            if (s_fokus == 0) {
                if (c == '\n' || c == '\r') { s_fokus = 1; return; }
                if (c == '\b') { int n = tl(s_nr); if (n) s_nr[n - 1] = 0; return; }
                if ((c >= '0' && c <= '9') || c == '+' || c == ' ' || c == '-' || c == '/' || c == '(' || c == ')') { int n = tl(s_nr); if (n < 30) { s_nr[n] = (char)c; s_nr[n + 1] = 0; } }
                return;
            }
            if (c == '\b') { utf8_weg(s_text); return; }
            if (c == '\n' || c == '\r') { utf8_an(s_text, (int)sizeof s_text, '\n'); return; }
            if (c >= 32 && c != 127 && c <= 255) utf8_an(s_text, (int)sizeof s_text, c);
            return;
        }
        if (c == KEY_ENTF) { sms_loeschen(); return; }
        if (c == KEY_HOCH) { if (nach_liste.ausgewaehlt > 0) nach_liste.ausgewaehlt--; return; }
        if (c == KEY_RUNTER) { if (nach_liste.ausgewaehlt + 1 < nach_n) nach_liste.ausgewaehlt++; return; }
        if (c == '\n' || c == '\r') { taste('r', MOD_STRG); return; }
        return;
    }
    if (c == KEY_ENTF) { ruf_loeschen(0); return; }
    if (c == KEY_HOCH) { if (ruf_liste.ausgewaehlt > 0) ruf_liste.ausgewaehlt--; return; }
    if (c == KEY_RUNTER) { if (ruf_liste.ausgewaehlt + 1 < ruf_n) ruf_liste.ausgewaehlt++; return; }
    if (c == '\n' || c == '\r') { taste('b', MOD_STRG); return; }
}

static void als_gelesen(void) {
    if (bereich != 1 || sms_modus != 0 || nach_liste.ausgewaehlt < 0 || nach_liste.ausgewaehlt >= nach_n) return;
    struct nachricht* n = &nach[nach_n - 1 - nach_liste.ausgewaehlt];
    if (n->art == 'E' && n->status == 0) { n->status = 1; if (nachrichten_speichern() != 0) { n->status = 0; melde("Die Nachrichtendatei konnte nicht geschrieben werden.", 0); } }
}

static void klick(int mx, int my) {
    if (my < LH) { int c, m; if (leiste_klick(K, LK_N(K), KB, mx, my, &c, &m)) taste(c, m); return; }
    int y0 = LH + 6;
    if (bereich == 0) {
        int y = y0 + 28 + 40;
        for (int r = 0; r < 4; r++) for (int c = 0; c < 3; c++)
            if (wg_knopf_getroffen(PAD_X + c * (PAD_B + 2), y + r * PAD_H, PAD_B, PAD_H - 2, mx, my)) { taste(TAST[r][c], 0); return; }
        if (wg_knopf_getroffen(PAD_X, y + 4 * PAD_H, PAD_B, PAD_H - 2, mx, my)) { taste('+', 0); return; }
        if (wg_knopf_getroffen(PAD_X + (PAD_B + 2), y + 4 * PAD_H, PAD_B * 2 + 2, PAD_H - 2, mx, my)) { taste('\b', 0); return; }
        int i = wg_liste_klick(&kon_liste, 200, y + 14, 312, 138, mx, my);
        if (i >= 0 && i < kon_n) { char n2[34]; if (sk_nummer_normieren(kon[i].tel, n2)) { tc(nummer, n2, sizeof nummer); nummer_n = tl(nummer); } meldung[0] = 0; dirty = 1; }
        return;
    }
    if (bereich == 1) {
        if (sms_modus == 0) { int i = wg_liste_klick(&nach_liste, 8, y0 + 20, KB - 16, 160, mx, my); if (i >= 0) { nach_liste.ausgewaehlt = i; loesch_warn = -1; als_gelesen(); dirty = 1; } }
        else {
            if (mx >= 40 && mx < 300 && my >= y0 && my < y0 + 22) s_fokus = 0;
            else if (my >= y0 + 48 && my < y0 + 166) s_fokus = 1;
            dirty = 1;
        }
        return;
    }
    int i = wg_liste_klick(&ruf_liste, 8, y0 + 20, KB - 16, 250, mx, my);
    if (i >= 0) { ruf_liste.ausgewaehlt = i; loesch_warn = -1; dirty = 1; }
}

void _start(void) {
    LH = leiste_hoehe(K, LK_N(K), KB);
    win = win_create("Telefon", 110, 10, KB + 6, LH + 330 + 22 + 30 + 56);
    if (win < 0) sys_exit();
    t0(&ms, sizeof ms); ms.groesse = (int32_t)sizeof ms;
    t0(grp, sizeof grp);
    if (mobil_profil(profil, (int)sizeof profil) != 0) tc(profil, "C:\\", sizeof profil);
    tc(nach_pfad, profil, sizeof nach_pfad); ta(nach_pfad, "NACHRICHTEN.SMS", sizeof nach_pfad);
    tc(ruf_pfad, profil, sizeof ruf_pfad); ta(ruf_pfad, "ANRUFE.DAT", sizeof ruf_pfad);
    {   char a[264]; int ds = 0;                          /* Doppelklick auf eine .SMS-Datei: diese Datei, Bereich SMS */
        if (start_arg(a, 264) > 0) { int l = tl(a); if (l > 4 && (a[l - 4] == '.') && (a[l - 3] | 32) == 's' && (a[l - 2] | 32) == 'm' && (a[l - 1] | 32) == 's') { tc(nach_pfad, a, sizeof nach_pfad); ds = 1; } }
        int r = nachrichten_laden();
        if (r < 0) { char t[100]; t[0] = 0; tz(t, -r, sizeof t); ta(t, " Zeile(n) der Nachrichtendatei sind nicht lesbar - beim naechsten Speichern gehen sie verloren.", sizeof t); melde(t, 0); }
        else if (r == 1 && ds) melde("Datei nicht gefunden - sie wird mit der ersten Nachricht angelegt.", 0);
        if (ds) bereich = 1;
    }
    anrufe_laden(); kontakte_laden();
    wg_liste_init(&kon_liste, kon_zeilen, 0); wg_liste_init(&nach_liste, nl_zeilen, 0); wg_liste_init(&ruf_liste, rl_zeilen, 0);
    nach_liste.ausgewaehlt = nach_n ? 0 : -1; ruf_liste.ausgewaehlt = ruf_n ? 0 : -1;
    mobil_status(&ms);
    alt_anruf = ms.anruf; if (alt_anruf) { war_verbunden = (alt_anruf == 4); alt_ein = (alt_anruf == 3); tc(alt_nr, ms.anruf_nr, sizeof alt_nr); }
    uint64_t letzte = 0;
    struct event e;
    for (;;) {
        int ende = 0;
        while (evt_poll(&e)) {
            if (e.type == EVT_CLOSE) ende = 1;
            else if (e.type == EVT_REDRAW) dirty = 1;
            else if (e.type == EVT_KEY) taste(e.param1, e.param2);
            else if (e.type == EVT_CLICK) klick(e.param1, e.param2);
            else if (e.type == EVT_SCROLL) {
                if (bereich == 1 && sms_modus == 0) wg_liste_rollen(&nach_liste, e.param1);
                else if (bereich == 2) wg_liste_rollen(&ruf_liste, e.param1);
                else if (bereich == 0) wg_liste_rollen(&kon_liste, e.param1);
                dirty = 1;
            }
        }
        if (ende) break;
        uint64_t jetzt = sys_get_ticks();
        if (jetzt - letzte >= 10) {                        /* alle 100 ms: Modul abfragen */
            letzte = jetzt;
            struct mobil_status n; t0(&n, sizeof n); n.groesse = (int32_t)sizeof n;
            if (mobil_status(&n) == 0) {
                int geaendert = n.anruf != ms.anruf || n.anruf_dauer_s != ms.anruf_dauer_s || n.sim != ms.sim || n.im_netz != ms.im_netz || n.vorhanden != ms.vorhanden || n.sms_senden_frei != ms.sms_senden_frei || n.anruf_grund != ms.anruf_grund;
                ms = n; if (geaendert) dirty = 1;
                anrufe_beobachten();
                if (ms.sms_wartend > 0) sms_abholen();
            }
            senden_pruefen();
            if (bereich == 1 && sms_modus == 0) als_gelesen();
        }
        if (dirty) { dirty = 0; neu_zeichnen(); }
        sys_sleep(20);
    }
    win_destroy(win);
    sys_exit();
}
