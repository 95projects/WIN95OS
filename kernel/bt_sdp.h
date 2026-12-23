/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef BT_SDP_H
#define BT_SDP_H

#include "bt.h"

/*
 * SDP-Client: ein Dienst-/Attributsuchlauf auf einmal (ServiceSearchAttributeRequest, inkl. Fortsetzung).
 * Ergebnis: die Attributlisten als rohe Datenelemente (Folge von Folgen aus Attribut-ID/Wert-Paaren).
 */
typedef void (*bt_sdp_fertig)(int ok, const uint8_t* daten, uint16_t laenge, void* benutzer);

/* uuid16: gesuchte Dienstklasse (z.B. 0x1124 HID, 0x110B A2DP-Senke). 0 bei Busy/Fehler. */
int bt_sdp_suchen(uint16_t handle, uint16_t uuid16, bt_sdp_fertig cb, void* benutzer);
int bt_sdp_beschaeftigt(void);

/* Datenelement-Helfer. Ein Element: Kopf (Typ/Groessenindex) + Inhalt. */
enum { SDP_NIL = 0, SDP_UINT = 1, SDP_SINT = 2, SDP_UUID = 3, SDP_TEXT = 4, SDP_BOOL = 5, SDP_SEQ = 6, SDP_ALT = 7, SDP_URL = 8 };
/* Element bei p lesen: Typ, Inhaltszeiger/-laenge, Gesamtgroesse (Kopf+Inhalt). 0 = ungueltig/abgeschnitten. */
int  sdp_element(const uint8_t* p, uint32_t n, int* typ, const uint8_t** inhalt, uint32_t* ilen);
uint32_t sdp_uint(const uint8_t* inhalt, uint32_t ilen);
/* In einem Datensatz (Folge aus Attribut-ID/Wert) Attribut id suchen; liefert Zeiger auf das Wert-ELEMENT. */
const uint8_t* sdp_attr(const uint8_t* satz, uint32_t n, uint16_t id, uint32_t* wert_n);
/* Ersten Datensatz der Attributlisten (Folge von Folgen) lesen; liefert Inhalt des ersten Satzes. */
const uint8_t* sdp_erster_satz(const uint8_t* listen, uint32_t n, uint32_t* satz_n);
/* Folge durchlaufen: Element k (0-basiert) einer Folge, deren Inhalt (folge, n) ist. */
const uint8_t* sdp_folge_element(const uint8_t* folge, uint32_t n, int k, uint32_t* elem_n);

#endif
