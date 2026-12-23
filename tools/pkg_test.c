/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* PC-Test des Paketformats (kernel/paketfmt.h): gcc -O2 -iquote kernel -o /tmp/pkgt tools/pkg_test.c && /tmp/pkgt */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define PKG_MIT_PACKER
#include "paketfmt.h"
static int fehler;
#define PRUEFE(c) do { if (!(c)) { printf("FEHLER Zeile %d: %s\n", __LINE__, #c); fehler++; } } while (0)

static uint8_t* bauen(const char* man, int nf, const char** pf, const char** inh, uint32_t* n) {
    uint32_t ml = (uint32_t)strlen(man), tl = 0, gl = 0;
    for (int i = 0; i < nf; i++) { tl += 2 + (uint32_t)strlen(pf[i]) + 8; gl += (uint32_t)strlen(inh[i]); }
    uint32_t ges = PKG_KOPF + ml + tl + gl; uint8_t* o = calloc(1, ges);
    memcpy(o, "W95PKG1", 8); pkg_put32(o + 8, 1); pkg_put32(o + 12, nf); pkg_put32(o + 16, ml); pkg_put32(o + 20, tl); pkg_put32(o + 24, gl); pkg_put32(o + 32, ges);
    memcpy(o + PKG_KOPF, man, ml);
    uint32_t p = PKG_KOPF + ml, off = 0, dp = PKG_KOPF + ml + tl;
    for (int i = 0; i < nf; i++) {
        uint32_t pl = (uint32_t)strlen(pf[i]), dl = (uint32_t)strlen(inh[i]);
        pkg_put16(o + p, pl); p += 2; memcpy(o + p, pf[i], pl); p += pl; pkg_put32(o + p, dl); pkg_put32(o + p + 4, off); p += 8;
        memcpy(o + dp + off, inh[i], dl); off += dl;
    }
    pkg_put32(o + 28, pkg_crc32(o + PKG_KOPF, ges - PKG_KOPF));
    *n = ges; return o;
}
/* Version 2: komp[i] != 0 -> Datei gepackt ablegen */
static uint8_t* bauen2(const char* man, int nf, const char** pf, const uint8_t** inh, const uint32_t* n, const int* packen, uint32_t* gesamt) {
    uint32_t ml = (uint32_t)strlen(man), tl = 0, gl = 0; uint8_t* d[8]; uint32_t kl[8];
    for (int i = 0; i < nf; i++) {
        if (packen[i]) { d[i] = malloc(n[i] + n[i] / 8 + 64); kl[i] = pkg_lz_packen(inh[i], n[i], d[i]); } else { d[i] = (uint8_t*)inh[i]; kl[i] = 0; }
        tl += 2 + (uint32_t)strlen(pf[i]) + 12; gl += kl[i] ? kl[i] : n[i];
    }
    uint32_t ges = PKG_KOPF + ml + tl + gl + PKG_ENDSUMME; uint8_t* o = calloc(1, ges);
    memcpy(o, "W95PKG1", 8); pkg_put32(o + 8, 2); pkg_put32(o + 12, nf); pkg_put32(o + 16, ml); pkg_put32(o + 20, tl); pkg_put32(o + 24, gl); pkg_put32(o + 32, ges);
    memcpy(o + PKG_KOPF, man, ml);
    uint32_t p = PKG_KOPF + ml, off = 0, dp = PKG_KOPF + ml + tl;
    for (int i = 0; i < nf; i++) {
        uint32_t pl = (uint32_t)strlen(pf[i]), sl = kl[i] ? kl[i] : n[i];
        pkg_put16(o + p, pl); p += 2; memcpy(o + p, pf[i], pl); p += pl; pkg_put32(o + p, n[i]); pkg_put32(o + p + 4, off); pkg_put32(o + p + 8, kl[i]); p += 12;
        memcpy(o + dp + off, d[i], sl); off += sl;
    }
    pkg_put32(o + 28, pkg_crc32(o + PKG_KOPF, ges - PKG_KOPF - PKG_ENDSUMME));
    pkg_sha256(o, ges - PKG_ENDSUMME, o + ges - PKG_ENDSUMME);
    *gesamt = ges; return o;
}

