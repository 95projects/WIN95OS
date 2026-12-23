/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef CSSANIM_H
#define CSSANIM_H
#include <stdint.h>
#include "html.h"

/*
 * Uebergaenge (transition) und Animationen (@keyframes / animation) sowie die Grundlage fuer element.animate().
 * Werte werden in n->stil ueberlagert (Ausgangswert = Ergebnis der Kaskade). Aenderungen, die nur das Zeichnen betreffen (Deckkraft, Farben,
 * Transformationen, Filter, Rundung, Schatten), brauchen kein neues Layout; Aenderungen von Massen/Abstaenden/Schriftgroesse schon.
 */

/* Nach jeder Kaskade eines Elements (layout.c): Uebergaenge starten, Animationen abgleichen, laufende Werte ueberlagern. */
void anim_nach_stil(struct dom_node* n);
/* Zeitschritt (Hauptschleife): ms = Zeit in Millisekunden. Rueckgabe: 1 = neu zeichnen, 2 = neues Layout noetig (Bits), 16 = ganz neu zeichnen
 * (sonst sind die geaenderten Bereiche schon ueber render_ungueltig_bereich gemeldet: nur dort neu zeichnen). */
int  anim_tick(unsigned long long ms);
int  anim_hat_ereignis(void);
int  anim_laeuft(void);                    /* 1, wenn Animationen/Uebergaenge aktiv sind (Hauptschleife soll oft laufen) */
void anim_knoten_frei(struct dom_node* n); /* Element wird freigegeben */
void anim_alle_frei(void);

/* Ereignisse (transitionrun/start/end/cancel, animationstart/iteration/end/cancel) fuer Skripte; Rueckgabe 1 = Ereignis da */
int  anim_ereignis_holen(struct dom_node** n, char* typ, int tmax, char* name, int nmax, int* elapsed_ms);

/* Web Animations: Animation ueber Schluesselbilder-Text (JSON-aehnlich aufbereitet vom Skript): Liste "offset|eigenschaft:wert;..." je Zeile */
int  anim_wa_starten(struct dom_node* n, const char* stufen, int dauer_ms, int verzoegerung_ms, int iterationen1000, int richtung, int fuellung, const char* timing, int* id_out);
void anim_wa_steuern(int id, int op, int wert);   /* op: 0 pause, 1 play, 2 cancel, 3 finish, 4 Zeit setzen (ms) */
int  anim_wa_zustand(int id, int* zeit_ms);       /* 0 laeuft, 1 pausiert, 2 fertig, 3 abgebrochen/ungueltig */
#endif
