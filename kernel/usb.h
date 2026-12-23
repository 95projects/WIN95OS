/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef USB_H
#define USB_H

#include <stdint.h>

/*
 * USB-Kern (Phase 8a, Plan-Abschnitt 4)
 *
 * Diese Schicht bleibt gleich, egal ob darunter UHCI oder (spaeter)
 * xHCI steckt — siehe usb_hc_ops unten, genau die vom Plan
 * empfohlene Abstraktion ("sollte von Anfang an eingeplant werden").
 */

/* ─── Deskriptor-Typen (bDescriptorType) ─── */
#define USB_DESC_DEVICE     0x01
#define USB_DESC_CONFIG     0x02
#define USB_DESC_STRING     0x03
#define USB_DESC_INTERFACE  0x04
#define USB_DESC_ENDPOINT   0x05

/* ─── Standard-Request-Codes (bRequest) ─── */
#define USB_REQ_GET_DESCRIPTOR    0x06
#define USB_REQ_SET_ADDRESS       0x05
#define USB_REQ_SET_CONFIGURATION 0x09

/* ─── HID-Klassen-Request-Codes (bRequest, nur bei bInterfaceClass
 * 0x03 gueltig — Tastatur/Maus/... siehe usb_hid.c) ─── */
#define USB_HID_REQ_SET_PROTOCOL 0x0B
#define USB_HID_PROTOKOLL_BOOT   0x00   /* fest genormtes, einfaches
                                         * Berichtsformat statt der viel
                                         * komplexeren HID-Report-
                                         * Deskriptor-Sprache — siehe
                                         * Ruecksprache mit dem Nutzer */

/* ─── Deskriptor-Strukturen — Layout exakt wie in der USB-
 * Spezifikation, packed weil sie roh aus dem Geraet kommen (kein
 * Parser, direktes Ueberlagern des Antwortpuffers — passt zum
 * Projekt-Stil, siehe elf.h/fat32.h/acpi.c). ─── */

struct usb_device_descriptor {
    uint8_t  bLength;
    uint8_t  bDescriptorType;
    uint16_t bcdUSB;
    uint8_t  bDeviceClass;
    uint8_t  bDeviceSubClass;
    uint8_t  bDeviceProtocol;
    uint8_t  bMaxPacketSize0;
    uint16_t idVendor;
    uint16_t idProduct;
    uint16_t bcdDevice;
    uint8_t  iManufacturer;
    uint8_t  iProduct;
    uint8_t  iSerialNumber;
    uint8_t  bNumConfigurations;
} __attribute__((packed));

struct usb_config_descriptor {
    uint8_t  bLength;
    uint8_t  bDescriptorType;
    uint16_t wTotalLength;
    uint8_t  bNumInterfaces;
    uint8_t  bConfigurationValue;
    uint8_t  iConfiguration;
    uint8_t  bmAttributes;
    uint8_t  bMaxPower;
} __attribute__((packed));

struct usb_interface_descriptor {
    uint8_t  bLength;
    uint8_t  bDescriptorType;
    uint8_t  bInterfaceNumber;
    uint8_t  bAlternateSetting;
    uint8_t  bNumEndpoints;
    uint8_t  bInterfaceClass;
    uint8_t  bInterfaceSubClass;
    uint8_t  bInterfaceProtocol;
    uint8_t  iInterface;
} __attribute__((packed));

struct usb_endpoint_descriptor {
    uint8_t  bLength;
    uint8_t  bDescriptorType;
    uint8_t  bEndpointAddress;
    uint8_t  bmAttributes;
    uint16_t wMaxPacketSize;
    uint8_t  bInterval;
} __attribute__((packed));

/* ─── Host-Controller-Abstraktion ───
 *
 * Ein Funktionszeiger-Satz statt direkter Aufrufe von uhci_*() —
 * damit usb.c unveraendert bleibt, wenn xhci.c dazukommt (Plan-
 * Abschnitt 8: "Diese Abstraktion sollte von Anfang an eingeplant
 * werden, nicht nachtraeglich"). */
struct usb_hc_ops {
    int  (*control_transfer)(uint8_t adresse, uint8_t max_paketgroesse,
                             const void* setup_paket,
                             void* daten, uint16_t laenge, int richtung_in,
                             int lowspeed);
    int  (*port_anzahl)(void);
    int  (*port_verbunden)(int port);
    int  (*port_lowspeed)(int port);

