/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "ac97.h"
#include "pci.h"
#include "dma.h"
#include "io.h"
#include "audio.h"
#include "timer.h"
#include "task.h"
#include "serial.h"
#include "string.h"

/*
 * Siehe ac97.h fuer die Einordnung. Registerlayout nach dem
 * Intel-ICH-AC'97-Standard (derselbe, den QEMUs "-device ac97"
 * emuliert) — zwei getrennte PCI-BARs:
 *   BAR0 = NAM  (Native Audio Mixer)      — Codec-Register, I/O-Space
 *   BAR1 = NABM (Native Audio Bus Master) — DMA-Steuerung, I/O-Space
 */

#define AC97_KLASSE    0x04   /* Multimedia Controller */
#define AC97_SUBKLASSE 0x01   /* Audio Device */

/* ── NAM (Mixer) Register-Offsets ── */
#define NAM_RESET           0x00
#define NAM_MASTER_VOLUME   0x02
#define NAM_PCM_OUT_VOLUME  0x18
#define NAM_EXT_AUDIO_ID    0x28   /* Faehigkeiten, u.a. VRA (Bit 0) */
#define NAM_EXT_AUDIO_CTRL  0x2A   /* VRA einschalten (Bit 0) */
#define NAM_FRONT_DAC_RATE  0x2C   /* nur wirksam, wenn VRA aktiv */

#define EXT_AUDIO_VRA (1u << 0)

/* ── NABM (Bus Master) Register-Offsets — PCM-OUT-Box ── */
#define NABM_PO_BDBAR 0x10   /* 32-Bit: physische Adresse der BDL */
#define NABM_PO_CIV   0x14   /* 8-Bit: Current Index Value (0-31) */
#define NABM_PO_LVI   0x15   /* 8-Bit: Last Valid Index (0-31) */
#define NABM_PO_SR    0x16   /* 16-Bit: Status */
#define NABM_PO_PICB  0x18   /* 16-Bit: Position in Current Buffer */
#define NABM_PO_PIV   0x1A   /* 8-Bit: Prefetched Index Value */
#define NABM_PO_CR    0x1B   /* 8-Bit: Control */
#define NABM_GLOB_CNT 0x2C   /* 32-Bit: globale Kontrolle */
#define NABM_GLOB_STA 0x30   /* 32-Bit: globaler Status */

#define GLOB_CNT_COLD_RESET (1u << 1)   /* 0 = im Reset, 1 = normal betriebsbereit */

#define PO_CR_RPBM  (1u << 0)   /* Run/Pause Bus Master */
#define PO_CR_RR    (1u << 1)   /* Reset Registers (selbstloeschend) */
#define PO_CR_IOCE  (1u << 4)   /* Interrupt On Completion Enable — wir pollen,
                                 * brauchen also keinen Interrupt, lassen das
                                 * Bit trotzdem aus (0), siehe stream_konfigurieren() */

#define PO_SR_DCH   (1u << 0)   /* DMA Controller Halted */

/* 32 Ringpuffer-Eintraege = volle BDL-Tiefe des Controllers, siehe
 * Kommentar in ac97_schreiben() fuer die Fuellstands-Logik. 4 KB pro
 * Puffer (2048 16-Bit-Samples) ist ein ueblicher Kompromiss zwischen
 * Nachfuell-Haeufigkeit und Latenz. */
#define BDL_EINTRAEGE 32
#define PUFFER_GROESSE 4096

struct ac97_bdl_eintrag {
    uint32_t zeiger;    /* physische Adresse, siehe dma_phys() */
    uint16_t laenge;    /* Anzahl 16-Bit-Samples (NICHT Bytes!) */
    uint16_t flags;     /* Bit 15 = IOC, Bit 14 = BUP — beide ungenutzt (Polling) */
} __attribute__((packed));

static uint16_t nam_basis;
static uint16_t nabm_basis;
static int gefunden = 0;

