/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Host-Test fuer kernel/uhr_protokoll.h:  gcc -O2 -Wall -Ikernel -o /tmp/uhr_protokoll_test tools/uhr_protokoll_test.c && /tmp/uhr_protokoll_test */
#include <stdio.h>
#include <string.h>
#include "uhr_protokoll.h"

static int fehler;
#define PRUEFE(b, ...) do { if (!(b)) { printf("FEHLER: " __VA_ARGS__); printf("\n"); fehler++; } } while (0)

static int uuid_gleich(const char* text, const uint8_t* b) {   /* Textform gegen ATT-Bytefolge (von hinten) */
    uint8_t roh[16]; int n = 0;
    for (const char* p = text; *p && n < 16; p++) {
        if (*p == '-') continue;
        unsigned v; sscanf(p, "%2x", &v); roh[n++] = (uint8_t)v; p++;
    }
    for (int i = 0; i < 16; i++) if (roh[15 - i] != b[i]) return 0;
    return n == 16;
}

static void pruefe_rahmen(const char* was, uint8_t typ, const uint8_t* nutz, uint32_t n, const char* soll) {
    uint8_t r[UHR_RAHMEN_MAX]; char ist[2 * UHR_RAHMEN_MAX + 1];
    uint32_t len = uhr_rahmen_bauen(r, typ, nutz, n);
    for (uint32_t i = 0; i < len; i++) sprintf(ist + 2 * i, "%02x", r[i]);
    PRUEFE(strcmp(ist, soll) == 0, "%s: %s statt %s", was, ist, soll);
}

static int fuettern(struct uhr_empfang* e, const uint8_t* d, uint32_t n) {   /* Ergebnis des letzten Ereignisses */
    int r = 0;
    for (uint32_t i = 0; i < n; i++) { int k = uhr_empfang_byte(e, d[i]); if (k) r = k; }
    return r;
}