    /* Wie port_lowspeed(), fuer High-Speed (480 Mbit/s). NULL bei
     * Controllern, die das nicht unterscheiden koennen (uhci.c —
     * dort gilt jeder nicht-Low-Speed-Port als Full-Speed). */
    int  (*port_highspeed)(int port);

    void (*port_reset)(int port);

    /* Interrupt-Endpunkt einrichten — fuer laufende Eingaben
     * (Tastatur-/Maus-Berichte), siehe usb_hid.c. NULL, wenn ein
     * Controller das (noch) nicht kann (z.B. uhci.c aktuell) — dann
     * bleibt das Geraet bei Enumeration stehen, kein Absturz, nur
     * keine laufenden Eingaben. Gibt 1 bei Erfolg zurueck. */
    int  (*interrupt_endpunkt_einrichten)(uint8_t adresse, uint8_t ep_adresse,
                                          uint16_t max_paketgroesse,
                                          uint8_t intervall);

    /* Neuesten eingegangenen Bericht abholen, falls einer da ist —
     * NICHT blockierend (Rueckgabe 0, wenn noch nichts angekommen
     * ist). Rueckgabe: Anzahl kopierter Bytes, 0 = nichts neu, -1 =
     * Fehler. */
    int  (*interrupt_bericht_abholen)(uint8_t adresse, uint8_t ep_adresse,
                                      void* puffer, uint16_t max_laenge);

    /* Ein Geraet HINTER einem Hub-Port adressieren (Plan-Abschnitt 6,
     * usb_hub.c) — Root-Ports laufen ueber port_reset() oben, aber ein
     * Controller mit Slot-/Kontext-Modell (xHCI) braucht fuer ein
     * Hub-Kind zusaetzliche Information, die es bei einem Root-Port
     * nicht braucht: einen Route String (die Portkette bis zum Ziel)
     * und bei Full-/Low-Speed-Geraeten hinter einem High-Speed-Hub
     * eine Transaction-Translator-Zuordnung (welcher Hub-Slot/-Port
     * die Uebersetzung uebernimmt). uhci.c braucht das nie (dort gibt
     * es Hub-Geraete softwareseitig nicht anders als jedes andere
     * Geraet) — bleibt dort NULL.
     *
     * hub_adresse/hub_slot_intern: die vom Host-Controller intern
     * gefuehrte Referenz auf den Hub selbst (bei xHCI der Slot, bei
     * einem hypothetischen UHCI waere das ungenutzt) — siehe
     * usb_hub.c fuer die Herkunft.
     * route_string_bisher: Route String des HUBS selbst (0, wenn der
     * Hub direkt am Root-Port haengt) — die Funktion haengt den
     * eigenen Port noch an.
     * tt_noetig: 1, wenn dieses Geraet Full-/Low-Speed ist UND der
     * Hub selbst High-Speed laeuft (braucht TT-Zuordnung).
     * tt_hub_slot/tt_port: nur bei tt_noetig=1 ausgewertet — bei
     * Single-TT-Hubs ist tt_port irrelevant (per Spezifikation), bei
     * Multi-TT der tatsaechliche Hub-Port.
     * neue_adresse: die vom USB-Kern reservierte Adresse (siehe
     * usb_naechste_adresse_reservieren()) — die Adressvergabe bleibt
     * beim Kern, genau wie bei Root-Port-Geraeten (dort per SET_ADDRESS-
     * Sonderbehandlung in xhci_control_transfer()); hub_kind_adressieren()
     * bekommt sie hier direkt mit, weil ein Hub-Kind kein "Adresse 0"
     * im klassischen Sinn durchlaeuft.
     *
     * Gibt bei Erfolg 0 zurueck, sonst -1. */
    int  (*hub_kind_adressieren)(int hub_slot_intern, int hub_port,
                                 int lowspeed, int highspeed,
                                 uint32_t route_string_bisher, int route_tiefe_bisher,
                                 int root_hub_port,
                                 int tt_noetig, int tt_hub_slot, int tt_port,
                                 uint8_t neue_adresse);

