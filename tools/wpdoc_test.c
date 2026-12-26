/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Host-Test fuer kernel/wpdoc.c:  mkdir /tmp/wpt && printf '#include <stdlib.h>\n#define kmalloc(n) malloc(n)\n#define kfree(p) free(p)\n' > /tmp/wpt/heap.h
 *   cp kernel/wpdoc.c kernel/wpdoc.h /tmp/wpt/ && gcc -g -fsanitize=address,undefined -I/tmp/wpt tools/wpdoc_test.c /tmp/wpt/wpdoc.c -o /tmp/wpt/t && /tmp/wpt/t
 * Aufruf mit Dateinamen: Datei laden und als Text/Format ausgeben. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "wpdoc.h"

static int fehler = 0;
#define PRUEF(x) do { if (!(x)) { printf("FEHLER Zeile %d: %s\n", __LINE__, #x); fehler++; } } while (0)

static int gleich(const struct wpd* a, const struct wpd* b) {
    if (a->len != b->len || a->nab != b->nab || memcmp(a->t, b->t, a->len) || memcmp(a->ab, b->ab, a->nab)) return 0;
    for (int i = 0; i < a->len; i++) {
        if (a->t[i] != '\n' && (a->at[i] != b->at[i])) return 0;
        if (a->pt[i] != b->pt[i]) return 0;
    }
    return 1;
}
static void zufall(struct wpd* d) {
    static const char abc[] = "abc XY\n\n~{}\\\t\xE4\xF6\xFC\xDF\x80\xA0.-;FKSGU12";
    wpd_leeren(d);
    int n = rand() % 200;
    for (int i = 0; i < n; i++) {
        char c = abc[rand() % (sizeof abc - 1)];
        uint8_t at = rand() % 4 ? 0 : rand() % 8, pt = rand() % 4 ? 12 : 6 + rand() % 91;
        wpd_ersetzen(d, d->len, d->len, &c, &at, &pt, 0, 12, 1);
    }
    for (int i = 0; i < d->nab; i++) d->ab[i] = (uint8_t)((rand() % 3) | (rand() % 3 ? 0 : WPD_PUNKT));
}
static void rundtrip(struct wpd* a, struct wpd* b, enum wpd_art art, int nr) {
    struct wpd_info in = { 0 }, in2; in.art = art; in.utf8 = nr & 1; in.crlf = (nr >> 1) & 1;
    char* p; long n;
    PRUEF(wpd_schreiben(a, &in, &p, &n) == 0);
    wpd_laden(b, p, n, &in2);
    int ok;
    if (art == WPD_ART_TXT) ok = a->len == b->len && !memcmp(a->t, b->t, a->len) && !in2.zeichen_weg;
    else ok = gleich(a, b) && !in2.zeichen_weg && !in2.ohne && !in2.ersetzt && in2.art == art;
    /* Text, der zufaellig wie ein anderes Format beginnt, gibt es hier nicht (abc enthaelt kein "WPAD" / "{\rtf" am Anfang ist selten) */
    if (!ok && !(art == WPD_ART_TXT && a->len >= 5 && !memcmp(a->t, "{\\rtf", 5))) {
        printf("Rundtrip %d Art %d: len %d/%d nab %d/%d weg %ld ohne %d ersetzt %ld\n%.*s\n", nr, art, a->len, b->len, a->nab, b->nab, in2.zeichen_weg, in2.ohne, in2.ersetzt, (int)n, p);
        fehler++;
    }
    free(p);
}
static void laden(struct wpd* d, const char* s, struct wpd_info* in) { wpd_laden(d, s, (long)strlen(s), in); }

