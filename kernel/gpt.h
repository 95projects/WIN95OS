/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef GPT_H
#define GPT_H

#include <stdint.h>

/*
 * GPT (GUID Partition Table) — Phase 9 (Installer), Schritt 1: NUR LESEN.
 *
 * Liest und prueft die primaere GPT-Tabelle eines Datentraegers (Header
 * bei LBA 1, Partitionseintraege direkt danach) — Header-Signatur/CRC32
 * und die CRC32 der Eintragstabelle werden beide geprueft, genau wie es
 * jedes andere GPT-Werkzeug tut. Schreibt niemals irgendetwas — das
 * Schreiben (Tabelle anlegen, beide Kopien, Protective MBR) kommt erst
 * in einem spaeteren Schritt, wenn Lesen bereits zuverlaessig
 * funktioniert (siehe PHASE9_PLAN.md, Abschnitt 3+10).
 *
 * Sektorgroesse: wie im Rest des Projekts (ata.c/blockdev.c) wird
 * durchgehend von 512 Byte ausgegangen — 4096-Byte-Sektoren (moderne
 * SSDs, die keine 512-Byte-Emulation melden) sind ein bekannter, noch
 * offener Punkt (siehe PHASE9_PLAN.md, Abschnitt 13), hier bewusst
 * nicht mitgeloest.
 *
 * GUIDs: Der Windows-/UEFI-Standard speichert eine GUID NICHT einfach
 * als 16 Rohbytes in der Reihenfolge, wie man sie als Text liest,
 * sondern "gemischt-endian": die ersten drei Textgruppen (4+2+2 Byte)
 * werden als Little-Endian-Zahlen abgelegt, die letzten beiden
 * Textgruppen (2+6 Byte) dagegen unveraendert byteweise. Die Konstanten
 * in gpt.c sind bereits in dieser On-Disk-Reihenfolge angegeben (mit
 * der Umrechnung als Kommentar direkt daneben) — GUIDs sind wie
 * Registeradressen reine Fakten aus der UEFI-Spezifikation, keine
 * schuetzbare Ausdrucksform (siehe dieselbe Haltung bei ath5k.c/
 * rtl8822be.c fuer Registerwerte).
 */

#define GPT_MAX_PARTITIONEN 16   /* mehr als genug fuer reale Platten —
                                 * eine echte 128-Eintrag-Tabelle hat so
                                 * gut wie nie mehr als eine Handvoll
                                 * tatsaechlich benutzter Eintraege */

enum gpt_partitionstyp {
    GPT_TYP_UNBEKANNT = 0,
    GPT_TYP_ESP,                       /* EFI System Partition */
    GPT_TYP_MS_BASIC_DATA,             /* z.B. Windows C:, oder unser eigenes FAT32 */
    GPT_TYP_MS_RESERVIERT,             /* Microsoft Reserved (MSR) */
    GPT_TYP_WINDOWS_WIEDERHERSTELLUNG, /* Windows Recovery */
    GPT_TYP_LINUX,                     /* Linux-Dateisystem (ext4 usw.) */
    GPT_TYP_LINUX_SWAP,                /* Linux-Auslagerung */
};

struct gpt_partition {
    enum gpt_partitionstyp typ;
    uint64_t start_lba;
    uint64_t end_lba;     /* letzter Sektor DIESER Partition, inklusiv
                           * (so wie im GPT-Eintrag selbst) */
    char     name[37];    /* Partitionsname, aus UTF-16LE (36 Zeichen im
                           * Eintrag) auf ASCII vereinfacht — siehe
                           * gpt.c. Nur fuer die Anzeige gedacht. */
};

struct gpt_freier_bereich {
    uint64_t start_lba;
    uint64_t end_lba;    /* inklusiv */
};

struct gpt_platte {
    int      gueltig;    /* 1 = Header UND Eintragstabelle beide durch
                          * ihre jeweilige CRC32-Pruefung gekommen. 0 =
                          * kein gueltiges GPT (z.B. leere/andere
                          * Platte) — alle anderen Felder dann
                          * unbestimmt, nicht auswerten. */
    uint8_t  disk_guid[16];
    uint64_t erster_nutzbarer_lba;
    uint64_t letzter_nutzbarer_lba;

    int      anzahl_partitionen;
    struct gpt_partition partitionen[GPT_MAX_PARTITIONEN];

    int      anzahl_freie_bereiche;
    struct gpt_freier_bereich freie_bereiche[GPT_MAX_PARTITIONEN + 1];
};

