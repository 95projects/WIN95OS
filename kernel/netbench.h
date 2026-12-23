/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef NETBENCH_H
#define NETBENCH_H
/* Shell-Befehl "netbench": misst (1) die Kryptoleistung der CPU (SHA-256, AES-128-GCM, ChaCha20-Poly1305, ECDH P-256) -- das bestimmt, wie schnell
 * HTTPS-Seiten bei ausreichender Netzgeschwindigkeit ankommen koennen -- und (2) optional den reinen TCP-Durchsatz zu einem Server
 * ("netbench <ip> <port> [pfad]", HTTP-GET, 6 s lang gelesen). Beides trennt "Netzwerkkarte/TCP" von "Verschluesselung/CPU". */
void netbench_ausfuehren(const char* arg, void (*ausgabe)(const char*));
#endif
