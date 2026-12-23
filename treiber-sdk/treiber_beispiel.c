/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * Win95OS — Beispieltreiber (Phase 8.6, C:\TREIBER)
 *
 * "Virtuelle Kreismaus" — rein zu Demonstrationszwecken, keine echte
 * Hardware. Bewegt den Mauszeiger in einer kleinen, kontinuierlichen
 * Kreisbahn. Zeigt alles, was ein echter Klasse-1-Treiber
 * (Eingabegeraet) braucht:
 *   - init() mit der vorgeschriebenen Signatur
 *   - eigene, echte globale Variablen UND eine Funktionszeiger-
 *     Tabelle als statischer Initialisierer (uebt die Relocation-
 *     Verarbeitung wirklich — siehe Kommentar bei funktions_tabelle
 *     unten fuer den genauen Grund, warum ausgerechnet DAS eine
 *     echte Relocation braucht und ein einfacher Funktionszeiger
 *     nicht)
 *   - poll_oder_irq(), das ueber init()s out_poll zurueckgemeldet wird
 *
 * Bauen (siehe treiber_paketieren.c fuer den zweiten Schritt):
 *   gcc -fpic -shared -nostdlib -ffreestanding -fno-stack-protector \
 *       -mno-red-zone -o treiber_beispiel.so treiber_beispiel.c
 *   ./treiber_paketieren treiber_beispiel.so KREISMAUS.W95D
 */

#include "w95treiber.h"

/* Echte globale Variablen — nicht auf dem Stack. */
static const struct w95treiber_eingabe_funktionen* kernel = 0;
static uint32_t winkel = 0;
static uint32_t tick_zaehler = 0;

/* Eine winzige, selbst geschriebene Sinustabelle (16 Schritte,
 * skaliert auf -3..+3) — kein libm verfuegbar (nostdlib), und fuer
 * eine sichtbare Kreisbewegung reichen 16 Stufen locker. */
static const int8_t sinus_tabelle[16] = {
     0,  1,  2,  3,  3,  3,  2,  1,
     0, -1, -2, -3, -3, -3, -2, -1
};

static void kreismaus_poll(void) {
    tick_zaehler++;
    if (tick_zaehler < 4) return;   /* nicht bei jedem Hauptschleifen-
                                     * Durchlauf bewegen — sonst waere
                                     * der Kreis viel zu schnell */
    tick_zaehler = 0;

    int dx = sinus_tabelle[winkel % 16];
    int dy = sinus_tabelle[(winkel + 4) % 16];   /* 90 Grad versetzt = Kreis statt Linie */
    winkel++;

    if (kernel && kernel->mouse_inject) {
        kernel->mouse_inject(dx, dy, 0);
    }
}

/* Eine Funktionszeiger-Tabelle als STATISCHER Initialisierer — genau
 * DAS braucht eine echte Relocation (R_X86_64_RELATIVE): der Linker
 * kann die endgueltige Ladeadresse von kreismaus_poll() beim Bauen
 * noch nicht kennen (der Treiber koennte spaeter irgendwo anders im
 * Kernel-Heap landen), legt aber trotzdem einen KONSTANTEN
 * Adresswert in dieser Datenstruktur ab — der muss beim Laden
 * nachtraeglich korrigiert werden. Ein einfacher Funktionszeiger als
 * lokale Variable oder eine reine Laufzeit-Zuweisung ("*out_poll =
 * f;") braucht das NICHT (loest der Compiler ueber RIP-relative
 * Adressierung direkt im Code, keine Relocation noetig) — nur genau
 * dieser Fall (eine Adresse als KONSTANTE in einer Datenstruktur)
 * zeigt die Relocation-Verarbeitung wirklich in Aktion. */
static void (*funktions_tabelle[1])(void) = {
    kreismaus_poll
};

static void kreismaus_poll_ueber_tabelle(void) {
    funktions_tabelle[0]();
}

int kreismaus_init(const struct w95treiber_eingabe_funktionen* kernel_funktionen,
                   w95treiber_poll_fn* out_poll) {
    kernel = kernel_funktionen;
    winkel = 0;
    tick_zaehler = 0;

    if (out_poll) *out_poll = kreismaus_poll_ueber_tabelle;
    return 0;   /* "Geraet" (rein virtuell) immer gefunden */
}
