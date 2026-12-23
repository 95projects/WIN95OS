/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "xhci.h"
#include "acpi_power.h"
#include "pci.h"
#include "dma.h"
#include "timer.h"
#include "string.h"
#include "serial.h"
#include "vmm.h"
#include "console.h"
#include "io.h"
#include "aml.h"
#include "aml_exec.h"

/*
 * ─── Testschalter fuer den naechsten Hardware-Bootlog ───
 *
 * Sechs unabhaengige Fix-Kandidaten fuer die beiden bekannten Real-
 * Hardware-Bugs (siehe XHCI_REAL_HARDWARE_BUG.md). Jeder einzeln auf
 * 0/1 schaltbar, damit sich pro Boot gezielt zuordnen laesst, WELCHER
 * Fix (falls ueberhaupt) etwas bewirkt, statt nur "irgendwas hat sich
 * getan" zu wissen:
 *
 *   XHCI_FIX_BIOS_SMI       — USBLEGCTLSTS-Clear beim BIOS-Handoff
 *                             (Bug-A-Kandidat: MFINDEX zaehlt nicht)
 *   XHCI_FIX_EP0_RING_RESET — Software-Ringzeiger nach Address Device
 *                             zuruecksetzen (Bug-B-Kandidat: Address
 *                             Device schlaegt fehl) — STAND 06.09.:
 *                             auf Intel wirksam beobachtet ("USB-
 *                             Geraete leuchten"), siehe .md
 *   XHCI_FIX_ERST_ORDER     — bei 1: ERSTBA vor ERDP schreiben; bei 0:
 *                             ERDP vor ERSTBA. BEDEUTUNG GEDREHT
 *                             gegenueber der vorherigen Fassung (Wert
 *                             bleibt 1, aber 1 meint jetzt das
 *                             GEGENTEIL) — NACHDEM echter Linux-
 *                             Kernelquellcode (xhci-mem.c, vom Nutzer
 *                             bereitgestellt) direkt gezeigt hat, dass
 *                             xhci_add_interrupter() ERSTBA VOR ERDP
 *                             schreibt, umgekehrt zur vorherigen
 *                             "Korrektur", die auf Forenlogik zur
 *                             Spezifikationsauslegung beruhte statt auf
 *                             bestaetigt lauffaehigem Treibercode.
 *                             Unbestaetigt auf echter Hardware.
 *   XHCI_FIX_FLR            — PCIe Function-Level-Reset, haerter als
 *                             der Power-Zyklus (unbestaetigt)
 *   XHCI_FIX_EP_RESET_CMD   — Reset Endpoint Command nach
 *                             fehlgeschlagener BSR-Sondierung (Spec
 *                             4.6.8/4.8.3) — am staerksten hergeleitet,
 *                             passt zu BEIDEN Testsystemen
 *   XHCI_FIX_RESET_DEVICE_CMD — Reset Device Command (Slot-Ebene)
 *                             zwischen BSR-Sondierung und echter
 *                             Adressvergabe, direkt aus einem echten
 *                             Linux-dmesg-Mitschnitt auf genau dieser
 *                             Hardware abgeschaut
 *
 * XHCI_FIX_PORTSC_NEUTRAL (NEU, 24.09.) -- PORTSC nie roh zurueck-
 *                             schreiben: nur RO/RWS-Bits (Linux'
 *                             xhci_port_state_to_neutral()) bleiben
 *                             erhalten. Vorher wurde beim Quittieren
 *                             des Reset-Abschlusses ein Wert MIT PP=0
 *                             geschrieben -- schaltet auf Controllern
 *                             mit Port Power Control den Port und
 *                             damit das Geraet stromlos, direkt nach
 *                             dem Reset. In QEMU unsichtbar.
 *
 * XHCI_MEHRERE_CONTROLLER (NEU, 24.09.) -- ALLE xHCI-Controller
 *                             hochfahren statt nur den ersten, der
 *                             anlaeuft. 0 = altes Verhalten (nur der
 *                             erste). Noetig, wenn Tastatur/Maus an
 *                             einem anderen Controller haengen als
 *                             Massenspeicher/Hub (AM5-Boards). Die
 *                             uebrigen Controller sind auf dem
 *                             B850 Pro-A noch NIE hochgefahren worden
 *                             -- bei einem Haenger dieses Flag zuerst
 *                             auf 0 setzen.
 *
 * Alle stehen aktuell auf 1 (alle Fixes aktiv). Fuer isolierte
 * Testlaeufe die jeweils anderen auf 0 setzen und neu bauen.
 */
#define XHCI_MEHRERE_CONTROLLER 1
#define XHCI_FIX_PORTSC_NEUTRAL 1
#define XHCI_FIX_BIOS_SMI       1
#define XHCI_FIX_EP0_RING_RESET 1
#define XHCI_FIX_ERST_ORDER     1
#define XHCI_FIX_FLR            1   /* neu: PCIe Function-Level-Reset,
                                     * haerter als der Power-Zyklus,
                                     * noch unbestaetigt */
#define XHCI_FIX_EP_RESET_CMD   1   /* neu: Reset Endpoint Command nach
                                     * fehlgeschlagener BSR-Sondierung
                                     * (Spec 4.6.8/4.8.3) — noch
                                     * unbestaetigt, aber am staerksten
                                     * hergeleitet: passt zu BEIDEN
                                     * Testsystemen (Bug B ist ja
                                     * herstellerunabhaengig) */
#define XHCI_FIX_RESET_DEVICE_CMD 1  /* neu: Reset Device Command
                                      * (Slot-Ebene) zwischen BSR-
                                      * Sondierung und echter
                                      * Adressvergabe — direkt aus einem
                                      * echten Linux-dmesg-Mitschnitt auf
                                      * genau dieser Hardware
                                      * abgeschaut, siehe
                                      * XHCI_REAL_HARDWARE_BUG.md */

/*
 * Siehe xhci.h. Register-Layout, TRB-Format und der Slot/Kontext-
 * Mechanismus folgen der offiziellen xHCI-Spezifikation (Intel) —
 * stabiler Industriestandard, hier aus Fachwissen umgesetzt statt
 * nachgeschlagen, genau wie bei uhci.c.
 *
 * ─── Grobe Architektur ───
 *
 * Capability-Register (read-only) am MMIO-Basiszeiger beschreiben,
 * wo die Operational-, Runtime- und Doorbell-Register liegen.
 * Operational-Register starten/stoppen den Controller und zeigen auf
 * die Ring-Strukturen. Alles laeuft ueber TRBs (Transfer Request
 * Blocks, 16 Byte): der Command-Ring nimmt Befehle entgegen (Slot
 * anlegen, Geraet adressieren, ...), der Event-Ring meldet
 * Ergebnisse zurueck, und jeder Endpunkt hat seinen eigenen Transfer-
 * Ring fuer die eigentlichen Datenuebertragungen.
 */

/* ─── Capability-Register (Offsets ab MMIO-Basis) ─── */
#define XHCI_CAPLENGTH   0x00   /* u8 */
#define XHCI_HCIVERSION  0x02   /* u16 */
#define XHCI_HCSPARAMS1  0x04   /* u32 */
#define XHCI_HCSPARAMS2  0x08   /* u32 */
#define XHCI_HCCPARAMS1  0x10   /* u32 */
#define XHCI_DBOFF       0x14   /* u32 */
#define XHCI_RTSOFF      0x18   /* u32 */

/* ─── Operational-Register (Offsets ab Operational-Basis =
 * MMIO-Basis + CAPLENGTH) ─── */
#define XHCI_USBCMD   0x00   /* u32 */
#define XHCI_USBSTS   0x04   /* u32 */
#define XHCI_PAGESIZE 0x08   /* u32 */
#define XHCI_DNCTRL   0x14   /* u32 */
#define XHCI_CRCR     0x18   /* u64 */
#define XHCI_DCBAAP   0x30   /* u64 */
#define XHCI_CONFIG   0x38   /* u32 */
#define XHCI_PORTSC_BASE 0x400   /* je Port 0x10 Byte */

#define XHCI_CMD_RUN     (1u << 0)
#define XHCI_CMD_PM_INDEX (1u << 11)   /* MFINDEX Power Management —
                                        * 1 erlaubt der Hardware, den
                                        * Mikroframe-Zaehler (und damit
                                        * die Busaktivitaet/SOF) zu
                                        * stoppen, sobald sie Ports als
                                        * getrennt/deaktiviert/ohne
                                        * Strom wahrnimmt — was waehrend
                                        * unserer Reset-Versuche
                                        * woertlich staendig der Fall
                                        * ist. Wir setzen es nie, die
                                        * Firmware koennte es aber auf
                                        * 1 hinterlassen haben. */
#define XHCI_CMD_HCRESET (1u << 1)
#define XHCI_CMD_INTE    (1u << 2)   /* nicht gesetzt — wir pollen, siehe xhci.h */
#define XHCI_IMAN_IE     (1u << 1)   /* Interrupter-0-eigenes Enable-Bit —
                                      * getrennt vom globalen INTE oben.
                                      * xHCI-Spezifikation 4.2 verlangt
                                      * beide VOR dem Setzen von RS,
                                      * unabhaengig davon, ob man echte
                                      * Interrupts je bedient — manche
                                      * reale Controller (dokumentiert:
                                      * ASM2142) initialisieren sich
                                      * sonst nicht vollstaendig. */

#define XHCI_STS_HALTED       (1u << 0)
#define XHCI_STS_CNR          (1u << 11)   /* Controller Not Ready */

#define XHCI_PORTSC_CCS   (1u << 0)   /* Current Connect Status */
#define XHCI_PORTSC_PED   (1u << 1)   /* Port Enabled */
#define XHCI_PORTSC_PR    (1u << 4)   /* Port Reset */
#define XHCI_PORTSC_PP    (1u << 9)   /* Port Power */
#define XHCI_PORTSC_PRC   (1u << 21)  /* Port Reset Change */
#define XHCI_PORTSC_WRC   (1u << 19)  /* Warm Port Reset Change — Abschluss
                                       * eines WARM Resets (SuperSpeed-Ports),
                                       * Gegenstueck zu PRC beim Hot Reset */
#define XHCI_PORTSC_WPR   (1u << 31)  /* Warm Port Reset ausloesen —
                                       * Gegenstueck zu PR (Bit 4) fuer
                                       * SuperSpeed-Ports, siehe xHCI-Spez.
                                       * Abschnitt 4.19.5.1 */
#define XHCI_PORTSC_CSC   (1u << 17)  /* Connect Status Change */
#define XHCI_PORTSC_SPEED_SHIFT 10
#define XHCI_PORTSC_SPEED_MASK  0xF
/* Aenderungs-Bits (Write-1-to-clear) — beim Zurueckschreiben eines
 * gelesenen PORTSC-Werts NICHT versehentlich mitschreiben, sonst
 * werden sie ungewollt geloescht. Siehe portsc_schreiben_ohne_wc(). */
#define XHCI_PORTSC_WC_MASK ((1u<<17)|(1u<<18)|(1u<<19)|(1u<<20)|(1u<<21)|(1u<<22)|(1u<<23))

/* Bits, die beim Read-Modify-Write von PORTSC erhalten bleiben duerfen:
 * RO (CCS, OCA, Speed, DR) + RWS (PLS 8:5, PP 9, PIC 15:14, Wake-Enables
 * 27:25) -- entspricht Linux' XHCI_PORT_RO | XHCI_PORT_RWS in
 * xhci_port_state_to_neutral(). Ausdruecklich NICHT enthalten:
 *   Bit 1  PED  -- RW1C, eine gelesene 1 zurueckzuschreiben DEAKTIVIERT den Port
 *   Bit 4  PR   -- Reset erneut anstossen
 *   Bit 16 LWS  -- Link-State-Write-Strobe
 *   Bit 17-23   -- Aenderungsbits (RW1C)
 *   Bit 31 WPR  -- Warm Reset */
#define XHCI_PORTSC_NEUTRAL_MASK \
    ((1u<<0)|(1u<<3)|(0xFu<<10)|(1u<<30) | (0xFu<<5)|(1u<<9)|(3u<<14)|(7u<<25))

/* Port-Geschwindigkeits-Codes (PORTSC Bits 13:10) */
#define XHCI_SPEED_FULL  1
#define XHCI_SPEED_LOW   2
#define XHCI_SPEED_HIGH  3
#define XHCI_SPEED_SUPER 4

/* ─── Runtime-Register (Offsets ab RTSOFF) ─── */
#define XHCI_RT_IR0 0x20   /* erstes (einzig genutztes) Interrupter-Register-Set */
#define XHCI_IR_ERSTSZ 0x08   /* u32, relativ zu XHCI_RT_IR0 */
#define XHCI_IR_ERSTBA 0x10   /* u64 */
#define XHCI_IR_ERDP   0x18   /* u64 */

/* ─── TRB (16 Byte) ─── */
struct xhci_trb {
    uint32_t parameter_lo;
    uint32_t parameter_hi;
    uint32_t status;
    uint32_t control;
};

#define TRB_CYCLE (1u << 0)
#define TRB_IOC   (1u << 5)   /* Interrupt On Completion */
#define TRB_TYPE_SHIFT 10
#define TRB_TYPE_MASK  0x3F

#define TRB_TYPE_NORMAL          1
#define TRB_TYPE_SETUP_STAGE     2
#define TRB_TYPE_DATA_STAGE      3
#define TRB_TYPE_STATUS_STAGE    4
#define TRB_TYPE_LINK            6
#define TRB_TYPE_ENABLE_SLOT_CMD 9
#define TRB_TYPE_DISABLE_SLOT_CMD 10   /* xHCI-Spezifikation 4.6.5: die
                                        * vorgeschriebene Erholung nach
                                        * einem "USB Transaction Error"
                                        * bei Address Device — Slot
                                        * verwerfen, frisch neu
                                        * anfordern, nochmal versuchen. */
#define TRB_TYPE_ADDRESS_DEV_CMD 11
#define TRB_ADDRESS_DEV_BSR (1u << 9)   /* Block Set Address Request —
                                         * richtet EP0 unter Default-
                                         * Adresse 0 ein, OHNE echtes
                                         * SET_ADDRESS auf dem Draht.
                                         * Siehe Kommentar bei
                                         * control_transfer_kern(). */
#define TRB_TYPE_CONFIGURE_EP_CMD 12
#define TRB_TYPE_EVALUATE_CTX_CMD 13
#define TRB_TYPE_RESET_EP_CMD     14   /* xHCI-Spezifikation 4.6.8: nach
                                        * einem Transfer-Fehler (u.a.
                                        * "USB Transaction Error")
                                        * haelt der Endpunkt automatisch
                                        * an (Halted, Spec 4.8.3) — der
                                        * naechste Transferversuch auf
                                        * demselben Endpunkt schlaegt
                                        * sonst ebenfalls fehl, bis das
                                        * hier den Halt ausdruecklich
                                        * aufloest. */
#define TRB_TYPE_SET_TR_DEQUEUE_CMD 16   /* xHCI-Spezifikation 4.6.10 —
                                          * nach Reset Endpoint noetig,
                                          * damit die Hardware wieder
                                          * denselben Ringplatz erwartet,
                                          * den unser Software-Tracking
                                          * auch annimmt. */
#define TRB_TYPE_RESET_DEVICE_CMD 17    /* xHCI-Spezifikation 4.6.11 —
                                         * SLOT-Ebene, nicht zu
                                         * verwechseln mit Reset Endpoint
                                         * (14, Endpunkt-Ebene). Laut
                                         * echtem Linux-Mitschnitt (siehe
                                         * XHCI_REAL_HARDWARE_BUG.md)
                                         * schickt der echte Treiber das
                                         * IMMER zwischen der BSR-
                                         * Sondierung und der echten
                                         * Adressvergabe — bei uns hat
                                         * dieser Schritt bisher komplett
                                         * gefehlt. */
#define TRB_TYPE_NOOP_CMD        23
#define TRB_TYPE_TRANSFER_EVENT  32
#define TRB_TYPE_CMD_COMPLETE_EVENT 33
#define TRB_TYPE_PORT_STATUS_EVENT  34

#define TRB_COMPLETION_SUCCESS 1
#define TRB_COMPLETION_SHORT_PACKET 13   /* Weniger Bytes angekommen als
                                          * maximal angefragt — bei
                                          * Interrupt-Transfers der
                                          * NORMALFALL (Boot-Protocol-Maus
                                          * schickt 3-4 statt der
                                          * angefragten 8 Byte), kein
                                          * Fehler. Nur bei Control-
                                          * Transfers mit exakt
                                          * angefragter Laenge (siehe
                                          * usb.c) bleibt SUCCESS die
                                          * einzig erwartete Antwort. */

/* Setup-Stage-TRB: Transfer Type liegt in den oberen 2 Bit des
 * Status-Felds (Byte 3) — 0=Kein Datenstadium, 2=OUT, 3=IN. */
#define TRB_TRT_NO_DATA 0
#define TRB_TRT_OUT     2
#define TRB_TRT_IN      3

/* ─── Zustand ─── */


#define XHCI_RING_TRBS 64   /* pro Ring — grosszuegig, jeder Ring passt in eine Seite */
#define XHCI_EVENT_TRBS 4096 /* Event-Ring: 64 KB (war 64 TRBs) — Isochron-IN meldet bis zu 8000 Events/s, je mehr Platz desto laenger darf das Abholen dauern */
#define XHCI_ISO_TRBS 256   /* Isochron-IN-Ring (Kamera): ganze Seite, 255 nutzbare Plaetze */


/* ─── Mehrere gleichzeitige Geraete (bis zu XHCI_MAX_GERAETE) ───
 *
 * Vorher: einzelne Variablen fuer genau ein Geraet. Jetzt ein Array,
 * durchsucht per USB-Adresse (fuer control_transfer-Aufrufe) bzw. per
 * "gerade in Enumeration" (fuer die Adresse-0-Sonderfaelle waehrend
 * SET_ADDRESS noch nicht passiert ist). xHCI-Slot-IDs sind NICHT
 * zwangslaeufig klein/fortlaufend (die Hardware vergibt sie), daher
 * eine eigene Zuordnungstabelle statt Slot-ID direkt als Index zu
 * benutzen. */
#define XHCI_MAX_GERAETE 8   /* war 3 — reichte nicht mehr, sobald ein
                              * Hub mit mehreren Kindern dazukommt (der
                              * Hub selbst zaehlt auch als ein Geraet),
                              * siehe usb_hub.c */

/* Isochroner Eingabe-Endpunkt (Kamera/Mikrofon, uvc.c): eigener Ring (255 Plaetze) + Pufferbereich, ein Paket
 * (= ein Service-Intervall) je TRB, Abschluss-Event je TRB. Je Geraet bis zu XHCI_IIN_MAX Endpunkte. */
#define XHCI_IIN_MAX 2
struct xhci_iin {
    struct xhci_trb* ring;
    int index, cycle;
    uint8_t dci;                     /* 0 = frei */
    int konf;                        /* Endpunkt ist beim Controller angemeldet */
    uint8_t* puffer;
    uint32_t puffer_gr;
    uint32_t slot_gr;                /* Bytes je Platz (auf 64 aufgerundet) */
    uint32_t trb_len;                /* angeforderte Bytes je TRB */
    uint16_t mps;
    uint8_t burst;
    uint8_t ss;
    int kopf;                        /* naechster auszulesender Platz */
    int gestartet, leer;
    uint16_t len[256];
    uint8_t code[256];
    uint8_t flag[256];               /* 1 = Event fuer diesen Platz eingetroffen */
};

#define XHCI_BULK_X_MAX 4   /* zusaetzliche Bulk-Endpunkte je Geraet (neben dem Hauptpaar) */
struct xhci_geraet {
    int aktiv;                       /* 0 = freier Platz */
    int slot;                        /* von Enable Slot vergeben */
    struct xhci_trb* ep0_ring;
    int ep0_ring_index;
    int ep0_ring_cycle;
    uint8_t* eingabe_kontext;        /* fuer Evaluate-Context-Nachtrag */
    uint8_t max_paketgroesse;        /* was gerade im Endpunkt-Kontext steht */
    uint8_t adresse;                 /* 0 = noch nicht per SET_ADDRESS vergeben */

    /* ─── Interrupt-Endpunkt (Tastatur-/Maus-Berichte) ───
     * Eigener kleiner Ring, unabhaengig vom EP0-Ring. Hardware laeuft
     * ihn nach dem Einrichten selbststaendig ab (periodisches Abfragen
     * ist genau der Sinn von Interrupt-Endpunkten bei xHCI) — kein
     * erneutes Doorbell-Laeuten pro Bericht noetig. */
    struct xhci_trb* interrupt_ring;
    int interrupt_bericht_index;     /* naechste abzuholende Ringposition */
    uint8_t interrupt_dci;           /* Endpunkt-Index fuer die Doorbell */
    uint8_t interrupt_klingeln;      /* 1 = Plaetze wurden nachgelegt, Doorbell nach dem Durchgang klingeln */
#define XHCI_INTERRUPT_RING_TRBS 64  /* 63 nutzbare Plaetze + 1 Link-TRB.
                                      * War vorher 8 (7 nutzbar) -- siehe
                                      * fremdes_event_weiterleiten() fuer
                                      * den vollen Hintergrund: der
                                      * Realhardware-Test vom 25.09. zeigte,
                                      * dass selbst mit dem dort behobenen
                                      * Link-TRB-Timing-Fix (Cycle-Bit schon
                                      * ab dem ERSTEN statt erst beim
                                      * LETZTEN Platz jeder Runde aktuell
                                      * gehalten) die Maus nach ca. 10
                                      * Sekunden statt vorher 2 Sekunden
                                      * einfror -- Verbesserung, aber kein
                                      * vollstaendiger Fix: das
                                      * Hauptschleifen-Polling-Modell dieses
                                      * Systems (kein echter IRQ-Handler)
                                      * kann bei einem einzelnen laengeren
                                      * Hauptschleifen-Stocken (Rendering,
                                      * Dateisystem, o.ae.) immer noch
                                      * laenger brauchen als eine volle
                                      * Ringladung echter Mausberichte, egal
                                      * wie frueh das Link-TRB reaktiv
                                      * aktualisiert wird -- das Zeitfenster
                                      * fuers Wettrennen existiert
                                      * grundsaetzlich immer, es sei denn,
                                      * der Ring braucht viel laenger, bis
                                      * er überhaupt eine volle Runde
                                      * schafft. 8x mehr Plaetze heisst 8x
                                      * mehr Zeit zwischen zwei Link-TRB-
                                      * Ueberquerungen -- macht das Rennen
                                      * nicht unmoeglich, aber deutlich
                                      * unwahrscheinlicher (ein
                                      * Hauptschleifen-Stocken muesste jetzt
                                      * laenger dauern als 63 statt 7
                                      * Berichte, um noch zuzuschlagen). */
#define XHCI_INTERRUPT_BERICHT_MAX 64 /* Puffer je Bericht: Boot-Protocol-Tastatur (8) und Maus (3-4),
                                      * Bluetooth-Events (bis zu einem Paket von 64) */
    uint8_t interrupt_puffer[XHCI_INTERRUPT_RING_TRBS - 1][XHCI_INTERRUPT_BERICHT_MAX] __attribute__((aligned(64)));

    /* ─── Warteschlange fertiger Berichte ───
     * Vorher: ein einzelner "letzter Bericht"-Puffer, den jedes neue
     * Event einfach ueberschrieben hat. Kamen zwischen zwei Aufrufen
     * von usb_hid_poll() (Haupt-Schleife, kein echter Interrupt) mehrere
     * Mausbewegungs-Berichte rein, ging dadurch der grosse Teil der
     * tatsaechlichen Bewegung verloren — nur der letzte Bericht kam je
     * an. Sichtbar als "USB-Maus fuehlt sich viel langsamer an als
     * PS/2" (PS/2 verarbeitet dagegen jedes Paket sofort im echten
     * IRQ-Handler, akkumuliert also verlustfrei). Jetzt: richtige
     * kleine Warteschlange, Tiefe = Ringtiefe (mehr kann zwischen zwei
     * Polls ohnehin nie anstehen) — usb_hid.c holt jeden Bericht
     * einzeln ab, genau wie PS/2 jedes Paket einzeln verarbeitet. */
#define XHCI_BERICHT_WARTESCHLANGE_TIEFE (XHCI_INTERRUPT_RING_TRBS - 1)
    uint8_t berichte_warteschlange[XHCI_BERICHT_WARTESCHLANGE_TIEFE][XHCI_INTERRUPT_BERICHT_MAX];
    uint8_t berichte_laenge[XHCI_BERICHT_WARTESCHLANGE_TIEFE];
    uint8_t interrupt_trb_laenge;     /* TRB-Laenge des Interrupt-Rings: 8 (wie immer), bei Endpunkten mit
                                       * max. Paketgroesse >8 diese (hoechstens 64) - sonst haengt ein
                                       * volles Paket im TRB fest und wartet auf Fortsetzung */
    int berichte_kopf;                /* naechster abzuholender Eintrag */
    int berichte_anzahl;              /* wie viele gerade warten */

    /* ─── Bulk-Ringe (Mass Storage, usb_msc.c) ───
     * Je ein eigener Ring fuer IN und OUT, unabhaengig von EP0 und dem
     * Interrupt-Ring. Deutlich simpler als EP0 (nur Normal-TRBs, keine
     * Setup/Data/Status-Phasen) — kein eigenes Warteschlangen-System
     * wie beim Interrupt-Ring noetig, da usb_msc_kommando() blockierend
     * aufruft und direkt auf das Completion-Event wartet, statt
     * zwischen zwei Aufrufen mehrere Berichte puffern zu muessen. */
    struct xhci_trb* bulk_in_ring;
    int bulk_in_ring_index;
    int bulk_in_ring_cycle;
    uint8_t bulk_in_dci;
    struct xhci_trb* bulk_out_ring;
    int bulk_out_ring_index;
    int bulk_out_ring_cycle;
    uint8_t bulk_out_dci;

    /* Einmaliger, nicht blockierender Bulk-IN-Empfang (USB-Netzwerk/Bluetooth, usb_net.c):
     * 0 = frei, 1 = laeuft, 2 = fertig (ok), 3 = fertig (Fehler). Rein additiv zu den
     * blockierenden Transfers oben. */
    /* Dez 2026: weitere Bulk-Endpunkte desselben Geraets (Verbundgeraete: Massenspeicher + CDC, Modem mit mehreren
     * seriellen Schnittstellen). Das erste Paar je Richtung bleibt der Hauptweg (die Felder bulk_in_ und bulk_out_), jeder weitere
     * Endpunkt bekommt hier einen eigenen Ring und wird ueber seine Endpunktadresse gefunden. */
    struct { struct xhci_trb* ring; int index; int cycle; uint8_t dci; } bulk_x[XHCI_BULK_X_MAX];
    /* Einmalige Bulk-IN-Empfaenge: je Endpunkt ein eigener Zustand, damit ein Geraet mit mehreren Anschluessen
     * (Modem: AT und Gespraechston) gleichzeitig empfangen kann. dci == 0 = Platz frei. */
    struct xhci_bulk_async {
        uint8_t dci;
        volatile int zustand;          /* 0 = frei, 1 = laeuft, 2 = fertig, 3 = Fehler */
        uint64_t trb_phys;
        uint32_t angefragt, ist;
    } async_in[1 + XHCI_BULK_X_MAX];

    /* Isochroner Ausgabe-Endpunkt (USB-Audio, usb_audio.c): eigener Ring + Pufferbereich,
     * je ein Paket (= ein Frame) pro TRB. Rein additiv. */
    struct xhci_trb* iso_ring;
    int iso_index, iso_cycle;
    uint8_t iso_dci;
    uint8_t* iso_puffer;
    uint32_t iso_slot_gr;            /* Bytes je TRB-Platz im Pufferbereich */
    int iso_fertig;                  /* naechster noch nicht abgeschlossener Platz */
    int iso_ausstehend;              /* eingereichte, noch nicht abgeschlossene Pakete */
    uint32_t iso_frame;              /* Frame-ID (11 Bit) fuer das naechste Paket */

    struct xhci_iin iin[XHCI_IIN_MAX];   /* Isochrone Eingabe: Kamera-Bild + Kamera-Mikrofon */

    /* Zusaetzliche Bulk-Endpunkte mit optionalen Streams (UAS, Nov 2026): Index in den
     * Ringsatz-Vorrat xhci_sep_vorrat (1-basiert, 0 = keiner). Rein additiv. */
    int sep_satz;
};

/* ═══ Mehrere xHCI-Controller (NEU, 24.09.) ═══════════════════════════
 *
 * Moderne Boards (bestaetigt: AM5 B850 Pro-A mit 4 xHCI-PCI-Funktionen,
 * Chipsatz UND CPU) verteilen die physischen Buchsen auf mehrere
 * Controller. Der gesamte Zustand EINES Controllers steht deshalb in
 * struct xhci_ctrl; `cc` zeigt auf den gerade aktiven.
 *
 * Damit der uebrige, seit Monaten hardware-erprobte Code UNVERAENDERT
 * bleibt, sind die frueheren globalen Variablennamen als Makros auf
 * die Felder des aktiven Controllers definiert (mmio_basis ->
 * cc->s_mmio_basis usw.). Jede oeffentliche Funktion, die von aussen
 * (usb.c, kernel.c) aufgerufen wird, waehlt zuerst den passenden
 * Controller (siehe die Wrapper vor xhci_ops) und ruft dann die
 * unveraenderte Einzel-Controller-Funktion (Suffix _c) auf.
 *
 * ACHTUNG: Feldnamen tragen das Praefix s_, damit die Makros nicht
 * versehentlich Feldzugriffe ("c->s_port_anzahl") umschreiben. */
#define XHCI_MAX_CTRL 8

struct xhci_ctrl {
    uint8_t* s_mmio_basis;
    uint8_t* s_op_basis;
    uint8_t* s_rt_basis;
    uint8_t* s_db_basis;
    uint32_t s_hccparams1;
    int      s_kontext_64byte;   /* CSZ-Bit — 0=32 Byte, 1=64 Byte Kontexte */
    int      s_port_anzahl;
    int      s_max_slots;
    uint64_t* s_dcbaa;
    struct xhci_trb* s_command_ring;
    int      s_command_ring_index;
    int      s_command_ring_cycle;
    struct xhci_trb* s_event_ring;
    int      s_event_ring_index;
    int      s_event_ring_cycle;
    struct xhci_trb* s_event_ring_segment_tabelle;
    struct xhci_geraet s_geraete[XHCI_MAX_GERAETE];
    int      s_enumeration_platz;
    uint32_t s_superspeed_port_maske;

    /* Bezug zum USB-Kern: Root-Ports werden dort als EINE
     * durchnummerierte Liste gefuehrt (virtuelle Ports). Der erste
     * Port dieses Controllers hat die virtuelle Nummer s_port_basis. */
    int      s_port_basis;
    uint32_t s_ccs_maske;        /* Ports mit angeschlossenem Geraet (lokal) */

    /* Diagnose (frueher globale letzte_diagnose_*-Variablen) */
    uint32_t s_d_mfindex_1, s_d_mfindex_2, s_d_mfindex_roh;
    uint64_t s_d_mmio_phys;
    uint32_t s_d_rtsoff;
    int      s_d_msix_aktiviert;
    int      s_d_power_cycle;
    uint32_t s_d_reg_usbcmd, s_d_reg_usbsts, s_d_reg_config, s_d_reg_iman;
    int      s_d_reset_fertig;
    int      s_d_bios_handoff_timeout;
    uint32_t s_d_reset_abschluss_gesehen_maske;
    uint32_t s_d_reset_portsc[32];
    int      s_d_bringup_code[32];
    uint32_t s_d_bringup_status[32];
    int      s_d_bsr_code[32];
    int      s_d_sonde_ergebnis[32];
    int      s_d_sonde_completion[32];
    uint32_t s_d_portsc_nach_versuch[32];
    uint8_t  s_d_bus, s_d_device, s_d_function;
    uint16_t s_d_vendor_id, s_d_device_id;
};

static struct xhci_ctrl ctrl_pool[XHCI_MAX_CTRL];
static int ctrl_anzahl = 0;
static struct xhci_ctrl* cc = &ctrl_pool[0];
/* Der Controller, dessen Root-Port zuletzt zurueckgesetzt wurde — dort
 * laeuft gerade die Enumeration (USB-Adresse 0). */
static struct xhci_ctrl* enum_ctrl = 0;
/* Waehrend des Hochfahrens weiterer Controller keine 6-s-Pausen. */
static int xhci_pausen_unterdruecken = 0;
/* 1 = Diagnose gewuenscht (Startprotokoll / Erweiterter Start / kein USB-Geraet gefunden): erst dann warten die xhci_debug_pause()-Stellen. */
int xhci_diagnose_modus = 0;

#define mmio_basis        (cc->s_mmio_basis)
#define op_basis          (cc->s_op_basis)
#define rt_basis          (cc->s_rt_basis)
#define db_basis          (cc->s_db_basis)
#define hccparams1        (cc->s_hccparams1)
#define kontext_64byte    (cc->s_kontext_64byte)
#define port_anzahl       (cc->s_port_anzahl)
#define max_slots         (cc->s_max_slots)
#define dcbaa             (cc->s_dcbaa)
#define command_ring      (cc->s_command_ring)
#define command_ring_index (cc->s_command_ring_index)
#define command_ring_cycle (cc->s_command_ring_cycle)
#define event_ring        (cc->s_event_ring)
#define event_ring_index  (cc->s_event_ring_index)
#define event_ring_cycle  (cc->s_event_ring_cycle)
#define event_ring_segment_tabelle (cc->s_event_ring_segment_tabelle)
#define geraete           (cc->s_geraete)
#define enumeration_platz (cc->s_enumeration_platz)
#define superspeed_port_maske (cc->s_superspeed_port_maske)
#define letzte_diagnose_mfindex_1   (cc->s_d_mfindex_1)
#define letzte_diagnose_mfindex_2   (cc->s_d_mfindex_2)
#define letzte_diagnose_mfindex_roh (cc->s_d_mfindex_roh)
#define letzte_diagnose_mmio_phys   (cc->s_d_mmio_phys)
#define letzte_diagnose_rtsoff      (cc->s_d_rtsoff)
#define letzte_diagnose_msix_aktiviert (cc->s_d_msix_aktiviert)
#define letzte_diagnose_power_cycle (cc->s_d_power_cycle)
#define letzte_diagnose_reg_usbcmd  (cc->s_d_reg_usbcmd)
#define letzte_diagnose_reg_usbsts  (cc->s_d_reg_usbsts)
#define letzte_diagnose_reg_config  (cc->s_d_reg_config)
#define letzte_diagnose_reg_iman    (cc->s_d_reg_iman)
#define letzte_diagnose_reset_fertig (cc->s_d_reset_fertig)
#define letzte_diagnose_bios_handoff_timeout (cc->s_d_bios_handoff_timeout)
#define letzte_diagnose_reset_abschluss_gesehen_maske (cc->s_d_reset_abschluss_gesehen_maske)
#define letzte_diagnose_reset_portsc (cc->s_d_reset_portsc)
#define letzte_diagnose_bringup_code (cc->s_d_bringup_code)
#define letzte_diagnose_bringup_status (cc->s_d_bringup_status)
#define letzte_diagnose_bsr_code    (cc->s_d_bsr_code)
#define letzte_diagnose_sonde_ergebnis (cc->s_d_sonde_ergebnis)
#define letzte_diagnose_sonde_completion (cc->s_d_sonde_completion)
#define letzte_diagnose_portsc_nach_versuch (cc->s_d_portsc_nach_versuch)
#define letzte_diagnose_bus         (cc->s_d_bus)
#define letzte_diagnose_device      (cc->s_d_device)
#define letzte_diagnose_function    (cc->s_d_function)
#define letzte_diagnose_vendor_id   (cc->s_d_vendor_id)
#define letzte_diagnose_device_id   (cc->s_d_device_id)

/* Welcher Array-Platz gerade "bei Adresse 0" angesprochen wird —
 * gesetzt beim Port-Reset, bevor usb.c ueberhaupt SET_ADDRESS
 * schickt. usb.c enumeriert Ports nacheinander (nie gleichzeitig),
 * es gibt also immer hoechstens EIN Geraet "in Enumeration". Nach
 * SET_ADDRESS bleibt der Platz weiter aktiv (jetzt unter der neuen
 * Adresse auffindbar), nur dieser Merker wird wieder auf -1 gesetzt. */

static struct xhci_geraet* geraet_finden(uint8_t adresse) {
    if (adresse == 0) {
        if (enumeration_platz < 0) return 0;
        return &geraete[enumeration_platz];
    }
    for (int i = 0; i < XHCI_MAX_GERAETE; i++) {
        if (geraete[i].aktiv && geraete[i].adresse == adresse) return &geraete[i];
    }
    return 0;
}

static int freien_geraeteplatz_finden(void) {
    for (int i = 0; i < XHCI_MAX_GERAETE; i++) {
        if (!geraete[i].aktiv) return i;
    }
    return -1;
}

/* ─── Register-Zugriff ─── */
static uint32_t mmio_r32(uint8_t* basis, uint32_t off) {
    return *(volatile uint32_t*)(basis + off);
}

