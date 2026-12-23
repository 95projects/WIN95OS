/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef VERSION_H
#define VERSION_H

/*
 * Eine einzige Versionsangabe fuer den ganzen Kernel.
 *
 * Vorher hatten "ver" (shell.c) und "About" (programme.c) zwei
 * unabhaengige, fest eingetippte Versionsstrings, die schon
 * auseinandergelaufen waren (0.5.13 vs. 0.5.29, beide laengst
 * veraltet). Ab jetzt gibt es nur noch DIESE Stelle — beim naechsten
 * Versionssprung reicht eine Aenderung hier, statt zwei Stellen im
 * Code im Gleichschritt halten zu muessen.
 */
/* Ab 0.3.0 (Dez 2026) entspricht die Nummer der Release-Nummer auf GitHub (davor intern 0.21.1). */
#define WIN95OS_VERSION "0.3.0"
#define WIN95OS_PHASE   "Phase 9: Browser mit JavaScript, Video, Bluetooth"

#endif /* VERSION_H */
