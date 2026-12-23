/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef W95TREIBER_H
#define W95TREIBER_H

#include <stdint.h>

/*
 * Win95OS — Eigene Treiber (Phase 8.6, C:\TREIBER)
 *
 * Dieser Header ist das oeffentliche ABI: sowohl der Kernel-Lader
 * (treiber_laden.c) als auch ein von aussen geschriebener Treiber
 * binden ihn ein. Siehe PHASE8_6_PLAN.md fuer die volle Begruendung —
 * hier nur die Kurzfassung der wichtigsten Punkte:
 *
 * - Ring 0, kein Speicherschutz zwischen Treiber und Kernel (bewusst,
 *   wie bei einem Linux-Kernelmodul). Ein strukturell gueltiger, aber
 *   fehlerhafter Treiber kann den Kernel trotzdem zum Absturz
 *   bringen.
 * - Laden findet nur statt, wenn der Nutzer es fuer GENAU diesen
 *   einen Boot-Vorgang explizit erlaubt hat (Systemsteuerung,
 *   Schalter "Eigene Treiber beim Start laden" — steht nach jedem
 *   Neustart wieder auf "aus").
 * - Aktuell: einfache, selbst definierte Relocation-Tabelle statt
 *   eines vollen ELF-Section-Parsers (siehe struct
 *   w95treiber_reloc_eintrag unten) — deckt genau den Fall ab, den
 *   ein in sich geschlossener Treiber (ruft nur ueber die explizit
 *   mitgegebene Kernel-Funktionstabelle zurueck, bindet nie direkt
 *   gegen beliebige Kernel-Symbole) tatsaechlich braucht: eigene
 *   globale Variablen und Selbstreferenzen (z.B. ein Funktionszeiger
 *   auf eine eigene Funktion, in einer eigenen Datenstruktur
 *   abgelegt) funktionieren damit. Was NICHT unterstuetzt wird:
 *   Referenzen auf externe, vom Treiber selbst nicht mitgebrachte
 *   Symbole (kein Symbol-Aufloesungsmechanismus) — dafuer gibt es ja
 *   die Kernel-Funktionstabelle.
 */

#define W95TREIBER_MAGIC "W95TRB1"   /* 7 Zeichen + Nullterminierung = 8 Byte */
#define W95TREIBER_ABI_VERSION 1u

/* Geraeteklassen — siehe PHASE8_6_PLAN.md Abschnitt 5.
 * Absichtlich eine feste, bekannte Liste statt einer rohen
 * Funktionstabelle "mach was du willst" — kleinere Angriffsflaeche,
 * und ein Treiber bleibt naeher an dem, was die eingebauten Treiber
 * ohnehin schon tun. */
#define TREIBERKLASSE_EINGABE 1u   /* Klasse 1 — siehe unten */
#define TREIBERKLASSE_BLOCK   2u   /* Klasse 2 — siehe unten */
#define TREIBERKLASSE_MINIC   3u   /* Klasse 3 — in MiniC geschriebener Treiber (Bytecode, Ganzzahl-VM
                                    * im Kernel, siehe mcdrv.h). Nach dem 80-Byte-Kopf folgt direkt der
                                    * Bytecode ("MCBC0001"); einstiegspunkt/reloc_* sind 0. Ob es ein
                                    * Eingabe- oder Blockgeraet ist, ergibt sich aus den Funktionen
                                    * (poll() bzw. sektoren()/sektor_lesen()/sektor_schreiben()). */

/* Treiberdatei-Header — liegt direkt am Anfang der Datei, vor jedem
 * Code. 80 Byte, keine implizite Ausrichtung (packed), damit ein
 * Treiberautor ihn byte-genau nachbauen kann, ohne sich um
 * Compiler-Padding kuemmern zu muessen. */
struct w95treiber_header {
    char     magic[8];          /* "W95TRB1\0" */
    uint32_t abi_version;       /* muss W95TREIBER_ABI_VERSION entsprechen */
    uint32_t geraeteklasse;     /* TREIBERKLASSE_* */
    char     name[32];          /* Anzeigename fuer den Geraete-Manager */
    char     version[16];       /* frei waehlbar vom Treiberautor */
    uint32_t einstiegspunkt;    /* Byte-Offset AB ENDE DES HEADERS zur
                                 * init()-Funktion (nicht ab Dateianfang!) */
    uint32_t reloc_tabelle_offset;   /* Byte-Offset AB ENDE DES HEADERS
                                     * zur Relocation-Tabelle (siehe
                                     * unten) — 0, wenn der Treiber
                                     * keine braucht (z.B. ein reiner
                                     * Testtreiber ohne eigene
                                     * globale Daten) */
    uint32_t reloc_anzahl;      /* Anzahl Eintraege in der Tabelle */
    uint32_t crc32;             /* Pruefsumme ueber alles NACH dem Header
                                 * (siehe crc32.h) — der Header selbst
                                 * ist ausgenommen, sonst muesste die
                                 * Pruefsumme sich selbst mit einrechnen.
                                 * Deckt damit auch die Relocation-
                                 * Tabelle mit ab. */
} __attribute__((packed));