/* Anhalten und auf einen Tastendruck warten, bevor's weitergeht — nur
 * fuer den detaillierten xHCI-Debug-Log gedacht (siehe
 * XHCI_REAL_HARDWARE_BUG.md), damit auf echter Hardware ohne
 * COM-Port genug Zeit zum Fotografieren des Bildschirms bleibt, statt
 * dass alles in Sekundenbruchteilen durchlaeuft und oben rausscrollt.
 *
 * WICHTIG: reines Register-Polling auf dem PS/2-Status-Port (0x64),
 * KEIN Aufruf von keyboard_wait_char()/keyboard_getchar() — jene
 * warten auf den IRQ-befuellten Tastatur-Puffer, aber xhci_init()
 * laeuft komplett vor sti() (siehe Begruendung bei busy_delay() in
 * uhci.c). Mit deaktivierten Interrupts wuerde ein "hlt" auf den
 * naechsten IRQ dort fuer immer haengen bleiben — Interrupts kommen ja
 * nie an. Deswegen hier bewusst eigenstaendig und interruptfrei. */
void xhci_debug_pause(const char* hinweis) {
    if (!console_ist_bereit()) return;
    if (xhci_pausen_unterdruecken) return;
    if (!xhci_diagnose_modus) return;   /* Normalstart: nie warten */
    console_print(hinweis);
    console_print(" [Taste druecken oder ~6s warten...]\n");

    /* Eventuell schon vorher aufgelaufene Tastendruecke verwerfen —
     * mit Zeitlimit! Ohne das koennte diese Schleife fuer immer
     * haengen, falls das Status-Bit aus irgendeinem Grund dauerhaft
     * gesetzt bleibt (z.B. nachkommende Mausdaten). */
    for (int flush = 0; flush < 1000 && (inb(0x64) & 0x01); flush++) {
        inb(0x60);
    }

    /* Tastendruck ODER Timeout, je nachdem was zuerst eintritt. Ein
     * PS/2-Polling allein hat sich als nicht zuverlaessig erwiesen —
     * moeglicherweise, weil eine echte USB-Tastatur bis eben ueber
     * BIOS/SMM-Legacy-Emulation als "PS/2" lief, und genau unser
     * eigener BIOS-Handoff (mitten in xhci_init(), VOR dieser Pause)
     * dem BIOS die Kontrolle ueber den xHCI-Controller entzogen und
     * damit die Emulation beendet hat. Die feste Wartezeit macht die
     * Pause unabhaengig davon in jedem Fall zuverlaessig. */
    for (int schritt = 0; schritt < 120; schritt++) {   /* 120 * 50ms = 6s */
        if (inb(0x64) & 0x01) {
            inb(0x60);
            return;
        }
        timer_busy_delay_ms(50);
    }
}
static void mmio_w32(uint8_t* basis, uint32_t off, uint32_t wert) {
    *(volatile uint32_t*)(basis + off) = wert;
}
static uint64_t mmio_r64(uint8_t* basis, uint32_t off) {
    uint64_t lo = mmio_r32(basis, off);
    uint64_t hi = mmio_r32(basis, off + 4);
    return lo | (hi << 32);
}
static void mmio_w64(uint8_t* basis, uint32_t off, uint64_t wert) {
    mmio_w32(basis, off, (uint32_t)(wert & 0xFFFFFFFF));
    mmio_w32(basis, off + 4, (uint32_t)(wert >> 32));
}

/* Doorbell klingeln — Schreibzugriff PLUS Rueckleseflush, exakt wie
 * Linux' xhci_ring_cmd_db() ("Flush PCI posted writes"). Hintergrund:
 * ein MMIO-Schreibzugriff auf realer PCIe-Hardware kann als "gepostet"
 * behandelt werden — die CPU bestaetigt ihn sofort, er kann aber noch
 * kurz im PCIe-Fabric haengen, BEVOR er das Geraet wirklich erreicht.
 * Ein anschliessender Lesezugriff auf dasselbe Register erzwingt, dass
 * alle vorherigen geposteten Schreibzugriffe tatsaechlich angekommen
 * sind, bevor er selbst zurueckkehrt — universelles PCIe-Verhalten,
 * das QEMUs synchrone Emulation nie braucht, echte Hardware (jeder
 * Hersteller) aber immer hat. Siehe XHCI_REAL_HARDWARE_BUG.md. */
static void doorbell_klingeln(uint32_t offset, uint32_t wert) {
    mmio_w32(db_basis, offset, wert);
    (void)mmio_r32(db_basis, offset);
}

/* ─── MMIO oberhalb 4 GB abbilden ───
 *
 * Der Bootloader mappt nur die ersten 4 GB unbedingt Identity (siehe
 * boot/bootx64.c) — plus eine Zusatzabbildung fuer den Framebuffer,
 * FALLS der oberhalb 4 GB liegt. Fuer beliebige PCI-BARs gibt es das
 * nicht, weil der Bootloader zu diesem Zeitpunkt noch gar nicht weiss,
 * welche PCI-Geraete es gibt (PCI-Enumeration passiert erst im Kernel,
 * siehe pci.c) — kann er also unmoeglich vorab mappen.
 *
 * Moderne Firmware platziert 64-Bit-faehige BARs oft weit oberhalb
 * 4 GB ("Above 4G Decoding"), um den knappen niedrigen Adressraum fuer
 * 32-Bit-Geraete freizuhalten — genau das beim allerersten Test dieses
 * Treibers so vorgefunden (BAR bei ~768 GB statt unter 4 GB). Deshalb
 * hier: falls die xHCI-MMIO-Adresse oberhalb 4 GB liegt, selbst
 * mappen (Identity: virt == phys, wie im ganzen Projekt ueblich),
 * bevor irgendwas zugegriffen wird. Ohne diese Umsicht waere das ein
 * seitenweise wiederkehrender Absturz bei jedem Geraet mit einer
 * BAR oberhalb 4 GB — nicht nur bei diesem einen Controller. */
#define XHCI_MMIO_MAP_GROESSE 0x20000u   /* 128 KB — grosszuegig, deckt
                                          * Capability-, Operational-,
                                          * Runtime- und Doorbell-
                                          * Register komfortabel ab,
                                          * auch bei vielen Ports/Slots */

static void mmio_bereich_mappen(uint64_t phys_basis, uint64_t groesse) {
    uint64_t start = phys_basis & ~0xFFFULL;
    uint64_t ende = (phys_basis + groesse + 0xFFF) & ~0xFFFULL;
    for (uint64_t addr = start; addr < ende; addr += 0x1000ULL) {
        /* PTE_NOCACHE allein (PCD=1, PWT=0) ergibt nach der Standard-
         * PAT-Tabelle PAT-Index 2 = "UC-" (schwaches Uncacheable) —
         * und UC- DARF von den MTRRs ueberschrieben werden! Wenn die
         * BIOS-MTRRs fuer genau diese kleine Chipsatz-MMIO-Flaeche
         * keinen expliziten UC-Eintrag haben, kann die CPU den
         * Bereich trotz gesetztem PCD-Bit effektiv cachen — und zwar
         * auf JEDER x86-CPU gleich, unabhaengig vom Hersteller (siehe
         * XHCI_REAL_HARDWARE_BUG.md: identisches Verhalten auf AMD
         * UND einem Intel-System von 2018). PCD+PWT zusammen ergibt
         * PAT-Index 3 = echtes, starkes "UC", das MTRRs NICHT mehr
         * ueberschreiben koennen. */
        vmm_map_page(addr, addr, PTE_PRESENT | PTE_WRITABLE | PTE_NOCACHE | PTE_WRITETHROUGH);
    }
}

/* ─── SuperSpeed-Ports ermitteln ───
 *
 * xHCI-Controller mit USB3-Unterstuetzung fassen oft USB2- und
 * USB3(SuperSpeed)-Anschluesse fuer DIESELBE physische Buchse als ZWEI
 * getrennte, durchnummerierte Ports auf (z.B. 9 USB2-Ports + 9
 * USB3-Ports = 18 Ports gesamt) — welcher Bereich welcher ist, steht
 * in "Supported Protocol"-Eintraegen (Capability-ID 2) derselben
 * Extended-Capabilities-Liste wie bei bios_handoff(). SuperSpeed-Ports
 * brauchen beim Reset ein ANDERES Bit (Warm statt Hot Reset, siehe
 * xhci_port_reset_und_aktivieren) — sonst wartet man auf ein
 * Abschluss-Bit (PRC), das fuer diese Ports nie kommt (auf echter
 * Hardware beobachtet: Port blieb nach Hot Reset dauerhaft im
 * Link-State "Disabled", unabhaengig von der Wartezeit). */

static void superspeed_ports_ermitteln(void) {
    superspeed_port_maske = 0;
    uint32_t xecp = (hccparams1 >> 16) & 0xFFFF;
    if (xecp == 0) return;

    uint32_t offset = xecp * 4;
    for (int sicherung = 0; sicherung < 64; sicherung++) {
        if (offset >= XHCI_MMIO_MAP_GROESSE) break;   /* ausserhalb des gemappten Bereichs. WAR 0x8000 — Intel-PCH-xHCI (z.B. 8086:A2AF) legt die Liste bei >= 0x8000 an, dort wurde nie gesucht (kein BIOS-Handoff, keine SS-Port-Erkennung) */
        uint32_t dword0 = mmio_r32(mmio_basis, offset);
        if (dword0 == 0xFFFFFFFFu) break;
        uint8_t cap_id = (uint8_t)(dword0 & 0xFF);

        if (cap_id == 2) {   /* Supported Protocol Capability */
            uint8_t major_rev = (uint8_t)((dword0 >> 24) & 0xFF);
            uint32_t dword2 = mmio_r32(mmio_basis, offset + 8);
            uint8_t port_offset = (uint8_t)(dword2 & 0xFF);        /* 1-basiert */
            uint8_t port_count = (uint8_t)((dword2 >> 8) & 0xFF);
            uint8_t psic = (uint8_t)((dword2 >> 28) & 0xF);   /* Protocol Speed ID Count */

            /* Diagnose: PSIC pruefen und, falls ungleich Null, protokollieren.
             * xHCI-Spezifikation 7.2: ist PSIC != 0, gilt fuer DIESES
             * Protokoll (USB2 oder USB3, siehe major_rev) KEINE der
             * impliziten Standard-Geschwindigkeits-IDs (1=Full,2=Low,
             * 3=High,4=Super) mehr — alle Geschwindigkeiten werden
             * stattdessen ueber eigene PSI-Dwords definiert. Wir gehen
             * bisher IMMER von der Standard-Zuordnung aus
             * (xhci_port_ist_lowspeed() vergleicht den rohen PORTSC-
             * Speed-Wert hart gegen XHCI_SPEED_LOW=2) — bei einem
             * Controller mit eigener Tabelle waere das komplett falsch
             * und wuerde zur falschen geratenen EP0-Standard-
             * Paketgroesse (8 oder 64) fuehren, was auf echter Hardware
             * exakt zu "USB Transaction Error" bei JEDEM Geraet passt
             * (bekannter historischer Befund, siehe Kommentar bei
             * control_transfer_kern()). Bisher nur protokolliert, noch
             * nicht ausgewertet — erster Schritt, um ueberhaupt zu
             * sehen, ob das hier zutrifft. */
            {
                static const char hex[] = "0123456789ABCDEF";
                char zeile[96];
                int p = 0;
                const char* txt = "[xhci] Supported Protocol: Major=0x"; int j = 0;
                while (txt[j]) zeile[p++] = txt[j++];
                zeile[p++] = hex[(major_rev >> 4) & 0xF];
                zeile[p++] = hex[major_rev & 0xF];
                const char* txt2 = " PortOffset="; j = 0;
                while (txt2[j]) zeile[p++] = txt2[j++];
                for (int nib = 1; nib >= 0; nib--) zeile[p++] = hex[(port_offset >> (nib * 4)) & 0xF];
                const char* txt3 = " PortCount="; j = 0;
                while (txt3[j]) zeile[p++] = txt3[j++];
                for (int nib = 1; nib >= 0; nib--) zeile[p++] = hex[(port_count >> (nib * 4)) & 0xF];
                const char* txt4 = " PSIC="; j = 0;
                while (txt4[j]) zeile[p++] = txt4[j++];
                zeile[p++] = hex[psic & 0xF];
                zeile[p] = 0;
                serial_debug_print(zeile);
                serial_debug_putc('\n');

                if (psic > 0) {
                    serial_debug_print("[xhci]   ACHTUNG: eigene PSI-Tabelle, Standard-Zuordnung "
                                       "(1=Full,2=Low,3=High,4=Super) gilt hier NICHT.\n");
                    for (int i = 0; i < psic && i < 8; i++) {
                        uint32_t psi = mmio_r32(mmio_basis, offset + 16 + (uint32_t)i * 4);
                        char z2[64]; int p2 = 0;
                        const char* t5 = "[xhci]   PSI["; int j2 = 0;
                        while (t5[j2]) z2[p2++] = t5[j2++];
                        z2[p2++] = hex[i & 0xF];
                        const char* t6 = "]=0x"; j2 = 0;
                        while (t6[j2]) z2[p2++] = t6[j2++];
                        for (int nib = 7; nib >= 0; nib--) z2[p2++] = hex[(int)((psi >> (nib * 4)) & 0xF)];
                        z2[p2] = 0;
                        serial_debug_print(z2);
                        serial_debug_putc('\n');
                    }
                }
            }

            if (major_rev >= 3) {   /* USB 3.x = SuperSpeed */
                for (int i = 0; i < port_count; i++) {
                    int port0basiert = (int)port_offset - 1 + i;   /* auf 0-basiert umrechnen */
                    if (port0basiert >= 0 && port0basiert < 32) {
                        superspeed_port_maske |= (1u << port0basiert);
                    }
                }
            }
        }

        uint8_t naechster = (uint8_t)((dword0 >> 8) & 0xFF);
        if (naechster == 0) break;
        offset += (uint32_t)naechster * 4;
    }
}

uint32_t xhci_diagnose_superspeed_port_maske(void) { return superspeed_port_maske; }
uint32_t letzte_diagnose_max_scratchpad = 0;
uint32_t xhci_diagnose_max_scratchpad(void) { return letzte_diagnose_max_scratchpad; }
uint32_t xhci_diagnose_mfindex_1(void) { return letzte_diagnose_mfindex_1; }
uint32_t xhci_diagnose_mfindex_2(void) { return letzte_diagnose_mfindex_2; }
uint32_t xhci_diagnose_mfindex_roh(void) { return letzte_diagnose_mfindex_roh; }
uint64_t xhci_diagnose_mmio_phys(void) { return letzte_diagnose_mmio_phys; }
uint32_t xhci_diagnose_rtsoff(void) { return letzte_diagnose_rtsoff; }
int xhci_diagnose_msix_aktiviert(void) { return letzte_diagnose_msix_aktiviert; }
int xhci_diagnose_power_cycle(void) { return letzte_diagnose_power_cycle; }

uint32_t xhci_diagnose_reg_usbcmd(void) { return letzte_diagnose_reg_usbcmd; }
uint32_t xhci_diagnose_reg_usbsts(void) { return letzte_diagnose_reg_usbsts; }
uint32_t xhci_diagnose_reg_config(void) { return letzte_diagnose_reg_config; }
uint32_t xhci_diagnose_reg_iman(void) { return letzte_diagnose_reg_iman; }
int xhci_diagnose_reset_fertig(void) { return letzte_diagnose_reset_fertig; }
int xhci_diagnose_bios_handoff_timeout(void) { return letzte_diagnose_bios_handoff_timeout; }

/* TEMPORAERE DIAGNOSE — siehe Kommentar in xhci_port_reset_und_aktivieren(). */

uint32_t xhci_diagnose_reset_abschluss_gesehen_maske(void) { return letzte_diagnose_reset_abschluss_gesehen_maske; }
uint32_t xhci_diagnose_reset_portsc(int port) {
    if (port < 0 || port >= 32) return 0;
    return letzte_diagnose_reset_portsc[port];
}

/* TEMPORAERE DIAGNOSE — Ergebnis der Slot-Vergabe/Geraet-Adressierung
 * NACH einem erfolgreichen Reset, pro Port. Werte: -101 = kein freier
 * Geraete-Platz, -102 = Enable-Slot-Kommando fehlgeschlagen, -100 =
 * Address-Device-Kommando gar nicht erst versucht, sonst der xHCI-
 * Completion-Code des Address-Device-Kommandos (1 = Erfolg, alles
 * andere = konkreter Fehlercode laut xHCI-Spezifikation). */

int xhci_diagnose_bringup_code(int port) {
    if (port < 0 || port >= 32) return -999;
    return letzte_diagnose_bringup_code[port];
}
uint32_t xhci_diagnose_bringup_status(int port) {
    if (port < 0 || port >= 32) return 0;
    return letzte_diagnose_bringup_status[port];
}
int xhci_diagnose_bsr_code(int port) {
    if (port < 0 || port >= 32) return -999;
    return letzte_diagnose_bsr_code[port];
}
int xhci_diagnose_sonde_ergebnis(int port) {
    if (port < 0 || port >= 32) return -999;
    return letzte_diagnose_sonde_ergebnis[port];
}
int xhci_diagnose_sonde_completion(int port) {
    if (port < 0 || port >= 32) return -999;
    return letzte_diagnose_sonde_completion[port];
}
uint32_t xhci_diagnose_portsc_nach_versuch(int port) {
    if (port < 0 || port >= 32) return 0;
    return letzte_diagnose_portsc_nach_versuch[port];
}

/* ─── BIOS-Handoff (Ruecksprache mit dem Nutzer — dessen BIOS-Option
 * "xHCI Controller Handoff" hat genau hiermit zu tun) ───
 *
 * Extended-Capabilities-Liste ab HCCPARAMS1[31:16] (Anzahl 32-Bit-
 * Worte ab MMIO-Basis) durchgehen, Capability ID 1 (USB Legacy
 * Support) suchen. Dort Bit 0 setzen ("OS Owned"), warten bis die
 * Firmware Bit 24 loescht ("BIOS Owned"). Ohne das koennte die
 * Firmware den Controller fuer sich behalten wollen. */
static void bios_handoff(void) {
    uint32_t xecp = (hccparams1 >> 16) & 0xFFFF;
    if (xecp == 0) return;   /* keine erweiterten Capabilities — nichts zu tun */

    uint32_t offset = xecp * 4;
    for (int sicherung = 0; sicherung < 64; sicherung++) {   /* Liste kann nicht endlos sein */
        if (offset >= XHCI_MMIO_MAP_GROESSE) break;   /* ausserhalb des gemappten Bereichs. WAR 0x8000 — Intel-PCH-xHCI (z.B. 8086:A2AF) legt die Liste bei >= 0x8000 an, dort wurde nie gesucht (kein BIOS-Handoff, keine SS-Port-Erkennung) */
        uint32_t eintrag = mmio_r32(mmio_basis, offset);
        if (eintrag == 0xFFFFFFFFu) break;
        uint8_t cap_id = (uint8_t)(eintrag & 0xFF);

        /* Diagnose: JEDE gefundene Extended Capability protokollieren,
         * nicht nur die gesuchte (ID 1, Legacy Support). Bisher kannten
         * wir nur diese eine ID und sind bei allem anderen einfach
         * weitergezogen, ohne hinzuschauen — falls der Controller eine
         * herstellerspezifische Capability mitbringt (ueblicherweise
         * IDs ab 0xC0 fuer Vendor-Definiert), sehen wir das jetzt
         * wenigstens, auch wenn wir noch nicht wissen, was wir damit
         * anfangen sollen. Bezieht sich direkt auf die MFINDEX-Suche:
         * eine unbekannte Capability koennte etwas mit einer noch
         * fehlenden Initialisierung zu tun haben. */
        {
            static const char hex[] = "0123456789ABCDEF";
            char zeile[64];
            int p = 0;
            const char* txt = "[xhci] Extended Cap: ID=0x"; int j = 0;
            while (txt[j]) zeile[p++] = txt[j++];
            zeile[p++] = hex[(cap_id >> 4) & 0xF];
            zeile[p++] = hex[cap_id & 0xF];
            const char* txt2 = " Offset=0x"; j = 0;
            while (txt2[j]) zeile[p++] = txt2[j++];
            for (int nib = 3; nib >= 0; nib--) zeile[p++] = hex[(int)((offset >> (nib * 4)) & 0xF)];
            zeile[p] = 0;
            serial_debug_print(zeile);
            serial_debug_putc('\n');
        }

        if (cap_id == 1) {
            uint32_t legsup = mmio_r32(mmio_basis, offset);
            legsup |= (1u << 24);   /* HC OS Owned Semaphore setzen (Bit 24 — NICHT
                                     * Bit 0, das war ein echter Bug: Bit 0 gehoert
                                     * zum unveraenderlichen Capability-ID-Feld und
                                     * bewirkt gar nichts). Verifiziert gegen
                                     * mehrere unabhaengige Referenzen (iPXE-
                                     * Treiberquelle, Linux-Kernel EHCI-Aequivalent,
                                     * xhci-Rust-Crate). */
            mmio_w32(mmio_basis, offset, legsup);

            /* Echte Zeit statt Zaehlschleife — siehe timer_busy_delay_ms
             * in timer.c. Reale Treiber (siehe Linux-Kernel-Kommentar zu
             * quirk_usb_handoff_xhci) warten hier bis zu einer VOLLEN
             * SEKUNDE auf die Firmware, bevor sie annehmen, dass das
             * BIOS haengt und die Kontrolle einfach uebernehmen. */
            int frei = 0;
            for (int versuch = 0; versuch < 1000; versuch++) {
                legsup = mmio_r32(mmio_basis, offset);
                if (!(legsup & (1u << 16))) { frei = 1; break; }   /* HC BIOS Owned
                                              * Semaphore geloescht — Bit 16, nicht
                                              * Bit 24 (das ist ja gerade das Bit,
                                              * das WIR selbst oben gesetzt haben,
                                              * um Besitz anzufordern — hatte mit
                                              * "hat das BIOS freigegeben" nichts zu
                                              * tun). Ohne diesen Fix hat das OS
                                              * moeglicherweise die ganze Zeit
                                              * parallel zum BIOS/SMM auf demselben
                                              * Controller gearbeitet, ohne dass die
                                              * Firmware je wirklich freigegeben
                                              * hat — ein bekanntes Muster fuer
                                              * genau so einen konsistenten,
                                              * nicht-zufaelligen Fehler wie unseren. */
                timer_busy_delay_ms(1);
            }
            serial_debug_print(frei
                ? "[xhci] BIOS-Handoff durchgefuehrt.\n"
                : "[xhci] BIOS-Handoff: Zeitlimit (1s), Kontrolle trotzdem uebernommen.\n");
            letzte_diagnose_bios_handoff_timeout = frei ? 0 : 1;

            /* BISHER GEFEHLT (siehe XHCI_REAL_HARDWARE_BUG.md): das
             * Ownership-Bit allein reicht nicht — direkt daneben
             * liegt USBLEGCTLSTS (Offset +4), das steuert, ob die
             * Firmware bei bestimmten Ereignissen weiterhin EIGENE
             * SMIs (System Management Interrupts) ausloesen darf.
             * SMIs laufen auf einer fuer das OS unsichtbaren Ebene —
             * die Firmware koennte parallel zu uns auf demselben
             * Controller aktiv bleiben, ohne dass wir das je sehen
             * wuerden. Exakt Linux' quirk_usb_handoff_xhci()
             * nachgebaut, inklusive der historischen Bitmasken-
             * Korrektur (urspruenglich von AMD selbst eingereicht,
             * commit 95018a53f76 "xHCI: Correct the #define
             * XHCI_LEGACY_DISABLE_SMI"). */
            {
#if XHCI_FIX_BIOS_SMI
                #define XHCI_LEGACY_CONTROL_OFFSET (0x04)
                #define XHCI_LEGACY_DISABLE_SMI    ((0x7u << 1) + (0xffu << 5) + (0x7u << 17))
                #define XHCI_LEGACY_SMI_EVENTS     (0x7u << 29)

                uint32_t legctlsts = mmio_r32(mmio_basis, offset + XHCI_LEGACY_CONTROL_OFFSET);
                legctlsts &= XHCI_LEGACY_DISABLE_SMI;   /* alle SMI-Enable-Bits ausserhalb
                                                          * der zu erhaltenden Bits loeschen */
                legctlsts |= XHCI_LEGACY_SMI_EVENTS;    /* anstehende SMI-Events quittieren (RW1C) */
                mmio_w32(mmio_basis, offset + XHCI_LEGACY_CONTROL_OFFSET, legctlsts);
                serial_debug_print("[xhci] BIOS-SMIs deaktiviert (USBLEGCTLSTS).\n");
#else
                serial_debug_print("[xhci] USBLEGCTLSTS-Fix per Testschalter deaktiviert.\n");
#endif
            }
        }

        uint8_t naechster = (uint8_t)((eintrag >> 8) & 0xFF);
        if (naechster == 0) break;   /* Ende der Liste */
        offset += (uint32_t)naechster * 4;
    }
}

/* ─── Command-Ring ─── */

static void command_ring_init(void) {
    command_ring = (struct xhci_trb*)dma_alloc_page();
    memset(command_ring, 0, 4096);
    command_ring_index = 0;
    command_ring_cycle = 1;

    /* Letztes Element = Link-TRB, zeigt zurueck auf den Anfang und
     * kehrt das Cycle-Bit um — Standardmuster fuer Ringpuffer bei
     * xHCI. */
    struct xhci_trb* link = &command_ring[XHCI_RING_TRBS - 1];
    uint64_t basis_phys = dma_phys(command_ring);
    link->parameter_lo = (uint32_t)(basis_phys & 0xFFFFFFFF);
    link->parameter_hi = (uint32_t)(basis_phys >> 32);
    link->control = (TRB_TYPE_LINK << TRB_TYPE_SHIFT) | (1u << 1) /* Toggle Cycle */ | TRB_CYCLE;

    mfence();   /* siehe io.h — Command-Ring-Speicher muss stehen, bevor CRCR ihn scharf schaltet */
    mmio_w64(op_basis, XHCI_CRCR, basis_phys | command_ring_cycle);
}

/* Ein Kommando in den Ring legen und die Doorbell (Index 0) laeuten.
 * parameter/status sind bereits die fertigen 32-Bit-Haelften, control
 * bekommt das Cycle-Bit automatisch gesetzt. */
static struct xhci_trb* command_einreihen(uint32_t p_lo, uint32_t p_hi,
                                          uint32_t status, uint32_t control_ohne_cycle) {
    struct xhci_trb* slot = &command_ring[command_ring_index];
    slot->parameter_lo = p_lo;
    slot->parameter_hi = p_hi;
    slot->status = status;
    slot->control = control_ohne_cycle | (uint32_t)command_ring_cycle;

    struct xhci_trb* eingereichtes = slot;

    command_ring_index++;
    if (command_ring_index >= XHCI_RING_TRBS - 1) {   /* letzter Platz ist das Link-TRB */
        /* Link-TRB MUSS den ALTEN (noch nicht gedrehten) Zyklus zeigen,
         * wenn der Controller es erreicht — genau der Wert, der waehrend
         * DIESES gerade zu Ende gehenden Durchlaufs gueltig war. Der
         * Controller dreht seinen EIGENEN internen Zustand erst um,
         * NACHDEM er das Link-TRB mit passendem (altem) Zyklus
         * konsumiert hat (Toggle-Cycle-Bit) — schreiben wir hier
         * stattdessen schon den NEUEN Wert hinein (wie es vorher
         * passierte, siehe Ruecksprache/echter Bulk-Transfer-Bug),
         * sieht der Controller eine Nichtuebereinstimmung und bleibt
         * an dieser Stelle fuer immer stehen, ohne je weiterzukommen —
         * unabhaengig davon, was danach im Ring steht. Deshalb: ERST
         * mit dem ALTEN Zyklus schreiben, DANACH erst umdrehen. */
        command_ring[XHCI_RING_TRBS - 1].control =
            (TRB_TYPE_LINK << TRB_TYPE_SHIFT) | (1u << 1) | (uint32_t)command_ring_cycle;
        command_ring_index = 0;
        command_ring_cycle ^= 1;
    }

    doorbell_klingeln(0, 0);   /* Doorbell 0 = Command Ring, Wert egal */
    return eingereichtes;
}

/* ─── Event-Ring ─── */


static void event_ring_init(void) {
    event_ring = (struct xhci_trb*)dma_alloc((size_t)XHCI_EVENT_TRBS * sizeof(struct xhci_trb), 65536);   /* ein Segment darf keine 64-KB-Grenze kreuzen */
    if (!event_ring) { serial_debug_print("[xhci] Event-Ring-Allokation (64 KB) fehlgeschlagen.\n"); return; }
    memset(event_ring, 0, (size_t)XHCI_EVENT_TRBS * sizeof(struct xhci_trb));
    event_ring_index = 0;
    event_ring_cycle = 1;

    /* Event Ring Segment Table — genau 1 Segment. Eintrag: Basis-
     * adresse (8 Byte) + Groesse in TRBs (4 Byte) + 4 Byte reserviert
     * = 16 Byte. */
    event_ring_segment_tabelle = (struct xhci_trb*)dma_alloc(16, 64);
    uint64_t seg_phys = dma_phys(event_ring);
    uint32_t* erst = (uint32_t*)event_ring_segment_tabelle;
    erst[0] = (uint32_t)(seg_phys & 0xFFFFFFFF);
    erst[1] = (uint32_t)(seg_phys >> 32);
    erst[2] = XHCI_EVENT_TRBS;
    erst[3] = 0;

    /* Reihenfolge — UMGEDREHT gegenueber der vorherigen Fassung dieser
     * Datei, nach direktem Abgleich mit dem echten Linux-Treiber
     * (xhci-mem.c:xhci_add_interrupter(), Original-Kernelquelle vom
     * Nutzer bereitgestellt): Linux schreibt ERSTSZ, dann ERSTBA,
     * dann ERDP GANZ ZULETZT (ueber xhci_set_hc_event_deq(), das
     * ausdruecklich als letzter Schritt aufgerufen wird) — GENAU
     * UMGEKEHRT zu der zuvor hier stehenden "Korrektur" (die auf
     * Forenlogik zur Spezifikationsauslegung beruhte, nicht auf
     * bestaetigt lauffaehigem echtem Treibercode). Da Linux auf
     * genau dieser AMD-800er-Chipsatzfamilie nachweislich funktioniert
     * (BIOS/UEFI selbst nutzt denselben Controller erfolgreich, siehe
     * XHCI_REAL_HARDWARE_BUG.md), ist diese Reihenfolge die staerker
     * belegte Wahl — auch wenn die reine Spezifikationslektuere
     * (5.5.2.3.2: "ERSTBA soll erst geschrieben werden, nachdem
     * ERSTSZ und ERDP initialisiert sind") das Gegenteil nahelegt.
     * Ob Linux hier bewusst von der buchstaeblichen Spezifikation
     * abweicht oder ob es in der Praxis schlicht keine Rolle spielt,
     * ist nicht abschliessend geklaert — aber "was auf der Ziel-
     * hardware nachweislich laeuft" wiegt hier schwerer als eine
     * Spezifikationsinterpretation ohne Hardware-Bestaetigung.
     * XHCI_FIX_ERST_ORDER bleibt als Umschalter erhalten, falls dieser
     * Test ebenfalls ohne Wirkung bleibt und zur alten Reihenfolge
     * zurueckgekehrt werden soll. */
    mmio_w32(rt_basis, XHCI_RT_IR0 + XHCI_IR_ERSTSZ, 1);   /* 1 Segment */
#if XHCI_FIX_ERST_ORDER
    mmio_w64(rt_basis, XHCI_RT_IR0 + XHCI_IR_ERSTBA, dma_phys(event_ring_segment_tabelle));
    mfence();   /* siehe io.h — vor ERDP, damit die Hardware die Tabelle sicher schon kennt */
    mmio_w64(rt_basis, XHCI_RT_IR0 + XHCI_IR_ERDP, seg_phys);
#else
    mmio_w64(rt_basis, XHCI_RT_IR0 + XHCI_IR_ERDP, seg_phys);
    mfence();
    mmio_w64(rt_basis, XHCI_RT_IR0 + XHCI_IR_ERSTBA, dma_phys(event_ring_segment_tabelle));
#endif
}

/* Naechstes Event abholen, falls eins da ist (Cycle-Bit passt zum
 * aktuellen Ring-Durchlauf). Gibt 0 zurueck, wenn nichts Neues da
 * ist. ERDP wird NICHT hier aktualisiert (siehe event_quittieren) —
 * getrennt, damit ein Aufrufer mehrere Events lesen kann, bevor er
 * dem Controller Bescheid gibt. */
static struct xhci_trb* event_ansehen(void) {
    struct xhci_trb* trb = &event_ring[event_ring_index];
    if ((trb->control & TRB_CYCLE) != (uint32_t)event_ring_cycle) return 0;
    return trb;
}

static void event_quittieren(void) {
    event_ring_index++;
    if (event_ring_index >= XHCI_EVENT_TRBS) {
        event_ring_index = 0;
        event_ring_cycle ^= 1;
    }
    uint64_t erdp = dma_phys(&event_ring[event_ring_index]) | (1u << 3) /* Event Handler Busy loeschen */;
    mmio_w64(rt_basis, XHCI_RT_IR0 + XHCI_IR_ERDP, erdp);
}

/* Auf das naechste Command-Completion-Event warten (Zaehlschleife,
 * kein Timer — siehe busy_delay()-Begruendung in uhci.c, gilt hier
 * genauso, xhci_init() laeuft ebenfalls vor sti()). Gibt den
 * Completion-Code zurueck (1 = Erfolg), oder -1 bei Zeitlimit. Bei
 * Erfolg liegt zusaetzliche Information (z.B. vergebene Slot-ID) im
 * uebergebenen trb_out. */
/* Vorwaertsdeklaration — Definition weiter unten, bei
 * interrupt_events_verarbeiten() (dort im Zusammenhang erklaert). Wird
 * hier schon gebraucht, damit auch das Warten auf ein Command-
 * Completion-Event fremde Ereignisse (v.a. Interrupt-Berichte) korrekt
 * weiterreicht, statt sie stillschweigend zu verwerfen. */
static int fremdes_event_weiterleiten(struct xhci_trb* ev);

/* Wartet auf das Command-Completion-Event fuer "eingereichtes".
 *
 * WICHTIG (Fund aus einer Quellcode-Durchsicht, siehe Chat-Verlauf/
 * XHCI_REAL_HARDWARE_BUG.md): diese Schleife zaehlte bis vor Kurzem
 * eine feste ITERATIONSZAHL (5.000.000), nicht echte Zeit — exakt
 * dieselbe Bugklasse, die beim Port-Reset-Warten auf DIESER Hardware
 * (B850 Pro-A, Ryzen 9700X) bereits nachweislich zu kurz war. Da
 * Address Device genau ueber DIESE Funktion auf seine Antwort wartet
 * und genau dort "USB Transaction Error" beobachtet wird (Bug B, auf
 * AMD UND Intel), ist eine unzuverlaessige Zeitmessung hier ein sehr
 * plausibler Mitverursacher — unbestaetigt, bis der Hardware-Test es
 * zeigt.
 *
 * WICHTIG, selbst gefunden BEVOR es ausgeliefert wurde: der naheliegende
 * erste Versuch (timer_get_ticks() fuer eine "echte" 500ms-Grenze)
 * waere hier STILL KAPUTT gewesen — xhci_init() laeuft komplett VOR
 * sti() (siehe Kommentar oben in der Datei), tick_count wird aber nur
 * im Timer-INTERRUPT hochgezaehlt und haette sich waehrend der
 * gesamten Wartezeit nie bewegt (effektiv eine Endlosschleife statt
 * eines Timeouts). timer_busy_delay_ms() ist dagegen interruptunab-
 * haengig (PIT-Kanal-2-Polling, siehe timer.c) — deshalb hier
 * dasselbe Muster wie beim schon gefixten Port-Reset-Warten:
 * pollen, bei Fehlschlag 1ms per timer_busy_delay_ms() warten,
 * wiederholen, insgesamt bis zu 500 Versuche (~500ms Obergrenze). */
static int auf_command_completion_warten(struct xhci_trb* eingereichtes, struct xhci_trb* trb_out) {
    for (int versuch = 0; versuch < 500; versuch++) {
        struct xhci_trb* ev = event_ansehen();
        if (!ev) { timer_busy_delay_ms(1); continue; }

        uint32_t typ = (ev->control >> TRB_TYPE_SHIFT) & TRB_TYPE_MASK;
        if (typ != TRB_TYPE_CMD_COMPLETE_EVENT) {
            fremdes_event_weiterleiten(ev);   /* z.B. ein Interrupt-Bericht,
                                               * siehe dortiger Kommentar —
                                               * sonst geht der Ringplatz
                                               * fuer immer verloren */
            event_quittieren();   /* anderes Event (z.B. Port-Status) — ueberspringen */
            continue;
        }

        /* Gehoert das Event zu UNSEREM Kommando? Parameter-Feld
         * zeigt auf das urspruengliche Command-TRB. */
        uint64_t zeigt_auf = ((uint64_t)ev->parameter_hi << 32) | ev->parameter_lo;
        if (zeigt_auf != dma_phys(eingereichtes)) {
            fremdes_event_weiterleiten(ev);
            event_quittieren();
            continue;
        }

        if (trb_out) *trb_out = *ev;
        int code = (int)((ev->status >> 24) & 0xFF);
        event_quittieren();
        return code;
    }
    return -1;
}

