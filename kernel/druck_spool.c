/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#pragma GCC optimize("O2")
#include "druck_spool.h"
#include "druckauftrag.h"
#include "drucker_ui.h"
#include "deflate.h"
#include "inflate.h"
#include "heap.h"
#include "string.h"

/* Seiten, die ein Programm im Benutzerraum (Bildbetrachter, PDF-Betrachter) zum Drucken abgibt. Jede Seite wird gepackt (zlib, RGB)
 * abgelegt, so dass auch ein Dokument mit vielen Textseiten wenig Speicher braucht; der Druckdialog holt sie bei Bedarf zurueck. */
#define SP_MAX_SEITEN 120
struct sp_seite { uint8_t* z; uint32_t zn; int zeilen; };
struct sp { char titel[48]; int w, h, max, n; uint8_t* roh; uint32_t roh_n; struct sp_seite s[SP_MAX_SEITEN]; };
static struct sp* g_sp;

static void sp_frei(void* c) {
    struct sp* s = (struct sp*)c;
    if (!s) return;
    for (int i = 0; i < s->n; i++) if (s->s[i].z) kfree(s->s[i].z);
    if (s->roh) kfree(s->roh);
    kfree(s);
}
void druck_spool_abbrechen(void) { if (g_sp) { sp_frei(g_sp); g_sp = 0; } }
int druck_spool_beginnen(const char* titel, int w, int h, int seiten_max) {
    druck_spool_abbrechen();
    if (w < 8 || h < 8 || w > 8192 || h > 8192 || seiten_max < 1) return -1;
    if (seiten_max > SP_MAX_SEITEN) seiten_max = SP_MAX_SEITEN;
    struct sp* s = (struct sp*)kmalloc(sizeof *s);
    if (!s) return -1;
    memset(s, 0, sizeof *s);
    int k = 0; while (titel && titel[k] && k < 47) { s->titel[k] = titel[k]; k++; }
    s->w = w; s->h = h; s->max = seiten_max;
    g_sp = s;
    return 0;
}
/* Originaldokument (PDF-Datei) zum Auftrag; wird bei Druckern mit PDF-Annahme statt der Seitenbilder gesendet */
int druck_spool_original(const uint8_t* daten, uint32_t n) {
    struct sp* s = g_sp;
    if (!s || n < 16 || n > (16u << 20)) return -1;
    if (s->roh) { kfree(s->roh); s->roh = 0; }
    s->roh = (uint8_t*)kmalloc(n);
    if (!s->roh) return -1;
    memcpy(s->roh, daten, n); s->roh_n = n;
    return 0;
}
int druck_spool_breite(void) { return g_sp ? g_sp->w : 0; }
int druck_spool_seite(const uint32_t* px, int zeilen) {
    struct sp* s = g_sp;
    if (!s || s->n >= s->max || zeilen < 1 || zeilen > s->h) return -1;
    uint32_t rn = (uint32_t)s->w * (uint32_t)zeilen * 3;
    uint8_t* roh = (uint8_t*)kmalloc(rn);
    if (!roh) return -1;
    for (uint32_t i = 0, j = 0; i < (uint32_t)s->w * (uint32_t)zeilen; i++) { uint32_t c = px[i]; roh[j++] = (uint8_t)(c >> 16); roh[j++] = (uint8_t)(c >> 8); roh[j++] = (uint8_t)c; }
    uint32_t cap = ZLIB_PACKEN_MAX(rn);
    uint8_t* z = (uint8_t*)kmalloc(cap);
    if (!z) { kfree(roh); return -1; }
    int zn = zlib_packen(roh, rn, z, cap);
    kfree(roh);
    if (zn < 0) { kfree(z); return -1; }
    s->s[s->n].z = z; s->s[s->n].zn = (uint32_t)zn; s->s[s->n].zeilen = zeilen; s->n++;
    return 0;
}
static int sp_holen(void* c, int nr, uint32_t* px, int w, int h) {
    struct sp* s = (struct sp*)c;
    if (nr < 0 || nr >= s->n || w != s->w) return 0;
    struct sp_seite* p = &s->s[nr];
    int z = p->zeilen < h ? p->zeilen : h;
    uint32_t rn = (uint32_t)w * (uint32_t)p->zeilen * 3, got = 0;
    uint8_t* roh = (uint8_t*)kmalloc(rn);
    if (!roh) return 0;
    inflate_entpacken(p->z, p->zn, roh, rn, &got, 1);
    if (got < rn) memset(roh + got, 255, rn - got);
    for (uint32_t i = 0, j = 0; i < (uint32_t)w * (uint32_t)z; i++, j += 3) px[i] = ((uint32_t)roh[j] << 16) | ((uint32_t)roh[j + 1] << 8) | roh[j + 2];
    kfree(roh);
    return z;
}
int druck_spool_oeffnen(void) {
    struct sp* s = g_sp;
    if (!s || s->n < 1) return -1;
    g_sp = 0;
    struct druck_job j; memset(&j, 0, sizeof j);
    memcpy(j.titel, s->titel, sizeof j.titel);
    j.seiten = s->n; j.w = s->w; j.h = s->h; j.fn = sp_holen; j.ctx = s; j.frei = sp_frei; j.roh = s->roh; j.roh_n = s->roh_n;
    j.auto_quer = (s->n == 1 && s->s[0].zeilen > 0 && s->w > s->s[0].zeilen);
    druckdialog_oeffnen(&j);
    return 0;
}
