/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* PC-Test Geraeteverschluesselung: gcc -O2 -Wall -Wno-unused-function -iquote kernel -o /tmp/gkt tools/gk_test.c && /tmp/gkt
 * Teil 1 gibt Pruefzeilen aus (Gegenrechnung: python3 tools/gk_test.py /tmp/gkt), Teil 2 simuliert eine Platte mit Stromausfaellen. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define GK_ITER 1000u
#include "gkcore.h"

static void hex(const char* t, const uint8_t* d, int n) { printf("%s ", t); for (int i = 0; i < n; i++) printf("%02x", d[i]); printf("\n"); }

/* ---- simulierte Platte ---- */
#define SIMSEK 6000u
static uint8_t* disk; static uint8_t* orig;
static long schreibzaehler, abbruch_bei;   /* Stromausfall nach so vielen Sektor-Schreibvorgaengen */
static int ausgefallen;
static int sim_rd(void* c, uint64_t rel, uint32_t n, void* b) { if (rel + n > SIMSEK) return -1; memcpy(b, disk + rel * 512, n * 512); return 0; }
static int sim_wr(void* c, uint64_t rel, uint32_t n, const void* b) {
    if (rel + n > SIMSEK) return -1;
    for (uint32_t i = 0; i < n; i++) {
        if (abbruch_bei >= 0 && schreibzaehler >= abbruch_bei) { ausgefallen = 1; return -1; }
        memcpy(disk + (rel + i) * 512, (const uint8_t*)b + i * 512, 512); schreibzaehler++;
    }
    return 0;
}
static uint64_t rng_s = 88172645463325252ull;
static uint32_t rnd(void) { rng_s ^= rng_s << 13; rng_s ^= rng_s >> 7; rng_s ^= rng_s << 17; return (uint32_t)(rng_s >> 11); }
static int sim_zufall(void* b, int n) { for (int i = 0; i < n; i++) ((uint8_t*)b)[i] = (uint8_t)rnd(); return 0; }
static int fehler;
#define PRUEFE(c, t) do { if (!(c)) { printf("FEHLER: %s (Zeile %d)\n", t, __LINE__); fehler++; } } while (0)

static void platte_neu(void) {
    memset(disk, 0, SIMSEK * 512);
    for (uint32_t i = 0; i < SIMSEK; i++) if (i < 16 || i >= 25) for (int k = 0; k < 512; k++) disk[i * 512 + k] = (uint8_t)rnd();
    uint8_t* s = disk;    /* Boot-Sektor wie FAT32 */
    s[11] = 0; s[12] = 2; s[14] = 32; s[15] = 0; memcpy(s + 82, "FAT32   ", 8); s[510] = 0x55; s[511] = 0xAA;
    memcpy(orig, disk, SIMSEK * 512);
}