/* ─── Ports ─── */


static uint32_t portsc_lesen(int port) {
    return mmio_r32(op_basis, XHCI_PORTSC_BASE + (uint32_t)port * 0x10);
}

/* PORTSC zurueckschreiben, OHNE die Write-1-to-clear-Aenderungsbits
 * versehentlich erneut auszuloesen — die duerfen nur einzeln gezielt
 * gesetzt werden (siehe uhci.c fuer dasselbe Prinzip bei PORTSC dort,
 * wenn auch mit anderen Bitpositionen). */
static void portsc_schreiben_ohne_wc(int port, uint32_t wert) {
    mmio_w32(op_basis, XHCI_PORTSC_BASE + (uint32_t)port * 0x10, wert & ~XHCI_PORTSC_WC_MASK);
}

/* Ausgangswert fuer jedes Read-Modify-Write von PORTSC: der gelesene
 * Wert, bereinigt um alle Bits, die beim Zurueckschreiben Seiteneffekte
 * haetten (siehe XHCI_PORTSC_NEUTRAL_MASK). Der Aufrufer ODERt danach
 * NUR das eine Bit dazu, das er wirklich setzen will (PP, PR, WPR oder
 * ein gezielt zu quittierendes Aenderungsbit). */
static uint32_t portsc_neutral_lesen(int port) {
    uint32_t v = portsc_lesen(port);
#if XHCI_FIX_PORTSC_NEUTRAL
    v &= XHCI_PORTSC_NEUTRAL_MASK;
#endif
    return v;
}

static uint32_t xhci_port_status_roh_c(int port) {
    if (port < 0 || port >= port_anzahl) return 0;
    return portsc_lesen(port);
}

static int xhci_port_geraet_verbunden_c(int port) {
    return (xhci_port_status_roh_c(port) & XHCI_PORTSC_CCS) != 0;
}

static int xhci_port_ist_lowspeed_c(int port) {
    uint32_t speed = (xhci_port_status_roh_c(port) >> XHCI_PORTSC_SPEED_SHIFT) & XHCI_PORTSC_SPEED_MASK;
    return speed == XHCI_SPEED_LOW;
}

static int xhci_port_ist_highspeed_c(int port) {
    uint32_t speed = (xhci_port_status_roh_c(port) >> XHCI_PORTSC_SPEED_SHIFT) & XHCI_PORTSC_SPEED_MASK;
    return speed == XHCI_SPEED_HIGH;
}

/* ─── Slot/Geraet ─── */

/* Vorwaertsdeklaration — Definition steht weiter unten, wird aber schon
 * in geraet_adressieren() gebraucht (zweiter Reset zwischen Sondierung
 * und echter Adressvergabe, siehe Kommentar dort). */
static void port_reset_impuls(int port);

/* Vorwaertsdeklaration — Definition steht weiter unten bei
 * xhci_control_transfer(), wird aber schon in geraet_adressieren()
 * fuer die BSR-Sondierung gebraucht. */
static int control_transfer_kern(struct xhci_geraet* g, const void* setup_paket,
                                  void* daten, uint16_t laenge, int richtung_in,
                                  int* completion_code_out);

static int slot_aktivieren(void) {
    struct xhci_trb* eingereicht = command_einreihen(0, 0, 0, TRB_TYPE_ENABLE_SLOT_CMD << TRB_TYPE_SHIFT);
    struct xhci_trb ergebnis;
    int code = auf_command_completion_warten(eingereicht, &ergebnis);
    if (code != TRB_COMPLETION_SUCCESS) {
        serial_debug_print("[xhci] Enable Slot fehlgeschlagen.\n");
        return 0;
    }
    int slot_id = (int)((ergebnis.control >> 24) & 0xFF);
    return slot_id;
}

/* Spezifikationsgerechte Erholung nach "USB Transaction Error" bei
 * Address Device (xHCI-Spezifikation 4.6.5) — der Slot wird verworfen,
 * damit ein nachfolgendes frisches Enable Slot + Address Device einen
 * sauberen Neuanfang bekommt. Ergebnis wird bewusst ignoriert (best
 * effort) — selbst wenn Disable Slot seinerseits fehlschlaegt, ist ein
 * erneuter Versuch mit einem NEUEN Slot immer noch besser als
 * komplett aufzugeben. */
static void slot_deaktivieren(int slot_id) {
    struct xhci_trb* eingereicht = command_einreihen(
        0, 0, 0,
        (TRB_TYPE_DISABLE_SLOT_CMD << TRB_TYPE_SHIFT) | ((uint32_t)slot_id << 24));
    struct xhci_trb ergebnis;
    auf_command_completion_warten(eingereicht, &ergebnis);
    if (slot_id > 0 && slot_id <= max_slots) dcbaa[slot_id] = 0;
}

/* Kontext-Feldgroesse: 32 oder 64 Byte, siehe kontext_64byte. Slot-
 * Kontext liegt bei Offset 1*Feldgroesse im Input-Kontext, Endpunkt-
 * Kontext fuer EP0 (Device Context Index 1) bei Offset 2*Feldgroesse.
 * Input-Control-Kontext selbst liegt bei Offset 0. */
static uint32_t kontext_feldgroesse(void) { return kontext_64byte ? 64u : 32u; }

/* ─── Endpunkt-Halt aufloesen (xHCI-Spezifikation 4.6.8 + 4.6.10) ───
 *
 * NEU, noch unbestaetigt (siehe XHCI_REAL_HARDWARE_BUG.md): nach JEDEM
 * Transfer, der mit einem Fehler-Completion-Code endet (u.a. "USB
 * Transaction Error", genau das, was wir bei der BSR-Sondierung und
 * bei Address Device sehen), haelt der betroffene Endpunkt laut
 * Spezifikation 4.8.3 automatisch an ("Halted"). Ein angehaltener
 * Endpunkt verarbeitet KEINE weiteren TRBs mehr, auch nicht bei einem
 * neuen Doorbell-Klingeln — bis Software das ausdruecklich aufloest.
 * Bisher haben wir das NIRGENDS getan: unser bisheriger "EP0-Ring-
 * Reset" (siehe geraet_adressieren) setzt nur unser SOFTWARE-seitiges
 * Ring-Tracking zurueck, sagt der Hardware selbst aber nie "der Halt
 * ist aufgehoben". Passt exakt zum bisherigen Bild: die BSR-Sondierung
 * schlaegt fehl (vermutlich haelt EP0 daraufhin an), und der direkt
 * darauf folgende Address-Device-Versuch (der intern denselben EP0
 * fuer SET_ADDRESS benutzt) schlaegt dann automatisch MIT ab — auf
 * BEIDEN Testsystemen, nicht nur auf dem AMD-Board, passt also zum
 * Befund, dass Bug B herstellerunabhaengig ist.
 *
 * Ablauf laut Spezifikation: Reset Endpoint Command (haelt auf,
 * Endpunkt geht von Halted zurueck nach Stopped), dann Set TR Dequeue
 * Pointer Command (Hardware bekommt explizit gesagt, wo der Ring
 * weitergeht — ohne das wuerde sie an der alten, fehlgeschlagenen
 * Stelle weitermachen wollen). Danach ist der Endpunkt wieder bereit
 * fuer neue Transfers. */
static void endpoint_zuruecksetzen(struct xhci_geraet* g, int dci) {
    serial_debug_print("[xhci] Warte auf Reset-Endpoint-Bestaetigung...\n");
    struct xhci_trb* eingereicht_reset = command_einreihen(
        0, 0, 0,
        (TRB_TYPE_RESET_EP_CMD << TRB_TYPE_SHIFT)
        | ((uint32_t)g->slot << 24) | ((uint32_t)dci << 16));
    struct xhci_trb ergebnis_reset;
    int code_reset = auf_command_completion_warten(eingereicht_reset, &ergebnis_reset);
    if (code_reset < 0) {
        serial_debug_print("[xhci] Reset-Endpoint-Kommando: kein Event gesehen (Zeitlimit).\n");
    } else {
        serial_debug_print("[xhci] Reset-Endpoint-Kommando beantwortet.\n");
    }
    /* Ergebnis bewusst nicht geprueft — selbst wenn dieses Kommando
     * fehlschlaegt (z.B. weil der Endpunkt ueberhaupt nicht angehalten
     * war), soll der Ablauf trotzdem mit Set TR Dequeue Pointer
     * weitermachen, um das Ring-Tracking in jedem Fall zu
     * synchronisieren. */

    g->ep0_ring_index = 0;
    g->ep0_ring_cycle = 1;
    uint64_t neuer_dequeue = dma_phys(g->ep0_ring) | (uint64_t)g->ep0_ring_cycle;

    serial_debug_print("[xhci] Warte auf Set-TR-Dequeue-Pointer-Bestaetigung...\n");
    struct xhci_trb* eingereicht_dequeue = command_einreihen(
        (uint32_t)(neuer_dequeue & 0xFFFFFFFF), (uint32_t)(neuer_dequeue >> 32), 0,
        (TRB_TYPE_SET_TR_DEQUEUE_CMD << TRB_TYPE_SHIFT)
        | ((uint32_t)g->slot << 24) | ((uint32_t)dci << 16));
    struct xhci_trb ergebnis_dequeue;
    int code_dequeue = auf_command_completion_warten(eingereicht_dequeue, &ergebnis_dequeue);
    if (code_dequeue < 0) {
        serial_debug_print("[xhci] Set-TR-Dequeue-Pointer-Kommando: kein Event gesehen (Zeitlimit).\n");
    } else {
        serial_debug_print("[xhci] Set-TR-Dequeue-Pointer-Kommando beantwortet.\n");
    }

    serial_debug_print("[xhci] Endpunkt-Halt aufgeloest (Reset Endpoint + Set TR Dequeue Pointer).\n");
}

/* Bulk-Ring zu einer Endpunktadresse finden (Dez 2026). anlegen=1: fuer die Einrichtung (Hauptpaar, wenn die Richtung frei
 * ist oder dieselbe DCI hat, sonst ein Zusatzeintrag). anlegen=0: fuer Transfers; eine unbekannte Adresse faellt auf den
 * Hauptweg zurueck, wie bisher. Rueckgabe 0 = nichts passend/kein Platz. */
struct bulk_ref { struct xhci_trb** ring; int* index; int* cycle; uint8_t* dci; int haupt; int x; };
static int bulk_ref_suchen(struct xhci_geraet* g, uint8_t ep_adresse, int richtung_in, int anlegen, struct bulk_ref* r) {
    int dci = 2 * (int)(ep_adresse & 0x0F) + (richtung_in ? 1 : 0);
    struct xhci_trb** hr = richtung_in ? &g->bulk_in_ring : &g->bulk_out_ring;
    uint8_t* hd = richtung_in ? &g->bulk_in_dci : &g->bulk_out_dci;
    int* hi = richtung_in ? &g->bulk_in_ring_index : &g->bulk_out_ring_index;
    int* hc = richtung_in ? &g->bulk_in_ring_cycle : &g->bulk_out_ring_cycle;
    r->haupt = 1; r->x = -1;
    if (*hr && *hd == dci) { r->ring = hr; r->index = hi; r->cycle = hc; r->dci = hd; return 1; }
    for (int i = 0; i < XHCI_BULK_X_MAX; i++)
        if (g->bulk_x[i].ring && g->bulk_x[i].dci == dci) {
            r->ring = &g->bulk_x[i].ring; r->index = &g->bulk_x[i].index; r->cycle = &g->bulk_x[i].cycle; r->dci = &g->bulk_x[i].dci;
            r->haupt = 0; r->x = i; return 1;
        }
    if (anlegen) {
        if (!*hr) { r->ring = hr; r->index = hi; r->cycle = hc; r->dci = hd; return 1; }
        for (int i = 0; i < XHCI_BULK_X_MAX; i++)
            if (!g->bulk_x[i].ring) {
                r->ring = &g->bulk_x[i].ring; r->index = &g->bulk_x[i].index; r->cycle = &g->bulk_x[i].cycle; r->dci = &g->bulk_x[i].dci;
                r->haupt = 0; r->x = i; return 1;
            }
        /* alles belegt: wie frueher das Hauptpaar ersetzen */
        r->ring = hr; r->index = hi; r->cycle = hc; r->dci = hd; return 1;
    }
    r->ring = hr; r->index = hi; r->cycle = hc; r->dci = hd;   /* unbekannte Adresse: Hauptweg wie bisher */
    return *hr != 0;
}


/* Wie endpoint_zuruecksetzen() oben, aber fuer einen BELIEBIGEN Ring
 * (Bulk-IN/-OUT statt fest verdrahtet EP0) — Mass-Storage-Geraete
 * brauchen genau dieselbe Wiederherstellung, wenn ein Bulk-Transfer
 * mit Completion-Code 6 (Stall) oder einem Zeitlimit endet: der
 * Endpunkt bleibt sonst dauerhaft "halted", jeder weitere Versuch auf
 * demselben Endpunkt scheitert automatisch, bis genau diese beiden
 * Kommandos (Reset Endpoint + Set TR Dequeue Pointer) laufen — siehe
 * xhci_bulk_transfer(), das das bei genau diesen zwei Faellen jetzt
 * automatisch aufruft und den Transfer einmal wiederholt. */
static void bulk_endpoint_zuruecksetzen(struct xhci_geraet* g, int dci,
                                        struct xhci_trb* ring,
                                        int* ring_index, int* ring_cycle) {
    struct xhci_trb* eingereicht_reset = command_einreihen(
        0, 0, 0,
        (TRB_TYPE_RESET_EP_CMD << TRB_TYPE_SHIFT)
        | ((uint32_t)g->slot << 24) | ((uint32_t)dci << 16));
    struct xhci_trb ergebnis_reset;
    auf_command_completion_warten(eingereicht_reset, &ergebnis_reset);
    /* Ergebnis bewusst nicht geprueft, siehe Begruendung bei
     * endpoint_zuruecksetzen() oben — derselbe Gedanke gilt hier. */

    *ring_index = 0;
    *ring_cycle = 1;
    uint64_t neuer_dequeue = dma_phys(ring) | (uint64_t)*ring_cycle;

    struct xhci_trb* eingereicht_dequeue = command_einreihen(
        (uint32_t)(neuer_dequeue & 0xFFFFFFFF), (uint32_t)(neuer_dequeue >> 32), 0,
        (TRB_TYPE_SET_TR_DEQUEUE_CMD << TRB_TYPE_SHIFT)
        | ((uint32_t)g->slot << 24) | ((uint32_t)dci << 16));
    struct xhci_trb ergebnis_dequeue;
    auf_command_completion_warten(eingereicht_dequeue, &ergebnis_dequeue);

    serial_debug_print("[xhci] Bulk-Endpunkt-Halt aufgeloest (Reset Endpoint + Set TR Dequeue Pointer).\n");
}

static int geraet_adressieren(int platz_idx, int slot_id, uint8_t root_port, int lowspeed,
                              uint8_t max_paketgroesse0, uint8_t geschwindigkeit,
                              uint32_t route_string, int tt_hub_slot, int tt_port,
                              int* completion_code_out, uint32_t* completion_status_out,
                              int* bsr_code_out, int* sonde_ergebnis_out,
                              int* sonde_completion_out) {
    if (sonde_completion_out) *sonde_completion_out = -100;   /* "gar nicht erst versucht" */
    if (bsr_code_out) *bsr_code_out = -100;   /* "gar nicht erst versucht" */
    if (sonde_ergebnis_out) *sonde_ergebnis_out = -100;
    if (completion_code_out) *completion_code_out = -100;   /* "gar nicht erst versucht" */
    struct xhci_geraet* g = &geraete[platz_idx];
    uint32_t fg = kontext_feldgroesse();

    /* Input-Kontext: Input-Control-Kontext + Slot-Kontext + EP0-
     * Kontext = 3 Kontext-Bloecke. Grosszuegig auf eine ganze Seite
     * aufgerundet (dma_alloc_page ist ohnehin 4KB-ausgerichtet,
     * mehr als genug fuer 3*64=192 Byte im schlimmsten Fall). */
    uint8_t* eingabe = (uint8_t*)dma_alloc_page();
    if (!eingabe) {
        serial_debug_print("[xhci] Eingabe-Kontext-Allokation fehlgeschlagen.\n");
        return 0;
    }
    memset(eingabe, 0, 4096);

    uint32_t* input_control = (uint32_t*)eingabe;
    input_control[1] = (1u << 0) | (1u << 1);   /* A0 (Slot) + A1 (EP0) hinzufuegen */

    uint32_t* slot_ctx = (uint32_t*)(eingabe + fg);
    /* Speed-Feld (Bits 23:20) — laut xHCI-Spezifikation ein PFLICHTFELD,
     * sagt der Hardware, mit welcher Bus-Geschwindigkeit sie das Geraet
     * ansprechen soll. Fehlte bisher komplett (blieb 0/ungueltig) —
     * QEMU toleriert das offenbar, echte Hardware quittierte das
     * Address-Device-Kommando dagegen mit Completion-Code 4 (USB
     * Transaction Error). Werte identisch zum PORTSC-Speed-Feld
     * (1=Full,2=Low,3=High,4=SuperSpeed).
     *
     * Route String (Bits 19:0) — NEU, fuer Geraete hinter einem Hub
     * (siehe usb_hub.c): 0 = direkt am Root-Port, sonst die Portkette
     * bis zum Ziel, eine Hex-Ziffer pro Hub-Stufe (xHCI-Spezifikation
     * 8.9). Bei einem Root-Port-Geraet ist das immer 0 — kein
     * Verhaltensunterschied zu vorher fuer den bisherigen Pfad. */
    slot_ctx[0] = (route_string & 0xFFFFFu)
                | (1u << 27)   /* Context Entries = 1 (nur EP0 konfiguriert) */
                | ((uint32_t)geschwindigkeit << 20);
    slot_ctx[1] = (uint32_t)root_port << 16;   /* Root Hub Port Number */

    /* TT-Zuordnung (Bits 7:0 = TT Hub Slot ID, Bits 15:8 = TT Port
     * Number) — NEU: noetig, wenn dieses Geraet Full-/Low-Speed ist
     * UND ueber einen High-Speed-Hub haengt (siehe usb_hub.c). Bei
     * einem Root-Port-Geraet oder einem High-Speed-Geraet hinter dem
     * Hub ist tt_hub_slot 0 — kein Verhaltensunterschied zu vorher. */
    if (tt_hub_slot > 0) {
        slot_ctx[2] = ((uint32_t)tt_hub_slot & 0xFF)
                    | (((uint32_t)tt_port & 0xFF) << 8);
    }

    uint32_t* ep0_ctx = (uint32_t*)(eingabe + fg * 2);
    /* CErr (Error Count, Bits 2:1) fehlte komplett — blieb 0, und 0
     * bedeutet laut xHCI-Spezifikation: KEIN Wiederholungsversuch,
     * der Endpunkt haelt beim allerersten Uebertragungsfehler sofort
     * an ("Halted"). QEMUs Emulation hat vermutlich nie einen ersten
     * Versuch verpatzt — echte Hardware kann beim allerersten Kontakt
     * (elektrisches Rauschen, Timing) leicht einen einzelnen,
     * voruebergehenden Fehler haben. 3 ist der ueblicherweise
     * verwendete Standardwert (maximal erlaubte 2 Bits). */
    ep0_ctx[1] = (3u << 1)   /* CErr = 3 (Retries erlaubt) */
               | (4u << 3)   /* EP Type = 4 = Control */
               | ((uint32_t)max_paketgroesse0 << 16);
    /* EP0-Transfer-Ring anlegen und eintragen — im Geraete-Platz,
     * nicht mehr in einer globalen Variable (mehrere Geraete
     * brauchen je einen eigenen Ring). */
    g->ep0_ring = (struct xhci_trb*)dma_alloc_page();
    if (!g->ep0_ring) {
        serial_debug_print("[xhci] EP0-Ring-Allokation fehlgeschlagen.\n");
        return 0;
    }
    memset(g->ep0_ring, 0, 4096);
    g->ep0_ring_index = 0;
    g->ep0_ring_cycle = 1;
    {
        struct xhci_trb* link = &g->ep0_ring[XHCI_RING_TRBS - 1];
        uint64_t basis_phys = dma_phys(g->ep0_ring);
        link->parameter_lo = (uint32_t)(basis_phys & 0xFFFFFFFF);
        link->parameter_hi = (uint32_t)(basis_phys >> 32);
        link->control = (TRB_TYPE_LINK << TRB_TYPE_SHIFT) | (1u << 1) | TRB_CYCLE;
    }
    uint64_t ep0_ring_phys = dma_phys(g->ep0_ring) | (uint64_t)g->ep0_ring_cycle;
    ep0_ctx[2] = (uint32_t)(ep0_ring_phys & 0xFFFFFFFF);
    ep0_ctx[3] = (uint32_t)(ep0_ring_phys >> 32);
    ep0_ctx[4] = 8u;   /* Average TRB Length (Bits 15:0) — grober
                        * Standardwert. War vorher faelschlich "8u<<16"
                        * — das setzt in Wirklichkeit "Max ESIT
                        * Payload" (Bits 31:16, nur fuer periodische
                        * Endpunkte relevant, sollte bei Control 0
                        * sein) und liess Average TRB Length bei 0. */

    (void)lowspeed;   /* Speed steht schon im PORTSC/Slot-Kontext ueber den Port */

    /* Ausgabe-Device-Context anlegen (getrennt vom Input-Kontext,
     * ohne Input-Control-Kontext-Block — nur Slot + Endpunkte). */
    uint8_t* ausgabe = (uint8_t*)dma_alloc_page();
    if (!ausgabe) {
        serial_debug_print("[xhci] Ausgabe-Kontext-Allokation fehlgeschlagen.\n");
        return 0;
    }
    memset(ausgabe, 0, 4096);
    dcbaa[slot_id] = dma_phys(ausgabe);

    /* g->slot wird schon HIER gebraucht (nicht erst am Ende) — die
     * erste (BSR=1) Phase unten ruft control_transfer_kern() auf, das
     * ueber g->slot die Doorbell adressiert. */
    g->slot = slot_id;
    g->eingabe_kontext = eingabe;
    g->max_paketgroesse = max_paketgroesse0;

    /* ─── Phase 1: BSR=1 — EP0 unter Default-Adresse 0 einrichten,
     * OHNE echtes SET_ADDRESS auf dem Draht (xHCI-Spezifikation
     * 4.3.4). Danach koennen wir per normalem Control-Transfer die
     * ECHTE maximale Paketgroesse erfragen, bevor die eigentliche
     * Adresse vergeben wird — robuster als blindes Raten. */
    struct xhci_trb* eingereicht_bsr = command_einreihen(
        dma_phys(eingabe), 0, 0,
        (TRB_TYPE_ADDRESS_DEV_CMD << TRB_TYPE_SHIFT) | ((uint32_t)slot_id << 24)
        | TRB_ADDRESS_DEV_BSR);

    struct xhci_trb ergebnis_bsr;
    int code_bsr = auf_command_completion_warten(eingereicht_bsr, &ergebnis_bsr);
    if (bsr_code_out) *bsr_code_out = code_bsr;
    if (code_bsr != TRB_COMPLETION_SUCCESS) {
        /* BSR-Phase fehlgeschlagen — mit dem urspruenglichen Ratewert
         * weitermachen (Phase 2 direkt, wie vorher). Kein Rueckschritt
         * gegenueber dem alten Verhalten. */
        serial_debug_print("[xhci] Address Device (BSR) fehlgeschlagen, versuche direkt.\n");
    } else {
        /* GET_DESCRIPTOR(Device, 8 Byte) bei Adresse 0 erfragen — nur
         * die ersten 8 Byte, die bei JEDEM USB-Geraet unabhaengig von
         * der echten maximalen Paketgroesse sicher uebertragen werden
         * (Byte 7 = bMaxPacketSize0, das eigentliche Ziel). */
        uint8_t sonde[8];
        memset(sonde, 0, sizeof(sonde));
        uint8_t setup[8] = { 0x80, 0x06, 0x00, 0x01, 0x00, 0x00, 0x08, 0x00 };
        int sonde_completion = -100;
        int n = control_transfer_kern(g, setup, sonde, 8, 1 /* IN */, &sonde_completion);
        if (sonde_ergebnis_out) *sonde_ergebnis_out = n;
        if (sonde_completion_out) *sonde_completion_out = sonde_completion;
        if (n >= 8 && sonde[7] > 0) {
            uint8_t echte_groesse = sonde[7];
            if (echte_groesse != max_paketgroesse0) {
                ep0_ctx[1] = (ep0_ctx[1] & 0x0000FFFFu) | ((uint32_t)echte_groesse << 16);
                g->max_paketgroesse = echte_groesse;
                serial_debug_print("[xhci] Echte maximale Paketgroesse per BSR-Sondierung ermittelt.\n");
            }
        } else {
            serial_debug_print("[xhci] BSR-Sondierung (GET_DESCRIPTOR bei Adresse 0) fehlgeschlagen, "
                               "mache mit geratener Groesse weiter.\n");
#if XHCI_FIX_EP_RESET_CMD
            /* Spec 4.8.3: der fehlgeschlagene Transfer hat EP0
             * vermutlich automatisch angehalten (Halted) — ohne
             * das hier aufzuloesen, wuerde jeder weitere Versuch auf
             * demselben Endpunkt (auch der gleich folgende BSR=0
             * Address-Device-Versuch, der intern denselben EP0 fuer
             * SET_ADDRESS nutzt) ebenfalls fehlschlagen. */
            endpoint_zuruecksetzen(g, 1);
#endif
        }
    }

    /* ─── Doppelter Port-Reset zwischen Phase 1 und 2: WIEDER ENTFERNT ───
     * Versuch, Linux' "neues Enumerationsschema" nachzubilden (siehe
     * Kommentar-Historie) — hat auf echter Hardware nichts gebracht,
     * und schlimmer: hat QEMU kaputtgemacht, das die ganze bisherige
     * Session ueber zuverlaessig funktioniert hat (USB nach diesem
     * Fix in QEMU komplett ausgefallen). QEMU ist unsere einzige
     * bestaetigte Referenz — ein Fix, der DAS kaputtmacht, ohne dass
     * echte Hardware nachweislich profitiert, ist ein Rueckschritt,
     * kein Fortschritt. Zurueckgebaut. */

#if XHCI_FIX_RESET_DEVICE_CMD
    /* Direkt aus einem echten Linux-dmesg-Mitschnitt auf genau dieser
     * Hardware abgeschaut (siehe XHCI_REAL_HARDWARE_BUG.md): Linux
     * schickt hier IMMER ein Reset Device Command (Slot-Ebene, TRB-Typ
     * 17 — nicht zu verwechseln mit Reset Endpoint, Typ 14), bevor es
     * zur echten Adressvergabe (BSR=0) uebergeht. Die dortige Antwort
     * war "kann nicht zuruecksetzen, ist schon im Default-Zustand" —
     * ein harmloser Fehler, den Linux einfach ignoriert und trotzdem
     * weitermacht. Wir haben diesen Schritt bisher komplett
     * uebersprungen. Ergebnis hier bewusst nicht geprueft, aus
     * demselben Grund. */
    {
        struct xhci_trb* eingereicht_reset_dev = command_einreihen(
            0, 0, 0,
            (TRB_TYPE_RESET_DEVICE_CMD << TRB_TYPE_SHIFT) | ((uint32_t)slot_id << 24));
        struct xhci_trb ergebnis_reset_dev;
        auf_command_completion_warten(eingereicht_reset_dev, &ergebnis_reset_dev);
        serial_debug_print("[xhci] Reset Device Command gesendet (wie im echten Linux-Mitschnitt).\n");
    }
#endif

    /* ─── Phase 2: BSR=0 — die eigentliche Adressvergabe (echtes
     * SET_ADDRESS auf dem Draht), jetzt mit der (moeglicherweise
     * korrigierten) Paketgroesse. Derselbe Input-Kontext, A0+A1 stehen
     * noch, nur BSR diesmal nicht gesetzt. */
    struct xhci_trb* eingereicht = command_einreihen(
        dma_phys(eingabe),
        0,   /* obere 32 Bit immer 0 — dma_phys() garantiert < 4 GB, siehe dma.h */
        0,
        (TRB_TYPE_ADDRESS_DEV_CMD << TRB_TYPE_SHIFT) | ((uint32_t)slot_id << 24));

    struct xhci_trb ergebnis;
    int code = auf_command_completion_warten(eingereicht, &ergebnis);
    if (completion_code_out) *completion_code_out = code;
    if (completion_status_out) *completion_status_out = ergebnis.status;
    if (code != TRB_COMPLETION_SUCCESS) {
        serial_debug_print("[xhci] Address Device fehlgeschlagen.\n");
        return 0;
    }

    /* KRITISCH (siehe XHCI_REAL_HARDWARE_BUG.md, OSDev-Forum-Fund
     * "[SOLVED] xHCI Address Device (BSR=0)... completion code 4"):
     * Der Input-Context, den wir gerade fuer BSR=0 uebergeben haben,
     * hat den EP0-Ring-TR-Dequeue-Pointer noch auf Position 0/Cycle=1
     * stehen (nur einmalig bei der ersten Einrichtung gesetzt). Die
     * BSR-Sondierung (Phase 1, falls durchgefuehrt) hat aber bereits
     * 3 TRB-Plaetze in UNSEREM Ring-Tracking verbraucht — Hardware
     * und Software liefen ab hier auseinander, jeder folgende
     * Transfer haette prompt "USB Transaction Error" gemeldet. Nach
     * erfolgreichem Address Device MUSS unser Software-Tracking auf
     * dieselbe Position zurueckgesetzt werden, die der Input-Context
     * der Hardware mitgeteilt hat. */
#if XHCI_FIX_EP0_RING_RESET
    g->ep0_ring_index = 0;
    g->ep0_ring_cycle = 1;
#else
    serial_debug_print("[xhci] EP0-Ring-Reset-Fix per Testschalter deaktiviert.\n");
#endif

    g->aktiv = 1;
    g->adresse = 0;

    return 1;
}

/* Wird die tatsaechliche Paketgroesse (aus dem echten Geraete-
 * Deskriptor, von usb.c durchgereicht) anders sein als das, was wir
 * beim Address-Device-Kommando geraten hatten, den Endpunkt-Kontext
 * per Evaluate-Context-Kommando nachziehen — sonst bleiben Transfers,
 * die groesser als die anfangs geratene Paketgroesse sind, im Stall
 * haengen. */
static void evaluate_context_falls_noetig(struct xhci_geraet* g, uint8_t neue_max_paketgroesse) {
    if (!g || !g->aktiv) return;
    if (neue_max_paketgroesse == 0) return;
    if (neue_max_paketgroesse == g->max_paketgroesse) return;
    if (!g->eingabe_kontext) return;

    uint32_t fg = kontext_feldgroesse();
    uint8_t* eingabe = g->eingabe_kontext;

    uint32_t* input_control = (uint32_t*)eingabe;
    input_control[0] = 0;
    input_control[1] = (1u << 1);   /* nur A1 (EP0) wird ausgewertet */

    uint32_t* ep0_ctx = (uint32_t*)(eingabe + fg * 2);
    /* Nur das Paketgroessen-Feld aendern, den Rest (Ring-Zeiger usw.)
     * unveraendert lassen — der ist ja weiterhin derselbe Ring. */
    ep0_ctx[1] = (ep0_ctx[1] & 0x0000FFFFu) | ((uint32_t)neue_max_paketgroesse << 16);

    struct xhci_trb* eingereicht = command_einreihen(
        dma_phys(eingabe), 0, 0,
        (TRB_TYPE_EVALUATE_CTX_CMD << TRB_TYPE_SHIFT) | ((uint32_t)g->slot << 24));

    struct xhci_trb ergebnis;
    int code = auf_command_completion_warten(eingereicht, &ergebnis);
    if (code != TRB_COMPLETION_SUCCESS) {
        serial_debug_print("[xhci] Evaluate Context fehlgeschlagen.\n");
        return;
    }
    g->max_paketgroesse = neue_max_paketgroesse;
    serial_debug_print("[xhci] Endpunkt-Kontext auf echte Paketgroesse aktualisiert.\n");
}

/* Vorwaertsdeklaration — interrupt_events_verarbeiten() (direkt
 * darunter) ruft sie auf, ist aber aus Lesbarkeitsgruenden zuerst
 * aufgefuehrt (der Event-Verarbeitungspfad ist der wichtigere,
 * interessantere Teil). */
static void interrupt_trb_bestuecken(struct xhci_geraet* g, int platz, uint32_t cycle);

/* Alle aktuell anstehenden Events durchgehen und, falls es ein
 * Transfer-Event fuer den Interrupt-Endpunkt IRGENDEINES Geraets ist,
 * den Bericht in dessen "letzter Bericht"-Feld ablegen und den
 * Ringplatz sofort neu bestuecken. Getrennt von der Abhol-Funktion,
 * damit ein Aufruf fuer Geraet A auch Berichte von Geraet B
 * mitverarbeitet, die zufaellig zuerst im (gemeinsam genutzten)
 * Event-Ring liegen — sonst wuerden die bei B's naechstem eigenen
 * Aufruf schon wieder vom Ring verdraengt sein. */
/* Ein einzelnes Event, das NICHT das ist, worauf ein Aufrufer gerade
 * wartet, trotzdem korrekt behandeln, BEVOR es verworfen wird — vor
 * allem fuer Interrupt-Endpunkt-Berichte (Maus/Tastatur) entscheidend:
 * ohne das hier wuerde der zugehoerige Ringplatz nie neu bestueckt,
 * das Geraet haette irgendwann keinen gueltigen Platz mehr fuer neue
 * Berichte und wuerde PERMANENT verstummen.
 *
 * Ausgelagert aus interrupt_events_verarbeiten(), damit
 * auf_command_completion_warten() und xhci_bulk_transfer() — die
 * beide den GLEICHEN gemeinsamen Event-Ring mit ihrer eigenen,
 * einfachen Warteschleife durchsuchen — fremde Events genauso korrekt
 * weiterreichen koennen, statt sie stillschweigend zu verwerfen. Das
 * war der eigentliche Grund, warum Maus/Tastatur nach laengerer
 * Bulk-Aktivitaet zum USB-Stick (viele Aufrufe von
 * xhci_bulk_transfer()) irgendwann fuer immer aufgehoert haben, auf
 * Eingaben zu reagieren — jeder waehrenddessen "gestohlene" Bericht
 * hat einen Ringplatz auf Dauer unbrauchbar gemacht.
 *
 * Gibt 1 zurueck, wenn es sich um einen Interrupt-Bericht handelte
 * (unabhaengig vom Completion-Code) — der Aufrufer quittiert das
 * Event in JEDEM Fall trotzdem selbst hinterher, dieser Rueckgabewert
 * ist rein informativ. */
