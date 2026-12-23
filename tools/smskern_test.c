/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Hosttest fuer userlib/smskern.h gegen die unabhaengige Python-Umsetzung (tools/smskern_ref.py).
 *   gcc -O2 -Wall -Wextra -iquote userlib -o /tmp/smskern_test tools/smskern_test.c
 *   python3 tools/smskern_ref.py | /tmp/smskern_test
 * Alle Nummern, Texte und Zeitstempel sind erfunden. */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "smskern.h"

static int fehler = 0, geprueft = 0;
#define PRUEFE(b, ...) do { geprueft++; if (!(b)) { fehler++; printf("FEHLER Zeile %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static int hexbytes(const char* h, char* out, int max) {
    int n = 0;
    if (strcmp(h, "-") == 0) { out[0] = 0; return 0; }
    for (; h[0] && h[1]; h += 2) { unsigned v; sscanf((char[3]){h[0], h[1], 0}, "%x", &v); if (n + 1 >= max) break; out[n++] = (char)v; }
    out[n] = 0; return n;
}

int main(void) {
    /* feste Werte */
    { struct sk_teil t[2]; int n = sk_senden_bauen("+46708251358", "hellohello", 0, t, 2);
      PRUEFE(n == 1, "hellohello Teile %d", n);
      PRUEFE(strcmp(t[0].hex + strlen(t[0].hex) - 20, "0AE8329BFD4697D9EC37") == 0, "hellohello Nutzdaten %s", t[0].hex); }
    { char o[32];
      PRUEFE(sk_nummer_normieren("0170 123-4567", o) == 11 && strcmp(o, "01701234567") == 0, "norm1 %s", o);
      PRUEFE(sk_nummer_normieren("0049 170 1234567", o) == 13 && strcmp(o, "+491701234567") == 0, "norm2 %s", o);
      PRUEFE(sk_nummer_normieren("+49 (170) 12.34", o) > 0 && strcmp(o, "+491701234") == 0, "norm3 %s", o);
      PRUEFE(sk_nummer_normieren("12a4", o) == 0, "norm4");
      PRUEFE(sk_nummer_normieren("", o) == 0, "norm5");
      PRUEFE(sk_nummer_normieren("1234567890123456789012", o) == 0, "norm6"); }
    { int z, t, u;
      PRUEFE(sk_zaehlen("abc", &z, &t, &u) == 0 && z == 3 && t == 1 && u == 0, "zaehlen1");
      PRUEFE(sk_zaehlen("abc\xE2\x82\xAC", &z, &t, &u) == 0 && z == 4 && t == 1 && u == 0, "zaehlen2");
      PRUEFE(sk_zaehlen("\xD0\x96", &z, &t, &u) == 0 && z == 1 && t == 1 && u == 1, "zaehlen3");
      PRUEFE(sk_zaehlen("\xff", &z, &t, &u) == -1, "zaehlen4 ungueltig"); }
    { struct sk_teil t[2];
      PRUEFE(sk_senden_bauen("+49123", "", 1, t, 2) == -3, "leer");
      PRUEFE(sk_senden_bauen("+49x23", "a", 1, t, 2) == -1, "nummer");
      char lang[400]; memset(lang, 'a', 399); lang[399] = 0;
      PRUEFE(sk_senden_bauen("+49123", lang, 1, t, 2) == -2, "zu lang"); }

    /* Vektoren aus der Python-Umsetzung */
    char zeile[4096]; int s_zeilen = 0, d_zeilen = 0;
    static struct sk_teil teile[SK_TEILE_MAX];
    while (fgets(zeile, sizeof zeile, stdin)) {
        char* f[16]; int nf = 0;
        for (char* p = strtok(zeile, " \n"); p && nf < 16; p = strtok(0, " \n")) f[nf++] = p;
        if (nf < 3) continue;
        if (f[0][0] == 'S' && nf == 8 + 0) {
            /* S nummer texthex ref idx anzahl len hex */
            char text[SK_TEXT_MAX + 4]; hexbytes(f[2], text, sizeof text);
            int ref = atoi(f[3]), idx = atoi(f[4]), anz = atoi(f[5]), ln = atoi(f[6]);
            char nr[32]; sk_nummer_normieren(f[1], nr);
            int n = sk_senden_bauen(nr, text, ref, teile, SK_TEILE_MAX);
            s_zeilen++;
            PRUEFE(n == anz, "S %s: Teile %d erwartet %d", f[1], n, anz);
            if (n == anz && idx < n) {
                PRUEFE(teile[idx].tpdu_len == ln, "S %s Teil %d: Laenge %d erwartet %d", f[1], idx, teile[idx].tpdu_len, ln);
                PRUEFE(strcmp(teile[idx].hex, f[7]) == 0, "S %s Teil %d:\n  %s\n  %s", f[1], idx, teile[idx].hex, f[7]);
            }
            int zz, tt, uu;
            if (sk_zaehlen(text, &zz, &tt, &uu) == 0) PRUEFE(tt == anz, "zaehlen Teile %d erwartet %d", tt, anz);
        } else if (f[0][0] == 'D' && nf == 8) {
            char erw[SK_TEXT_MAX]; hexbytes(f[3], erw, sizeof erw);
            struct sk_nachricht m;
            int r = sk_deliver_lesen(f[1], &m);
            d_zeilen++;
            PRUEFE(r == 0, "D lesen %d", r);
            if (r) continue;
            PRUEFE(strcmp(m.nummer, f[2]) == 0, "D Nummer %s erwartet %s", m.nummer, f[2]);
            PRUEFE(strcmp(m.text, erw) == 0, "D Text '%s' erwartet '%s'", m.text, erw);
            char zt[48]; snprintf(zt, sizeof zt, "%04d-%02d-%02d_%02d:%02d:%02d_tz=%d", m.jahr, m.mon, m.tag, m.std, m.min, m.sek, m.tz_viertel);
            PRUEFE(strcmp(zt, f[4]) == 0, "D Zeit %s erwartet %s", zt, f[4]);
            int ref = atoi(f[5]), tot = atoi(f[6]), seq = atoi(f[7]);
            if (tot) PRUEFE(m.verkettet && m.ref == ref && m.gesamt == tot && m.teil == seq, "D Verkettung %d/%d/%d", m.ref, m.gesamt, m.teil);
            else PRUEFE(!m.verkettet, "D nicht verkettet");
        }
    }
    PRUEFE(s_zeilen >= 50 && d_zeilen >= 8, "zu wenige Vektoren (S %d, D %d)", s_zeilen, d_zeilen);

    /* Roundtrip: gebaute SUBMIT-PDU lesen? (SUBMIT wird bewusst nicht gelesen -> -3) */
    { struct sk_teil t[2]; sk_senden_bauen("+49123456", "Test", 1, t, 2);
      struct sk_nachricht m; PRUEFE(sk_deliver_lesen(t[0].hex, &m) == -3 && m.art == 1, "SUBMIT wird nicht als DELIVER gelesen"); }
    /* kaputte PDUs */
    { struct sk_nachricht m;
      PRUEFE(sk_deliver_lesen("0791", &m) == -2, "kurz");
      PRUEFE(sk_deliver_lesen("ZZ", &m) == -1, "hex");
      PRUEFE(sk_deliver_lesen("07911326040000F0040D91945111325476F80000", &m) == -2, "abgeschnitten");
      PRUEFE(sk_deliver_lesen("07911326040000F0040D91945111325476F80000622191127090400BC8309BFD", &m) == -2, "UD abgeschnitten"); }
    printf("%d Pruefungen (S %d, D %d), %d Fehler\n", geprueft, s_zeilen, d_zeilen, fehler);
    if (!fehler) printf("alles ok\n");
    return fehler != 0;
}
