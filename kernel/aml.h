/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef AML_H
#define AML_H

#include <stdint.h>

/*
 * AML-Namespace-Parser — Stufe 1 (siehe Chat-Verlauf: enger, aber auf
 * mehrere Geraeteklassen ausgelegter Interpreter, beginnend mit dem
 * Namespace-Grundgeruest + _HID/_CID-Erkennung, ohne Methoden-
 * Ausfuehrung — die kommt erst in Stufe 2).
 *
 * Baut EINMAL beim Hochfahren (nach acpi_init()) einen flachen
 * Katalog aller Device()-Objekte im DSDT+allen SSDTs auf, mit ihrem
 * vollen Namespace-Pfad, ihrer _HID/_CID (falls vorhanden) und einem
 * Zeiger auf ihre rohe _CRS-Byte-Folge (falls vorhanden — die
 * eigentliche Auswertung der Ressourcenbeschreibung ist Stufe 4).
 * Spaetere Aufrufer (Akku/Netzteil/Deckel/Touchpad/Helligkeit/Luefter)
 * suchen sich darin ihr Geraet anhand der bekannten PNP-IDs, statt
 * wie bisher nach QEMU-spezifischen Namen oder festen Adressen zu
 * suchen/raten.
 *
 * GRUNDLAGE: die AML-Bytestrom-Kodierung aus der offiziellen ACPI-
 * 6.5-Spezifikation, Kapitel 20 (https://uefi.org/specs/ACPI/6.5/
 * 20_AML_Specification.html) — keine Herleitung aus fremdem
 * Quellcode, ein oeffentlicher, vollstaendig dokumentierter Standard.
 *
 * HARDWAREKOMPATIBILITAET (2026-09, siehe Chat-Verlauf/AML_STATUS.md):
 *  - Benannte Objekte innerhalb von If/Else/While-Bloecken werden
 *    inzwischen erfasst -- aml_katalog_aufbauen() steigt beim
 *    Parsen bewusst auch in diese Blockkoerper ab (statt sie wie
 *    frueher als Ganzes per PkgLength zu ueberspringen), weil echte
 *    Firmware Device()-Deklarationen haeufig in
 *    If(CondRefOf(...)) o.ae. fuer BIOS-Abwaertskompatibilitaet
 *    einwickelt.
 *  - Ein als nackte Anweisung aufgerufener Methodenaufruf
 *    (MethodInvocation), dessen Zielmethode zum Zeitpunkt des Aufrufs
 *    noch nicht bekannt ist (Vorwaertsreferenz -- v.a. haeufig
 *    ZWISCHEN SSDTs, wenn eine fruehere Tabelle eine erst in einer
 *    spaeteren deklarierte Methode aufruft), wird durch einen
 *    Vorlauf-Durchgang in aml_katalog_aufbauen() stark entschaerft:
 *    ALLE Method()-Namen+Argumentzahlen aus DSDT+allen SSDTs werden
 *    einmal vorab eingesammelt, bevor der eigentliche Katalog-Aufbau
 *    beginnt. Restrisiko (bewusst nicht geloest): eine Methode, die
 *    INNERHALB derselben Tabelle NACH einem Abbruchpunkt des
 *    Vorlaufs deklariert ist, kann auch der Vorlauf noch nicht
 *    gesehen haben -- seltener Grenzfall, wird weiterhin sauber
 *    erkannt und bricht nur die jeweilige TermList-Ebene ab (alles
 *    bis dahin Gefundene bleibt gueltig).
 */

#define AML_MAX_GERAETE      384   /* Nov 2026: vorher 64 -- echte DSDTs haben mehrere hundert Geraete, der Rest fehlte im Katalog (z. B. Touchscreen) */
#define AML_MAX_PFAD_LAENGE  128
#define AML_MAX_CID          4
#define AML_MAX_ID_LAENGE    16   /* "PNP0C09" + Null, mit Luft */

struct aml_geraet {
    char     pfad[AML_MAX_PFAD_LAENGE];   /* voller Namespace-Pfad, z.B. "\_SB.PCI0.I2C1.TPD0" */
    char     hid[AML_MAX_ID_LAENGE];      /* leer ("") wenn kein _HID gefunden */
    char     cid[AML_MAX_CID][AML_MAX_ID_LAENGE];
    int      cid_anzahl;

    const uint8_t* crs_daten;             /* Rohe _CRS-Bufferbytes, roh (Stufe 4 wertet sie aus) */
    uint32_t crs_laenge;                  /* 0 wenn kein _CRS gefunden */

    /* _PR0: Power Resources, die fuer D0 laufen muessen (ACPI 6.5, 7.3.8).
     * Ein Package aus NameStrings (Verweise auf PowerResource-Objekte);
     * hier die ROHEN Elementbytes nach der Elementzahl (kein Wert, den der
     * Interpreter fuehren koennte -- siehe acpi_power.c). */
    const uint8_t* pr0_daten;
    uint32_t pr0_laenge;                  /* 0 wenn kein _PR0 gefunden */
    uint8_t  pr0_anzahl;
};

