/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* pkgbau — baut ein Win95OS-Programmpaket (.PKG) am PC.
 *   gcc -O2 -iquote kernel -o pkgbau tools/pkgbau.c
 *   ./pkgbau AUSGABE.PKG MANIFEST.INF quelle[=ziel\pfad] ...
 * Ohne "=ziel" wird der Dateiname der Quelle verwendet. Das Manifest wird geprueft (siehe kernel/paketfmt.h). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define PKG_MIT_PACKER
#include "paketfmt.h"

static uint8_t* lesen(const char* pfad, uint32_t* n) {
    FILE* f = fopen(pfad, "rb");
    if (!f) { fprintf(stderr, "pkgbau: kann %s nicht lesen\n", pfad); exit(1); }
    fseek(f, 0, SEEK_END); long l = ftell(f); fseek(f, 0, SEEK_SET);
    uint8_t* b = malloc(l + 1);
    if (fread(b, 1, l, f) != (size_t)l) { fprintf(stderr, "pkgbau: Lesefehler %s\n", pfad); exit(1); }
    fclose(f);
    *n = (uint32_t)l;
    return b;
}

int main(int argc, char** argv) {
    if (argc < 4) { fprintf(stderr, "Aufruf: pkgbau AUSGABE.PKG MANIFEST.INF quelle[=ziel] ...\n"); return 2; }
    uint32_t ml; uint8_t* man = lesen(argv[2], &ml);
    pkg_manifest m;
    int r = pkg_manifest_lesen((const char*)man, ml, &m);
    if (r != PKG_OK) { fprintf(stderr, "pkgbau: Manifest: %s\n", pkg_fehlertext(r)); return 1; }
    int nf = argc - 3;
    if (nf > PKG_MAX_DATEIEN) { fprintf(stderr, "pkgbau: zu viele Dateien\n"); return 1; }
    uint8_t* dat[PKG_MAX_DATEIEN]; uint32_t dl[PKG_MAX_DATEIEN], kl[PKG_MAX_DATEIEN]; char pf[PKG_MAX_DATEIEN][PKG_MAX_PFAD + 1];
    uint32_t tl = 0, gl = 0, roh = 0;
    for (int i = 0; i < nf; i++) {
        char* a = argv[3 + i]; char* eq = strchr(a, '=');
        char quelle[1024]; strncpy(quelle, a, sizeof quelle - 1); quelle[sizeof quelle - 1] = 0;
        if (eq) quelle[eq - a] = 0;
        const char* ziel = eq ? eq + 1 : (strrchr(quelle, '/') ? strrchr(quelle, '/') + 1 : quelle);
        strncpy(pf[i], ziel, PKG_MAX_PFAD); pf[i][PKG_MAX_PFAD] = 0;
        for (char* c = pf[i]; *c; c++) if (*c == '/') *c = '\\';
        if (!pkg_pfad_ok(pf[i], (int)strlen(pf[i]))) { fprintf(stderr, "pkgbau: Pfad ungueltig: %s\n", pf[i]); return 1; }
        uint32_t n0; uint8_t* roh_d = lesen(quelle, &n0);
        if (n0 > PKG_MAX_ENTPACKT) { fprintf(stderr, "pkgbau: %s ist zu gross\n", quelle); return 1; }
        /* packen, wenn es spuerbar kleiner wird (mind. 5 %); sonst unkomprimiert */
        uint8_t* z = malloc(n0 + n0 / 8 + 64);
        uint32_t zn = pkg_lz_packen(roh_d, n0, z);
        if (n0 > 0 && zn < n0 - n0 / 20) { dat[i] = z; kl[i] = zn; }
        else { dat[i] = roh_d; kl[i] = 0; free(z); }
        dl[i] = n0;
        tl += 2 + (uint32_t)strlen(pf[i]) + 12; gl += kl[i] ? kl[i] : dl[i]; roh += n0;
    }
    uint32_t ges = PKG_KOPF + ml + tl + gl + PKG_ENDSUMME;
    uint8_t* out = calloc(1, ges);
    memcpy(out, "W95PKG1", 8);
    pkg_put32(out + 8, 2); pkg_put32(out + 12, nf); pkg_put32(out + 16, ml); pkg_put32(out + 20, tl); pkg_put32(out + 24, gl); pkg_put32(out + 32, ges);
    memcpy(out + PKG_KOPF, man, ml);
    uint32_t p = PKG_KOPF + ml, off = 0, dp = PKG_KOPF + ml + tl;
    for (int i = 0; i < nf; i++) {
        uint32_t pl = (uint32_t)strlen(pf[i]), sl = kl[i] ? kl[i] : dl[i];
        pkg_put16(out + p, (uint16_t)pl); p += 2; memcpy(out + p, pf[i], pl); p += pl;
        pkg_put32(out + p, dl[i]); pkg_put32(out + p + 4, off); pkg_put32(out + p + 8, kl[i]); p += 12;
        memcpy(out + dp + off, dat[i], sl); off += sl;
    }
    pkg_put32(out + 28, pkg_crc32(out + PKG_KOPF, ges - PKG_KOPF - PKG_ENDSUMME));
    pkg_sha256(out, ges - PKG_ENDSUMME, out + ges - PKG_ENDSUMME);
    pkg_info in;
    r = pkg_lesen(out, ges, &in);
    if (r != PKG_OK) { fprintf(stderr, "pkgbau: fertiges Paket besteht die Pruefung nicht: %s\n", pkg_fehlertext(r)); return 1; }
    FILE* f = fopen(argv[1], "wb");
    if (!f || fwrite(out, 1, ges, f) != ges) { fprintf(stderr, "pkgbau: Schreiben fehlgeschlagen\n"); return 1; }
    fclose(f);
    /* Gegenprobe: jede Datei muss sich verlustfrei wieder entpacken lassen */
    for (int i = 0; i < nf; i++) {
        if (!in.datei_komp[i]) continue;
        uint8_t* chk = malloc(in.datei_len[i] + 1);
        if (pkg_lz_entpacken(out + in.datei_off[i], in.datei_komp[i], chk, in.datei_len[i]) != 0) { fprintf(stderr, "pkgbau: Entpacken von %s schlaegt fehl\n", pf[i]); return 1; }
        uint32_t n0; char quelle[1024]; strncpy(quelle, argv[3 + i], sizeof quelle - 1); quelle[sizeof quelle - 1] = 0; char* eq = strchr(quelle, '='); if (eq) *eq = 0;
        uint8_t* orig = lesen(quelle, &n0);
        if (n0 != in.datei_len[i] || memcmp(orig, chk, n0) != 0) { fprintf(stderr, "pkgbau: Gegenprobe fuer %s fehlgeschlagen\n", pf[i]); return 1; }
        free(chk); free(orig);
    }
    char hex[65]; pkg_hex(in.sha256, 32, hex);
    printf("pkgbau: %s: %s %s, %d Dateien, %u Bytes (Inhalt %u Bytes)\n        SHA-256 %s\n", argv[1], in.m.name, in.m.version, nf, ges, roh, hex);
    return 0;
}
