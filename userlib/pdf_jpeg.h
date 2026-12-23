/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef PDF_JPEG_H
#define PDF_JPEG_H
/* pdf_jpeg.h — JPEG fuer PDF (DCTDecode): Baseline + Progressive, 1/3/4 Komponenten (YCbCr, RGB, CMYK, YCCK),
 * wahlweise gleich um den Faktor red (1,2,4,8) verkleinert ausgegeben.  Baut auf bilddec.h auf. */
#include "bilddec.h"
typedef struct { int red; uint8_t* out; int w, h, nc, fw, fh, adobe; } pdf_jpg_t;
static int pdf_jpeg(bd_t* c, pdf_jpg_t* J) {
    const uint8_t* d = c->d; uint64_t n = c->n, pos = 2;
    uint16_t qt[4][64]; int have_q[4] = { 0, 0, 0, 0 };
    bd_jh* dc = (bd_jh*)bd_alloc(c, sizeof(bd_jh) * 4); bd_jh* ac = (bd_jh*)bd_alloc(c, sizeof(bd_jh) * 4);
    if (!dc || !ac) return bd_fail(c, "Zu wenig Arbeitsspeicher");
    for (int i = 0; i < 4; i++) { dc[i].ok = 0; ac[i].ok = 0; }
    bd_jcomp comp[4]; int nc = 0, W = 0, H = 0, hmax = 1, vmax = 1, mcux = 0, mcuy = 0, ri = 0, adobe = -1, got_sof = 0, scans = 0, prog = 0;
    while (pos + 4 <= n) {
        if (d[pos] != 0xFF) { pos++; continue; }
        int m = d[pos + 1];
        if (m == 0xFF) { pos++; continue; }
        if (m == 0x00 || (m >= 0xD0 && m <= 0xD7) || m == 0x01) { pos += 2; continue; }
        if (m == 0xD9) break;
        if (m == 0xD8) { pos += 2; continue; }
        uint32_t len = bd_be16(d + pos + 2);
        if (len < 2 || pos + 2 + len > n) return bd_fail(c, "JPEG: Segment abgeschnitten");
        const uint8_t* s = d + pos + 4; uint32_t sl = len - 2;
        if (m == 0xDB) {
            uint32_t i = 0;
            while (i < sl) {
                int pq = s[i] >> 4, tq = s[i] & 15; i++;
                if (tq > 3) return bd_fail(c, "JPEG: ungueltige Quantisierung");
                for (int k = 0; k < 64; k++) {
                    if (pq) { if (i + 2 > sl) return bd_fail(c, "JPEG: DQT abgeschnitten"); qt[tq][bd_zz[k]] = (uint16_t)bd_be16(s + i); i += 2; }
                    else { if (i + 1 > sl) return bd_fail(c, "JPEG: DQT abgeschnitten"); qt[tq][bd_zz[k]] = s[i]; i++; }
                }
                have_q[tq] = 1;
            }
        } else if (m == 0xC0 || m == 0xC1 || m == 0xC2) {
            prog = (m == 0xC2);
            if (sl < 6 || s[0] != 8) return bd_fail(c, "JPEG: nur 8 Bit unterstuetzt");
            H = (int)bd_be16(s + 1); W = (int)bd_be16(s + 3); nc = s[5];
            if (nc != 1 && nc != 3 && nc != 4) return bd_fail(c, "JPEG: Komponentenzahl nicht unterstuetzt");
            if (sl < 6 + (uint32_t)nc * 3) return bd_fail(c, "JPEG: SOF abgeschnitten");
            for (int i = 0; i < nc; i++) {
                comp[i].id = s[6 + i * 3]; comp[i].h = s[7 + i * 3] >> 4; comp[i].v = s[7 + i * 3] & 15; comp[i].tq = s[8 + i * 3] & 3;
                if (comp[i].h < 1 || comp[i].h > 4 || comp[i].v < 1 || comp[i].v > 4) return bd_fail(c, "JPEG: ungueltige Unterabtastung");
                if (comp[i].h > hmax) hmax = comp[i].h;
                if (comp[i].v > vmax) vmax = comp[i].v;
            }
            if (bd_masse_ok(c, W, H)) return -1;
            mcux = (W + 8 * hmax - 1) / (8 * hmax); mcuy = (H + 8 * vmax - 1) / (8 * vmax);
            for (int i = 0; i < nc; i++) {
                comp[i].pw = mcux * comp[i].h * 8; comp[i].ph = mcuy * comp[i].v * 8;
                comp[i].plane = (uint8_t*)bd_alloc(c, (uint64_t)comp[i].pw * comp[i].ph);
                if (!comp[i].plane) return bd_fail(c, "Zu wenig Arbeitsspeicher (Bild zu gross)");
                bd_zero(comp[i].plane, (uint64_t)comp[i].pw * comp[i].ph);
                comp[i].bw = comp[i].pw / 8; comp[i].bh = comp[i].ph / 8; comp[i].coef = 0;
                if (prog) {
                    uint64_t cb = (uint64_t)comp[i].bw * comp[i].bh * 64 * 2;
                    comp[i].coef = (int16_t*)bd_alloc(c, cb);
                    if (!comp[i].coef) return bd_fail(c, "Zu wenig Arbeitsspeicher (Bild zu gross)");
                    bd_zero(comp[i].coef, cb);
                }
            }
            got_sof = 1;
        } else if (m >= 0xC3 && m <= 0xCF && m != 0xC4 && m != 0xC8 && m != 0xCC) {
            return bd_fail(c, "JPEG: Kodierungsart nicht unterstuetzt");
        } else if (m == 0xC4) {
            uint32_t i = 0;
            while (i + 17 <= sl) {
                int tc = s[i] >> 4, th = s[i] & 15; i++;
                if (th > 3 || tc > 1) return bd_fail(c, "JPEG: ungueltige Huffman-Tabelle");
                bd_jh* t = tc ? &ac[th] : &dc[th];
                int tot = 0; t->bits[0] = 0;
                for (int l = 1; l <= 16; l++) { t->bits[l] = s[i++]; tot += t->bits[l]; }
                if (tot > 256 || i + (uint32_t)tot > sl) return bd_fail(c, "JPEG: Huffman-Tabelle abgeschnitten");
                for (int k = 0; k < tot; k++) t->val[k] = s[i++];
                bd_jh_bauen(t);
            }
        } else if (m == 0xDD) {
            if (sl >= 2) ri = (int)bd_be16(s);
        } else if (m == 0xEE && sl >= 12 && s[0] == 'A' && s[1] == 'd' && s[2] == 'o' && s[3] == 'b' && s[4] == 'e') {
            adobe = s[11];
        } else if (m == 0xDA) {
            if (!got_sof) return bd_fail(c, "JPEG: SOS vor SOF");
            if (!prog) bd_jstd_fuellen(dc, ac);   /* fehlende DHT -> Standardtabellen (Kamera-MJPEG) */
            int ns = s[0];
            if (ns < 1 || ns > nc || sl < 1 + (uint32_t)ns * 2 + 3) return bd_fail(c, "JPEG: ungueltiger Scan");
            int sc[4];
            for (int i = 0; i < ns; i++) {
                int cid = s[1 + i * 2], tt = s[2 + i * 2]; sc[i] = -1;
                for (int k = 0; k < nc; k++) if (comp[k].id == cid) sc[i] = k;
                if (sc[i] < 0) return bd_fail(c, "JPEG: unbekannte Komponente im Scan");
                comp[sc[i]].td = tt >> 4; comp[sc[i]].ta = tt & 15;
                if (comp[sc[i]].td > 3 || comp[sc[i]].ta > 3) return bd_fail(c, "JPEG: Tabelle fehlt");
                if (!prog && (!dc[comp[sc[i]].td].ok || !ac[comp[sc[i]].ta].ok || !have_q[comp[sc[i]].tq])) return bd_fail(c, "JPEG: Tabelle fehlt");
            }
            if (prog) {
                int ss = s[1 + ns * 2], se = s[2 + ns * 2], ah = s[3 + ns * 2] >> 4, al = s[3 + ns * 2] & 15;
                if (se > 63 || ss > se || al > 13 || (ss > 0 && ns != 1)) return bd_fail(c, "JPEG: ungueltiger progressiver Scan");
                for (int i = 0; i < ns; i++) {
                    bd_jcomp* q = &comp[sc[i]];
                    if (ss == 0 && ah == 0 && !dc[q->td].ok) return bd_fail(c, "JPEG: Tabelle fehlt");
                    if (ss > 0 && !ac[q->ta].ok) return bd_fail(c, "JPEG: Tabelle fehlt");
                }
                pos = bd_jprog_scan(comp, nc, sc, ns, ss, se, ah, al, d, n, pos + 2 + len, ri, dc, ac, W, H, hmax, vmax, mcux, mcuy);
                scans++;
                continue;
            }
            bd_jbits b = { d, n, pos + 2 + len - 2, 0, 0, 0 };
            b.pos = pos + 2 + len;
            int mcus_x, mcus_y;
            if (ns == 1) {
                bd_jcomp* cp = &comp[sc[0]];
                int cw = (W * cp->h + hmax - 1) / hmax, chh = (H * cp->v + vmax - 1) / vmax;
                mcus_x = (cw + 7) / 8; mcus_y = (chh + 7) / 8;
            } else { mcus_x = mcux; mcus_y = mcuy; }
            for (int i = 0; i < nc; i++) comp[i].pred = 0;
            int total = mcus_x * mcus_y, cnt = 0;
            bd_f blk[64];
            for (int my = 0; my < mcus_y; my++) for (int mx = 0; mx < mcus_x; mx++) {
                if (mx == 0) BD_TICK();
                if (ri && cnt && cnt % ri == 0) {      /* Restart: bis zum RSTn-Marker lesen */
                    b.bitcnt = 0;
                    while (b.pos + 1 < n && !(d[b.pos] == 0xFF && d[b.pos + 1] >= 0xD0 && d[b.pos + 1] <= 0xD7)) {
                        if (d[b.pos] == 0xFF && d[b.pos + 1] != 0 && d[b.pos + 1] != 0xFF) break;   /* anderer Marker: aufhoeren */
                        b.pos++;
                    }
                    if (b.pos + 1 < n && d[b.pos] == 0xFF && d[b.pos + 1] >= 0xD0 && d[b.pos + 1] <= 0xD7) b.pos += 2;
                    b.marker = 0;
                    for (int i = 0; i < nc; i++) comp[i].pred = 0;
                }
                cnt++;
                int blocks_h = ns == 1 ? 1 : 0;
                for (int si = 0; si < ns; si++) {
                    bd_jcomp* cp = &comp[sc[si]];
                    int bh = ns == 1 ? 1 : cp->h, bv = ns == 1 ? 1 : cp->v;
                    (void)blocks_h;
                    for (int by = 0; by < bv; by++) for (int bx = 0; bx < bh; bx++) {
                        for (int k = 0; k < 64; k++) blk[k] = 0;
                        int t = bd_jdec(&b, &dc[cp->td]);
                        if (t < 0 || t > 16) t = 0;
                        int diff = t ? bd_jext(bd_jbits_n(&b, t), t) : 0;
                        cp->pred += diff;
                        blk[0] = (bd_f)(cp->pred * (int)qt[cp->tq][0]);
                        for (int k = 1; k < 64; ) {
                            int rs = bd_jdec(&b, &ac[cp->ta]);
                            if (rs < 0) { k = 64; break; }
                            int r = rs >> 4, sz = rs & 15;
                            if (sz == 0) { if (r == 15) { k += 16; continue; } break; }
                            k += r; if (k > 63) break;
                            int v = bd_jext(bd_jbits_n(&b, sz), sz);
                            blk[bd_zz[k]] = (bd_f)(v * (int)qt[cp->tq][bd_zz[k]]);
                            k++;
                        }
                        int px0, py0;
                        if (ns == 1) { px0 = mx * 8; py0 = my * 8; }
                        else { px0 = (mx * cp->h + bx) * 8; py0 = (my * cp->v + by) * 8; }
                        if (px0 + 8 <= cp->pw && py0 + 8 <= cp->ph) bd_jidct(blk, cp->plane + (uint64_t)py0 * cp->pw + px0, cp->pw);
                    }
                }
                if (b.marker && b.pos >= n) { }
            }
            (void)total;
            scans++;
            pos = b.pos;
            /* weiter am naechsten Marker suchen */
            continue;
        }
        pos += 2 + len;
    }
    if (!got_sof) return bd_fail(c, "JPEG: kein Bild");
    if (!scans) return bd_fail(c, "JPEG: keine Bilddaten");
    if (prog) {                                /* Dequantisieren + IDCT ueber alle gesammelten Koeffizienten */
        bd_f blk[64];
        for (int k = 0; k < nc; k++) {
            bd_jcomp* cp = &comp[k];
            if (!have_q[cp->tq]) return bd_fail(c, "JPEG: Tabelle fehlt");
            for (int by = 0; by < cp->bh; by++) {
                BD_TICK();
                for (int bx = 0; bx < cp->bw; bx++) {
                    const int16_t* cf = cp->coef + ((uint64_t)by * cp->bw + bx) * 64;
                    for (int i = 0; i < 64; i++) blk[i] = (bd_f)((int)cf[i] * (int)qt[cp->tq][i]);
                    bd_jidct(blk, cp->plane + (uint64_t)by * 8 * cp->pw + bx * 8, cp->pw);
                }
            }
        }
    }
    int rgb = (nc == 3) && (adobe == 0);
    if (nc == 3 && adobe < 0 && comp[0].id == 'R' && comp[1].id == 'G' && comp[2].id == 'B') rgb = 1;
    int ycck = (nc == 4) && (adobe == 2);
    int f = J->red < 1 ? 1 : J->red;
    int ow = (W + f - 1) / f, oh = (H + f - 1) / f;
    uint8_t* outb = (uint8_t*)bd_alloc(c, (uint64_t)ow * oh * nc);
    uint32_t* acc = (uint32_t*)bd_alloc(c, (uint64_t)ow * nc * 4);
    uint8_t* rowb = (uint8_t*)bd_alloc(c, (uint64_t)W * nc);
    uint16_t* xi0 = (uint16_t*)bd_alloc(c, (uint64_t)W * 4 * 2 * 3);
    if (!outb || !acc || !rowb || !xi0) return bd_fail(c, "Zu wenig Arbeitsspeicher");
    int cw_[4], ch_[4];
    for (int k = 0; k < nc; k++) {
        cw_[k] = (W * comp[k].h + hmax - 1) / hmax; ch_[k] = (H * comp[k].v + vmax - 1) / vmax;
        uint16_t* xs = xi0 + (uint64_t)k * W * 3;
        for (int x = 0; x < W; x++) {
            int num = (2 * x + 1) * comp[k].h - hmax;
            int den = 2 * hmax;
            int x0, wgt;
            if (num < 0) { x0 = 0; wgt = 0; }
            else { x0 = num / den; wgt = ((num % den) * 16 + den / 2) / den; if (wgt >= 16) { x0++; wgt = 0; } }
            int x1 = x0 + 1; if (x0 >= cw_[k]) x0 = cw_[k] - 1; if (x1 >= cw_[k]) x1 = cw_[k] - 1;
            xs[x * 3] = (uint16_t)x0; xs[x * 3 + 1] = (uint16_t)x1; xs[x * 3 + 2] = (uint16_t)wgt;
        }
    }
    for (int i2 = 0; i2 < ow * nc; i2++) acc[i2] = 0;
    for (int y = 0; y < H; y++) {
        BD_TICK();
        int ya[4], yb[4], yw[4];
        for (int k = 0; k < nc; k++) {
            int num = (2 * y + 1) * comp[k].v - vmax, den = 2 * vmax, y0, wgt;
            if (num < 0) { y0 = 0; wgt = 0; }
            else { y0 = num / den; wgt = ((num % den) * 16 + den / 2) / den; if (wgt >= 16) { y0++; wgt = 0; } }
            int y1 = y0 + 1; if (y0 >= ch_[k]) y0 = ch_[k] - 1; if (y1 >= ch_[k]) y1 = ch_[k] - 1;
            ya[k] = y0; yb[k] = y1; yw[k] = wgt;
        }
        for (int x = 0; x < W; x++) {
            int v[4];
            for (int k = 0; k < nc; k++) {
                const uint16_t* xs = xi0 + (uint64_t)k * W * 3 + x * 3;
                const uint8_t* r0 = comp[k].plane + (uint64_t)ya[k] * comp[k].pw;
                const uint8_t* r1 = comp[k].plane + (uint64_t)yb[k] * comp[k].pw;
                int wx = xs[2], wy = yw[k];
                if (!wx && !wy) v[k] = r0[xs[0]];
                else {
                    int top = r0[xs[0]] * (16 - wx) + r0[xs[1]] * wx, bot = r1[xs[0]] * (16 - wx) + r1[xs[1]] * wx;
                    v[k] = (top * (16 - wy) + bot * wy + 128) >> 8;
                }
            }
            if ((nc == 3 && !rgb) || ycck) {
                int cb = v[1] - 128, cr = v[2] - 128;
                int r = v[0] + ((91881 * cr + 32768) >> 16);
                int g = v[0] - ((22554 * cb + 46802 * cr + 32768) >> 16);
                int bl = v[0] + ((116130 * cb + 32768) >> 16);
                if (r < 0) r = 0; if (r > 255) r = 255; if (g < 0) g = 0; if (g > 255) g = 255; if (bl < 0) bl = 0; if (bl > 255) bl = 255;
                if (ycck) { v[0] = 255 - r; v[1] = 255 - g; v[2] = 255 - bl; } else { v[0] = r; v[1] = g; v[2] = bl; }
            }
            uint32_t* ac = acc + (x / f) * nc;
            for (int k = 0; k < nc; k++) ac[k] += (uint32_t)v[k];
        }
        if ((y % f) == f - 1 || y == H - 1) {
            int rows = (y % f) + 1;
            uint8_t* o = outb + (uint64_t)(y / f) * ow * nc;
            for (int x = 0; x < ow; x++) {
                int cols = (x == ow - 1) ? (W - x * f) : f;
                uint32_t div = (uint32_t)(rows * cols);
                for (int k = 0; k < nc; k++) { o[x * nc + k] = (uint8_t)((acc[x * nc + k] + div / 2) / div); acc[x * nc + k] = 0; }
            }
        }
    }
    (void)rowb;
    J->out = outb; J->w = ow; J->h = oh; J->nc = nc; J->fw = W; J->fh = H; J->adobe = adobe;
    c->format = "JPEG";
    return 0;
}


#endif