/* Ringpuffer: EIN grosser physisch zusammenhaengender Block (siehe
 * dma_alloc() — Anfragen > 4 KB holen zusammenhaengende Seiten direkt
 * vom PMM), in BDL_EINTRAEGE gleich grosse Scheiben aufgeteilt. Jeder
 * BDL-Eintrag zeigt dauerhaft auf "seine" Scheibe — nachfuellen heisst
 * einfach: die Scheibe neu beschreiben, sobald die Hardware (CIV) sie
 * nicht mehr benutzt. */
static struct ac97_bdl_eintrag* bdl = 0;
static uint8_t* ring_puffer = 0;

static int laeuft = 0;          /* Bus-Master gestartet? */
static int schreib_index = 0;   /* naechste zu befuellende Scheibe (0-31) */

static void     nabm_w32(uint16_t off, uint32_t v) { outl((uint16_t)(nabm_basis + off), v); }
static uint16_t nabm_r16(uint16_t off) { return inw((uint16_t)(nabm_basis + off)); }
static uint8_t  nabm_r8(uint16_t off)  { return inb((uint16_t)(nabm_basis + off)); }
static void     nabm_w8(uint16_t off, uint8_t v)   { outb((uint16_t)(nabm_basis + off), v); }

static uint16_t nam_r16(uint16_t off) { return inw((uint16_t)(nam_basis + off)); }
static void     nam_w16(uint16_t off, uint16_t v) { outw((uint16_t)(nam_basis + off), v); }

static void ac97_lautstaerke_setzen(uint8_t prozent) {
    if (!gefunden) return;
    if (prozent > 100) prozent = 100;

    /* 0% = ausdruecklich stumm schalten (Bit 15), nicht nur maximale
     * Daempfung — manche Codecs sind bei "nur maximale Daempfung"
     * noch minimal hoerbar, "stumm" soll aber wirklich still sein. */
    if (prozent == 0) {
        nam_w16(NAM_MASTER_VOLUME, 0x8000);
        nam_w16(NAM_PCM_OUT_VOLUME, 0x8000);
        return;
    }

    /* Master: 6-Bit-Feld (0=lautest, 63=leisest), PCM-Out: 5-Bit-Feld
     * (0=lautest, 31=leisest) — beide Register gleichzeitig setzen,
     * damit die Lautstaerke unabhaengig davon wirkt, welchen der
     * beiden Pfade der jeweilige Codec tatsaechlich fuer die
     * Kopfhoerer-/Line-Out-Buchse benutzt. */
    uint16_t daempfung_master = (uint16_t)((100 - prozent) * 63 / 100);
    uint16_t daempfung_pcm    = (uint16_t)((100 - prozent) * 31 / 100);
    nam_w16(NAM_MASTER_VOLUME, (uint16_t)((daempfung_master << 8) | daempfung_master));
    nam_w16(NAM_PCM_OUT_VOLUME, (uint16_t)((daempfung_pcm << 8) | daempfung_pcm));
}

static int ac97_stream_konfigurieren(uint32_t sample_rate, uint8_t channels, uint8_t bits) {
    (void)bits;   /* audio.c laesst ohnehin nur 16 durch */

    /* Nur Mono/Stereo — Hardware kennt zwar auch 4/6-Kanal-Modi, aber
     * die brauchen zusaetzliche GLOB_CNT-Bits und zusaetzliche
     * Bus-Master-Boxen, die dieser Treiber nicht anspricht (siehe
     * ac97.h: bewusst nur der einfache Stereo-Pfad). */
    if (channels != 1 && channels != 2) return -1;

    uint16_t faehigkeiten = nam_r16(NAM_EXT_AUDIO_ID);
    if (faehigkeiten & EXT_AUDIO_VRA) {
        nam_w16(NAM_EXT_AUDIO_CTRL, EXT_AUDIO_VRA);
        nam_w16(NAM_FRONT_DAC_RATE, (uint16_t)sample_rate);
        /* Manche Codecs runden die Rate leicht (z.B. 44100 -> 44099) —
         * das ist Herstellerstreuung im Toleranzbereich, kein Fehler
         * unsererseits; wir lesen nicht zurueck und pruefen nicht auf
         * exakte Uebereinstimmung, das waere hier uebergenau. */
    } else if (sample_rate != 48000) {
        /* Kein VRA (Variable Rate Audio) — der native DAC-Takt dieses
         * Codecs ist FEST auf 48000 Hz verdrahtet. Ehrlich ablehnen
         * statt eine 44100-Hz-WAV-Datei einfach zu schnell/langsam
         * abzuspielen (Design-Regel 5) — ein eigener Resampler ist
         * bewusst nicht gebaut (siehe ac97.h/PHASE10_PLAN.md: kein
         * Umfang fuer diese erste Ausbaustufe). */
        return -1;
    }

    /* Ring von vorne beginnen — Kanalzahl kann sich zwischen zwei
     * audio_open()-Aufrufen aendern (Mono-Systemklang gefolgt von
     * Stereo-Musik), also keine alten Restdaten interpretieren. */
    schreib_index = 0;
    laeuft = 0;
    return 0;
}

