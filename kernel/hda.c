/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "hda.h"
#include "pci.h"
#include "dma.h"
#include "vmm.h"
#include "audio.h"
#include "timer.h"
#include "task.h"
#include "serial.h"
#include "string.h"
#include "framebuffer.h"
#include "widgets.h"

/*
 * Siehe hda.h fuer die Einordnung. Registerlayout nach der Intel
 * "High Definition Audio Specification" — dasselbe Layout, das auch
 * der oft zitierte OSDev-Wiki-Artikel "Intel High Definition Audio"
 * beschreibt (vgl. e1000.c-Kommentar zum selben Muster bei einer
 * anderen Spezifikation).
 */

#define HDA_KLASSE    0x04   /* Multimedia Controller */
#define HDA_SUBKLASSE 0x03   /* HD Audio Device */

/* ── Globale Controller-Register (MMIO, Offsets ab BAR0) ── */
#define REG_GCAP      0x00   /* 16-Bit: Faehigkeiten (ISS/OSS/BSS-Anzahl) */
#define REG_GCTL      0x08   /* 32-Bit: CRST in Bit 0 */
#define REG_STATESTS  0x0E   /* 16-Bit: welche Codec-Adressen antworten */
#define REG_INTCTL    0x18   /* 32-Bit: Interrupt-Freigaben — bleibt 0, wir pollen */
#define REG_CORBLBASE 0x40
#define REG_CORBUBASE 0x44
#define REG_CORBWP    0x48   /* 16-Bit */
#define REG_CORBRP    0x4A   /* 16-Bit, Bit 15 = RESET */
#define REG_CORBCTL   0x4C   /* 8-Bit, Bit 1 = RUN */
#define REG_CORBSIZE  0x4E   /* 8-Bit: Bits 0-1 gewaehlt, Bits 4-7 Faehigkeit */
#define REG_RIRBLBASE 0x50
#define REG_RIRBUBASE 0x54
#define REG_RIRBWP    0x58   /* 16-Bit, Bit 15 = RESET (schreibend) */
#define REG_RINTCNT   0x5A   /* 16-Bit */
#define REG_RIRBCTL   0x5C   /* 8-Bit, Bit 1 = RUN */
#define REG_RIRBSTS   0x5D   /* 8-Bit, Bit 0 = Antwort eingetroffen */
#define REG_RIRBSIZE  0x5E   /* 8-Bit */

#define GCTL_CRST (1u << 0)

#define STREAM_REG_BASIS 0x80   /* fest, unabhaengig von GCAP */
#define STREAM_REG_GROESSE 0x20

/* Stream-Deskriptor-Register (relativ zum jeweiligen 0x20-Block) */
#define SD_CTLSTS 0x00   /* 32-Bit: Bits 0-23 Steuerung, Bits 24-31 Status */
#define SD_LPIB   0x04
#define SD_CBL    0x08
#define SD_LVI    0x0C   /* 16-Bit */
#define SD_FMT    0x12   /* 16-Bit. Dez 2026: war 0x14 (reserviert) - das Format kam nie im Controller an (blieb 48 kHz/8 Bit/Mono = Rauschen auf echter Hardware; QEMU nimmt das Format nur vom Codec, daher nie aufgefallen) */
#define SD_BDPL   0x18
#define SD_BDPU   0x1C

#define SDCTL_RUN  (1u << 1)
#define SDCTL_SRST (1u << 0)

/* ── Codec-Verben (12-Bit-Verb + 8-Bit-Nutzlast, ausser wo anders
 * vermerkt — siehe Intel-HDA-Spezifikation Abschnitt 7.3) ── */
#define VERB_GET_PARAMETER          0xF00
#define VERB_GET_CONNECTION_LIST    0xF02
#define VERB_GET_CONFIG_DEFAULT     0xF1C
#define VERB_SET_CONNECTION_SELECT  0x701
#define VERB_SET_PIN_WIDGET_CONTROL 0x707
#define VERB_SET_EAPD_BTL           0x70C
#define VERB_SET_STREAM_CHANNEL     0x706
#define VERB_SET_POWER_STATE        0x705

#define PARAM_VENDOR_ID          0x00
#define PARAM_SUBORDINATE_NODES  0x04
#define PARAM_FUNCTION_GRP_TYPE  0x05
#define PARAM_AUDIO_WIDGET_CAPS  0x09
#define PARAM_PIN_CAPS           0x0C
#define PARAM_PCM_SIZE_RATE      0x0A   /* Bits 0-11 = unterstuetzte Raten,
                                          * Bits 16-20 = unterstuetzte
                                          * Bittiefen, siehe hda_stream_
                                          * konfigurieren() */

/* Widget-Caps-Bits fuer "hat einen echten steuerbaren Verstaerker" —
 * siehe pfad_anwenden(). */
#define WCAP_IN_AMP_PRAESENT  (1u << 1)
#define WCAP_OUT_AMP_PRAESENT (1u << 2)

#define WIDGET_TYP_AUDIO_OUT 0x0
#define WIDGET_TYP_AUDIO_IN  0x1
#define WIDGET_TYP_MIXER     0x2
#define WIDGET_TYP_SELECTOR  0x3
#define WIDGET_TYP_PIN       0x4

#define HDA_MAX_KNOTEN 64   /* grosszuegig — ein realer Codec hat selten
                             * ueber 30 Knoten insgesamt */
#define HDA_MAX_PFADTIEFE 4 /* siehe hda.h: bewusste Pfadfindungs-Grenze */
#define HDA_MAX_PFAD_LAENGE (HDA_MAX_PFADTIEFE + 2)   /* Pin + bis zu
                                                        * HDA_MAX_PFADTIEFE
                                                        * Zwischenschritte + DAC */

#define HDA_JACK_TICK_INTERVALL_TICKS 100   /* ~1s bei 100 Hz, siehe timer.c */

#define BDL_EINTRAEGE 16     /* Zweierpotenz. 16 x 4 KB = rund 340 ms Vorrat: der Mischer laeuft auf demselben Kern wie die
                              * Oberflaeche und kommt bei grossen Videobildern nicht immer rechtzeitig dran */
#define PUFFER_GROESSE 4096

struct hda_bdl_eintrag {
    uint32_t adresse_lo;
    uint32_t adresse_hi;   /* immer 0 — dma_phys() garantiert < 4 GB (siehe dma.h) */
    uint32_t laenge_bytes;
    uint32_t flags;        /* Bit 0 = IOC, ungenutzt (Polling) */
} __attribute__((packed));

static uint8_t* mmio = 0;
static uint32_t codec_adresse = 0xFFFFFFFF;   /* ungueltig = kein Codec gefunden */
static uint32_t afg_nid = 0xFFFFFFFF;         /* Audio Function Group des gewaehlten Codecs */
static uint32_t dac_nid = 0;
static uint32_t aktiver_pin = 0xFFFFFFFF;     /* aktuell benutzter Ausgangs-Pin, siehe hda_tick() */
static uint32_t ausgangs_stream_offset = 0;   /* MMIO-Offset des benutzten Output-Stream-Deskriptors */
static int gefunden = 0;
static int laeuft = 0;
static int schreib_index = 0;
static uint8_t aktuelle_lautstaerke = 75;

/* ── HDMI/DisplayPort-Fallback (z.B. "NVIDIA High Definition Audio") ──
 * Nur aktiv, wenn KEIN Controller einen Line-Out/Kopfhoerer-Pfad hat
 * (siehe hda_init(), zweiter Durchgang). Bestehender Analog-Pfad bleibt
 * dadurch unveraendert. */
static int hdmi_erlaubt = 0;          /* 0 = Durchgang 1 (nur analog), 1 = Durchgang 2 */
static int hdmi_modus = 0;            /* 1 = gewaehlter Pfad ist ein HDMI/DP-Pin */
static int hdmi_sw_lautstaerke = 0;   /* 1 = im Pfad kein Verstaerker -> Lautstaerke in Software */
static int hdmi_praesent = 0;         /* zuletzt gelesener Presence-Zustand des aktiven Pins */
static uint32_t slot_bytes = 4096;    /* belegte Bytes je Ringpuffer-Slot (= PUFFER_GROESSE ausser HDMI) */
static uint8_t  hdmi_faktor = 1;      /* Hochrechnung niedriger Raten (8k->48k = 6 usw.) */
static uint8_t  hdmi_mono = 0;        /* Eingabe war Mono -> auf beide Kanaele verdoppeln */
#define HDMI_MAX_PINS 8
static uint32_t hdmi_pins[HDMI_MAX_PINS];
static int      hdmi_pin_anzahl = 0;
static uint16_t controller_vendor = 0;

/* Widget-Knotenbereich der Audio Function Group des gewaehlten Codecs —
 * fuer hda_tick(), um beim erneuten Pin-Suchen nicht den ganzen Codec
 * nochmal von vorn abklappern zu muessen. */
static uint32_t g_w_start = 0;
static uint32_t g_w_anzahl = 0;

/* Voller Pfad vom benutzten Pin zum DAC (Pin zuerst, DAC zuletzt) —
 * siehe dac_suchen() und pfad_anwenden(). */
static uint32_t hda_pfad[HDA_MAX_PFAD_LAENGE];
static int hda_pfad_laenge = 0;

static struct hda_bdl_eintrag* bdl = 0;
static uint8_t* ring_puffer = 0;

/* ── CORB/RIRB ── */
static uint32_t* corb = 0;
static uint64_t* rirb = 0;   /* je Eintrag: [0]=Antwort, [1]=Ext (Codec-Adresse+Flags), ungenutzt */
static int ring_tiefe = 0;   /* 2, 16 oder 256 Eintraege, siehe hda_corb_rirb_einrichten() */

static uint32_t reg_r32(uint32_t off) { return *(volatile uint32_t*)(mmio + off); }
static void     reg_w32(uint32_t off, uint32_t v) { *(volatile uint32_t*)(mmio + off) = v; }
static uint16_t reg_r16(uint32_t off) { return *(volatile uint16_t*)(mmio + off); }
static void     reg_w16(uint32_t off, uint16_t v) { *(volatile uint16_t*)(mmio + off) = v; }
static uint8_t  reg_r8(uint32_t off)  { return *(volatile uint8_t*)(mmio + off); }

/* Dez 2026 (Rauschen statt Klang auf AMD 1022:15E3 mit Realtek): Die CPU schreibt die Klangdaten in den Cache; liest der
 * Controller den Arbeitsspeicher OHNE Snoop (Kohaerenz), bekommt er alte Speicherreste = Rauschen. Das Snoop-Bit (PCI 0x42)
 * wird zwar gesetzt, ob der Datenstrom es auf jedem Chip beachtet, ist aber nicht sicher. Darum jede geschriebene Puffer-
 * stelle ausdruecklich in den Speicher zurueckschreiben (clflush) - kostet bei ~176 KB/s nichts und ist mit Snoop harmlos. */
static void dma_zurueckschreiben(const void* p, uint32_t n) {
    uintptr_t a = (uintptr_t)p & ~(uintptr_t)63, e = (uintptr_t)p + n;
    for (; a < e; a += 64) __asm__ volatile("clflush (%0)" :: "r"(a) : "memory");
    __asm__ volatile("mfence" ::: "memory");
}
static void     reg_w8(uint32_t off, uint8_t v)   { *(volatile uint8_t*)(mmio + off) = v; }

static void mmio_bereich_mappen(uint64_t phys_basis, uint64_t groesse) {
    uint64_t start = phys_basis & ~0xFFFULL;
    uint64_t ende  = (phys_basis + groesse + 0xFFF) & ~0xFFFULL;
    for (uint64_t addr = start; addr < ende; addr += 0x1000) {
        vmm_map_page(addr, addr, PTE_PRESENT | PTE_WRITABLE | PTE_NOCACHE | PTE_WRITETHROUGH);
    }
}

/* ── Ein synchrones Kommando ueber CORB schicken, Antwort aus RIRB
 * lesen. Siehe hda.h: bewusst kein Pipelining — fuer einmalige
 * Codec-Erkennung beim Boot voellig ausreichend. */
/* Bit je moeglicher CAD (0-15, siehe 4-Bit-Adressfeld oben) — einmal
 * gesetzt, sobald EIN Verb an diesen Codec in den Timeout gelaufen ist.
 * Ohne das haemmerte hier jeder weitere Verb-Aufruf (Widget-Graph-
 * Enumeration fragt pro NID mehrere Parameter ab) erneut 200000
 * Versuche lang gegen einen bereits als tot bekannten Codec und
 * protokollierte JEDES Mal dieselbe Meldung erneut — auf einer echten
 * Maschine, deren Codec aus welchem Grund auch immer nicht antwortet,
 * dutzendfach denselben Block, der den Bootvorgang spuerbar verzoegert
 * (User-Meldung: "nervig", siehe Chat-Verlauf 27.09.). Design-Regel 5
 * bleibt erfuellt: die ERSTE Meldung unten sagt weiterhin klar, was
 * passiert ist — jede weitere waere nur noch Rauschen derselben
 * bereits bekannten Tatsache. */
static uint32_t codec_tot_maske = 0;
/* Dateiweit statt "static" in codec_verb(): beim Durchprobieren mehrerer
 * Controller (siehe hda_init()) muessen sie je Versuch auf 0 zurueck. */
static uint16_t corb_wp = 0;
static uint16_t rirb_rp_gelesen = 0;

static uint32_t codec_verb_roh(uint32_t cad, uint32_t nid, uint32_t verb_und_nutzlast);
static volatile int codec_verb_belegt = 0;
static void hda_krume(const char* text, uint32_t wert);   /* Diagnose, siehe unten */
static void stream_stoppen_warten(void);
static int stream_stoerungen = 0;        /* aufeinanderfolgende Aussetzer */
static volatile uint32_t* posbuf = 0;       /* DMA-Positionspuffer (DPIB), 2 Woerter je Stream */
static uint32_t posbuf_index = 0;           /* Stream-Nummer des Ausgangsstreams (= ISS) */
static char versuch_text[6][48];
static int versuch_n = 0, hda_gesamt = 0;
static char diag_text[3][48];               /* letzte Stoerungsmeldung fuer die Anzeige (3 Zeilen a max. 46 Zeichen) */
static uint16_t diag_vendor = 0, diag_device = 0;
static volatile int stream_abgebrochen = 0; /* dieser Stream wurde wegen Haenger abgebrochen */
static volatile int audio_gesperrt = 0;  /* 1 = vor Herunterfahren/Neustart gestoppt */

/* codec_verb_roh() ruft in der Warteschleife task_yield() auf — kaeme in
 * dieser Zeit eine ANDERE Task (z.B. der Systemklang, hda_tick, Lautstaerke)
 * ebenfalls in codec_verb(), wuerden sich die CORB/RIRB-Zeiger vermischen.
 * Kooperative Tasks: eine einfache Sperre genuegt. */
static uint32_t codec_verb(uint32_t cad, uint32_t nid, uint32_t verb_und_nutzlast) {
    /* Begrenzt warten: haengt ein Halter fest (Task weg, Abbruch), darf das
     * nie das ganze System einfrieren — dann einfach durchgehen. */
    for (uint32_t n = 0; n < 100000; n++) {
        if (!__sync_lock_test_and_set(&codec_verb_belegt, 1)) break;   /* atomar: auch mit Preemption/SMP sicher */
        task_yield();
    }
    codec_verb_belegt = 1;
    uint32_t r = codec_verb_roh(cad, nid, verb_und_nutzlast);
    codec_verb_belegt = 0;
    return r;
}

static uint32_t codec_verb_roh(uint32_t cad, uint32_t nid, uint32_t verb_und_nutzlast) {
    if (codec_tot_maske & (1u << cad)) {
        return 0xFFFFFFFF;   /* bereits als nicht antwortend bekannt */
    }

    uint32_t kommando = (cad << 28) | (nid << 20) | verb_und_nutzlast;

    corb_wp = (uint16_t)((corb_wp + 1) % ring_tiefe);
    corb[corb_wp] = kommando;
    reg_w16(REG_CORBWP, corb_wp);

    /* Auf die passende RIRB-Antwort warten. Da wir immer nur EIN
     * Kommando gleichzeitig ausstehen haben (kein Pipelining), ist
     * "RIRBWP hat sich um genau 1 weiterbewegt" gleichbedeutend mit
     * "die Antwort auf UNSER Kommando ist da". */
    uint16_t erwartet = (uint16_t)((rirb_rp_gelesen + 1) % ring_tiefe);
    uint32_t versuche = 0;
    while (reg_r16(REG_RIRBWP) != erwartet) {
        task_yield();
        if (++versuche > 200000) {
            serial_debug_print("[hda] Codec antwortet nicht: CORBWP=");
            serial_put_hex(COM1, reg_r16(REG_CORBWP), 4);
            serial_debug_print(" RIRBWP=");
            serial_put_hex(COM1, reg_r16(REG_RIRBWP), 4);
            serial_debug_print(" erwartet=");
            serial_put_hex(COM1, erwartet, 4);
            serial_debug_print(" corb0=");
            serial_put_hex(COM1, corb[corb_wp], 8);
            serial_debug_putc('\n');
            codec_tot_maske |= (1u << cad);
            return 0xFFFFFFFF;
        }
    }
    rirb_rp_gelesen = erwartet;

    /* RIRBSTS quittieren (Write-1-to-Clear) — siehe hda_corb_rirb_
     * einrichten() fuer den vollen Hintergrund: mit RINTCTL eingeschaltet
     * (per Konstruktion noetig, siehe dort) zaehlt QEMUs Emulation
     * Antworten mit und verweigert ab RINTCNT (hier 1) jede weitere
     * Kommando-Verarbeitung, bis dieses Bit quittiert wird — ohne diese
     * Zeile wuerde also GENAU EIN Kommando pro Boot funktionieren und
     * jedes weitere in den Timeout laufen. Reale Hardware braucht das
     * Quittieren nicht zwingend, schadet aber nicht dadurch. */
    reg_w8(REG_RIRBSTS, 0x05);

    return (uint32_t)(rirb[erwartet] & 0xFFFFFFFFu);
}

