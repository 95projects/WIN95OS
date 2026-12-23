/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Host-Test fuer kernel/mcdrv.c (Treiber-VM) zusammen mit dem MiniC-Uebersetzer:
 *   gcc -O1 -Wall -I userlib -I kernel -o /tmp/mcdt tools/mcdrv_test.c kernel/mcdrv.c -lm && /tmp/mcdt
 * Uebersetzt kleine Treiber-Programme, fuehrt sie in der Kernel-VM aus und prueft die Ergebnisse. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "minickern.h"
#include "mcdrv.h"
#include "minicbeispiele.h"

static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { printf("FEHLER Zeile %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); fails++; } } while (0)

static void h_out(const char* s, int n) { (void)s; (void)n; }
static int h_gfx(int op, int a, int b, int c, int d, const char* s) { (void)op; (void)a; (void)b; (void)c; (void)d; (void)s; return MG_KEIN_FENSTER; }
static uint64_t h_ticks(void) { return 0; }

static int64_t io_log[64][6]; static int io_n; static char logbuf[2000];
static int64_t h_io(int id, const int64_t* a, int na, const char** fe) {
    if (id == MCD_IO_INB && a[0] == 0xBAD) { *fe = "Port gesperrt"; return 0; }
    if (io_n < 64) { io_log[io_n][0] = id; for (int i = 0; i < na && i < 5; i++) io_log[io_n][1 + i] = a[i]; io_n++; }
    if (id == MCD_IO_INB) return (a[0] & 0xFF) ^ 0x5A;
    if (id == MCD_IO_PCIR) return 0x12348086;
    return 0;
}
static void h_log(const char* z, int n) { size_t l = strlen(logbuf); if (l + n + 2 < sizeof(logbuf)) { memcpy(logbuf + l, z, n); logbuf[l + n] = '|'; logbuf[l + n + 1] = 0; } }
static uint64_t h_ms(void) { static uint64_t t; return t += 1; }
static void* h_alloc(size_t n) { return calloc(1, n); }
static const struct mcd_host host = { h_io, h_log, h_ms, h_alloc };

static struct mcd* uebersetzen(const char* src, const char** fe) {
    memset(&mc, 0, sizeof(mc)); mc_init(calloc(1, mc_speicherbedarf()));
    mc.host.out = h_out; mc.host.gfx = h_gfx; mc.host.ticks = h_ticks;
    if (mc_compile(src, (int)strlen(src)) != 0) { printf("Uebersetzungsfehler Zeile %d: %s\n", mc.err_line, mc.err); *fe = "compile"; return 0; }
    static uint8_t blob[400000]; int bl = mc_export(blob, sizeof(blob));
    if (bl < 0) { *fe = "export"; return 0; }
    uint8_t* kopie = malloc(bl); memcpy(kopie, blob, bl);
    return mcd_laden(kopie, (uint32_t)bl, &host, fe);
}

int main(void) {
    const char* fe = 0; int64_t r;

    /* 1. Eingabetreiber */
    const char* t1 =
        "int zaehler = 0;\n"
        "int tab[4];\n"
        "int init() { tab[2] = 7; print(\"Hallo\", 42); return 0; }\n"
        "void poll() { zaehler += 1; tab[0] = band(0xFF, 300) + inb(0x60) + shl(1, 3); if (zaehler == 3) maus_senden(5, -2, 1); }\n"
        "int status() { return zaehler * 100 + tab[2]; }\n";
    struct mcd* m = uebersetzen(t1, &fe);
    CHECK(m != 0, "t1 laden: %s", fe);
    if (m) {
        CHECK(mcd_start(m, 100000) == 0, "t1 start: %s", mcd_fehler(m));
        int fi = mcd_funktion(m, "init", 0), fp = mcd_funktion(m, "poll", 0), fs = mcd_funktion(m, "status", 0);
        CHECK(fi >= 0 && fp >= 0 && fs >= 0, "Funktionen");
        CHECK(mcd_aufruf(m, fi, 0, 0, 0, 0, 0, 100000, &r) == 0 && r == 0, "init %s", mcd_fehler(m));
        CHECK(strcmp(logbuf, "Hallo 42|") == 0, "log: %s", logbuf);
        mcd_festlegen(m);
        for (int i = 0; i < 3; i++) CHECK(mcd_aufruf(m, fp, 0, 0, 0, 0, 0, 10000, &r) == 0, "poll %s", mcd_fehler(m));
        CHECK(mcd_aufruf(m, fs, 0, 0, 0, 0, 0, 10000, &r) == 0 && r == 307, "status r=%lld", (long long)r);
        int gefunden = 0; for (int i = 0; i < io_n; i++) if (io_log[i][0] == MCD_IO_MAUS && io_log[i][1] == 5 && io_log[i][2] == -2 && io_log[i][3] == 1) gefunden = 1;
        CHECK(gefunden, "maus_senden nicht angekommen");
    }

    /* 2. Blocktreiber: RAM-Disk mit 4 Sektoren */
    const char* t2 =
        "int platte[2048];\n"
        "int init() { return 0; }\n"
        "int sektoren() { return 4; }\n"
        "int sektor_lesen(int lba, int p[]) { if (lba >= 4) return 1; for (int i = 0; i < 512; i++) p[i] = platte[lba * 512 + i]; return 0; }\n"
        "int sektor_schreiben(int lba, int p[]) { if (lba >= 4) return 1; for (int i = 0; i < 512; i++) platte[lba * 512 + i] = p[i]; return 0; }\n";
    m = uebersetzen(t2, &fe);
    CHECK(m != 0, "t2 laden: %s", fe);
    if (m) {
        CHECK(mcd_start(m, 100000) == 0, "t2 start: %s", mcd_fehler(m));
        int fi = mcd_funktion(m, "init", 0); mcd_aufruf(m, fi, 0, 0, 0, 0, 0, 1000, &r); mcd_festlegen(m);
        int fl = mcd_funktion(m, "sektor_lesen", 2), fw = mcd_funktion(m, "sektor_schreiben", 2);
        uint8_t buf[512], buf2[512]; for (int i = 0; i < 512; i++) buf[i] = (uint8_t)(i * 7 + 1);
        int64_t a[1] = { 2 };
        CHECK(mcd_aufruf(m, fw, a, 1, buf, 512, 0, 100000, &r) == 0 && r == 0, "schreiben %s", mcd_fehler(m));
        memset(buf2, 0, 512);
        CHECK(mcd_aufruf(m, fl, a, 1, buf2, 512, 1, 100000, &r) == 0 && r == 0, "lesen %s", mcd_fehler(m));
        CHECK(memcmp(buf, buf2, 512) == 0, "Sektorinhalt stimmt nicht");
        a[0] = 1; memset(buf2, 9, 512);
        CHECK(mcd_aufruf(m, fl, a, 1, buf2, 512, 1, 100000, &r) == 0 && buf2[5] == 0, "anderer Sektor muss leer sein");
        a[0] = 9; CHECK(mcd_aufruf(m, fl, a, 1, buf2, 512, 1, 100000, &r) == 0 && r == 1, "ausserhalb");
    }

    /* 3. Fehlerfaelle */
    m = uebersetzen("int init() { while (1) { } return 0; }\n", &fe);
    CHECK(m != 0, "t3 laden"); if (m) { mcd_start(m, 1000); CHECK(mcd_aufruf(m, mcd_funktion(m, "init", 0), 0, 0, 0, 0, 0, 5000, &r) == -1 && strstr(mcd_fehler(m), "Zeitlimit"), "Zeitlimit: %s", mcd_fehler(m)); }
    m = uebersetzen("int init() { int a = 0; return 5 / a; }\n", &fe);
    CHECK(m != 0, "t4 laden"); if (m) { CHECK(mcd_aufruf(m, mcd_funktion(m, "init", 0), 0, 0, 0, 0, 0, 5000, &r) == -1 && strstr(mcd_fehler(m), "Division"), "Div: %s", mcd_fehler(m)); }
    m = uebersetzen("int init() { return inb(0xBAD); }\n", &fe);
    CHECK(m != 0, "t5 laden"); if (m) { CHECK(mcd_aufruf(m, mcd_funktion(m, "init", 0), 0, 0, 0, 0, 0, 5000, &r) == -1 && strstr(mcd_fehler(m), "gesperrt"), "Port: %s", mcd_fehler(m)); }
    fe = 0; m = uebersetzen("float x = 1.5;\nint init() { return 0; }\n", &fe);
    CHECK(m == 0 && fe, "float muss abgelehnt werden"); if (fe) printf("(float-Meldung: %s)\n", fe);
    fe = 0; m = uebersetzen("int init() { sleep(5); return 0; }\n", &fe);
    CHECK(m == 0 && fe, "sleep muss abgelehnt werden"); if (fe) printf("(sleep-Meldung: %s)\n", fe);
    fe = 0; m = uebersetzen("int init() { window(100, 100); return 0; }\n", &fe);
    CHECK(m == 0 && fe, "window muss abgelehnt werden");
    m = uebersetzen("int f(int n) { if (n < 2) return n; return f(n - 1) + f(n - 2); }\nint init() { return f(15); }\n", &fe);
    CHECK(m != 0, "fib laden"); if (m) { CHECK(mcd_aufruf(m, mcd_funktion(m, "init", 0), 0, 0, 0, 0, 0, 1000000, &r) == 0 && r == 610, "fib=%lld %s", (long long)r, mcd_fehler(m)); }

    /* 4. Treiber-Pruefer und Dateikopf */
    struct { const char* src; const char* teil; } pr[] = {
        { "int init() { return 0; }\nvoid poll() { sleep(1); }\n", "sleep" },
        { "int init() { return 0; }\nvoid poll() { float x = 1.5; }\n", "float" },
        { "int init() { return 0; }\nvoid poll() { window(100,100); }\n", "window" },
        { "void poll() { }\n", "init" },
        { "int init() { return 0; }\n", "poll" },
        { "int init() { return 0; }\nint sektoren() { return 1; }\n", "Blockgeraet" },
        { "int init() { return 0; }\nvoid poll() { string s = \"a\"; s = s + \"b\"; }\n", 0 },    /* Text: erst die VM meldet es zur Laufzeit */
        { "int init() { return 0; }\nvoid poll() { }\n", 0 },
    };
    for (unsigned i = 0; i < sizeof(pr) / sizeof(pr[0]); i++) {
        memset(&mc, 0, sizeof(mc)); mc_init(calloc(1, mc_speicherbedarf()));
        mc.host.out = h_out; mc.host.gfx = h_gfx; mc.host.ticks = h_ticks;
        CHECK(mc_compile(pr[i].src, (int)strlen(pr[i].src)) == 0, "Pruefer-Test %u: Uebersetzung: %s", i, mc.err);
        const char* pe = mc_treiber_pruefen();
        if (pr[i].teil) CHECK(pe && strstr(pe, pr[i].teil), "Pruefer-Test %u: erwartet '%s', bekam '%s'", i, pr[i].teil, pe ? pe : "(ok)");
        else CHECK(!pe, "Pruefer-Test %u: unerwartet abgelehnt: %s", i, pe);
    }
    {   /* Dateikopf: Aufbau und CRC */
        const char* src = "int init() { return 0; }\nvoid poll() { }\n";
        memset(&mc, 0, sizeof(mc)); mc_init(calloc(1, mc_speicherbedarf()));
        mc.host.out = h_out; mc.host.gfx = h_gfx; mc.host.ticks = h_ticks;
        mc_compile(src, (int)strlen(src));
        static uint8_t datei[300000];
        int n = mc_export_treiber(datei, sizeof(datei), "Testtreiber", "MiniC");
        CHECK(n > 80, "Export");
        CHECK(memcmp(datei, "W95TRB1", 8) == 0 && mc_rd32(datei + 8) == 1 && mc_rd32(datei + 12) == 3, "Kopf");
        CHECK(strcmp((char*)datei + 16, "Testtreiber") == 0 && strcmp((char*)datei + 48, "MiniC") == 0, "Name/Version");
        CHECK(mc_rd32(datei + 76) == mc_tr_crc32(datei + 80, (uint32_t)(n - 80)), "CRC");
        const char* e = 0; struct mcd* vm = mcd_laden(datei + 80, (uint32_t)(n - 80), &host, &e);
        CHECK(vm != 0, "Kopf+Nutzlast laden: %s", e);
    }
    for (int bi = 0; bi < MC_BEISPIELE_N; bi++) {            /* eingebaute Treiber-Beispiele */
        if (memcmp(mc_beispiele[bi].name, "Treiber:", 8) != 0) continue;
        memset(&mc, 0, sizeof(mc)); mc_init(calloc(1, mc_speicherbedarf()));
        mc.host.out = h_out; mc.host.gfx = h_gfx; mc.host.ticks = h_ticks;
        CHECK(mc_compile(mc_beispiele[bi].text, (int)strlen(mc_beispiele[bi].text)) == 0, "Beispiel '%s': %s", mc_beispiele[bi].name, mc.err);
        const char* pe = mc_treiber_pruefen();
        CHECK(!pe, "Beispiel '%s' vom Pruefer abgelehnt: %s", mc_beispiele[bi].name, pe);
        static uint8_t datei[300000]; int n = mc_export_treiber(datei, sizeof(datei), "BSP", "MiniC");
        const char* e = 0; struct mcd* vm = n > 80 ? mcd_laden(datei + 80, (uint32_t)(n - 80), &host, &e) : 0;
        CHECK(vm != 0, "Beispiel '%s' laden: %s", mc_beispiele[bi].name, e);
        if (vm) { CHECK(mcd_start(vm, 1000000) == 0, "Beispiel '%s' start: %s", mc_beispiele[bi].name, mcd_fehler(vm));
                  int fi = mcd_funktion(vm, "init", 0); int64_t rr = -1; io_n = 0;
                  CHECK(mcd_aufruf(vm, fi, 0, 0, 0, 0, 0, 100000, &rr) == 0, "Beispiel '%s' init: %s", mc_beispiele[bi].name, mcd_fehler(vm)); }
    }
    printf(fails ? "FEHLGESCHLAGEN: %d\n" : "MCDRV-TEST OK\n", fails);
    return fails != 0;
}
