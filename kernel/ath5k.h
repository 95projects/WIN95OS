/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef ATH5K_H
#define ATH5K_H

#include "netdev.h"

/*
 * Atheros AR5211/AR5212 ("ath5k") — WLAN-Etappe 2.
 *
 * Nutzt die gemeinsame 802.11-Schicht aus wlan80211.c (Etappe 1) —
 * dieser Treiber liefert nur roh_senden()/kanal_setzen() und pollt
 * seinen eigenen RX-Ring, alles andere (Scan/Auth/Assoc/Ethernet-
 * Uebersetzung) passiert dort.
 *
 * WICHTIGE EINSCHRAENKUNG — siehe ATH5K_REAL_HARDWARE.md fuer die
 * volle Begruendung: Die MAC/QCU/DCU-Basisregister (Reset, Stations-
 * ID, RX-Filter, Sende-/Empfangswarteschlangen) sind aus der
 * oeffentlichen Registerdatei des Linux-Treibers bestaetigt — hohe
 * Zuversicht. Das genaue BIT-LAYOUT innerhalb eines einzelnen TX-/
 * RX-Deskriptors (welches Bit "fertig" bedeutet, wo die Laenge
 * steht) ist dagegen NICHT bestaetigt — best-effort abgeleitet,
 * niedrigste Zuversicht in diesem Treiber, siehe unten.
 *
 * Bewusst NICHT gemacht (siehe ATH5K_REAL_HARDWARE.md):
 *   - Keine PHY-Kalibrierung (initvals.c/rfgain.h/rfbuffer.h) —
 *     ohne die duerfte die Sendeleistung/Empfindlichkeit falsch
 *     sein, aber der Chip sollte trotzdem grundsaetzlich senden/
 *     empfangen koennen.
 *   - Keine EEPROM-Kalibrierungsdaten-Auswertung — nur eine rohe
 *     EEPROM-Wortlese-Funktion (fuer eine spaetere Erweiterung
 *     vorbereitet), aktuell ungenutzt.
 *   - Kanalwechsel (kanal_setzen) NICHT implementiert — braucht die
 *     PHY/Synthesizer-Ansteuerung, die ohne Kalibrierung nicht
 *     seriös geht. wlan80211.c faellt dafuer automatisch auf
 *     Einzelkanal-Scan zurueck (siehe wlan80211.h).
 *   - Keine echte MAC-Adresse aus dem EEPROM gelesen — Ersatzadresse
 *     wie bei e1000.c/virtio_net.c, wenn nichts Gueltiges gefunden
 *     wird.
 */

int ath5k_init(void);

#endif /* ATH5K_H */