static uint32_t get_parameter(uint32_t cad, uint32_t nid, uint32_t param) {
    return codec_verb(cad, nid, (VERB_GET_PARAMETER << 8) | param);
}

/* ── Schritt 2 (Plan): Widget-Graph ausgeben, NICHT ueberspringen ── */
static void widget_ausgeben(uint32_t cad, uint32_t nid) {
    uint32_t caps = get_parameter(cad, nid, PARAM_AUDIO_WIDGET_CAPS);
    uint32_t typ = (caps >> 20) & 0xF;
    serial_debug_print("[hda]   NID ");
    serial_put_hex(COM1, nid, 2);
    serial_debug_print(" Typ ");
    serial_put_hex(COM1, typ, 1);
    if (typ == WIDGET_TYP_PIN) {
        uint32_t konfig = codec_verb(cad, nid, VERB_GET_CONFIG_DEFAULT << 8);
        uint32_t geraet = (konfig >> 20) & 0xF;
        uint32_t anschluss = (konfig >> 30) & 0x3;
        serial_debug_print(" Pin Geraet=");
        serial_put_hex(COM1, geraet, 1);
        serial_debug_print(" Anschluss=");
        serial_put_hex(COM1, anschluss, 1);
    }
    serial_debug_putc('\n');
}

/* Erste Verbindung eines Widgets (Kurzform, Byte 0 der Antwort auf
 * GET_CONNECTION_LIST_ENTRY mit Offset 0) — siehe hda.h: bewusst nur
 * "die erste", kein vollstaendiges Aufloesen aller Verbindungen. */
static uint32_t erste_verbindung(uint32_t cad, uint32_t nid) {
    uint32_t antwort = codec_verb(cad, nid, (VERB_GET_CONNECTION_LIST << 8) | 0);
    return antwort & 0xFF;
}

/* Rekursiv rueckwaerts von einem Pin zu einem DAC suchen (Plan:
 * "den ersten gefundenen Pfad ... nehmen"). Gibt 1 bei Erfolg zurueck,
 * schreibt die gefundene DAC-NID nach *dac_out UND den kompletten Pfad
 * (Pin zuerst, DAC zuletzt) nach pfad[] bzw. dessen Laenge nach
 * *pfad_laenge_out — gebraucht
 * von pfad_anwenden(), um Verstaerker/Selector NICHT nur am DAC,
 * sondern entlang des ganzen tatsaechlich benutzten Weges zu bedienen
 * (siehe hda.h, Haertungsrunde 2026-09-26). pfad[] muss mindestens
 * HDA_MAX_PFAD_LAENGE Eintraege gross sein. */
static int dac_suchen(uint32_t cad, uint32_t nid, int tiefe, uint32_t* dac_out,
                       uint32_t* pfad, int* pfad_laenge_out) {
    if (tiefe > HDA_MAX_PFADTIEFE) return 0;
    if (tiefe >= HDA_MAX_PFAD_LAENGE) return 0;
    pfad[tiefe] = nid;

    uint32_t caps = get_parameter(cad, nid, PARAM_AUDIO_WIDGET_CAPS);
    uint32_t typ = (caps >> 20) & 0xF;

    if (typ == WIDGET_TYP_AUDIO_OUT) {
        *dac_out = nid;
        *pfad_laenge_out = tiefe + 1;
        return 1;
    }
    if (typ != WIDGET_TYP_PIN && typ != WIDGET_TYP_MIXER && typ != WIDGET_TYP_SELECTOR) {
        return 0;   /* z.B. Audio-Input — dieser Zweig fuehrt nie zu einem DAC */
    }

    uint32_t naechster = erste_verbindung(cad, nid);
    if (naechster == 0 && nid == 0) return 0;   /* keine Verbindung */
    return dac_suchen(cad, naechster, tiefe + 1, dac_out, pfad, pfad_laenge_out);
}

/* Verstaerker (wo laut Widget-Caps tatsaechlich vorhanden) und
 * Selector-Verbindung entlang des GESAMTEN gefundenen Pfades setzen —
 * nicht nur am DAC wie vor der Haertungsrunde 2026-09-26. Manche
 * Codecs haben den eigentlich steuerbaren Verstaerker am Pin oder an
 * einem Mixer-Widget, nicht am DAC selbst; ein Selector-Widget im Pfad
 * muss ausserdem explizit auf den Verbindungsindex zeigen, den die
 * Pfadsuche benutzt hat (immer Index 0, siehe erste_verbindung()),
 * sonst bleibt er auf seiner Werkseinstellung stehen. */
/* Verstaerker nach seinen ECHTEN Faehigkeiten setzen: Anzahl Stufen (numsteps)
 * und Stummschalt-Faehigkeit stehen in den Amp-Caps (Parameter 0x12 Ausgang,
 * 0x0D Eingang; ohne eigene Caps gelten die der Function Group). Gain-Werte
 * ueber numsteps sind laut Spezifikation undefiniert — manche Codecs schalten
 * dann stumm (z.B. Realtek: Pin-Verstaerker nur 4 Stufen, DAC ~88). */
/* Verstaerkungsmodell (gegen Rauschen): VORHER stand JEDER Verstaerker im Pfad (DAC, Mixer, Pin) auf "Prozent der Stufen" -- bei 100 % also
 * alle gleichzeitig auf Maximum, und ein Pin-/Mixer-Verstaerker hat oft mehrere +dB ueber der 0-dB-Stufe. Das hebt das Grundrauschen des
 * Codecs hoerbar an (Rauschen/Zischen, bei leisen Ausklaengen am deutlichsten) und uebersteuert leicht. Jetzt (wie Linux/ALSA-Voreinstellung):
 *   - genau EIN Verstaerker traegt die Lautstaerke (der dem DAC naechste Ausgangsverstaerker, sonst ein Eingangsverstaerker),
 *   - alle anderen stehen auf ihrer 0-dB-Stufe (Offset aus den Amp-Caps, Bits 0..6), stummgeschaltet nie,
 *   - der Lautstaerkeverstaerker laeuft von 0 dB (100 %) abwaerts: 0,6 dB je Prozent, hoechstens 60 dB Daempfung; 0 % = Stumm.
 * Stufenbreite steht in den Amp-Caps (Bits 16..22, in 0,25-dB-Einheiten minus 1). Ohne brauchbare Caps wie bisher Prozent der Stufen. */
/* Letzte gesetzte Verstaerker (Diagnose in Systemsteuerung > Toene > Details): NID, Ausgang?, Traeger?, 0-dB-Stufe, Stufenzahl, gesetzte Stufe */
static struct { uint8_t nid, aus, traeger, offset, stufen, gain; } amp_diag[8];
static int amp_diag_n = 0;
static int cap_verbindungen(uint32_t cad, uint32_t nid, uint32_t* liste, int max);   /* weiter unten */
/* index: Verbindungsindex des Eingangsverstaerkers (Mixer/Selector haben je Eingang einen eigenen); stumm: diesen Eingang abschalten */
static void amp_setzen(uint32_t cad, uint32_t nid, uint32_t wcaps, int ausgang, uint8_t prozent, int traeger, int index, int stumm) {
    uint32_t param = ausgang ? 0x12 : 0x0D;
    uint32_t ac = (wcaps & (1u << 3)) ? get_parameter(cad, nid, param)
                                      : get_parameter(cad, afg_nid, param);
    uint16_t gain, mute;
    if (ac == 0 || ac == 0xFFFFFFFF) {
        gain = (uint16_t)((uint32_t)prozent * 127u / 100u);   /* Caps unbrauchbar: wie bisher */
        mute = (prozent == 0) ? 1 : 0;
    } else {
        uint32_t stufen = (ac >> 8) & 0x7F;
        uint32_t offset = ac & 0x7F;                    /* Stufe fuer 0 dB */
        if (offset > stufen) offset = stufen;
        uint32_t breite = ((ac >> 16) & 0x7F) + 1;      /* Stufenbreite in 0,25 dB */
        if (!traeger) {
            gain = (uint16_t)offset;
            mute = 0;
        } else {
            uint32_t daempfung_q = (uint32_t)(100u - prozent) * 6u * 4u / 10u;   /* 0,6 dB/% in 0,25-dB-Einheiten: (100-p)*0,6*4 */
            uint32_t runter = daempfung_q / breite;
            gain = (uint16_t)(runter >= offset ? 0u : offset - runter);
            mute = (((ac >> 31) & 1u) && prozent == 0) ? 1 : 0;
            if (!((ac >> 31) & 1u) && prozent == 0) gain = 0;   /* keine Stummschaltung moeglich: leisester Wert */
        }
    }
    if (stumm) {                                        /* ungenutzter Eingang: stumm, sonst so leise wie moeglich */
        if (ac != 0 && ac != 0xFFFFFFFF && !((ac >> 31) & 1u)) { mute = 0; gain = 0; }
        else { mute = 1; if (ac != 0 && ac != 0xFFFFFFFF) gain = (uint16_t)(ac & 0x7F); }
    }
    uint16_t nutzlast = (uint16_t)((ausgang ? 0x8000 : 0x4000) | (1u << 13) | (1u << 12) | ((ausgang ? 0u : (uint32_t)(index & 0xF)) << 8) | (mute << 7) | gain);
    codec_verb(cad, nid, (0x3u << 16) | nutzlast);
    if (amp_diag_n < 8) {
        amp_diag[amp_diag_n].nid = (uint8_t)nid; amp_diag[amp_diag_n].aus = (uint8_t)ausgang; amp_diag[amp_diag_n].traeger = (uint8_t)traeger;
        amp_diag[amp_diag_n].offset = (ac && ac != 0xFFFFFFFF) ? (uint8_t)(ac & 0x7F) : 0xFF;
        amp_diag[amp_diag_n].stufen = (ac && ac != 0xFFFFFFFF) ? (uint8_t)((ac >> 8) & 0x7F) : 0xFF;
        amp_diag[amp_diag_n].gain = (uint8_t)gain; amp_diag_n++;
    }
}

static void pfad_anwenden(uint32_t cad, const uint32_t* pfad, int pfad_laenge, uint8_t prozent) {
    amp_diag_n = 0;
    /* Lautstaerke-Traeger bestimmen: vom DAC (letztes Pfadelement) Richtung Pin der erste Ausgangsverstaerker, sonst der erste Eingangsverstaerker. */
    int traeger_idx = -1, traeger_aus = 1;
    for (int i = pfad_laenge - 1; i >= 0 && traeger_idx < 0; i--) {
        uint32_t c = get_parameter(cad, pfad[i], PARAM_AUDIO_WIDGET_CAPS);
        if (c & WCAP_OUT_AMP_PRAESENT) { traeger_idx = i; traeger_aus = 1; }
    }
    for (int i = pfad_laenge - 1; i >= 0 && traeger_idx < 0; i--) {
        uint32_t c = get_parameter(cad, pfad[i], PARAM_AUDIO_WIDGET_CAPS);
        if (c & WCAP_IN_AMP_PRAESENT) { traeger_idx = i; traeger_aus = 0; }
    }

    for (int i = 0; i < pfad_laenge; i++) {
        uint32_t nid = pfad[i];
        uint32_t caps = get_parameter(cad, nid, PARAM_AUDIO_WIDGET_CAPS);
        uint32_t typ = (caps >> 20) & 0xF;

        /* Auch der PIN braucht die explizite Verbindungswahl: Realtek-Pins
         * haben oft mehrere DACs in der Liste und stehen werkseitig auf
         * einem anderen als Index 0 — dann lief der Stream, aber in den
         * falschen DAC (stumm). */
        if (typ == WIDGET_TYP_SELECTOR || typ == WIDGET_TYP_PIN) {
            codec_verb(cad, nid, (VERB_SET_CONNECTION_SELECT << 8) | 0);
        }

        if (caps & WCAP_OUT_AMP_PRAESENT) amp_setzen(cad, nid, caps, 1, prozent, i == traeger_idx && traeger_aus, 0, 0);
        if (caps & WCAP_IN_AMP_PRAESENT) {
            /* Mixer/Selector mit mehreren Eingaengen (Mikrofon, Line-In, CD ...): nur der Eingang, aus dem der Pfad kommt, bleibt offen,
             * alle anderen werden stummgeschaltet. Vorher stand nur Eingang 0 im Pfad-Zustand, die uebrigen blieben auf der Werkseinstellung
             * (oft offen) und speisten ihr Rauschen in den Ausgang. Findet sich die Pfadquelle nicht in der Liste: wie bisher nur Eingang 0. */
            uint32_t liste[16]; int n = (i + 1 < pfad_laenge) ? cap_verbindungen(cad, nid, liste, 16) : 0;
            int quelle = -1;
            for (int j = 0; j < n; j++) if (liste[j] == pfad[i + 1]) { quelle = j; break; }
            if (n > 1 && quelle >= 0) {
                for (int j = 0; j < n; j++)
                    amp_setzen(cad, nid, caps, 0, prozent, i == traeger_idx && !traeger_aus && j == quelle, j, j != quelle);
            } else {
                amp_setzen(cad, nid, caps, 0, prozent, i == traeger_idx && !traeger_aus, 0, 0);
            }
        }
    }
}

/* ═══════════════ HDMI/DisplayPort-Fallback ═══════════════
 *
 * GPU-Audio-Controller (NVIDIA/AMD/Intel-Grafik) haben nur HDMI-/DP-
 * Pins, keinen Line-Out. Der Ton geht per Audio-Infoframe ueber das
 * Videokabel an den Monitor/Fernseher. Verben und Reihenfolge nach
 * Linux sound/.../hdmi.c (hdmi_setup_audio_infoframe, hdmi_pin_
 * setup_infoframe, hdmi_set_channel_count). NIE gegen echte HDMI-
 * Hardware getestet — QEMU hat keinen HDMI-Codec. */
#define VERB_GET_PIN_SENSE        0xF09   /* Bit 31 = Presence, Bit 30 = ELD gueltig */
#define VERB_SET_DIGI_CONVERT_1   0x70D   /* Bit 0 = DigEn */
#define VERB_SET_CVT_CHAN_COUNT   0x72D
#define VERB_SET_HDMI_DIP_INDEX   0x730   /* (Paket << 5) | Byte-Index */
#define VERB_SET_HDMI_DIP_DATA    0x731
#define VERB_SET_HDMI_DIP_XMIT    0x732   /* 0x00 = aus, 0xC0 = best effort (jedes Frame) */

static void io_wait_ersatz(void);
static uint16_t letztes_format = 0;

static void hdmi_infoframe_senden(uint32_t cad, uint32_t pin) {
    /* HDMI-Audio-Infoframe (Typ 0x84, Version 1, Laenge 10): Stereo
     * (CC=1 -> 2 Kanaele), Abtastrate/-tiefe "aus dem Stream", Lautspre-
     * cherbelegung 0 (FL/FR). Summe aller Bytes inkl. Pruefsumme = 0. */
    uint8_t b[14] = { 0x84, 0x01, 0x0A, 0x00, 0x01, 0, 0, 0x00, 0, 0, 0, 0, 0, 0 };
    uint8_t summe = 0;
    for (int i = 0; i < 14; i++) summe = (uint8_t)(summe + b[i]);
    b[3] = (uint8_t)(0x100 - summe);

    codec_verb(cad, pin, (VERB_SET_HDMI_DIP_XMIT << 8) | 0x00);       /* Uebertragung aus */
    codec_verb(cad, pin, (VERB_SET_HDMI_DIP_INDEX << 8) | 0x00);      /* Paket 0, Byte 0 */
    for (int i = 0; i < 14; i++) {
        codec_verb(cad, pin, (VERB_SET_HDMI_DIP_DATA << 8) | b[i]);
    }
    codec_verb(cad, pin, (VERB_SET_HDMI_DIP_XMIT << 8) | 0xC0);       /* an, best effort */
}

/* Pin, Konverter und Infoframe fuer den gerade gewaehlten HDMI/DP-Pfad
 * einschalten (hda_pfad[0] = Pin, letzter = Konverter). */
