/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef ATH9K_H
#define ATH9K_H

#include "netdev.h"

/*
 * Atheros AR5416/AR9160/AR9280/AR9285/AR9287 ("ath9k", Nicht-AR9003-
 * Familie) — WLAN-Etappe 3, letzte Etappe des WLAN-Projekts.
 *
 * Nutzt dieselbe gemeinsame 802.11-Schicht wie ath5k.c (wlan80211.c,
 * Etappe 1) — identisches Anschlussmuster (roh_senden()/kanal_setzen()).
 *
 * VERHAELTNIS ZU ATH5K.C: Die MAC-DMA-Basisregister (Reset, Kontroll-
 * register, RX-Deskriptor-Zeiger, RX-Konfiguration) liegen laut der
 * oeffentlichen ath9k-reg.h an DENSELBEN Adressen wie bei ath5k
 * (0x0008/0x000c/0x0014/0x0034) — Atheros hat dieses MAC-Register-
 * Layout ueber Generationen hinweg beibehalten. Dieser Treiber baut
 * deshalb strukturell auf ath5k.c auf, mit denselben Einschraenkungen
 * (siehe ATH9K_REAL_HARDWARE.md fuer die volle, nach Zuversicht
 * sortierte Aufschluesselung — inhaltlich dasselbe Muster wie
 * ATH5K_REAL_HARDWARE.md).
 *
 * ZUSAETZLICHE Unsicherheit gegenueber ath5k: das echte ath9k-
 * Deskriptor-Format heisst "ar5416_desc" und ist laut Datenstruktur-
 * Uebersicht des Linux-Treibers KOMPLEXER als das von ath5k (802.11n-
 * Rate-Serien, Aggregation, mehr Statusfelder) — wir nutzen hier
 * bewusst dasselbe vereinfachte Deskriptor-Layout wie ath5k.c statt
 * das echte ar5416_desc-Format nachzubauen, was die Zuversicht beim
 * Deskriptor-Teil nochmal niedriger macht als bei ath5k.c.
 *
 * Geraete-ID-Liste bewusst auf die AELTERE, "Legacy-Deskriptor-
 * naehere" ath9k-Generation beschraenkt (AR5416 bis AR9287) — die
 * neuere AR9300-Familie nutzt ein komplett anderes Deskriptor-Format
 * ("ar9003_desc") und wird hier NICHT unterstuetzt.
 */

int ath9k_init(void);

#endif /* ATH9K_H */
