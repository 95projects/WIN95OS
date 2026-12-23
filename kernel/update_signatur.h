/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef UPDATE_SIGNATUR_H
#define UPDATE_SIGNATUR_H

#include <stdint.h>
#include "manifest.h"

/*
 * Win95OS — signierte Updates (Nov 2026)
 *
 * Neben UPDATE.DAT liegt in der Update-Quelle eine Textdatei UPDATE.SIG
 * (erzeugt von tools/erstelle_update.py):
 *
 *     WIN95OS-UPDATE-SIGNATUR 1
 *     DAT <SHA-256 von UPDATE.DAT, 64 Hex>
 *     D <SHA-256, 64 Hex> <Groesse> <Pfad wie im Manifest>
 *     ...
 *     ENDE
 *     SIG <Signatur in Hex>
 *
 * Signiert ist alles bis einschliesslich der Zeile "ENDE" (SHA-256,
 * RSA PKCS#1 v1.5 - "openssl dgst -sha256 -sign"), mit demselben
 * Schluessel, der auch BOOTX64.EFI fuer Secure Boot signiert
 * (~/.win95os-signatur/win95os_signing.key). Das Zertifikat dazu baut
 * das Makefile beim Uebersetzen in den Kernel ein
 * (kernel/update_schluessel.inc); ohne Schluessel beim Bauen ist keins
 * eingebaut, dann laesst sich keine Signatur pruefen.
 *
 * Was es schuetzt: Wer nur den Update-Server (oder den Weg dorthin)
 * kontrolliert, kann keine veraenderten Dateien mehr unbemerkt
 * ausliefern. Die Versionsnummern stehen in UPDATE.DAT und sind ueber
 * die DAT-Zeile mit signiert.
 *
 * "Der Nutzer hat das letzte Wort": ein Update ohne gueltige Signatur
 * wird nicht gesperrt, sondern vor dem Einspielen mit einer Warnung
 * benannt (Warnstufe Kernel). Stimmt bei einem signierten Update eine
 * einzelne Datei nicht mit ihrer signierten SHA-256 ueberein, wird
 * diese Datei nicht eingespielt (das ist ein Uebertragungs- oder
 * Faelschungsfehler, kein Fall fuer eine Rueckfrage).
 */

enum update_sig_zustand {
    USIG_OK = 0,
    USIG_KEIN_SCHLUESSEL,   /* dieser Kernel wurde ohne Signierzertifikat gebaut */
    USIG_FEHLT,             /* keine UPDATE.SIG in der Quelle */
    USIG_FORMAT,            /* UPDATE.SIG unlesbar */
    USIG_FALSCH,            /* Signatur passt nicht zum eingebauten Schluessel */
    USIG_MANIFEST_ANDERS,   /* UPDATE.DAT gehoert nicht zu dieser Signatur */
};

#define UPDATE_SIG_PFAD_DATEI "UPDATE.SIG"
#define UPDATE_SIG_MAX_GROESSE (160u * 1024u)

struct update_sig_eintrag {
    char     pfad[MANIFEST_PFAD_LAENGE];
    uint32_t groesse;
    uint8_t  sha256[32];
};

struct update_signatur {
    enum update_sig_zustand zustand;
    int anzahl;
    struct update_sig_eintrag eintraege[MANIFEST_MAX_EINTRAEGE];
};

/* text/len = Inhalt von UPDATE.SIG (text darf 0 sein = fehlt).
 * m = das schon geladene Update-Manifest. */
void update_signatur_pruefen(const char* text, uint32_t len, const struct manifest* m,
                             struct update_signatur* out);

/* Wie update_signatur_pruefen(), aber gegen einen frei gewaehlten oeffentlichen Schluessel (PEM: "BEGIN PUBLIC KEY" oder ein
 * Zertifikat) statt gegen den eingebauten - fuer Paketquellen mit eigenem Schluessel (95get, Weg 3). Ohne lesbaren Schluessel:
 * USIG_KEIN_SCHLUESSEL. */
void update_signatur_pruefen_schluessel(const char* text, uint32_t len, const struct manifest* m,
                                        struct update_signatur* out, const char* pem, uint32_t pem_len);
/* 0 = PEM ist ein brauchbarer RSA-Schluessel; fp = Fingerabdruck "AB:CD:..." (mind. 24 Zeichen), darf 0 sein */
int update_schluessel_pem_pruefen(const char* pem, uint32_t len, char* fp, int max);

/* Signierte SHA-256 fuer einen Manifest-Pfad, 0 wenn nicht enthalten. */
const struct update_sig_eintrag* update_signatur_eintrag(const struct update_signatur* s, const char* pfad);

/* Kurzer Text fuer die Anzeige (z.B. "Signatur geprueft"). */
const char* update_signatur_text(enum update_sig_zustand z);

/* 1 = ein Pruefschluessel ist eingebaut. fp = erste 8 Byte der SHA-256
 * des Zertifikats als "AB:CD:..." (mind. 24 Zeichen Platz). */
int update_schluessel_fingerabdruck(char* fp, int max);
const char* update_schluessel_name(void);   /* CN des eingebauten Zertifikats, "" ohne */

/* SHA-256 einer Datei, in 1-MB-Stuecken. 0 = ok. */
int update_datei_sha256(const char* pfad, uint8_t out[32], uint32_t* groesse_out);

#endif