static int fremdes_event_weiterleiten(struct xhci_trb* ev) {
    uint32_t typ = (ev->control >> TRB_TYPE_SHIFT) & TRB_TYPE_MASK;
    if (typ != TRB_TYPE_TRANSFER_EVENT) return 0;

    uint64_t zeigt_auf = ((uint64_t)ev->parameter_hi << 32) | ev->parameter_lo;
    int code = (int)((ev->status >> 24) & 0xFF);

    /* Isochrone Eingabe (Kamera): Abschluss-Event eines Pakets, Laenge/Code merken. Ring-Underrun/-Overrun
     * (14/15) betreffen kein TRB und werden ignoriert (naechstes Einreihen klingelt neu). */
    for (int i = 0; i < XHCI_MAX_GERAETE; i++) {
        struct xhci_geraet* g = &geraete[i];
        if (!g->aktiv) continue;
        for (int k = 0; k < XHCI_IIN_MAX; k++) {
            struct xhci_iin* q = &g->iin[k];
            if (!q->ring) continue;
            uint64_t basis = dma_phys(q->ring);
            if (zeigt_auf < basis || zeigt_auf >= basis + (uint64_t)(XHCI_ISO_TRBS - 1) * sizeof(struct xhci_trb)) continue;
            if (code == 14 || code == 15) return 1;
            int idx = (int)((zeigt_auf - basis) / sizeof(struct xhci_trb));
            uint32_t rest = ev->status & 0xFFFFFF;
            uint32_t len = 0;
            if ((code == TRB_COMPLETION_SUCCESS || code == TRB_COMPLETION_SHORT_PACKET) && q->trb_len > rest)
                len = q->trb_len - rest;
            q->len[idx] = (uint16_t)len;
            q->code[idx] = (uint8_t)code;
            q->flag[idx] = 1;
            return 1;
        }
    }

    /* Isochrone Ausgabe: Abschluss-Event eines Pakets (nur Buchfuehrung, die Daten sind raus). */
    for (int i = 0; i < XHCI_MAX_GERAETE; i++) {
        struct xhci_geraet* g = &geraete[i];
        if (!g->aktiv || !g->iso_ring) continue;
        uint64_t basis = dma_phys(g->iso_ring);
        if (zeigt_auf < basis || zeigt_auf >= basis + (uint64_t)(XHCI_RING_TRBS - 1) * sizeof(struct xhci_trb)) continue;
        int idx = (int)((zeigt_auf - basis) / sizeof(struct xhci_trb));
        int n = (idx - g->iso_fertig + 1 + (XHCI_RING_TRBS - 1)) % (XHCI_RING_TRBS - 1);
        if (n > g->iso_ausstehend) n = g->iso_ausstehend;
        g->iso_ausstehend -= n;
        g->iso_fertig = (idx + 1) % (XHCI_RING_TRBS - 1);
        return 1;
    }

    /* Einmaliger Bulk-IN-Empfang (bulk_in_starten): Ergebnis festhalten, der Aufrufer holt es ab. */
    for (int i = 0; i < XHCI_MAX_GERAETE; i++) {
        struct xhci_geraet* g = &geraete[i];
        if (!g->aktiv) continue;
        for (int k = 0; k <= XHCI_BULK_X_MAX; k++) {
            struct xhci_bulk_async* as = &g->async_in[k];
            if (as->zustand != 1 || as->trb_phys != zeigt_auf) continue;
            if (code == TRB_COMPLETION_SUCCESS || code == TRB_COMPLETION_SHORT_PACKET) {
                uint32_t rest = ev->status & 0xFFFFFF;
                as->ist = (as->angefragt > rest) ? as->angefragt - rest : 0;
                as->zustand = 2;
            } else {
                as->zustand = 3;
            }
            return 1;
        }
    }

    for (int i = 0; i < XHCI_MAX_GERAETE; i++) {
        struct xhci_geraet* g = &geraete[i];
        if (!g->aktiv || !g->interrupt_ring) continue;

        struct xhci_trb* erwartetes_trb = &g->interrupt_ring[g->interrupt_bericht_index];
        if (zeigt_auf != dma_phys(erwartetes_trb)) continue;

        if (code == TRB_COMPLETION_SUCCESS || code == TRB_COMPLETION_SHORT_PACKET) {
            uint32_t restlaenge = ev->status & 0xFFFFFF;
            uint32_t angefragt = erwartetes_trb->status & 0xFFFFFF;
            uint32_t tatsaechlich = (angefragt > restlaenge) ? angefragt - restlaenge : 0;
            if (tatsaechlich > XHCI_INTERRUPT_BERICHT_MAX) tatsaechlich = XHCI_INTERRUPT_BERICHT_MAX;

            if (g->berichte_anzahl >= XHCI_BERICHT_WARTESCHLANGE_TIEFE) {
                g->berichte_kopf = (g->berichte_kopf + 1) % XHCI_BERICHT_WARTESCHLANGE_TIEFE;
                g->berichte_anzahl--;
            }
            int einreih_platz = (g->berichte_kopf + g->berichte_anzahl)
                                % XHCI_BERICHT_WARTESCHLANGE_TIEFE;
            memcpy(g->berichte_warteschlange[einreih_platz],
                  g->interrupt_puffer[g->interrupt_bericht_index], tatsaechlich);
            g->berichte_laenge[einreih_platz] = (uint8_t)tatsaechlich;
            g->berichte_anzahl++;
        }

        uint32_t alter_cycle = erwartetes_trb->control & TRB_CYCLE;
        interrupt_trb_bestuecken(g, g->interrupt_bericht_index, alter_cycle ^ 1);

        /* Link-TRB (letzter Platz im Ring): muss beim Durchqueren (direkt
         * nachdem der vorletzte Platz fertig ist) das Cycle-Bit der GERADE
         * ZU ENDE GEHENDEN Runde tragen (alter_cycle), nicht das geflippte
         * (alter_cycle^1) -- das war der urspruengliche Fehler (Link-TRB
         * bekam faelschlich schon den naechsten Rundenwert und die
         * Hardware hielt den Ring nach der allerersten Runde fuer leer).
         *
         * ZUSAETZLICH, und das ist der eigentlich entscheidende Punkt hier:
         * alter_cycle ist fuer JEDEN Platz INNERHALB derselben Runde
         * identisch (alle Plaetze einer Runde tragen dasselbe Cycle-Bit).
         * Das Link-TRB deshalb erst beim ALLERLETZTEN Platz der Runde
         * (Index RING_TRBS-2) zu aktualisieren, wie eine fruehere Version
         * dieses Fixes es tat, gibt der Software so gut wie KEIN
         * Zeitpolster: die Hardware kann den vorletzten Platz fertig
         * verarbeiten und augenblicklich zum Link-TRB weiterlaufen, noch
         * bevor dieses Hauptschleifen-getriebene, nicht interruptgesteuerte
         * System ueberhaupt dazu kommt, das zugehoerige Event zu
         * verarbeiten und das Link-TRB zu aktualisieren -- ein echtes
         * Wettrennen, das nur bei sehr schneller Software-Poll-Kadenz
         * zuverlaessig gewonnen wird. Genau das erklaert, warum der Fix in
         * einfachen/kurzen QEMU-Tests unauffaellig blieb, auf echter
         * Hardware mit einer schnell und laenger bewegten echten Maus
         * (deutlich mehr Berichte pro Sekunde als in jedem bisherigen Test)
         * aber weiterhin nach wenigen Sekunden zum exakt selben Stillstand
         * fuehrte: sobald die Hauptschleife (Fensterverwaltung, Rendering,
         * o.ae.) auch nur einmal laenger braucht als die Zeit fuer eine
         * volle Ringladung echter Bewegungsberichte, verliert die Software
         * dieses Rennen.
         *
         * Fix: das Link-TRB wird jetzt bei JEDEM verarbeiteten Bericht
         * dieser Runde neu geschrieben, nicht erst beim letzten. Der Wert
         * (alter_cycle) ist so oder so bei jedem Platz derselben Runde
         * gleich, das wiederholte Schreiben ist also reiner Zeitgewinn und
         * voellig gefahrlos (idempotent) -- dadurch steht der fuer den
         * naechsten Rundenwechsel noetige Wert schon ab dem ERSTEN Platz
         * der Runde bereit, also bis zu RING_TRBS-2 Berichte (eine fast
         * komplette Ringladung) FRUEHER als vorher, statt erst im letzten
         * moeglichen Augenblick. */
        g->interrupt_ring[XHCI_INTERRUPT_RING_TRBS - 1].control =
            (TRB_TYPE_LINK << TRB_TYPE_SHIFT) | (1u << 1) | alter_cycle;

        g->interrupt_klingeln = 1;
        g->interrupt_bericht_index++;
        if (g->interrupt_bericht_index >= XHCI_INTERRUPT_RING_TRBS - 1) {
            g->interrupt_bericht_index = 0;
        }
        return 1;
    }
    return 0;
}

static void interrupt_events_verarbeiten(void) {
    struct xhci_trb* ev;
    while ((ev = event_ansehen()) != 0) {
        fremdes_event_weiterleiten(ev);
        event_quittieren();
    }
    /* Ist die Hauptschleife laenger stehengeblieben, als der Ring Berichte fasst (63 Plaetze, eine Maus sendet 125-1000 je
     * Sekunde), hat die Hardware alle Plaetze verbraucht und den Ring fuer leer gehalten -- sie liest erst nach einer Doorbell
     * weiter. Die Plaetze sind jetzt wieder gueltig nachgelegt; einmal klingeln (auf einem laufenden Endpunkt harmlos). */
    for (int i = 0; i < XHCI_MAX_GERAETE; i++) {
        struct xhci_geraet* g = &geraete[i];
        if (!g->aktiv || !g->interrupt_ring || !g->interrupt_klingeln || !g->interrupt_dci) continue;
        g->interrupt_klingeln = 0;
        doorbell_klingeln(g->slot * 4, (uint32_t)g->interrupt_dci);
    }
}

/* Einen Ring-Platz mit einem frischen, gueltigen Normal-TRB
 * bestuecken — fuers Ersteinrichten UND fuers Nachbestuecken nach
 * jedem abgeholten Bericht. cycle ist der Wert, den DIESER Platz bei
 * seinem naechsten Durchlauf braucht (siehe Kommentar in
 * interrupt_events_verarbeiten() zur Cycle-Bit-Logik). Ruehrt das
 * Link-TRB NICHT an — das macht (mit eigener, andersartiger Cycle-
 * Logik) ausschliesslich der Aufrufer, siehe dort. */
static void interrupt_trb_bestuecken(struct xhci_geraet* g, int platz, uint32_t cycle) {
    struct xhci_trb* trb = &g->interrupt_ring[platz];
    uint64_t phys = dma_phys(g->interrupt_puffer[platz]);
    trb->parameter_lo = (uint32_t)(phys & 0xFFFFFFFF);
    trb->parameter_hi = (uint32_t)(phys >> 32);
    trb->status = g->interrupt_trb_laenge;
    trb->control = (TRB_TYPE_NORMAL << TRB_TYPE_SHIFT) | TRB_IOC | cycle;
}

static int xhci_interrupt_endpunkt_einrichten_c(uint8_t adresse, uint8_t ep_adresse,
                                       uint16_t max_paketgroesse, uint8_t intervall) {
    (void)intervall;   /* siehe Kommentar unten zum festen Intervall-Feld */

    struct xhci_geraet* g = geraet_finden(adresse);
    if (!g || !g->eingabe_kontext) {
        serial_debug_print("[xhci] interrupt_endpunkt_einrichten: Geraet nicht gefunden.\n");
        return 0;
    }

    uint8_t epnum = ep_adresse & 0x0F;
    int dci = 2 * (int)epnum + 1;   /* +1 = IN-Richtung, siehe xHCI-Spezifikation.
                                     * Boot-Protocol-Geraete haben immer nur den
                                     * einen IN-Endpunkt, OUT wird hier bewusst
                                     * nicht unterstuetzt. */
    if (dci < 2 || dci > 31) {
        serial_debug_print("[xhci] Ungueltiger Endpunkt-Index.\n");
        return 0;
    }

    /* Ring anlegen, alle nutzbaren Plaetze sofort mit gueltigen TRBs
     * bestuecken (cycle=1, wie beim EP0-Ring zu Beginn). */
    g->interrupt_ring = (struct xhci_trb*)dma_alloc_page();
    if (!g->interrupt_ring) {
        serial_debug_print("[xhci] Interrupt-Ring-Allokation fehlgeschlagen.\n");
        return 0;
    }
    memset(g->interrupt_ring, 0, 4096);
    g->interrupt_trb_laenge = (max_paketgroesse > 8) ? (uint8_t)(max_paketgroesse > 64 ? 64 : max_paketgroesse) : 8;
    g->interrupt_bericht_index = 0;
    g->berichte_kopf = 0;
    g->berichte_anzahl = 0;

    {
        struct xhci_trb* link = &g->interrupt_ring[XHCI_INTERRUPT_RING_TRBS - 1];
        uint64_t basis_phys = dma_phys(g->interrupt_ring);
        link->parameter_lo = (uint32_t)(basis_phys & 0xFFFFFFFF);
        link->parameter_hi = (uint32_t)(basis_phys >> 32);
        link->control = (TRB_TYPE_LINK << TRB_TYPE_SHIFT) | (1u << 1) | TRB_CYCLE;
    }
    for (int i = 0; i < XHCI_INTERRUPT_RING_TRBS - 1; i++) {
        interrupt_trb_bestuecken(g, i, 1);
    }

    /* Input-Kontext (schon vom Address-Device-Kommando vorhanden,
     * siehe geraet_adressieren) fuer Configure Endpoint wiederver-
     * wenden: Input-Control-Kontext neu befuellen (nur A[dci] plus
     * A0 fuer den aktualisierten Slot-Kontext), Slot-Kontext-
     * Eintragsanzahl auf den neuen hoechsten Endpunkt-Index anheben,
     * neuen Endpunkt-Kontext eintragen. */
    uint32_t fg = kontext_feldgroesse();
    uint8_t* eingabe = g->eingabe_kontext;

    uint32_t* input_control = (uint32_t*)eingabe;
    input_control[0] = 0;
    input_control[1] = (1u << 0) | (1u << (uint32_t)dci);

    uint32_t* slot_ctx = (uint32_t*)(eingabe + fg);
    slot_ctx[0] = ((uint32_t)dci << 27);   /* Context Entries = hoechster DCI */

    uint32_t* ep_ctx = (uint32_t*)(eingabe + fg * (uint32_t)(dci + 1));
    memset(ep_ctx, 0, fg);
    /* Intervall-Feld bewusst fest auf 3 gesetzt (~1ms bei der ueb-
     * lichen 125us-Basis) statt aus bInterval umgerechnet — fuer
     * Boot-Protocol-Tastatur/Maus reicht eine feste, ausreichend
     * schnelle Abfragerate; die genaue Umrechnung (unterschiedlich
     * fuer Low/Full-Speed vs. High/Super-Speed) waere fuer diesen
     * Zweck unnoetiger Aufwand. */
    ep_ctx[0] = 3u;
    ep_ctx[1] = (7u << 3)   /* EP Type = 7 = Interrupt IN */
              | ((uint32_t)max_paketgroesse << 16);
    uint64_t ring_phys = dma_phys(g->interrupt_ring) | 1u;   /* Cycle-Bit im Zeiger */
    ep_ctx[2] = (uint32_t)(ring_phys & 0xFFFFFFFF);
    ep_ctx[3] = (uint32_t)(ring_phys >> 32);
    ep_ctx[4] = (uint32_t)g->interrupt_trb_laenge;   /* Average TRB Length (Bits
                                          * 15:0) — derselbe Vertauschungsfehler wie
                                          * bei EP0 (siehe dort): "<<16" setzt in
                                          * Wirklichkeit "Max ESIT Payload". Hat
                                          * QEMU nie gestoert, war aber trotzdem
                                          * falsch. */

    struct xhci_trb* eingereicht = command_einreihen(
        dma_phys(eingabe), 0, 0,
        (TRB_TYPE_CONFIGURE_EP_CMD << TRB_TYPE_SHIFT) | ((uint32_t)g->slot << 24));

    struct xhci_trb ergebnis;
    int code = auf_command_completion_warten(eingereicht, &ergebnis);
    if (code != TRB_COMPLETION_SUCCESS) {
        serial_debug_print("[xhci] Configure Endpoint fehlgeschlagen.\n");
        return 0;
    }

    g->interrupt_dci = (uint8_t)dci; g->interrupt_klingeln = 0;
    /* Doorbell fuer diesen Endpunkt einmalig laeuten — versetzt ihn
     * in den "Running"-Zustand, danach fragt die Hardware das Geraet
     * selbststaendig im konfigurierten Intervall ab. */
    doorbell_klingeln(g->slot * 4, (uint32_t)dci);

    return 1;
}

static int xhci_interrupt_bericht_abholen_c(uint8_t adresse, uint8_t ep_adresse,
                                   void* puffer, uint16_t max_laenge) {
    (void)ep_adresse;   /* jedes Geraet hat aktuell nur einen Interrupt-
                         * Endpunkt, siehe usb.h — die Adresse allein
                         * reicht zur Zuordnung */

    /* Erst ALLE gerade anstehenden Events verarbeiten (fuer JEDES
     * Geraet, nicht nur das angefragte) — der Event-Ring wird von
     * allen Geraeten gemeinsam benutzt, ein Aufruf hier ist ein
     * guter, haeufig genug wiederkehrender Zeitpunkt, ihn insgesamt
     * abzuarbeiten. */
    interrupt_events_verarbeiten();

    struct xhci_geraet* g = geraet_finden(adresse);
    if (!g || !g->interrupt_ring) return -1;
    if (g->berichte_anzahl == 0) return 0;   /* nichts Neues */

    uint16_t n = g->berichte_laenge[g->berichte_kopf];
    if (n > max_laenge) n = max_laenge;
    memcpy(puffer, g->berichte_warteschlange[g->berichte_kopf], n);
    g->berichte_kopf = (g->berichte_kopf + 1) % XHCI_BERICHT_WARTESCHLANGE_TIEFE;
    g->berichte_anzahl--;
    return (int)n;
}

/* ─── Bulk-Endpunkte (Mass Storage, usb_msc.c) ─── */

static int xhci_bulk_endpunkt_einrichten_c(uint8_t adresse, uint8_t ep_adresse,
                                  uint16_t max_paketgroesse, int richtung_in) {
    struct xhci_geraet* g = geraet_finden(adresse);
    if (!g || !g->eingabe_kontext) {
        serial_debug_print("[xhci] bulk_endpunkt_einrichten: Geraet nicht gefunden.\n");
        return 0;
    }

    uint8_t epnum = ep_adresse & 0x0F;
    int dci = 2 * (int)epnum + (richtung_in ? 1 : 0);
    if (dci < 2 || dci > 31) {
        serial_debug_print("[xhci] Ungueltiger Bulk-Endpunkt-Index.\n");
        return 0;
    }

    {
        const char* hex = "0123456789ABCDEF";
        char zeile[96]; int p = 0;
        const char* txt = "[xhci] Bulk-EP einrichten: Adresse=0x"; int j = 0;
        while (txt[j]) zeile[p++] = txt[j++];
        zeile[p++] = hex[(ep_adresse >> 4) & 0xF];
        zeile[p++] = hex[ep_adresse & 0xF];
        const char* txt2 = " DCI="; j = 0;
        while (txt2[j]) zeile[p++] = txt2[j++];
        zeile[p++] = hex[(dci >> 4) & 0xF];
        zeile[p++] = hex[dci & 0xF];
        const char* txt3 = " MaxPaket="; j = 0;
        while (txt3[j]) zeile[p++] = txt3[j++];
        for (int nib = 3; nib >= 0; nib--) zeile[p++] = hex[(int)((max_paketgroesse >> (nib * 4)) & 0xF)];
        const char* txt4 = " Richtung="; j = 0;
        while (txt4[j]) zeile[p++] = txt4[j++];
        zeile[p++] = richtung_in ? 'I' : 'O';
        zeile[p] = 0;
        serial_debug_print(zeile);
        serial_debug_putc('\n');
    }

    struct bulk_ref br;
    bulk_ref_suchen(g, ep_adresse, richtung_in, 1, &br);
    struct xhci_trb** ring_feld = br.ring;
    *ring_feld = (struct xhci_trb*)dma_alloc_page();
    if (!*ring_feld) {
        serial_debug_print("[xhci] Bulk-Ring-Allokation fehlgeschlagen.\n");
        return 0;
    }
    memset(*ring_feld, 0, 4096);
    *br.index = 0; *br.cycle = 1; *br.dci = (uint8_t)dci;

    {
        struct xhci_trb* link = &(*ring_feld)[XHCI_RING_TRBS - 1];
        uint64_t basis_phys = dma_phys(*ring_feld);
        link->parameter_lo = (uint32_t)(basis_phys & 0xFFFFFFFF);
        link->parameter_hi = (uint32_t)(basis_phys >> 32);
        link->control = (TRB_TYPE_LINK << TRB_TYPE_SHIFT) | (1u << 1) | TRB_CYCLE;
    }

    /* Input-Kontext (schon vom Address-Device-Kommando vorhanden)
     * fuer Configure Endpoint wiederverwenden — genau dasselbe Muster
     * wie bei xhci_interrupt_endpunkt_einrichten() oben, nur mit
     * EP Type Bulk (2=OUT, 6=IN) statt Interrupt und ohne Intervall-
     * Feld (Bulk-Endpunkte haben keins). */
    uint32_t fg = kontext_feldgroesse();
    uint8_t* eingabe = g->eingabe_kontext;

    uint32_t* input_control = (uint32_t*)eingabe;
    input_control[0] = 0;
    input_control[1] = (1u << 0) | (1u << (uint32_t)dci);

    uint32_t* slot_ctx = (uint32_t*)(eingabe + fg);
    /* Context Entries darf nur WACHSEN — falls schon ein hoeherer DCI
     * konfiguriert ist (z.B. IN nach OUT), diesen nicht wieder
     * verkleinern. */
    uint32_t bisherige_entries = (slot_ctx[0] >> 27) & 0x1F;
    uint32_t neue_entries = (uint32_t)dci > bisherige_entries ? (uint32_t)dci : bisherige_entries;
    slot_ctx[0] = (slot_ctx[0] & 0x07FFFFFFu) | (neue_entries << 27);

    uint32_t* ep_ctx = (uint32_t*)(eingabe + fg * (uint32_t)(dci + 1));
    memset(ep_ctx, 0, fg);
    ep_ctx[1] = ((richtung_in ? 6u : 2u) << 3)   /* EP Type: 6=Bulk IN, 2=Bulk OUT */
              | (3u << 1)                          /* CErr = 3, wie bei EP0 */
              | ((uint32_t)max_paketgroesse << 16);
    uint64_t ring_phys = dma_phys(*ring_feld) | 1u;
    ep_ctx[2] = (uint32_t)(ring_phys & 0xFFFFFFFF);
    ep_ctx[3] = (uint32_t)(ring_phys >> 32);
    ep_ctx[4] = 512u;   /* Average TRB Length — grober Standardwert,
                         * wie bei EP0/Interrupt (Bits 15:0, siehe dort
                         * fuer den historischen Vertauschungsfehler). */

    struct xhci_trb* eingereicht = command_einreihen(
        dma_phys(eingabe), 0, 0,
        (TRB_TYPE_CONFIGURE_EP_CMD << TRB_TYPE_SHIFT) | ((uint32_t)g->slot << 24));

    struct xhci_trb ergebnis;
    int code = auf_command_completion_warten(eingereicht, &ergebnis);
    if (code != TRB_COMPLETION_SUCCESS) {
        serial_debug_print("[xhci] Configure Endpoint (Bulk) fehlgeschlagen.\n");
        return 0;
    }
    return 1;
}

/* ─── Echtes Zeitlimit fuer Bulk-Transfers ───
 * Vorher: 5.000.000 Schleifendurchlaeufe. Da jeder Durchlauf nur einen Speicherplatz im
 * Event-Ring ansieht, sind das auf einem schnellen Rechner nur einige Dutzend Millisekunden -
 * ein echter Stick, der kurz beschaeftigt ist (Flash-Schreiben, Aufwachen), wurde dadurch
 * zu frueh als "Zeitlimit" gewertet und der Endpunkt unnoetig zurueckgesetzt.
 * Jetzt: Zeit per Zeitstempelzaehler (TSC), einmalig gegen den PIT geeicht - das funktioniert
 * auch VOR sti() (Boot-Enumeration), wo timer_get_ticks() stillsteht. */
#define XHCI_BULK_TIMEOUT_IN_MS   1000u
#define XHCI_BULK_TIMEOUT_OUT_MS  2000u

static uint64_t tsc_pro_ms = 0;

static inline uint64_t tsc_lesen(void) {
    uint32_t lo, hi;
    __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
    return ((uint64_t)hi << 32) | lo;
}

static uint64_t tsc_ms_eichen(void) {
    if (!tsc_pro_ms) {
        uint64_t a = tsc_lesen();
        timer_busy_delay_ms(10);
        uint64_t b = tsc_lesen();
        uint64_t pro_ms = (b - a) / 10;
        tsc_pro_ms = (pro_ms >= 100000u) ? pro_ms : 2000000u;   /* unplausibel (<100 MHz) -> ~2 GHz annehmen */
    }
    return tsc_pro_ms;
}

/* Ein einzelner Bulk-Transfer, blockierend — Mass-Storage-Uebertragungen
 * sind hier immer klein genug (ein paar Sektoren/ein FAT32-Cluster),
 * um in EINE Normal-TRB zu passen (TRB Transfer Length ist 17 Bit,
 * max. 128KB) — keine Aufteilung auf mehrere TRBs noetig. */
static int xhci_bulk_transfer_c(uint8_t adresse, uint8_t ep_adresse,
                       void* daten, uint32_t laenge, int richtung_in) {
    if (serial_debug_viel) {
        const char* hex = "0123456789ABCDEF";
        char zeile[80]; int p = 0;
        const char* txt = "[xhci] bulk_transfer Start: Adresse=0x"; int j = 0;
        while (txt[j]) zeile[p++] = txt[j++];
        zeile[p++] = hex[(adresse >> 4) & 0xF];
        zeile[p++] = hex[adresse & 0xF];
        const char* txt2 = " EP=0x"; j = 0;
        while (txt2[j]) zeile[p++] = txt2[j++];
        zeile[p++] = hex[(ep_adresse >> 4) & 0xF];
        zeile[p++] = hex[ep_adresse & 0xF];
        const char* txt3 = " Laenge="; j = 0;
        while (txt3[j]) zeile[p++] = txt3[j++];
        for (int nib = 3; nib >= 0; nib--) zeile[p++] = hex[(int)((laenge >> (nib * 4)) & 0xF)];
        zeile[p] = 0;
        serial_debug_print(zeile);
        serial_debug_putc('\n');
    }
    uint64_t tsc_ms = tsc_ms_eichen();
    struct xhci_geraet* g = geraet_finden(adresse);
    if (!g) {
        serial_debug_print("[xhci] bulk_transfer: Geraet nicht gefunden!\n");
        return -1;
    }

    struct bulk_ref br;
    if (!bulk_ref_suchen(g, ep_adresse, richtung_in, 0, &br)) return -1;
    struct xhci_trb* ring = *br.ring;
    if (!ring) return -1;
    int* index = br.index;
    int* cycle = br.cycle;
    uint8_t dci = *br.dci;

    for (int versuch = 0; versuch < 2; versuch++) {
        if (*index >= XHCI_RING_TRBS - 1) {   /* Link-TRB ueberspringen, Cycle drehen */
            /* Link-TRB MUSS den ALTEN (noch nicht gedrehten) Zyklus
             * zeigen, wenn der Controller es erreicht — der neue Zyklus
             * gilt erst AB dem naechsten echten TRB (Index 0), nicht
             * schon fuer das Link-TRB selbst. Frueher stand hier
             * genau die falsche Reihenfolge (erst drehen, dann den
             * schon gedrehten Wert reinschreiben) — DAS war der
             * eigentliche, hartnaeckige Bug hinter den USB-Massen-
             * speicher-Aussetzern nach ca. 60+ Bulk-Transfers: der
             * Controller sah beim Erreichen des Link-TRB eine
             * Nichtuebereinstimmung und blieb dort fuer immer stehen,
             * lange bevor er den naechsten echten Transfer je zu sehen
             * bekam. Derselbe Fehler steckte identisch im Command-Ring
             * und im EP0-Ring — dort nur nie aufgefallen, weil in der
             * Praxis nie genug Transfers zusammenkamen, um einen Ring
             * ueberhaupt einmal zu fuellen. */
            ring[XHCI_RING_TRBS - 1].control =
                (TRB_TYPE_LINK << TRB_TYPE_SHIFT) | (1u << 1) | (uint32_t)*cycle;
            *index = 0;
            *cycle = !*cycle;
        }

        struct xhci_trb* trb = &ring[*index];
        uint64_t daten_phys = dma_phys(daten);
        trb->parameter_lo = (uint32_t)(daten_phys & 0xFFFFFFFF);
        trb->parameter_hi = (uint32_t)(daten_phys >> 32);
        trb->status = laenge & 0x1FFFFu;   /* TRB Transfer Length (Bits 16:0) */
        trb->control = (TRB_TYPE_NORMAL << TRB_TYPE_SHIFT)
                     | TRB_IOC   /* Completion-Event fuer diese eine TRB */
                     | (uint32_t)*cycle;

        (*index)++;
        if (serial_debug_viel) serial_debug_print("[xhci] bulk_transfer: TRB gebaut, klingle Doorbell...\n");
        doorbell_klingeln(g->slot * 4, (uint32_t)dci);
        if (serial_debug_viel) serial_debug_print("[xhci] bulk_transfer: Doorbell geklingelt, warte auf Event...\n");

        /* Auf das Completion-Event fuer GENAU diese TRB warten — dasselbe
         * Grundmuster wie auf_command_completion_warten(), nur gegen den
         * Event-Ring allgemein statt gegen den Command-Ring (Transfer
         * Event statt Command Completion Event, siehe event_ansehen()). */
        uint64_t trb_phys = dma_phys(trb);
        int gefunden = 0, fehler = 0;
        uint32_t restlaenge = 0;
        uint32_t letzter_code = 0;
        uint64_t t_start = tsc_lesen();
        uint64_t t_limit = tsc_ms * (richtung_in ? XHCI_BULK_TIMEOUT_IN_MS : XHCI_BULK_TIMEOUT_OUT_MS);
        for (;;) {
            struct xhci_trb* ev = event_ansehen();
            if (!ev) {
                if (tsc_lesen() - t_start > t_limit) break;   /* Zeitlimit */
                continue;
            }
            uint32_t typ = (ev->control >> TRB_TYPE_SHIFT) & TRB_TYPE_MASK;
            uint64_t ev_ptr = ((uint64_t)ev->parameter_hi << 32) | ev->parameter_lo;
            if (typ == TRB_TYPE_TRANSFER_EVENT && ev_ptr == trb_phys) {
                uint32_t code = (ev->status >> 24) & 0xFF;
                restlaenge = ev->status & 0xFFFFFFu;
                letzter_code = code;
                if (code != TRB_COMPLETION_SUCCESS && code != TRB_COMPLETION_SHORT_PACKET) {
                    fehler = 1;
                }
                gefunden = 1;
            } else {
                /* Fremdes Event (z.B. ein Interrupt-Bericht von Maus/
                 * Tastatur) — korrekt weiterreichen statt stillschweigend
                 * zu verwerfen, siehe fremdes_event_weiterleiten(). Ohne
                 * das ginge der zugehoerige Ringplatz fuer immer
                 * verloren — genau das hat Maus/Tastatur nach laengerer
                 * Bulk-Aktivitaet zum USB-Stick fuer immer verstummen
                 * lassen. */
                fremdes_event_weiterleiten(ev);
            }
            event_quittieren();
            if (gefunden) break;
        }

        if (gefunden && !fehler) {
            return (int)(laenge - restlaenge);
        }

        /* Fehlgeschlagen (Zeitlimit ODER ein echter Fehlercode wie
         * Stall=6) — der Endpunkt bleibt in xHCI nach so einem
         * Abschluss auf HALTED stehen (xHCI-Spezifikation 4.8.3,
         * dieselbe Regel wie bei EP0, siehe endpoint_zuruecksetzen()):
         * JEDER weitere Transfer auf diesem Endpunkt wuerde ohne
         * Wiederherstellung automatisch scheitern. Reset Endpoint +
         * Set TR Dequeue Pointer ausfuehren und GENAU EINMAL erneut
         * versuchen — bei einem echten, dauerhaften Geraeteproblem
         * (Stick tatsaechlich abgezogen o.ae.) wuerde auch der zweite
         * Versuch scheitern und wir geben ehrlich auf, statt endlos
         * zu wiederholen. */
        if (!gefunden) {
            serial_debug_print("[xhci] Bulk-Transfer: Zeitlimit, keine passende "
                               "Transfer-Event-TRB gefunden.\n");
            {
                const char* hex = "0123456789ABCDEF";
                char zeile[96]; int p = 0;
                const char* txt = "[xhci]   Ring-Index="; int j = 0;
                while (txt[j]) zeile[p++] = txt[j++];
                for (int nib = 1; nib >= 0; nib--) zeile[p++] = hex[(*index >> (nib * 4)) & 0xF];
                const char* txt2 = " Cycle="; j = 0;
                while (txt2[j]) zeile[p++] = txt2[j++];
                zeile[p++] = hex[*cycle & 0xF];
                const char* txt3 = " Event-Ring-Index="; j = 0;
                while (txt3[j]) zeile[p++] = txt3[j++];
                for (int nib = 1; nib >= 0; nib--) zeile[p++] = hex[(event_ring_index >> (nib * 4)) & 0xF];
                const char* txt4 = " Event-Ring-Cycle="; j = 0;
                while (txt4[j]) zeile[p++] = txt4[j++];
                zeile[p++] = hex[event_ring_cycle & 0xF];
                zeile[p] = 0;
                serial_debug_print(zeile);
                serial_debug_putc('\n');
            }
        } else {
            const char* hex = "0123456789ABCDEF";
            char zeile[48]; int p = 0;
            const char* txt = "[xhci] Bulk-Transfer: Completion-Code=0x"; int j = 0;
            while (txt[j]) zeile[p++] = txt[j++];
            zeile[p++] = hex[(letzter_code >> 4) & 0xF];
            zeile[p++] = hex[letzter_code & 0xF];
            zeile[p] = 0;
            serial_debug_print(zeile);
            serial_debug_putc('\n');
        }

        if (versuch == 0) {
            serial_debug_print("[xhci] Setze Bulk-Endpunkt zurueck und versuche erneut...\n");
            bulk_endpoint_zuruecksetzen(g, dci, ring, index, cycle);
        }
    }

    return -1;
}

/* Einmaligen Bulk-IN-Empfang scharf machen, OHNE zu warten. Das Ergebnis kommt als Transfer-Event
 * und wird in fremdes_event_weiterleiten() festgehalten. Rueckgabe 1 = scharf, 0 = nicht moeglich. */
static struct xhci_bulk_async* bulk_async_finden(struct xhci_geraet* g, uint8_t dci, int anlegen) {
    for (int k = 0; k <= XHCI_BULK_X_MAX; k++) if (g->async_in[k].dci == dci) return &g->async_in[k];
    if (anlegen) for (int k = 0; k <= XHCI_BULK_X_MAX; k++) if (!g->async_in[k].dci) { g->async_in[k].dci = dci; return &g->async_in[k]; }
    return 0;
}

static int xhci_bulk_in_starten_c(uint8_t adresse, uint8_t ep_adresse, void* daten, uint32_t laenge) {
    struct xhci_geraet* g = geraet_finden(adresse);
    if (!g || laenge == 0 || laenge > 0x1FFFFu) return 0;
    struct bulk_ref br;
    if (!bulk_ref_suchen(g, ep_adresse, 1, 0, &br) || !*br.ring) return 0;
    struct xhci_bulk_async* as = bulk_async_finden(g, *br.dci, 1);
    if (!as || as->zustand != 0) return 0;
    struct xhci_trb* ring = *br.ring;
    if (*br.index >= XHCI_RING_TRBS - 1) {   /* Link-TRB: alter Zyklus, dann drehen (wie im blockierenden Weg) */
        ring[XHCI_RING_TRBS - 1].control =
            (TRB_TYPE_LINK << TRB_TYPE_SHIFT) | (1u << 1) | (uint32_t)*br.cycle;
        *br.index = 0;
        *br.cycle = !*br.cycle;
    }
    struct xhci_trb* trb = &ring[*br.index];
    uint64_t daten_phys = dma_phys(daten);
    trb->parameter_lo = (uint32_t)(daten_phys & 0xFFFFFFFF);
    trb->parameter_hi = (uint32_t)(daten_phys >> 32);
    trb->status = laenge & 0x1FFFFu;
    as->trb_phys = dma_phys(trb);
    as->angefragt = laenge;
    as->ist = 0;
    as->zustand = 1;
    trb->control = (TRB_TYPE_NORMAL << TRB_TYPE_SHIFT) | TRB_IOC | (uint32_t)*br.cycle;
    (*br.index)++;
    doorbell_klingeln(g->slot * 4, (uint32_t)*br.dci);
    return 1;
}

/* Ergebnis abholen: >0 = Bytes empfangen (Empfang ist danach wieder frei), 0 = laeuft noch,
 * -1 = Fehler (Endpunkt wurde zurueckgesetzt, Empfang wieder frei). */
static int xhci_bulk_in_ergebnis_c(uint8_t adresse, uint8_t ep_adresse) {
    interrupt_events_verarbeiten();
    struct xhci_geraet* g = geraet_finden(adresse);
    if (!g) return -1;
    struct xhci_bulk_async* as = bulk_async_finden(g, (uint8_t)(2 * (ep_adresse & 0x0F) + 1), 0);
    if (!as) return -1;   /* nichts scharf gemacht */
    if (as->zustand == 1) return 0;
    if (as->zustand == 2) {
        as->zustand = 0;
        return as->ist ? (int)as->ist : -2;   /* -2: leeres Paket, wieder frei */
    }
    if (as->zustand == 3) {
        struct bulk_ref br;
        if (bulk_ref_suchen(g, (uint8_t)(as->dci >> 1), 1, 0, &br) && *br.ring)
            bulk_endpoint_zuruecksetzen(g, *br.dci, *br.ring, br.index, br.cycle);
        as->zustand = 0;
        return -1;
    }
    return -1;   /* nichts scharf gemacht */
}

/* ─── Bulk-Endpunkte mit Streams (USB Attached SCSI, usb_msc.c) ─── Nov 2026
 *
 * UAS braucht vier Bulk-Endpunkte (Befehl OUT, Status IN, Daten IN, Daten OUT); an SuperSpeed
 * laufen Status/Daten ueber Streams: je Stream ein eigener Transfer-Ring, das Geraet waehlt,
 * welcher Stream gerade dran ist. So koennen mehrere Befehle gleichzeitig unterwegs sein.
 *
 *   Endpunkt-Kontext: MaxPStreams (DW0 14:10) = 2 -> Primary Stream Array mit 8 Eintraegen
 *   (Stream-IDs 1..7, Eintrag 0 reserviert), LSA = 1 (lineares Feld), TR-Dequeue-Feld zeigt
 *   auf das Stream-Kontext-Feld. Jeder Stream-Kontext: Ring | DCS | SCT=1 (Primary TR).
 *   Doorbell: DCI | (Stream-ID << 16).
 * Kann der Controller keine Streams (HCCPARAMS1.MaxPSASize = 0) oder das Geraet nicht
 * (Companion-Deskriptor), gibt es einen normalen Ring je Endpunkt (UAS an USB 2.0 arbeitet
 * dann mit "Read/Write Ready"-Meldungen, siehe usb_msc.c).
 * Die bestehenden Bulk-Wege (bulk_in_ring/bulk_out_ring) bleiben unveraendert; die Ringe
 * kommen aus einem festen Vorrat und werden beim naechsten Geraet wiederverwendet. */
