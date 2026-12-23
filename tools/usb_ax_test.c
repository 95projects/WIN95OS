/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat */
#include <stdio.h>
#include <string.h>
#include "usb_ax.h"
static int fehler, n;
#define PR(c) do { n++; if (!(c)) { fehler++; printf("FEHLER Zeile %d: %s\n", __LINE__, #c); } } while (0)
int main(void) {
    PR(ax_geraet_bekannt(0x0B95, 0x772B)); PR(!ax_geraet_bekannt(0x0BDA, 0x8152)); PR(!ax_geraet_bekannt(0, 0));
    PR(ax_kopf(0x0040) == 0xFFBF0040u);
    PR(ax_kopf_laenge(ax_kopf(60)) == 60); PR(ax_kopf_laenge(ax_kopf(1514)) == 1514);
    PR(ax_kopf_laenge(0x00000040u) == -1);
    PR(ax_chipcode(0x25) == 0x20); PR(ax_chipcode(0x01) == 0x00);
    /* zwei Rahmen: 3 Byte (Fuellbyte) und 4 Byte */
    uint8_t b[32]; memset(b, 0, sizeof b); int p = 0;
    uint32_t k = ax_kopf(3); memcpy(b + p, &k, 4); p += 4; b[p] = 1; b[p+1] = 2; b[p+2] = 3; p += 4;
    k = ax_kopf(4); memcpy(b + p, &k, 4); p += 4; b[p] = 9; b[p+1] = 8; b[p+2] = 7; b[p+3] = 6; p += 4;
    int pos = 0, st, rl;
    PR(ax_rx_weiter(b, p, &pos, &st, &rl) == 1 && st == 4 && rl == 3 && pos == 8);
    PR(ax_rx_weiter(b, p, &pos, &st, &rl) == 1 && st == 12 && rl == 4 && b[st] == 9 && pos == 16);
    PR(ax_rx_weiter(b, p, &pos, &st, &rl) == 0);
    pos = 0; PR(ax_rx_weiter(b, 6, &pos, &st, &rl) == -1);   /* Rahmen laeuft ueber das Ende */
    memset(b, 0, 8); pos = 0; PR(ax_rx_weiter(b, 8, &pos, &st, &rl) == -1);
    PR(ax_medium_aus_phy(0x0000, 0x01E1, 0x01E1) == 0);
    PR(ax_medium_aus_phy(0x0004, 0x01E1, 0x01E1) == (AX_MEDIUM_AC | AX_MEDIUM_RE | AX_MEDIUM_PS | AX_MEDIUM_FD | AX_MEDIUM_TFC | AX_MEDIUM_RFC));
    PR(ax_medium_aus_phy(0x0004, 0x01E1, 0x0081) == (AX_MEDIUM_AC | AX_MEDIUM_RE | AX_MEDIUM_PS));   /* nur 100 Halb gemeinsam */
    PR(ax_medium_aus_phy(0x0004, 0x01E1, 0x0021) == (AX_MEDIUM_AC | AX_MEDIUM_RE));                   /* 10 Halb */
    PR(ax_medium_aus_phy(0x0004, 0x01E1, 0x0041) == (AX_MEDIUM_AC | AX_MEDIUM_RE | AX_MEDIUM_FD | AX_MEDIUM_TFC | AX_MEDIUM_RFC)); /* 10 Voll */
    printf("%d Pruefungen, %d Fehler\n%s\n", n, fehler, fehler ? "FEHLER" : "alles ok");
    return fehler != 0;
}