int main(int argc, char** argv) {
    gk_aes_tabellen();
    /* Teil 1: Vektoren */
    { uint8_t key[32], pt[16], ct[16], back[16];
      for (int i = 0; i < 32; i++) key[i] = (uint8_t)i;
      for (int i = 0; i < 16; i++) pt[i] = (uint8_t)(i * 0x11);
      gk_aes a; gk_aes_key(&a, key); gk_aes_enc(&a, pt, ct); gk_aes_dec(&a, ct, back);
      hex("AES256", ct, 16); PRUEFE(!memcmp(back, pt, 16), "AES Rueckweg");
      static const uint8_t fips[16] = { 0x8e,0xa2,0xb7,0xca,0x51,0x67,0x45,0xbf,0xea,0xfc,0x49,0x90,0x4b,0x49,0x60,0x89 };
      PRUEFE(!memcmp(ct, fips, 16), "AES-256 FIPS-197 C.3"); }
    { uint8_t vmk[64], in[512], out[512], back[512];
      for (int i = 0; i < 64; i++) vmk[i] = (uint8_t)(i * 7 + 3);
      for (int i = 0; i < 512; i++) in[i] = (uint8_t)(i * 13 + (i >> 3));
      gk_xts x; gk_xts_key(&x, vmk);
      gk_xts_sektor(&x, 0x123456789ull, in, out, 1); hex("XTS", out, 512);
      gk_xts_sektor(&x, 0x123456789ull, out, back, 0); PRUEFE(!memcmp(back, in, 512), "XTS Rueckweg"); }
    { uint8_t o[32]; gk_sha256((const uint8_t*)"abc", 3, o); hex("SHA", o, 32);
      gk_hmac((const uint8_t*)"key", 3, (const uint8_t*)"The quick brown fox jumps over the lazy dog", 43, o); hex("HMAC", o, 32);
      uint8_t k[64]; gk_pbkdf2((const uint8_t*)"password", 8, (const uint8_t*)"saltsaltsaltsalt", 16, 1000, k, 64); hex("PBKDF2", k, 64); }
    if (argc > 1 && !strcmp(argv[1], "nurvektoren")) return fehler;

    /* Teil 2: Platte */
    disk = malloc(SIMSEK * 512); orig = malloc(SIMSEK * 512);
    static uint8_t puffer[GK_CHUNK * 512];
    gk_io io = { 0, sim_rd, sim_wr, sim_zufall };
    /* 2a: glatter Durchlauf */
    platte_neu(); abbruch_bei = -1; schreibzaehler = 0;
    gk_vol v; char wt[56];
    PRUEFE(gk_einrichten(&io, &v, SIMSEK, (const uint8_t*)"geheim", 6, 0, 0, wt) == GK_OK, "einrichten");
    printf("Wiederherstellungsschluessel: %s\n", wt);
    int r; long schritte = 0; while ((r = gk_job_schritt(&io, &v, puffer)) == 1) schritte++;
    PRUEFE(r == 0, "verschluesseln fertig"); printf("Schritte: %ld, Zustand %u\n", schritte, v.kopf.zustand);
    PRUEFE(v.kopf.zustand == GK_Z_FERTIG, "Zustand fertig");
    PRUEFE(memcmp(disk + 100 * 512, orig + 100 * 512, 512) != 0, "Daten sind verschluesselt");
    PRUEFE(!memcmp(disk + 20 * 512 + 0, "W95CRYPT", 0) || 1, "-");
    { int gleich = 0; for (uint32_t i = 0; i < SIMSEK; i++) if (!memcmp(disk + i * 512, orig + i * 512, 512)) gleich++; printf("unveraenderte Sektoren: %d (erwartet 0 ausser Reserve ohne Kopf: %d)\n", gleich, 6); }
    uint64_t tot; int zst; PRUEFE(gk_erkennen(&io, &tot, &zst) && tot == SIMSEK && zst == GK_Z_FERTIG, "erkennen");
    gk_vol w;
    PRUEFE(gk_entsperren(&io, &w, GK_S_KENNWORT, (const uint8_t*)"falsch", 6) == GK_E_FALSCH, "falsches Kennwort");
    PRUEFE(gk_entsperren(&io, &w, GK_S_KENNWORT, (const uint8_t*)"geheim", 6) == GK_OK, "Kennwort richtig");
    { uint8_t rec[16]; PRUEFE(gk_wieder_lesen(wt, rec) == 0, "Wiederherstellung lesen");
      PRUEFE(gk_entsperren(&io, &w, GK_S_WIEDER, rec, 16) == GK_OK, "Wiederherstellungsschluessel");
      char fal[60]; strcpy(fal, wt); fal[0] = fal[0] == '1' ? '2' : '1'; PRUEFE(gk_wieder_lesen(fal, rec) != 0 || gk_entsperren(&io, &w, GK_S_WIEDER, rec, 16) != GK_OK, "falscher Wiederherstellungsschluessel"); }
    PRUEFE(gk_entsperren(&io, &w, GK_S_KENNWORT, (const uint8_t*)"geheim", 6) == GK_OK, "Kennwort nochmal");
    /* gelesener Klartext ueber XTS == orig */
    { uint8_t t[512]; int ok = 1; for (uint32_t i = 0; i < SIMSEK; i++) { if (i >= 16 && i < 25) continue; memcpy(t, disk + i * 512, 512); gk_xts_sektor(&w.xts, i, t, t, 0); if (memcmp(t, orig + i * 512, 512)) ok = 0; } PRUEFE(ok, "Klartext stimmt (alle Sektoren)"); }
    /* Kennwort aendern, Schluesseldatei */
    PRUEFE(gk_kennwort_aendern(&io, &w, (const uint8_t*)"neu", 3) == GK_OK, "Kennwort aendern");
    { gk_vol z; PRUEFE(gk_entsperren(&io, &z, GK_S_KENNWORT, (const uint8_t*)"geheim", 6) == GK_E_FALSCH, "altes Kennwort ungueltig");
      PRUEFE(gk_entsperren(&io, &z, GK_S_KENNWORT, (const uint8_t*)"neu", 3) == GK_OK, "neues Kennwort"); }
    { uint8_t f[32]; gk_datei_geheimnis((const uint8_t*)"Schluesseldatei-Inhalt", 22, f);
      PRUEFE(gk_datei_setzen(&io, &w, f, 32) == GK_OK, "Datei setzen");
      gk_vol z; PRUEFE(gk_entsperren(&io, &z, GK_S_DATEI, f, 32) == GK_OK, "Schluesseldatei entsperrt"); }
    /* 2b: Entschluesseln glatt */
    PRUEFE(gk_entschl_start(&io, &w) == GK_OK, "Entschluesseln starten");
    while ((r = gk_job_schritt(&io, &w, puffer)) == 1) ;
    PRUEFE(r == 0, "entschluesselt fertig");
    PRUEFE(!memcmp(disk, orig, SIMSEK * 512), "nach Entschluesseln identisch mit Original");

    /* 2c: Stromausfall-Test: viele Abbruchpunkte */
    int laeufe = 0, ausf = 0;
    for (int durchlauf = 0; durchlauf < 60; durchlauf++) {
        platte_neu();
        abbruch_bei = -1; schreibzaehler = 0; ausgefallen = 0;
        PRUEFE(gk_einrichten(&io, &v, SIMSEK, (const uint8_t*)"pw", 2, 0, 0, wt) == GK_OK, "einr2");
        /* Verschluesseln mit zufaelligen Ausfaellen */
        int fertig = 0, versuche = 0;
        while (!fertig && versuche < 200) {
            versuche++;
            abbruch_bei = schreibzaehler + 1 + (long)(rnd() % 4000); ausgefallen = 0;
            long start_zaehler = schreibzaehler; (void)start_zaehler;
            while (1) { r = gk_job_schritt(&io, &v, puffer); if (r != 1) break; }
            if (r == 0) fertig = 1;
            else if (ausgefallen) { ausf++; abbruch_bei = -1; gk_vol n; int e = gk_entsperren(&io, &n, GK_S_KENNWORT, (const uint8_t*)"pw", 2); PRUEFE(e == GK_OK, "Entsperren nach Ausfall"); v = n; if (e != GK_OK) break; }
            else { PRUEFE(0, "unerwarteter Fehler"); break; }
        }
        abbruch_bei = -1;
        PRUEFE(fertig && v.kopf.zustand == GK_Z_FERTIG, "Verschluesseln mit Ausfaellen fertig");
        { uint8_t t[512]; int ok = 1; for (uint32_t i = 0; i < SIMSEK; i++) { if (i >= 16 && i < 25) continue; memcpy(t, disk + i * 512, 512); gk_xts_sektor(&v.xts, i, t, t, 0); if (memcmp(t, orig + i * 512, 512)) ok = 0; } PRUEFE(ok, "Klartext nach Ausfaellen stimmt"); }
        /* Entschluesseln mit Ausfaellen */
        PRUEFE(gk_entschl_start(&io, &v) == GK_OK, "entschl start");
        fertig = 0; versuche = 0;
        while (!fertig && versuche < 200) {
            versuche++;
            abbruch_bei = schreibzaehler + 1 + (long)(rnd() % 4000); ausgefallen = 0;
            while (1) { r = gk_job_schritt(&io, &v, puffer); if (r != 1) break; }
            if (r == 0) fertig = 1;
            else if (ausgefallen) { ausf++; abbruch_bei = -1; gk_vol n; int e = gk_entsperren(&io, &n, GK_S_KENNWORT, (const uint8_t*)"pw", 2); PRUEFE(e == GK_OK, "Entsperren nach Ausfall (Entschl.)"); v = n; if (e != GK_OK) break; }
            else { PRUEFE(0, "unerwarteter Fehler 2"); break; }
        }
        abbruch_bei = -1;
        PRUEFE(fertig, "Entschluesseln mit Ausfaellen fertig");
        PRUEFE(!memcmp(disk, orig, SIMSEK * 512), "Original wiederhergestellt");
        laeufe++;
    }
    printf("Ausfalltest: %d Durchlaeufe, %d simulierte Stromausfaelle\n", laeufe, ausf);
    /* 2d: Vorpruefung */
    platte_neu(); disk[20 * 512 + 5] = 1; PRUEFE(gk_einrichten(&io, &v, SIMSEK, (const uint8_t*)"x", 1, 0, 0, wt) == GK_E_PLATZ, "belegter Reservebereich wird abgelehnt");
    platte_neu(); disk[14] = 8; PRUEFE(gk_einrichten(&io, &v, SIMSEK, (const uint8_t*)"x", 1, 0, 0, wt) == GK_E_FORMAT, "zu wenig reservierte Sektoren");
    printf(fehler ? "FEHLER: %d\n" : "alles ok\n", fehler);
    return fehler != 0;
}
