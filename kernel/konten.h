/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef KONTEN_H
#define KONTEN_H

#include <stdint.h>

/*
 * Benutzerkonten und SYSTEM.DAT (Phase 6, Schritt 6)
 *
 * Siehe PHASE6_PLAN-3.md Abschnitt 2 (Kontoarten) und Abschnitt 5
 * (Kennwoerter). Ehrliche Einordnung direkt aus dem Plan uebernommen:
 * FNV-1a mit Salt schuetzt gegen versehentliches Mitlesen, nicht
 * gegen einen Angreifer mit Plattenzugriff. Wer physischen Zugriff
 * hat, kann SYSTEM.DAT ersetzen. Echte Sicherheit braeuchte
 * Verschluesselung des Datentraegers — eigene Phase, nicht hier.
 */

#define KONTEN_MAX       16
#define KONTEN_MAX_NAME  32
#define KONTEN_PBKDF2_RUNDEN 20000

#define SYSTEM_DAT_PFAD "C:\\WIN95OS\\SYSTEM\\SYSTEM.DAT"

enum kontoart {
    KONTOART_ADMINISTRATOR = 0,
    KONTOART_BENUTZER      = 1,
    KONTOART_GAST          = 2,
};

struct konto {
    char     name[KONTEN_MAX_NAME];
    enum kontoart art;
    uint64_t hash;          /* FNV-1a(Salt + Kennwort) */
    uint64_t salt;          /* pro Konto einmalig, siehe konten_zufallszahl() */
    int      hat_kennwort;  /* 0 = kein Kennwort (Ersteinrichtung "Ohne Anmeldung") */
    /* Version 2 (Oktober 2026): PBKDF2-HMAC-SHA256 mit 128-Bit-Salt statt FNV-1a.
     * version 0/1 = alter FNV-Hash (hash/salt), bleibt gueltig und wird beim naechsten
     * erfolgreichen Anmelden automatisch auf Version 2 umgestellt. */
    int      version;
    uint64_t salt2;
    uint8_t  hash2[32];
    char     hinweis[64];   /* optionaler Kennworthinweis (leer = keiner), wird im Anmeldefenster
                             * nach einem falschen Kennwort gezeigt */
};

struct systemdaten {
    int  anmeldung_erforderlich;
    char farbdarstellung[16];   /* "AUTO" / "BGRA" / "RGB" */
    char zeitzone[16];

    struct konto konten[KONTEN_MAX];
    int  konten_anzahl;
};

/* Laedt eine SYSTEM.DAT-artige Datei vom angegebenen Pfad.
 * Pfad-parametrisiert (statt fest auf SYSTEM_DAT_PFAD verdrahtet),
 * genau wie config_laden() — Aufrufer, die wirklich SYSTEM.DAT
 * meinen, uebergeben SYSTEM_DAT_PFAD explizit. Das haelt Tests von
 * der echten Datei fern: ein Test mit einem separaten Pfad legt nie
 * aus Versehen SYSTEM.DAT an, was spaeter die "Datei existiert noch
 * nicht -> Ersteinrichtung starten"-Erkennung (Schritt 7) verfaelschen
 * wuerde.
 *
 * Existiert die Datei noch nicht (erster Start), wird *sys auf
 * sinnvolle Vorgaben gesetzt (Anmeldung nicht erforderlich, keine
 * Konten) und -1 zurueckgegeben. */
int konten_laden(const char* pfad, struct systemdaten* sys);

/* Schreibt die Datei komplett. Legt C:\WIN95OS an, falls der Ordner
 * noch nicht existiert (nur relevant, wenn pfad dort drunter liegt).
 * Gibt 0 bei Erfolg zurueck. */
int konten_speichern(const char* pfad, const struct systemdaten* sys);

/* FNV-1a-64 Hash von Salt+Kennwort. Deterministisch: derselbe Salt
 * und dasselbe Kennwort ergeben immer denselben Hash — noetig, um
 * ein eingegebenes Kennwort spaeter gegen den gespeicherten Hash
 * pruefen zu koennen. */
uint64_t konten_hash_berechnen(uint64_t salt, const char* kennwort);

/* Zufallszahl fuer einen neuen Salt. Nutzt RDRAND wenn die CPU es
 * hat (siehe cpuid_hat_rdrand()), sonst einen Fallback aus RTC-
 * Uhrzeit und Timer-Ticks. Der Fallback ist kein kryptografischer
 * Zufall — fuer einen Salt, dessen einziger Zweck ist, dass zwei
 * gleiche Kennwoerter nicht denselben Hash ergeben, reicht das. */
uint64_t konten_zufallszahl(void);

/* Prueft ein eingegebenes Kennwort gegen ein Konto.
 * Gibt 1 zurueck bei Uebereinstimmung (oder wenn das Konto gar kein
 * Kennwort hat), sonst 0. */
int konten_kennwort_pruefen(const struct konto* k, const char* kennwort);

/* Konto per Name suchen. NULL wenn nicht vorhanden. */
struct konto* konten_finden(struct systemdaten* sys, const char* name);

/* Kennwort eines BESTEHENDEN Kontos aendern — neuer Salt, neuer
 * Hash. kennwort==NULL oder leer entfernt das Kennwort komplett
 * (hat_kennwort=0), genau wie bei der Ersteinrichtung "Kennwort
 * (optional)" leer lassen. */
void konten_kennwort_setzen(struct konto* k, const char* kennwort);

/* Neues Konto anlegen. kennwort darf NULL/leer sein (kein Kennwort).
 * Gibt 0 bei Erfolg zurueck, -1 wenn der Name schon existiert oder
 * kein Platz mehr ist (KONTEN_MAX). */
int konten_hinzufuegen(struct systemdaten* sys, const char* name,
                       enum kontoart art, const char* kennwort);

/* Textform der Kontoart, fuer Anzeige/Speichern. */
const char* konten_art_text(enum kontoart art);

/* Kontoart aus Textform. Unbekannter Text ergibt KONTOART_BENUTZER
 * (die am wenigsten weitreichende benannte Art — sicherer Fallback
 * als stillschweigend Administrator anzunehmen). */
enum kontoart konten_art_von_text(const char* text);

/* ═══════════════════════════════════════════
 * Sitzung — wer ist gerade angemeldet? (Phase 6, Schritt 9)
 *
 * Wird von Ersteinrichtung und Login gesetzt, sobald ein Konto
 * feststeht. Braucht z.B. profil.c, um beim Herunterfahren zu
 * wissen, wessen Profil gespeichert werden soll. Leerer String
 * heisst "niemand angemeldet" (Zustand vor Login/Ersteinrichtung).
 * ═══════════════════════════════════════════ */

/* Selbsttest von PBKDF2-HMAC-SHA256 gegen bekannte Referenzwerte. 1 = ok. */
int konten_pbkdf2_selbsttest(void);

/* Art des aktuell angemeldeten Kontos. Ohne Anmeldung / unbekanntes Konto: Administrator
 * (der "Ohne Anmeldung"-Modus kennt keine Rechtetrennung). Liest SYSTEM.DAT. */
enum kontoart konten_aktuelle_art(void);

/* Gueltiger Kontoname fuer Anlegen/Umbenennen? 1 = ja. Verboten sind leere Namen und
 * Zeichen, die in Ordnernamen nicht vorkommen duerfen (\ / : * ? " < > |). */
int konten_name_gueltig(const char* name);

void        konten_anmelden(const char* name);
const char* konten_aktueller_benutzer(void);

#endif /* KONTEN_H */