    /* Interne Host-Controller-Referenz eines bereits adressierten
     * Geraets abfragen (bei xHCI der Slot) — gebraucht, falls DIESES
     * Geraet selbst ein Hub wird und eigene Kinder bekommt (siehe
     * hub_kind_adressieren() oben, Parameter hub_slot_intern). NULL
     * oder Rueckgabe 0, wenn der Controller das nicht braucht/kennt
     * (uhci.c). */
    int  (*hc_slot_lesen)(uint8_t adresse);

    /* ─── Bulk-Endpunkte (Plan-Abschnitt 7, usb_msc.c) ───
     * NULL bei Controllern, die das (noch) nicht koennen (uhci.c
     * aktuell) — dann bleibt ein Mass-Storage-Geraet erkannt, aber
     * ungenutzt, kein Absturz. */

    /* Einen Bulk-Endpunkt beim Host-Controller einrichten. richtung_in:
     * 1 = Bulk-IN, 0 = Bulk-OUT — Mass-Storage-Geraete haben immer
     * genau ein Paar. Gibt 1 bei Erfolg zurueck. */
    int  (*bulk_endpunkt_einrichten)(uint8_t adresse, uint8_t ep_adresse,
                                     uint16_t max_paketgroesse, int richtung_in);

    /* Bulk-Transfer durchfuehren — blockierend, wartet auf Abschluss
     * (anders als interrupt_bericht_abholen(), das nur den neuesten
     * bereits eingetroffenen Bericht abholt). Gibt die Anzahl
     * uebertragener Bytes zurueck, oder -1 bei Fehler/Zeitlimit. */
    int  (*bulk_transfer)(uint8_t adresse, uint8_t ep_adresse,
                          void* daten, uint32_t laenge, int richtung_in);

    /* Hot-Plug: Geraet wurde abgezogen - Slot/Kontext beim Controller freigeben.
     * NULL bei Controllern, die das nicht brauchen/koennen (uhci.c). */
    void (*geraet_entfernen)(uint8_t adresse);

    /* Einmaliger, NICHT blockierender Bulk-IN-Empfang (USB-Netzwerk, usb_net.c): bulk_in_starten()
     * macht den Empfang scharf (1 = ok, 0 = nicht moeglich/schon scharf), bulk_in_ergebnis() fragt ab:
     * >0 = Bytes empfangen (danach wieder frei), 0 = laeuft noch, -1 = Fehler (danach wieder frei,
     * Endpunkt ggf. mit CLEAR_FEATURE entstallen), -2 = leeres Paket (danach wieder frei).
     * NULL bei Controllern, die das nicht koennen (uhci.c). Pro Geraet hoechstens EIN Empfang. */
    int  (*bulk_in_starten)(uint8_t adresse, uint8_t ep_adresse, void* daten, uint32_t laenge);
    int  (*bulk_in_ergebnis)(uint8_t adresse, uint8_t ep_adresse);

    /* Isochrone Ausgabe (USB-Audio, usb_audio.c). iso_out_einrichten(): Endpunkt (OUT) mit Paketgroesse und
     * bInterval beim Controller anmelden (VOR SET_INTERFACE aufrufen). iso_out_queue(): n Pakete (je ein
     * Frame) einreihen - Daten liegen hintereinander in `daten`, laengen[k] ist die Groesse von Paket k; der
     * Controller kopiert in eigene Puffer. Rueckgabe: Anzahl eingereihter Pakete (0 = kein Platz).
     * iso_out_frei(): freie Paketplaetze. NULL bei Controllern ohne Isochron-Unterstuetzung (ehci/uhci). */
    int  (*iso_out_einrichten)(uint8_t adresse, uint8_t ep_adresse, uint16_t mps, uint8_t binterval);
    int  (*iso_out_queue)(uint8_t adresse, uint8_t ep_adresse, const void* daten, const uint16_t* laengen, int n);
    int  (*iso_out_frei)(uint8_t adresse, uint8_t ep_adresse);