/* Relocation-Tabelle — bewusst ein eigenes, denkbar einfaches Format
 * statt eines vollen ELF-Section-Parsers (.rela.dyn/.dynsym/...): wir
 * legen sowohl die Werkzeugkette als auch den Lader selbst fest, ein
 * generischer ELF-Loader fuer beliebige, fremd erzeugte .so-Dateien
 * ist hier nicht das Ziel. Jeder Eintrag bedeutet: "an diesem
 * Byte-Offset im Code-Blob steht ein 8-Byte-Wert, der so aussieht,
 * als waere der Treiber an Adresse 0 gelinkt worden — beim Laden
 * muss die TATSAECHLICHE Ladeadresse dazuaddiert werden." Das
 * entspricht exakt der Bedeutung von ELFs R_X86_64_RELATIVE
 * (Basisadresse 0 gelinkt, Addend = das, was schon dort steht) — ein
 * Treiber KOENNTE also auch mit einem echten "-fpic -shared, Ttext=0"
 * -Toolchain-Aufruf gebaut und die RELATIVE-Eintraege daraus
 * extrahiert werden, das hier ist nur die schlankere Uebertragung
 * davon in unser eigenes Dateiformat. */
struct w95treiber_reloc_eintrag {
    uint32_t offset;   /* Byte-Offset im Code-Blob (ab Blob-Anfang,
                        * also relativ zu demselben Nullpunkt wie
                        * einstiegspunkt oben) */
} __attribute__((packed));

/* ─── Klasse 1 — Eingabegeraet (TREIBERKLASSE_EINGABE) ───
 *
 * Die einfachste Klasse: liefert nur Rohereignisse, genau wie
 * usb_hid.c es heute schon fuer die eingebaute Maus/Tastatur-
 * Pipeline tut. Reiht sich in dieselbe Pipeline ein wie PS/2,
 * serielle Maus und USB-HID (siehe mouse.h/keyboard.h) — an der
 * Pipeline selbst aendert sich nichts.
 */
struct w95treiber_eingabe_funktionen {
    void (*mouse_inject)(int32_t dx, int32_t dy, uint8_t buttons);
    void (*keyboard_inject_char)(char c);
};

/* Vom Treiber bereitzustellende Funktionen — der Lader ruft init()
 * GENAU EINMAL beim Laden auf. init() bekommt die Kernel-
 * Funktionstabelle hereingereicht UND hinterlegt selbst einen
 * Zeiger auf die eigene poll_oder_irq()-Funktion in *out_poll (der
 * Header kennt nur EINEN Einstiegspunkt, siehe einstiegspunkt oben —
 * init() ist dieser eine Einstiegspunkt, und meldet die zweite
 * Funktion auf diesem Weg zurueck, statt einen zweiten Datei-Header-
 * Eintrag dafuer zu brauchen). Danach ruft der Lader *out_poll bei
 * jedem Hauptschleifen-Durchlauf auf, genau wie usb_hid_poll().
 * Rueckgabewert von init(): 0 = Geraet gefunden und einsatzbereit,
 * alles andere = kein Geraet gefunden (kein harter Fehler —
 * vergleichbar mit TR_KEIN_GERAET bei den eingebauten Treibern; in
 * diesem Fall wird *out_poll ignoriert/nicht aufgerufen). */
typedef void (*w95treiber_poll_fn)(void);
typedef int  (*w95treiber_init_fn)(const struct w95treiber_eingabe_funktionen* kernel_funktionen,
                                   w95treiber_poll_fn* out_poll);

/* ─── Klasse 2 — Blockgeraet (TREIBERKLASSE_BLOCK) ───
 *
 * War im urspruenglichen Plan bewusst nur skizziert ("noch nicht im
 * Detail ausgearbeitet") — hier die konkrete Ausarbeitung, nachdem
 * sich Klasse 1 bewaehrt hat (siehe PHASE8_6_PLAN.md Abschnitt 5:
 * "Klasse 1 sollte zuerst stehen ... bevor eine zweite, komplexere
 * Klasse dazukommt").
 *
 * Anders als bei Klasse 1 ruft ein Blockgeraet-Treiber selbst NIE
 * etwas zurueck — er wird von der VFS-/FAT32-Schicht aufgerufen,
 * genau wie ata_read_sectors()/usb_msc_read_sectors() usw. heute
 * schon. Deshalb bekommt init() eine (aktuell leere) Kernel-
 * Funktionstabelle nur der Konsistenz halber (gleiches Aufrufmuster
 * wie Klasse 1, damit ein Treiberautor sich nicht zwei komplett
 * verschiedene Konventionen merken muss) und meldet stattdessen
 * seine EIGENEN Funktionen sowie die Sektoranzahl ueber out_geraet
 * zurueck.
 *
 * Feste 512-Byte-Sektoren, wie ueberall sonst in diesem Projekt
 * (ATA/AHCI/NVMe/USB-Massenspeicher) — kein eigenes, variables
 * Sektorgroessen-Feld, um die erste Ausbaustufe einfach zu halten. */
struct w95treiber_block_funktionen {
    int reserviert;   /* aktuell ungenutzt — ein Blockgeraet-Treiber
                       * ruft nichts zurueck, siehe oben. Als
                       * Platzhalter beibehalten statt einer leeren
                       * Struktur (manche Compiler/Standards erlauben
                       * das nicht sauber), damit sich das spaeter
                       * (z.B. eine Benachrichtigungsfunktion)
                       * ABI-vertraeglich ergaenzen laesst. */
};

struct w95treiber_block_geraet {
    int (*sektor_lesen)(uint32_t lba, void* puffer);
    int (*sektor_schreiben)(uint32_t lba, const void* puffer);
    uint32_t sektor_anzahl;   /* Gesamtzahl adressierbarer 512-Byte-Sektoren */
};

typedef int (*w95treiber_block_init_fn)(const struct w95treiber_block_funktionen* kernel_funktionen,
                                        struct w95treiber_block_geraet* out_geraet);

#endif /* W95TREIBER_H */