static void hdmi_pfad_aktivieren(void) {
    uint32_t cad = codec_adresse;
    int hat_verstaerker = 0;
    for (int i = 0; i < hda_pfad_laenge; i++) {
        codec_verb(cad, hda_pfad[i], (VERB_SET_POWER_STATE << 8) | 0);   /* D0 */
        uint32_t caps = get_parameter(cad, hda_pfad[i], PARAM_AUDIO_WIDGET_CAPS);
        if (caps & (WCAP_OUT_AMP_PRAESENT | WCAP_IN_AMP_PRAESENT)) hat_verstaerker = 1;
    }
    hdmi_sw_lautstaerke = !hat_verstaerker;   /* HDMI-Codecs haben meist keinen: dann Software-Lautstaerke */

    codec_verb(cad, aktiver_pin, (VERB_SET_CONNECTION_SELECT << 8) | 0);
    codec_verb(cad, aktiver_pin, (VERB_SET_PIN_WIDGET_CONTROL << 8) | 0x40);   /* nur Output-Enable, native */
    codec_verb(cad, dac_nid, (VERB_SET_STREAM_CHANNEL << 8) | 0x10);
    codec_verb(cad, dac_nid, (VERB_SET_DIGI_CONVERT_1 << 8) | 0x01);           /* DigEn */
    codec_verb(cad, dac_nid, (VERB_SET_CVT_CHAN_COUNT << 8) | 0x01);           /* 2 Kanaele */
    hdmi_infoframe_senden(cad, aktiver_pin);
}

/* Stream-Deskriptor fuer HDMI neu aufsetzen: Reset, Slotgroesse (so, dass
 * die auf 48/44,1 kHz hochgerechnete Datenmenge GENAU einen Slot fuellt),
 * BDL-Laengen, Format. Stream muss dafuer stehen. */

/* Stream laut HDA-Spezifikation anhalten: RUN loeschen und WARTEN, bis das
 * Bit tatsaechlich 0 liest (DMA steht), bevor jemand BDL/Format neu
 * programmiert oder den Stream zuruecksetzt. Vorher wurde sofort
 * weiterprogrammiert — auf echter Hardware kann das beim naechsten Klang
 * abstuerzen. Begrenzt, nie endlos. */
static void stream_stoppen_warten(void) {
    uint32_t o = ausgangs_stream_offset;
    reg_w32(o + SD_CTLSTS, reg_r32(o + SD_CTLSTS) & ~(uint32_t)SDCTL_RUN);
    for (uint32_t i = 0; i < 200000; i++) {
        if ((reg_r32(o + SD_CTLSTS) & SDCTL_RUN) == 0) return;
        io_wait_ersatz();
    }
    serial_debug_print("[hda] Stream stoppt nicht (RUN bleibt gesetzt).\n");
}

/* Stream-Reset mit ausreichend langen Wartezeiten (Spezifikation: SRST muss
 * als 1 gelesen werden, bevor es wieder geloescht wird, und danach als 0). */
static void stream_reset_warten(void) {
    uint32_t o = ausgangs_stream_offset;
    reg_w32(o + SD_CTLSTS, reg_r32(o + SD_CTLSTS) | SDCTL_SRST);
    for (uint32_t i = 0; i < 200000; i++) { if (reg_r32(o + SD_CTLSTS) & SDCTL_SRST) break; io_wait_ersatz(); }
    reg_w32(o + SD_CTLSTS, reg_r32(o + SD_CTLSTS) & ~(uint32_t)SDCTL_SRST);
    for (uint32_t i = 0; i < 200000; i++) { if ((reg_r32(o + SD_CTLSTS) & SDCTL_SRST) == 0) break; io_wait_ersatz(); }
}

static void hdmi_stream_neu(uint16_t format) {
    uint32_t o = ausgangs_stream_offset;
    hda_krume("sneu reset ctl", reg_r32(o + SD_CTLSTS));
    stream_stoppen_warten();
    stream_reset_warten();

    /* Ausgabe-Frames je Slot = (1024 / Faktor) * Faktor, je 4 Byte */
    uint32_t f = hdmi_faktor ? hdmi_faktor : 1;
    slot_bytes = ((PUFFER_GROESSE / 4) / f) * f * 4;
    for (int i = 0; i < BDL_EINTRAEGE; i++) bdl[i].laenge_bytes = slot_bytes;

    hda_krume("sneu bdl slot", slot_bytes);
    reg_w32(o + SD_BDPL, (uint32_t)dma_phys(bdl));
    reg_w32(o + SD_BDPU, 0);
    reg_w32(o + SD_CBL, BDL_EINTRAEGE * slot_bytes);
    reg_w16(o + SD_LVI, (uint16_t)(BDL_EINTRAEGE - 1));
    reg_w16(o + SD_FMT, format);
    reg_w32(o + SD_CTLSTS, (reg_r32(o + SD_CTLSTS) & ~(0xFu << 20)) | (1u << 20));
}

/* Alle HDMI/DP-Pins dieses Codecs durchsehen; einer mit erkanntem
 * Monitor (Presence) hat Vorrang. Setzt bei Erfolg die globalen Zustaende
 * (sonst keine). */
static int hdmi_codec_versuchen(uint32_t cad, uint32_t afg, uint32_t w_start, uint32_t w_anzahl) {
    uint32_t kandidaten[HDMI_MAX_PINS];
    int n = 0;
    uint32_t gewaehlt = 0xFFFFFFFF, g_dac = 0;
    uint32_t g_pfad[HDA_MAX_PFAD_LAENGE];
    int g_laenge = 0, g_praesent = 0;

    for (uint32_t i = 0; i < w_anzahl; i++) {
        uint32_t nid = w_start + i;
        uint32_t caps = get_parameter(cad, nid, PARAM_AUDIO_WIDGET_CAPS);
        if (((caps >> 20) & 0xF) != WIDGET_TYP_PIN) continue;
        uint32_t pin_caps = get_parameter(cad, nid, PARAM_PIN_CAPS);
        if (!(pin_caps & (1u << 4))) continue;                          /* nicht ausgabefaehig */
        if (!(pin_caps & ((1u << 7) | (1u << 24)))) continue;           /* weder HDMI noch DisplayPort */
        uint32_t konfig = codec_verb(cad, nid, VERB_GET_CONFIG_DEFAULT << 8);
        if (((konfig >> 30) & 0x3) == 1) continue;                      /* "None" — wie Linux ueberspringen */

        uint32_t sense = codec_verb(cad, nid, VERB_GET_PIN_SENSE << 8);
        int praesent = (int)((sense >> 31) & 1);
        serial_debug_print("[hda] HDMI/DP-Pin NID ");
        serial_put_hex(COM1, nid, 2);
        serial_debug_print(praesent ? " Monitor erkannt" : " kein Monitor gemeldet");
        serial_debug_print((sense >> 30) & 1 ? " (ELD gueltig)\n" : "\n");
        if (n < HDMI_MAX_PINS) kandidaten[n++] = nid;

        uint32_t dac = 0;
        uint32_t pfad[HDA_MAX_PFAD_LAENGE];
        int pl = 0;
        if (!dac_suchen(cad, nid, 0, &dac, pfad, &pl)) continue;
        if (gewaehlt == 0xFFFFFFFF || (praesent && !g_praesent)) {
            gewaehlt = nid; g_dac = dac; g_laenge = pl; g_praesent = praesent;
            for (int k = 0; k < pl; k++) g_pfad[k] = pfad[k];
        }
    }
    if (gewaehlt == 0xFFFFFFFF) {
        serial_debug_print("[hda] Codec ");
        serial_put_hex(COM1, cad, 1);
        serial_debug_print(": auch kein HDMI/DP-Pin mit Pfad zu einem Konverter.\n");
        return 0;
    }

    codec_adresse = cad;
    afg_nid = afg;
    g_w_start = w_start;
    g_w_anzahl = w_anzahl;
    aktiver_pin = gewaehlt;
    dac_nid = g_dac;
    hda_pfad_laenge = g_laenge;
    for (int k = 0; k < g_laenge; k++) hda_pfad[k] = g_pfad[k];
    hdmi_modus = 1;
    hdmi_praesent = g_praesent;
    hdmi_pin_anzahl = n;
    for (int k = 0; k < n; k++) hdmi_pins[k] = kandidaten[k];
    return 1;
}

/* Abtastraten-Tabelle: Basis (0=48kHz,1=44.1kHz laut Spezifikation),
 * Vervielfacher-Feld (000=x1..011=x4) und Teiler-Feld (000=/1..111=/8)
 * fuer die HDA-Stream-Format-Kodierung, plus das zugehoerige Bit in
 * PARAM_PCM_SIZE_RATE, gegen das der Codec tatsaechlich geprueft wird
 * (siehe unten). Deckt die in der Praxis vorkommenden Raten ab, ohne
 * jede theoretisch moegliche Vervielfacher/Teiler-Kombination
 * durchzuprobieren — soweit der Codec sie meldet, wie besprochen. */
struct hda_rate_eintrag { uint32_t hz; uint16_t basis; uint16_t mult; uint16_t div; uint32_t capbit; };
static const struct hda_rate_eintrag hda_raten[] = {
    {  8000, 0, 0, 5, (1u << 0)  },   /* 48000 / 6 */
    { 11025, 1, 0, 3, (1u << 1)  },   /* 44100 / 4 */
    { 16000, 0, 0, 2, (1u << 2)  },   /* 48000 / 3 */
    { 22050, 1, 0, 1, (1u << 3)  },   /* 44100 / 2 */
    { 32000, 0, 1, 2, (1u << 4)  },   /* 48000 * 2 / 3 */
    { 44100, 1, 0, 0, (1u << 5)  },
    { 48000, 0, 0, 0, (1u << 6)  },
    { 88200, 1, 1, 0, (1u << 7)  },   /* 44100 * 2 */
    { 96000, 0, 1, 0, (1u << 8)  },   /* 48000 * 2 */
    {176400, 1, 3, 0, (1u << 9)  },   /* 44100 * 4 */
    {192000, 0, 3, 0, (1u << 10) },   /* 48000 * 4 */
};

struct hda_bits_eintrag { uint8_t bits; uint16_t feld; uint32_t capbit; };
static const struct hda_bits_eintrag hda_bittiefen[] = {
    {  8, 0, (1u << 16) },
    { 16, 1, (1u << 17) },
    { 20, 2, (1u << 18) },
    { 24, 3, (1u << 19) },
    { 32, 4, (1u << 20) },
};

static int32_t interp_l = 0, interp_r = 0;   /* letzter Eingabewert fuer die Interpolation */
static int konf_fehler = 0;   /* 0 ok, 1 Rate unbekannt, 2 Rate vom Codec nicht unterstuetzt, 3 Bittiefe */
static uint32_t konf_pcm = 0;
static int konv_aktiv = 0;   /* analog: Software-Umrechnung (Rate hoch / Mono->Stereo) aktiv */
static uint32_t hw_rate = 48000;   /* Abtastrate, mit der die Hardware laeuft (fuer die Unterlauf-Erkennung) */
static int hda_stream_konfigurieren(uint32_t sample_rate, uint8_t channels, uint8_t bits) {
    if (channels != 1 && channels != 2) return -1;
    if (bits == 0) bits = 16;   /* Vorgabe wie bisher, falls Aufrufer nichts angibt */
    hda_krume("cfg start rate", sample_rate);
    if (audio_gesperrt) return -1;
    if (stream_stoerungen >= 2) return -1;   /* Stream laeuft auf dieser Hardware nicht: nicht weiter versuchen */

    if (hdmi_modus) {
        /* HDMI/DP kennt nur Stereo und Raten ab 32 kHz: niedrige Raten
         * werden ganzzahlig hochgerechnet (jeder Wert wiederholt), Mono
         * wird auf beide Kanaele verdoppelt (siehe hda_schreiben_hdmi()). */
        if (bits != 16) return -1;
        uint8_t f = 1;
        switch (sample_rate) {
            case 8000:  f = 6; break;   /* -> 48000 */
            case 11025: f = 4; break;   /* -> 44100 */
            case 16000: f = 3; break;   /* -> 48000 */
            case 22050: f = 2; break;   /* -> 44100 */
            default: break;
        }
        hdmi_faktor = f;
        hdmi_mono = (channels == 1);
        sample_rate *= f;
        channels = 2;
    }

    if (!hdmi_modus && bits == 16) {
        /* Analog: echte Codecs (z.B. Realtek ALC897) melden oft nur 44,1/48/96/
         * 192 kHz. Niedrige Raten (22,05 kHz der Systemklaenge!) werden wie bei
         * HDMI ganzzahlig hochgerechnet, Mono auf beide Kanaele verdoppelt —
         * QEMU akzeptiert jede Rate, daher fiel das dort nie auf. */
        uint32_t u = get_parameter(codec_adresse, dac_nid, PARAM_PCM_SIZE_RATE);
        if (u == 0 || u == 0xFFFFFFFF) u = get_parameter(codec_adresse, afg_nid, PARAM_PCM_SIZE_RATE);
        static const uint8_t faktoren[] = { 1, 2, 3, 4, 6, 8, 12 };
        uint8_t gewaehlt = 0;
        if (u != 0 && u != 0xFFFFFFFF) {
            for (unsigned fi = 0; fi < sizeof(faktoren) && !gewaehlt; fi++) {
                uint32_t hz = sample_rate * faktoren[fi];
                for (unsigned i = 0; i < sizeof(hda_raten) / sizeof(hda_raten[0]); i++) {
                    if (hda_raten[i].hz == hz && (u & hda_raten[i].capbit)) { gewaehlt = faktoren[fi]; break; }
                }
            }
        }
        if (gewaehlt) {
            hdmi_faktor = gewaehlt;
            hdmi_mono = (channels == 1);
            konv_aktiv = 1;
            sample_rate *= gewaehlt;
            channels = 2;
        } else {
            konv_aktiv = 0;
        }
    } else {
        konv_aktiv = 0;
    }

    int rate_idx = -1;
    hw_rate = sample_rate ? sample_rate : 48000u;
    for (unsigned i = 0; i < sizeof(hda_raten) / sizeof(hda_raten[0]); i++) {
        if (hda_raten[i].hz == sample_rate) { rate_idx = (int)i; break; }
    }
    if (rate_idx < 0) { konf_fehler = 1; return -1; }

    int bits_idx = -1;
    for (unsigned i = 0; i < sizeof(hda_bittiefen) / sizeof(hda_bittiefen[0]); i++) {
        if (hda_bittiefen[i].bits == bits) { bits_idx = (int)i; break; }
    }
    if (bits_idx < 0) return -1;

    /* Gegen die vom Codec tatsaechlich gemeldeten Faehigkeiten pruefen
     * (Parameter 0x0A, zuerst am DAC-Knoten selbst versucht — der
     * Konverter kann die AFG-Vorgabe ueberschreiben, siehe Widget-Caps-
     * Bit "Format Override" — sonst an der Audio Function Group). Meldet
     * keiner der beiden etwas Brauchbares (0 oder alle Bits, typisch
     * fuer eine unvollstaendige Emulation), wird bewusst optimistisch
     * weitergemacht statt hart abzulehnen — siehe hda.h. */
    konf_fehler = 0;
    uint32_t unterstuetzt = get_parameter(codec_adresse, dac_nid, PARAM_PCM_SIZE_RATE);
    if (unterstuetzt == 0 || unterstuetzt == 0xFFFFFFFF) {
        unterstuetzt = get_parameter(codec_adresse, afg_nid, PARAM_PCM_SIZE_RATE);
    }
    konf_pcm = unterstuetzt;
    if (unterstuetzt != 0 && unterstuetzt != 0xFFFFFFFF) {
        if (!(unterstuetzt & hda_raten[rate_idx].capbit)) { konf_fehler = 2; return -1; }
        if (!(unterstuetzt & hda_bittiefen[bits_idx].capbit)) { konf_fehler = 3; return -1; }
    }

    uint16_t format = (uint16_t)((hda_raten[rate_idx].basis << 14) |
                                  (hda_raten[rate_idx].mult << 11) |
                                  (hda_raten[rate_idx].div << 8) |
                                  (hda_bittiefen[bits_idx].feld << 4) |
                                  (channels - 1));

    hda_krume("cfg fmt", format);
    reg_w16(ausgangs_stream_offset + SD_FMT, format);
    codec_verb(codec_adresse, dac_nid, (0x2 << 16) | format);   /* SET_CONVERTER_FORMAT (4-Bit-Verb) */
    hda_krume("cfg verb ok", 0);
    letztes_format = format;
    if (hdmi_modus) hdmi_stream_neu(format);
    hda_krume("cfg fertig", 0);

    interp_l = 0; interp_r = 0;
    schreib_index = 0;
    laeuft = 0;
    stream_abgebrochen = 0;
    return 0;
}

static uint32_t belegte_scheiben(void) {
    /* LPIB (Link Position in Buffer) statt eines CIV-Registers wie bei
     * AC'97 — HDA kennt kein direktes "aktueller BDL-Index"-Register,
     * nur die Byte-Position innerhalb des gesamten Ringpuffers. Durch
     * PUFFER_GROESSE teilen ergibt den aequivalenten Index. */
    uint32_t lpib = reg_r32(ausgangs_stream_offset + SD_LPIB);
    uint32_t aktueller_index = (lpib / slot_bytes) % BDL_EINTRAEGE;
    return ((uint32_t)schreib_index - aktueller_index) & (BDL_EINTRAEGE - 1);
}