int main(void) {
    const char* man = "# Test\r\nName = Testprogramm\nVersion=1.2\nHersteller=Ich\nBeschreibung=Ein Test\nProgramm=HAUPT.ELF|Haupt\nProgramm=DATA\\HILFE.ELF\nEndung=.tst|HAUPT.ELF\nRechte=Dateien\nDaten=Ja\nZukunft=egal\n";
    const char* pf[] = { "HAUPT.ELF", "DATA\\HILFE.ELF", "BILD.BIN" };
    const char* inh[] = { "AAAA", "BBBBBB", "C" };
    uint32_t n; uint8_t* b = bauen(man, 3, pf, inh, &n);
    pkg_info in;
    PRUEFE(pkg_lesen(b, n, &in) == PKG_OK);
    PRUEFE(strcmp(in.m.name, "Testprogramm") == 0);
    PRUEFE(in.m.nprog == 2 && strcmp(in.m.prog_titel[0], "Haupt") == 0 && strcmp(in.m.prog_titel[1], "DATA\\HILFE") == 0);
    PRUEFE(in.m.nend == 1 && strcmp(in.m.end_ext[0], ".tst") == 0);
    PRUEFE(in.nfiles == 3 && in.datei_len[1] == 6 && memcmp(b + in.datei_off[1], "BBBBBB", 6) == 0);
    /* Beschaedigung */
    b[n - 1] ^= 1; PRUEFE(pkg_lesen(b, n, &in) == PKG_E_CRC); b[n - 1] ^= 1;
    PRUEFE(pkg_lesen(b, n - 1, &in) == PKG_E_LAENGE);
    PRUEFE(pkg_lesen(b, 10, &in) == PKG_E_KLEIN);
    b[0] = 'X'; PRUEFE(pkg_lesen(b, n, &in) == PKG_E_MAGIC); b[0] = 'W';
    /* boese Pfade */
    const char* schlecht[] = { "..\\X.ELF", "\\X.ELF", "A\\..\\B.ELF", "C:\\X.ELF", "A\\\\B.ELF", "A/B.ELF", ".", "", "X.ELF\\" };
    for (int i = 0; i < 9; i++) { const char* p1[] = { schlecht[i] }; const char* i1[] = { "x" }; uint32_t m2; uint8_t* c = bauen(man, 1, p1, i1, &m2); PRUEFE(pkg_lesen(c, m2, &in) != PKG_OK); free(c); }
    /* Programm fehlt im Paket */
    { const char* p1[] = { "ANDERS.ELF" }; const char* i1[] = { "x" }; uint32_t m2; uint8_t* c = bauen(man, 1, p1, i1, &m2); PRUEFE(pkg_lesen(c, m2, &in) == PKG_E_PROGRAMM); free(c); }
    /* Namen */
    PRUEFE(pkg_name_ok("Fahrzeug 3D")); PRUEFE(!pkg_name_ok("..")); PRUEFE(!pkg_name_ok("A\\B")); PRUEFE(!pkg_name_ok("")); PRUEFE(!pkg_name_ok("Ende.")); PRUEFE(!pkg_name_ok(" A"));
    /* Manifest ohne Programm / Endung ohne Datei */
    { pkg_manifest m; PRUEFE(pkg_manifest_lesen("Name=A\n", 7, &m) == PKG_E_PROGRAMM);
      const char* t = "Name=A\nProgramm=X.ELF\nEndung=.ab|Y.ELF\n"; PRUEFE(pkg_manifest_lesen(t, (uint32_t)strlen(t), &m) == PKG_E_ENDUNG);
      t = "Name=A\nProgramm=X.TXT\n"; PRUEFE(pkg_manifest_lesen(t, (uint32_t)strlen(t), &m) == PKG_E_PROGRAMM);
      t = "Name=A\nProgramm=X.ELF\nEndung=.a-b|X.ELF\n"; PRUEFE(pkg_manifest_lesen(t, (uint32_t)strlen(t), &m) == PKG_E_ENDUNG); }
    /* Zufallsfestigkeit: zufaellig beschaedigte Pakete duerfen nie abstuerzen */
    srand(7);
    for (int it = 0; it < 20000; it++) {
        uint8_t* c = malloc(n); memcpy(c, b, n);
        int k = 1 + rand() % 4;
        for (int j = 0; j < k; j++) c[rand() % n] = (uint8_t)rand();
        if (it & 1) { uint32_t crc = pkg_crc32(c + PKG_KOPF, n - PKG_KOPF); pkg_put32(c + 28, crc); }   /* CRC passend, damit der Rest geprueft wird */
        pkg_lesen(c, n, &in);
        free(c);
    }
    /* SHA-256: bekannte Werte */
    { uint8_t h[32]; char hx[65];
      pkg_sha256((const uint8_t*)"abc", 3, h); pkg_hex(h, 32, hx);
      PRUEFE(strcmp(hx, "BA7816BF8F01CFEA414140DE5DAE2223B00361A396177A9CB410FF61F20015AD") == 0);
      pkg_sha256((const uint8_t*)"", 0, h); pkg_hex(h, 32, hx);
      PRUEFE(strcmp(hx, "E3B0C44298FC1C149AFBF4C8996FB92427AE41E4649B934CA495991B7852B855") == 0);
      static uint8_t gross[1000]; memset(gross, 'a', sizeof gross);
      pkg_sha256(gross, 1000, h); pkg_hex(h, 32, hx);   /* 1000 x 'a' */
      PRUEFE(strcmp(hx, "41EDECE42D63E8D9BF515A9BA6932E1C20CBC9F5A5D134645ADB5DB1B9737EA3") == 0);
      pkg_sha256((const uint8_t*)"abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq", 56, h); pkg_hex(h, 32, hx);
      PRUEFE(strcmp(hx, "248D6A61D20638B8E5C026930C3E6039A33CE45964FF2167F6ECEDD419DB06C1") == 0); }
    /* Version 2: gepackt, Endsumme, Beschaedigung */
    { static uint8_t g1[50000], g2[300]; for (int i = 0; i < 50000; i++) g1[i] = (uint8_t)((i % 97) < 60 ? i % 13 : rand());
      for (int i = 0; i < 300; i++) g2[i] = (uint8_t)rand();
      const char* pn[] = { "HAUPT.ELF", "ZUFALL.BIN", "LEER.TXT" }; const uint8_t* pi[] = { g1, g2, (const uint8_t*)"" }; uint32_t pn_n[] = { 50000, 300, 0 }; int pk[] = { 1, 1, 0 };
      uint32_t n2; const char* man2 = "Name=Zwei\nVersion=2\nProgramm=HAUPT.ELF\nRechte=Netzwerk\n";
      uint8_t* c = bauen2(man2, 3, pn, pi, pn_n, pk, &n2);
      PRUEFE(pkg_lesen(c, n2, &in) == PKG_OK && in.version == 2);
      PRUEFE(in.datei_komp[0] != 0 && in.datei_komp[0] < 50000);
      uint8_t* e = malloc(in.datei_len[0]);
      PRUEFE(pkg_lz_entpacken(c + in.datei_off[0], in.datei_komp[0], e, in.datei_len[0]) == 0 && memcmp(e, g1, 50000) == 0);
      free(e);
      PRUEFE(in.datei_len[2] == 0);
      c[n2 - 1] ^= 1; PRUEFE(pkg_lesen(c, n2, &in) == PKG_E_SHA); c[n2 - 1] ^= 1;
      c[PKG_KOPF + 70] ^= 1; PRUEFE(pkg_lesen(c, n2, &in) == PKG_E_CRC); c[PKG_KOPF + 70] ^= 1;
      PRUEFE(pkg_lesen(c, n2 - 1, &in) == PKG_E_LAENGE);
      /* CRC und SHA neu berechnet (wie ein Angreifer): das Paket ist dann "gueltig" - bekannt, siehe Kopfkommentar */
      c[PKG_KOPF + 70] ^= 1; pkg_put32(c + 28, pkg_crc32(c + PKG_KOPF, n2 - PKG_KOPF - PKG_ENDSUMME)); pkg_sha256(c, n2 - PKG_ENDSUMME, c + n2 - PKG_ENDSUMME);
      PRUEFE(pkg_lesen(c, n2, &in) == PKG_OK); c[PKG_KOPF + 70] ^= 1;
      /* kaputte Packdaten duerfen nie ausserhalb schreiben */
      uint8_t* ziel = malloc(50000 + 64);
      srand(11);
      for (int it = 0; it < 20000; it++) {
          uint8_t q[600]; int ql = 1 + rand() % 600; for (int i = 0; i < ql; i++) q[i] = (uint8_t)rand();
          pkg_lz_entpacken(q, (uint32_t)ql, ziel, (uint32_t)(rand() % 50000));
      }
      free(ziel);
      /* Fuzz auf Version 2 mit passender Endsumme */
      srand(5);
      for (int it = 0; it < 20000; it++) {
          uint8_t* f = malloc(n2); memcpy(f, c, n2);
          int k = 1 + rand() % 4; for (int j = 0; j < k; j++) f[rand() % n2] = (uint8_t)rand();
          if (it & 1) { pkg_put32(f + 28, pkg_crc32(f + PKG_KOPF, n2 - PKG_KOPF - PKG_ENDSUMME)); pkg_sha256(f, n2 - PKG_ENDSUMME, f + n2 - PKG_ENDSUMME); }
          pkg_lesen(f, n2, &in); free(f);
      }
      free(c); }
    /* Rechte */
    PRUEFE(pkg_rechte_maske("") == 0 && pkg_rechte_maske("Keine") == 0);
    PRUEFE(pkg_rechte_maske("Dateien") == PKG_R_DATEIEN);
    PRUEFE(pkg_rechte_maske("netzwerk, MIKROFON Kamera") == (PKG_R_NETZ | PKG_R_MIKRO | PKG_R_KAMERA));
    PRUEFE(pkg_rechte_maske("Dateien/Netzwerk") == (PKG_R_DATEIEN | PKG_R_NETZ));
    PRUEFE(pkg_rechte_maske("Dateiene") == 0);
    printf("%s\n", fehler ? "FEHLER" : "alles ok");
    return fehler != 0;
}