/* Baut den Geraetekatalog aus DSDT+allen SSDTs auf (braucht
 * acpi_get_dsdt()/acpi_alle_tabellen_sammeln(), also erst NACH
 * acpi_init() aufrufen). Mehrfacher Aufruf baut neu auf (verwirft den
 * alten Katalog). Gibt die Anzahl gefundener Geraete zurueck. */
int aml_katalog_aufbauen(void);

/* Anzahl der zuletzt von aml_katalog_aufbauen() gefundenen Geraete. */
int aml_geraet_anzahl(void);

/* Direkter Zugriff auf einen Katalogeintrag (0 <= index < aml_geraet_anzahl()).
 * Gibt NULL bei ungueltigem Index zurueck. */
const struct aml_geraet* aml_geraet_get(int index);

/* Sucht das erste Geraet, dessen _HID ODER eine seiner _CID exakt
 * "pnp_id" entspricht (z.B. "PNP0C09" fuer einen Lid-Switch-Kontroller,
 * "PNP0C0A" fuer einen Control-Method-Akku). Gibt NULL wenn keins
 * gefunden wurde. */
const struct aml_geraet* aml_geraet_nach_id_suchen(const char* pnp_id);

/* ─── Fuer aml_exec.c (Stufe 2) ─── */

/* Sucht eine per Stufe 1 katalogisierte Methode. Bei Erfolg zeigt
 * *aml_out auf den Tabellenpuffer, in dem sie liegt, *start_out/
 * *laenge_out auf ihren Koerper (TermList, nach den MethodFlags)
 * darin, *argcount_out auf die deklarierte Argumentzahl (0-7). */
int aml_methode_suchen(const char* pfad, const uint8_t** aml_out, uint32_t* start_out,
                       uint32_t* laenge_out, uint8_t* argcount_out);

/* Liest/schreibt eine per Name() mit einfachem Ganzzahlwert angelegte
 * Namensvariable (siehe aml.c — NICHT fuer String/Buffer/Package,
 * die werden hier nicht gefuehrt). aml_namensvariable_schreiben()
 * legt bei Bedarf neu an, gibt 0 nur zurueck, wenn die Katalog-
 * kapazitaet erschoepft ist. */
int aml_namensvariable_lesen(const char* pfad, uint64_t* wert_out);
int aml_namensvariable_schreiben(const char* pfad, uint64_t wert);

/* ─── Stufe 3: OperationRegion/Field-Katalog (siehe aml_field.h fuer
 * den eigentlichen Lese-/Schreibzugriff) ─── */

#define AML_MAX_REGIONEN 128
#define AML_MAX_FELDER   1024

/* Werte wie im AML-Bytestrom selbst (ACPI 6.5, Tabelle 19.6 "Region
 * Space"), nicht neu erfunden. */
#define AML_REGION_SYSTEMMEMORY   0x00
#define AML_REGION_SYSTEMIO       0x01
#define AML_REGION_PCI_CONFIG     0x02
#define AML_REGION_EMBEDDEDCONTROL 0x03
#define AML_REGION_SMBUS         0x04
#define AML_REGION_CMOS          0x05
#define AML_REGION_PCIBARTARGET  0x06
#define AML_REGION_IPMI          0x07

struct aml_region {
    char     pfad[AML_MAX_PFAD_LAENGE];
    uint8_t  space;
    uint64_t offset;
    uint64_t laenge;

    /* Voller Pfad des UMSCHLIESSENDEN Device(), in dem die
     * OperationRegion deklariert ist ("" wenn ausserhalb jedes
     * Device()) -- fuer PCI_Config gebraucht (aml_field.c braucht
     * davon das _ADR des Geraets, um Bus/Device/Function zu
     * bestimmen). */
    char     geraet_pfad[AML_MAX_PFAD_LAENGE];
};

struct aml_feld {
    char     pfad[AML_MAX_PFAD_LAENGE];         /* voller Pfad des Field-Unit-Namens */
    int      ist_indexfeld;
    char     region_oder_index_pfad[AML_MAX_PFAD_LAENGE];  /* Region (normal/BankField) bzw. Index-Register (IndexField) */
    char     data_pfad[AML_MAX_PFAD_LAENGE];    /* nur IndexField: Data-Register */
    uint32_t bit_offset;
    uint32_t bit_breite;
    uint8_t  access_typ;    /* 0=Any 1=Byte 2=Word 3=DWord 4=QWord 5=Buffer, aus FieldFlags */

    /* BankField() -- siehe aml_field.c: vor jedem Zugriff wird
     * bank_wert in das per bank_auswahl_pfad benannte Feld
     * geschrieben (Bankumschaltung), erst danach wird wie bei einem
     * normalen Field() auf region_oder_index_pfad zugegriffen. Nur
     * ein konstanter BankValue wird unterstuetzt (siehe aml.c). */
    int      ist_bankfeld;
    char     bank_auswahl_pfad[AML_MAX_PFAD_LAENGE];
    uint64_t bank_wert;
};

int aml_region_suchen(const char* pfad, struct aml_region* out);
int aml_feld_suchen(const char* pfad, struct aml_feld* out);

#endif /* AML_H */