int main(int argc, char** argv) {
    struct wpd a, b; struct wpd_info in;
    if (wpd_neu(&a) || wpd_neu(&b)) return 2;
    if (argc > 1) {
        FILE* f = fopen(argv[1], "rb"); if (!f) return 2;
        char* p = malloc(8 << 20); long n = fread(p, 1, 8 << 20, f); fclose(f);
        wpd_laden(&a, p, n, &in);
        printf("art %d len %d nab %d weg %ld ersetzt %ld ohne %d\n", in.art, a.len, a.nab, in.zeichen_weg, in.ersetzt, in.ohne);
        for (int i = 0; i < a.len; i++) if (i == 0 || a.at[i] != a.at[i - 1] || a.pt[i] != a.pt[i - 1]) printf("[%d:at%d pt%d]", i, a.at[i], a.pt[i]);
        printf("\n%s\n", a.t);
        for (int i = 0; i < a.nab; i++) printf("%d ", a.ab[i]);
        printf("\n"); return 0;
    }
    for (int nr = 0; nr < 6000 && fehler < 5; nr++) { zufall(&a); rundtrip(&a, &b, (enum wpd_art)(nr % 3), nr / 3); }

    /* alte WPAD1-Datei */
    laden(&a, "WPAD1\nM:a~F~b~F~~G~c~G~~~d\nR:x\n", &in);
    PRUEF(a.len == 8 && !memcmp(a.t, "abc~~d\nx", 8) && a.at[1] == WPD_FETT && a.pt[2] == 18 && a.ab[0] == WPD_MITTE && a.ab[1] == WPD_RECHTS && a.nab == 2);
    /* RTF wie von Windows-WordPad */
    laden(&a, "{\\rtf1\\ansi\\ansicpg1252\\deff0\\nouicompat{\\fonttbl{\\f0\\fnil\\fcharset0 Calibri;}{\\f1\\fnil\\fcharset2 Symbol;}}\r\n"
              "{\\*\\generator Riched20 10.0}\\viewkind4\\uc1 \r\n\\pard\\sa200\\sl276\\slmult1\\qc\\b\\f0\\fs28\\lang7 \\'dcberschrift\\b0\\fs22\\par\r\n"
              "\r\n\\pard{\\pntext\\f1\\'B7\\tab}{\\*\\pn\\pnlvlblt\\pnf1\\pnindent0{\\pntxtb\\'B7}}\\fi-360\\li720 eins \\ul zwei\\ulnone  \\u8364? \\{x\\}\\par\r\n}\r\n\0", &in);
    PRUEF(in.art == WPD_ART_RTF && in.zeichen_weg == 0 && in.ohne == 0);
    PRUEF(a.nab == 2 && a.ab[0] == WPD_MITTE && a.ab[1] == WPD_PUNKT);
    PRUEF(!strcmp(a.t, "\xDC" "berschrift\neins zwei \x80 {x}") && a.pt[0] == 14 && a.at[0] == WPD_FETT);
    laden(&a, "{\\rtf1{\\fonttbl{\\f0 Arial;}{\\f1 Times;}}{\\pict\\wmetafile8 0102}\\trowd a\\cell b\\cell\\row \\cf1 rot\\par}", &in);
    PRUEF(in.ohne == (WPD_OHNE_BILDER | WPD_OHNE_TABELLEN | WPD_OHNE_EFFEKTE | WPD_OHNE_SCHRIFT));
    /* Grenzen: nichts stillschweigend */
    { long n = WPD_MAX_ZEICHEN + 20000; char* p = malloc(n); memset(p, 'a', n); wpd_laden(&a, p, n, &in); PRUEF(a.len == WPD_MAX_ZEICHEN && in.zeichen_weg == 20000);
      memset(p, '\n', WPD_MAX_ABS + 5); wpd_laden(&a, p, WPD_MAX_ABS + 5, &in); PRUEF(a.nab == WPD_MAX_ABS && in.zeichen_weg == 6);
      wpd_leeren(&a); PRUEF(wpd_ersetzen(&a, 0, 0, p + WPD_MAX_ABS + 5, 0, 0, 0, 12, WPD_MAX_ZEICHEN) == WPD_MAX_ZEICHEN);
      PRUEF(wpd_ersetzen(&a, 5, 5, "b", 0, 0, 0, 12, 1) == 0); free(p); }
    /* TXT: UTF-8, BOM, nicht darstellbare Zeichen */
    laden(&a, "\xEF\xBB\xBF" "\xC3\xA4\r\n\xE2\x82\xAC \xE4\xB8\xAD", &in);
    PRUEF(in.utf8 && in.bom && in.crlf && in.ersetzt == 1 && !strcmp(a.t, "\xE4\n\x80 ?"));
    laden(&a, "a\rb\nc \xE4", &in);
    PRUEF(!in.utf8 && !strcmp(a.t, "a\nb\nc \xE4") && a.nab == 3);
    /* Einfuegen/Loeschen: Absatzzahl und Formate bleiben stimmig */
    wpd_leeren(&a);
    for (int nr = 0; nr < 20000; nr++) {
        int x = a.len ? rand() % (a.len + 1) : 0, y = x + rand() % 5; char s[6]; int k = rand() % 5;
        for (int i = 0; i < k; i++) s[i] = rand() % 4 ? 'q' : '\n';
        wpd_ersetzen(&a, x, y, s, 0, 0, 0, 12, k);
        int nl = 0; for (int i = 0; i < a.len; i++) nl += a.t[i] == '\n';
        if (nl + 1 != a.nab) { PRUEF(nl + 1 == a.nab); break; }
    }
    /* Muell laden darf nichts ueberschreiben (ASan) */
    for (int nr = 0; nr < 20000; nr++) {
        static const char* st[] = { "{\\rtf1 ", "WPAD2\n", "WPAD1\n", "" };
        char p[300]; int n = sprintf(p, "%s", st[nr % 4]); int m = rand() % 200;
        static const char z[] = "{}\\'~S12\nbfspardu-*; a\xC3\xA4\r";
        for (int i = 0; i < m; i++) p[n++] = z[rand() % (sizeof z - 1)];
        char* q = malloc(n); memcpy(q, p, n); wpd_laden(&a, q, n, &in); free(q);
    }
    wpd_frei(&a); wpd_frei(&b);
    printf("%s (%d Fehler)\n", fehler ? "FEHLGESCHLAGEN" : "alle Pruefungen bestanden", fehler);
    return fehler != 0;
}
