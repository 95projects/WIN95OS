/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef HDA_H
#define HDA_H

/*
 * Win95OS — Intel-HDA-Audiotreiber (Phase 10a, PHASE10_PLAN.md
 * Abschnitt 1-2: "Entscheidung: direkt Intel HDA" — der eigentlich
 * geplante Weg fuer echte, aktuelle Hardware wie Quadrats ASRock
 * B850 Pro-A (Realtek-Codec).
 *
 * Pragmatischer Pfadfindungs-Ansatz wie im Plan empfohlen: der ERSTE
 * gefundene Pfad von einem Audio-Output-Widget (DAC) zu einem Pin
 * Complex mit Vorgabegeraet "Line Out" oder "Headphone" wird benutzt
 * (max. 4 Zwischenschritte ueber Mixer/Selector-Widgets). Deckt die
 * ueberwiegende Mehrheit realer Codec-Graphen ab, ist aber KEIN
 * vollstaendiger Pfad-Loeser — siehe hda.c fuer die genaue Grenze.
 *
 * Haertung fuer echte, moderne Hardware (2026-09-26, in einem Rutsch
 * zusammen mit dem grossen SMP/APIC-Bughunt umgesetzt):
 *  - Der gesamte gefundene Pfad (Pin -> ... -> DAC) wird jetzt gemerkt,
 *    nicht mehr nur die DAC-NID. hda_lautstaerke_setzen() entstummt/
 *    stellt Lautstaerke an JEDEM Widget entlang des Pfades mit einem
 *    echten Verstaerker (Out- oder In-Amp laut Widget-Caps), nicht nur
 *    am DAC — auf Codecs, wo der eigentliche Verstaerker am Pin oder
 *    an einem Mixer sitzt statt am DAC, war das vorher stumm.
 *  - Ein Selector-Widget im Pfad wird jetzt explizit per
 *    SET_CONNECTION_SELECT auf den Verbindungsindex 0 gestellt — genau
 *    den Index, den die Pfadsuche gelesen hat. Vorher blieb er auf
 *    seiner Werkseinstellung stehen, was auf manchen Boards zufaellig
 *    passte und auf anderen nicht.
 *  - Beim Codec-Erkennen werden jetzt ALLE in STATESTS gemeldeten
 *    Codec-Adressen der Reihe nach versucht (Widget-Graph aufbauen,
 *    Pin/DAC-Pfad suchen), nicht mehr nur die erste. Der erste Codec
 *    mit einem brauchbaren Line-Out/Headphone-Pfad gewinnt — deckt
 *    Boards mit einem zusaetzlichen, rein digitalen HDMI-Codec ab, der
 *    sonst als "der" Codec haengengeblieben waere.
 *  - hda_stream_konfigurieren() akzeptiert jetzt mehrere Abtastraten
 *    (8/11.025/16/22.05/32/44.1/48/88.2/96/176.4/192 kHz) und
 *    Bittiefen (8/16/20/24/32 Bit), jeweils geprueft gegen die vom
 *    Codec tatsaechlich gemeldeten PCM-Faehigkeiten (Parameter 0x0A) —
 *    vorher war die Bittiefe fest verdrahtet auf 16 Bit und wurden nur
 *    44.1/48 kHz akzeptiert. Der Rest der Audio-/WAV-Pipeline liefert
 *    Stand jetzt weiterhin nur 16-Bit-PCM an — mehr Bittiefe hilft
 *    also erst, sobald eine Quelle sie tatsaechlich erzeugt.
 *  - hda_tick(), periodisch aus der Hauptschleife aufgerufen (siehe
 *    kernel.c, gleiches Muster wie touchpad_tick()): liest den
 *    Anschlussstatus (Port Connectivity / Presence Detect) des
 *    gewaehlten Pins alle paar Sekunden neu — falls das Kopfhoerer-
 *    /Line-Out-Kabel gezogen wurde und ein anderer passender Pin jetzt
 *    Anschluss meldet, wird auf diesen umgeschaltet. Das ist BEWUSST
 *    ein einfaches periodisches Nachpruefen, keine echte Unsolicited-
 *    Response-Behandlung (dafuer waere Interrupt-Betrieb noetig, siehe
 *    unten) — auf echter Hardware kann das Umschalten deshalb bis zu
 *    hda_tick()'s Intervall dauern, statt sofort zu passieren.
 *
 * Ehrlich weiterhin offen (siehe auch PHASE10_PLAN.md Abschnitt 16):
 *  - Kein Mikrofon-/Eingangspfad
 *  - CORB/RIRB werden synchron benutzt (ein Kommando gleichzeitig,
 *    kein Pipelining) — einfacher, aber langsamer als noetig; bei
 *    Codec-Erkennung (einmalig beim Boot) unerheblich
 *  - Kein Interrupt-Betrieb, Wiedergabe wird per Polling (CIV-
 *    aequivalent: LPIB/Ringpuffer-Fuellstand) nachgefuellt, wie bei
 *    ac97.c. Echter Interrupt-Betrieb (und damit auch echte
 *    Unsolicited-Response-Behandlung fuer Jack-Sense statt des
 *    periodischen Nachpruefens oben) braucht eine generische PCI-IRQ-
 *    Infrastruktur (ACPI-$PRT/MADT-Interrupt-Routing + IRQ-Anmeldung),
 *    die es im Kernel fuer KEIN PCI-Geraet gibt (idt.c kennt nur die
 *    vier festen ISA-IRQs 0/1/3(4)/12) — bewusst als eigenes, groesseres
 *    Projekt zurueckgestellt, nicht Teil dieser Haertungsrunde.
 *  - Nie gegen echte HDA-Hardware getestet, nur gegen QEMUs
 *    "-device intel-hda -device hda-duplex" (dessen Emulation laut
 *    Plan selbst als "lueckenhaft" bekannt ist)
 */

int hda_init(void);

/* Periodisch aus der Hauptschleife aufrufen (siehe kernel.c) — siehe
 * oben, "Jack-Sense" -Abschnitt. Wirkungslos ohne erkannte/laufende
 * HDA-Hardware. */
void hda_tick(void);

/* Vor power_off()/power_reboot() aufrufen: Stream anhalten, weitere
 * Wiedergabe sperren. Nie blockierend. */
void hda_abschalten(void);

/* Letzte Stoerungsmeldung (Stream haengt) in drei Anzeigezeilen, n=0..2;
 * leer, solange nichts passiert ist. Fuer die Anzeige im Klaenge-Dialog. */
const char* hda_diagnose_zeile(int n);
const char* hda_versuch_zeile(int n);   /* Protokoll der Controller-Versuche (0..5) */
const char* hda_info_zeile(int n);   /* immer verfuegbare Kurzinfo: Controller/Codec/Pin/DAC */

/* Ruhezustand (S3) */
void hda_s3_ruhen(void);
void hda_s3_wecken(void);

#endif /* HDA_H */