    /* Isochrone Eingabe (Kamera, uvc.c), nur xHCI. iso_in_einrichten(): Endpunkt anmelden (VOR SET_INTERFACE),
     * mps = Paketgroesse (Bits 10:0), burst = zusaetzliche Transaktionen/Bursts (HS: Bits 12:11 von wMaxPacketSize,
     * SS: bMaxBurst), esit = Nutzlast je Service-Intervall in Bytes. Empfangen wird erst nach iso_in_starten().
     * Ein erneuter Aufruf ersetzt die bisherige Konfiguration (andere Alternative). iso_in_lesen(): naechstes
     * abgeschlossenes Paket kopieren, Rueckgabe Bytes (0 = leeres Intervall) oder -1 = keins fertig; reiht den
     * Platz sofort wieder ein. iso_in_stoppen(): Endpunkt beim Controller abmelden. NULL bei anderen Controllern. */
    int  (*iso_in_einrichten)(uint8_t adresse, uint8_t ep_adresse, uint16_t mps, uint8_t burst, uint32_t esit, uint8_t binterval);
    int  (*iso_in_starten)(uint8_t adresse, uint8_t ep_adresse);   /* NACH SET_INTERFACE: Empfangsplaetze einreihen, Rueckgabe 1 = ok */
    int  (*iso_in_lesen)(uint8_t adresse, uint8_t ep_adresse, void* ziel, uint32_t max);
    int  (*iso_in_stoppen)(uint8_t adresse, uint8_t ep_adresse);
};

/* Aktiven Host-Controller registrieren — genau einer zur Zeit,
 * aktuell immer UHCI (siehe kernel.c). */
void usb_hc_registrieren(const struct usb_hc_ops* ops);

/* Fuer usb_hub.c: den registrierten Satz direkt lesen, um
 * hub_kind_adressieren() aufzurufen — der einzige usb_hc_ops-Aufruf,
 * der nicht schon durch eine eigene usb.c-Funktion eingepackt ist. */
const struct usb_hc_ops* usb_hc_ops_lesen(void);

/* Duennere Kapselung von hc->control_transfer() fuer usb_hub.c —
 * damit dort kein eigener Nullpointer-Check auf den Host-Controller
 * noetig ist. */
int usb_control_transfer(uint8_t adresse, uint8_t max_paketgroesse,
                         const void* setup_paket, void* daten, uint16_t laenge,
                         int richtung_in, int lowspeed);

/* Setup-Paket bauen — fuer usb_hub.c, dieselbe Funktion, die usb.c
 * intern auch benutzt. */
void usb_setup_paket_bauen(uint8_t* buf, uint8_t bmRequestType, uint8_t bRequest,
                           uint16_t wValue, uint16_t wIndex, uint16_t wLength);

/* ─── Geraeteliste ─── */

#define USB_MAX_GERAETE 16   /* war 8 — mit mehreren xHCI-Controllern
                              * (Hubs, Tastatur, Maus, Massenspeicher,
                              * Bluetooth, Webcam...) zu knapp */

struct usb_geraet {
    uint8_t adresse;             /* vergebene USB-Adresse (1-127) */
    uint8_t max_paketgroesse0;
    uint8_t lowspeed;
    uint8_t highspeed;           /* 1 = High-Speed (480 Mbit/s). Bei
                                  * UHCI (kennt nur Low-/Full-Speed)
                                  * immer 0 — fuer die TT-Entscheidung
                                  * bei Hub-Kindern gebraucht, siehe
                                  * usb_hub.c. */
    struct usb_device_descriptor dev_desc;

    /* Nur fuer Controller mit Slot-/Kontext-Modell (xHCI) belegt —
     * bei UHCI bleiben diese 0/ungenutzt, siehe usb_hc_ops-Kommentar
     * zu hub_kind_adressieren(). Werden gebraucht, falls DIESES
     * Geraet selbst ein Hub ist und eigene Kinder bekommt. */
    int hc_slot_intern;          /* z.B. bei xHCI der Slot */
    uint32_t route_string;       /* eigener Route String, 0 = direkt
                                  * am Root-Port */
    int route_tiefe;             /* wie viele Hub-Stufen bisher — 0 =
                                  * direkt am Root-Port, gebraucht um
                                  * die naechste Route-String-Ziffer an
                                  * der richtigen Bitposition
                                  * einzuhaengen (siehe usb_hub.c) */
    int root_hub_port;           /* der Root-Port, von dem diese
                                  * ganze Kette abstammt */