#define TRB_TYPE_STOP_EP_CMD 15
#define XHCI_SEP_MAX 4
#define XHCI_SEP_STREAMS 8               /* Feldgroesse; nutzbar 1..7 */
#define XHCI_SEP_SAETZE 2

struct xhci_sep {
    uint8_t ep_adresse;                  /* 0 = unbenutzt */
    uint8_t dci;
    uint8_t streams;                     /* 0 = ein Ring (ring[0]), sonst XHCI_SEP_STREAMS */
    struct xhci_trb* ring[XHCI_SEP_STREAMS];
    int idx[XHCI_SEP_STREAMS], cyc[XHCI_SEP_STREAMS];
    uint64_t* sctx;                      /* Stream-Kontext-Feld (16 Byte je Eintrag) */
};
struct xhci_sep_satz {
    struct xhci_sep ep[XHCI_SEP_MAX];
    int angelegt;
};
static struct xhci_sep_satz xhci_sep_vorrat[XHCI_SEP_SAETZE];

static int sep_satz_frei(int nr) {   /* 1-basiert */
    for (int c = 0; c < XHCI_MAX_CTRL; c++) {
        struct xhci_ctrl* k = &ctrl_pool[c];
        for (int i = 0; i < XHCI_MAX_GERAETE; i++)
            if (k->s_geraete[i].aktiv && k->s_geraete[i].sep_satz == nr) return 0;
    }
    return 1;
}

static void sep_ring_leeren(struct xhci_trb* r) {
    memset(r, 0, 4096);
    struct xhci_trb* link = &r[XHCI_RING_TRBS - 1];
    uint64_t b = dma_phys(r);
    link->parameter_lo = (uint32_t)(b & 0xFFFFFFFF);
    link->parameter_hi = (uint32_t)(b >> 32);
    link->control = (TRB_TYPE_LINK << TRB_TYPE_SHIFT) | (1u << 1) | TRB_CYCLE;
}

static struct xhci_sep* sep_finden(struct xhci_geraet* g, uint8_t ep_adresse) {
    if (!g->sep_satz) return 0;
    struct xhci_sep_satz* s = &xhci_sep_vorrat[g->sep_satz - 1];
    for (int i = 0; i < XHCI_SEP_MAX; i++) if (s->ep[i].ep_adresse == ep_adresse) return &s->ep[i];
    return 0;
}

/* Wie viele Streams dieser Controller je Endpunkt kann (0 = keine). */
static int xhci_streams_moeglich_c(void) {
    uint32_t psa = (hccparams1 >> 12) & 0xF;   /* MaxPSASize: 2^(n+1) Eintraege */
    if (psa == 0) return 0;
    int n = 1 << (psa + 1);
    return n >= XHCI_SEP_STREAMS ? XHCI_SEP_STREAMS - 1 : n - 1;
}

/* Bis zu vier Endpunkte in EINEM Configure-Endpoint-Kommando einrichten. Bisher eingerichtete
 * Bulk-Endpunkte desselben Geraets (BOT-Weg) mit derselben Nummer werden dabei abgemeldet.
 * streams_wunsch[i] > 0: Endpunkt mit Streams (nur wenn Controller und Geraet es koennen).
 * Rueckgabe: 1 = ok (*streams_ist = nutzbare Stream-IDs, 0 = ohne Streams), 0 = Fehler. */
static int xhci_sep_einrichten_c(uint8_t adresse, int n, const uint8_t* ep_adr, const uint16_t* mps,
                                 const uint8_t* burst, const uint8_t* streams_wunsch, int* streams_ist) {
    struct xhci_geraet* g = geraet_finden(adresse);
    if (!g || !g->eingabe_kontext || n < 1 || n > XHCI_SEP_MAX) return 0;
    if (!g->sep_satz) {
        for (int k = 1; k <= XHCI_SEP_SAETZE; k++) if (sep_satz_frei(k)) { g->sep_satz = k; break; }
        if (!g->sep_satz) { serial_debug_print("[xhci] UAS: kein freier Ringsatz.\n"); return 0; }
    }
    struct xhci_sep_satz* satz = &xhci_sep_vorrat[g->sep_satz - 1];
    int moegl = xhci_streams_moeglich_c();
    int str = 0;
    for (int i = 0; i < n; i++) if (streams_wunsch[i]) { str = moegl; if (streams_wunsch[i] < str) str = streams_wunsch[i]; }
    if (str < 2) str = 0;   /* nur 1 Stream lohnt nicht, dann ohne */
    *streams_ist = str;

    /* Ringe anlegen (einmalig je Satz) */
    if (!satz->angelegt) {
        for (int i = 0; i < XHCI_SEP_MAX; i++) {
            for (int s = 0; s < XHCI_SEP_STREAMS; s++) {
                satz->ep[i].ring[s] = (struct xhci_trb*)dma_alloc_page();
                if (!satz->ep[i].ring[s]) return 0;
            }
            satz->ep[i].sctx = (uint64_t*)dma_alloc_page();
            if (!satz->ep[i].sctx) return 0;
        }
        satz->angelegt = 1;
    }

    uint32_t fg = kontext_feldgroesse();
    uint8_t* eingabe = g->eingabe_kontext;
    uint32_t* input_control = (uint32_t*)eingabe;
    input_control[0] = 0;
    input_control[1] = 1u;   /* A0: Slot-Kontext (Context Entries) */
    uint32_t* slot_ctx = (uint32_t*)(eingabe + fg);
    uint32_t entries = (slot_ctx[0] >> 27) & 0x1F;

    for (int i = 0; i < n; i++) {
        struct xhci_sep* e = &satz->ep[i];
        int rin = (ep_adr[i] & 0x80) != 0;
        int dci = 2 * (int)(ep_adr[i] & 0x0F) + (rin ? 1 : 0);
        if (dci < 2 || dci > 31) return 0;
        /* schon belegt (BOT-Ring, frueherer UAS-Versuch)? -> abmelden und neu anmelden */
        if ((g->bulk_in_ring && g->bulk_in_dci == dci) || (g->bulk_out_ring && g->bulk_out_dci == dci) ||
            (e->ep_adresse && e->dci == dci))
            input_control[0] |= 1u << dci;
        for (int k = 0; k < XHCI_SEP_MAX; k++)   /* ein anderer Eintrag des Satzes mit dieser DCI */
            if (k != i && satz->ep[k].ep_adresse && satz->ep[k].dci == dci) { input_control[0] |= 1u << dci; satz->ep[k].ep_adresse = 0; }
        if (g->bulk_in_ring && g->bulk_in_dci == dci) g->bulk_in_ring = 0;
        if (g->bulk_out_ring && g->bulk_out_dci == dci) g->bulk_out_ring = 0;
        input_control[1] |= 1u << dci;
        if ((uint32_t)dci > entries) entries = (uint32_t)dci;

        e->ep_adresse = ep_adr[i];
        e->dci = (uint8_t)dci;
        e->streams = (streams_wunsch[i] && str) ? XHCI_SEP_STREAMS : 0;
        for (int s = 0; s < XHCI_SEP_STREAMS; s++) { sep_ring_leeren(e->ring[s]); e->idx[s] = 0; e->cyc[s] = 1; }

        uint32_t* ep_ctx = (uint32_t*)(eingabe + fg * (uint32_t)(dci + 1));
        memset(ep_ctx, 0, fg);
        ep_ctx[1] = ((rin ? 6u : 2u) << 3) | (3u << 1) | ((uint32_t)burst[i] << 8) | ((uint32_t)mps[i] << 16);
        uint64_t zeiger;
        if (e->streams) {
            memset(e->sctx, 0, 4096);
            for (int s = 1; s < XHCI_SEP_STREAMS; s++)
                e->sctx[2 * s] = dma_phys(e->ring[s]) | 1u /* DCS */ | (1u << 1) /* SCT: Primary TR */;
            ep_ctx[0] = (2u << 10) /* MaxPStreams: 8 Eintraege */ | (1u << 15) /* LSA */;
            zeiger = dma_phys(e->sctx);
        } else {
            zeiger = dma_phys(e->ring[0]) | 1u;
        }
        ep_ctx[2] = (uint32_t)(zeiger & 0xFFFFFFFF);
        ep_ctx[3] = (uint32_t)(zeiger >> 32);
        ep_ctx[4] = rin ? 4096u : 2048u;
    }
    for (int k = n; k < XHCI_SEP_MAX; k++) satz->ep[k].ep_adresse = 0;
    slot_ctx[0] = (slot_ctx[0] & 0x07FFFFFFu) | (entries << 27);

    struct xhci_trb* eingereicht = command_einreihen(dma_phys(eingabe), 0, 0,
        (TRB_TYPE_CONFIGURE_EP_CMD << TRB_TYPE_SHIFT) | ((uint32_t)g->slot << 24));
    struct xhci_trb erg;
    int code = auf_command_completion_warten(eingereicht, &erg);
    input_control[0] = 0;
    if (code != TRB_COMPLETION_SUCCESS) {
        serial_debug_print("[xhci] UAS: Configure Endpoint fehlgeschlagen, Code=0x");
        serial_debug_put_hex((uint32_t)code, 2); serial_debug_print("\n");
        for (int i = 0; i < n; i++) satz->ep[i].ep_adresse = 0;
        return 0;
    }
    serial_debug_print(str ? "[xhci] UAS: 4 Endpunkte mit Streams eingerichtet\n" : "[xhci] UAS: Endpunkte ohne Streams eingerichtet\n");
    return 1;
}

/* Die zusaetzlichen Endpunkte wieder abmelden (Rueckfall auf den BOT-Weg). */
static void xhci_sep_entfernen_c(uint8_t adresse) {
    struct xhci_geraet* g = geraet_finden(adresse);
    if (!g || !g->sep_satz || !g->eingabe_kontext) return;
    struct xhci_sep_satz* satz = &xhci_sep_vorrat[g->sep_satz - 1];
    uint32_t* input_control = (uint32_t*)g->eingabe_kontext;
    input_control[0] = 0; input_control[1] = 1u;
    for (int i = 0; i < XHCI_SEP_MAX; i++)
        if (satz->ep[i].ep_adresse) { input_control[0] |= 1u << satz->ep[i].dci; satz->ep[i].ep_adresse = 0; }
    if (input_control[0]) {
        struct xhci_trb* eingereicht = command_einreihen(dma_phys(g->eingabe_kontext), 0, 0,
            (TRB_TYPE_CONFIGURE_EP_CMD << TRB_TYPE_SHIFT) | ((uint32_t)g->slot << 24));
        struct xhci_trb erg;
        auf_command_completion_warten(eingereicht, &erg);
    }
    input_control[0] = 0;
    g->sep_satz = 0;
}

/* Alle zusaetzlichen Endpunkte anhalten und auf leere Ringe setzen (nach Fehler/Abbruch:
 * nicht abgeschlossene TRBs verwerfen). Stop Endpoint, bei "halted" Reset Endpoint, dann
 * Set TR Dequeue Pointer je Ring/Stream. */
static void xhci_sep_zuruecksetzen_c(uint8_t adresse) {
    struct xhci_geraet* g = geraet_finden(adresse);
    if (!g || !g->sep_satz) return;
    struct xhci_sep_satz* satz = &xhci_sep_vorrat[g->sep_satz - 1];
    for (int i = 0; i < XHCI_SEP_MAX; i++) {
        struct xhci_sep* e = &satz->ep[i];
        if (!e->ep_adresse) continue;
        struct xhci_trb erg;
        struct xhci_trb* t = command_einreihen(0, 0, 0, (TRB_TYPE_STOP_EP_CMD << TRB_TYPE_SHIFT) | ((uint32_t)g->slot << 24) | ((uint32_t)e->dci << 16));
        int code = auf_command_completion_warten(t, &erg);
        if (code != TRB_COMPLETION_SUCCESS) {   /* Context State Error: Endpunkt steht auf "halted" */
            t = command_einreihen(0, 0, 0, (TRB_TYPE_RESET_EP_CMD << TRB_TYPE_SHIFT) | ((uint32_t)g->slot << 24) | ((uint32_t)e->dci << 16));
            auf_command_completion_warten(t, &erg);
        }
        int von = e->streams ? 1 : 0, bis = e->streams ? XHCI_SEP_STREAMS : 1;
        for (int s = von; s < bis; s++) {
            sep_ring_leeren(e->ring[s]); e->idx[s] = 0; e->cyc[s] = 1;
            uint64_t dq = dma_phys(e->ring[s]) | 1u | (e->streams ? (1u << 1) : 0);
            t = command_einreihen((uint32_t)(dq & 0xFFFFFFFF), (uint32_t)(dq >> 32), e->streams ? ((uint32_t)s << 16) : 0,
                                  (TRB_TYPE_SET_TR_DEQUEUE_CMD << TRB_TYPE_SHIFT) | ((uint32_t)g->slot << 24) | ((uint32_t)e->dci << 16));
            auf_command_completion_warten(t, &erg);
        }
    }
}

/* Mehrere Bulk-Transfers einreihen (in der gegebenen Reihenfolge, je Eintrag ein Normal-TRB,
 * Puffer duerfen keine 64-KB-Grenze kreuzen) und auf ihren Abschluss warten. Gewartet wird,
 * bis alle Eintraege mit "muss" fertig sind; die uebrigen bekommen danach noch eine kurze
 * Nachfrist (Datenphase ohne Daten, z.B. Befehl abgelehnt). Rueckgabe: 0 = alle "muss" fertig,
 * -1 = Zeitlimit/Fehler. Nicht abgeschlossene oder fehlerhafte Transfers: der Aufrufer ruft
 * xhci_sep_zuruecksetzen(). */
static int xhci_sep_transfers_c(uint8_t adresse, struct xhci_sep_auftrag* a, int n, uint32_t zeitlimit_ms) {
    struct xhci_geraet* g = geraet_finden(adresse);
    if (!g) return -1;
    uint64_t tsc_ms = tsc_ms_eichen();
    for (int i = 0; i < n; i++) {
        a[i].fertig = 0; a[i].ergebnis = -1; a[i].code = 0;
        struct xhci_sep* e = sep_finden(g, a[i].ep_adresse);
        if (!e) return -1;
        int s = e->streams ? a[i].stream : 0;
        if (e->streams && (s < 1 || s >= XHCI_SEP_STREAMS)) return -1;
        struct xhci_trb* ring = e->ring[s];
        if (e->idx[s] >= XHCI_RING_TRBS - 1) {
            ring[XHCI_RING_TRBS - 1].control = (TRB_TYPE_LINK << TRB_TYPE_SHIFT) | (1u << 1) | (uint32_t)e->cyc[s];
            e->idx[s] = 0;
            e->cyc[s] = !e->cyc[s];
        }
        struct xhci_trb* trb = &ring[e->idx[s]];
        uint64_t dp = dma_phys(a[i].daten);
        trb->parameter_lo = (uint32_t)(dp & 0xFFFFFFFF);
        trb->parameter_hi = (uint32_t)(dp >> 32);
        trb->status = a[i].laenge & 0x1FFFFu;
        a[i].trb_phys = dma_phys(trb);
        trb->control = (TRB_TYPE_NORMAL << TRB_TYPE_SHIFT) | TRB_IOC | (1u << 2) /* ISP */ | (uint32_t)e->cyc[s];
        e->idx[s]++;
        doorbell_klingeln(g->slot * 4, (uint32_t)e->dci | ((uint32_t)s << 16));
    }
    uint64_t t0 = tsc_lesen(), limit = tsc_ms * zeitlimit_ms, nachfrist = 0;
    for (;;) {
        int offen_muss = 0, offen = 0;
        for (int i = 0; i < n; i++) if (!a[i].fertig) { offen++; if (a[i].muss) offen_muss++; }
        if (!offen) return 0;
        if (!offen_muss) {
            if (!nachfrist) nachfrist = tsc_lesen();
            else if (tsc_lesen() - nachfrist > tsc_ms * 5) return 0;
        }
        struct xhci_trb* ev = event_ansehen();
        if (!ev) {
            if (tsc_lesen() - t0 > limit) return -1;
            continue;
        }
        uint32_t typ = (ev->control >> TRB_TYPE_SHIFT) & TRB_TYPE_MASK;
        uint64_t ptr = ((uint64_t)ev->parameter_hi << 32) | ev->parameter_lo;
        int meins = 0;
        if (typ == TRB_TYPE_TRANSFER_EVENT) {
            for (int i = 0; i < n; i++) {
                if (a[i].fertig || a[i].trb_phys != ptr) continue;
                uint32_t code = (ev->status >> 24) & 0xFF;
                uint32_t rest = ev->status & 0xFFFFFFu;
                a[i].code = (uint8_t)code;
                a[i].ergebnis = (code == TRB_COMPLETION_SUCCESS || code == TRB_COMPLETION_SHORT_PACKET)
                              ? (int)(a[i].laenge > rest ? a[i].laenge - rest : 0) : -1;
                a[i].fertig = 1;
                meins = 1;
                break;
            }
        }
        if (!meins) fremdes_event_weiterleiten(ev);
        event_quittieren();
        if (meins) for (int i = 0; i < n; i++)
            if (a[i].fertig && a[i].ergebnis < 0 && a[i].muss) return -1;   /* Fehler: nicht weiter warten */
    }
}

/* ─── Isochrone Ausgabe (USB-Audio) ─── */
#define TRB_TYPE_ISOCH 5

/* Endpunkt als Isochron-OUT einrichten (Configure Endpoint). Rueckgabe 1 = ok. */
static int xhci_iso_out_einrichten_c(uint8_t adresse, uint8_t ep_adresse, uint16_t mps, uint8_t binterval) {
    struct xhci_geraet* g = geraet_finden(adresse);
    if (!g || !g->eingabe_kontext || g->iso_ring || mps == 0 || mps > 1023) return 0;
    int dci = 2 * (int)(ep_adresse & 0x0F);   /* OUT */
    if (dci < 2 || dci > 31) return 0;

    g->iso_ring = (struct xhci_trb*)dma_alloc_page();
    g->iso_slot_gr = ((uint32_t)mps + 63u) & ~63u;
    g->iso_puffer = (uint8_t*)dma_alloc((size_t)g->iso_slot_gr * (XHCI_RING_TRBS - 1), 64);
    if (!g->iso_ring || !g->iso_puffer) { g->iso_ring = 0; return 0; }
    memset(g->iso_ring, 0, 4096);
    g->iso_index = 0; g->iso_cycle = 1; g->iso_dci = (uint8_t)dci;
    g->iso_fertig = 0; g->iso_ausstehend = 0; g->iso_frame = 0;
    {
        struct xhci_trb* link = &g->iso_ring[XHCI_RING_TRBS - 1];
        uint64_t basis_phys = dma_phys(g->iso_ring);
        link->parameter_lo = (uint32_t)(basis_phys & 0xFFFFFFFF);
        link->parameter_hi = (uint32_t)(basis_phys >> 32);
        link->control = (TRB_TYPE_LINK << TRB_TYPE_SHIFT) | (1u << 1) | TRB_CYCLE;
    }

    uint32_t fg = kontext_feldgroesse();
    uint8_t* eingabe = g->eingabe_kontext;
    uint32_t* input_control = (uint32_t*)eingabe;
    input_control[0] = 0;
    input_control[1] = (1u << 0) | (1u << (uint32_t)dci);
    uint32_t* slot_ctx = (uint32_t*)(eingabe + fg);
    uint32_t speed = (slot_ctx[0] >> 20) & 0xF;
    uint32_t bisherige = (slot_ctx[0] >> 27) & 0x1F;
    uint32_t neue = (uint32_t)dci > bisherige ? (uint32_t)dci : bisherige;
    slot_ctx[0] = (slot_ctx[0] & 0x07FFFFFFu) | (neue << 27);

    uint32_t bi = binterval ? binterval : 1;
    uint32_t interval = (speed >= 3) ? (bi - 1) : (bi + 2);   /* Full/Low: Frames -> 125-us-Exponent; High: Mikroframes */
    uint32_t* ep_ctx = (uint32_t*)(eingabe + fg * (uint32_t)(dci + 1));
    memset(ep_ctx, 0, fg);
    ep_ctx[0] = interval << 16;
    ep_ctx[1] = (1u << 3)                     /* EP Type 1 = Isoch OUT, CErr = 0 */
              | ((uint32_t)mps << 16);
    uint64_t ring_phys = dma_phys(g->iso_ring) | 1u;
    ep_ctx[2] = (uint32_t)(ring_phys & 0xFFFFFFFF);
    ep_ctx[3] = (uint32_t)(ring_phys >> 32);
    ep_ctx[4] = (uint32_t)mps | ((uint32_t)mps << 16);   /* Average TRB Length | Max ESIT Payload */

    struct xhci_trb* eingereicht = command_einreihen(
        dma_phys(eingabe), 0, 0,
        (TRB_TYPE_CONFIGURE_EP_CMD << TRB_TYPE_SHIFT) | ((uint32_t)g->slot << 24));
    struct xhci_trb ergebnis;
    int code = auf_command_completion_warten(eingereicht, &ergebnis);
    if (code != TRB_COMPLETION_SUCCESS) {
        serial_debug_print("[xhci] Configure Endpoint (Isoch) fehlgeschlagen.\n");
        g->iso_ring = 0;
        return 0;
    }
    return 1;
}

static int xhci_iso_out_frei_c(uint8_t adresse, uint8_t ep_adresse) {
    (void)ep_adresse;
    interrupt_events_verarbeiten();
    struct xhci_geraet* g = geraet_finden(adresse);
    if (!g || !g->iso_ring) return 0;
    return (XHCI_RING_TRBS - 1) - g->iso_ausstehend;
}

/* n Pakete (je ein Frame) einreihen; die Daten werden in den eigenen Pufferbereich kopiert.
 * Rueckgabe: Anzahl eingereihter Pakete (0, wenn kein Platz). */
static int xhci_iso_out_queue_c(uint8_t adresse, uint8_t ep_adresse, const void* daten,
                                const uint16_t* laengen, int n) {
    (void)ep_adresse;
    struct xhci_geraet* g = geraet_finden(adresse);
    if (!g || !g->iso_ring || n <= 0) return 0;
    interrupt_events_verarbeiten();
    int frei = (XHCI_RING_TRBS - 1) - g->iso_ausstehend;
    if (n > frei) n = frei;
    if (n <= 0) return 0;

    if (g->iso_ausstehend == 0) {   /* Ring leer: neu aufsetzen, einige Frames in der Zukunft starten */
        uint32_t mf = mmio_r32(rt_basis, 0x00) & 0x3FFF;
        g->iso_frame = ((mf >> 3) + 4u) & 0x7FFu;
    }
    const uint8_t* src = (const uint8_t*)daten;
    for (int k = 0; k < n; k++) {
        if (g->iso_index >= XHCI_RING_TRBS - 1) {
            g->iso_ring[XHCI_RING_TRBS - 1].control =
                (TRB_TYPE_LINK << TRB_TYPE_SHIFT) | (1u << 1) | (uint32_t)g->iso_cycle;
            g->iso_index = 0;
            g->iso_cycle = !g->iso_cycle;
        }
        int idx = g->iso_index;
        uint32_t len = laengen[k];
        if (len > g->iso_slot_gr) len = g->iso_slot_gr;
        uint8_t* ziel = g->iso_puffer + (size_t)idx * g->iso_slot_gr;
        memcpy(ziel, src, len);
        src += laengen[k];
        struct xhci_trb* trb = &g->iso_ring[idx];
        uint64_t p = dma_phys(ziel);
        trb->parameter_lo = (uint32_t)(p & 0xFFFFFFFF);
        trb->parameter_hi = (uint32_t)(p >> 32);
        trb->status = len & 0x1FFFFu;
        uint32_t ioc = ((k % 8) == 7 || k == n - 1) ? TRB_IOC : 0;
        trb->control = (TRB_TYPE_ISOCH << TRB_TYPE_SHIFT) | ioc | (g->iso_frame << 20) | (uint32_t)g->iso_cycle;
        g->iso_frame = (g->iso_frame + 1) & 0x7FFu;
        g->iso_index++;
        g->iso_ausstehend++;
    }
    doorbell_klingeln(g->slot * 4, (uint32_t)g->iso_dci);
    return n;
}


/* ─── Isochrone Eingabe (Kamera, uvc.c) ─── */
static struct xhci_iin* iin_finden(struct xhci_geraet* g, uint8_t ep_adresse, int neu) {
    uint8_t dci = (uint8_t)(2 * (ep_adresse & 0x0F) + 1);
    for (int k = 0; k < XHCI_IIN_MAX; k++) if (g->iin[k].dci == dci) return &g->iin[k];
    if (!neu) return 0;
    for (int k = 0; k < XHCI_IIN_MAX; k++) if (g->iin[k].dci == 0) return &g->iin[k];
    return 0;
}

static void iin_trb_einreihen(struct xhci_iin* g) {
    if (g->index >= XHCI_ISO_TRBS - 1) {
        g->ring[XHCI_ISO_TRBS - 1].control =
            (TRB_TYPE_LINK << TRB_TYPE_SHIFT) | (1u << 1) | (uint32_t)g->cycle;
        g->index = 0;
        g->cycle = !g->cycle;
    }
    int idx = g->index;
    uint8_t* ziel = g->puffer + (size_t)idx * g->slot_gr;
    uint64_t p = dma_phys(ziel);
    uint32_t len = g->trb_len;
    uint32_t mps = g->mps ? g->mps : 1;
    uint32_t pakete = (len + mps - 1) / mps; if (pakete == 0) pakete = 1;
    uint32_t tbc = 0, tlbpc;
    if (g->ss) {
        uint32_t b = (uint32_t)g->burst + 1;
        tbc = (pakete + b - 1) / b - 1;
        tlbpc = (pakete % b) ? (pakete % b) - 1 : b - 1;
    } else {
        tlbpc = pakete - 1;   /* High-Speed: Transaktionen je Mikroframe - 1 */
    }
    struct xhci_trb* trb = &g->ring[idx];
    g->flag[idx] = 0;
    trb->parameter_lo = (uint32_t)(p & 0xFFFFFFFF);
    trb->parameter_hi = (uint32_t)(p >> 32);
    trb->status = len & 0x1FFFFu;
    trb->control = (TRB_TYPE_ISOCH << TRB_TYPE_SHIFT) | TRB_IOC | (tbc << 7) | (tlbpc << 16)
                 | (1u << 31) /* SIA: im naechsten Service-Intervall, Frame-ID entfaellt */
                 | (uint32_t)g->cycle;
    g->index++;
}

static int xhci_iso_in_einrichten_c(uint8_t adresse, uint8_t ep_adresse, uint16_t mps, uint8_t burst,
                                    uint32_t esit, uint8_t binterval) {
    struct xhci_geraet* gg = geraet_finden(adresse);
    if (!gg || !gg->eingabe_kontext || mps == 0 || esit == 0 || esit > 49152) return 0;
    struct xhci_iin* g = iin_finden(gg, ep_adresse, 1);
    if (!g) return 0;
    int dci = 2 * (int)(ep_adresse & 0x0F) + 1;   /* IN */
    if (dci < 3 || dci > 31) return 0;

    uint32_t fg = kontext_feldgroesse();
    uint8_t* eingabe = gg->eingabe_kontext;
    uint32_t* slot_ctx = (uint32_t*)(eingabe + fg);
    uint32_t speed = (slot_ctx[0] >> 20) & 0xF;
    if (esit > 3072 && speed < 4) return 0;

    uint32_t slot_gr = (esit + 63u) & ~63u;
    if (!g->ring) {
        g->ring = (struct xhci_trb*)dma_alloc_page();
        if (!g->ring) return 0;
    }
    if (!g->puffer || g->puffer_gr < slot_gr * (XHCI_ISO_TRBS - 1)) {
        uint32_t gr = slot_gr * (XHCI_ISO_TRBS - 1);
        uint8_t* nb = (uint8_t*)dma_alloc(gr, 64);
        if (!nb) return 0;
        g->puffer = nb; g->puffer_gr = gr;
    }
    g->slot_gr = slot_gr; g->trb_len = esit; g->mps = mps;
    g->burst = burst; g->ss = speed >= 4;
    memset(g->ring, 0, 4096);
    g->index = 0; g->cycle = 1; g->kopf = 0;
    memset(g->flag, 0, sizeof(g->flag));
    {
        struct xhci_trb* link = &g->ring[XHCI_ISO_TRBS - 1];
        uint64_t basis_phys = dma_phys(g->ring);
        link->parameter_lo = (uint32_t)(basis_phys & 0xFFFFFFFF);
        link->parameter_hi = (uint32_t)(basis_phys >> 32);
        link->control = (TRB_TYPE_LINK << TRB_TYPE_SHIFT) | (1u << 1) | TRB_CYCLE;
    }

    uint32_t* input_control = (uint32_t*)eingabe;
    input_control[0] = g->konf ? (1u << (uint32_t)dci) : 0;   /* alte Konfiguration (andere Alternative) zuerst fallen lassen */
    input_control[1] = (1u << 0) | (1u << (uint32_t)dci);
    uint32_t bisherige = (slot_ctx[0] >> 27) & 0x1F;
    uint32_t neue = (uint32_t)dci > bisherige ? (uint32_t)dci : bisherige;
    slot_ctx[0] = (slot_ctx[0] & 0x07FFFFFFu) | (neue << 27);

    uint32_t bi = binterval ? binterval : 1;
    uint32_t interval = (speed >= 3) ? (bi - 1) : (bi + 2);
    uint32_t* ep_ctx = (uint32_t*)(eingabe + fg * (uint32_t)(dci + 1));
    memset(ep_ctx, 0, fg);
    ep_ctx[0] = interval << 16;
    ep_ctx[1] = (5u << 3)                       /* EP Type 5 = Isoch IN, CErr = 0 */
              | ((uint32_t)burst << 8)
              | ((uint32_t)mps << 16);
    uint64_t ring_phys = dma_phys(g->ring) | 1u;
    ep_ctx[2] = (uint32_t)(ring_phys & 0xFFFFFFFF);
    ep_ctx[3] = (uint32_t)(ring_phys >> 32);
    ep_ctx[4] = esit | (esit << 16);            /* Average TRB Length | Max ESIT Payload (Lo) */

    struct xhci_trb* eingereicht = command_einreihen(
        dma_phys(eingabe), 0, 0,
        (TRB_TYPE_CONFIGURE_EP_CMD << TRB_TYPE_SHIFT) | ((uint32_t)gg->slot << 24));
    struct xhci_trb ergebnis;
    int code = auf_command_completion_warten(eingereicht, &ergebnis);
    if (code != TRB_COMPLETION_SUCCESS) {
        serial_debug_print("[xhci] Configure Endpoint (Isoch IN) fehlgeschlagen.\n");
        if (g->konf) g->konf = 0;
        return 0;
    }
    g->konf = 1; g->dci = (uint8_t)dci;
    g->gestartet = 0;
    return 1;
}

/* Empfangsplaetze einreihen und den Endpunkt scharf machen - NACH SET_INTERFACE aufrufen (vorher antwortet
 * die Kamera nicht; Linux reicht Transfers ebenfalls erst nach dem Umschalten ein). */
static int xhci_iso_in_starten_c(uint8_t adresse, uint8_t ep_adresse) {
    struct xhci_geraet* gg = geraet_finden(adresse);
    if (!gg) return 0;
    struct xhci_iin* g = iin_finden(gg, ep_adresse, 0);
    if (!g || !g->ring || !g->konf) return 0;
    g->index = 0; g->cycle = 1; g->kopf = 0; g->leer = 0;
    memset(g->ring, 0, (XHCI_ISO_TRBS - 1) * sizeof(struct xhci_trb));
    memset(g->flag, 0, sizeof(g->flag));
    for (int i = 0; i < XHCI_ISO_TRBS - 1; i++) iin_trb_einreihen(g);
    g->gestartet = 1;
    doorbell_klingeln(gg->slot * 4, (uint32_t)g->dci);
    return 1;
}

/* Naechstes abgeschlossenes Paket holen. Rueckgabe: Bytes (>= 0, 0 = leeres/fehlendes Intervall), -1 = noch keins. */
static int xhci_iso_in_lesen_c(uint8_t adresse, uint8_t ep_adresse, void* ziel, uint32_t max) {
    struct xhci_geraet* gg = geraet_finden(adresse);
    if (!gg) return -1;
    struct xhci_iin* g = iin_finden(gg, ep_adresse, 0);
    if (!g || !g->ring || !g->konf || !g->gestartet) return -1;
    interrupt_events_verarbeiten();
    int k = g->kopf;
    int n = XHCI_ISO_TRBS - 1;
    if (!g->flag[k]) {
        /* Ist dieser Platz fertig, sein Event aber verloren gegangen (Event-Ring war voll, weil das Betriebssystem
         * zu lange nicht abgeholt hat)? Dann sind Folgeplaetze schon gemeldet: den Platz als leer ueberspringen.
         * Der Controller arbeitet die Plaetze der Reihe nach ab, ein gemeldeter Folgeplatz beweist also, dass
         * auch alle davor abgearbeitet sind. Nahe Folgeplaetze billig pruefen, weiter entfernte nur gelegentlich. */
        int voraus = g->flag[(k + 1) % n] || g->flag[(k + 2) % n];
        g->leer++;
        if (!voraus && (g->leer & 31) == 0) {
            for (int j = 3; j < n && !voraus; j++) if (g->flag[(k + j) % n]) voraus = 1;
        }
        if (!voraus) {
            /* nichts fertig: Endpunkt gelegentlich erneut anstossen (hilft, falls ein Transfer vor dem Umschalten der Kamera ins Leere lief) */
            if (g->leer >= 256) { g->leer = 0; doorbell_klingeln(gg->slot * 4, (uint32_t)g->dci); }
            return -1;
        }
        g->len[k] = 0; g->code[k] = 0;
    }
    g->leer = 0;
    uint32_t len = g->len[k];
    if (len > max) len = max;
    if (len && ziel) memcpy(ziel, g->puffer + (size_t)k * g->slot_gr, len);
    iin_trb_einreihen(g);                 /* gleicher Platz wie k (FIFO) */
    doorbell_klingeln(gg->slot * 4, (uint32_t)g->dci);
    g->kopf = (k + 1) % n;
    return (int)len;
}

static int xhci_iso_in_stoppen_c(uint8_t adresse, uint8_t ep_adresse) {
    struct xhci_geraet* gg = geraet_finden(adresse);
    if (!gg) return 0;
    struct xhci_iin* g = iin_finden(gg, ep_adresse, 0);
    if (!g || !g->konf) return 0;
    uint32_t fg = kontext_feldgroesse();
    uint8_t* eingabe = gg->eingabe_kontext;
    uint32_t* input_control = (uint32_t*)eingabe;
    input_control[0] = (1u << (uint32_t)g->dci);
    input_control[1] = (1u << 0);
    (void)fg;
    struct xhci_trb* eingereicht = command_einreihen(
        dma_phys(eingabe), 0, 0,
        (TRB_TYPE_CONFIGURE_EP_CMD << TRB_TYPE_SHIFT) | ((uint32_t)gg->slot << 24));
    struct xhci_trb ergebnis;
    auf_command_completion_warten(eingereicht, &ergebnis);
    g->konf = 0; g->gestartet = 0; g->dci = 0;
    return 1;
}

/* Ein EINZELNER kompletter Versuch: Reset → Slot → Adressierung. Wird
 * von xhci_port_reset_und_aktivieren() bis zu mehrfach GANZ VON VORNE
 * wiederholt (frischer Reset, nicht nur frischer Slot) — siehe
 * Kommentar dort, warum das ein wichtiger Unterschied ist. */
/* Ein einzelner Reset-Impuls (Power-Check + Reset + Warten + Recovery-
 * Zeit), OHNE Slot-Vergabe/Adressierung — ausgelagert, damit er ZWEIMAL
 * aufgerufen werden kann. Linux' USB-Core macht das im "neuen Schema"
 * genauso: ein Reset vor der Adresse-0-Sondierung, dann NOCH EIN
 * KOMPLETTER Reset vor der eigentlichen Adressvergabe — nicht nur die
 * Sondierung wiederholen, den ganzen Port-Reset. Fehlte bei uns bisher
 * komplett; unser BSR-Zweiphasen-Ansatz nutzte denselben Reset fuer
 * beide Phasen. */