static void diag_hex(char* z, uint32_t* i, uint32_t v, int stellen) {
    for (int k = stellen - 1; k >= 0; k--) z[(*i)++] = "0123456789ABCDEF"[(v >> (4 * k)) & 0xF];
}
static void diag_wort(char* z, uint32_t* i, const char* t) { while (*t && *i < 46) z[(*i)++] = *t++; }

static void diag_fuellen(uint32_t lpib, uint32_t pos) {
    uint32_t o = ausgangs_stream_offset;
    uint32_t ctl = reg_r32(o + SD_CTLSTS);
    uint32_t i = 0; char* z = diag_text[0];
    diag_wort(z, &i, "HDA haengt LPIB="); diag_hex(z, &i, lpib, 8);
    diag_wort(z, &i, " POS="); diag_hex(z, &i, pos, 8);
    z[i] = 0;
    i = 0; z = diag_text[1];
    diag_wort(z, &i, "CTL="); diag_hex(z, &i, ctl, 8);
    diag_wort(z, &i, " GCTL="); diag_hex(z, &i, reg_r32(0x08), 8);
    z[i] = 0;
    i = 0; z = diag_text[2];
    diag_wort(z, &i, "FIFO="); diag_hex(z, &i, reg_r16(o + 0x10), 4);
    diag_wort(z, &i, " ID="); diag_hex(z, &i, diag_vendor, 4); diag_wort(z, &i, ":"); diag_hex(z, &i, diag_device, 4);
    diag_wort(z, &i, hdmi_modus ? " HDMI" : " ANA");
    z[i] = 0;
}

const char* hda_diagnose_zeile(int n) {
    if (n < 0 || n > 2) return "";
    return diag_text[n];
}

/* Immer sichtbare Kurzinfo zum gewaehlten Weg (Controller/Codec/Pin/DAC) —
 * fuer die Fehlersuche auf echter Hardware, ohne dass erst etwas haengen muss. */
/* Versuchsprotokoll von hda_init(): Zeile 0 = Anzahl gefundener HDA-Controller,
 * Zeile 1..5 = je ein Versuch ("VVVV:DDDD P1 F<Fehler> ST=<Codecs> C=<Codec-ID>"). */
const char* hda_versuch_zeile(int n) {
    static char t0[48];
    if (n == 0) { uint32_t i = 0; diag_wort(t0, &i, "Controller gefunden: "); diag_hex(t0, &i, (uint32_t)hda_gesamt, 1); t0[i] = 0; return t0; }
    if (n >= 1 && n <= 5 && n - 1 < versuch_n) return versuch_text[n - 1];
    return "";
}

static struct pci_device* hda_erfolg_dev;   /* Vorwaerts (Definition weiter unten) */
const char* hda_info_zeile(int n) {
    static char t[4][48];
    if (n < 0 || n > 3) return "";
    char* z = t[n]; uint32_t i = 0;
    if (!gefunden) { diag_wort(z, &i, "HDA: kein Controller aktiv"); z[i] = 0; return z; }
    if (n == 3) {   /* Verstaerker im Pfad: NID:Stufe/0dB-Stufe/Stufenzahl, '*' = Lautstaerketraeger */
        diag_wort(z, &i, "Amp ");
        for (int k = 0; k < amp_diag_n && i < 33; k++) {
            if (amp_diag[k].stufen == 0 && !amp_diag[k].traeger) continue;   /* nur Stummschalter: nicht anzeigen (Platz) */
            diag_hex(z, &i, amp_diag[k].nid, 2); z[i++] = amp_diag[k].aus ? 'o' : 'i'; if (amp_diag[k].traeger) z[i++] = '*';
            z[i++] = ':'; diag_hex(z, &i, amp_diag[k].gain, 2); z[i++] = '/'; diag_hex(z, &i, amp_diag[k].offset, 2); z[i++] = '/'; diag_hex(z, &i, amp_diag[k].stufen, 2); z[i++] = ' ';
        }
    } else if (n == 0) {
        diag_wort(z, &i, hdmi_modus ? "HDMI " : "ANALOG ");
        diag_hex(z, &i, diag_vendor, 4); diag_wort(z, &i, ":"); diag_hex(z, &i, diag_device, 4);
        diag_wort(z, &i, " Codec "); diag_hex(z, &i, codec_adresse, 1);
        if (!hdmi_modus) {   /* Dez 2026: Format im Controller / im Wandler (muessen gleich sein) */
            diag_wort(z, &i, " Fmt "); diag_hex(z, &i, reg_r16(ausgangs_stream_offset + SD_FMT), 4);
            z[i++] = '/'; diag_hex(z, &i, codec_verb(codec_adresse, dac_nid, 0xA0000u) & 0xFFFF, 4);
        }
    } else if (n == 1) {
        diag_wort(z, &i, "Pin "); diag_hex(z, &i, aktiver_pin, 2);
        diag_wort(z, &i, " DAC "); diag_hex(z, &i, dac_nid, 2);
        diag_wort(z, &i, " Pfad "); diag_hex(z, &i, (uint32_t)hda_pfad_laenge, 1);
        diag_wort(z, &i, " Vol "); diag_hex(z, &i, aktuelle_lautstaerke, 2);
        diag_wort(z, &i, " F"); diag_hex(z, &i, (uint32_t)konf_fehler, 1);
        diag_wort(z, &i, "x"); diag_hex(z, &i, hdmi_faktor, 1);
        if (hda_erfolg_dev) { diag_wort(z, &i, " P42 "); diag_hex(z, &i, pci_read8(hda_erfolg_dev->bus, hda_erfolg_dev->device, hda_erfolg_dev->function, 0x42), 2); }
    } else {
        uint32_t k = codec_verb(codec_adresse, aktiver_pin, VERB_GET_CONFIG_DEFAULT << 8);
        uint32_t pc = codec_verb(codec_adresse, aktiver_pin, 0xF07u << 8);   /* Pin-Widget-Control */
        uint32_t sel = codec_verb(codec_adresse, aktiver_pin, 0xF01u << 8);  /* Connection Select */
        diag_wort(z, &i, "Cfg "); diag_hex(z, &i, k, 8);
        diag_wort(z, &i, " Ctl "); diag_hex(z, &i, pc & 0xFF, 2);
        diag_wort(z, &i, " Sel "); diag_hex(z, &i, sel & 0xFF, 2);
        diag_wort(z, &i, " ID "); diag_hex(z, &i, get_parameter(codec_adresse, 0, PARAM_VENDOR_ID) & 0xFFFF, 4);
        diag_wort(z, &i, " SC "); diag_hex(z, &i, codec_verb(codec_adresse, dac_nid, 0xF0600u) & 0xFF, 2);
    }
    z[i] = 0;
    return z;
}


/* DIAGNOSE-BROTKRUMEN (Audio-Absturz auf echter Hardware): schreibt den
 * jeweils letzten Schritt als gelbe Zeile oben links direkt auf den
 * Bildschirm und praesentiert sofort. Bleibt stehen, wenn danach alles
 * einfriert — so laesst sich ohne serielle Schnittstelle sehen, WO. */
#define HDA_KRUMEN 0   /* 1 = gelbe Diagnosezeile oben links (siehe HDMI_AUDIO_STATUS.md) */
static uint32_t krume_zaehler = 0;
static void hda_krume(const char* text, uint32_t wert) {
#if HDA_KRUMEN
    char z[64]; uint32_t i = 0;
    z[i++] = 'H'; z[i++] = 'D'; z[i++] = 'A'; z[i++] = ' ';
    diag_hex(z, &i, ++krume_zaehler, 4); z[i++] = ' ';
    while (*text && i < 50) z[i++] = *text++;
    z[i++] = ' '; diag_hex(z, &i, wert, 8); z[i] = 0;
    fb_fill_rect(0, 0, 440, 16, 0x00FFFF00);
    wg_text(4, 0, z, 0);
    fb_present_rect(0, 16);
    serial_debug_print(z); serial_debug_putc('\n');
#else
    (void)text; (void)wert;
#endif
}

static void hda_stream_anhalten(void) {
    stream_stoppen_warten();
    laeuft = 0;
}

/* Stream haengt? Merkt sich, wie oft hintereinander LPIB nicht weiterlief.
 * Auf manchen echten Controllern (HDMI/DP-Codecs, GPU-Audio) laeuft der
 * Stream nicht an oder LPIB bleibt stehen — dann duerfen die Warteschleifen
 * unten NIE endlos drehen (Systemeinfrierer beim Klang/Herunterfahren). */
#define HDA_STALL_TICKS 100              /* ~1 s ohne LPIB-Bewegung = haengt (100 Hz) */

/* Unterlauf erkennen. LPIB allein kann nicht unterscheiden, ob der Ring fast voll ist oder die Hardware den Schreiber schon
 * ueberholt hat: im zweiten Fall wartete der Treiber auf "freie" Scheiben, waehrend alte Stuecke noch einmal erklangen
 * (Wiederholungen wie bei einer haengenden CD). Deshalb wird der Vorrat mitgezaehlt. Ist er aufgebraucht, wird der Ring
 * geleert und direkt hinter der gerade gespielten Scheibe weitergeschrieben: eine kurze Pause statt Wiederholungen. */
static int32_t vorrat_bytes = 0;
static uint32_t vorrat_lpib = 0;
static uint64_t vorrat_tick = 0;
static void vorrat_pruefen(void) {
    uint32_t ring = BDL_EINTRAEGE * slot_bytes;
    uint32_t lpib = reg_r32(ausgangs_stream_offset + SD_LPIB) % ring;
    uint64_t jetzt = timer_get_ticks();
    if (!laeuft) { vorrat_bytes = 0; vorrat_lpib = lpib; vorrat_tick = jetzt; return; }
    uint32_t gespielt = (lpib + ring - vorrat_lpib) % ring;
    uint32_t ring_ticks = (uint32_t)((uint64_t)ring * 100 / (hw_rate * 4u));
    int zu_spaet = ring_ticks > 4 && jetzt - vorrat_tick >= ring_ticks - 2;   /* LPIB kann einmal ganz herum sein */
    vorrat_lpib = lpib; vorrat_tick = jetzt;
    vorrat_bytes -= (int32_t)gespielt;
    if (vorrat_bytes > 0 && !zu_spaet) return;
    memset(ring_puffer, 0, BDL_EINTRAEGE * PUFFER_GROESSE);
    dma_zurueckschreiben(ring_puffer, BDL_EINTRAEGE * PUFFER_GROESSE);
    schreib_index = (int)((lpib / slot_bytes + 1) % BDL_EINTRAEGE);
    vorrat_bytes = (int32_t)(slot_bytes - lpib % slot_bytes);
}

/* Wartet, bis ein Ringpuffer-Slot frei ist. 1 = frei, 0 = Stream haengt
 * (Wiedergabe wird abgebrochen). */
static int slot_frei_warten(void) {
    vorrat_pruefen();
    uint32_t letzte = reg_r32(ausgangs_stream_offset + SD_LPIB);
    uint32_t letzte_pos = posbuf ? posbuf[posbuf_index * 2] : 0;
    uint64_t seit = timer_get_ticks();
    while (laeuft && belegte_scheiben() >= (uint32_t)(BDL_EINTRAEGE - 1)) {
        if (audio_gesperrt) return 0;
        uint32_t jetzt_lpib = reg_r32(ausgangs_stream_offset + SD_LPIB);
        uint32_t jetzt_pos = posbuf ? posbuf[posbuf_index * 2] : 0;
        uint64_t t = timer_get_ticks();
        if (jetzt_lpib != letzte || jetzt_pos != letzte_pos) {
            letzte = jetzt_lpib; letzte_pos = jetzt_pos; seit = t; stream_stoerungen = 0;
        }
        else if (t - seit > HDA_STALL_TICKS) {
            serial_debug_print("[hda] Stream haengt (LPIB bewegt sich nicht) - Wiedergabe abgebrochen. LPIB=");
            serial_debug_put_hex(jetzt_lpib, 8);
            serial_debug_print(" CTL=");
            serial_debug_put_hex(reg_r32(ausgangs_stream_offset + SD_CTLSTS), 8);
            serial_debug_putc('\n');
            diag_fuellen(jetzt_lpib, jetzt_pos);
            serial_debug_print(diag_text[0]); serial_debug_putc('\n');
            serial_debug_print(diag_text[1]); serial_debug_putc('\n');
            serial_debug_print(diag_text[2]); serial_debug_putc('\n');
            stream_stoerungen++;
            stream_abgebrochen = 1;
            return 0;
        }
        task_yield();
    }
    return 1;
}

/* HDMI-Variante: Eingabe 16 Bit, Mono oder Stereo, beliebige Rate aus
 * hda_stream_konfigurieren() — Ausgabe immer Stereo 16 Bit in der
 * hochgerechneten Rate. Software-Lautstaerke, falls der Pfad keinen
 * Verstaerker hat. Jeder Slot wird bis auf einen evtl. kurzen letzten
 * komplett gefuellt (kein Knacken durch Luecken mitten im Stream). */
static int hda_schreiben_hdmi(const void* data, uint32_t laenge) {
    const int16_t* q = (const int16_t*)data;
    uint32_t frame_bytes = hdmi_mono ? 2u : 4u;
    uint32_t frames_rest = laenge / frame_bytes;   /* angebrochenes letztes Frame verwerfen */
    uint32_t f = hdmi_faktor ? hdmi_faktor : 1;
    uint32_t frames_je_slot = (PUFFER_GROESSE / 4) / f;
    int32_t vol = hdmi_sw_lautstaerke ? (int32_t)aktuelle_lautstaerke : 100;

    while (frames_rest > 0) {
        if (audio_gesperrt || stream_abgebrochen) return -1;
        if (!slot_frei_warten()) { hda_stream_anhalten(); return -1; }
        hda_krume("wr slot lpib", reg_r32(ausgangs_stream_offset + SD_LPIB));
        uint32_t n = (frames_rest < frames_je_slot) ? frames_rest : frames_je_slot;
        int16_t* z = (int16_t*)(ring_puffer + (uint32_t)schreib_index * PUFFER_GROESSE);
        uint32_t o = 0;
        for (uint32_t i = 0; i < n; i++) {
            int32_t l = hdmi_mono ? q[i] : q[2 * i];
            int32_t r = hdmi_mono ? l : q[2 * i + 1];
            if (vol != 100) { l = l * vol / 100; r = r * vol / 100; }
            if (l > 32767) l = 32767; else if (l < -32768) l = -32768;
            if (r > 32767) r = 32767; else if (r < -32768) r = -32768;
            /* Hochrechnen mit LINEARER Interpolation zwischen dem vorherigen und
             * diesem Eingabewert (statt jeden Wert zu wiederholen: die Treppen-
             * stufen erzeugen Spiegelfrequenzen — raues Rauschen im Klang). Die
             * Interpolation laeuft ueber Slot-Grenzen weiter (prev_*). */
            for (uint32_t k = 0; k < f; k++) {
                int32_t li = interp_l + (l - interp_l) * (int32_t)(k + 1) / (int32_t)f;
                int32_t ri = interp_r + (r - interp_r) * (int32_t)(k + 1) / (int32_t)f;
                z[o++] = (int16_t)li; z[o++] = (int16_t)ri;
            }
            interp_l = l; interp_r = r;
        }
        uint32_t aus_bytes = o * 2;
        if (aus_bytes < slot_bytes) memset((uint8_t*)z + aus_bytes, 0, slot_bytes - aus_bytes);
        dma_zurueckschreiben(z, PUFFER_GROESSE);

        if (!laeuft) {
            dma_zurueckschreiben(bdl, BDL_EINTRAEGE * sizeof(struct hda_bdl_eintrag));
            hda_krume("wr RUN setzen", 0);
            reg_w32(ausgangs_stream_offset + SD_CTLSTS,
                    reg_r32(ausgangs_stream_offset + SD_CTLSTS) | SDCTL_RUN);
            laeuft = 1;
            hda_krume("wr RUN gesetzt", 0);
        }
        vorrat_bytes += (int32_t)slot_bytes;
        schreib_index = (schreib_index + 1) % BDL_EINTRAEGE;
        q += hdmi_mono ? n : 2 * n;
        frames_rest -= n;
    }
    return 0;
}

static int hda_schreiben(const void* data, uint32_t laenge) {
    if (hdmi_modus || konv_aktiv) return hda_schreiben_hdmi(data, laenge);
    const uint8_t* quelle = (const uint8_t*)data;
    uint32_t rest = laenge;

    while (rest > 0) {
        if (audio_gesperrt || stream_abgebrochen) return -1;
        if (!slot_frei_warten()) { hda_stream_anhalten(); return -1; }

        uint32_t chunk = (rest < PUFFER_GROESSE) ? rest : PUFFER_GROESSE;
        uint8_t* ziel = ring_puffer + (uint32_t)schreib_index * PUFFER_GROESSE;
        memcpy(ziel, quelle, chunk);
        if (chunk < PUFFER_GROESSE) {
            memset(ziel + chunk, 0, PUFFER_GROESSE - chunk);   /* siehe ac97_schreiben(), gleiche Begruendung */
        }
        dma_zurueckschreiben(ziel, PUFFER_GROESSE);

        if (!laeuft) {
            dma_zurueckschreiben(bdl, BDL_EINTRAEGE * sizeof(struct hda_bdl_eintrag));
            reg_w32(ausgangs_stream_offset + SD_CTLSTS,
                    reg_r32(ausgangs_stream_offset + SD_CTLSTS) | SDCTL_RUN);
            laeuft = 1;
        }

        vorrat_bytes += (int32_t)slot_bytes;
        schreib_index = (schreib_index + 1) % BDL_EINTRAEGE;
        quelle += chunk;
        rest -= chunk;
    }
    return 0;
}

