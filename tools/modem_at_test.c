/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * Test der AT-Auswertung (kernel/modem_at.h) am PC: gcc -O2 -iquote kernel -o modem_at_test tools/modem_at_test.c
 * Die erwarteten Werte stammen aus den Beispielen der Spezifikation (3GPP TS 27.007/27.005), von Hand eingesetzt.
 * Alle Nummern und Namen sind erfunden. */
#include <stdio.h>
#include <string.h>
#include "modem_at.h"
static int fehler;
#define PRUEFE(b) do { if (!(b)) { printf("FEHLER Zeile %d: %s\n", __LINE__, #b); fehler++; } } while (0)

static int zeilen(const char* roh, char out[][MAT_ZEILE], int max) {
    struct mat_leser l; mat_leser_leeren(&l); int n = 0;
    for (const char* p = roh; *p; p++) if (mat_zeichen(&l, (uint8_t)*p)) { if (n < max) { strcpy(out[n], l.z); n++; } mat_leser_leeren(&l); }
    return n;
}
int main(void) {
    char z[16][MAT_ZEILE]; int c, k;
    int n = zeilen("\r\n+CSQ: 17,99\r\n\r\nOK\r\n", z, 16);
    PRUEFE(n == 2); PRUEFE(!strcmp(z[0], "+CSQ: 17,99")); PRUEFE(!strcmp(z[1], "OK"));
    n = zeilen("\r\n> ", z, 16); PRUEFE(n == 1); PRUEFE(!strcmp(z[0], "> "));
    PRUEFE(mat_klasse("OK", &c) == MAT_OK);
    PRUEFE(mat_klasse("ERROR", &c) == MAT_ERROR);
    PRUEFE(mat_klasse("+CME ERROR: 10", &c) == MAT_CME && c == 10);
    PRUEFE(mat_klasse("+CMS ERROR: 330", &c) == MAT_CMS && c == 330);
    PRUEFE(mat_klasse("+CME ERROR: SIM not inserted", &c) == MAT_CME && c == -1);
    PRUEFE(mat_klasse("NO CARRIER", &c) == MAT_NO_CARRIER);
    PRUEFE(mat_klasse("RING", &c) == MAT_RING);
    PRUEFE(mat_klasse("+CLIP: \"+4930123456\",145", &c) == MAT_CLIP);
    PRUEFE(mat_klasse("+CMTI: \"SM\",3", &c) == MAT_CMTI);
    PRUEFE(mat_klasse("+COPS: 0", &c) == MAT_ANDERE);
    int rssi, ber, st, act; char t[40];
    PRUEFE(mat_csq("+CSQ: 17,99", &rssi, &ber) && rssi == 17 && ber == 99);
    PRUEFE(mat_csq_dbm(17) == -79); PRUEFE(mat_csq_dbm(0) == -113); PRUEFE(mat_csq_dbm(31) == -51); PRUEFE(mat_csq_dbm(99) == 0);
    PRUEFE(mat_csq_balken(1) == 0); PRUEFE(mat_csq_balken(17) == 3); PRUEFE(mat_csq_balken(31) == 5); PRUEFE(mat_csq_balken(99) == 0);
    PRUEFE(mat_creg("+CREG: 2,1,\"00A1\",\"0B2C\"", 1, &st) && st == 1);
    PRUEFE(mat_creg("+CREG: 5", 0, &st) && st == 5);
    PRUEFE(mat_creg("+CEREG: 0,5", 1, &st) && st == 5);
    PRUEFE(mat_creg("+CEREG: 1,\"1A2B\",\"0000C3D4\",7", 0, &st) && st == 1);
    PRUEFE(mat_cpin("+CPIN: READY") == SIM_BEREIT);
    PRUEFE(mat_cpin("+CPIN: SIM PIN") == SIM_PIN);
    PRUEFE(mat_cpin("+CPIN: SIM PUK") == SIM_PUK);
    PRUEFE(mat_cpin("+CPIN: SIM PIN2") == SIM_PIN2);
    PRUEFE(mat_cpin("+CPIN: PH-SIM PIN") == SIM_ANDERE_SPERRE);
    PRUEFE(mat_cpin("+CSQ: 1,1") == -1);
    PRUEFE(mat_cops("+COPS: 0,0,\"Testnetz Eins\",7", t, sizeof t, &act) && !strcmp(t, "Testnetz Eins") && act == 7);
    PRUEFE(mat_cops("+COPS: 0,0,\"Altnetz\"", t, sizeof t, &act) && !strcmp(t, "Altnetz") && act == -1);
    PRUEFE(!mat_cops("+COPS: 0", t, sizeof t, &act));
    PRUEFE(!strcmp(mat_funktechnik(7), "4G")); PRUEFE(!strcmp(mat_funktechnik(2), "3G")); PRUEFE(!strcmp(mat_funktechnik(0), "2G"));
    PRUEFE(mat_clip("+CLIP: \"+4930123456\",145,\"\",0,\"\",0", t, sizeof t) && !strcmp(t, "+4930123456"));
    int idx;
    PRUEFE(mat_cmti("+CMTI: \"SM\",12", t, sizeof t, &idx) && !strcmp(t, "SM") && idx == 12);
    PRUEFE(mat_cme_text(10) && mat_cme_text(16) && !mat_cme_text(9999));
    PRUEFE(mat_cms_text(330) && mat_cms_text(322) && !mat_cms_text(1));
    PRUEFE(mat_zeit_ms("AT") == 1500); PRUEFE(mat_zeit_ms("AT+CMGS=25") == 60000); PRUEFE(mat_zeit_ms("AT+CSQ") == 5000);
    int dir, stat, laenge;
    PRUEFE(mat_clcc("+CLCC: 1,1,4,0,0,\"+4930123456\",145", &dir, &stat, t, sizeof t) && dir == 1 && stat == 4 && !strcmp(t, "+4930123456"));
    PRUEFE(mat_clcc("+CLCC: 1,0,2,0,0", &dir, &stat, t, sizeof t) && dir == 0 && stat == 2 && t[0] == 0);
    PRUEFE(mat_cmgl("+CMGL: 3,1,,23", &idx, &stat, &laenge) && idx == 3 && stat == 1 && laenge == 23);
    PRUEFE(mat_cmgl("+CMGL: 12,0,\"\",159", &idx, &stat, &laenge) && idx == 12 && stat == 0 && laenge == 159);
    PRUEFE(mat_cpinr("+CPINR: SIM PIN,2,3", &idx) && idx == 2);
    PRUEFE(!mat_cpinr("+CPIN: READY", &idx));
    PRUEFE(mat_ist_hex("0791AB") && !mat_ist_hex("07 91") && !mat_ist_hex(""));
    PRUEFE(mat_nummer_ok("+4930123456") && mat_nummer_ok("112") && mat_nummer_ok("*#06#") && !mat_nummer_ok("1;AT") && !mat_nummer_ok(""));
    PRUEFE(mat_crsm_iccid("+CRSM: 144,0,\"984410325476981032F5\"", t, sizeof t) && !strcmp(t, "8944012345678901235"));
    PRUEFE(!mat_crsm_iccid("+CRSM: 106,130", t, sizeof t));
    PRUEFE(mat_cnum("+CNUM: \"\",\"+4930555123\",145", t, sizeof t) && !strcmp(t, "+4930555123"));
    PRUEFE(mat_cnum("+CNUM: \"Eigene\",\"+4930555124\",145", t, sizeof t) && !strcmp(t, "+4930555124"));
    k = 0; (void)k;
    printf(fehler ? "%d Fehler\n" : "modem_at_test: alles ok\n", fehler);
    return fehler != 0;
}
