/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef HTTPCACHE_H
#define HTTPCACHE_H
#include <stdint.h>
/* HTTP-Zwischenspeicher im Arbeitsspeicher (httpcache.c) */
#define HC_FEHLT   0   /* nicht gespeichert (oder nicht bestaetigbar): normal holen */
#define HC_FRISCH  1   /* direkt aus dem Speicher */
#define HC_PRUEFEN 2   /* bedingt anfragen (If-None-Match / If-Modified-Since), bei 304 aus dem Speicher */
struct hc_treffer {
    const char* end_url; const char* kopf; int kopf_len;
    const uint8_t* koerper; uint32_t koerper_len;
    const char* etag; const char* last_modified;
};
int  hc_suchen(const char* url, struct hc_treffer* t);
void hc_bestaetigt(const char* url, const char* kopf304, int kopf_len);
void hc_speichern(const char* url, const char* end_url, const char* kopf, int kopf_len, const uint8_t* koerper, uint32_t n);
void hc_entfernen(const char* url);
void hc_leeren(void);
void hc_statistik(uint32_t* eintraege, uint64_t* bytes, uint32_t* treffer, uint32_t* bestaetigt, uint32_t* neu);
#endif