static void hda_stille(void) {
    if (!gefunden) return;
    hda_krume("stille start", 0);
    /* Erst den Ringpuffer auslaufen lassen: hda_schreiben() kehrt zurueck,
     * sobald die Daten im Puffer liegen — bis zu BDL_EINTRAEGE-1 Slots
     * (~0,7 s bei 22,05 kHz Mono) sind dann noch nicht gespielt. Ohne das
     * wuerde audio_close() kurze Klaenge (Fehlerton!) fast ganz abschneiden.
     * Mit Obergrenze (~3 s), damit ein haengender Stream nie blockiert. */
    if (laeuft) {
        uint64_t limit = timer_get_ticks() + 300;
        while (!audio_gesperrt && stream_stoerungen == 0 &&
               belegte_scheiben() > 0 && timer_get_ticks() < limit) task_yield();
    }
    stream_stoppen_warten();
    laeuft = 0;
    hda_krume("stille ende", 0);
}

static void hda_lautstaerke_setzen(uint8_t prozent) {
    if (!gefunden) return;
    if (prozent > 100) prozent = 100;
    aktuelle_lautstaerke = prozent;

    /* Entlang des GESAMTEN gefundenen Pfades anwenden (Pin, Zwischen-
     * Mixer/Selector, DAC) statt nur am DAC — siehe pfad_anwenden() und
     * hda.h, Haertungsrunde 2026-09-26. */
    pfad_anwenden(codec_adresse, hda_pfad, hda_pfad_laenge, prozent);
}

/* Vor power_off()/power_reboot(): Stream anhalten und weitere Wiedergabe
 * sperren, damit weder eine laufende Klang-Task noch DMA in den Reset
 * hineinlaufen. Nie blockierend. */
void hda_abschalten(void) {
    audio_gesperrt = 1;
    if (!gefunden) return;
    hda_stream_anhalten();
}


/* ═══════════════ Aufnahme (Mikrofon / Line-In) ═══════════════
 *
 * Eigener, vom Wiedergabepfad getrennter Weg: Eingangs-Stream-Deskriptor 0 (SD0, Offset 0x80), eigener
 * Ringpuffer, Stream-Nummer 2. Alles wird erst beim ersten Oeffnen gesucht und eingerichtet (Wiedergabe bleibt
 * dadurch unberuehrt). Hardware liefert immer 16 Bit Stereo mit der Rate des ADC (48000 bzw. 44100 Hz ...);
 * gewuenschte Rate und Mono werden in Software umgerechnet (naechster Abtastwert, Mono = Mittelwert).
 * NICHT auf echter Hardware getestet; in QEMU liefert die Quelle nur Stille (Pfad/Zeitverhalten pruefbar). */
#define CAP_BDL_EINTRAEGE 32
#define CAP_SLOT 4096
#define CAP_STREAM_NR 2
#define CAP_MAX_VERB 8

static int cap_zustand = 0;            /* 0 = noch nicht versucht, 1 = bereit, -1 = nicht moeglich */
static int cap_offen = 0;
static uint32_t cap_adc = 0, cap_pin = 0, cap_pfad[6], cap_idx[6]; static int cap_pfad_n = 0;
static uint32_t cap_sd = STREAM_REG_BASIS;
static struct hda_bdl_eintrag* cap_bdl = 0;
static uint8_t* cap_ring = 0;
static uint32_t cap_hw_rate = 48000;
static uint32_t cap_rate = 48000; static uint8_t cap_ch = 1;
static uint32_t cap_lese_pos = 0, cap_acc = 0;
static char cap_pin_name[16] = "";

static int cap_verbindungen(uint32_t cad, uint32_t nid, uint32_t* liste, int max) {
    uint32_t lp = get_parameter(cad, nid, 0x0E);
    int n = (int)(lp & 0x7F), lang = (lp >> 7) & 1, je = lang ? 2 : 4, k = 0;
    if (n > max) n = max;
    for (int i = 0; i < n; i += je) {
        uint32_t r = codec_verb(cad, nid, (VERB_GET_CONNECTION_LIST << 8) | (uint32_t)i);
        for (int j = 0; j < je && i + j < n; j++) liste[k++] = lang ? ((r >> (16 * j)) & 0x7FFF) : ((r >> (8 * j)) & 0x7F);
    }
    return k;
}

static int cap_suche(uint32_t cad, uint32_t nid, int tiefe, uint32_t pin, uint32_t* pfad, uint32_t* idx) {
    if (tiefe >= 6) return 0;
    pfad[tiefe] = nid;
    if (nid == pin) { cap_pfad_n = tiefe + 1; return 1; }
    uint32_t typ = (get_parameter(cad, nid, PARAM_AUDIO_WIDGET_CAPS) >> 20) & 0xF;
    if (typ != WIDGET_TYP_AUDIO_IN && typ != WIDGET_TYP_MIXER && typ != WIDGET_TYP_SELECTOR) return 0;
    uint32_t liste[CAP_MAX_VERB * 4]; int n = cap_verbindungen(cad, nid, liste, CAP_MAX_VERB * 4);
    for (int j = 0; j < n; j++) {
        idx[tiefe] = (uint32_t)j;
        if (cap_suche(cad, liste[j], tiefe + 1, pin, pfad, idx)) return 1;
    }
    return 0;
}

static void cap_eingangs_amp(uint32_t cad, uint32_t nid, uint32_t index) {
    uint32_t caps = get_parameter(cad, nid, PARAM_AUDIO_WIDGET_CAPS);
    if (!(caps & WCAP_IN_AMP_PRAESENT)) return;
    uint32_t ac = (caps & (1u << 3)) ? get_parameter(cad, nid, 0x0D) : get_parameter(cad, afg_nid, 0x0D);
    uint32_t stufen = (ac == 0 || ac == 0xFFFFFFFF) ? 0 : ((ac >> 8) & 0x7F);
    uint32_t gain = stufen ? stufen * 6u / 10u : 0x28;
    codec_verb(cad, nid, (0x3u << 16) | 0x4000u | (1u << 13) | (1u << 12) | (index << 8) | gain);
}

static int cap_einrichten(void) {
    if (cap_zustand) return cap_zustand > 0 ? 0 : -1;
    cap_zustand = -1;
    if (!gefunden || hdmi_modus || audio_gesperrt) return -1;
    uint32_t cad = codec_adresse;
    uint16_t gcap = reg_r16(REG_GCAP);
    if (((gcap >> 8) & 0xF) < 1) return -1;                 /* kein Eingangs-Stream */

    /* Eingangs-Pin: zuerst Mikrofon (0xA), dann Line-In (0x8); passenden ADC suchen. */
    static const uint8_t wunsch[2] = { 0xA, 0x8 };
    for (int w = 0; w < 2 && cap_pfad_n == 0; w++) {
        for (uint32_t i = 0; i < g_w_anzahl && cap_pfad_n == 0; i++) {
            uint32_t pin = g_w_start + i;
            uint32_t caps = get_parameter(cad, pin, PARAM_AUDIO_WIDGET_CAPS);
            if (((caps >> 20) & 0xF) != WIDGET_TYP_PIN) continue;
            uint32_t konfig = codec_verb(cad, pin, VERB_GET_CONFIG_DEFAULT << 8);
            if (((konfig >> 30) & 3) == 1) continue;
            if (((konfig >> 20) & 0xF) != wunsch[w]) continue;
            if (!(get_parameter(cad, pin, PARAM_PIN_CAPS) & (1u << 5))) continue;   /* nicht eingabefaehig */
            for (uint32_t j = 0; j < g_w_anzahl; j++) {
                uint32_t adc = g_w_start + j;
                if (((get_parameter(cad, adc, PARAM_AUDIO_WIDGET_CAPS) >> 20) & 0xF) != WIDGET_TYP_AUDIO_IN) continue;
                cap_pfad_n = 0;
                if (cap_suche(cad, adc, 0, pin, cap_pfad, cap_idx)) {
                    cap_adc = adc; cap_pin = pin;
                    const char* nm = (w == 0) ? "Mikrofon" : "Line-In";
                    int k = 0; while (nm[k] && k < 15) { cap_pin_name[k] = nm[k]; k++; } cap_pin_name[k] = 0;
                    break;
                }
                cap_pfad_n = 0;
            }
        }
    }
    if (cap_pfad_n == 0) return -1;

    /* Pfad schalten: Verbindungswahl und Eingangsverstaerker je Stufe, Pin als Eingang (Mikrofon mit Vorspannung). */
    for (int k = 0; k < cap_pfad_n - 1; k++) {
        codec_verb(cad, cap_pfad[k], (VERB_SET_CONNECTION_SELECT << 8) | cap_idx[k]);
        cap_eingangs_amp(cad, cap_pfad[k], cap_idx[k]);
    }
    uint32_t pc = get_parameter(cad, cap_pin, PARAM_PIN_CAPS);
    uint32_t pinctl = 0x20;
    if (cap_pin_name[0] == 'M' && (pc & (1u << 12))) pinctl |= 0x04;   /* VREF 80 % */
    codec_verb(cad, cap_pin, (VERB_SET_PIN_WIDGET_CONTROL << 8) | pinctl);
    codec_verb(cad, cap_adc, (VERB_SET_STREAM_CHANNEL << 8) | (CAP_STREAM_NR << 4));

    /* Abtastrate des ADC: 48000 bevorzugt, dann 44100, dann 96000 / 32000 / 16000. */
    uint32_t u = get_parameter(cad, cap_adc, PARAM_PCM_SIZE_RATE);
    if (u == 0 || u == 0xFFFFFFFF) u = get_parameter(cad, afg_nid, PARAM_PCM_SIZE_RATE);
    static const uint32_t pref[] = { 48000, 44100, 96000, 32000, 16000, 22050, 8000 };
    cap_hw_rate = 0;
    for (unsigned a = 0; a < sizeof(pref) / sizeof(pref[0]) && !cap_hw_rate; a++)
        for (unsigned i = 0; i < sizeof(hda_raten) / sizeof(hda_raten[0]); i++)
            if (hda_raten[i].hz == pref[a] && (u == 0 || u == 0xFFFFFFFF || (u & hda_raten[i].capbit))) { cap_hw_rate = pref[a]; break; }
    if (!cap_hw_rate) return -1;
    if (u != 0 && u != 0xFFFFFFFF && !(u & hda_bittiefen[1].capbit)) return -1;   /* kein 16 Bit */

    cap_bdl = (struct hda_bdl_eintrag*)dma_alloc(CAP_BDL_EINTRAEGE * sizeof(struct hda_bdl_eintrag), 128);
    cap_ring = (uint8_t*)dma_alloc(CAP_BDL_EINTRAEGE * CAP_SLOT, 4096);
    if (!cap_bdl || !cap_ring) return -1;
    for (int i = 0; i < CAP_BDL_EINTRAEGE; i++) {
        cap_bdl[i].adresse_lo = (uint32_t)dma_phys(cap_ring + (uint32_t)i * CAP_SLOT);
        cap_bdl[i].adresse_hi = 0; cap_bdl[i].laenge_bytes = CAP_SLOT; cap_bdl[i].flags = 0;
    }
    cap_zustand = 1;
    return 0;
}

static int hda_aufnahme_verfuegbar(void) { return cap_einrichten() == 0; }

static int hda_aufnahme_oeffnen(uint32_t rate, uint8_t ch) {
    if (cap_einrichten() != 0 || cap_offen || audio_gesperrt) return -1;
    if (rate < 4000 || rate > 96000 || (ch != 1 && ch != 2)) return -1;
    int ri = -1;
    for (unsigned i = 0; i < sizeof(hda_raten) / sizeof(hda_raten[0]); i++) if (hda_raten[i].hz == cap_hw_rate) ri = (int)i;
    uint16_t fmt = (uint16_t)((hda_raten[ri].basis << 14) | (hda_raten[ri].mult << 11) | (hda_raten[ri].div << 8) | (1u << 4) | 1u);
    uint32_t o = cap_sd;
    reg_w32(o + SD_CTLSTS, reg_r32(o + SD_CTLSTS) | SDCTL_SRST);
    for (int i = 0; i < 1000; i++) { if (reg_r32(o + SD_CTLSTS) & SDCTL_SRST) break; io_wait_ersatz(); }
    reg_w32(o + SD_CTLSTS, reg_r32(o + SD_CTLSTS) & ~(uint32_t)SDCTL_SRST);
    for (int i = 0; i < 1000; i++) { if ((reg_r32(o + SD_CTLSTS) & SDCTL_SRST) == 0) break; io_wait_ersatz(); }
    memset(cap_ring, 0, CAP_BDL_EINTRAEGE * CAP_SLOT);
    reg_w32(o + SD_BDPL, (uint32_t)dma_phys(cap_bdl));
    reg_w32(o + SD_BDPU, 0);
    reg_w32(o + SD_CBL, CAP_BDL_EINTRAEGE * CAP_SLOT);
    reg_w16(o + SD_LVI, (uint16_t)(CAP_BDL_EINTRAEGE - 1));
    reg_w16(o + SD_FMT, fmt);
    codec_verb(codec_adresse, cap_adc, (0x2u << 16) | fmt);
    reg_w32(o + SD_CTLSTS, (reg_r32(o + SD_CTLSTS) & ~(0xFu << 20)) | ((uint32_t)CAP_STREAM_NR << 20));
    cap_rate = rate; cap_ch = ch; cap_lese_pos = 0; cap_acc = 0;
    reg_w32(o + SD_CTLSTS, reg_r32(o + SD_CTLSTS) | SDCTL_RUN);
    cap_offen = 1;
    return 0;
}

/* Nicht blockierend: liefert bis zu `max` Bytes (Ausgabeformat: 16 Bit, gewuenschte Rate/Kanalzahl), 0 = noch nichts. */
static int hda_aufnahme_lesen(void* ziel, uint32_t max) {
    if (!cap_offen) return -1;
    uint32_t cbl = CAP_BDL_EINTRAEGE * CAP_SLOT;
    uint32_t lpib = reg_r32(cap_sd + SD_LPIB) % cbl;
    uint32_t verf = (lpib + cbl - cap_lese_pos) % cbl;
    if (verf > cbl - 2 * CAP_SLOT) { cap_lese_pos = lpib; cap_acc = 0; verf = 0; }   /* Ueberlauf: neu aufsetzen */
    int16_t* aus = (int16_t*)ziel;
    uint32_t bytes_aus = 0, fsize = cap_ch * 2u;
    while (verf >= 4 && bytes_aus + fsize <= max) {
        const int16_t* f = (const int16_t*)(cap_ring + cap_lese_pos);
        cap_lese_pos = (cap_lese_pos + 4) % cbl; verf -= 4;
        cap_acc += cap_rate;
        if (cap_acc >= cap_hw_rate) {
            cap_acc -= cap_hw_rate;
            if (cap_ch == 1) aus[bytes_aus / 2] = (int16_t)(((int32_t)f[0] + f[1]) / 2);
            else { aus[bytes_aus / 2] = f[0]; aus[bytes_aus / 2 + 1] = f[1]; }
            bytes_aus += fsize;
        }
    }
    return (int)bytes_aus;
}

static void hda_aufnahme_schliessen(void) {
    if (!cap_offen) return;
    reg_w32(cap_sd + SD_CTLSTS, reg_r32(cap_sd + SD_CTLSTS) & ~(uint32_t)SDCTL_RUN);
    for (int i = 0; i < 1000; i++) { if (!(reg_r32(cap_sd + SD_CTLSTS) & SDCTL_RUN)) break; io_wait_ersatz(); }
    cap_offen = 0;
}

static const char* hda_aufnahme_quelle(void) { return cap_zustand > 0 ? cap_pin_name : ""; }

static const struct audio_backend hda_backend = {
    .name = "Intel HDA",
    .stream_konfigurieren = hda_stream_konfigurieren,
    .schreiben = hda_schreiben,
    .lautstaerke_setzen = hda_lautstaerke_setzen,
    .stille = hda_stille,
    .aufnahme_verfuegbar = hda_aufnahme_verfuegbar,
    .aufnahme_oeffnen = hda_aufnahme_oeffnen,
    .aufnahme_lesen = hda_aufnahme_lesen,
    .aufnahme_schliessen = hda_aufnahme_schliessen,
    .aufnahme_quelle = hda_aufnahme_quelle,
};

static const struct audio_backend hda_hdmi_backend = {
    .name = "HD-Audio (HDMI/DP)",
    .stream_konfigurieren = hda_stream_konfigurieren,
    .schreiben = hda_schreiben,
    .lautstaerke_setzen = hda_lautstaerke_setzen,
    .stille = hda_stille,
};

/* io_wait_ersatz(): io.h's io_wait() schreibt auf einen ISA-Port
 * (Port 0x80) — bei reinen MMIO-Wartezyklen wie hier reicht ein
 * einfacher Compiler-Barrier-Spin, kein echter Hardware-Seiteneffekt
 * noetig. Eigener, winziger Name statt io_wait() zu zweckentfremden. */