/* Aktuellen Fuellstand (wie viele Scheiben zwischen Schreib- und
 * Lesezeiger liegen) live aus CIV berechnen, statt selbst mitzuzaehlen
 * — CIV ist die einzige verlaessliche Quelle dafuer, wie weit die
 * Hardware wirklich schon ist. */
static uint32_t belegte_scheiben(void) {
    uint8_t civ = nabm_r8(NABM_PO_CIV) & 0x1F;
    return ((uint32_t)schreib_index - civ) & 0x1F;
}

static int ac97_schreiben(const void* data, uint32_t laenge) {
    const uint8_t* quelle = (const uint8_t*)data;
    uint32_t rest = laenge;

    while (rest > 0) {
        /* Mindestens EINE Scheibe Abstand zum Lesezeiger lassen —
         * klassischer Ringpuffer-Kniff, um "voll" von "leer"
         * unterscheiden zu koennen, wenn beide Zeiger gleich waeren. */
        while (laeuft && belegte_scheiben() >= (BDL_EINTRAEGE - 1)) {
            task_yield();
        }

        uint32_t chunk = (rest < PUFFER_GROESSE) ? rest : PUFFER_GROESSE;
        uint8_t* ziel = ring_puffer + (uint32_t)schreib_index * PUFFER_GROESSE;
        memcpy(ziel, quelle, chunk);
        if (chunk < PUFFER_GROESSE) {
            /* Letzter, unvollstaendiger Block eines Streams — mit
             * Stille auffuellen statt Altdaten der vorherigen Nutzung
             * dieser Scheibe abzuspielen. Kostet ein paar Millisekunden
             * Stille am Stream-Ende, unhoerbar, ehrlich einfacher als
             * eine Scheibe mit variabler Laenge sauber zu behandeln. */
            memset(ziel + chunk, 0, PUFFER_GROESSE - chunk);
        }

        bdl[schreib_index].laenge = (uint16_t)(PUFFER_GROESSE / 2);
        bdl[schreib_index].flags = 0;

        nabm_w8(NABM_PO_LVI, (uint8_t)schreib_index);

        if (!laeuft) {
            nabm_w8(NABM_PO_CR, PO_CR_RPBM);
            laeuft = 1;
        }

        schreib_index = (schreib_index + 1) & 0x1F;
        quelle += chunk;
        rest -= chunk;
    }
    return 0;
}

static void ac97_stille(void) {
    if (!gefunden) return;
    nabm_w8(NABM_PO_CR, 0);   /* RPBM loeschen — Bus-Master stoppt */
    /* Kurz warten, bis DCH (DMA Controller Halted) bestaetigt, dass
     * der Controller wirklich steht, bevor ein evtl. naechster Stream
     * die Register neu konfiguriert. */
    for (int i = 0; i < 1000; i++) {
        if (nabm_r16(NABM_PO_SR) & PO_SR_DCH) break;
        io_wait();
    }
    laeuft = 0;
}

static const struct audio_backend ac97_backend = {
    .name = "AC'97",
    .stream_konfigurieren = ac97_stream_konfigurieren,
    .schreiben = ac97_schreiben,
    .lautstaerke_setzen = ac97_lautstaerke_setzen,
    .stille = ac97_stille,
};

