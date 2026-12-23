/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat */
#include <stdio.h>
#include <string.h>
#include "prw_kern.h"
static int fehler, n;
#define PR(c) do { n++; if (!(c)) { fehler++; printf("FEHLER Zeile %d: %s\n", __LINE__, #c); } } while (0)
static int anh(uint8_t* b, int p, const void* d, int l) { memcpy(b + p, d, l); return p + l; }
int main(void) {
    uint8_t t[256]; int p; uint32_t g, z;
    /* Device(XHC_) { Name(_ADR, 0x00140000) Name(_PRW, Package(){0x6D, 3}) }  -> Name-Form */
    { uint8_t adr[] = {0x08,'_','A','D','R',0x0C,0x00,0x00,0x14,0x00};
      uint8_t prw[] = {0x08,'_','P','R','W',0x12,0x06,0x02,0x0A,0x6D,0x0A,0x03};
      p = 0; t[p++] = 0x5B; t[p++] = 0x82; int lp = p++; p = anh(t, p, "XHC_", 4); p = anh(t, p, adr, sizeof adr); p = anh(t, p, prw, sizeof prw);
      t[lp] = (uint8_t)(p - 2); }
    PR(prw_fuer_pci(t, p, 0x00140000, &g, &z) && g == 0x6D && z == 3);
    PR(!prw_fuer_pci(t, p, 0x00140001, &g, &z));
    /* Method-Form mit Wrapper: Method(_PRW,0){ Return(GPRW(0x6D, 4)) } */
    { uint8_t adr[] = {0x08,'_','A','D','R',0x0A,0x1D};
      uint8_t m[] = {0x14,0x0F,'_','P','R','W',0x00, 0xA4,'G','P','R','W',0x0A,0x6D,0x0A,0x04};
      /* PkgLength der Methode: Laenge ab dem PkgLength-Byte = 1 + 4 + 1 + 1 + 4 + 4 = 15 = 0x0F */
      p = 0; t[p++] = 0x5B; t[p++] = 0x82; int lp = p++; p = anh(t, p, "XHCI", 4); p = anh(t, p, adr, sizeof adr); p = anh(t, p, m, sizeof m);
      t[lp] = (uint8_t)(p - 2); }
    PR(prw_fuer_pci(t, p, 0x1D, &g, &z) && g == 0x6D && z == 4);
    /* Method-Form mit Package-Literal */
    { uint8_t adr[] = {0x08,'_','A','D','R',0x0A,0x14};
      uint8_t m[] = {0x14,0x0D,'_','P','R','W',0x00, 0xA4,0x12,0x05,0x02,0x0A,0x09,0x01};
      p = 0; t[p++] = 0x5B; t[p++] = 0x82; int lp = p++; p = anh(t, p, "XHCI", 4); p = anh(t, p, adr, sizeof adr); p = anh(t, p, m, sizeof m);
      t[lp] = (uint8_t)(p - 2); }
    PR(prw_fuer_pci(t, p, 0x14, &g, &z) && g == 9 && z == 1);
    /* Fremdes _PRW in verschachteltem Device darf nicht fuer das aeussere gelten */
    { uint8_t adr[] = {0x08,'_','A','D','R',0x0A,0x02};
      uint8_t in_adr[] = {0x08,'_','A','D','R',0x00};
      uint8_t in_prw[] = {0x08,'_','P','R','W',0x12,0x05,0x02,0x0A,0x33,0x01};
      p = 0; t[p++] = 0x5B; t[p++] = 0x82; int lp = p++; p = anh(t, p, "OUT_", 4); p = anh(t, p, adr, sizeof adr);
      int ip = p; t[p++] = 0x5B; t[p++] = 0x82; int ilp = p++; p = anh(t, p, "INN_", 4); p = anh(t, p, in_adr, sizeof in_adr); p = anh(t, p, in_prw, sizeof in_prw);
      t[ilp] = (uint8_t)(p - ip - 2);
      t[lp] = (uint8_t)(p - 2); }
    PR(!prw_fuer_pci(t, p, 0x02, &g, &z));
    PR(!prw_fuer_pci(t, 4, 0, &g, &z));
    /* PkgLength-Kodierung */
    { uint8_t a[2] = {0x41, 0x02}; uint32_t l; int b; PR(prw_pkglen(a, a + 2, &l, &b) && b == 2 && l == (1 | (2 << 4))); }
    printf("%d Pruefungen, %d Fehler\n%s\n", n, fehler, fehler ? "FEHLER" : "alles ok");
    return fehler != 0;
}