/* Liest und prueft die primaere GPT-Tabelle von "drive" (dieselbe
 * Nummer wie bei ata_read_sectors()/blockdev.c — ATA/AHCI/NVMe/USB-MSC/
 * eigene Treiber, alles darueber bereits vereinheitlicht). Gibt 1
 * zurueck, wenn ein gueltiges GPT gefunden wurde (out->gueltig == 1 in
 * dem Fall), sonst 0 (z.B. kein Datentraeger, Lesefehler, oder es ist
 * schlicht kein GPT — beides fuehrt zu out->gueltig == 0). Liest NUR
 * die primaere Kopie (LBA 1 + danach) — die Sicherungskopie am Ende
 * der Platte wird in diesem Schritt bewusst noch nicht mitgeprueft. */
int gpt_lesen(int drive, struct gpt_platte* out);

/*
 * Schritt 5 (PHASE9_PLAN.md, Abschnitt 3+4): GPT SCHREIBEN.
 *
 * Eine Partition, wie sie gpt_schreiben() anlegen soll. Im Unterschied
 * zu struct gpt_partition (Lesen) gibt es hier keine eindeutige GUID
 * als Eingabe — die erzeugt gpt_schreiben() selbst (siehe dort), genau
 * wie beim Anlegen einer Partition mit jedem anderen Werkzeug (parted,
 * Datentraegerverwaltung, ...): der Aufrufer legt nur Typ, Lage und
 * Namen fest.
 */
struct gpt_write_partition {
    enum gpt_partitionstyp typ;
    uint64_t start_lba;
    uint64_t end_lba;     /* inklusiv, wie im GPT-Eintrag selbst */
    const char* name;     /* ASCII, wird nach UTF-16LE umgewandelt;
                           * bis zu 36 Zeichen, laengere werden
                           * abgeschnitten. NULL = kein Name. */
};

/* Schreibt eine komplette, spezifikationskonforme GPT-Partitions-
 * tabelle auf "drive" (dieselbe Nummer wie gpt_lesen()): Protective
 * MBR (LBA 0), primaerer Header + Eintragstabelle (LBA 1ff.),
 * Sicherungskopie von Eintragstabelle + Header ganz am Ende der
 * Platte (siehe PHASE9_PLAN.md Abschnitt 3 — "wird die Sicherung
 * vergessen, meldet jedes Pruefwerkzeug spaeter einen Fehler").
 *
 * "gesamt_sektoren" ist die GESAMTE Groesse der Platte (nicht einer
 * Partition) in 512-Byte-Sektoren. Alle Partitionen in "partitionen"
 * muessen vollstaendig innerhalb des durch die Tabellengroesse
 * vorgegebenen nutzbaren Bereichs liegen (LBA 34 bis gesamt_sektoren-
 * 34, bei der hier verwendeten Standardgroesse von 128 Eintraegen a
 * 128 Byte = 32 Sektoren) und duerfen sich nicht ueberlappen — sonst
 * wird NICHTS geschrieben und -1 zurueckgegeben (serielle Konsole
 * nennt den genauen Grund).
 *
 * Schreibt bei Erfolg IMMER beide Kopien (0 zurueck) — es gibt keinen
 * Modus, der nur eine Kopie schreibt, genau um den in Abschnitt 3
 * genannten Fehler unmoeglich zu machen. Ueberschreibt eine eventuell
 * vorhandene alte Partitionstabelle vollstaendig — kein Zusammenfuehren
 * mit vorhandenen Eintraegen (das macht die aufrufende Installer-Logik,
 * indem sie bestehende, zu erhaltende Partitionen aus gpt_lesen() mit
 * in "partitionen" uebergibt). */
int gpt_schreiben(int drive, uint64_t gesamt_sektoren,
                  const struct gpt_write_partition* partitionen, int anzahl);

/* Fuegt EINE Partition hinzu und laesst die vorhandene Tabelle
 * unangetastet (Eintraege, Disk-GUID, Attribute, Protective MBR bleiben
 * byteidentisch; geschrieben werden nur der Sektor des neuen Eintrags
 * je Kopie sowie die beiden Header-Sektoren). Der Weg fuer Platten mit
 * fremden Systemen (Windows!). Prueft Primaer- UND Sicherungskopie
 * (CRC + Gleichheit) vor dem ersten Schreibzugriff; bei jedem Zweifel
 * Rueckgabe -1 mit Klartext in *fehler und NICHTS geschrieben. */
int gpt_partition_hinzufuegen(int drive, enum gpt_partitionstyp typ,
                              uint64_t start_lba, uint64_t end_lba,
                              const char* name, const char** fehler);

/* Entfernt die Partition, die bei start_lba beginnt (Eintrag auf Nullen, beide Kopien,
 * CRCs nachgezogen; alles andere bleibt byteidentisch). Gleiche Vorpruefungen wie
 * gpt_partition_hinzufuegen(). 0 = ok, -1 = Fehler (Klartext in *fehler, nichts veraendert,
 * ausser bei einem Schreibfehler mitten im Vorgang). */
int gpt_partition_entfernen(int drive, uint64_t start_lba, const char** fehler);

#endif /* GPT_H */
