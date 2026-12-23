/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef VORLADER_H
#define VORLADER_H
#include <stdint.h>
#include "http.h"

/* Vorlader: holt die Adressen einer Seite (Stylesheets, Skripte, Bilder) gebuendelt und gleichzeitig.
 * Bis zu VORLADER_PARALLEL Hilfs-Tasks, jede mit eigenem HTTP-Kontext (http_ctx_anmelden), laden aus einer Warteschlange; je Server
 * hoechstens VORLADER_PRO_HOST zugleich, und der erste Zugriff auf einen Server geht allein (Namensaufloesung, Verbindungsaufbau).
 * Fertige Antworten liegen in einem Zwischenspeicher mit Obergrenze; der Browser fragt ihn mit vorlader_holen() vor dem
 * normalen Abruf. Ein Seitenwechsel ruft vorlader_abbrechen(). */
#define VORLADER_PARALLEL 16
#define VORLADER_PRO_HOST 8

/* Adresse vormerken (nur http/https, GET). 1 = vorgemerkt, 0 = nicht (doppelt, voll, ungeeignet). */
int  vorlader_hinzu(const char* url);
/* Antwort aus dem Zwischenspeicher: wartet, wenn die Adresse gerade geladen wird oder ansteht. 1 = Treffer (Koerper in puffer,
 * ant gefuellt, http_letzte_url/http_antwort_kopf gesetzt), 0 = nicht vorhanden oder fehlgeschlagen (normal laden). */
int  vorlader_holen(const char* url, uint8_t* puffer, uint32_t cap, struct http_antwort* ant);
/* Alles abbrechen und den Zwischenspeicher leeren (wartet kurz, bis die Hilfs-Tasks beendet sind). */
void vorlader_abbrechen(void);
/* Kennzahlen: Treffer, geladen, fehlgeschlagen, hoechste gleichzeitige Anzahl, Bytes im Zwischenspeicher. */
void vorlader_statistik(int* treffer, int* geladen, int* fehl, int* parallel_max, uint32_t* bytes);
/* Entwicklungstest (Shell "httppar"): Adressen laden, Ablauf messen. */
#endif
