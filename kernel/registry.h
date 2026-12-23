/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef REGISTRY_H
#define REGISTRY_H

#include <stdint.h>

/*
 * Win95OS - Registrierung (Registry)
 *
 * Zwei Wurzeln:
 *   HKEY_LOCAL_MACHINE (HKLM)  - gilt fuer das ganze System, Datei C:\WIN95OS\REGISTRY.DAT.
 *                                Schreiben darf nur ein Administrator (ohne Anmeldung: jeder).
 *   HKEY_CURRENT_USER  (HKCU)  - je Konto eine eigene Struktur, Datei C:\BENUTZER\<NAME>\REGISTRY.DAT.
 *                                (Ohne Anmeldung: C:\WIN95OS\REGGAST.DAT.)
 * Namen von Schluesseln und Werten unterscheiden nicht zwischen Gross- und Kleinschreibung (wie bei Windows),
 * die Schreibweise bleibt erhalten. Pfade mit Backslash: "HKLM\\SOFTWARE\\Firma\\Programm".
 *
 * Gespiegelte Systemeinstellungen: Unterhalb von
 *     HKLM\SOFTWARE\Win95OS\Einstellungen\<Bereich>     und
 *     HKCU\Software\Win95OS\Einstellungen\<Bereich>
 * erscheinen die vorhandenen Einstellungsdateien (SCHLUESSEL=WERT, siehe config.h) als Schluessel; jede Zeile ist ein
 * Wert (Zeichenfolge, oder DWORD bei einer Dezimalzahl). Lesen und Schreiben gehen direkt auf die Datei. Die Programme
 * lesen ihre Einstellungen meist beim Start - eine Aenderung wirkt dann erst beim naechsten Start bzw. Oeffnen des
 * jeweiligen Programms. Dateien mit Zugangsdaten (WLAN, Bluetooth-Kopplungen, SYSTEM.DAT) werden NICHT gespiegelt.
 */

#define REG_NONE       0
#define REG_SZ         1
#define REG_EXPAND_SZ  2
#define REG_BINARY     3
#define REG_DWORD      4
#define REG_MULTI_SZ   7
#define REG_QWORD      11

#define REG_OK               0
#define REG_E_NICHT_GEFUNDEN (-1)
#define REG_E_ZUGRIFF        (-2)   /* kein Recht (Standardkonto auf HKLM, eingeschraenktes Programm) */
#define REG_E_UNGUELTIG      (-3)   /* Pfad/Name/Typ nicht zulaessig */
#define REG_E_VOLL           (-4)   /* Grenze erreicht (Schluessel, Werte, Datengroesse) */
#define REG_E_VORHANDEN      (-5)
#define REG_E_GESCHUETZT     (-6)   /* Wurzel, Systemschluessel oder gespiegelte Datei: so nicht aenderbar */
#define REG_E_KLEIN          (-7)   /* Puffer zu klein; len_aus = noetige Groesse */
#define REG_E_SPEICHERN      (-8)   /* Aenderung ist im Speicher, aber die Datei liess sich nicht schreiben */
#define REG_E_NICHT_LEER     (-9)   /* Schluessel hat Unterschluessel (ohne Flag "rekursiv") */

#define REG_MAX_PFAD        512
#define REG_MAX_NAME        255
#define REG_MAX_TIEFE       24
#define REG_MAX_DATEN       65536u
#define REG_MAX_SCHLUESSEL  16384
#define REG_MAX_WERTE       2048     /* je Schluessel */

/* Operationen des Syscalls SYS_REG (syscall.h) */
#define REG_OP_KEY_ERSTELLEN   1
#define REG_OP_KEY_LOESCHEN    2   /* flags & 1 = samt Unterschluesseln */
#define REG_OP_KEY_UMBENENNEN  3   /* name = neuer Name */
#define REG_OP_KEY_INFO        4   /* liefert anz1 = Unterschluessel, anz2 = Werte; REG_E_NICHT_GEFUNDEN, wenn es ihn nicht gibt */
#define REG_OP_KEY_ENUM        5   /* index -> name_aus */
#define REG_OP_WERT_ENUM       6   /* index -> name_aus, typ, daten/len_aus */
#define REG_OP_WERT_LESEN      7   /* name -> typ, daten, len_aus */
#define REG_OP_WERT_SETZEN     8   /* name, typ, daten, daten_len */
#define REG_OP_WERT_LOESCHEN   9
#define REG_OP_WERT_UMBENENNEN 10  /* name -> name2 */
#define REG_OP_STAPEL          11  /* flags 1 = Stapel beginnen (Datei erst am Ende schreiben), 0 = beenden und speichern */
#define REG_OP_KEY_VIRTUELL    12  /* liefert anz1 = 1, wenn der Schluessel eine gespiegelte Einstellungsdatei ist */

/* Parameterblock, vom Programm ausgefuellt (Zeiger zeigen in den Adressraum des Programms) */
struct reg_aufruf {
    const char* pfad;
    const char* name;
    const char* name2;
    char*       name_aus;
    uint32_t    name_aus_max;
    void*       daten;
    uint32_t    daten_len;       /* Ein: Datengroesse bzw. Puffergroesse */
    uint32_t    typ;             /* Ein: Typ beim Setzen; Aus: Typ beim Lesen */
    uint32_t    index;
    uint32_t    len_aus;         /* Aus: tatsaechliche (bzw. noetige) Datenlaenge */
    uint32_t    flags;
    uint32_t    anz1, anz2;      /* Aus */
};

/* Kernelschnittstelle (auch fuer Kernel-Code) */
int reg_key_erstellen(const char* pfad);
int reg_key_loeschen(const char* pfad, int rekursiv);
int reg_key_umbenennen(const char* pfad, const char* neuer_name);
int reg_key_info(const char* pfad, uint32_t* anz_keys, uint32_t* anz_werte);
int reg_key_enum(const char* pfad, uint32_t index, char* name, uint32_t max);
int reg_wert_enum(const char* pfad, uint32_t index, char* name, uint32_t name_max, uint32_t* typ, void* daten, uint32_t daten_max, uint32_t* laenge);
int reg_wert_lesen(const char* pfad, const char* name, uint32_t* typ, void* daten, uint32_t daten_max, uint32_t* laenge);
int reg_wert_setzen(const char* pfad, const char* name, uint32_t typ, const void* daten, uint32_t laenge);
int reg_wert_loeschen(const char* pfad, const char* name);
int reg_wert_umbenennen(const char* pfad, const char* alt, const char* neu);
void reg_stapel(int an);
int reg_key_ist_virtuell(const char* pfad);

/* Syscall SYS_REG: op, Zeiger auf struct reg_aufruf. Rueckgabe REG_OK oder REG_E_*. */
int64_t registry_syscall(int task_id, uint64_t op, uint64_t aufruf);

#endif /* REGISTRY_H */
