/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef I2C_HID_TOUCHPAD_H
#define I2C_HID_TOUCHPAD_H

/*
 * I2C-HID-Touchpad (moderne Laptops, bei denen das Touchpad nicht
 * per USB, sondern per I2C angebunden ist — siehe Ruecksprache mit
 * dem Nutzer und HID_TOUCHPAD_STATUS.md). Ergaenzung zu
 * usb_hid_touchpad.c, nutzt dieselbe gemeinsame Parser-/
 * Zustandsmaschine (hid_report_parser.c) — das HID-Report-Deskriptor-
 * Format ist transportunabhaengig, nur die Art, wie Deskriptor und
 * Berichte abgeholt werden, unterscheidet sich (I2C-Register-Lesen
 * statt USB-Kontrolltransfer, siehe i2c_designware.c).
 *
 * DREI ECHTE UNSICHERHEITEN, DIE WIR BEWUSST DURCH RATEN/SONDIEREN
 * UMGEHEN (keine vollstaendige ACPI-AML-Auswertung, siehe
 * kernel/acpi.c fuer dieselbe grundsaetzliche Haltung):
 *
 * 1. WELCHER I2C-CONTROLLER? Ein Laptop hat typischerweise mehrere
 *    "Serial IO I2C"-Controller (PCI-Klasse 0x0C80). Welcher davon
 *    am Touchpad haengt, steht im ACPI-"_CRS"-Ressourcendeskriptor
 *    als ACPI-Namenspfad ("ResourceSource", z.B. "\_SB.PCI0.I2C1")
 *    -- diesen Pfad auf den tatsaechlichen PCI-Bus/Geraet/Funktion
 *    aufzuloesen braeuchte eine echte ACPI-Namensraum-Traversierung.
 *    STATTDESSEN: alle gefundenen I2C-Controller der Reihe nach
 *    ausprobieren (siehe unten, i2c_designware.c) — bei
 *    typischerweise 1-8 Controllern ist das schnell und (siehe
 *    dortiger Kommentar zu TX_ABRT) ungefaehrlich.
 *
 * 2. WELCHE I2C-ADRESSE? Steht im selben "_CRS"-Deskriptor als reine
 *    Zahl (SlaveAddress), DAS koennen wir per Byte-Suche direkt
 *    auslesen (siehe unten) — keine Method-Auswertung noetig, "_CRS"
 *    ist ein statischer Buffer.
 *
 * 3. WELCHES REGISTER FUER DEN HID-DESKRIPTOR? Kommt normalerweise
 *    NUR ueber "_DSM" (eine echte AUSGEFUEHRTE AML-Methode mit
 *    GUID-Argument) — das koennen wir nicht auswerten (kein AML-
 *    Interpreter, bewusste Projektentscheidung). STATTDESSEN: eine
 *    kurze Liste gaengiger Werte durchprobieren (siehe .c). Jeder
 *    Treffer wird SOFORT validiert (wHIDDescLength==30 UND
 *    bcdVersion==0x0100 UND anschliessend ein plausibler Report-
 *    Deskriptor mit X/Y/TipSwitch) — eine zufaellige Bit-Kombination,
 *    die alle drei Pruefungen gleichzeitig besteht, ist praktisch
 *    ausgeschlossen.
 *
 * KOMPLETT UNGETESTET, wie der USB-Bruder — siehe
 * HID_TOUCHPAD_STATUS.md fuer den vollen Umfang der Unsicherheiten
 * (u.a. Taktfrequenz-Programmierung in i2c_designware.h, Y-Achsen-
 * Richtung).
 */

/* Einmal beim Boot aufrufen, NACH acpi_init() UND pci_init() (beide
 * werden gebraucht). Versucht die komplette Erkennungskette:
 * I2C-Controller initialisieren, ACPI nach I2C-Serial-Bus-
 * Adresskandidaten durchsuchen, HID-Deskriptor-Register
 * durchprobieren, bei Erfolg Report-Deskriptor abholen+parsen. */
void i2c_hid_touchpad_init(void);

int i2c_hid_touchpad_vorhanden(void);
int i2c_hid_touchscreen_vorhanden(void);   /* I2C-HID-Touchscreen (absolute Zeigerposition) gefunden */

/* Periodisch aus der Hauptschleife aufrufen (wie touchpad_tick()) —
 * pollt das Eingaberegister (kein GPIO-Interrupt, siehe
 * i2c_designware.h) UND macht die Tippen-als-Klick-Flanke sichtbar.
 * Selbst ratenbegrenzt (siehe .c) — kann bedenkenlos jede
 * Hauptschleifenrunde aufgerufen werden. Wirkungslos ohne erkanntes
 * Geraet. */
void i2c_hid_touchpad_tick(void);

void i2c_hid_touchpad_s3_ruhen(void);    /* Ruhezustand: Controller sichern */
void i2c_hid_touchpad_s3_wecken(void);    /* Ruhezustand: Controller zurueckschreiben, HID-Geraete einschalten/zuruecksetzen */
/* Hardwarebericht: Controller, ACPI-Geraete, Adressen, erkannte Geraete (Nov 2026) */
void i2c_hid_hardwarebericht(void (*t)(const char*), void (*nl)(void));

#endif /* I2C_HID_TOUCHPAD_H */