int main(void) {
    PRUEFE(uhr_crc16((const uint8_t*)"123456789", 9) == 0x29B1, "CRC-16/CCITT-FALSE Pruefwert %04x", uhr_crc16((const uint8_t*)"123456789", 9));
    const uint8_t d[] = UHR_UUID_DIENST, s[] = UHR_UUID_SCHREIBEN, b[] = UHR_UUID_BENACHRICHTIGEN;
    PRUEFE(uuid_gleich("8519cb0e-d7a4-4c31-9d5d-3b2d9a730aba", d), "UUID Dienst");
    PRUEFE(uuid_gleich("880a34cf-5ac8-4141-9892-09f94884eb7a", s), "UUID Schreiben");
    PRUEFE(uuid_gleich("82cd4839-644f-4eea-8ec5-acbf28f8cd1e", b), "UUID Benachrichtigen");
    /* Version 4: Byte 6 der Textform = obere Nibble 4, Variante 8..b */
    PRUEFE((d[9] >> 4) == 4 && (d[7] >> 6) == 2, "Dienst-UUID ist keine Version 4");
    PRUEFE((s[9] >> 4) == 4 && (s[7] >> 6) == 2, "Schreiben-UUID ist keine Version 4");
    PRUEFE((b[9] >> 4) == 4 && (b[7] >> 6) == 2, "Benachrichtigen-UUID ist keine Version 4");

    /* Beispielrahmen aus docs/protokoll-v1.md (Uhr-Repo), Byte fuer Byte */
    static const uint8_t m[] = { 0, 'H','A','L','L','O',' ','9','5' };
    static const uint8_t wk[] = { 1, 1, 7, 30, 0x1F, 1 };
    static const uint8_t leer = 0;
    static const uint8_t st[5] = { 1, 0, 1, 23, 40 }, fw[2] = { 4, 5 };
    uint8_t nutz[6];
    int64_t ortszeit = 1813066662LL;   /* 2027-06-15 13:37:42 */
    PRUEFE(uhr_zeit_packen(nutz, 946684799LL) == -1 && uhr_zeit_packen(nutz, 4102444800LL) == -1, "Jahre ausserhalb 2000..2099");
    PRUEFE(uhr_zeit_packen(nutz, 951868799LL) == 0 && nutz[0] == 0 && nutz[1] == 2 && nutz[2] == 29, "29.2.2000");
    PRUEFE(uhr_zeit_packen(nutz, ortszeit) == 0 && memcmp(nutz, "\x1b\x06\x0f\x0d\x25\x2a", 6) == 0,
           "Zeit packen %u-%u-%u %u:%u:%u", nutz[0], nutz[1], nutz[2], nutz[3], nutz[4], nutz[5]);
    pruefe_rahmen("ZEIT_LESEN", UHR_ZEIT_LESEN, 0, 0, "a5010200ce9d");
    pruefe_rahmen("ZEIT_SETZEN", UHR_ZEIT_SETZEN, nutz, 6, "a50101061b060f0d252a80eb");
    pruefe_rahmen("Antwort ZEIT_SETZEN", UHR_ZEIT_SETZEN | UHR_ANTWORT, 0, 0, "a501810005d3");
    pruefe_rahmen("MELDUNG", UHR_MELDUNG, m, sizeof m, "a50103090048414c4c4f2039350049");
    pruefe_rahmen("WECKER_SETZEN", UHR_WECKER_SETZEN, wk, sizeof wk, "a50104060101071e1f01cbb8");
    pruefe_rahmen("leere Weckerliste", UHR_WECKER_SETZEN, &leer, 1, "a501040100851d");
    pruefe_rahmen("STOPPUHR_STATUS", UHR_STOPPUHR_STATUS, 0, 0, "a50106000a51");
    pruefe_rahmen("Antwort STOPPUHR", UHR_STOPPUHR_STATUS | UHR_ANTWORT, st, 5, "a50186050100011728df9d");
    pruefe_rahmen("Fehlerrahmen", UHR_FEHLERRAHMEN, fw, 2, "a501ff020405ff02");
    /* Langer Rahmen (64 Zeichen) byteweise, Muell davor */
    uint8_t text[1 + UHR_MELDUNG_MAX + 1]; memset(text, 'A', sizeof text); text[0] = 1;
    uint8_t rahmen[UHR_RAHMEN_MAX]; uint32_t rn = uhr_rahmen_bauen(rahmen, UHR_MELDUNG, text, 1 + UHR_MELDUNG_MAX);
    PRUEFE(rn == UHR_KOPF + 1 + UHR_MELDUNG_MAX + 2, "lange Rahmenlaenge");
    PRUEFE(uhr_stuecke(rn, 23) == (rn + 19) / 20 && uhr_stuecke(rn, 185) == 1, "Stueckzahl");
    struct uhr_empfang e; memset(&e, 0, sizeof e);
    PRUEFE(fuettern(&e, (const uint8_t*)"\x00\x13", 2) == 0, "Muell vor dem Sync");
    int r = fuettern(&e, rahmen, rn);
    PRUEFE(r == 1 && e.typ == UHR_MELDUNG && e.laenge == 1 + UHR_MELDUNG_MAX && memcmp(uhr_nutz(&e), text, e.laenge) == 0, "langer Rahmen r=%d", r);
    rahmen[6] ^= 0x40;
    r = fuettern(&e, rahmen, rn);
    PRUEFE(r == -1, "falsche Pruefsumme muss -1 liefern, war %d", r);
    rn = uhr_rahmen_bauen(rahmen, UHR_ZEIT_LESEN, 0, 0);
    PRUEFE(fuettern(&e, rahmen, rn) == 1 && e.typ == UHR_ZEIT_LESEN && e.laenge == 0, "Rahmen nach Fehler");
    static const uint8_t zulang[4] = { 0xA5, 1, 1, 200 };
    PRUEFE(fuettern(&e, zulang, 4) == -1, "zu lange Nutzlast");
    rahmen[1] = 2;
    uint16_t c = uhr_crc16(rahmen + 1, 3); rahmen[4] = (uint8_t)c; rahmen[5] = (uint8_t)(c >> 8);
    r = fuettern(&e, rahmen, rn);
    PRUEFE(r == 2 && e.version == 2, "andere Version r=%d", r);
    PRUEFE(uhr_rahmen_bauen(rahmen, 1, text, UHR_NUTZ_MAX + 1) == 0, "Nutzlast zu gross");

    /* Umschreiben nach ASCII */
    char a[80]; int n = uhr_ascii("Gr\xc3\xbc\xc3\x9f" "e \xe2\x80\x9e" "A\xe2\x80\x9c 5\xe2\x82\xac \xf0\x9f\x99\x82\n", a, sizeof a - 1);
    a[n] = 0;
    PRUEFE(strcmp(a, "Gruesse \"A\" 5EUR ? ") == 0, "Umschreiben: '%s'", a);
    char zu[100]; memset(zu, 'x', 64); strcpy(zu + 64, "\xc3\xa4");
    PRUEFE(uhr_ascii(zu, 0, 0) == 66, "volle Laenge wird gemeldet");
    PRUEFE(uhr_ascii("\xc3", a, 8) == 1, "abgebrochenes UTF-8");
    printf(fehler ? "%d Fehler\n" : "OK, 0 Fehler\n", fehler);
    return fehler ? 1 : 0;
}