    /* Klasse/Subklasse/Protokoll des ERSTEN Interface — reicht, um
     * HID/Mass-Storage zu erkennen (usb_hid.c/usb_msc.c, naechste
     * Schritte). Geraete mit mehreren Interfaces (z.B. Tastatur mit
     * eingebautem Hub) werden bewusst noch nicht vollstaendig
     * unterstuetzt — nur das erste Interface zaehlt aktuell. */
    uint8_t interface_klasse;
    uint8_t interface_subklasse;
    uint8_t interface_protokoll;
    uint8_t interface_nummer;    /* bInterfaceNumber — fuer SET_PROTOCOL
                                  * gebraucht (wIndex), siehe usb_hid.c */

    /* Erster gefundener Interrupt-IN-Endpunkt — reicht fuer Boot-
     * Protocol-Tastatur/Maus (beide haben genau einen). 0 = keiner
     * gefunden (Geraet hat keine laufenden Eingaben, oder ist gar
     * kein HID-Geraet). */
    uint8_t interrupt_ep_adresse;
    uint16_t interrupt_ep_max_paket;
    uint8_t interrupt_ep_intervall;
    uint8_t interrupt_ep_eingerichtet;   /* 1, sobald der Host-Controller
                                          * den Endpunkt konfiguriert hat */

    /* Erster gefundener Bulk-IN- bzw. Bulk-OUT-Endpunkt — fuer
     * usb_msc.c (Bulk-Only Transport, siehe dort). 0 = keiner
     * gefunden. */
    uint8_t bulk_in_ep_adresse;
    uint16_t bulk_in_ep_max_paket;
    uint8_t bulk_out_ep_adresse;
    uint16_t bulk_out_ep_max_paket;
    uint8_t bulk_eps_eingerichtet;   /* 1, sobald der Host-Controller
                                      * beide Bulk-Endpunkte konfiguriert
                                      * hat */
    uint8_t hub_ports;               /* bei Hubs: Anzahl Ports (0 = kein Hub / nicht ausgewertet) */

    /* USB Attached SCSI (Nov 2026): alternative Einstellung des Speicher-Interface mit
     * Protokoll 0x62. Index = Pipe-ID - 1 (0 Befehl, 1 Status, 2 Daten IN, 3 Daten OUT),
     * aus den Pipe-Usage-Deskriptoren (Typ 0x24). uas_streams_log2: aus dem SuperSpeed-
     * Companion (bmAttributes 4:0, 2^n Streams), 0 = keine Streams. */
    uint8_t uas_vorhanden;           /* 1 = vollstaendige UAS-Einstellung gefunden */
    uint8_t uas_alt;                 /* bAlternateSetting */
    uint8_t uas_ep[4];
    uint16_t uas_mps[4];
    uint8_t uas_burst[4];
    uint8_t uas_streams_log2[4];
    uint8_t uas_aktiv;               /* usb_msc.c: Laufwerk laeuft ueber UAS */
    uint32_t berichte;               /* Nov 2026: abgeholte Interrupt-Berichte (Eingaben) - Diagnose "usbzustand" */
};

/* ─── Hot-Plug ───
 * usb_hotplug_tick() aus der Hauptschleife: erkennt Ein-/Ausstecken an Root-Ports und Hub-Ports
 * (entprellt ueber zwei Abfragen), richtet neue Geraete ein bzw. raeumt abgezogene weg.
 * Rueckgabe 1, wenn sich etwas geaendert hat (Aufrufer zeichnet neu). */
int  usb_hotplug_tick(void);

/* Geraet (samt allem, was hinter ihm haengt) als abgezogen behandeln. */
void usb_geraet_abziehen(struct usb_geraet* g);

/* Index eines Eintrags in der Geraeteliste (-1, falls g nicht daraus stammt). */
int  usb_geraet_index(const struct usb_geraet* g);

/* Alle Root-Hub-Ports des aktiven Controllers durchgehen, verbundene
 * Geraete zuruecksetzen und enumerieren (Port-Reset -> Adresse 0 ->
 * Device-Descriptor -> Adresse vergeben -> Konfiguration lesen ->
 * Konfiguration setzen, siehe Plan-Abschnitt 4). */
void usb_init(void);
int  usb_hc_ist_xhci(void);   /* aktiver Host-Controller-Treiber ist xHCI (UAS braucht ihn) */

int usb_geraete_anzahl(void);

/* TEMPORAERE DIAGNOSE (Hardware-Test ohne serielle Konsole) — siehe
 * Kommentar bei den zugehoerigen statischen Variablen in usb.c. */
