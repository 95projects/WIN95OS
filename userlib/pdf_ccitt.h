/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef PDF_CCITT_H
#define PDF_CCITT_H
/* pdf_ccitt.h — CCITTFaxDecode (Gruppe 3 1D/2D, Gruppe 4). Ausgabe: gepackte Zeilen (1 Bit je Pixel). */
#include <stdint.h>
#include <stddef.h>
static const char* const pcc_white[] = {"00110101","000111","0111","1000","1011","1100","1110","1111","10011","10100","00111","01000","001000","000011","110100","110101","101010","101011","0100111","0001100","0001000","0010111","0000011","0000100","0101000","0101011","0010011","0100100","0011000","00000010","00000011","00011010","00011011","00010010","00010011","00010100","00010101","00010110","00010111","00101000","00101001","00101010","00101011","00101100","00101101","00000100","00000101","00001010","00001011","01010010","01010011","01010100","01010101","00100100","00100101","01011000","01011001","01011010","01011011","01001010","01001011","00110010","00110011","00110100","11011","10010","010111","0110111","00110110","00110111","01100100","01100101","01101000","01100111","011001100","011001101","011010010","011010011","011010100","011010101","011010110","011010111","011011000","011011001","011011010","011011011","010011000","010011001","010011010","011000","010011011","00000001000","00000001100","00000001101","000000010010","000000010011","000000010100","000000010101","000000010110","000000010111","000000011100","000000011101","000000011110","000000011111"};
static const uint16_t pcc_white_run[] = {0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,41,42,43,44,45,46,47,48,49,50,51,52,53,54,55,56,57,58,59,60,61,62,63,64,128,192,256,320,384,448,512,576,640,704,768,832,896,960,1024,1088,1152,1216,1280,1344,1408,1472,1536,1600,1664,1728,1792,1856,1920,1984,2048,2112,2176,2240,2304,2368,2432,2496,2560};
static const char* const pcc_black[] = {"0000110111","010","11","10","011","0011","0010","00011","000101","000100","0000100","0000101","0000111","00000100","00000111","000011000","0000010111","0000011000","0000001000","00001100111","00001101000","00001101100","00000110111","00000101000","00000010111","00000011000","000011001010","000011001011","000011001100","000011001101","000001101000","000001101001","000001101010","000001101011","000011010010","000011010011","000011010100","000011010101","000011010110","000011010111","000001101100","000001101101","000011011010","000011011011","000001010100","000001010101","000001010110","000001010111","000001100100","000001100101","000001010010","000001010011","000000100100","000000110111","000000111000","000000100111","000000101000","000001011000","000001011001","000000101011","000000101100","000001011010","000001100110","000001100111","0000001111","000011001000","000011001001","000001011011","000000110011","000000110100","000000110101","0000001101100","0000001101101","0000001001010","0000001001011","0000001001100","0000001001101","0000001110010","0000001110011","0000001110100","0000001110101","0000001110110","0000001110111","0000001010010","0000001010011","0000001010100","0000001010101","0000001011010","0000001011011","0000001100100","0000001100101","00000001000","00000001100","00000001101","000000010010","000000010011","000000010100","000000010101","000000010110","000000010111","000000011100","000000011101","000000011110","000000011111"};
static const uint16_t pcc_black_run[] = {0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,41,42,43,44,45,46,47,48,49,50,51,52,53,54,55,56,57,58,59,60,61,62,63,64,128,192,256,320,384,448,512,576,640,704,768,832,896,960,1024,1088,1152,1216,1280,1344,1408,1472,1536,1600,1664,1728,1792,1856,1920,1984,2048,2112,2176,2240,2304,2368,2432,2496,2560};
typedef struct { uint16_t run; uint8_t len; } pcc_e;
static pcc_e pcc_w[8192], pcc_b[8192]; static int pcc_init_done;
static void pcc_fill(pcc_e* tab, const char* const* codes, const uint16_t* runs, int n) {
    for (int i = 0; i < n; i++) {
        const char* c = codes[i]; int len = 0, v = 0; while (c[len]) { v = (v << 1) | (c[len] - '0'); len++; }
        int sh = 13 - len; int base = v << sh;
        for (int k = 0; k < (1 << sh); k++) { tab[base + k].run = runs[i]; tab[base + k].len = (uint8_t)len; }
    }
}
static void pcc_init(void) {
    if (pcc_init_done) return;
    for (int i = 0; i < 8192; i++) { pcc_w[i].len = 0; pcc_b[i].len = 0; }
    pcc_fill(pcc_w, pcc_white, pcc_white_run, (int)(sizeof pcc_white_run / sizeof pcc_white_run[0]));
    pcc_fill(pcc_b, pcc_black, pcc_black_run, (int)(sizeof pcc_black_run / sizeof pcc_black_run[0]));
    pcc_init_done = 1;
}
typedef struct { const uint8_t* d; size_t nbits, pos; } pcc_bits;
static inline uint32_t pcc_peek(const pcc_bits* b, int n) {   /* n <= 24 */
    uint32_t v = 0;
    size_t p = b->pos;
    for (int i = 0; i < n; i++) { size_t q = p + (size_t)i; v <<= 1; if (q < b->nbits) v |= (b->d[q >> 3] >> (7 - (q & 7))) & 1; }
    return v;
}
static inline uint32_t pcc_peek_fast(const pcc_bits* b, int n) {
    size_t byte = b->pos >> 3; int off = (int)(b->pos & 7);
    uint32_t v = 0; size_t nb = (b->nbits + 7) >> 3;
    for (int i = 0; i < 4; i++) { v <<= 8; if (byte + (size_t)i < nb) v |= b->d[byte + (size_t)i]; }
    return (v << off) >> (32 - n);
}
/* Lauflaenge lesen (Summe aus Aufbaucodes und Endcode); -1 bei Fehler */
static int pcc_run(pcc_bits* b, int black) {
    int total = 0;
    for (;;) {
        uint32_t v = pcc_peek_fast(b, 13);
        pcc_e e = black ? pcc_b[v] : pcc_w[v];
        if (e.len == 0) return -1;
        b->pos += e.len; total += e.run;
        if (e.run < 64) return total;
        if (total > 100000) return -1;
    }
}
/* Setzt die Pixel [x0,x1) der Zeile auf Schwarz (bit = 1 in dieser Darstellung, spaeter ggf. invertiert) */
static void pcc_zeile_aus_wechseln(const int* chg, int n, int cols, uint8_t* row) {
    int stride = (cols + 7) >> 3;
    for (int i = 0; i < stride; i++) row[i] = 0;
    for (int i = 0; i < n; i += 2) {
        int x0 = chg[i], x1 = (i + 1 < n) ? chg[i + 1] : cols;
        if (x1 > cols) x1 = cols; if (x0 < 0) x0 = 0;
        for (int x = x0; x < x1; ) {
            if ((x & 7) == 0 && x + 8 <= x1) { row[x >> 3] = 0xFF; x += 8; }
            else { row[x >> 3] |= (uint8_t)(0x80 >> (x & 7)); x++; }
        }
    }
}
/* Dekodierung. K<0: G4; K=0: G3 1D; K>0: G3 gemischt 1D/2D. Rueckgabe: Anzahl dekodierter Zeilen. */
static int pdf_ccitt(const uint8_t* d, size_t n, int K, int cols, int rows, int blackis1, int bytealign, int endofline, uint8_t* out, size_t outcap, int* fehler) {
    pcc_init();
    int stride = (cols + 7) >> 3;
    if (cols < 1 || cols > 16384) return 0;
    pcc_bits b; b.d = d; b.nbits = n * 8; b.pos = 0;
    int* ref = (int*)0; int* cur = (int*)0;
    /* Wechselpositions-Puffer: statisch begrenzt */
    static int refbuf[16384 + 8], curbuf[16384 + 8];
    ref = refbuf; cur = curbuf;
    int nref = 0;
    int y = 0; *fehler = 0;
    uint8_t white_fill = blackis1 ? 0x00 : 0xFF;
    /* Anfang: ggf. EOL ueberspringen */
    while (rows <= 0 || y < rows) {
        if ((size_t)(y + 1) * (size_t)stride > outcap) break;
        if (b.pos >= b.nbits) break;
        /* EOL / Fuellbits */
        int is1d = (K == 0);
        if (K >= 0) {
            /* Nullen vor EOL ueberspringen */
            size_t save = b.pos;
            int zeros = 0;
            while (b.pos < b.nbits && pcc_peek(&b, 1) == 0 && zeros < 8192) { b.pos++; zeros++; }
            if (zeros >= 11 && b.pos < b.nbits && pcc_peek(&b, 1) == 1) {
                b.pos++;                                  /* EOL */
                if (K > 0) { is1d = (int)pcc_peek(&b, 1); b.pos++; }
                /* mehrere EOL hintereinander = RTC */
                size_t p2 = b.pos; int zz = 0;
                while (p2 < b.nbits && ((b.d[p2 >> 3] >> (7 - (p2 & 7))) & 1) == 0 && zz < 11) { p2++; zz++; }
                if (zz >= 11 && K == 0 && y > 0) break;
            } else {
                b.pos = save;
                if (K > 0) { is1d = 1; }
                if (endofline && zeros >= 11) { }
            }
            if (bytealign) b.pos = (b.pos + 7) & ~(size_t)7;
        } else if (bytealign) b.pos = (b.pos + 7) & ~(size_t)7;
        if (K < 0) {
            /* EOFB: 000000000001 000000000001 */
            if (pcc_peek(&b, 12) == 1) break;
        }
        int ncur = 0; int a0 = -1; int color = 0; int ok = 1;
        if (K < 0 || (K > 0 && !is1d)) {
            /* 2D */
            int bi = 0;   /* Index in ref */
            while (a0 < cols) {
                /* b1/b2 bestimmen */
                int idx = bi;
                while (idx > 0 && ref[idx - 1] > a0) idx--;     /* zurueck, falls noetig */
                while (idx < nref && (ref[idx] <= a0 && !(a0 < 0)) ) idx++;
                if (a0 < 0) idx = 0;
                if ((idx & 1) != color) idx++;
                while (idx < nref && ref[idx] <= a0 && a0 >= 0) idx += 2;
                int b1 = idx < nref ? ref[idx] : cols, b2 = idx + 1 < nref ? ref[idx + 1] : cols;
                bi = idx;
                uint32_t v = pcc_peek_fast(&b, 7);
                if (v >> 6) { b.pos += 1; int a1 = b1; cur[ncur++] = a1; a0 = a1; color ^= 1; }                   /* V0 */
                else if ((v >> 4) == 3) { b.pos += 3; int a1 = b1 + 1; cur[ncur++] = a1; a0 = a1; color ^= 1; }   /* VR1 011 */
                else if ((v >> 4) == 2) { b.pos += 3; int a1 = b1 - 1; cur[ncur++] = a1; a0 = a1; color ^= 1; }   /* VL1 010 */
                else if ((v >> 4) == 1) {                                                                         /* H 001 */
                    b.pos += 3;
                    int r1 = pcc_run(&b, color), r2 = pcc_run(&b, !color);
                    if (r1 < 0 || r2 < 0) { ok = 0; break; }
                    int s = a0 < 0 ? 0 : a0;
                    int a1 = s + r1, a2 = a1 + r2;
                    if (a1 > cols) a1 = cols; if (a2 > cols) a2 = cols;
                    cur[ncur++] = a1; cur[ncur++] = a2; a0 = a2;
                }
                else if ((v >> 3) == 1) { b.pos += 4; a0 = b2; }                                                  /* P 0001 */
                else if ((v >> 1) == 3) { b.pos += 6; int a1 = b1 + 2; cur[ncur++] = a1; a0 = a1; color ^= 1; }   /* VR2 000011 */
                else if ((v >> 1) == 2) { b.pos += 6; int a1 = b1 - 2; cur[ncur++] = a1; a0 = a1; color ^= 1; }   /* VL2 000010 */
                else if (v == 3) { b.pos += 7; int a1 = b1 + 3; cur[ncur++] = a1; a0 = a1; color ^= 1; }         /* VR3 0000011 */
                else if (v == 2) { b.pos += 7; int a1 = b1 - 3; cur[ncur++] = a1; a0 = a1; color ^= 1; }         /* VL3 0000010 */
                else { ok = 0; break; }
                if (ncur > 16384) { ok = 0; break; }
                if (ncur > 0 && cur[ncur - 1] < 0) cur[ncur - 1] = 0;
                if (a0 >= cols) break;
            }
        } else {
            /* 1D */
            int x = 0; color = 0;
            while (x < cols) {
                int r = pcc_run(&b, color);
                if (r < 0) { ok = 0; break; }
                x += r; if (x > cols) x = cols;
                cur[ncur++] = x; color ^= 1;
                if (ncur > 16384) { ok = 0; break; }
            }
            /* Nach der letzten Position steht ein Wechsel auf die naechste Farbe (cols) */
        }
        if (!ok) {
            *fehler = 1;
            if (K < 0) break;            /* G4: keine Resynchronisation moeglich */
            /* G3: bis zum naechsten EOL suchen */
            int found = 0;
            while (b.pos + 12 <= b.nbits) { if (pcc_peek(&b, 12) == 1) { found = 1; break; } b.pos++; }
            if (!found) break;
            /* Zeile wird mit Weiss/bisherigem aufgefuellt */
        }
        /* Wechsel normalisieren: monoton, nicht ueber cols */
        { int m = 0; for (int i = 0; i < ncur; i++) { int v = cur[i]; if (v > cols) v = cols; if (m > 0 && v < cur[m - 1]) v = cur[m - 1]; cur[m++] = v; } ncur = m; }
        uint8_t* row = out + (size_t)y * (size_t)stride;
        pcc_zeile_aus_wechseln(cur, ncur, cols, row);
        /* Darstellung: schwarz = 1 hier; ausgeben je nach BlackIs1 */
        if (!blackis1) for (int i = 0; i < stride; i++) row[i] = (uint8_t)~row[i];
        (void)white_fill;
        /* aktuelle Zeile wird Referenz */
        for (int i = 0; i < ncur; i++) ref[i] = cur[i];
        nref = ncur;
        y++;
        if (!ok && K >= 0) continue;
    }
    return y;
}
#endif