int ac97_init(void) {
    struct pci_device* dev = pci_finde_klasse(AC97_KLASSE, AC97_SUBKLASSE, 0);
    if (!dev) return 0;

    uint32_t bar0 = dev->bar[0];
    uint32_t bar1 = dev->bar[1];
    if (pci_bar_ist_mmio(bar0) || pci_bar_ist_mmio(bar1)) {
        /* AC'97 nutzt laut Standard I/O-Space-BARs — eine MMIO-BAR an
         * dieser Stelle waere ein Geraet, das dieser Treiber nicht
         * kennt. Ehrlich ablehnen statt falsche Adressen anzusprechen. */
        return 0;
    }
    nam_basis = (uint16_t)pci_bar_io_port(bar0);
    nabm_basis = (uint16_t)pci_bar_io_port(bar1);

    pci_bus_mastering_aktivieren(dev);

    /* Cold Reset — ohne dieses Bit antwortet der Codec auf keinerlei
     * Mixer-Register-Zugriffe (bleibt bei 0xFFFF haengen). */
    nabm_w32(NABM_GLOB_CNT, GLOB_CNT_COLD_RESET);
    timer_busy_delay_ms(10);

    /* Codec-Bereitschaft abwarten: NAM_RESET liest nach erfolgreichem
     * Reset die Codec-Faehigkeiten zurueck (ungleich 0xFFFF). QEMUs
     * ac97-Geraet ist praktisch sofort bereit, echte Hardware laut
     * Spezifikation typischerweise binnen ~1ms — grosszuegige 200
     * Versuche a 1ms sind reine Vorsicht. */
    int bereit = 0;
    for (int i = 0; i < 200; i++) {
        if (nam_r16(NAM_RESET) != 0xFFFF) { bereit = 1; break; }
        timer_busy_delay_ms(1);
    }
    if (!bereit) {
        serial_debug_print("[ac97] Codec antwortet nicht nach Reset.\n");
        return 0;
    }

    bdl = (struct ac97_bdl_eintrag*)dma_alloc(
        BDL_EINTRAEGE * sizeof(struct ac97_bdl_eintrag), 8);
    ring_puffer = (uint8_t*)dma_alloc(BDL_EINTRAEGE * PUFFER_GROESSE, 4096);
    if (!bdl || !ring_puffer) {
        serial_debug_print("[ac97] DMA-Speicher fuer Ringpuffer fehlgeschlagen.\n");
        return 0;
    }
    memset(ring_puffer, 0, BDL_EINTRAEGE * PUFFER_GROESSE);

    for (int i = 0; i < BDL_EINTRAEGE; i++) {
        bdl[i].zeiger = (uint32_t)dma_phys(ring_puffer + (uint32_t)i * PUFFER_GROESSE);
        bdl[i].laenge = (uint16_t)(PUFFER_GROESSE / 2);
        bdl[i].flags = 0;
    }

    /* PCM-Out-Box zuruecksetzen, dann die Ringtabelle eintragen.
     * RR (Reset Registers) loescht sich selbst — kurz abwarten. */
    nabm_w8(NABM_PO_CR, PO_CR_RR);
    for (int i = 0; i < 1000; i++) {
        if ((nabm_r8(NABM_PO_CR) & PO_CR_RR) == 0) break;
        io_wait();
    }
    nabm_w32(NABM_PO_BDBAR, (uint32_t)dma_phys(bdl));

    gefunden = 1;
    ac97_lautstaerke_setzen(75);   /* Startwert — audio.c gleicht das
                                    * gleich nach der Registrierung an
                                    * seinen eigenen Stand an, siehe dort */

    serial_debug_print("[ac97] AC'97-Codec gefunden und bereit.\n");

    /* Prioritaet 1 — HDA (falls ebenfalls gefunden) registriert sich
     * mit Prioritaet 2 und gewinnt dann, siehe audio.h. */
    audio_backend_registrieren(1, &ac97_backend);
    return 1;
}