static void port_reset_impuls(int port) {
    /* Stromversorgung des Ports pruefen (PP, Bit 9) — auf echter
     * Hardware nach einem gescheiterten Versuch beobachtet: PORTSC
     * zeigte danach PP=0. Manche Controller kappen bei einem nicht
     * behebbaren Fehler selbst die Stromversorgung des Ports
     * (Community-Hinweis, OSDev-Forum). Ohne Strom kann das Geraet
     * gar nicht antworten, egal wie oft man den Reset wiederholt.
     *
     * WICHTIG — nur EINSCHALTEN wenn wirklich aus, kein Aus-Ein-Zyklus:
     * Hier stand frueher zusaetzlich ein bedingungsloser kompletter
     * Strom-Aus-Ein-Zyklus (PP=0, 50ms warten, PP=1), als Experiment
     * eingebaut, weil die Maus-LED beim Uebergang BIOS->OS ausging.
     * Das war die falsche Schlussfolgerung — wir haben ihr damit bei
     * JEDEM Versuch selbst den Strom abgedreht. Weder Linux noch iPXE
     * noch die xHCI-Spezifikation tun das; sie schalten die Port-
     * Spannung nur ein, wenn sie aus ist. Ein echtes Abschalten macht
     * das Geraet stromlos, es muss danach neu hochfahren und sich am
     * Port neu anmelden — mit der vollen USB-Debounce-Zeit (100ms
     * laut USB-Spezifikation), bevor der Verbindungsstatus ueberhaupt
     * stabil ist. Wir haben danach nur 20ms gewartet und sofort den
     * Reset hinterhergeschossen. In QEMU faellt das nicht auf
     * (emulierte Geraete sind sofort wieder da), auf echter Hardware
     * schon — passt exakt zum beobachteten Fehlerbild. */
    if (!(portsc_lesen(port) & XHCI_PORTSC_PP)) {
        serial_debug_print("[xhci] Port-Stromversorgung war aus (PP=0) - setze sie wieder.\n");
        uint32_t status_pp = portsc_neutral_lesen(port);
        status_pp |= XHCI_PORTSC_PP;
        portsc_schreiben_ohne_wc(port, status_pp);
        /* 20ms bis die Spannung stabil ist (xHCI-Spezifikation), plus
         * 100ms USB-Debounce-Zeit, bevor der Verbindungsstatus als
         * stabil gilt und der Reset folgen darf (USB-Spezifikation
         * 7.1.7.3). Nur hier noetig — im Normalfall war der Port die
         * ganze Zeit versorgt und braucht gar nichts davon. */
        timer_busy_delay_ms(20);
        timer_busy_delay_ms(100);
    }

    /* SuperSpeed-Ports (siehe superspeed_ports_ermitteln) brauchen laut
     * xHCI-Spezifikation einen WARM Reset (WPR-Bit, Abschluss ueber
     * WRC), keinen HOT Reset (PR-Bit, Abschluss ueber PRC) — bei einem
     * Hot Reset auf einem SuperSpeed-Port wird PRC nie gesetzt, egal
     * wie lange man wartet (genau so auf echter Hardware beobachtet:
     * identisches PORTSC-Ergebnis unabhaengig von der Wartezeit). */
    int ist_superspeed = (superspeed_port_maske & (1u << port)) != 0;
    uint32_t reset_bit = ist_superspeed ? XHCI_PORTSC_WPR : XHCI_PORTSC_PR;
    uint32_t abschluss_bit = ist_superspeed ? XHCI_PORTSC_WRC : XHCI_PORTSC_PRC;

    uint32_t status = portsc_neutral_lesen(port);
    status |= reset_bit;
    portsc_schreiben_ohne_wc(port, status);

    /* Auf Reset-Abschluss warten — mit ECHTER Zeit statt
     * einer instruktionszahl-basierten Schleife. Auf echter Hardware
     * (B850 Pro-A, Ryzen 9700X) hatte die alte, feste
     * 5.000.000-Iterationen-Schleife nachweislich nicht gereicht: der
     * Port landete danach im Link-State "Disabled" statt sich sauber
     * zu stabilisieren — dasselbe CPU-Takt-Problem, das schon bei der
     * Bootbildschirm-Pause auftrat (siehe timer_busy_delay_ms in
     * timer.c). Max. 500 ms Gesamtwartezeit in 1-ms-Schritten, bricht
     * frueher ab, sobald PRC gesetzt ist. */
    for (int versuch = 0; versuch < 500; versuch++) {
        if (portsc_lesen(port) & abschluss_bit) break;
        timer_busy_delay_ms(1);
    }

    if (port >= 0 && port < 32) {
        uint32_t roh = portsc_lesen(port);
        letzte_diagnose_reset_abschluss_gesehen_maske &= ~(1u << port);
        if (roh & abschluss_bit) {
            letzte_diagnose_reset_abschluss_gesehen_maske |= (1u << port);
        }
        letzte_diagnose_reset_portsc[port] = roh;
    }

    /* Abschluss-Bit quittieren (Write-1-to-clear, gezielt).
     *
     * WICHTIG: NICHT nur das nackte Abschluss-Bit schreiben. Alle
     * anderen Bits waeren dann 0 -- auch PP (Bit 9, RWS). Auf einem
     * Controller mit Port Power Control (HCCPARAMS1.PPC=1) schaltet
     * das Schreiben von PP=0 den Port ab: das Geraet verliert direkt
     * nach dem Reset die Spannung, genau wenn es antworten muesste
     * (-> USB Transaction Error bei Address Device / Timeout). Das
     * passt zur frueheren Beobachtung "PORTSC zeigt nach einem
     * Fehlversuch PP=0" und zur Maus, deren LED nie wieder anging.
     * QEMU modelliert keine Port-Spannung, deshalb dort unsichtbar.
     * Linux: xhci_port_state_to_neutral(temp) | PORT_RC. */
#if XHCI_FIX_PORTSC_NEUTRAL
    mmio_w32(op_basis, XHCI_PORTSC_BASE + (uint32_t)port * 0x10,
             portsc_neutral_lesen(port) | abschluss_bit);
#else
    mmio_w32(op_basis, XHCI_PORTSC_BASE + (uint32_t)port * 0x10, abschluss_bit);
#endif

    /* USB-2.0-Spezifikation: mindestens 10 ms "Reset Recovery Time"
     * nach dem Reset, bevor das Geraet angesprochen wird. Wir nehmen
     * 100ms — grosszuegig, aber im Rahmen dessen, was reale Treiber
     * auch tun (Linux' Hub-Code wartet ebenfalls in dieser
     * Groessenordnung, bevor er das Geraet anspricht).
     *
     * Hier stand testweise 1000ms, weil ein Bericht auf der Linux-
     * Kernel-Mailingliste ein Geraet beschrieb, das fast eine ganze
     * Sekunde brauchte. Das hat bei uns nichts geaendert (Fehlerbild
     * blieb identisch), also zurueck auf den normalen Wert — eine
     * Sekunde pro Port pro Versuch verlaengert nur jeden Bootvorgang,
     * ohne etwas zu bringen. */
    timer_busy_delay_ms(100);
}

/* NEU (24.09.): MFINDEX ein zweites Mal messen -- diesmal NACH einem
 * abgeschlossenen Port-Reset, also mit einem aktivierten Root-Port.
 *
 * Hintergrund zu Bug A: die bisherige Messung (in xhci_versuch_controller)
 * findet direkt nach RS=1 statt, wenn nach HCRST ALLE Ports noch
 * deaktiviert sind. Die xHCI-Spez. erlaubt (USBCMD.EU3S, und reale
 * Controller gehen teils weiter), den Mikroframe-Zaehler anzuhalten,
 * solange kein Port aktiv ist. Ein stehender MFINDEX ohne aktiven Port
 * beweist deshalb NICHT, dass der Controller keine Busaktivitaet
 * erzeugen kann -- Linux braucht MFINDEX fuer Control/Bulk/Interrupt
 * ohnehin nicht. Zaehlt er hier (Port aktiv), war "Bug A" ein
 * Messartefakt; steht er auch hier still, ist er echt. */
static void xhci_mfindex_nach_reset_loggen(int port) {
    const char* hex = "0123456789ABCDEF";
    uint32_t portsc = portsc_lesen(port);
    uint32_t m1 = mmio_r32(rt_basis, 0x00) & 0x3FFF;
    timer_busy_delay_ms(5);
    uint32_t m2 = mmio_r32(rt_basis, 0x00) & 0x3FFF;

    char zeile[112]; int p = 0; int j = 0;
    const char* t1 = "[xhci] Port "; while (t1[j]) zeile[p++] = t1[j++];
    zeile[p++] = (char)('0' + (port / 10) % 10);
    zeile[p++] = (char)('0' + port % 10);
    const char* t2 = " nach Reset: PORTSC=0x"; j = 0; while (t2[j]) zeile[p++] = t2[j++];
    for (int nib = 7; nib >= 0; nib--) zeile[p++] = hex[(portsc >> (nib*4)) & 0xF];
    const char* t3 = " MFINDEX 0x"; j = 0; while (t3[j]) zeile[p++] = t3[j++];
    for (int nib = 3; nib >= 0; nib--) zeile[p++] = hex[(m1 >> (nib*4)) & 0xF];
    const char* t4 = " -> 0x"; j = 0; while (t4[j]) zeile[p++] = t4[j++];
    for (int nib = 3; nib >= 0; nib--) zeile[p++] = hex[(m2 >> (nib*4)) & 0xF];
    const char* t5 = (m1 != m2) ? " (zaehlt)" : " (STEHT STILL)"; j = 0;
    while (t5[j]) zeile[p++] = t5[j++];
    zeile[p] = 0;
    serial_debug_print(zeile);
    serial_debug_putc('\n');
}

static int port_versuch(int port, int* bringup_code_out, uint32_t* bringup_status_out,
                        int* bsr_code_out, int* sonde_ergebnis_out, int* sonde_completion_out) {
    port_reset_impuls(port);
    xhci_mfindex_nach_reset_loggen(port);
    serial_debug_print("[xhci] Port zurueckgesetzt, lege Slot an...\n");

    int platz = freien_geraeteplatz_finden();
    if (bringup_code_out) *bringup_code_out = -101;   /* "kein Platz" */
    if (platz < 0) {
        serial_debug_print("[xhci] Kein freier Geraete-Platz mehr (Limit erreicht).\n");
        return 0;
    }

    int slot = slot_aktivieren();
    if (bringup_code_out) *bringup_code_out = -102;   /* "kein Slot" */
    if (slot == 0) {
        serial_debug_print("[xhci] Kein Slot vergeben, breche ab.\n");
        return 0;
    }
    serial_debug_print("[xhci] Slot vergeben.\n");

    int lowspeed = xhci_port_ist_lowspeed_c(port);
    uint8_t max_paket0 = lowspeed ? 8 : 64;
    uint8_t geschwindigkeit = (uint8_t)((portsc_lesen(port) >> XHCI_PORTSC_SPEED_SHIFT)
                                        & XHCI_PORTSC_SPEED_MASK);

    /* xHCI-Spezifikation 4.6.5: "USB Transaction Error" bei Address
     * Device kann durch eine Stall-Antwort des Geraets entstehen —
     * vorgeschriebene Erholung ist Disable Slot, danach frisches
     * Enable Slot, dann nochmal versuchen (innerhalb DESSELBEN
     * Resets — der AEUSSERE Versuch in xhci_port_reset_und_aktivieren
     * macht bei Bedarf zusaetzlich einen KOMPLETT NEUEN Reset, siehe
     * Kommentar dort). */
    int adressieren_code = -100;
    uint32_t adressieren_status = 0;
    int bsr_code = -100;
    int sonde_ergebnis = -100;
    int sonde_completion = -100;
    int adressieren_ok = 0;

    for (int versuch = 0; versuch < 2; versuch++) {
        adressieren_ok = geraet_adressieren(platz, slot, (uint8_t)(port + 1), lowspeed,
                                            max_paket0, geschwindigkeit,
                                            0, 0, 0 /* Root-Port: kein Route String, kein TT */,
                                            &adressieren_code,
                                            &adressieren_status, &bsr_code, &sonde_ergebnis,
                                            &sonde_completion);
        if (adressieren_ok || adressieren_code != 4 || versuch == 1) break;

        serial_debug_print("[xhci] Address Device: USB Transaction Error - "
                           "Slot verwerfen und neu versuchen (xHCI-Spez. 4.6.5).\n");
        slot_deaktivieren(slot);
        slot = slot_aktivieren();
        if (slot == 0) {
            serial_debug_print("[xhci] Kein frischer Slot beim Wiederholungsversuch, breche ab.\n");
            break;
        }
    }

    if (bringup_code_out) *bringup_code_out = adressieren_code;
    if (bringup_status_out) *bringup_status_out = adressieren_status;
    if (bsr_code_out) *bsr_code_out = bsr_code;
    if (sonde_ergebnis_out) *sonde_ergebnis_out = sonde_ergebnis;
    if (sonde_completion_out) *sonde_completion_out = sonde_completion;
    if (port >= 0 && port < 32) {
        letzte_diagnose_portsc_nach_versuch[port] = portsc_lesen(port);
    }

    if (!adressieren_ok) {
        serial_debug_print("[xhci] Geraet-Adressierung fehlgeschlagen.\n");
        return 0;
    }
    serial_debug_print("[xhci] Geraet adressiert.\n");
    enumeration_platz = platz;
    return 1;
}

static void xhci_port_reset_und_aktivieren_c(int port) {
    if (port < 0 || port >= port_anzahl) return;

    /* Linux' USB-Core wiederholt bei "USB Transaction Error" NICHT nur
     * die Adressvergabe mit frischem Slot (das machen wir schon INNEN,
     * siehe port_versuch) — es macht bei Bedarf den KOMPLETTEN Vorgang
     * mehrfach neu, EINSCHLIESSLICH eines frischen PORT-RESETS
     * (hub_port_init()-Schleife, ueblicherweise bis zu ~4-5 komplette
     * Versuche). Unser bisheriger Code hat nur den Slot erneuert, nie
     * den Reset selbst wiederholt — dieser aeussere Versuch holt das
     * nach: bis zu 3 komplett frische Reset-Zyklen. */
    int bringup_code = -100;
    uint32_t bringup_status = 0;
    int bsr_code = -100;
    int sonde_ergebnis = -100;
    int sonde_completion = -100;
    int erfolg = 0;

    for (int gesamtversuch = 0; gesamtversuch < 3; gesamtversuch++) {
        if (gesamtversuch > 0) {
            serial_debug_print("[xhci] Kompletter Neuversuch - frischer Port-Reset "
                               "(wie Linux' USB-Core bei wiederholtem Transaction Error).\n");
        }
        erfolg = port_versuch(port, &bringup_code, &bringup_status, &bsr_code, &sonde_ergebnis,
                              &sonde_completion);
        if (erfolg || bringup_code != 4) break;
    }

    if (port >= 0 && port < 32) {
        letzte_diagnose_bringup_code[port] = erfolg ? 1 : bringup_code;
        letzte_diagnose_bringup_status[port] = bringup_status;
        letzte_diagnose_bsr_code[port] = bsr_code;
        letzte_diagnose_sonde_ergebnis[port] = sonde_ergebnis;
        letzte_diagnose_sonde_completion[port] = sonde_completion;
    }
}

/* ─── Initialisierung ─── */

/* TEMPORAERE DIAGNOSE (Hardware-Test ohne serielle Konsole) — moderne
 * Boards (gerade AM5-Chipsaetze wie das B850) haben oft MEHR als einen
 * xHCI-PCI-Controller gleichzeitig (einen an der CPU, einen am
 * Chipsatz) — physische USB-Buchsen koennen dabei auf verschiedene
 * Controller aufgeteilt sein. Bisher wird stur der ERSTE gefundene
 * genommen — liegt die Maus/Tastatur-Buchse zufaellig am ANDEREN
 * Controller, sieht dieser hier zurecht 0 verbundene Ports. kernel.c
 * zeigt Kandidatenzahl + gewaehlten Controller auf dem Bildschirm an,
 * damit sich das ueberhaupt erkennen laesst. */
static int letzte_diagnose_kandidaten = 0;

int xhci_diagnose_kandidaten(void) { return letzte_diagnose_kandidaten; }
void xhci_diagnose_gewaehlter_controller(uint8_t* bus, uint8_t* device, uint8_t* function,
                                         uint16_t* vendor_id, uint16_t* device_id) {
    if (bus) *bus = letzte_diagnose_bus;
    if (device) *device = letzte_diagnose_device;
    if (function) *function = letzte_diagnose_function;
    if (vendor_id) *vendor_id = letzte_diagnose_vendor_id;
    if (device_id) *device_id = letzte_diagnose_device_id;
}

/* ─── PCI-Bruecken-Kette bis Bus 0 (fuer die exakte ACPI-_ADR-Zuordnung
 * unten) ───
 * Busnummern werden von der Firmware schon vor dem Kernelstart vergeben
 * und sind systemweit eindeutig (siehe pci.h) -- der flache PCI-Scan
 * findet deshalb jedes Geraet unabhaengig von seiner Bruecken-Tiefe,
 * kennt die Bruecken-HIERARCHIE selbst aber nicht. Fuer die ACPI-
 * Zuordnung brauchen wir genau die: jede PCI-zu-PCI-Bruecke hat einen
 * eigenen ACPI-Device()-Knoten mit eigenem _ADR, und die _ADR-Werte
 * DAHINTER (auf ihrem Sekundaerbus) sind nur im Kontext DIESER Bruecke
 * gueltig -- Device/Function-Nummern wiederholen sich pro Bus, ein
 * bus-blinder _ADR-Abgleich (siehe die fruehere, einfachere Version
 * dieser Funktion) koennte deshalb bei mehreren Bruecken das FALSCHE
 * Geraet treffen. Hier stattdessen: die tatsaechliche Bruecken-Kette
 * von Bus 0 bis zum Zielgeraet rekonstruieren (rekursiv, ueber die
 * Sekundaerbus-Register der schon gefundenen PCI-Bruecken), dann JEDEN
 * Sprung einzeln im ACPI-Katalog verfolgen (n\_ADR muss zum jeweiligen
 * Sprung passen UND ein Nachfahre des vorherigen Treffers sein). */
#define XHCI_ACPI_MAX_HOPS 8
struct xhci_pci_hop { uint8_t bus, device, function; };

static int pci_bruecken_kette_ermitteln(uint8_t ziel_bus, uint8_t ziel_dev, uint8_t ziel_func,
                                        struct xhci_pci_hop* kette, int* tiefe, int max_tiefe) {
    if (*tiefe >= max_tiefe) return 0;   /* Sicherheitsgrenze -- kein
                                          * unbegrenztes Rekurrieren bei
                                          * fehlerhaften/zyklischen
                                          * Busdaten. */
    if (ziel_bus == 0) {
        kette[*tiefe].bus = 0;
        kette[*tiefe].device = ziel_dev;
        kette[*tiefe].function = ziel_func;
        (*tiefe)++;
        return 1;
    }

    int anzahl = pci_geraete_anzahl();
    for (int i = 0; i < anzahl; i++) {
        struct pci_device* d = pci_geraet_get(i);
        if (!d) continue;
        if (d->class_code != 0x06 || d->subclass != 0x04) continue;   /* nur PCI-zu-PCI-Bruecken */

        uint8_t sekundaer = pci_read8(d->bus, d->device, d->function, 0x19);
        if (sekundaer != ziel_bus) continue;

        if (!pci_bruecken_kette_ermitteln(d->bus, d->device, d->function, kette, tiefe, max_tiefe)) {
            continue;   /* diese Bruecke fuehrt in eine Sackgasse -- naechste versuchen */
        }
        kette[*tiefe].bus = ziel_bus;
        kette[*tiefe].device = ziel_dev;
        kette[*tiefe].function = ziel_func;
        (*tiefe)++;
        return 1;
    }
    return 0;   /* keine Bruecke gefunden, die zu ziel_bus fuehrt */
}

/* Verfolgt die obige Bruecken-Kette Sprung fuer Sprung im ACPI-Katalog:
 * \_SB.PCI0 als Wurzel angenommen (uebliche Konvention fuer den
 * primaeren Root-Complex auf x86 -- ein zweiter Root-Complex unter
 * einem anderen Namen wuerde hier nicht gefunden, in der Praxis auf
 * Consumer-Boards nicht zu erwarten). Jeder Sprung muss ein Nachfahre
 * (nicht zwingend ein DIREKTES Kind -- Scope()-Zwischenebenen sind im
 * Katalog transparent, siehe aml.c) des vorherigen Treffers sein, mit
 * exakt passendem _ADR. Gibt 1 bei vollstaendigem Erfolg zurueck
 * (pfad_out gefuellt), 0 wenn irgendein Sprung fehlschlaegt. */
static int acpi_pfad_fuer_pci_ermitteln(const struct xhci_pci_hop* kette, int hops,
                                        char* pfad_out, uint32_t pfad_kap) {
    const char* wurzel = "\\_SB.PCI0";
    size_t n = strlen(wurzel);
    if (n >= pfad_kap) return 0;
    memcpy(pfad_out, wurzel, n + 1);

    for (int h = 0; h < hops; h++) {
        uint32_t ziel_adr = ((uint32_t)kette[h].device << 16) | kette[h].function;
        size_t praefix_laenge = strlen(pfad_out);
        int gefunden = 0;

        for (int i = 0; i < aml_geraet_anzahl(); i++) {
            const struct aml_geraet* g = aml_geraet_get(i);
            if (!g) continue;
            size_t glen = strlen(g->pfad);
            /* Nachfahre pruefen: gleicher Praefix, UNMITTELBAR gefolgt
             * von einem Punkt (sonst waere z.B. "PCI0X" ein falscher
             * Treffer fuer den Praefix "PCI0"). */
            if (glen <= praefix_laenge) continue;
            if (memcmp(g->pfad, pfad_out, praefix_laenge) != 0) continue;
            if (g->pfad[praefix_laenge] != '.') continue;

            char adr_pfad[AML_MAX_PFAD_LAENGE];
            if (glen + 6 >= sizeof(adr_pfad)) continue;
            memcpy(adr_pfad, g->pfad, glen);
            memcpy(adr_pfad + glen, "._ADR", 6);

            uint64_t adr_wert;
            if (!aml_namensvariable_lesen(adr_pfad, &adr_wert)) continue;
            if ((uint32_t)adr_wert != ziel_adr) continue;

            if (glen >= pfad_kap) return 0;
            memcpy(pfad_out, g->pfad, glen + 1);
            gefunden = 1;
            break;   /* erster (flachster gefundener) Treffer -- best effort bei Mehrdeutigkeit */
        }
        if (!gefunden) return 0;
    }
    return 1;
}

/* ─── ACPI _PS0 ueber den AML-Interpreter versuchen ───
 * Neu (siehe Chat-Verlauf): eine fruehere Session hatte _PS0/_ON des
 * xHCI-ACPI-Geraets nur von Auge im DSDT-Bytecode gelesen ("nur ein
 * Debug-POST-Code an Port 0x80, kein GPIO/EC-Zugriff") und das als
 * Sackgasse verworfen, weil kein AML-Interpreter existierte. Jetzt
 * gibt es einen (Stufe 1-5, siehe AML_STATUS.md) -- hier wird _PS0
 * tatsaechlich AUSGEFUEHRT statt nur gelesen, falls sich das PCI-
 * Geraet im AML-Katalog wiederfinden laesst.
 *
 * Zuordnung PCI->ACPI: zuerst ueber die echte Bruecken-Kette (siehe
 * oben) versucht -- bus-bewusst, damit Device/Function-Nummern, die
 * sich hinter verschiedenen Bruecken wiederholen, nicht verwechselt
 * werden. Schlaegt das fehl (z.B. weil der AML-Katalog wegen eines
 * Parse-Abbruchs unvollstaendig ist, siehe AML_STATUS.md), faellt der
 * Code auf den alten, bus-blinden ERSTEN-_ADR-Treffer zurueck -- kein
 * Rueckschritt, nur ein zusaetzliches Sicherheitsnetz. */
static void xhci_acpi_ps0_versuchen(uint8_t bus, uint8_t device, uint8_t function) {
    /* \_SB._INI -- global, EINMALIG pro Boot (nicht pro Kandidat-
     * Versuch, siehe xhci_init()s Retry-Schleife ueber mehrere
     * Controller: diese Funktion hier wird pro Kandidat erneut
     * aufgerufen, \_SB._INI soll aber trotzdem nur einmal laufen).
     * Ein echtes ACPI-konformes Betriebssystem wertet dies einmalig
     * bei der Namespace-Initialisierung aus, BEVOR es einzelne
     * Geraete anfasst -- oft genau die Stelle, an der generelle
     * _OSI-Weichen fuer plattformweites Setup liegen (siehe die
     * _OSI-Unterstuetzung in aml_exec.c fuer die volle Begruendung). */
    static int global_ini_versucht = 0;
    if (!global_ini_versucht) {
        global_ini_versucht = 1;
        uint64_t ergebnis;
        if (aml_methode_aufrufen("\\_SB._INI", NULL, 0, &ergebnis)) {
            serial_debug_print("[xhci] \\_SB._INI erfolgreich ausgefuehrt (per AML-Interpreter).\n");
        } else {
            serial_debug_print("[xhci] \\_SB._INI nicht vorhanden oder fehlgeschlagen.\n");
        }
    }

    /* Schritt 1: bus-bewusste Aufloesung ueber die echte Bruecken-Kette
     * versuchen. Das ist der Pfad, der auf Boards mit mehrstufiger
     * PCI-Bruecken-Topologie (z.B. AM5-Chipsatz-xHCI-Funktionen hinter
     * einer internen Bruecke) die Device/Function-Verwechslungsgefahr
     * des alten bus-blinden Verfahrens vermeidet. */
    char pfad_puffer[AML_MAX_PFAD_LAENGE];
    int per_bruecken_kette_gefunden = 0;
    {
        struct xhci_pci_hop kette[XHCI_ACPI_MAX_HOPS];
        int tiefe = 0;
        if (pci_bruecken_kette_ermitteln(bus, device, function, kette, &tiefe, XHCI_ACPI_MAX_HOPS) &&
            acpi_pfad_fuer_pci_ermitteln(kette, tiefe, pfad_puffer, sizeof(pfad_puffer))) {
            per_bruecken_kette_gefunden = 1;
            serial_debug_print("[xhci] ACPI-Geraet ueber Bruecken-Kette (bus-bewusst) gefunden: ");
            serial_debug_print(pfad_puffer);
            serial_debug_print("\n");
        } else {
            serial_debug_print("[xhci] Bus-bewusste ACPI-Aufloesung fehlgeschlagen -- "
                               "falle auf bus-blinden ersten _ADR-Treffer zurueck.\n");
        }
    }

    int gefunden = 0;

    if (per_bruecken_kette_gefunden) {
        gefunden = 1;
        size_t n = strlen(pfad_puffer);

        /* Stromversorgung zuerst (ACPI 6.5, Kap. 7): _PR0-Power-Resources
         * der Eltern und des Geraets einschalten, Eltern-_PS0. Ohne das
         * bleiben Controller hinter abgeschalteten Root Ports tot (MMIO
         * liest nur Einsen) -- siehe acpi_power.h. */
        {
            pfad_puffer[n] = 0;
            int pr = acpi_power_kette_d0(pfad_puffer);
            serial_debug_print(pr > 0 ? "[xhci] ACPI-Power-Resources eingeschaltet.\n"
                                      : "[xhci] ACPI-Power: keine Power Resources zu schalten.\n");
        }

        memcpy(pfad_puffer + n, "._INI", 6);
        uint64_t ini_ergebnis;
        if (aml_methode_aufrufen(pfad_puffer, NULL, 0, &ini_ergebnis)) {
            serial_debug_print("[xhci] Geraete-_INI erfolgreich ausgefuehrt (per AML-Interpreter).\n");
        }

        serial_debug_print("[xhci] ACPI-Geraet (bus-bewusst) gefunden -- versuche _PS0 auszufuehren...\n");

        memcpy(pfad_puffer + n, "._PS0", 6);
        uint64_t ergebnis;
        if (aml_methode_aufrufen(pfad_puffer, NULL, 0, &ergebnis)) {
            serial_debug_print("[xhci] _PS0 erfolgreich ausgefuehrt (per AML-Interpreter).\n");
        } else {
            serial_debug_print("[xhci] _PS0 nicht vorhanden oder von unserem Interpreter nicht unterstuetzt "
                               "(z.B. Feldzugriff auf eine nicht unterstuetzte Region, siehe AML_STATUS.md).\n");
        }
    } else {
        /* Schritt 2 (Fallback): alter bus-blinder ERSTER-_ADR-Treffer,
         * unveraendert wie zuvor -- kein Rueckschritt, nur zusaetzliches
         * Sicherheitsnetz falls Schritt 1 aus irgendeinem Grund
         * fehlschlaegt (z.B. unvollstaendiger AML-Katalog wegen eines
         * Parse-Abbruchs, siehe AML_STATUS.md). */
        uint32_t ziel_adr = ((uint32_t)device << 16) | function;
        int anzahl = aml_geraet_anzahl();

        for (int i = 0; i < anzahl; i++) {
            const struct aml_geraet* g = aml_geraet_get(i);
            if (!g) continue;

            size_t n = strlen(g->pfad);
            if (n + 6 >= sizeof(pfad_puffer)) continue;
            memcpy(pfad_puffer, g->pfad, n);
            memcpy(pfad_puffer + n, "._ADR", 6);

            uint64_t adr_wert;
            if (!aml_namensvariable_lesen(pfad_puffer, &adr_wert)) continue;
            if ((uint32_t)adr_wert != ziel_adr) continue;

            gefunden = 1;

            acpi_power_kette_d0(g->pfad);

            /* _INI DIESES Geraets -- laut ACPI 6.5, 6.5.3 Teil der
             * Geraete-ERKENNUNG (vor _STA/_PS0 im spezifikationstreuen
             * Ablauf). Bewusst VOR _PS0 versucht. */
            memcpy(pfad_puffer + n, "._INI", 6);
            uint64_t ini_ergebnis;
            if (aml_methode_aufrufen(pfad_puffer, NULL, 0, &ini_ergebnis)) {
                serial_debug_print("[xhci] Geraete-_INI erfolgreich ausgefuehrt (per AML-Interpreter).\n");
            }

            serial_debug_print("[xhci] ACPI-Geraet mit passendem _ADR gefunden (bus-blind) -- "
                               "versuche _PS0 auszufuehren...\n");

            memcpy(pfad_puffer + n, "._PS0", 6);
            uint64_t ergebnis;
            if (aml_methode_aufrufen(pfad_puffer, NULL, 0, &ergebnis)) {
                serial_debug_print("[xhci] _PS0 erfolgreich ausgefuehrt (per AML-Interpreter).\n");
            } else {
                serial_debug_print("[xhci] _PS0 nicht vorhanden oder von unserem Interpreter nicht unterstuetzt "
                                   "(z.B. Feldzugriff auf eine nicht unterstuetzte Region, siehe AML_STATUS.md).\n");
            }
            break;
        }
    }

    if (!gefunden) {
        serial_debug_print("[xhci] Kein ACPI-Geraet mit passendem _ADR im AML-Katalog gefunden "
                           "(weder bus-bewusst noch bus-blind).\n");
    }
}

/* Bringt GENAU EINEN xHCI-Controller hoch und meldet ueber
 * *mfindex_zaehlt_out zurueck, ob dessen MFINDEX-Zaehler tatsaechlich
 * tickt (siehe xhci_init() unten fuer den Grund: manche Boards haben
 * mehrere xHCI-PCI-Funktionen, von denen laut Nutzerhypothese
 * moeglicherweise nicht alle als "aktiv genutzt" von der Firmware
 * behandelt werden — siehe XHCI_REAL_HARDWARE_BUG.md). Frueher war
 * dies der komplette Koerper von xhci_init() mit eingebauter
 * Controller-Suche; die Suche liegt jetzt beim Aufrufer, der ueber
 * mehrere Kandidaten iterieren kann. */
