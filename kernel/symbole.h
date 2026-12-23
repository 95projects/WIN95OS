/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef SYMBOLE_H
#define SYMBOLE_H

#include <stdint.h>

/*
 * Gemeinsamer Symbol-Baustein (Dez 2026).
 *
 * Desktop, Schnellstart, Startmenue und Explorer zeichnen ihre Symbole
 * hier - vorher hatte jede Stelle ihre eigenen. Die aelteren Symbole
 * (fb_fill_rect & Co., aus desktop.c und schnellstart.c hierher
 * umgezogen) sehen unveraendert aus; die neuen sind Pixel-Tabellen
 * (siehe symbole.c) mit EINER Zeichenfunktion.
 *
 * Groessen: 16 oder 32 Pixel. Hat ein Symbol die gewuenschte Groesse
 * nicht, wird eine Tabelle verdoppelt (16 -> 32, ohne Glaettung) bzw. ein
 * kleines fb-Symbol mittig gesetzt.
 */

enum symbol_id {
    SYM_KEINS = 0,
    /* umgezogene Symbole (Aussehen wie vorher) */
    SYM_ARBEITSPLATZ, SYM_ORDNER, SYM_PAPIERKORB, SYM_CMD, SYM_PROGRAMM, SYM_DESKTOP, SYM_BROWSER, SYM_DOKUMENT,
    /* Dateitypen und Laufwerke */
    SYM_TEXT, SYM_EINSTELLUNG, SYM_BILD, SYM_AUDIO, SYM_VIDEO, SYM_PDF, SYM_HTML, SYM_ARCHIV, SYM_BATCH,
    SYM_SCHRIFT, SYM_ELF, SYM_FESTPLATTE, SYM_USB, SYM_NETZLW,
    /* eingebaute Programme */
    SYM_EDITOR, SYM_RECHNER, SYM_PAINT, SYM_ADRESSBUCH, SYM_KALENDER, SYM_WORDPAD, SYM_MEDIEN,
    SYM_TASKMGR, SYM_GERAETE, SYM_SYSPRUEF, SYM_UPDATE, SYM_SICHERUNG, SYM_RESMON, SYM_SCANDISK, SYM_DEFRAG,
    /* Systemsteuerung (aus programme.c umgezogen, 32x32) */
    SYM_SICHERHEIT, SYM_SCHILD, SYM_BENUTZER, SYM_ANZEIGE, SYM_SYSTEM, SYM_SOFTWARE, SYM_MAUS, SYM_FINGERABDRUCK, SYM_USB_EINST, SYM_BLUETOOTH, SYM_FREIGABE, SYM_WLAN, SYM_WIEDERHERST, SYM_PLATTENVERW, SYM_TASTATUR, SYM_UHR, SYM_INFO, SYM_NETZWERK, SYM_AKKU, SYM_ENERGIE, SYM_DRUCKER, SYM_TOENE, SYM_SPRACHE,
    /* Startmenue-Hauptmenue */
    SYM_PROGRAMME, SYM_DOKUMENTE, SYM_SYSTEMSTEUERUNG, SYM_SUCHEN, SYM_HILFE, SYM_AUSFUEHREN,
    SYM_BILDSCHIRMFOTO, SYM_BEENDEN,
    SYM_TERMINAL, SYM_ZEICHENTABELLE,   /* Dez 2026 */
    SYM_MOBILFUNK,                      /* Dez 2026: Mobilfunk (Systemsteuerung, Desktop-Verknuepfung) */
    SYM_TELEFON, SYM_SMS,               /* Dez 2026: Programm Telefon, .SMS-Dateien */
    SYM_RETROWATCH,                     /* Dez 2026: Programm Uhr (Retro Watch) */
    SYM_ANZAHL
};

/* Symbol id in groesse (16 oder 32) mit der linken oberen Ecke bei x,y zeichnen. */
void symbol_zeichnen(int id, int groesse, int32_t x, int32_t y);

/* Symbol eines eingebauten Programms nach seinem (deutschen) Namen, z.B. "Rechner"; SYM_KEINS, wenn unbekannt. */
int symbol_fuer_eingebaut(const char* name);

/* Symbol fuer ein Programm: eingebautes Programm (Name) -> eigenes Symbol; .EXE/Paketprogramm (Pfad) -> Symbol aus
 * der Datei (pe_icon); sonst ein allgemeines Fenster, dessen Titelleistenfarbe sich aus farbname (oder, wenn 0, aus
 * prog) ergibt - wie bisher im Schnellstart. */
void symbol_programm_zeichnen(const char* prog, const char* farbname, int groesse, int32_t x, int32_t y);

/* Titelleistenfarbe des allgemeinen Programmsymbols (aus dem Schnellstart uebernommen). */
uint32_t symbol_farbe_fuer(const char* name);

#endif /* SYMBOLE_H */
