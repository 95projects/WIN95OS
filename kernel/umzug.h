/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Sicherer Umzug von Dateien und Ordnern an einen neuen Ort. */
#ifndef UMZUG_H
#define UMZUG_H

/* Bringt "alt" (Datei oder Ordner) nach "neu". "alt" wird erst geloescht, nachdem die Kopie am neuen Platz
 * zurueckgelesen wurde und gleich ist. Scheitert etwas, bleibt "alt" liegen, Zugriffe auf "neu" gehen bis zum
 * naechsten Start auf "alt" (vfs_umleitung_setzen), und dann wird neu versucht. Uebersteht Stromausfall:
 * "<neu>.UMZ" = Kopie laeuft (neu gilt nicht), "<neu>.OK" = Kopie geprueft (nur noch alt wegraeumen).
 * alt_behalten: alt bleibt auch nach Erfolg liegen.
 * Rueckgabe: 1 umgezogen, 0 nichts zu tun, -1 fehlgeschlagen. */
int umzug_eintrag(const char* neu, const char* alt, int alt_behalten);

#endif