static int xhci_versuch_controller(struct pci_device* controller, int* mfindex_zaehlt_out) {
    if (mfindex_zaehlt_out) *mfindex_zaehlt_out = 0;

    /* Bildschirm freimachen: der Boot-Log bis hierher (GDT..DMA) hat
     * schon einen Grossteil der Zeilen belegt. Ab hier soll der volle
     * Bildschirm der Debug-Ausgabe gehoeren, damit beim Fotografieren
     * moeglichst wenig oben rausscrollt, bevor man draufschauen kann. */
    if (console_ist_bereit() && ctrl_anzahl == 0) {
        console_clear();
        console_print("[xhci] === Detaillierter Bring-up-Log (siehe XHCI_REAL_HARDWARE_BUG.md) ===\n");
    }

    letzte_diagnose_bus = controller->bus;
    letzte_diagnose_device = controller->device;
    letzte_diagnose_function = controller->function;
    letzte_diagnose_vendor_id = controller->vendor_id;
    letzte_diagnose_device_id = controller->device_id;

    /* _PS0 ueber AML versuchen, BEVOR wir selbst irgendetwas am
     * Geraet anfassen (FLR/Power-Zyklus/Reset unten) -- ein echtes
     * Betriebssystem riefe die ACPI-Power-Methode an dieser Stelle
     * auf, bevor es das Geraet initialisiert. */
    xhci_acpi_ps0_versuchen(controller->bus, controller->device, controller->function);

    if (!pci_bar_ist_mmio(controller->bar[0])) {
        serial_debug_print("[xhci] BAR0 ist kein MMIO - unerwartet.\n");
        return 0;
    }

    /* TEST: PCIe Function-Level-Reset VOR dem Power-Zyklus — noch
     * haertere Reset-Stufe, siehe pci_flr_versuchen() in pci.c fuer
     * die volle Begruendung. */
#if XHCI_FIX_FLR
    if (pci_flr_versuchen(controller)) {
        serial_debug_print("[xhci] PCIe Function-Level-Reset durchgefuehrt.\n");
    } else {
        serial_debug_print("[xhci] Kein FLR moeglich (keine PCIe-Cap oder nicht FLR-faehig).\n");
    }
#endif

    /* TEST: echter PCI-Power-State-Zyklus (D0->D3hot->D0) VOR jeder
     * anderen Beruehrung des Controllers — tiefer als ein reiner
     * xHCI-eigener HCRST, siehe pci_power_cycle_d3_d0() in pci.c fuer
     * die volle Begruendung (Maus-LED-Beobachtung). */
    letzte_diagnose_power_cycle = pci_power_cycle_d3_d0(controller);
    serial_debug_print(letzte_diagnose_power_cycle
        ? "[xhci] PCI-Power-Zyklus (D0->D3hot->D0) durchgefuehrt.\n"
        : "[xhci] Keine PCI-Power-Management-Capability gefunden - Zyklus uebersprungen.\n");

    /* TEST: Anlaufzeit VOR dem allerersten Register-Zugriff, nicht nur
     * nach CNR/HCRST. Ein echtes BIOS/UEFI-POST braucht oft hunderte
     * Millisekunden bis zum Boot-Handoff — genug Zeit fuer interne
     * Takt-PLLs im Chipsatz, sich von selbst zu stabilisieren. Unser
     * Bootloader ist um Groessenordnungen schneller da. Falls der
     * Chipsatz (laut Subsystem-ID technisch ein ASMedia-Die in AMDs
     * Promontory-21) diese Anlaufzeit braucht, sollte sich das hier
     * zeigen. Siehe XHCI_REAL_HARDWARE_BUG.md. */
    timer_busy_delay_ms(1500);
    uint64_t mmio_phys = pci_bar_mmio_adresse(controller, 0);
    letzte_diagnose_mmio_phys = mmio_phys;   /* fuer On-Screen-Anzeige,
                                              * siehe kernel.c — Hardware-
                                              * Tests laufen oft ohne
                                              * serielle Konsole */

    /* Diagnose vor dem ersten Zugriff — ob die BAR wirklich eine
     * plausible, von der Firmware zugewiesene Adresse ist, statt
     * blind draufloszugreifen. Bleibt vorerst drin, wie die anderen
     * Diagnose-Ausgaben bei UHCI. */
    {
        const char* hex = "0123456789ABCDEF";
        char zeile[64];
        int p = 0;
        const char* txt = "[xhci] BAR0 roh="; int j = 0;
        while (txt[j]) zeile[p++] = txt[j++];
        uint32_t roh = controller->bar[0];
        for (int nib = 7; nib >= 0; nib--) zeile[p++] = hex[(roh >> (nib * 4)) & 0xF];
        const char* txt2 = " mmio_phys="; j = 0;
        while (txt2[j]) zeile[p++] = txt2[j++];
        for (int nib = 15; nib >= 0; nib--) zeile[p++] = hex[(int)((mmio_phys >> (nib * 4)) & 0xF)];
        zeile[p] = 0;
        serial_debug_print(zeile);
        serial_debug_putc('\n');
    }

    mmio_basis = (uint8_t*)(uintptr_t)mmio_phys;   /* Identity-Map, siehe dma.h */

    /* Immer als NOCACHE remappen, unabhaengig davon ob die BAR unter
     * oder ueber 4 GB liegt. Der <4GB-Fall lag bisher innerhalb der
     * cacheable 2-MB-Huge-Page des Bootloaders und wird jetzt via
     * Huge-Page-Splitting in vmm.c korrekt aufgeloest — siehe
     * XHCI_REAL_HARDWARE_BUG.md. */
    mmio_bereich_mappen(mmio_phys, XHCI_MMIO_MAP_GROESSE);
    serial_debug_print(mmio_phys >= 0x100000000ULL
        ? "[xhci] MMIO-Bereich oberhalb 4 GB als NOCACHE gemappt.\n"
        : "[xhci] MMIO-Bereich unterhalb 4 GB als NOCACHE aufgesplittet.\n");

    xhci_debug_pause("[xhci] BAR/MMIO-Mapping abgeschlossen (siehe oben).");

    pci_bus_mastering_aktivieren(controller);

    /* TEST: MSI-X-Aktivierung wieder AUSGESCHALTET (war seit hid-52
     * durchgehend aktiv). Neuer Verdacht statt der urspruenglichen
     * Idee: das Enable-Bit OHNE gueltige Vektor-Tabelleneintraege zu
     * setzen koennte selbst das Problem sein, nicht die Loesung —
     * ein Vergleich unserer eigenen Logs zeigt: auf einem Intel-
     * System OHNE MSI-X-Capability laeuft MFINDEX einwandfrei,
     * genau hier (AMD, MIT aktivierter aber unkonfigurierter
     * MSI-X-Capability) bleibt er stehen. Einziger beobachteter
     * Unterschied zwischen den beiden Logs. Siehe
     * XHCI_REAL_HARDWARE_BUG.md. */
    letzte_diagnose_msix_aktiviert = 0;
    (void)pci_msix_aktivieren;   /* Funktion bleibt fuer spaeter erhalten,
                                  * nur der Aufruf ist deaktiviert. */

    /* Physische Interrupt-Leitung (legacy INTx) am PCI-Command-Register
     * explizit MASKIEREN (Bit 10, "Interrupt Disable"), BEVOR wir
     * gleich die internen xHCI-eigenen Interrupt-Enable-Bits setzen
     * (siehe Kommentar bei XHCI_IMAN_IE) — die Spezifikation verlangt
     * diese internen Bits vor dem Start, aber wir bedienen nie einen
     * echten Interrupt-Handler dafuer (wir pollen). Ohne diese Maske
     * koennte ein echter, unbehandelter Interrupt die physische
     * Leitung erreichen, sobald der Controller intern signalisieren
     * will (was staendig passiert) — Absturzrisiko. MSI/MSI-X bleiben
     * ohnehin unberuehrt (eigene Enable-Bits, von uns nie gesetzt). */
    {
        uint16_t cmd = pci_read16(controller->bus, controller->device,
                                  controller->function, 0x04);
        cmd |= (1u << 10);   /* Interrupt Disable */
        pci_write16(controller->bus, controller->device,
                   controller->function, 0x04, cmd);
    }
    serial_debug_print("[xhci] Vor erstem MMIO-Zugriff (CAPLENGTH)...\n");

    /* CAPLENGTH (Byte 0) und HCIVERSION (Bytes 2-3) bilden laut xHCI-
     * Spec EIN gemeinsames 32-Bit-Register (Byte 1 ist reserviert) --
     * deshalb hier bewusst EIN 32-Bit-Zugriff auf Offset 0x00 statt
     * zwei getrennter Lesezugriffe unterschiedlicher Breite (8-Bit +
     * 16-Bit). Erst getrennt gemacht, dann unter QEMU beobachtet:
     * CAPLENGTH (8-Bit) kam korrekt an (0x40), HCIVERSION (16-Bit,
     * eigener Zugriff auf Offset+2) aber immer als 0x0000 zurueck --
     * der qemu-xhci-Geraeteemulation scheint nur 32-Bit-Zugriffe auf
     * dieses Register zuverlaessig zu beantworten. Ein einzelner
     * 32-Bit-Read und Aufteilen in Software ist robuster (funktioniert
     * so auf jeder x86-Plattform) und spart ausserdem einen MMIO-
     * Zugriff. */
    uint32_t caplength_hciversion = mmio_r32(mmio_basis, XHCI_CAPLENGTH);
    uint8_t caplength = (uint8_t)(caplength_hciversion & 0xFF);
    serial_debug_print("[xhci] CAPLENGTH gelesen.\n");

    /* NEU (24.09., Mehr-Controller-Umbau): Plausibilitaetspruefung der
     * Capability-Register. Ein PCI-Geraet der Klasse xHCI kann in der
     * Konfiguration auftauchen, obwohl sein MMIO-Bereich nichts
     * liefert (Funktion von der Firmware abgeschaltet, per ACPI
     * stromlos, nicht im Speicher-Decode): jeder Lesezugriff liefert
     * dann nur Einsen. Auf dem B850 Pro-A war das beim zweiten
     * Controller der Fall -- die Capability-Zeiger (0xFFFF * 4)
     * fuehrten weit ausserhalb des gemappten Bereichs, Folge:
     * Page-Fault -> Triple Fault. Ein solcher Controller wird
     * uebersprungen. */
    uint16_t hciversion = (uint16_t)((caplength_hciversion >> 16) & 0xFFFF);
    uint32_t hcs1_pruefung = mmio_r32(mmio_basis, XHCI_HCSPARAMS1);
    if (caplength < 0x10 || caplength == 0xFF ||
        hciversion < 0x0090 || hciversion > 0x01FF ||
        hcs1_pruefung == 0xFFFFFFFFu) {
        serial_debug_print("[xhci] Controller antwortet nicht (MMIO liest nur Einsen oder "
                           "unplausible Register) -- wird uebersprungen.\n");
        {
            /* Diagnose fuer den naechsten Hardware-Test: PCI-Command
             * (Bit 1 = Memory Space, Bit 2 = Bus Master) und die
             * gelesenen Capability-Werte -- zeigt, ob der Speicher-
             * Decode aus ist oder das Geraet wirklich tot ist. */
            const char* hx = "0123456789ABCDEF";
            uint16_t cmdr = pci_read16(controller->bus, controller->device,
                                       controller->function, 0x04);
            char zeile[96]; int p = 0; int j = 0;
            const char* t1 = "[xhci]   PCI-Command=0x"; while (t1[j]) zeile[p++] = t1[j++];
            for (int nib = 3; nib >= 0; nib--) zeile[p++] = hx[(cmdr >> (nib*4)) & 0xF];
            const char* t2 = " CAPLENGTH=0x"; j = 0; while (t2[j]) zeile[p++] = t2[j++];
            for (int nib = 1; nib >= 0; nib--) zeile[p++] = hx[(caplength >> (nib*4)) & 0xF];
            const char* t3 = " HCIVERSION=0x"; j = 0; while (t3[j]) zeile[p++] = t3[j++];
            for (int nib = 3; nib >= 0; nib--) zeile[p++] = hx[(hciversion >> (nib*4)) & 0xF];
            zeile[p++] = '\n'; zeile[p] = 0;
            serial_debug_print(zeile);
        }
        return 0;
    }
    op_basis = mmio_basis + caplength;

    hccparams1 = mmio_r32(mmio_basis, XHCI_HCCPARAMS1);
    kontext_64byte = (hccparams1 >> 2) & 1;

    uint32_t dboff = mmio_r32(mmio_basis, XHCI_DBOFF) & ~0x3u;
    uint32_t rtsoff = mmio_r32(mmio_basis, XHCI_RTSOFF) & ~0x1Fu;
    letzte_diagnose_rtsoff = rtsoff;
    db_basis = mmio_basis + dboff;
    rt_basis = mmio_basis + rtsoff;

    uint32_t hcsparams1 = mmio_r32(mmio_basis, XHCI_HCSPARAMS1);
    max_slots = (int)(hcsparams1 & 0xFF);
    port_anzahl = (int)((hcsparams1 >> 24) & 0xFF);
    serial_debug_print("[xhci] Ports und Slots ermittelt.\n");

    superspeed_ports_ermitteln();
    bios_handoff();

    /* TEST ABGESCHLOSSEN UND WIDERLEGT (siehe XHCI_REAL_HARDWARE_BUG.md):
     * Reset ueberspringen wurde probiert, weil das BIOS-Menue per USB
     * bedienbar ist (Firmware faehrt den Controller also selbst
     * erfolgreich hoch). Ergebnis auf Intel: MFINDEX lief bereits
     * (von der Firmware uebernommen), blieb aber OHNE unseren Reset
     * stehen — MIT Reset lief er einwandfrei weiter. Beweist: unser
     * Reset-Ablauf ist korrekt und notwendig, nicht die Ursache. Auf
     * AMD aenderte das Ueberspringen nichts (weiterhin 0 -> 0). Der
     * eigentliche Reset-Ablauf bleibt daher bestehen. */
    #define XHCI_TEST_RESET_UEBERSPRINGEN 0

    #if XHCI_TEST_RESET_UEBERSPRINGEN
    /* RS=0 bleibt Pflicht — CONFIG/DCBAAP/CRCR duerfen laut Spec nur
     * geschrieben werden, waehrend der Controller angehalten ist
     * (HCH=1). Nur der eigentliche HCRESET (zerstoert internen
     * Zustand) faellt hier bewusst weg. */
    mmio_w32(op_basis, XHCI_USBCMD, 0);
    for (int versuch = 0; versuch < 1000; versuch++) {
        if (mmio_r32(op_basis, XHCI_USBSTS) & XHCI_STS_HALTED) break;
        timer_busy_delay_ms(1);
    }
    serial_debug_print("[xhci] TEST: HCRESET uebersprungen - Firmware-Zustand "
                       "wird uebernommen, nur angehalten (nicht zurueckgesetzt).\n");
    letzte_diagnose_reset_fertig = 2;   /* eigener Code: "bewusst uebersprungen" */
    #else
    /* Controller anhalten (falls die Firmware ihn schon laufen
     * liess) und zuruecksetzen. Auch hier: echte Zeit statt
     * Instruktionszahl-Schleife (siehe Kommentar bei der
     * Reset-Wartezeit gleich danach). */
    mmio_w32(op_basis, XHCI_USBCMD, 0);
    for (int versuch = 0; versuch < 1000; versuch++) {
        if (mmio_r32(op_basis, XHCI_USBSTS) & XHCI_STS_HALTED) break;
        timer_busy_delay_ms(1);
    }
    mmio_w32(op_basis, XHCI_USBCMD, XHCI_CMD_HCRESET);
    /* ECHTE Zeit statt Instruktionszahl-Schleife — dasselbe Muster,
     * das wir schon zweimal bei anderen Resets in dieser Session
     * gefunden haben (Port-Reset, Bootbildschirm-Pause). Diese
     * Schleife hier ist FUNDAMENTALER als alle anderen: sie
     * entscheidet, ob CNR (Controller Not Ready) wirklich gefallen
     * ist, BEVOR wir DCBAA/Command-Ring/Event-Ring einrichten. Faellt
     * sie auf einer schnellen CPU zu frueh durch reine
     * Instruktionserschoepfung durch (statt durch echten CNR-Abfall),
     * wuerden wir mitten im laufenden Reset weiterarbeiten — das
     * koennte den nie anlaufenden MFINDEX-Zaehler direkt erklaeren.
     * Bis zu 1 volle Sekunde in 1-ms-Schritten. */
    {
        int reset_fertig = 0;
        for (int versuch = 0; versuch < 1000; versuch++) {
            uint32_t cmd = mmio_r32(op_basis, XHCI_USBCMD);
            uint32_t sts = mmio_r32(op_basis, XHCI_USBSTS);
            if (!(cmd & XHCI_CMD_HCRESET) && !(sts & XHCI_STS_CNR)) {
                reset_fertig = 1;
                break;
            }
            timer_busy_delay_ms(1);
        }
        serial_debug_print(reset_fertig
            ? "[xhci] Reset fertig.\n"
            : "[xhci] Reset-Zeitlimit (1s) - CNR/HCRESET nie gefallen!\n");
        letzte_diagnose_reset_fertig = reset_fertig;
    }
    #endif

    /* Slots aktivieren (alle verfuegbaren — wir nutzen aktuell nur
     * einen gleichzeitig, aber CONFIG muss trotzdem gesetzt sein). */
    mmio_w32(op_basis, XHCI_CONFIG, (uint32_t)max_slots);

    /* Command-Ring (CRCR) — HIER, VOR DCBAAP, nach dem Vorbild von
     * Linux' echtem xhci_init() (Original-Kernelquelle vom Nutzer
     * bereitgestellt: xhci_enable_max_dev_slots() -> xhci_ring_init()
     * + xhci_set_cmd_ring_deq() -> ERST DANACH dcbaa_ptr). Die reine
     * xHCI-Spezifikation (Abschnitt 4.2) empfiehlt zwar DCBAAP vor
     * CRCR, aber beide Register sind voneinander unabhaengig (zeigen
     * auf getrennte, in sich abgeschlossene Speicherstrukturen) --
     * diese Umstellung ist nach bestem Wissen folgenlos, aber da wir
     * ohnehin jede verfuegbare Abweichung von echtem, bestaetigt
     * lauffaehigem Treibercode testen: kostet nichts, macht es
     * moeglich. */
    command_ring_init();

    /* DCBAA — ein 64-Bit-Zeiger pro moeglichem Slot plus Index 0 fuer
     * die Scratchpad-Puffer (siehe unten). 64-Byte-ausgerichtet laut
     * Spezifikation. */
    dcbaa = (uint64_t*)dma_alloc((size_t)(max_slots + 1) * 8, 64);
    if (!dcbaa) { serial_debug_print("[xhci] DCBAA-Allokation fehlgeschlagen.\n"); return 0; }
    memset(dcbaa, 0, (size_t)(max_slots + 1) * 8);

    /* Scratchpad-Puffer — laut xHCI-Spezifikation PFLICHT, sobald
     * HCSPARAMS2 "Max Scratchpad Buffers" > 0 meldet: der Controller
     * braucht dann eigenen Arbeitsspeicher fuer interne Zustaende,
     * ohne den Kommandos wie Address Device fehlschlagen koennen.
     * War hier bisher bewusst als Vereinfachung weggelassen (mit genau
     * diesem Verdacht im Kommentar) — QEMUs Standard-qemu-xhci kommt
     * ohne aus, echte Hardware (hier: AMD-Chipsatz-xHCI) offenbar
     * nicht. DCBAA[0] zeigt laut Spezifikation auf ein Array von
     * Zeigern auf einzelne, je 4-KB-grosse Scratchpad-Seiten. */
    {
        uint32_t hcsparams2 = mmio_r32(mmio_basis, XHCI_HCSPARAMS2);
        uint32_t max_scratchpad = ((hcsparams2 >> 27) & 0x1F) | (((hcsparams2 >> 21) & 0x1F) << 5);
        letzte_diagnose_max_scratchpad = max_scratchpad;
        if (max_scratchpad > 0) {
            uint64_t* scratchpad_array = (uint64_t*)dma_alloc(max_scratchpad * 8, 64);
            if (!scratchpad_array) {
                serial_debug_print("[xhci] Scratchpad-Array-Allokation fehlgeschlagen.\n");
                return 0;
            }
            for (uint32_t i = 0; i < max_scratchpad; i++) {
                void* seite = dma_alloc_page();
                if (!seite) {
                    serial_debug_print("[xhci] Scratchpad-Seiten-Allokation fehlgeschlagen.\n");
                    return 0;
                }
                memset(seite, 0, 4096);
                scratchpad_array[i] = dma_phys(seite);
            }
            dcbaa[0] = dma_phys(scratchpad_array);
            serial_debug_print("[xhci] Scratchpad-Puffer angelegt.\n");
        }
    }
    mfence();   /* siehe io.h — DCBAA (inkl. Scratchpad-Zeiger) muss stehen, bevor DCBAAP ihn bekannt macht */
    mmio_w64(op_basis, XHCI_DCBAAP, dma_phys(dcbaa));

    /* DNCTRL — Device Notification Control, "Function Wake" (Bit 1)
     * aktivieren. Vervollstaendigt nur unsere Uebereinstimmung mit
     * Linux' xhci_init()-Reihenfolge (xhci_set_dev_notifications()) —
     * betrifft laut Spezifikation nur USB3-Remote-Wakeup-
     * Benachrichtigungen zur Laufzeit, nicht den Frame-Timer oder
     * Address Device. Linux setzt es hier trotzdem immer, also
     * machen wir es genauso, statt zu raten, ob es wirklich egal ist. */
    mmio_w32(op_basis, XHCI_DNCTRL, (1u << 1));

    xhci_debug_pause("[xhci] Reset/BIOS-Handoff abgeschlossen (siehe oben).");

    event_ring_init();
    serial_debug_print("[xhci] Ringe angelegt.\n");

    /* xHCI-Spezifikation 4.2 ("Host Controller Initialization"):
     * Interrupts (IMAN.IE UND USBCMD.INTE) muessen VOR dem Setzen von
     * RS (Run/Stop) aktiviert werden — unabhaengig davon, ob man echte
     * Interrupts je bedient (wir pollen und lassen den IDT-Eintrag
     * dafuer unbenutzt). Dokumentierter Linux-Kernel-Fund: manche
     * reale Controller (ASM2142) initialisieren sich intern nicht
     * vollstaendig, wenn diese Reihenfolge nicht eingehalten wird —
     * QEMU ist hier vermutlich nachsichtiger. Fehlte bei uns komplett.
     *
     * REIHENFOLGE UND FLUSH KORRIGIERT (siehe XHCI_REAL_HARDWARE_BUG.md):
     * Linux' xhci_run_finished() setzt zuerst USBCMD.INTE, DANACH erst
     * IMAN.IE — bei uns war es bisher umgekehrt. Und Linux'
     * xhci_enable_interrupter() liest IMAN nach dem Schreiben SOFORT
     * zurueck ("Read operation to guarantee the write has been
     * flushed from posted buffers") — genau dasselbe Posted-Write-
     * Problem wie bei der Doorbell (siehe doorbell_klingeln()), nur
     * hier fehlte es bisher komplett. */
    {
        /* DIAGNOSE (Intel-Hang nach "Ringe angelegt"): reine Textzeilen
         * zwischen den Schritten, damit ein Foto zeigt, WO es stehen
         * bleibt. Keine Registerzugriffe, keine Aenderung der Reihenfolge. */
        serial_debug_print("[xhci] Trace 1: vor USBCMD lesen/INTE.\n");
        uint32_t cmd_int = mmio_r32(op_basis, XHCI_USBCMD);
        cmd_int |= XHCI_CMD_INTE;
        mmio_w32(op_basis, XHCI_USBCMD, cmd_int);
        serial_debug_print("[xhci] Trace 2: INTE geschrieben.\n");

        uint32_t iman = mmio_r32(rt_basis, XHCI_RT_IR0);
        iman |= XHCI_IMAN_IE;
        mmio_w32(rt_basis, XHCI_RT_IR0, iman);
        serial_debug_print("[xhci] Trace 3: IMAN.IE geschrieben.\n");
        (void)mmio_r32(rt_basis, XHCI_RT_IR0);   /* Posted-Write-Flush */
        serial_debug_print("[xhci] Trace 4: IMAN zurueckgelesen.\n");
    }

    /* DIAGNOSE RS-HANG (Intel, Bug C): reine LESEZUGRIFFE, kein Verhalten
     * geaendert. Zeigt direkt vor dem RS=1-Schreiben, was SMI- oder
     * DMA-Ursache unterscheiden hilft. Danach Pause fuers Foto. */
    {
        char z[96];
        static const char hx[] = "0123456789ABCDEF";
        #define RSD_HEX(name, wert, stellen) do { \
            int p_ = 0; const char* t_ = name; \
            while (*t_) z[p_++] = *t_++; \
            z[p_++] = '0'; z[p_++] = 'x'; \
            for (int n_ = (stellen) - 1; n_ >= 0; n_--) z[p_++] = hx[(int)(((uint64_t)(wert) >> (n_ * 4)) & 0xF)]; \
            z[p_++] = '\n'; z[p_] = 0; serial_debug_print(z); } while (0)

        serial_debug_print("[xhci] RS-Diagnose (vor RS=1):\n");
        RSD_HEX("  USBCMD=",  mmio_r32(op_basis, XHCI_USBCMD), 8);
        RSD_HEX("  USBSTS=",  mmio_r32(op_basis, XHCI_USBSTS), 8);
        RSD_HEX("  CONFIG=",  mmio_r32(op_basis, XHCI_CONFIG), 8);
        RSD_HEX("  CRCR=",    mmio_r64(op_basis, XHCI_CRCR), 16);
        RSD_HEX("  DCBAAP=",  mmio_r64(op_basis, XHCI_DCBAAP), 16);
        RSD_HEX("  ERSTSZ=",  mmio_r32(rt_basis, XHCI_RT_IR0 + XHCI_IR_ERSTSZ), 8);
        RSD_HEX("  ERSTBA=",  mmio_r64(rt_basis, XHCI_RT_IR0 + XHCI_IR_ERSTBA), 16);
        RSD_HEX("  ERDP=",    mmio_r64(rt_basis, XHCI_RT_IR0 + XHCI_IR_ERDP), 16);
        RSD_HEX("  Scratchpad-Seiten=", letzte_diagnose_max_scratchpad, 4);
        RSD_HEX("  HCCPARAMS1=", hccparams1, 8);
        {
            uint32_t xe2 = (hccparams1 >> 16) & 0xFFFF, of2 = xe2 * 4;
            for (int sich2 = 0; xe2 && sich2 < 12 && of2 < XHCI_MMIO_MAP_GROESSE; sich2++) {
                uint32_t e2 = mmio_r32(mmio_basis, of2);
                if (e2 == 0xFFFFFFFFu) break;
                RSD_HEX("  Cap@", of2, 4);
                RSD_HEX("    dword0=", e2, 8);
                uint32_t n2 = (e2 >> 8) & 0xFF;
                if (!n2) break;
                of2 += n2 * 4;
            }
        }
        RSD_HEX("  EventRing phys=", dma_phys(event_ring), 16);
        RSD_HEX("  ERST phys=", dma_phys(event_ring_segment_tabelle), 16);
        RSD_HEX("  DCBAA phys=", dma_phys(dcbaa), 16);
        {
            uint32_t xe = (hccparams1 >> 16) & 0xFFFF;
            uint32_t of = xe * 4;
            int gefunden = 0;
            for (int sich = 0; xe && sich < 64 && of < XHCI_MMIO_MAP_GROESSE; sich++) {
                uint32_t e = mmio_r32(mmio_basis, of);
                if (e == 0xFFFFFFFFu) break;
                if ((e & 0xFF) == 1) {
                    RSD_HEX("  USBLEGSUP=",     e, 8);
                    RSD_HEX("  USBLEGCTLSTS=",  mmio_r32(mmio_basis, of + 4), 8);
                    gefunden = 1;
                    break;
                }
                uint32_t nxt = (e >> 8) & 0xFF;
                if (!nxt) break;
                of += nxt * 4;
            }
            if (!gefunden) serial_debug_print("  Keine Legacy-Support-Capability gefunden.\n");
        }
        #undef RSD_HEX
        xhci_debug_pause("[xhci] RS-Diagnose bitte fotografieren, dann geht es mit RS=1 weiter.");
    }

    /* PM_INDEX explizit LOESCHEN, gleichzeitig mit dem Start — siehe
     * Konstanten-Kommentar oben. Verhindert, dass die Hardware den
     * Mikroframe-Zaehler waehrend unserer Reset-Versuche selbststaendig
     * anhaelt. */
    {
        uint32_t cmd = mmio_r32(op_basis, XHCI_USBCMD);
        cmd &= ~XHCI_CMD_PM_INDEX;
        cmd |= XHCI_CMD_RUN;
        serial_debug_print("[xhci] Trace 5: vor RS=1 schreiben.\n");
        mmio_w32(op_basis, XHCI_USBCMD, cmd);
        serial_debug_print("[xhci] Trace 6: RS=1 geschrieben.\n");
    }
    for (int versuch = 0; versuch < 1000; versuch++) {
        if (!(mmio_r32(op_basis, XHCI_USBSTS) & XHCI_STS_HALTED)) break;
        timer_busy_delay_ms(1);
    }
    serial_debug_print("[xhci] Trace 7: Warten auf !HALTED beendet.\n");

    int laeuft = !(mmio_r32(op_basis, XHCI_USBSTS) & XHCI_STS_HALTED);
    serial_debug_print(laeuft ? "[xhci] Controller laeuft.\n" : "[xhci] Controller haengt im Halted-Zustand.\n");

    /* NEUE DIAGNOSE: MFINDEX (Microframe-Index, Runtime-Register Offset
     * 0x00) — zaehlt die Hardware intern tatsaechlich Mikroframes (alle
     * 125us), sendet sie also echte "Start of Frame"-Aktivitaet auf den
     * Bus? Das ist reine Hardware-Automatik nach RS=1, aber NIE
     * geprueft. Faellt das aus, wuerde JEDES reale Geraet niemals
     * gueltige Busaktivitaet sehen und auf NICHTS antworten — waehrend
     * rein interne Kommandos (Enable Slot, Address Device mit BSR)
     * trotzdem klaglos funktionieren, weil sie den Bus gar nicht
     * brauchen. Genau unser Symptom. */
    /* NEUE DIAGNOSE: Kompletter Register-Schnappschuss, analog zu
     * Linux' eigenem Debug-Interface (/sys/kernel/debug/usb/xhci/) —
     * so laesst sich direkt mit einer BEKANNT FUNKTIONIERENDEN
     * Referenz vergleichen, statt einzelne Bits isoliert zu raten. */
    letzte_diagnose_reg_usbcmd = mmio_r32(op_basis, XHCI_USBCMD);
    letzte_diagnose_reg_usbsts = mmio_r32(op_basis, XHCI_USBSTS);
    letzte_diagnose_reg_config = mmio_r32(op_basis, XHCI_CONFIG);
    letzte_diagnose_reg_iman = mmio_r32(rt_basis, XHCI_RT_IR0);

    int mfindex_zaehlt = 0;
    if (laeuft) {
        uint32_t mfindex_1_roh = mmio_r32(rt_basis, 0x00);
        uint32_t mfindex_1 = mfindex_1_roh & 0x3FFF;
        timer_busy_delay_ms(20);    /* war 500 (siehe Bug-A-Auflosung: ohne aktiven Port
                                     * steht MFINDEX ohnehin still); vorher testweise deutlich laenger als die
                                     * vorherigen 10ms — falls der interne
                                     * Takt/PLL einfach mehr Anlaufzeit
                                     * braucht, sollte sich das hier zeigen. */
        uint32_t mfindex_2_roh = mmio_r32(rt_basis, 0x00);
        uint32_t mfindex_2 = mfindex_2_roh & 0x3FFF;
        letzte_diagnose_mfindex_1 = mfindex_1;
        letzte_diagnose_mfindex_2 = mfindex_2;
        /* TEMPORAER: ungemaskierten Rohwert zusaetzlich merken — falls
         * MFINDEX (Bits 13:0) unerwartet still steht, zeigt der Rest
         * des 32-Bit-Worts (Bits 31:14, laut Spezifikation reserviert
         * und immer 0), ob wir ueberhaupt am richtigen Register-Offset
         * lesen. */
        letzte_diagnose_mfindex_roh = mfindex_1_roh;
        mfindex_zaehlt = (mfindex_1 != mfindex_2);
        serial_debug_print(mfindex_zaehlt
            ? "[xhci] MFINDEX zaehlt hoch - Controller sendet Busaktivitaet.\n"
            : "[xhci] MFINDEX steht still -- kein aktiver Port, KEIN Fehler (zaehlt nach Port-Reset).\n");
    }
    if (mfindex_zaehlt_out) *mfindex_zaehlt_out = mfindex_zaehlt;

    xhci_debug_pause("[xhci] Bring-up abgeschlossen, MFINDEX-Ergebnis siehe oben.");

    return laeuft;
}

#define XHCI_MAX_KANDIDATEN 8

/* Alle xHCI-PCI-Funktionen sammeln (Klasse 0x0C, Subklasse 0x03,
 * ProgIF 0x30 = "xHCI") -- ein Board kann mehrere haben (z.B. eine
 * CPU-eigene und mehrere Chipsatz-eigene Funktionen). */
static int xhci_kandidaten_sammeln(struct pci_device** out, int max) {
    int anzahl = 0;
    int index = 0;
    struct pci_device* kandidat = pci_finde_klasse(0x0C, 0x03, index);
    while (kandidat && anzahl < max) {
        if (kandidat->prog_if == 0x30) out[anzahl++] = kandidat;
        int naechster = 0;
        for (int i = 0; i < pci_geraete_anzahl(); i++) {
            if (pci_geraet_get(i) == kandidat) { naechster = i + 1; break; }
        }
        kandidat = pci_finde_klasse(0x0C, 0x03, naechster);
    }
    return anzahl;
}

static void xhci_kandidat_loggen(const char* praefix, struct pci_device* k) {
    const char* hex = "0123456789ABCDEF";
    char zeile[96]; int p = 0;
    int j = 0;
    while (praefix[j]) zeile[p++] = praefix[j++];
    for (int nib = 1; nib >= 0; nib--) zeile[p++] = hex[(k->bus >> (nib*4)) & 0xF];
    zeile[p++] = ':';
    for (int nib = 1; nib >= 0; nib--) zeile[p++] = hex[(k->device >> (nib*4)) & 0xF];
    zeile[p++] = '.';
    zeile[p++] = hex[k->function & 0xF];
    const char* txt2 = " Vendor:Device="; j = 0;
    while (txt2[j]) zeile[p++] = txt2[j++];
    for (int nib = 3; nib >= 0; nib--) zeile[p++] = hex[(k->vendor_id >> (nib*4)) & 0xF];
    zeile[p++] = ':';
    for (int nib = 3; nib >= 0; nib--) zeile[p++] = hex[(k->device_id >> (nib*4)) & 0xF];
    zeile[p] = 0;
    serial_debug_print(zeile);
    serial_debug_putc('\n');
}

/* Schaltet an allen Root-Ports des AKTIVEN Controllers die Spannung ein
 * (falls aus) und zaehlt danach die Ports mit angeschlossenem Geraet
 * (CCS=1). Das tut ein echtes Betriebssystem beim Hub-Start ebenfalls
 * -- ohne Port-Spannung kann ein Geraet gar nicht erkannt werden. Nur
 * Diagnose/Log, keine Auswahl mehr (alle Controller bleiben aktiv). */
static int xhci_verbundene_ports_zaehlen(void) {
    int eingeschaltet = 0;
    for (int p = 0; p < port_anzahl; p++) {
        if (!(portsc_lesen(p) & XHCI_PORTSC_PP)) {
            portsc_schreiben_ohne_wc(p, portsc_neutral_lesen(p) | XHCI_PORTSC_PP);
            eingeschaltet = 1;
        }
    }
    if (eingeschaltet) {
        timer_busy_delay_ms(20);    /* Spannung stabil (xHCI) */
        timer_busy_delay_ms(100);   /* USB-Debounce (USB 2.0, 7.1.7.3) */
    }
    int n = 0;
    cc->s_ccs_maske = 0;
    for (int p = 0; p < port_anzahl; p++) {
        if (portsc_lesen(p) & XHCI_PORTSC_CCS) {
            n++;
            if (p < 32) cc->s_ccs_maske |= (1u << p);
        }
    }
    return n;
}

static void ctrl_zuruecksetzen(struct xhci_ctrl* c) {
    memset(c, 0, sizeof(*c));
    c->s_command_ring_cycle = 1;
    c->s_event_ring_cycle = 1;
    c->s_enumeration_platz = -1;
}

/* ─── Alle xHCI-Controller hochfahren ───
 * GEAENDERT (24.09.): frueher wurde genau EIN Controller aktiv (erst
 * der erste im PCI-Scan, dann per MFINDEX-/Geraete-Kriterium). Auf dem
 * AM5-Board haengen Tastatur/Maus an einem ANDEREN der vier
 * Controller als Massenspeicher/Hub/Bluetooth -- ein einzelner
 * Controller reicht dort nicht. Jetzt: jeder Kandidat, der anlaeuft,
 * bleibt aktiv. Der USB-Kern sieht die Root-Ports aller Controller als
 * eine durchnummerierte Liste (siehe Wrapper vor xhci_ops). */
int xhci_init(void) {
    serial_debug_print("[xhci] Suche Controller...\n");

    struct pci_device* kandidaten[XHCI_MAX_KANDIDATEN];
    int kandidaten_anzahl = xhci_kandidaten_sammeln(kandidaten, XHCI_MAX_KANDIDATEN);
    if (kandidaten_anzahl == 0) {
        serial_debug_print("[xhci] Kein xHCI-Controller gefunden.\n");
        return 0;
    }

    letzte_diagnose_kandidaten = kandidaten_anzahl;
    for (int i = 0; i < kandidaten_anzahl; i++) {
        xhci_kandidat_loggen(i == 0 ? "[xhci] Kandidat (wird zuerst versucht): Bus="
                                    : "[xhci] Weiterer Kandidat: Bus=", kandidaten[i]);
    }

    ctrl_anzahl = 0;
    enum_ctrl = 0;
    for (int i = 0; i < kandidaten_anzahl && ctrl_anzahl < XHCI_MAX_CTRL; i++) {
        struct xhci_ctrl* c = &ctrl_pool[ctrl_anzahl];
        ctrl_zuruecksetzen(c);
        cc = c;
        /* Nur der erste Controller bekommt die interaktiven 6-s-Pausen
         * (Fotografieren des Logs) -- bei vier Controllern waeren es
         * sonst gut 70 Sekunden Bootzeit. */
        xhci_pausen_unterdruecken = (i > 0);

        int mfindex_zaehlt = 0;
        int lief = xhci_versuch_controller(kandidaten[i], &mfindex_zaehlt);
        if (!lief || c->s_port_anzahl <= 0) {
            serial_debug_print("[xhci] Kandidat lief nicht an -- uebersprungen.\n");
            continue;
        }

        int verbunden = xhci_verbundene_ports_zaehlen();
        {
            char zeile[64]; int p = 0; int j = 0;
            const char* t = "[xhci] Controller "; while (t[j]) zeile[p++] = t[j++];
            zeile[p++] = (char)('1' + ctrl_anzahl);
            const char* t2 = ": Ports mit Geraet = "; j = 0; while (t2[j]) zeile[p++] = t2[j++];
            zeile[p++] = (char)('0' + (verbunden / 10) % 10);
            zeile[p++] = (char)('0' + verbunden % 10);
            zeile[p++] = '\n'; zeile[p] = 0;
            serial_debug_print(zeile);
        }
        ctrl_anzahl++;
#if !XHCI_MEHRERE_CONTROLLER
        break;   /* altes Verhalten: nur der erste laufende Controller */
#endif
    }
    xhci_pausen_unterdruecken = 0;

    /* Virtuelle Portnummern: Controller nacheinander durchnummerieren. */
    int basis = 0;
    for (int i = 0; i < ctrl_anzahl; i++) {
        ctrl_pool[i].s_port_basis = basis;
        basis += ctrl_pool[i].s_port_anzahl;
    }
    cc = &ctrl_pool[0];
    return ctrl_anzahl > 0;
}

int xhci_controller_anzahl(void) { return ctrl_anzahl; }
void xhci_controller_waehlen(int i) {
    if (i >= 0 && i < ctrl_anzahl) cc = &ctrl_pool[i];
}
uint32_t xhci_diagnose_ccs_maske(void) { return cc->s_ccs_maske; }
int xhci_diagnose_port_basis(void) { return cc->s_port_basis; }
int xhci_diagnose_port_anzahl_lokal(void) { return port_anzahl; }

/* ─── Control-Transfer ─── */

/* EP0-Ring-Index um einen Platz weiterschalten, inkl. Cycle-Toggle beim
 * Wrap — UND, wie beim Command-Ring, das Link-TRB neu beschreiben, mit
 * dem ALTEN (noch nicht gedrehten) Zyklus — siehe ausfuehrliche
 * Begruendung beim Command-Ring-Analogon weiter oben: der Controller
 * erwartet beim Erreichen des Link-TRB noch den fuer DIESEN Durchlauf
 * gueltigen Zyklus, nicht den kommenden. Als Hilfsfunktion, damit die
 * drei Aufrufstellen (Setup/Daten/Status-Stage) nicht denselben Fix
 * separat pflegen muessen. */
static void ep0_ring_weiterschalten(struct xhci_geraet* g) {
    g->ep0_ring_index++;
    if (g->ep0_ring_index >= XHCI_RING_TRBS - 1) {
        g->ep0_ring[XHCI_RING_TRBS - 1].control =
            (TRB_TYPE_LINK << TRB_TYPE_SHIFT) | (1u << 1) | (uint32_t)g->ep0_ring_cycle;
        g->ep0_ring_index = 0;
        g->ep0_ring_cycle ^= 1;
    }
}

/* Kern eines Control-Transfers, direkt auf einem bereits bekannten
 * Geraete-Platz — ausgelagert aus xhci_control_transfer(), damit
 * geraet_adressieren() denselben Mechanismus fuer die anfaengliche
 * 8-Byte-Sondierung nutzen kann (siehe BSR-Zweiphasen-Ansatz dort:
 * xHCI-Spezifikation Abschnitt 4.3.4, "USB2 Software" — Address
 * Device mit BSR=1 richtet EP0 unter der Default-Adresse 0 ein, OHNE
 * ein echtes SET_ADDRESS auf dem Draht zu senden; danach kann man per
 * normalem Control-Transfer die ECHTE maximale Paketgroesse erfragen,
 * bevor man mit dem korrekten Wert die wirkliche Adresse vergibt).
 * Frueher wurde die maximale Paketgroesse blind geraten (8 oder 64,
 * je nach Low-Speed) — funktionierte in QEMU, fuehrte auf echter
 * Hardware konsequent zu Completion-Code 4 (USB Transaction Error)
 * bei JEDEM getesteten Geraet und Port, unabhaengig von Maus/
 * Tastatur-Spezifika. */