int usb_diagnose_anzahl_ports(void);
uint32_t usb_diagnose_verbunden_maske(void);
uint32_t usb_diagnose_nach_reset_maske(void);
uint32_t usb_diagnose_enumeriert_versucht_maske(void);
uint32_t usb_diagnose_enumeriert_erfolg_maske(void);
struct usb_geraet* usb_geraet_get(int index);

/* Geraet anhand seiner vergebenen Adresse finden — fuer usb_hub.c,
 * um an die eigenen hc_slot_intern/route_string/root_hub_port/
 * highspeed-Angaben eines bereits enumerierten Hubs heranzukommen
 * (wird als TT-/Route-Basis fuer dessen Kinder gebraucht). NULL, wenn
 * keine passende Adresse gefunden wurde. */
struct usb_geraet* usb_geraet_finden(uint8_t adresse);

/* Naechste freie USB-Adresse reservieren, ohne sie schon zu benutzen
 * — fuer usb_hub.c: ein Hub-Kind durchlaeuft kein "Adresse 0", die
 * Adresse muss also VOR dem eigentlichen Adressierungsversuch
 * feststehen (siehe usb_hc_ops-Kommentar zu hub_kind_adressieren()). */
uint8_t usb_naechste_adresse_reservieren(void);

/* Ab "Adresse ist schon vergeben, max_paketgroesse0 ist schon
 * bekannt" weiterenumerieren: Konfigurations-Deskriptor lesen,
 * Konfiguration aktivieren, bei HID auf Boot-Protocol umschalten,
 * Geraet eintragen, Interrupt-Endpunkt einrichten. Genau der Teil von
 * usb_geraet_enumerieren(), der fuer Root-Port- UND Hub-Geraete
 * gleichermassen gilt (siehe usb_hub.c) — der Unterschied sitzt nur
 * VOR diesem Punkt (wie die Adresse ueberhaupt zustande kam). Traegt
 * zusaetzlich hc_slot_intern/route_string/root_hub_port/highspeed in
 * den neuen usb_geraet-Eintrag ein (fuer den Fall, dass DIESES
 * Geraet selbst wieder ein Hub ist). Gibt den neuen Eintrag zurueck,
 * oder NULL bei Fehler (Eintrag wurde dann nicht angelegt). */
struct usb_geraet* usb_geraet_enumerieren_bei_adresse(
    uint8_t adresse, uint8_t max_paketgroesse0,
    int lowspeed, int highspeed,
    int hc_slot_intern, uint32_t route_string, int route_tiefe, int root_hub_port);

/* Fuer usb_hid.c: neuesten Bericht des Interrupt-Endpunkts eines
 * Geraets abholen. Kapselt den usb_hc_ops-Aufruf, damit usb_hid.c
 * nicht selbst mit dem Host-Controller reden muss. Rueckgabe wie
 * interrupt_bericht_abholen() oben; -1 auch, wenn das Geraet keinen
 * eingerichteten Interrupt-Endpunkt hat. */
int usb_bericht_abholen(struct usb_geraet* g, void* puffer, uint16_t max_laenge);

/* Fuer usb_msc.c: Bulk-Transfer ueber einen bereits eingerichteten
 * Bulk-Endpunkt. Kapselt denselben Nullpointer-Check wie
 * usb_control_transfer() oben. Rueckgabe wie
 * usb_hc_ops.bulk_transfer(); -1, wenn der Host-Controller keine
 * Bulk-Endpunkte kann (uhci.c aktuell) oder das Geraet keinen
 * eingerichteten Bulk-Endpunkt hat. */
int usb_bulk_transfer(struct usb_geraet* g, uint8_t ep_adresse,
                      void* daten, uint32_t laenge, int richtung_in);

/* Ruhezustand (S3): alle Geraete abziehen / nach dem Aufwachen neu erkennen lassen. */
void usb_s3_ruhen(void);
void usb_s3_neu_erkennen(void);
/* Diagnose (Nov 2026, Hot-Plug/Standby auf echter Hardware): Klartextzeilen zum USB-Zustand; dieselben Zeilen
 * schreibt usb_hotplug_tick() nach jeder Aenderung und nach dem Aufwachen nach C:\WIN95OS\USB.log. */
void usb_zustand_zeilen(void (*zeile)(const char*));

#endif /* USB_H */