static void io_wait_ersatz(void) {
    for (volatile int i = 0; i < 1000; i++) { }
}

static int corb_rirb_einrichten(void) {
    /* WICHTIG (echter Bug, gefunden per QEMU-Diagnose 2026-09-26): CORB
     * und RIRB haben JEWEILS EIGENE Faehigkeits-/Auswahl-Bits in ihrem
     * eigenen Groessenregister — beide werden separat gelesen UND
     * separat mit ihrem EIGENEN 2-Bit-Auswahlwert beschrieben. Die
     * fruehere Version schrieb den kompletten CORBSIZE-Byte (inklusive
     * CORBs Faehigkeits-Nibble in den oberen 4 Bit) unveraendert in
     * RIRBSIZE — bei echter Hardware wird die obere Haelfte beim
     * Schreiben ignoriert (nur Bits 0-1 zaehlen), QEMUs Emulation
     * scheint das obere Nibble aber zu pruefen und die Auswahl bei
     * einem "falschen" Wert zu verwerfen. Ergebnis: CORB bekam 256
     * Eintraege, RIRB blieb effektiv auf dem Reset-Wert (2 Eintraege)
     * stehen — die interne RIRBWP-Haelfte des Controllers wickelte sich
     * dadurch alle 2 Antworten um (0,1,0,1,...), waehrend dieser
     * Treiber (ring_tiefe=256 fuer beide Ringe) einen staendig
     * waechsenden Wert erwartete. Die allererste Antwort passte per
     * Zufall zufaellig zusammen (erwartet=1, echt=1) — jedes weitere
     * Kommando lief in den Timeout, siehe hda.h/HDA_STATUS. */
    uint8_t corb_cap = (uint8_t)(reg_r8(REG_CORBSIZE) >> 4);
    if (corb_cap & 0x4)      { ring_tiefe = 256; reg_w8(REG_CORBSIZE, 2); }
    else if (corb_cap & 0x2) { ring_tiefe = 16;  reg_w8(REG_CORBSIZE, 1); }
    else                     { ring_tiefe = 2;   reg_w8(REG_CORBSIZE, 0); }

    uint8_t rirb_cap = (uint8_t)(reg_r8(REG_RIRBSIZE) >> 4);
    int rirb_tiefe;
    if (rirb_cap & 0x4)      { rirb_tiefe = 256; reg_w8(REG_RIRBSIZE, 2); }
    else if (rirb_cap & 0x2) { rirb_tiefe = 16;  reg_w8(REG_RIRBSIZE, 1); }
    else                     { rirb_tiefe = 2;   reg_w8(REG_RIRBSIZE, 0); }

    /* Falls CORB und RIRB (bei einem exotischeren Controller als den
     * bisher bekannten) unterschiedliche Groessen waehlen wuerden, auf
     * die kleinere von beiden zurueckfallen — codec_verb() geht von
     * EINEM gemeinsamen ring_tiefe fuer beide Ringe aus, siehe dort. */
    if (rirb_tiefe < ring_tiefe) ring_tiefe = rirb_tiefe;

    /* Ruhezustand (S3): bei erneutem Aufruf vorhandene Ringe wiederverwenden (der DMA-Allokator gibt nichts frei) */
    {
        static int corb_alloc_tiefe = 0;
        if (!(corb && rirb && corb_alloc_tiefe >= ring_tiefe)) {
            corb = (uint32_t*)dma_alloc((size_t)ring_tiefe * 4, 128);
            rirb = (uint64_t*)dma_alloc((size_t)ring_tiefe * 8, 128);
            corb_alloc_tiefe = ring_tiefe;
        }
    }
    if (!corb || !rirb) return -1;
    memset(corb, 0, (size_t)ring_tiefe * 4);
    memset(rirb, 0, (size_t)ring_tiefe * 8);

    /* CORB-Lesezeiger zuruecksetzen (Spezifikation verlangt diese
     * Reset-Sequenz explizit, nicht nur "auf 0 schreiben"). */
    reg_w16(REG_CORBRP, 0x8000);
    for (int i = 0; i < 1000; i++) { if (reg_r16(REG_CORBRP) & 0x8000) break; io_wait_ersatz(); }
    reg_w16(REG_CORBRP, 0x0000);
    for (int i = 0; i < 1000; i++) { if ((reg_r16(REG_CORBRP) & 0x8000) == 0) break; io_wait_ersatz(); }

    reg_w32(REG_CORBLBASE, (uint32_t)dma_phys(corb));
    reg_w32(REG_CORBUBASE, 0);
    reg_w16(REG_CORBWP, 0);

    reg_w32(REG_RIRBLBASE, (uint32_t)dma_phys(rirb));
    reg_w32(REG_RIRBUBASE, 0);
    reg_w16(REG_RIRBWP, 0x8000);   /* Schreibzeiger-Reset */
    reg_w16(REG_RINTCNT, 1);

    reg_w8(REG_CORBCTL, 0x02);   /* CORBRUN */
    /* WICHTIG (echter Bug, gefunden per QEMU-Quellcode-Studium 2026-09-26,
     * hw/audio/intel-hda.c: intel_hda_corb_run()/intel_hda_response()):
     * QEMUs Emulation zaehlt Antworten mit und verweigert JEDE weitere
     * Kommando-Verarbeitung, sobald dieser Zaehler RINTCNT (hier 1)
     * erreicht — der Zaehler wird NUR zurueckgesetzt, wenn Software das
     * RIRBSTS-IRQ-Bit von 1 auf 0 quittiert, UND das passiert in QEMUs
     * Modell nur, wenn RINTCTL (Bit 0 von RIRBCTL) ueberhaupt eingeschaltet
     * ist. Ohne dieses Bit wird das IRQ-Bit nie gesetzt, die Quittierung
     * (siehe codec_verb()) ist dann ein Schreiben auf ein bereits-0-Bit
     * (keine Zustandsaenderung), der Zaehler bleibt fuer immer bei 1 stehen
     * und ALLE Kommandos nach dem allerersten laufen in den Timeout — genau
     * das Symptom, das die Diagnose zeigte (RIRBWP blieb bei 0001 stehen).
     * Bit 0 wird deshalb mitgesetzt, obwohl wir per Polling arbeiten (siehe
     * hda.h) — das Bit steuert in QEMUs Modell nur diese interne Logik,
     * keine echte Interrupt-Zustellung findet statt, solange die globale
     * Interrupt-Freigabe (REG_INTCTL) unberuehrt bei 0 bleibt. */
    reg_w8(REG_RIRBCTL, 0x03);   /* RIRBDMAEN + RINTCTL */

    serial_debug_print("[hda] ring_tiefe=");
    serial_put_hex(COM1, (uint32_t)ring_tiefe, 3);
    serial_debug_print(" CORBCTL=");
    serial_put_hex(COM1, reg_r8(REG_CORBCTL), 2);
    serial_debug_print(" RIRBCTL=");
    serial_put_hex(COM1, reg_r8(REG_RIRBCTL), 2);
    serial_debug_print(" CORBLBASE=");
    serial_put_hex(COM1, reg_r32(REG_CORBLBASE), 8);
    serial_debug_putc('\n');
    return 0;
}

/* Fuer EINE Codec-Adresse: Audio Function Group suchen, Widget-Graph
 * aufbauen/ausgeben, einen brauchbaren Line-Out/Headphone-Pin mit
 * Pfad zu einem DAC suchen. Bei Erfolg werden codec_adresse, afg_nid,
 * g_w_start/g_w_anzahl, aktiver_pin, dac_nid und hda_pfad[]/
 * hda_pfad_laenge gesetzt und 1 zurueckgegeben — bei Misserfolg werden
 * KEINE globalen Zustaende veraendert, damit hda_init() gefahrlos den
 * naechsten gemeldeten Codec probieren kann (siehe hda.h,
 * "Mehrfach-Codec"). */
/* Versuchsprotokoll fuer die Anzeige (Fehlersuche auf echter Hardware ohne Seriell). */
static int v_fail = 0;            /* 0 ok, 1 BAR0, 2 Reset, 3 CORB/RIRB, 4 kein Codec, 5 Codec unbrauchbar, 6 DMA */
static int v_grund = 0;           /* bei 5: 1 keine AFG, 2 kein Out-Pin, 3 kein DAC-Pfad */
static uint32_t v_statests = 0, v_codecid = 0, v_cmd = 0, v_pm = 0;

/* Kopfhoerer-Pins (Vorgabegeraet "Headphone", z.B. Frontbuchse am Gehaeuse)
 * zusaetzlich zum Standard-Ausgang. Stecker erkannt -> Ausgabe dorthin, der
 * Standard-Ausgang wird stumm geschaltet (wie "Auto-Mute" bei Linux/Windows);
 * Stecker gezogen -> zurueck. Presence-Detect nur, wenn der Pin es meldet
 * (Pin-Caps Bit 2) — sonst bleibt alles wie bisher. */
#define HDA_MAX_KOPFHOERER_PINS 4
static uint32_t standard_pin = 0xFFFFFFFF;
static uint32_t kopf_pins[HDA_MAX_KOPFHOERER_PINS];
static int kopf_anzahl = 0;
static uint32_t lautsprecher_pin = 0xFFFFFFFF;   /* eingebauter Lautsprecher (Geraet 1), Laptops; sonst 0xFFFFFFFF */

/* ---- Realtek-Codecs (Dez 2026, Vergleich mit Linux sound/hda/codecs/realtek): herstellerspezifische COEF-Register ----
   Linux richtet jeden Realtek-Codec mit Verfahren ein, die der allgemeine HDA-Weg nicht kennt: (1) PLL-Gating im COEF-Register
   des Knotens 0x20 abschalten (alc_fix_pll_init), (2) EAPD auf "per Verb steuerbar" stellen (alc_fill_eapd_coef), (3) die
   EAPD-Leitungen der Ausgangs-Pins einschalten (alc_auto_setup_eapd: Knoten 0F 10 14 15 17). Ohne (1)/(2) bleibt der
   Endstufen-Freigabeweg beim Hardwarestand der Platine (haeufig: Rauschen/Zischen, Knacken, oder Stille). COEF-Zugriff:
   SET_COEF_INDEX (0x5, 16 Bit) / GET_PROC_COEF (0xC) / SET_PROC_COEF (0x4) am Knoten 0x20. */
static uint32_t coef_lesen(uint32_t cad, uint32_t idx) {
    codec_verb(cad, 0x20, (0x5u << 16) | (idx & 0xFFFF));
    return codec_verb(cad, 0x20, (0xCu << 16)) & 0xFFFF;
}
static void coef_aendern(uint32_t cad, uint32_t idx, uint32_t maske, uint32_t setzen) {
    uint32_t v = coef_lesen(cad, idx);
    if (v == 0xFFFF) return;   /* kein Antwort: nicht raten */
    codec_verb(cad, 0x20, (0x5u << 16) | (idx & 0xFFFF));
    codec_verb(cad, 0x20, (0x4u << 16) | (((v & ~maske) | setzen) & 0xFFFF));
}
static int g_realtek_folge = 0;   /* 1 = Realtek-Folge angewandt (Anzeige) */
static void realtek_vorbereiten(uint32_t cad, uint32_t w_start, uint32_t w_anzahl) {
    uint32_t id = v_codecid;
    if ((id >> 16) != 0x10EC) return;
    uint32_t coef0 = coef_lesen(cad, 0);
    int f662 = 0, f882 = 0;
    switch (id) {
    case 0x10EC0662: case 0x10EC0272: case 0x10EC0273: case 0x10EC0663: case 0x10EC0665: case 0x10EC0667: case 0x10EC0668:
    case 0x10EC0670: case 0x10EC0671: case 0x10EC0867: case 0x10EC0897: f662 = 1; break;
    case 0x10EC0883: case 0x10EC0888: case 0x10EC0889: case 0x10EC0892: case 0x10EC0898: case 0x10EC0899: f882 = 1; break;
    default: return;   /* andere Realtek-Familien: Folge nicht belegt */
    }
    if (f662) coef_aendern(cad, 0x04, 1u << 15, 0);   /* alc_fix_pll_init(0x20, 0x04, 15) */
    if (f882) coef_aendern(cad, 0x0A, 1u << 10, 0);   /* alc_fix_pll_init(0x20, 0x0a, 10) */
    switch (id) {   /* alc_fill_eapd_coef */
    case 0x10EC0662: if ((coef0 & 0xF0) == 0x30) coef_aendern(cad, 0x4, 1u << 10, 0); break;
    case 0x10EC0272: case 0x10EC0273: case 0x10EC0663: case 0x10EC0665: case 0x10EC0670: case 0x10EC0671: coef_aendern(cad, 0xD, 0, 1u << 14); break;
    case 0x10EC0867: coef_aendern(cad, 0x4, 1u << 10, 0); break;
    case 0x10EC0888: if ((coef0 & 0xF0) == 0x20 || (coef0 & 0xF0) == 0x30) coef_aendern(cad, 0x7, 1u << 5, 0); break;
    case 0x10EC0892: case 0x10EC0897: coef_aendern(cad, 0x7, 1u << 5, 0); break;
    case 0x10EC0899: coef_aendern(cad, 0x7, 1u << 1, 0); break;
    }
    /* alc_auto_setup_eapd(true): EAPD der Ausgangs-Pins 0F 10 14 15 17, sofern der Pin EAPD kann */
    static const uint8_t pins[] = { 0x0F, 0x10, 0x14, 0x15, 0x17 };
    for (unsigned q = 0; q < sizeof pins; q++) {
        uint32_t n = pins[q];
        if (n < w_start || n >= w_start + w_anzahl) continue;
        if (((get_parameter(cad, n, PARAM_AUDIO_WIDGET_CAPS) >> 20) & 0xF) != WIDGET_TYP_PIN) continue;
        if (get_parameter(cad, n, PARAM_PIN_CAPS) & (1u << 16)) codec_verb(cad, n, (VERB_SET_EAPD_BTL << 8) | 0x02);
    }
    g_realtek_folge = 1;
}