static int control_transfer_kern(struct xhci_geraet* g, const void* setup_paket,
                                 void* daten, uint16_t laenge, int richtung_in,
                                 int* completion_code_out) {
    if (completion_code_out) *completion_code_out = -100;   /* "gar kein Event gesehen" */
    const uint8_t* setup_bytes = (const uint8_t*)setup_paket;

    struct xhci_trb* setup_trb = &g->ep0_ring[g->ep0_ring_index];
    setup_trb->parameter_lo = ((uint32_t)setup_bytes[3] << 24) | ((uint32_t)setup_bytes[2] << 16)
                             | ((uint32_t)setup_bytes[1] << 8) | setup_bytes[0];
    setup_trb->parameter_hi = ((uint32_t)setup_bytes[7] << 24) | ((uint32_t)setup_bytes[6] << 16)
                             | ((uint32_t)setup_bytes[5] << 8) | setup_bytes[4];
    setup_trb->status = 8;
    {
        uint32_t trt = (laenge == 0) ? TRB_TRT_NO_DATA : (richtung_in ? TRB_TRT_IN : TRB_TRT_OUT);
        setup_trb->control = (TRB_TYPE_SETUP_STAGE << TRB_TYPE_SHIFT)
                            | (1u << 6)
                            | (trt << 16)
                            | (uint32_t)g->ep0_ring_cycle;
    }
    ep0_ring_weiterschalten(g);

    struct xhci_trb* data_trb = 0;
    if (laenge > 0 && daten) {
        data_trb = &g->ep0_ring[g->ep0_ring_index];
        uint64_t phys = dma_phys(daten);
        data_trb->parameter_lo = (uint32_t)(phys & 0xFFFFFFFF);
        data_trb->parameter_hi = (uint32_t)(phys >> 32);
        data_trb->status = laenge;
        data_trb->control = (TRB_TYPE_DATA_STAGE << TRB_TYPE_SHIFT)
                           | ((uint32_t)(richtung_in ? 1 : 0) << 16)
                           | TRB_IOC
                           | (uint32_t)g->ep0_ring_cycle;
        ep0_ring_weiterschalten(g);
    }

    struct xhci_trb* status_trb = &g->ep0_ring[g->ep0_ring_index];
    int status_richtung_in = (laenge > 0) ? !richtung_in : 1;
    status_trb->parameter_lo = 0;
    status_trb->parameter_hi = 0;
    status_trb->status = 0;
    status_trb->control = (TRB_TYPE_STATUS_STAGE << TRB_TYPE_SHIFT)
                         | ((uint32_t)status_richtung_in << 16)
                         | TRB_IOC
                         | (uint32_t)g->ep0_ring_cycle;
    struct xhci_trb* eingereichtes_status_trb = status_trb;
    ep0_ring_weiterschalten(g);

    doorbell_klingeln(g->slot * 4, 1);

    int fehler = 0;
    int gefunden = 0;
    int uebertragen = 0;
    /* Dieselbe Korrektur wie bei auf_command_completion_warten() —
     * siehe dortiger Kommentar (Iterationszahl -> Zeit, aber ueber
     * timer_busy_delay_ms() statt timer_get_ticks(), da diese
     * Funktion ebenfalls vor sti() laeuft und tick_count sich sonst
     * nie bewegt haette). */
    for (int versuch = 0; versuch < 500 && !gefunden; versuch++) {
        struct xhci_trb* ev = event_ansehen();
        if (!ev) { timer_busy_delay_ms(1); continue; }

        uint32_t typ = (ev->control >> TRB_TYPE_SHIFT) & TRB_TYPE_MASK;
        if (typ != TRB_TYPE_TRANSFER_EVENT) { event_quittieren(); continue; }

        uint64_t zeigt_auf = ((uint64_t)ev->parameter_hi << 32) | ev->parameter_lo;
        int code = (int)((ev->status >> 24) & 0xFF);

        /* Fremdes Ereignis (z.B. ein Interrupt-Bericht einer Tastatur, waehrend
         * dieser Transfer laeuft): NICHT verwerfen, sondern an die normale
         * Behandlung geben, sonst geraet der Interrupt-Ring aus dem Takt.
         * Unbekannte Ereignisse (Rueckgabe 0) behandeln wir wie bisher. */
        if (zeigt_auf != dma_phys(eingereichtes_status_trb)
            && !(data_trb && zeigt_auf == dma_phys(data_trb))
            && zeigt_auf != dma_phys(setup_trb)) {
            if (fremdes_event_weiterleiten(ev)) { event_quittieren(); continue; }
        }

        /* Nov 2026 (mit Freigabe): Lehnt das Geraet schon die Setup-Phase ab (STALL), meldet der Controller das am
         * Setup-TRB -- danach kommt fuer diesen Transfer nichts mehr. Vorher wurde das Ereignis uebergangen und der
         * Transfer lief ins Zeitlimit, ohne dass der Aufrufer den Grund (STALL) erfuhr. Dasselbe bei einem Abbruch in
         * der Datenphase mit STALL/Babble/Uebertragungsfehler: der Endpunkt haelt an, die Status-Phase kommt nie. */
        if (zeigt_auf == dma_phys(setup_trb)) {
            gefunden = 1;
            if (completion_code_out) *completion_code_out = code;
            if (code != TRB_COMPLETION_SUCCESS) fehler = 1;
        } else if (data_trb && zeigt_auf == dma_phys(data_trb) && (code == 6 || code == 3 || code == 4)) {
            gefunden = 1;
            fehler = 1;
            if (completion_code_out) *completion_code_out = code;
        } else if (zeigt_auf == dma_phys(eingereichtes_status_trb)) {
            gefunden = 1;
            if (completion_code_out) *completion_code_out = code;
            /* AMD-xHCI-Eigenheit (bestaetigt von AMD selbst im Linux-
             * Kernel-Patch "usb: xhci: amd chipset also needs short
             * TX quirk", ausnahmslos fuer JEDEN AMD-Controller aktiv:
             * ein legitimes Short-Packet (weniger Bytes als angefragt
             * — bei einer 8-Byte-Sondierung z.B. der Normalfall) kann
             * statt des korrekten Short-Packet-Codes fehlerhaft
             * gemeldet werden. Denselben Fehler hatten wir schon
             * einmal beim Interrupt-Endpunkt (Maus-Reports) gefunden
             * und gefixt — hier bei der Control-Transfer-Sondierung
             * fehlte er noch. Short Packet ist kein Fehler. */
            if (code != TRB_COMPLETION_SUCCESS && code != TRB_COMPLETION_SHORT_PACKET) fehler = 1;
        } else if (laenge > 0 && daten && code != TRB_COMPLETION_SUCCESS
                                       && code != TRB_COMPLETION_SHORT_PACKET) {
            fehler = 1;
            if (completion_code_out) *completion_code_out = code;
        } else if (laenge > 0 && daten) {
            uint32_t restlaenge = ev->status & 0xFFFFFF;
            uebertragen = (int)laenge - (int)restlaenge;
        }
        event_quittieren();
    }

    if (!gefunden) return -1;
    if (fehler) return -1;
    return uebertragen;
}

static int xhci_control_transfer_c(uint8_t adresse, uint8_t max_paketgroesse,
                          const void* setup_paket,
                          void* daten, uint16_t laenge, int richtung_in,
                          int lowspeed) {
    (void)lowspeed;

    struct xhci_geraet* g = geraet_finden(adresse);
    if (!g) {
        serial_debug_print("[xhci] control_transfer: kein passendes Geraet gefunden.\n");
        return -1;
    }

    evaluate_context_falls_noetig(g, max_paketgroesse);

    /* SET_ADDRESS abfangen: bei xHCI gibt es das nicht als normalen
     * Control-Transfer — die Adressvergabe passiert schon beim Port-
     * Reset ueber das Address-Device-Kommando (siehe
     * xhci_port_reset_und_aktivieren). Hier nur die vom USB-Kern
     * gewaehlte Adresse im Geraete-Platz merken (damit spaetere
     * Aufrufe mit dieser Adresse denselben Platz wiederfinden, siehe
     * geraet_finden()), "erfolgreich" melden, fertig — damit usb.c
     * unveraendert bleibt (siehe usb_hc_ops-Kommentar in usb.h). */
    const uint8_t* setup_bytes = (const uint8_t*)setup_paket;
    if (setup_bytes[1] == 0x05 /* USB_REQ_SET_ADDRESS */ && setup_bytes[0] == 0x00) {
        g->adresse = setup_bytes[2];   /* wValue low byte */
        enumeration_platz = -1;   /* nicht mehr "bei Adresse 0" — ab jetzt
                                   * ueber die echte Adresse auffindbar */
        return 0;
    }

    /* Setup-Stage-TRB */
    int abschluss = -100;
    int uebertragen = control_transfer_kern(g, setup_paket, daten, laenge, richtung_in, &abschluss);
    if (uebertragen < 0) {
        serial_debug_print("[xhci] Transfer: Fehler/Zeitlimit.\n");
        /* Nov 2026 (mit Freigabe): Lehnt das Geraet eine Anfrage ab (STALL, Code 6) oder bricht sie mit Babble (3) /
         * Uebertragungsfehler (4) ab, haelt der Controller Endpunkt 0 an (xHCI 4.10.2.1). Ohne Reset Endpoint + Set TR
         * Dequeue Pointer scheiterte danach JEDER weitere Steuertransfer an dieses Geraet (z. B. der Report-Deskriptor
         * nach einem abgelehnten SET_PROTOCOL). Nur bei diesen Codes: dann ist der Endpunkt sicher "Halted"; bei einem
         * reinen Zeitlimit liefe Set TR Dequeue auf einem laufenden Endpunkt ins Leere und der Ring geriete aus dem Takt. */
        if (abschluss == 6 || abschluss == 3 || abschluss == 4) {
            serial_debug_print("[xhci] Endpunkt 0 angehalten (STALL/Fehler) - setze ihn zurueck.\n");
            endpoint_zuruecksetzen(g, 1);
        }
        return -1;
    }
    {
        const char* hex = "0123456789ABCDEF";
        char zeile[64];   /* War 40 — zu knapp fuer Praefix + 4 Hex-Ziffern,
                            * siehe Ruecksprache (garbelte Ausgabe "e0012"). */
        int p = 0;
        const char* txt = "[xhci] Transfer erfolgreich, uebertragen="; int j = 0;
        while (txt[j]) zeile[p++] = txt[j++];
        for (int nib = 3; nib >= 0; nib--) zeile[p++] = hex[(uebertragen >> (nib * 4)) & 0xF];
        zeile[p] = 0;
        serial_debug_print(zeile);
        serial_debug_putc('\n');
    }
    return uebertragen;
}

/* ─── usb_hc_ops: Hub-Unterstuetzung (Plan-Abschnitt 6, usb_hub.c) ─── */

static int xhci_hc_slot_lesen_c(uint8_t adresse) {
    struct xhci_geraet* g = geraet_finden(adresse);
    return g ? g->slot : 0;
}


/* Geraet wurde abgezogen (Hot-Plug): Slot beim Controller freigeben (Disable Slot), den Platz
 * in der Geraetetabelle leeren. Die DMA-Seiten der Ringe werden nicht zurueckgegeben (der
 * DMA-Allokator kennt kein Freigeben) - das kostet pro Ein-/Ausstecken einige KB, bei
 * ueblicher Nutzung unerheblich. */
static void xhci_geraet_entfernen_c(uint8_t adresse) {
    struct xhci_geraet* g = geraet_finden(adresse);
    if (!g || adresse == 0) return;
    int slot = g->slot;
    memset(g, 0, sizeof(*g));
    if (slot > 0) slot_deaktivieren(slot);
}

/* Siehe usb_hc_ops-Kommentar in usb.h fuer die Parameter-Bedeutung.
 * Baut fast genau wie xhci_port_reset_und_aktivieren()/port_versuch()
 * einen neuen Slot auf — der einzige Unterschied ist, WOHER root_port/
 * geschwindigkeit/route_string/TT-Angaben kommen (von usb_hub.c statt
 * aus dem eigenen PORTSC), und dass die Adresse vom Aufrufer schon
 * feststeht statt per SET_ADDRESS-Sonderbehandlung zu kommen (ein
 * Hub-Kind durchlaeuft kein "Adresse 0", siehe usb.h). */
static int xhci_hub_kind_adressieren_c(int hub_slot_intern, int hub_port,
                              int lowspeed, int highspeed,
                              uint32_t route_string_bisher, int route_tiefe_bisher,
                              int root_hub_port,
                              int tt_noetig, int tt_hub_slot, int tt_port,
                              uint8_t neue_adresse) {
    (void)hub_slot_intern;

    int platz = freien_geraeteplatz_finden();
    if (platz < 0) {
        serial_debug_print("[xhci] Hub-Kind: kein freier Geraete-Platz mehr.\n");
        return -1;
    }

    int slot = slot_aktivieren();
    if (slot == 0) {
        serial_debug_print("[xhci] Hub-Kind: kein Slot vergeben.\n");
        return -1;
    }

    uint8_t geschwindigkeit = lowspeed ? XHCI_SPEED_LOW
                            : highspeed ? XHCI_SPEED_HIGH
                            : XHCI_SPEED_FULL;
    uint8_t max_paket0 = lowspeed ? 8 : 64;

    /* Route String fuer DIESES Kind: der von usb_hub.c mitgegebene
     * Route String des HUBS selbst, plus hub_port als naechste Hex-
     * Ziffer an der Position, die route_tiefe_bisher vorgibt (xHCI-
     * Spezifikation 8.9 — von der Wurzel her aufgebaut, jede weitere
     * Hub-Stufe schiebt weiter nach links). */
    uint32_t route_string = route_string_bisher
                           | ((uint32_t)(hub_port & 0xF) << (route_tiefe_bisher * 4));

    int adressieren_code = -100;
    uint32_t adressieren_status = 0;
    int bsr_code = -100;
    int sonde_ergebnis = -100;
    int sonde_completion = -100;

    int tt_slot_param = tt_noetig ? tt_hub_slot : 0;

    /* root_hub_port kommt 0-basiert an (usb.c speichert es genau so,
     * identisch zur eigenen Portschleife in usb_init()) — der Slot-
     * Context braucht aber die 1-basierte Zaehlung, siehe die direkte
     * Root-Port-Adressierung weiter oben (dort steht "port + 1").
     * Hier fehlte diese Umrechnung komplett: jedes Hub-Kind bekam
     * dadurch die um 1 zu niedrige Root-Hub-Port-Nummer im Slot-
     * Context — der Controller sah eine inkonsistente Topologie und
     * lehnte die Adressierung ab (genau das gemeldete Symptom, auf
     * BEIDEN Hub-Ports gleichermassen). */
    int adressieren_ok = geraet_adressieren(
        platz, slot, (uint8_t)(root_hub_port + 1), lowspeed,
        max_paket0, geschwindigkeit,
        route_string, tt_slot_param, tt_port,
        &adressieren_code, &adressieren_status, &bsr_code,
        &sonde_ergebnis, &sonde_completion);

    if (!adressieren_ok) {
        serial_debug_print("[xhci] Hub-Kind: Adressierung fehlgeschlagen.\n");
        slot_deaktivieren(slot);
        return -1;
    }

    geraete[platz].adresse = neue_adresse;
    return 0;
}

/* ─── usb_hc_ops ─── */

/* usb.c ruft port_verbunden()/port_lowspeed() nach dem Reset noch
 * einmal auf, bevor es control_transfer() das erste Mal benutzt —
 * das passt zu unserem Ablauf, weil der Slot schon waehrend
 * xhci_port_reset_und_aktivieren() angelegt wurde (siehe dort). Die
 * "adresse"-Parameter in control_transfer() werden fuer die
 * SET_ADDRESS-Sonderbehandlung UND fuer die Geraete-Zuordnung
 * ausgewertet (siehe geraet_finden()) — bis zu XHCI_MAX_GERAETE (3)
 * Geraete koennen jetzt gleichzeitig aktiv sein. */
/* ═══ Oeffentliche usb_hc_ops-Funktionen: Controller waehlen, dann die
 * unveraenderte Einzel-Controller-Funktion (_c) aufrufen ═══════════════
 *
 * Root-Ports: der USB-Kern kennt EINE Liste ("virtuelle Ports"), die
 * Controller nacheinander durchnummeriert (s_port_basis).
 * Geraete: USB-Adressen sind global eindeutig (vom USB-Kern
 * vergeben); der besitzende Controller wird ueber die Geraete-
 * Tabellen gefunden. Adresse 0 = das Geraet, das gerade enumeriert
 * wird -- gehoert zum Controller des zuletzt zurueckgesetzten Ports. */

static struct xhci_ctrl* ctrl_von_port(int vport, int* lokal) {
    if (vport < 0) return 0;
    for (int i = 0; i < ctrl_anzahl; i++) {
        struct xhci_ctrl* c = &ctrl_pool[i];
        if (vport >= c->s_port_basis && vport < c->s_port_basis + c->s_port_anzahl) {
            if (lokal) *lokal = vport - c->s_port_basis;
            return c;
        }
    }
    return 0;
}

static struct xhci_ctrl* ctrl_von_adresse(uint8_t adresse) {
    if (adresse == 0) return enum_ctrl;
    for (int i = 0; i < ctrl_anzahl; i++) {
        for (int j = 0; j < XHCI_MAX_GERAETE; j++) {
            if (ctrl_pool[i].s_geraete[j].aktiv &&
                ctrl_pool[i].s_geraete[j].adresse == adresse) {
                return &ctrl_pool[i];
            }
        }
    }
    return 0;
}

int xhci_port_anzahl(void) {
    int summe = 0;
    for (int i = 0; i < ctrl_anzahl; i++) summe += ctrl_pool[i].s_port_anzahl;
    return summe;
}

uint32_t xhci_port_status_roh(int vport) {
    int l; struct xhci_ctrl* c = ctrl_von_port(vport, &l);
    if (!c) return 0;
    cc = c;
    return xhci_port_status_roh_c(l);
}

int xhci_port_geraet_verbunden(int vport) {
    int l; struct xhci_ctrl* c = ctrl_von_port(vport, &l);
    if (!c) return 0;
    cc = c;
    return xhci_port_geraet_verbunden_c(l);
}

int xhci_port_ist_lowspeed(int vport) {
    int l; struct xhci_ctrl* c = ctrl_von_port(vport, &l);
    if (!c) return 0;
    cc = c;
    return xhci_port_ist_lowspeed_c(l);
}

int xhci_port_ist_highspeed(int vport) {
    int l; struct xhci_ctrl* c = ctrl_von_port(vport, &l);
    if (!c) return 0;
    cc = c;
    return xhci_port_ist_highspeed_c(l);
}

void xhci_port_reset_und_aktivieren(int vport) {
    int l; struct xhci_ctrl* c = ctrl_von_port(vport, &l);
    if (!c) return;
    cc = c;
    enum_ctrl = c;
    xhci_port_reset_und_aktivieren_c(l);
}

int xhci_control_transfer(uint8_t adresse, uint8_t max_paketgroesse,
                          const void* setup_paket, void* daten, uint16_t laenge,
                          int richtung_in, int lowspeed) {
    struct xhci_ctrl* c = ctrl_von_adresse(adresse);
    if (!c) return -1;
    cc = c;
    return xhci_control_transfer_c(adresse, max_paketgroesse, setup_paket, daten,
                                   laenge, richtung_in, lowspeed);
}

int xhci_interrupt_endpunkt_einrichten(uint8_t adresse, uint8_t ep_adresse,
                                       uint16_t max_paketgroesse, uint8_t intervall) {
    struct xhci_ctrl* c = ctrl_von_adresse(adresse);
    if (!c) return 0;
    cc = c;
    return xhci_interrupt_endpunkt_einrichten_c(adresse, ep_adresse, max_paketgroesse, intervall);
}

int xhci_interrupt_bericht_abholen(uint8_t adresse, uint8_t ep_adresse,
                                   void* puffer, uint16_t max_laenge) {
    struct xhci_ctrl* c = ctrl_von_adresse(adresse);
    if (!c) return -1;
    cc = c;
    return xhci_interrupt_bericht_abholen_c(adresse, ep_adresse, puffer, max_laenge);
}

int xhci_bulk_endpunkt_einrichten(uint8_t adresse, uint8_t ep_adresse,
                                  uint16_t max_paketgroesse, int richtung_in) {
    struct xhci_ctrl* c = ctrl_von_adresse(adresse);
    if (!c) return 0;
    cc = c;
    return xhci_bulk_endpunkt_einrichten_c(adresse, ep_adresse, max_paketgroesse, richtung_in);
}

int xhci_bulk_transfer(uint8_t adresse, uint8_t ep_adresse,
                       void* daten, uint32_t laenge, int richtung_in) {
    struct xhci_ctrl* c = ctrl_von_adresse(adresse);
    if (!c) return -1;
    cc = c;
    return xhci_bulk_transfer_c(adresse, ep_adresse, daten, laenge, richtung_in);
}

int xhci_streams_moeglich(uint8_t adresse) {
    struct xhci_ctrl* c = ctrl_von_adresse(adresse);
    if (!c) return 0;
    cc = c;
    return xhci_streams_moeglich_c();
}
int xhci_sep_einrichten(uint8_t adresse, int n, const uint8_t* ep_adr, const uint16_t* mps,
                        const uint8_t* burst, const uint8_t* streams_wunsch, int* streams_ist) {
    struct xhci_ctrl* c = ctrl_von_adresse(adresse);
    if (!c) return 0;
    cc = c;
    return xhci_sep_einrichten_c(adresse, n, ep_adr, mps, burst, streams_wunsch, streams_ist);
}
void xhci_sep_entfernen(uint8_t adresse) {
    struct xhci_ctrl* c = ctrl_von_adresse(adresse);
    if (!c) return;
    cc = c;
    xhci_sep_entfernen_c(adresse);
}
void xhci_sep_zuruecksetzen(uint8_t adresse) {
    struct xhci_ctrl* c = ctrl_von_adresse(adresse);
    if (!c) return;
    cc = c;
    xhci_sep_zuruecksetzen_c(adresse);
}
int xhci_sep_transfers(uint8_t adresse, struct xhci_sep_auftrag* a, int n, uint32_t zeitlimit_ms) {
    struct xhci_ctrl* c = ctrl_von_adresse(adresse);
    if (!c) return -1;
    cc = c;
    return xhci_sep_transfers_c(adresse, a, n, zeitlimit_ms);
}

int xhci_bulk_in_starten(uint8_t adresse, uint8_t ep_adresse, void* daten, uint32_t laenge) {
    struct xhci_ctrl* c = ctrl_von_adresse(adresse);
    if (!c) return 0;
    cc = c;
    return xhci_bulk_in_starten_c(adresse, ep_adresse, daten, laenge);
}

int xhci_bulk_in_ergebnis(uint8_t adresse, uint8_t ep_adresse) {
    struct xhci_ctrl* c = ctrl_von_adresse(adresse);
    if (!c) return -1;
    cc = c;
    return xhci_bulk_in_ergebnis_c(adresse, ep_adresse);
}

int xhci_iso_out_einrichten(uint8_t adresse, uint8_t ep_adresse, uint16_t mps, uint8_t binterval) {
    struct xhci_ctrl* c = ctrl_von_adresse(adresse);
    if (!c) return 0;
    cc = c;
    return xhci_iso_out_einrichten_c(adresse, ep_adresse, mps, binterval);
}

int xhci_iso_out_frei(uint8_t adresse, uint8_t ep_adresse) {
    struct xhci_ctrl* c = ctrl_von_adresse(adresse);
    if (!c) return 0;
    cc = c;
    return xhci_iso_out_frei_c(adresse, ep_adresse);
}

int xhci_iso_out_queue(uint8_t adresse, uint8_t ep_adresse, const void* daten, const uint16_t* laengen, int n) {
    struct xhci_ctrl* c = ctrl_von_adresse(adresse);
    if (!c) return 0;
    cc = c;
    return xhci_iso_out_queue_c(adresse, ep_adresse, daten, laengen, n);
}

int xhci_iso_in_einrichten(uint8_t adresse, uint8_t ep_adresse, uint16_t mps, uint8_t burst, uint32_t esit, uint8_t binterval) {
    struct xhci_ctrl* c = ctrl_von_adresse(adresse);
    if (!c) return 0;
    cc = c;
    return xhci_iso_in_einrichten_c(adresse, ep_adresse, mps, burst, esit, binterval);
}

int xhci_iso_in_starten(uint8_t adresse, uint8_t ep_adresse) {
    struct xhci_ctrl* c = ctrl_von_adresse(adresse);
    if (!c) return 0;
    cc = c;
    return xhci_iso_in_starten_c(adresse, ep_adresse);
}

int xhci_iso_in_lesen(uint8_t adresse, uint8_t ep_adresse, void* ziel, uint32_t max) {
    struct xhci_ctrl* c = ctrl_von_adresse(adresse);
    if (!c) return -1;
    cc = c;
    return xhci_iso_in_lesen_c(adresse, ep_adresse, ziel, max);
}

int xhci_iso_in_stoppen(uint8_t adresse, uint8_t ep_adresse) {
    struct xhci_ctrl* c = ctrl_von_adresse(adresse);
    if (!c) return 0;
    cc = c;
    return xhci_iso_in_stoppen_c(adresse, ep_adresse);
}

int xhci_hc_slot_lesen(uint8_t adresse) {
    struct xhci_ctrl* c = ctrl_von_adresse(adresse);
    if (!c) return 0;
    cc = c;
    return xhci_hc_slot_lesen_c(adresse);
}

int xhci_hub_kind_adressieren(int hub_slot_intern, int hub_port,
                              int lowspeed, int highspeed,
                              uint32_t route_string_bisher, int route_tiefe_bisher,
                              int root_hub_port,
                              int tt_noetig, int tt_hub_slot, int tt_port,
                              uint8_t neue_adresse) {
    int l; struct xhci_ctrl* c = ctrl_von_port(root_hub_port, &l);
    if (!c) return -1;
    cc = c;
    /* Ab hier zaehlt der LOKALE Root-Port des Controllers (0-basiert). */
    return xhci_hub_kind_adressieren_c(hub_slot_intern, hub_port, lowspeed, highspeed,
                                       route_string_bisher, route_tiefe_bisher, l,
                                       tt_noetig, tt_hub_slot, tt_port, neue_adresse);
}

void xhci_geraet_entfernen(uint8_t adresse) {
    struct xhci_ctrl* c = ctrl_von_adresse(adresse);
    if (!c) return;
    cc = c;
    xhci_geraet_entfernen_c(adresse);
}

/* Ab hier darf `port_anzahl` wieder als Feldname im Initialisierer
 * stehen (das Makro von oben wuerde ".port_anzahl" zerstoeren). */
#undef port_anzahl

const struct usb_hc_ops xhci_ops = {
    .control_transfer = xhci_control_transfer,
    .port_anzahl = xhci_port_anzahl,
    .port_verbunden = xhci_port_geraet_verbunden,
    .port_lowspeed = xhci_port_ist_lowspeed,
    .port_highspeed = xhci_port_ist_highspeed,
    .port_reset = xhci_port_reset_und_aktivieren,
    .interrupt_endpunkt_einrichten = xhci_interrupt_endpunkt_einrichten,
    .interrupt_bericht_abholen = xhci_interrupt_bericht_abholen,
    .hub_kind_adressieren = xhci_hub_kind_adressieren,
    .hc_slot_lesen = xhci_hc_slot_lesen,
    .bulk_endpunkt_einrichten = xhci_bulk_endpunkt_einrichten,
    .bulk_transfer = xhci_bulk_transfer,
    .geraet_entfernen = xhci_geraet_entfernen,
    .bulk_in_starten = xhci_bulk_in_starten,
    .bulk_in_ergebnis = xhci_bulk_in_ergebnis,
    .iso_out_einrichten = xhci_iso_out_einrichten,
    .iso_out_frei = xhci_iso_out_frei,
    .iso_out_queue = xhci_iso_out_queue,
    .iso_in_einrichten = xhci_iso_in_einrichten,
    .iso_in_starten = xhci_iso_in_starten,
    .iso_in_lesen = xhci_iso_in_lesen,
    .iso_in_stoppen = xhci_iso_in_stoppen,
};


/* ─── Ruhezustand (S3, siehe s3.c) ─────────────────────────────────────────────────────────
 * EIGENE Aufwachfunktion; der normale Start (xhci_versuch_controller) bleibt unveraendert.
 *
 * Voraussetzung: vor dem Einschlafen wurden alle USB-Geraete abgezogen (usb_s3_ruhen), d.h. es
 * gibt keine aktiven Slots mehr. Je Controller: anhalten, HCRESET, dann Ringe, DCBAA und Event-Ring
 * in den vorhandenen Speicherbereichen neu eintragen (die Scratchpad-Seiten in DCBAA[0] bleiben),
 * Interrupter freigeben, starten, Port-Spannung einschalten. Die Geraete findet danach der
 * normale Hot-Plug-Pfad (usb_s3_neu_erkennen). Rueckgabe: Zahl der wieder laufenden Controller. */
int xhci_s3_wecken(void) {
    int laufend = 0;
    struct xhci_ctrl* vorher = cc;
    for (int ci = 0; ci < ctrl_anzahl; ci++) {
        cc = &ctrl_pool[ci];
        if (!op_basis || !command_ring || !event_ring || !dcbaa) continue;

        /* Speicherzugriff und Bus-Master wieder sicherstellen (PCI-Restore hat es meist schon getan) */
        {
            struct pci_device* pd = 0;
            for (int i = 0; i < pci_geraete_anzahl(); i++) {
                struct pci_device* k = pci_geraet_get(i);
                if (k && k->bus == cc->s_d_bus && k->device == cc->s_d_device && k->function == cc->s_d_function) { pd = k; break; }
            }
            if (pd) {
                uint16_t cmd = pci_read16(pd->bus, pd->device, pd->function, 0x04);
                cmd |= 0x0006;        /* Memory Space + Bus Master */
                cmd |= (1u << 10);    /* INTx aus (wir pollen) */
                pci_write16(pd->bus, pd->device, pd->function, 0x04, cmd);
            }
        }

        uint32_t cl = mmio_r32(mmio_basis, XHCI_CAPLENGTH);
        if ((cl & 0xFF) < 0x10 || mmio_r32(mmio_basis, XHCI_HCSPARAMS1) == 0xFFFFFFFFu) {
            serial_debug_print("[xhci] S3: Controller antwortet nicht.\n");
            continue;
        }

        mmio_w32(op_basis, XHCI_USBCMD, 0);
        for (int v = 0; v < 1000; v++) {
            if (mmio_r32(op_basis, XHCI_USBSTS) & XHCI_STS_HALTED) break;
            timer_busy_delay_ms(1);
        }
        mmio_w32(op_basis, XHCI_USBCMD, XHCI_CMD_HCRESET);
        int fertig = 0;
        for (int v = 0; v < 1000; v++) {
            if (!(mmio_r32(op_basis, XHCI_USBCMD) & XHCI_CMD_HCRESET) && !(mmio_r32(op_basis, XHCI_USBSTS) & XHCI_STS_CNR)) { fertig = 1; break; }
            timer_busy_delay_ms(1);
        }
        if (!fertig) { serial_debug_print("[xhci] S3: Reset-Zeitlimit.\n"); continue; }

        mmio_w32(op_basis, XHCI_CONFIG, (uint32_t)max_slots);

        /* Command-Ring neu (gleicher Speicher) */
        memset(command_ring, 0, 4096);
        command_ring_index = 0;
        command_ring_cycle = 1;
        {
            struct xhci_trb* link = &command_ring[XHCI_RING_TRBS - 1];
            uint64_t bp = dma_phys(command_ring);
            link->parameter_lo = (uint32_t)(bp & 0xFFFFFFFF);
            link->parameter_hi = (uint32_t)(bp >> 32);
            link->control = (TRB_TYPE_LINK << TRB_TYPE_SHIFT) | (1u << 1) | TRB_CYCLE;
            mfence();
            mmio_w64(op_basis, XHCI_CRCR, bp | command_ring_cycle);
        }

        /* DCBAA: Slot-Zeiger leeren, [0] (Scratchpad) behalten */
        for (int i = 1; i <= max_slots; i++) dcbaa[i] = 0;
        mfence();
        mmio_w64(op_basis, XHCI_DCBAAP, dma_phys(dcbaa));
        mmio_w32(op_basis, XHCI_DNCTRL, (1u << 1));

        /* Event-Ring neu (gleicher Speicher), Reihenfolge wie im normalen Start (XHCI_FIX_ERST_ORDER) */
        memset(event_ring, 0, (size_t)XHCI_EVENT_TRBS * sizeof(struct xhci_trb));
        event_ring_index = 0;
        event_ring_cycle = 1;
        {
            uint64_t seg_phys = dma_phys(event_ring);
            uint32_t* erst = (uint32_t*)event_ring_segment_tabelle;
            erst[0] = (uint32_t)(seg_phys & 0xFFFFFFFF);
            erst[1] = (uint32_t)(seg_phys >> 32);
            erst[2] = XHCI_EVENT_TRBS;
            erst[3] = 0;
            mmio_w32(rt_basis, XHCI_RT_IR0 + XHCI_IR_ERSTSZ, 1);
#if XHCI_FIX_ERST_ORDER
            mmio_w64(rt_basis, XHCI_RT_IR0 + XHCI_IR_ERSTBA, dma_phys(event_ring_segment_tabelle));
            mfence();
            mmio_w64(rt_basis, XHCI_RT_IR0 + XHCI_IR_ERDP, seg_phys);
#else
            mmio_w64(rt_basis, XHCI_RT_IR0 + XHCI_IR_ERDP, seg_phys);
            mfence();
            mmio_w64(rt_basis, XHCI_RT_IR0 + XHCI_IR_ERSTBA, dma_phys(event_ring_segment_tabelle));
#endif
        }

        /* alle Geraete-/Slot-Verwaltung leeren (Geraete sind vorher abgezogen worden) */
        memset(geraete, 0, sizeof(struct xhci_geraet) * XHCI_MAX_GERAETE);
        enumeration_platz = -1;

        {
            uint32_t cmd_int = mmio_r32(op_basis, XHCI_USBCMD) | XHCI_CMD_INTE;
            mmio_w32(op_basis, XHCI_USBCMD, cmd_int);
            uint32_t iman = mmio_r32(rt_basis, XHCI_RT_IR0) | XHCI_IMAN_IE;
            mmio_w32(rt_basis, XHCI_RT_IR0, iman);
            (void)mmio_r32(rt_basis, XHCI_RT_IR0);
        }
        {
            uint32_t cmd = mmio_r32(op_basis, XHCI_USBCMD);
            cmd &= ~XHCI_CMD_PM_INDEX;
            cmd |= XHCI_CMD_RUN;
            mmio_w32(op_basis, XHCI_USBCMD, cmd);
        }
        for (int v = 0; v < 1000; v++) {
            if (!(mmio_r32(op_basis, XHCI_USBSTS) & XHCI_STS_HALTED)) break;
            timer_busy_delay_ms(1);
        }
        if (mmio_r32(op_basis, XHCI_USBSTS) & XHCI_STS_HALTED) {
            serial_debug_print("[xhci] S3: Controller startet nicht.\n");
            continue;
        }
        xhci_verbundene_ports_zaehlen();   /* schaltet die Port-Spannung ein */
        laufend++;
        serial_debug_print("[xhci] S3: Controller wieder gestartet.\n");
    }
    cc = vorher;
    return laufend;
}


/* Root-Port in den Suspend (U3) setzen, damit ein Geraet mit eingeschaltetem Remote-Wakeup den Rechner wecken kann (Standby, aufwachen.c).
 * Nur fuer einen Port mit aktivem Geraet; das Geraet muss vorher den Remote-Wakeup freigegeben haben.
 * Rueckgabe 0 = Port steht in U3 (PCI-Ort des Controllers in bus, dev und fn), sonst -1. Beim Aufwachen setzt xhci_s3_wecken den Controller
 * ohnehin zurueck; kommt es nicht zum Schlaf, bleibt der Port bis dahin einfach ruhig. */
int xhci_port_suspendieren(int vport, int* bus, int* dev, int* fn) {
    int l; struct xhci_ctrl* c = ctrl_von_port(vport, &l);
    if (!c) return -1;
    struct xhci_ctrl* vorher = cc;
    cc = c;
    int rc = -1;
    uint32_t v = portsc_lesen(l);
    if ((v & XHCI_PORTSC_CCS) && (v & XHCI_PORTSC_PED)) {
        uint32_t n = portsc_neutral_lesen(l) & ~(0xFu << 5);
        n |= (3u << 5) | (1u << 16);                      /* PLS = U3, Link-State-Write-Strobe */
        portsc_schreiben_ohne_wc(l, n);
        for (int t = 0; t < 30; t++) {                     /* bis 30 ms; der Standard nennt 10 ms */
            timer_busy_delay_ms(1);
            if (((portsc_lesen(l) >> 5) & 0xF) == 3) { rc = 0; break; }
        }
        if (rc == 0) { *bus = c->s_d_bus; *dev = c->s_d_device; *fn = c->s_d_function; }
    }
    cc = vorher;
    return rc;
}