static int codec_versuchen(uint32_t cad) {
    kopf_anzahl = 0;
    standard_pin = 0xFFFFFFFF;
    lautsprecher_pin = 0xFFFFFFFF;
    v_codecid = get_parameter(cad, 0, PARAM_VENDOR_ID);
    uint32_t sub = get_parameter(cad, 0, PARAM_SUBORDINATE_NODES);
    uint32_t fg_start = (sub >> 16) & 0xFF;
    uint32_t fg_anzahl = sub & 0xFF;

    uint32_t afg = 0xFFFFFFFF;
    for (uint32_t i = 0; i < fg_anzahl; i++) {
        uint32_t nid = fg_start + i;
        uint32_t typ = get_parameter(cad, nid, PARAM_FUNCTION_GRP_TYPE) & 0xFF;
        if (typ == 0x01) { afg = nid; break; }   /* Audio Function Group */
    }
    if (afg == 0xFFFFFFFF) {
        serial_debug_print("[hda] Codec ");
        serial_put_hex(COM1, cad, 1);
        serial_debug_print(": keine Audio Function Group.\n");
        v_grund = 1;
        return 0;
    }
    codec_verb(cad, afg, (VERB_SET_POWER_STATE << 8) | 0);   /* D0 — voller Betrieb */

    uint32_t wsub = get_parameter(cad, afg, PARAM_SUBORDINATE_NODES);
    uint32_t w_start = (wsub >> 16) & 0xFF;
    uint32_t w_anzahl = wsub & 0xFF;
    if (w_anzahl > HDA_MAX_KNOTEN) w_anzahl = HDA_MAX_KNOTEN;
    realtek_vorbereiten(cad, w_start, w_anzahl);

    serial_debug_print("[hda] Widget-Graph (Codec ");
    serial_put_hex(COM1, cad, 1);
    serial_debug_print(", AFG-NID ");
    serial_put_hex(COM1, afg, 2);
    serial_debug_print("):\n");
    for (uint32_t i = 0; i < w_anzahl; i++) {
        widget_ausgeben(cad, w_start + i);
    }

    /* Pragmatischer Pfad (Plan Abschnitt 2): ersten Pin mit
     * Vorgabegeraet Line-Out(0) oder Headphone(2) UND tatsaechlichem
     * Anschluss (Port Connectivity != "None"=1) suchen, davon
     * rueckwaerts zu einem DAC. */
    uint32_t gewaehlter_pin = 0xFFFFFFFF;
    for (uint32_t i = 0; i < w_anzahl; i++) {
        uint32_t nid = w_start + i;
        uint32_t caps = get_parameter(cad, nid, PARAM_AUDIO_WIDGET_CAPS);
        if (((caps >> 20) & 0xF) != WIDGET_TYP_PIN) continue;

        uint32_t konfig = codec_verb(cad, nid, VERB_GET_CONFIG_DEFAULT << 8);
        uint32_t geraet = (konfig >> 20) & 0xF;
        uint32_t anschluss = (konfig >> 30) & 0x3;
        if (anschluss == 1) continue;   /* "None" — keine echte Buchse dahinter */
        if (geraet == 0x0 || geraet == 0x2) {   /* Line Out oder Headphone */
            gewaehlter_pin = nid;
            break;
        }
    }
    /* Eingebauter Lautsprecher (Pin-Geraet 1 "Speaker", Anschluss "Fest" oder Buchse), nur mit gueltigem Pfad zu einem DAC.
     * Laptops: ohne diesen Pin bliebe das Geraet stumm, solange kein Kopfhoerer steckt. */
    uint32_t sp_kandidat = 0xFFFFFFFF;
    for (uint32_t i = 0; i < w_anzahl; i++) {
        uint32_t nid = w_start + i;
        uint32_t caps = get_parameter(cad, nid, PARAM_AUDIO_WIDGET_CAPS);
        if (((caps >> 20) & 0xF) != WIDGET_TYP_PIN) continue;
        uint32_t konfig = codec_verb(cad, nid, VERB_GET_CONFIG_DEFAULT << 8);
        if (((konfig >> 30) & 0x3) == 1) continue;
        if (((konfig >> 20) & 0xF) != 0x1) continue;
        if (!(get_parameter(cad, nid, PARAM_PIN_CAPS) & (1u << 4))) continue;   /* Pin kann keinen Ausgang */
        uint32_t d2 = 0, p2[HDA_MAX_PFAD_LAENGE]; int l2 = 0;
        if (!dac_suchen(cad, nid, 0, &d2, p2, &l2)) continue;
        sp_kandidat = nid;
        break;
    }
    if (gewaehlter_pin == 0xFFFFFFFF && sp_kandidat != 0xFFFFFFFF && !hdmi_erlaubt) {
        gewaehlter_pin = sp_kandidat;   /* nur Lautsprecher vorhanden */
        sp_kandidat = 0xFFFFFFFF;
    }
    if (gewaehlter_pin == 0xFFFFFFFF) {
        serial_debug_print("[hda] Codec ");
        serial_put_hex(COM1, cad, 1);
        serial_debug_print(": kein Line-Out/Headphone-Pin mit Anschluss gefunden.\n");
        v_grund = 2;
        /* Zweiter Durchgang (siehe hda_init()): HDMI/DisplayPort versuchen,
         * z.B. "NVIDIA High Definition Audio". Im ersten Durchgang NICHT,
         * damit ein analoger Codec (Realtek...) immer Vorrang behaelt. */
        if (hdmi_erlaubt) return hdmi_codec_versuchen(cad, afg, w_start, w_anzahl);
        return 0;
    }

    uint32_t dac = 0;
    uint32_t pfad[HDA_MAX_PFAD_LAENGE];
    int pfad_laenge = 0;
    if (!dac_suchen(cad, gewaehlter_pin, 0, &dac, pfad, &pfad_laenge)) {
        serial_debug_print("[hda] Codec ");
        serial_put_hex(COM1, cad, 1);
        serial_debug_print(": kein Pfad vom gewaehlten Pin zu einem DAC gefunden (Graph zu verschachtelt fuer diese einfache Suche).\n");
        v_grund = 3;
        return 0;
    }

    standard_pin = gewaehlter_pin;
    lautsprecher_pin = sp_kandidat;
    for (uint32_t i = 0; i < w_anzahl && kopf_anzahl < HDA_MAX_KOPFHOERER_PINS; i++) {
        uint32_t nid = w_start + i;
        if (nid == gewaehlter_pin) continue;
        uint32_t caps = get_parameter(cad, nid, PARAM_AUDIO_WIDGET_CAPS);
        if (((caps >> 20) & 0xF) != WIDGET_TYP_PIN) continue;
        uint32_t konfig = codec_verb(cad, nid, VERB_GET_CONFIG_DEFAULT << 8);
        if (((konfig >> 20) & 0xF) != 0x2) continue;       /* nur "Headphone" */
        if (((konfig >> 30) & 0x3) == 1) continue;         /* kein Anschluss */
        if (!(get_parameter(cad, nid, PARAM_PIN_CAPS) & (1u << 2))) continue;   /* keine Presence-Erkennung */
        kopf_pins[kopf_anzahl++] = nid;
    }

    codec_adresse = cad;
    afg_nid = afg;
    g_w_start = w_start;
    g_w_anzahl = w_anzahl;
    aktiver_pin = gewaehlter_pin;
    dac_nid = dac;
    hda_pfad_laenge = pfad_laenge;
    for (int i = 0; i < pfad_laenge; i++) hda_pfad[i] = pfad[i];
    return 1;
}

/* NVIDIA-HDA-Controller: Cache-Kohaerenz-Bits im PCI-Konfigurationsraum
 * (Offsets 0x4c/0x4d/0x4e) — Linux setzt sie bei jedem NVIDIA-HDA-Controller
 * ("enable snoop for nvidia HDA controller"), sonst drohen Rauschen/Stille
 * durch nicht kohaerente DMA-Daten. */
static void pci_byte_aendern(struct pci_device* dev, uint8_t off, uint8_t maske, uint8_t wert) {
    uint8_t v = pci_read8(dev->bus, dev->device, dev->function, off);
    v = (uint8_t)((v & ~maske) | (wert & maske));
    pci_write8(dev->bus, dev->device, dev->function, off, v);
}

/* Versucht EINEN HDA-Controller komplett (Reset, Codec, Pfad, Stream).
 * 1 = bereit und als Audio-Backend registriert, 0 = dieser Controller
 * taugt nicht (globale Zustaende sind dann egal — der naechste Versuch
 * setzt sie neu). */
static int hda_controller_versuchen_innen(struct pci_device* dev) {
    v_fail = 0; v_grund = 0; v_statests = 0; v_codecid = 0; v_cmd = 0; v_pm = 0xF;
    /* Zustand je Versuch zuruecksetzen */
    gefunden = 0; laeuft = 0; schreib_index = 0;
    codec_tot_maske = 0; corb_wp = 0; rirb_rp_gelesen = 0;
    codec_adresse = 0xFFFFFFFF; afg_nid = 0xFFFFFFFF; aktiver_pin = 0xFFFFFFFF;
    hdmi_modus = 0; hdmi_praesent = 0; hdmi_sw_lautstaerke = 0;
    hdmi_faktor = 1; hdmi_mono = 0; hdmi_pin_anzahl = 0;
    konv_aktiv = 0; konf_fehler = 0;
    slot_bytes = PUFFER_GROESSE; letztes_format = 0;
    controller_vendor = dev->vendor_id;

    serial_debug_print("[hda] Controller ");
    serial_put_hex(COM1, dev->vendor_id, 4);
    serial_debug_putc(':');
    serial_put_hex(COM1, dev->device_id, 4);
    serial_debug_print(hdmi_erlaubt ? " (Durchgang 2: auch HDMI/DP)\n" : " (Durchgang 1: nur analog)\n");

    uint64_t mmio_phys = pci_bar_mmio_adresse(dev, 0);
    if (mmio_phys == 0) {
        serial_debug_print("[hda] BAR0 nicht zugewiesen - Controller uebersprungen.\n");
        v_fail = 1;
        return 0;
    }
    mmio_bereich_mappen(mmio_phys, 0x4000);
    mmio = (uint8_t*)(uintptr_t)mmio_phys;

    /* Fuer ALLE Controller: Memory Space Enable (Bit 1) + Bus Master (Bit 2)
     * und Power-State D0. Die Firmware laesst ungenutzte/ruhende Funktionen
     * (z.B. AMD-Onboard-HDA, iGPU-Audio) teils mit abgeschaltetem Speicher-
     * zugriff oder in D3 — jedes Register liest dann nur 0xFFFFFFFF. */
    v_cmd = pci_read16(dev->bus, dev->device, dev->function, 0x04);
    pci_write16(dev->bus, dev->device, dev->function, 0x04, (uint16_t)(v_cmd | 0x0006));
    {
        int pmo = pci_find_capability(dev, 0x01);
        if (pmo >= 0) {
            uint16_t pmcsr = pci_read16(dev->bus, dev->device, dev->function, (uint8_t)(pmo + 4));
            v_pm = pmcsr & 3u;
            if (v_pm != 0) {
                pci_write16(dev->bus, dev->device, dev->function, (uint8_t)(pmo + 4), (uint16_t)(pmcsr & ~3u));
                timer_busy_delay_ms(20);   /* Erholzeit nach D3hot->D0 (PCI-PM: bis 10 ms) */
            }
        }
    }
    pci_bus_mastering_aktivieren(dev);
    if (reg_r16(REG_GCAP) == 0xFFFF && reg_r32(REG_GCTL) == 0xFFFFFFFF) {
        /* Nur Einsen: das Geraet antwortet nicht (nicht eingeblendet / hinter
         * geschlossenem Bruecken-Fenster) — ehrlich melden statt einen
         * "Reset" auf Einsen als Erfolg zu werten. */
        serial_debug_print("[hda] MMIO liest nur Einsen - Controller antwortet nicht.\n");
        v_fail = 7;
        return 0;
    }
    if (dev->vendor_id == 0x10DE) {
        /* GPU-Audio-Funktion: Speicherzugriff (Bit 1) sicherheitshalber
         * einschalten — die Firmware tut das fuer ungenutzte Funktionen
         * nicht immer — und die Kohaerenzbits setzen. */
        uint16_t cmd = pci_read16(dev->bus, dev->device, dev->function, 0x04);
        pci_write16(dev->bus, dev->device, dev->function, 0x04, (uint16_t)(cmd | 0x0006));
        pci_byte_aendern(dev, 0x4e, 0x0f, 0x0f);
        pci_byte_aendern(dev, 0x4d, 0x01, 0x01);
        pci_byte_aendern(dev, 0x4c, 0x01, 0x01);
    }

    /* Wie Linux azx_init_pci(): Intel loescht TCSEL (PCI 0x44 Bit 0-2,
     * "Playback-Rauschen" auf manchen Codecs) und schaltet bei PCH-
     * Controllern No-Snoop ab (DEVC 0x78 Bit 11); ATI/AMD-Southbridges
     * brauchen Snoop (PCI 0x42, Bits 0-2 = 2). */
    if (dev->vendor_id == 0x8086) {
        pci_byte_aendern(dev, 0x44, 0x07, 0x00);
        if (dev->device_id >= 0x1c20) {
            uint16_t devc = pci_read16(dev->bus, dev->device, dev->function, 0x78);
            if (devc & 0x0800) {
                pci_write16(dev->bus, dev->device, dev->function, 0x78, (uint16_t)(devc & ~0x0800u));
            }
        }
    } else if ((dev->vendor_id == 0x1002 && (dev->device_id == 0x437b || dev->device_id == 0x4383)) ||
               (dev->vendor_id == 0x1022 && (dev->device_id == 0x780d || dev->device_id == 0x1457 ||
                dev->device_id == 0x1487 || dev->device_id == 0x157a || dev->device_id == 0x15e3))) {
        pci_byte_aendern(dev, 0x42, 0x07, 0x02);
    }

    /* Controller-Reset: CRST erst loeschen (in Reset), dann wieder
     * setzen (aus dem Reset) — nur das zweite ist der eigentliche
     * "jetzt betriebsbereit"-Uebergang, das erste stellt sicher, dass
     * wir wirklich einen sauberen Reset-Zyklus durchlaufen und nicht
     * bloss ein zufaellig schon gesetztes Bit sehen. */
    reg_w32(REG_GCTL, reg_r32(REG_GCTL) & ~(uint32_t)GCTL_CRST);
    for (int i = 0; i < 1000; i++) { if ((reg_r32(REG_GCTL) & GCTL_CRST) == 0) break; io_wait_ersatz(); }
    reg_w32(REG_GCTL, reg_r32(REG_GCTL) | GCTL_CRST);
    int aus_reset = 0;
    for (int i = 0; i < 1000; i++) { if (reg_r32(REG_GCTL) & GCTL_CRST) { aus_reset = 1; break; } io_wait_ersatz(); }
    if (!aus_reset) {
        serial_debug_print("[hda] Controller verlaesst den Reset-Zustand nicht.\n");
        v_fail = 2;
        return 0;
    }
    timer_busy_delay_ms(1);   /* Codecs brauchen laut Spezifikation bis zu 521us nach Reset */

    serial_debug_print("[hda] GCAP=");
    serial_put_hex(COM1, reg_r16(REG_GCAP), 4);
    serial_debug_print(" CORBSIZE=");
    serial_put_hex(COM1, reg_r8(REG_CORBSIZE), 2);
    serial_debug_putc('\n');

    if (corb_rirb_einrichten() != 0) {
        serial_debug_print("[hda] CORB/RIRB-Einrichtung fehlgeschlagen (DMA-Speicher?).\n");
        v_fail = 3;
        return 0;
    }

    uint16_t codecs = reg_r16(REG_STATESTS);
    /* GPU-Audio-Codecs melden sich teils erst spaeter als die 521us der
     * Spezifikation: im ersten Durchgang bis zu 100 ms geduldig sein
     * (nur im Fehlerfall, ein sofort antwortender Codec kostet nichts). */
    for (int w = 0; codecs == 0 && !hdmi_erlaubt && w < 100; w++) {
        timer_busy_delay_ms(1);
        codecs = reg_r16(REG_STATESTS);
    }
    if (codecs == 0) {
        serial_debug_print("[hda] Kein Codec gemeldet (STATESTS leer).\n");
        v_fail = 4;
        return 0;
    }

    /* ALLE in STATESTS gemeldeten Codec-Adressen der Reihe nach
     * probieren (z.B. ein separater, rein digitaler HDMI-Codec neben
     * dem eigentlichen Analog-Codec) — der erste mit einem brauchbaren
     * Line-Out/Headphone-Pfad gewinnt. Siehe hda.h, "Mehrfach-Codec". */
    int codec_gefunden = 0;
    v_statests = codecs;
    for (uint32_t cad = 0; cad < 15; cad++) {
        if (!(codecs & (1u << cad))) continue;
        if (codec_versuchen(cad)) { codec_gefunden = 1; break; }
    }
    if (!codec_gefunden) {
        serial_debug_print("[hda] Kein Codec mit brauchbarem Line-Out/Headphone-Pfad gefunden.\n");
        v_fail = 5;
        return 0;
    }

    /* Alle Widgets des Pfades ausdruecklich auf D0 (voller Betrieb): Realtek-
     * Codecs (z.B. ALC897) lassen einzelne Widgets nach dem Reset in D3,
     * auch wenn die Funktionsgruppe schon in D0 ist (Linux setzt sie
     * ebenfalls einzeln). Im HDMI-Fall schadet es nicht. */
    for (int pi = 0; pi < hda_pfad_laenge; pi++) {
        codec_verb(codec_adresse, hda_pfad[pi], (VERB_SET_POWER_STATE << 8) | 0);
    }
    timer_busy_delay_ms(10);

    /* Pin einschalten (Ausgang, + Kopfhoerer-Verstaerker falls das der
     * gewaehlte Pin-Typ ist — schadet bei einem reinen Line-Out-Pin
     * nicht, das Bit wird dort schlicht ignoriert). */
    if (hdmi_modus) {
        hdmi_pfad_aktivieren();
    } else {
    codec_verb(codec_adresse, aktiver_pin, (VERB_SET_PIN_WIDGET_CONTROL << 8) | 0xC0);
    /* EAPD/BTL best-effort einschalten, falls das Pin es unterstuetzt —
     * manche Realtek-Codecs bleiben sonst trotz korrektem Pfad stumm.
     * Fehlschlag (Codec kennt den Verb fuer dieses Pin nicht) wird
     * bewusst ignoriert, siehe hda.h. */
    uint32_t pin_caps = get_parameter(codec_adresse, aktiver_pin, PARAM_PIN_CAPS);
    if (pin_caps & (1u << 16)) {
        codec_verb(codec_adresse, aktiver_pin, (VERB_SET_EAPD_BTL << 8) | 0x02);
    }
    }

    codec_verb(codec_adresse, dac_nid, (VERB_SET_STREAM_CHANNEL << 8) | 0x10);   /* Stream 1, Kanal 0 */

    /* Ersten Output-Stream-Deskriptor benutzen (siehe hda.h: nur eine
     * Wiedergabe gleichzeitig, kein Mixer mehrerer Quellen). */
    uint16_t gcap = reg_r16(REG_GCAP);
    uint32_t iss = (gcap >> 8) & 0xF;
    ausgangs_stream_offset = STREAM_REG_BASIS + iss * STREAM_REG_GROESSE;

    if (!bdl) bdl = (struct hda_bdl_eintrag*)dma_alloc(BDL_EINTRAEGE * sizeof(struct hda_bdl_eintrag), 128);
    if (!ring_puffer) ring_puffer = (uint8_t*)dma_alloc(BDL_EINTRAEGE * PUFFER_GROESSE, 4096);
    if (!bdl || !ring_puffer) {
        serial_debug_print("[hda] DMA-Speicher fuer Ringpuffer fehlgeschlagen.\n");
        v_fail = 6;
        return 0;
    }
    memset(ring_puffer, 0, BDL_EINTRAEGE * PUFFER_GROESSE);
    /* Positionspuffer (DPIB): zweite, unabhaengige Fortschrittsanzeige neben
     * LPIB — Linux nutzt ihn auf vielen Controllern; hier vor allem zur
     * Diagnose, falls LPIB auf einem Controller nicht mitlaeuft. */
    if (!posbuf) posbuf = (volatile uint32_t*)dma_alloc(256, 128);
    posbuf_index = iss;
    diag_vendor = dev->vendor_id; diag_device = dev->device_id;
    if (posbuf) {
        memset((void*)posbuf, 0, 256);
        reg_w32(0x74, 0);
        reg_w32(0x70, (uint32_t)dma_phys((const void*)posbuf) | 1u);
    }
    for (int i = 0; i < BDL_EINTRAEGE; i++) {
        bdl[i].adresse_lo = (uint32_t)dma_phys(ring_puffer + (uint32_t)i * PUFFER_GROESSE);
        bdl[i].adresse_hi = 0;
        bdl[i].laenge_bytes = PUFFER_GROESSE;
        bdl[i].flags = 0;
    }
    dma_zurueckschreiben(ring_puffer, BDL_EINTRAEGE * PUFFER_GROESSE);
    dma_zurueckschreiben(bdl, BDL_EINTRAEGE * sizeof(struct hda_bdl_eintrag));

    reg_w32(ausgangs_stream_offset + SD_CTLSTS,
            reg_r32(ausgangs_stream_offset + SD_CTLSTS) | SDCTL_SRST);
    for (int i = 0; i < 1000; i++) {
        if (reg_r32(ausgangs_stream_offset + SD_CTLSTS) & SDCTL_SRST) break;
        io_wait_ersatz();
    }
    reg_w32(ausgangs_stream_offset + SD_CTLSTS,
            reg_r32(ausgangs_stream_offset + SD_CTLSTS) & ~(uint32_t)SDCTL_SRST);
    for (int i = 0; i < 1000; i++) {
        if ((reg_r32(ausgangs_stream_offset + SD_CTLSTS) & SDCTL_SRST) == 0) break;
        io_wait_ersatz();
    }

    reg_w32(ausgangs_stream_offset + SD_BDPL, (uint32_t)dma_phys(bdl));
    reg_w32(ausgangs_stream_offset + SD_BDPU, 0);
    reg_w32(ausgangs_stream_offset + SD_CBL, BDL_EINTRAEGE * PUFFER_GROESSE);
    reg_w16(ausgangs_stream_offset + SD_LVI, (uint16_t)(BDL_EINTRAEGE - 1));
    /* Stream-Nummer im Steuerregister setzen (Bits 20-23) — muss zur
     * SET_CONVERTER_STREAM_CHANNEL-Zuweisung oben passen (Stream 1). */
    reg_w32(ausgangs_stream_offset + SD_CTLSTS,
            (reg_r32(ausgangs_stream_offset + SD_CTLSTS) & ~(0xFu << 20)) | (1u << 20));

    gefunden = 1;
    hda_lautstaerke_setzen(75);

    serial_debug_print("[hda] Pfad gefunden: Codec ");
    serial_put_hex(COM1, codec_adresse, 1);
    serial_debug_print(" DAC-NID ");
    serial_put_hex(COM1, dac_nid, 2);
    serial_debug_print(" -> Pin-NID ");
    serial_put_hex(COM1, aktiver_pin, 2);
    serial_debug_print(" (Pfadlaenge ");
    serial_put_hex(COM1, (uint32_t)hda_pfad_laenge, 1);
    serial_debug_print(")\n");

    /* Prioritaet 2 — schlaegt AC'97 (Prioritaet 1), siehe audio.h:
     * HDA ist der Weg fuer echte Hardware und soll gewinnen, falls
     * (nur in QEMU denkbar) beide Controller gleichzeitig vorhanden
     * waeren. */
    audio_backend_registrieren(2, hdmi_modus ? &hda_hdmi_backend : &hda_backend);
    return 1;
}

static struct pci_device* hda_erfolg_dev = 0;   /* Controller, der zuletzt erfolgreich eingerichtet wurde (Ruhezustand) */
static int hda_controller_versuchen(struct pci_device* dev) {
    int ok = hda_controller_versuchen_innen(dev);
    if (ok) hda_erfolg_dev = dev;
    if (versuch_n < 6) {
        char* z = versuch_text[versuch_n++]; uint32_t i = 0;
        diag_hex(z, &i, dev->vendor_id, 4); diag_wort(z, &i, ":"); diag_hex(z, &i, dev->device_id, 4);
        diag_wort(z, &i, hdmi_erlaubt ? " P2 " : " P1 ");
        if (ok) diag_wort(z, &i, "OK");
        else {
            diag_wort(z, &i, "F"); diag_hex(z, &i, (uint32_t)v_fail, 1);
            if (v_fail == 5) { diag_wort(z, &i, "."); diag_hex(z, &i, (uint32_t)v_grund, 1); }
            if (v_fail == 7) {
                diag_wort(z, &i, " K="); diag_hex(z, &i, v_cmd, 4);
                diag_wort(z, &i, " D"); diag_hex(z, &i, v_pm, 1);
            } else {
                diag_wort(z, &i, " ST="); diag_hex(z, &i, v_statests, 4);
                diag_wort(z, &i, " C="); diag_hex(z, &i, v_codecid, 8);
            }
        }
        z[i] = 0;
    }
    return ok;
}

/* Alle HDA-Controller des Systems durchprobieren — nicht nur den ersten.
 * Sonst blockiert z.B. ein GPU-Audio-Controller (NVIDIA, liegt auf dem
 * niedrigeren PCI-Bus) den eigentlichen Board-Codec dahinter.
 * Durchgang 1: nur analoger Line-Out/Kopfhoerer (wie bisher).
 * Durchgang 2: nur wenn Durchgang 1 nichts fand, auch HDMI/DisplayPort. */
int hda_init(void) {
    versuch_n = 0; hda_gesamt = 0;
    { int a0 = 0; struct pci_device* d0;
      while ((d0 = pci_finde_klasse(HDA_KLASSE, HDA_SUBKLASSE, a0)) != 0) {
          hda_gesamt++;
          int ix = pci_geraet_index(d0); if (ix < 0) break; a0 = ix + 1;
      } }
    for (int durchgang = 0; durchgang < 2; durchgang++) {
        hdmi_erlaubt = durchgang;
        int ab = 0;
        struct pci_device* dev;
        while ((dev = pci_finde_klasse(HDA_KLASSE, HDA_SUBKLASSE, ab)) != 0) {
            if (hda_controller_versuchen(dev)) return 1;
            int idx = pci_geraet_index(dev);
            if (idx < 0) break;
            ab = idx + 1;
        }
    }
    return 0;
}

/* Periodisches, EINFACHES Jack-Sense-Nachpruefen (siehe hda.h) — aus
 * der Hauptschleife aufgerufen (kernel.c), nicht interrupt-getrieben.
 * Prueft alle HDA_JACK_TICK_INTERVALL_TICKS Ticks, ob der aktuell
 * benutzte Pin noch Anschluss meldet; falls nicht, wird unter den
 * bekannten Widgets des Codecs nach einem anderen passenden Pin mit
 * Anschluss gesucht und bei Erfolg dorthin umgeschaltet. */
/* HDMI/DP: Monitor-Presence des aktiven Pins nachpruefen. Erscheint der
 * Monitor (wieder), Pin/Infoframe neu setzen (das Infoframe geht beim
 * Abstecken verloren); meldet ein anderer Pin einen Monitor, dorthin
 * umschalten. Wie beim analogen Pfad: periodisches Nachpruefen, keine
 * Unsolicited Responses. */
static void hdmi_tick(void) {
    uint32_t sense = codec_verb(codec_adresse, aktiver_pin, VERB_GET_PIN_SENSE << 8);
    int praesent = (int)((sense >> 31) & 1);
    if (praesent) {
        if (!hdmi_praesent) {
            hdmi_praesent = 1;
            serial_debug_print("[hda] HDMI/DP: Monitor erkannt, Ausgang neu eingerichtet.\n");
            codec_verb(codec_adresse, aktiver_pin, (VERB_SET_PIN_WIDGET_CONTROL << 8) | 0x40);
            hdmi_infoframe_senden(codec_adresse, aktiver_pin);
        }
        return;
    }
    hdmi_praesent = 0;
    for (int k = 0; k < hdmi_pin_anzahl; k++) {
        uint32_t nid = hdmi_pins[k];
        if (nid == aktiver_pin) continue;
        uint32_t s2 = codec_verb(codec_adresse, nid, VERB_GET_PIN_SENSE << 8);
        if (!((s2 >> 31) & 1)) continue;
        uint32_t neuer_dac = 0;
        uint32_t neuer_pfad[HDA_MAX_PFAD_LAENGE];
        int pl = 0;
        if (!dac_suchen(codec_adresse, nid, 0, &neuer_dac, neuer_pfad, &pl)) continue;

        serial_debug_print("[hda] HDMI/DP: wechsle zu Pin ");
        serial_put_hex(COM1, nid, 2);
        serial_debug_putc('\n');
        aktiver_pin = nid;
        dac_nid = neuer_dac;
        hda_pfad_laenge = pl;
        for (int j = 0; j < pl; j++) hda_pfad[j] = neuer_pfad[j];
        hdmi_praesent = 1;
        hdmi_pfad_aktivieren();
        if (letztes_format) codec_verb(codec_adresse, dac_nid, (0x2 << 16) | letztes_format);
        pfad_anwenden(codec_adresse, hda_pfad, hda_pfad_laenge, aktuelle_lautstaerke);
        return;
    }
}

/* Ausgang auf einen anderen Pin umschalten (Kopfhoerer <-> Lautsprecher). Alter Pin wird stumm, neuer Pfad auf D0,
 * Strom/EAPD/Stream/Format/Lautstaerke wie beim Start. Gibt 1 bei Erfolg, 0 wenn kein DAC-Pfad gefunden wurde. */
static int ausgang_umschalten(uint32_t ziel) {
    uint32_t neuer_dac = 0;
    uint32_t neuer_pfad[HDA_MAX_PFAD_LAENGE];
    int pl = 0;
    if (!dac_suchen(codec_adresse, ziel, 0, &neuer_dac, neuer_pfad, &pl)) return 0;
    serial_debug_print("[hda] Ausgang: wechsle zu Pin ");
    serial_put_hex(COM1, ziel, 2);
    serial_debug_putc('\n');
    codec_verb(codec_adresse, aktiver_pin, (VERB_SET_PIN_WIDGET_CONTROL << 8) | 0x00);   /* alter Ausgang stumm */
    uint32_t pin_caps = get_parameter(codec_adresse, aktiver_pin, PARAM_PIN_CAPS);
    if (pin_caps & (1u << 16)) codec_verb(codec_adresse, aktiver_pin, (VERB_SET_EAPD_BTL << 8) | 0x00);
    if (neuer_dac != dac_nid) codec_verb(codec_adresse, dac_nid, (VERB_SET_STREAM_CHANNEL << 8) | 0x00);
    for (int j = 0; j < pl; j++) codec_verb(codec_adresse, neuer_pfad[j], (VERB_SET_POWER_STATE << 8) | 0);
    codec_verb(codec_adresse, ziel, (VERB_SET_PIN_WIDGET_CONTROL << 8) | (ziel == lautsprecher_pin ? 0x40 : 0xC0));
    if (get_parameter(codec_adresse, ziel, PARAM_PIN_CAPS) & (1u << 16))
        codec_verb(codec_adresse, ziel, (VERB_SET_EAPD_BTL << 8) | 0x02);
    aktiver_pin = ziel;
    dac_nid = neuer_dac;
    hda_pfad_laenge = pl;
    for (int j = 0; j < pl; j++) hda_pfad[j] = neuer_pfad[j];
    codec_verb(codec_adresse, dac_nid, (VERB_SET_STREAM_CHANNEL << 8) | 0x10);
    if (letztes_format) codec_verb(codec_adresse, dac_nid, (0x2 << 16) | letztes_format);
    pfad_anwenden(codec_adresse, hda_pfad, hda_pfad_laenge, aktuelle_lautstaerke);
    return 1;
}

void hda_tick(void) {
    if (!gefunden) return;

    static uint64_t naechste_pruefung = 0;
    uint64_t jetzt = timer_get_ticks();
    if (jetzt < naechste_pruefung) return;
    naechste_pruefung = jetzt + HDA_JACK_TICK_INTERVALL_TICKS;

    if (hdmi_modus) { hdmi_tick(); return; }

    /* Kopfhoerer-Erkennung / Auto-Mute (siehe kopf_pins, lautsprecher_pin) */
    if ((kopf_anzahl > 0 || lautsprecher_pin != 0xFFFFFFFF) && standard_pin != 0xFFFFFFFF) {
        uint32_t ziel = standard_pin;
        if (lautsprecher_pin != 0xFFFFFFFF) {
            /* Buchsen der Reihe nach: erste, die belegt ist (oder keine Erkennung kann), gewinnt; sonst Lautsprecher */
            ziel = lautsprecher_pin;
            for (int i = -1; i < kopf_anzahl; i++) {
                uint32_t nid = (i < 0) ? standard_pin : kopf_pins[i];
                if (!(get_parameter(codec_adresse, nid, PARAM_PIN_CAPS) & (1u << 2))) { ziel = nid; break; }   /* keine Erkennung: immer aktiv */
                codec_verb(codec_adresse, nid, (VERB_SET_POWER_STATE << 8) | 0);
                if ((codec_verb(codec_adresse, nid, VERB_GET_PIN_SENSE << 8) >> 31) & 1) { ziel = nid; break; }
            }
        } else {
            for (int i = 0; i < kopf_anzahl; i++) {
                codec_verb(codec_adresse, kopf_pins[i], (VERB_SET_POWER_STATE << 8) | 0);
                if ((codec_verb(codec_adresse, kopf_pins[i], VERB_GET_PIN_SENSE << 8) >> 31) & 1) { ziel = kopf_pins[i]; break; }
            }
        }
        if (ziel != aktiver_pin && ausgang_umschalten(ziel)) return;
    }

    uint32_t konfig = codec_verb(codec_adresse, aktiver_pin, VERB_GET_CONFIG_DEFAULT << 8);
    uint32_t anschluss = (konfig >> 30) & 0x3;
    if (anschluss != 1) return;   /* noch/wieder angeschlossen — nichts zu tun */

    for (uint32_t i = 0; i < g_w_anzahl; i++) {
        uint32_t nid = g_w_start + i;
        if (nid == aktiver_pin) continue;

        uint32_t caps = get_parameter(codec_adresse, nid, PARAM_AUDIO_WIDGET_CAPS);
        if (((caps >> 20) & 0xF) != WIDGET_TYP_PIN) continue;

        uint32_t k = codec_verb(codec_adresse, nid, VERB_GET_CONFIG_DEFAULT << 8);
        uint32_t geraet = (k >> 20) & 0xF;
        uint32_t neuer_anschluss = (k >> 30) & 0x3;
        if (neuer_anschluss == 1) continue;
        if (geraet != 0x0 && geraet != 0x2) continue;

        uint32_t neuer_dac = 0;
        uint32_t neuer_pfad[HDA_MAX_PFAD_LAENGE];
        int neue_pfad_laenge = 0;
        if (!dac_suchen(codec_adresse, nid, 0, &neuer_dac, neuer_pfad, &neue_pfad_laenge)) continue;

        serial_debug_print("[hda] Jack-Sense: Pin ");
        serial_put_hex(COM1, aktiver_pin, 2);
        serial_debug_print(" nicht mehr angeschlossen, wechsle zu Pin ");
        serial_put_hex(COM1, nid, 2);
        serial_debug_putc('\n');

        codec_verb(codec_adresse, nid, (VERB_SET_PIN_WIDGET_CONTROL << 8) | 0xC0);
        uint32_t pin_caps = get_parameter(codec_adresse, nid, PARAM_PIN_CAPS);
        if (pin_caps & (1u << 16)) {
            codec_verb(codec_adresse, nid, (VERB_SET_EAPD_BTL << 8) | 0x02);
        }
        codec_verb(codec_adresse, neuer_dac, (VERB_SET_STREAM_CHANNEL << 8) | 0x10);

        aktiver_pin = nid;
        dac_nid = neuer_dac;
        hda_pfad_laenge = neue_pfad_laenge;
        for (int j = 0; j < neue_pfad_laenge; j++) hda_pfad[j] = neuer_pfad[j];
        pfad_anwenden(codec_adresse, hda_pfad, hda_pfad_laenge, aktuelle_lautstaerke);
        return;
    }
    /* Kein Ersatz-Pin gefunden — stumm lassen wie bisher, naechster
     * Versuch beim naechsten Tick. */
}


/* ─── Ruhezustand (S3, siehe s3.c) ───────────────────────────────────────────
 * Ruhen: Wiedergabe-Stream anhalten. Wecken: Controller komplett neu aufsetzen (derselbe Weg wie
 * beim Start, die DMA-Bereiche werden wiederverwendet) und die Lautstaerke wiederherstellen. */
void hda_s3_ruhen(void) {
    if (!gefunden) return;
    hda_stream_anhalten();
}

void hda_s3_wecken(void) {
    if (!gefunden || !hda_erfolg_dev) return;
    uint8_t vol = aktuelle_lautstaerke;
    audio_gesperrt = 0;
    if (hda_controller_versuchen(hda_erfolg_dev)) hda_lautstaerke_setzen(vol);
    else serial_debug_print("[hda] S3: Controller nicht wieder eingerichtet.\n");
}
