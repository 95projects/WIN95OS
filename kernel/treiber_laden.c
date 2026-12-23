/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "treiber_laden.h"
#include "w95treiber.h"
#include "crc32.h"
#include "vfs.h"
#include "treiber.h"
#include "heap.h"
#include "mouse.h"
#include "keyboard.h"
#include "blockdev.h"
#include "string.h"
#include "serial.h"
#include "mcdrv.h"
#include "pci.h"
#include "io.h"
#include "timer.h"

/*
 * Siehe treiber_laden.h fuer die Einordnung.
 */

#define TREIBER_ORDNER        "C:\\TREIBER\\"
#define TREIBER_FLAG_DATEI    "C:\\TREIBER.FLAG"
#define TREIBER_MAX_DATEIGROESSE (256u * 1024u)   /* grosszuegig fuer
                                                    * einen einfachen
                                                    * Treiber */
#define TREIBER_MAX_GELADEN        8   /* Klasse 1 (Eingabegeraet) */
#define TREIBER_BLOCK_MAX_GELADEN  4   /* Klasse 2 (Blockgeraet) */
#define TREIBER_MAX_TIEFE          8   /* Sicherheitsgrenze gegen sehr tiefe/
                                        * zirkulaere Baeume, dieselbe Lektion
                                        * wie MANIFEST_MAX_TIEFE in manifest.c.
                                        * Treiber liegen in der Praxis flach
                                        * oder hoechstens in ein paar nach
                                        * Geraeteklasse sortierten Unterordnern —
                                        * 8 ist grosszuegig, kein Fehlerfall,
                                        * einfach eine Grenze, tiefer wird
                                        * schlicht nicht mehr verfolgt */
#define TREIBER_BLOCK_DRIVE_BASIS 16   /* ata.c: 0-3 ATA, 4-7 AHCI,
                                        * 8-11 USB, 12-15 NVMe, eigene
                                        * Blockgeraete-Treiber ab hier
                                        * (siehe ata.h) */

struct geladener_treiber {
    char name[33];
    w95treiber_poll_fn poll;
    struct mcd* vm;        /* != 0: MiniC-Treiber (Klasse 3), poll steht dann in fn_poll */
    int fn_poll;
    int defekt;
};

struct geladener_block_treiber {
    char name[33];
    struct mcd* vm;        /* != 0: MiniC-Treiber (Klasse 3) */
    int fn_lesen, fn_schreiben, defekt;
    int (*sektor_lesen)(uint32_t lba, void* puffer);
    int (*sektor_schreiben)(uint32_t lba, const void* puffer);
    uint32_t sektor_anzahl;
};

static struct geladener_treiber geladene[TREIBER_MAX_GELADEN];
static int geladene_anzahl = 0;

static struct geladener_block_treiber geladene_bloecke[TREIBER_BLOCK_MAX_GELADEN];
static int geladene_bloecke_anzahl = 0;

/* ─── Klasse 3 — MiniC-Treiber (Bytecode in der Ganzzahl-VM, siehe mcdrv.h) ─── */
#define MC_BUDGET_START  3000000u    /* Hauptprogramm und init() */
#define MC_BUDGET_POLL     20000u    /* poll() — laeuft in der Hauptschleife */
#define MC_BUDGET_SEKTOR  300000u    /* ein Sektor lesen/schreiben */

static int64_t mc_host_io(int id, const int64_t* a, int na, const char** fehler) {
    switch (id) {
        case MCD_IO_INB: case MCD_IO_INW: case MCD_IO_INL:
            if (a[0] < 0 || a[0] > 0xFFFF) { *fehler = "Port ausserhalb 0..65535"; return 0; }
            if (id == MCD_IO_INB) return inb((uint16_t)a[0]);
            if (id == MCD_IO_INW) return inw((uint16_t)a[0]);
            return inl((uint16_t)a[0]);
        case MCD_IO_OUTB: case MCD_IO_OUTW: case MCD_IO_OUTL:
            if (a[0] < 0 || a[0] > 0xFFFF) { *fehler = "Port ausserhalb 0..65535"; return 0; }
            if (id == MCD_IO_OUTB) outb((uint16_t)a[0], (uint8_t)a[1]);
            else if (id == MCD_IO_OUTW) outw((uint16_t)a[0], (uint16_t)a[1]);
            else outl((uint16_t)a[0], (uint32_t)a[1]);
            return 0;
        case MCD_IO_PCIR: case MCD_IO_PCIW:
            if (a[0] < 0 || a[0] > 255 || a[1] < 0 || a[1] > 31 || a[2] < 0 || a[2] > 7 || a[3] < 0 || a[3] > 252 || (a[3] & 3)) {
                *fehler = "PCI-Adresse ungueltig (Bus 0-255, Geraet 0-31, Funktion 0-7, Offset 0-252, durch 4 teilbar)"; return 0;
            }
            if (id == MCD_IO_PCIR) return pci_read32((uint8_t)a[0], (uint8_t)a[1], (uint8_t)a[2], (uint8_t)a[3]);
            pci_write32((uint8_t)a[0], (uint8_t)a[1], (uint8_t)a[2], (uint8_t)a[3], (uint32_t)a[4]);
            return 0;
        case MCD_IO_MAUS: {
            int64_t dx = a[0], dy = a[1];
            if (dx < -2000) { dx = -2000; }
            if (dx > 2000) { dx = 2000; }
            if (dy < -2000) { dy = -2000; }
            if (dy > 2000) { dy = 2000; }
            mouse_inject((int32_t)dx, (int32_t)dy, (uint8_t)(a[2] & 7));
            return 0;
        }
        case MCD_IO_TASTE:
            if (a[0] < 1 || a[0] > 255) { *fehler = "taste_senden: Zeichen von 1 bis 255 erwartet"; return 0; }
            keyboard_inject_char((char)a[0]);
            return 0;
        default: *fehler = "Unbekannte Treiberfunktion"; return 0;
    }
    (void)na;
}
static void mc_host_log(const char* zeile, int n) {
    serial_debug_print("[mc-treiber] ");
    for (int i = 0; i < n; i++) serial_debug_putc(zeile[i]);
    serial_debug_putc('\n');
}
static uint64_t mc_host_ms(void) { return timer_get_ticks() * 10; }
static void* mc_host_alloc(size_t n) { void* p = kmalloc(n); if (p) memset(p, 0, n); return p; }
static const struct mcd_host mc_host = { mc_host_io, mc_host_log, mc_host_ms, mc_host_alloc };

static void mc_fehler_melden(const char* name, const char* version, const char* text, int zeile) {
    char info[48]; int p = 0;
    const char* pre = "MiniC: ";
    while (pre[p] && p < 40) { info[p] = pre[p]; p++; }
    for (int i = 0; text[i] && p < 40; i++) info[p++] = text[i];
    if (zeile > 0 && p < 36) {
        const char* z = " (Z."; for (int i = 0; z[i]; i++) info[p++] = z[i];
        char t[12]; int l = 0; int v = zeile; while (v) { t[l++] = (char)('0' + v % 10); v /= 10; }
        while (l) info[p++] = t[--l];
        info[p++] = ')';
    }
    info[p] = 0;
    serial_debug_print("[treiber] "); serial_debug_print(name); serial_debug_print(": "); serial_debug_print(info); serial_debug_putc('\n');
    treiber_eintragen(name, version, info, TR_FEHLER, TK_EIGENE_TREIBER);
}

static void mc_defekt_melden(const char* name, struct mcd* vm) {
    char info[48]; int p = 0;
    const char* pre = "MiniC: "; while (pre[p]) { info[p] = pre[p]; p++; }
    const char* e = mcd_fehler(vm);
    for (int i = 0; e[i] && p < 46; i++) info[p++] = e[i];
    info[p] = 0;
    serial_debug_print("[treiber] "); serial_debug_print(name); serial_debug_print(" gestoppt: "); serial_debug_print(e); serial_debug_putc('\n');
    treiber_aktualisieren(name, info, TR_FEHLER);
}

static int minic_block_zugriff(struct geladener_block_treiber* t, uint32_t lba, uint32_t count, void* buf, int lesen) {
    if (t->defekt) return -1;
    uint8_t* b = (uint8_t*)buf;
    for (uint32_t i = 0; i < count; i++) {
        int64_t arg = (int64_t)(lba + i), ret = 0;
        int r = mcd_aufruf(t->vm, lesen ? t->fn_lesen : t->fn_schreiben, &arg, 1, b + i * 512u, 512, lesen, MC_BUDGET_SEKTOR, &ret);
        if (r != 0) { t->defekt = 1; mc_defekt_melden(t->name, t->vm); return -1; }
        if (ret != 0) return -1;
    }
    return 0;
}

/* Gibt 0 zurueck (der Treiber ist strukturell ein Treiber und wurde eingetragen), auch wenn er sich als
 * fehlerhaft herausstellt — Fehler stehen dann im Geraete-Manager. */
static int minic_treiber_laden(const uint8_t* daten, uint32_t laenge, const char* name, const char* version) {
    const char* fe = 0;
    struct mcd* vm = mcd_laden(daten, laenge, &mc_host, &fe);
    if (!vm) { mc_fehler_melden(name, version, fe ? fe : "Bytecode ungueltig", 0); return 0; }
    if (mcd_start(vm, MC_BUDGET_START) != 0) { mc_fehler_melden(name, version, mcd_fehler(vm), mcd_fehler_zeile(vm)); return 0; }

    int f_init = mcd_funktion(vm, "init", 0);
    int f_poll = mcd_funktion(vm, "poll", 0);
    int f_lesen = mcd_funktion(vm, "sektor_lesen", 2), f_schr = mcd_funktion(vm, "sektor_schreiben", 2), f_anz = mcd_funktion(vm, "sektoren", 0);
    if (f_init < 0) { mc_fehler_melden(name, version, "Funktion init() fehlt", 0); return 0; }
    int eingabe = f_poll >= 0, block = (f_lesen >= 0 || f_schr >= 0 || f_anz >= 0);
    if (eingabe && block) { mc_fehler_melden(name, version, "poll() und sektor_*() zusammen nicht moeglich", 0); return 0; }
    if (!eingabe && !(f_lesen >= 0 && f_schr >= 0 && f_anz >= 0)) {
        mc_fehler_melden(name, version, "poll() oder sektoren/sektor_lesen/schreiben fehlt", 0); return 0;
    }

    int64_t ret = 0;
    if (mcd_aufruf(vm, f_init, 0, 0, 0, 0, 0, MC_BUDGET_START, &ret) != 0) { mc_fehler_melden(name, version, mcd_fehler(vm), mcd_fehler_zeile(vm)); return 0; }
    mcd_festlegen(vm);
    if (ret != 0) { treiber_eintragen(name, version, "MiniC, kein Geraet gefunden", TR_KEIN_GERAET, TK_EIGENE_TREIBER); return 0; }

    if (eingabe) {
        if (geladene_anzahl >= TREIBER_MAX_GELADEN) { mc_fehler_melden(name, version, "zu viele eigene Treiber", 0); return 0; }
        struct geladener_treiber* g = &geladene[geladene_anzahl++];
        memcpy(g->name, name, 33); g->poll = 0; g->vm = vm; g->fn_poll = f_poll; g->defekt = 0;
        treiber_eintragen(name, version, mcd_letzte_meldung(vm)[0] ? mcd_letzte_meldung(vm) : "MiniC-Treiber", TR_LAEUFT, TK_EIGENE_TREIBER);
        return 0;
    }

    int64_t sek = 0;
    if (mcd_aufruf(vm, f_anz, 0, 0, 0, 0, 0, MC_BUDGET_START, &sek) != 0) { mc_fehler_melden(name, version, mcd_fehler(vm), mcd_fehler_zeile(vm)); return 0; }
    if (sek <= 0 || sek > 0x7FFFFFFF) { mc_fehler_melden(name, version, "sektoren() liefert keine gueltige Zahl", 0); return 0; }
    if (geladene_bloecke_anzahl >= TREIBER_BLOCK_MAX_GELADEN) { mc_fehler_melden(name, version, "keine freie Laufwerksnummer mehr", 0); return 0; }

    int platz = geladene_bloecke_anzahl++;
    struct geladener_block_treiber* t = &geladene_bloecke[platz];
    memcpy(t->name, name, 33);
    t->vm = vm; t->fn_lesen = f_lesen; t->fn_schreiben = f_schr; t->defekt = 0;
    t->sektor_lesen = 0; t->sektor_schreiben = 0; t->sektor_anzahl = (uint32_t)sek;
    int ata_drive = TREIBER_BLOCK_DRIVE_BASIS + platz;
    blockdev_registrieren(name, (uint32_t)sek, 512, ata_drive);
    for (char buchstabe = 'D'; buchstabe <= 'Z'; buchstabe++) {
        if (vfs_laufwerk_gemountet(buchstabe)) continue;
        vfs_laufwerk_mounten(buchstabe, ata_drive, 0);
        break;
    }
    treiber_eintragen(name, version, "MiniC-Treiber (Blockgeraet)", TR_LAEUFT, TK_EIGENE_TREIBER);
    return 0;
}

int treiber_eigene_fuer_naechsten_start_aktivieren(void) {
    /* Ordner anlegen, falls noch nicht vorhanden — ohne das gaebe
     * es nirgends einen erkennbaren Ort, wo man eine Treiberdatei
     * ueberhaupt ablegen koennte (treiber_verzeichnis_laden()
     * behandelt einen fehlenden Ordner zwar sauber als "nichts zu
     * tun", aber das hilft niemandem, der den Ordner erst noch
     * finden/anlegen muesste). Fehlschlag hier bewusst ignoriert:
     * existiert der Ordner schon, ist das kein Problem; existiert
     * er aus einem anderen Grund nicht (z.B. kein Schreibzugriff),
     * zeigt sich das ohnehin beim naechsten Boot ueber
     * treiber_verzeichnis_laden(). */
    vfs_mkdir("C:\\TREIBER");
    return vfs_create(TREIBER_FLAG_DATEI);
}

void treiber_eigene_fuer_naechsten_start_deaktivieren(void) {
    if (vfs_exists(TREIBER_FLAG_DATEI)) vfs_delete(TREIBER_FLAG_DATEI);
}

int treiber_eigene_fuer_naechsten_start_aktiv(void) {
    return vfs_exists(TREIBER_FLAG_DATEI);
}

/* Ein-Boot-Schalter pruefen — siehe PHASE8_6_PLAN.md Abschnitt 7:
 * gilt NUR fuer den naechsten einzelnen Boot-Vorgang. Die Flag-Datei
 * wird deshalb SOFORT geloescht, egal was zurueckgegeben wird — ohne
 * das haette ein missglueckter Testlauf (Kernel-Absturz durch einen
 * fehlerhaften eigenen Treiber) den Schalter dauerhaft auf "an"
 * stehen lassen, und jeder weitere Neustart waere in denselben
 * Absturz gelaufen, ohne Weg zurueck zu einem funktionierenden
 * System (siehe Abschnitt 2/7 — genau das Bootstrapping-Problem, das
 * die Pro-Boot-Bestaetigung verhindern soll). */
static int treiber_eigene_laden_erlaubt(void) {
    if (!vfs_exists(TREIBER_FLAG_DATEI)) return 0;
    vfs_delete(TREIBER_FLAG_DATEI);
    return 1;
}

/* ─── Klasse 2 (Blockgeraet) — Dispatch-Ziel fuer ata.c ───
 * Genau dasselbe Anschluss-Muster wie ahci.c/nvme.c/usb_msc.c: eigene
 * Laufwerksnummern ab TREIBER_BLOCK_DRIVE_BASIS, ata_read_sectors()/
 * ata_write_sectors() reichen dorthin weiter. */
int treiber_block_device_present(int drive) {
    int idx = drive - TREIBER_BLOCK_DRIVE_BASIS;
    return (idx >= 0 && idx < geladene_bloecke_anzahl);
}

int treiber_block_read_sectors(int drive, uint32_t lba, uint32_t count, void* buf) {
    int idx = drive - TREIBER_BLOCK_DRIVE_BASIS;
    if (idx < 0 || idx >= geladene_bloecke_anzahl) return -1;
    struct geladener_block_treiber* t = &geladene_bloecke[idx];
    if (t->vm) return minic_block_zugriff(t, lba, count, buf, 1);

    /* Der Treiber kennt nur EINEN Sektor pro Aufruf (siehe
     * w95treiber.h — bewusst so einfach gehalten fuer die erste
     * Ausbaustufe von Klasse 2) — hier sektorweise durchgehen, statt
     * das vom Treiberautor selbst verlangen zu muessen. */
    uint8_t* ziel = (uint8_t*)buf;
    for (uint32_t i = 0; i < count; i++) {
        if (t->sektor_lesen(lba + i, ziel + i * 512u) != 0) return -1;
    }
    return 0;
}

int treiber_block_write_sectors(int drive, uint32_t lba, uint32_t count, const void* buf) {
    int idx = drive - TREIBER_BLOCK_DRIVE_BASIS;
    if (idx < 0 || idx >= geladene_bloecke_anzahl) return -1;
    struct geladener_block_treiber* t = &geladene_bloecke[idx];
    if (t->vm) return minic_block_zugriff(t, lba, count, (void*)buf, 0);

    const uint8_t* quelle = (const uint8_t*)buf;
    for (uint32_t i = 0; i < count; i++) {
        if (t->sektor_schreiben(lba + i, quelle + i * 512u) != 0) return -1;
    }
    return 0;
}

/* Eine einzelne Datei als Treiber pruefen und laden. Gibt 0 zurueck,
 * wenn die Datei strukturell gueltig war (unabhaengig davon, ob das
 * Geraet selbst gefunden wurde — siehe w95treiber.h), -1 bei einer
 * strukturell ungueltigen Datei (falscher Kopf/ABI/Klasse/Pruefsumme).
 * Traegt im Erfolgsfall selbst bei treiber_eintragen() ein — der
 * Aufrufer kuemmert sich nur um den -1-Fall (siehe
 * treiber_verzeichnis_laden()). */
static int einzelnen_treiber_laden(const char* voller_pfad, const char* anzeigename) {
    int fd = vfs_open(voller_pfad);
    if (fd < 0) return -1;

    struct w95treiber_header header;
    int n = vfs_read(fd, &header, sizeof(header));
    if (n != (int)sizeof(header)) { vfs_close(fd); return -1; }

    if (memcmp(header.magic, W95TREIBER_MAGIC, 7) != 0) { vfs_close(fd); return -1; }
    if (header.abi_version != W95TREIBER_ABI_VERSION) { vfs_close(fd); return -1; }
    /* Unbekannte Klassen werden sauber abgelehnt, nicht als
     * Absturzrisiko behandelt. */
    if (header.geraeteklasse != TREIBERKLASSE_EINGABE &&
        header.geraeteklasse != TREIBERKLASSE_BLOCK &&
        header.geraeteklasse != TREIBERKLASSE_MINIC) {
        vfs_close(fd);
        return -1;
    }

    struct vfs_dirent info;
    if (vfs_stat(voller_pfad, &info) != 0) { vfs_close(fd); return -1; }
    if (info.size <= sizeof(header) || info.size > TREIBER_MAX_DATEIGROESSE) {
        vfs_close(fd);
        return -1;
    }
    uint32_t rest_groesse = info.size - (uint32_t)sizeof(header);

    /* Ausfuehrbarer Bereich fuer den Treiber-Code — Kernel-Heap-
     * Speicher ist bereits ausfuehrbar (NX wird nur fuer Userspace-
     * ELF-Segmente gesetzt, siehe elf.c), kein gesondertes Mapping
     * noetig. */
    uint8_t* puffer = (uint8_t*)kmalloc(rest_groesse);
    if (!puffer) { vfs_close(fd); return -1; }

    n = vfs_read(fd, puffer, rest_groesse);
    vfs_close(fd);
    if (n != (int)rest_groesse) return -1;

    uint32_t echte_crc = crc32_berechnen(puffer, rest_groesse);
    if (echte_crc != header.crc32) {
        serial_debug_print("[treiber] Pruefsumme stimmt nicht: ");
        serial_debug_print(anzeigename);
        serial_debug_putc('\n');
        return -1;
    }

    if (header.einstiegspunkt >= rest_groesse) return -1;

    /* Relocation-Tabelle anwenden — siehe w95treiber.h fuer die
     * genaue Bedeutung eines Eintrags. Muss VOR dem ersten Aufruf des
     * Treibers passieren, sonst wuerden eigene globale Daten/
     * Selbstreferenzen noch die (falsche) Adresse "als ob an 0
     * gelinkt" zeigen. 0 Eintraege ist ausdruecklich erlaubt (siehe
     * Header-Kommentar) — ein reiner Testtreiber ohne eigene
     * globale Daten braucht keine. Gilt fuer BEIDE Geraeteklassen
     * gleichermassen, deshalb hier vor der Klassen-Weiche. */
    if (header.geraeteklasse == TREIBERKLASSE_MINIC && header.reloc_anzahl != 0) return -1;
    if (header.reloc_anzahl > 0) {
        if (header.reloc_tabelle_offset >= rest_groesse) return -1;
        uint32_t tabelle_bytes = header.reloc_anzahl * (uint32_t)sizeof(struct w95treiber_reloc_eintrag);
        if (header.reloc_tabelle_offset + tabelle_bytes > rest_groesse) return -1;

        const struct w95treiber_reloc_eintrag* tabelle =
            (const struct w95treiber_reloc_eintrag*)(puffer + header.reloc_tabelle_offset);

        for (uint32_t i = 0; i < header.reloc_anzahl; i++) {
            uint32_t off = tabelle[i].offset;
            /* +8 statt nur off < rest_groesse: an dieser Stelle steht
             * ein VOLLER 8-Byte-Wert, der muss komplett im Blob
             * liegen, nicht nur sein erstes Byte. */
            if (off + 8 > rest_groesse) return -1;

            uint64_t* ziel = (uint64_t*)(puffer + off);
            *ziel += (uint64_t)(uintptr_t)puffer;
        }
    }

    /* Name/Version sind im Header ohne GARANTIERTE Nullterminierung
     * (ein Treiberautor koennte alle 32/16 Byte ausnutzen) — sauber
     * abschneiden, bevor sie an treiber_eintragen() (erwartet eine
     * C-Zeichenkette) weitergereicht werden. */
    char name_null[33];
    memcpy(name_null, header.name, 32);
    name_null[32] = 0;
    char version_null[17];
    memcpy(version_null, header.version, 16);
    version_null[16] = 0;

    if (header.geraeteklasse == TREIBERKLASSE_MINIC) {
        int r = minic_treiber_laden(puffer, rest_groesse, name_null, version_null);
        kfree(puffer);       /* die VM hat sich den Bytecode kopiert */
        return r;
    }

    if (header.geraeteklasse == TREIBERKLASSE_EINGABE) {
        w95treiber_init_fn init_fn =
            (w95treiber_init_fn)(void*)(puffer + header.einstiegspunkt);

        static const struct w95treiber_eingabe_funktionen kernel_funktionen = {
            .mouse_inject = mouse_inject,
            .keyboard_inject_char = keyboard_inject_char,
        };

        w95treiber_poll_fn poll = 0;
        int ergebnis = init_fn(&kernel_funktionen, &poll);

        if (ergebnis != 0) {
            treiber_eintragen(name_null, version_null,
                              "eigener Treiber, kein Geraet gefunden", TR_KEIN_GERAET, TK_EIGENE_TREIBER);
            return 0;
        }

        if (poll && geladene_anzahl < TREIBER_MAX_GELADEN) {
            memcpy(geladene[geladene_anzahl].name, name_null, 33);
            geladene[geladene_anzahl].poll = poll;
            geladene[geladene_anzahl].vm = 0; geladene[geladene_anzahl].defekt = 0;
            geladene_anzahl++;
        }

        treiber_eintragen(name_null, version_null, "eigener Treiber", TR_LAEUFT, TK_EIGENE_TREIBER);
        return 0;
    }

    /* ─── Klasse 2 — Blockgeraet ─── */
    w95treiber_block_init_fn init_fn =
        (w95treiber_block_init_fn)(void*)(puffer + header.einstiegspunkt);

    static const struct w95treiber_block_funktionen kernel_funktionen = { .reserviert = 0 };
    struct w95treiber_block_geraet geraet;
    memset(&geraet, 0, sizeof(geraet));

    int ergebnis = init_fn(&kernel_funktionen, &geraet);

    if (ergebnis != 0) {
        treiber_eintragen(name_null, version_null,
                          "eigener Treiber, kein Geraet gefunden", TR_KEIN_GERAET, TK_EIGENE_TREIBER);
        return 0;
    }
    if (!geraet.sektor_lesen || !geraet.sektor_schreiben || geraet.sektor_anzahl == 0) {
        /* Strukturell ein gueltiger Treiber, aber meldet sich als
         * "Erfolg" ohne vollstaendige Angaben — behandeln wir wie
         * einen Ladefehler, nicht wie ein normales "kein Geraet",
         * denn ergebnis==0 heisst laut ABI ausdruecklich "Geraet da". */
        treiber_eintragen(name_null, version_null,
                          "eigener Treiber meldet unvollstaendige Angaben", TR_FEHLER, TK_EIGENE_TREIBER);
        return 0;
    }

    if (geladene_bloecke_anzahl >= TREIBER_BLOCK_MAX_GELADEN) {
        treiber_eintragen(name_null, version_null,
                          "eigener Treiber, keine freie Laufwerksnummer mehr", TR_FEHLER, TK_EIGENE_TREIBER);
        return 0;
    }

    int platz = geladene_bloecke_anzahl++;
    memcpy(geladene_bloecke[platz].name, name_null, 33);
    geladene_bloecke[platz].vm = 0; geladene_bloecke[platz].defekt = 0;
    geladene_bloecke[platz].sektor_lesen = geraet.sektor_lesen;
    geladene_bloecke[platz].sektor_schreiben = geraet.sektor_schreiben;
    geladene_bloecke[platz].sektor_anzahl = geraet.sektor_anzahl;

    int ata_drive = TREIBER_BLOCK_DRIVE_BASIS + platz;
    blockdev_registrieren(name_null, geraet.sektor_anzahl, 512, ata_drive);

    /* Wie bei USB-Massenspeicher: als naechsten freien Laufwerks-
     * buchstaben ab D: einhaengen (LBA 0, "Superfloppy"-Annahme, kein
     * Partitionstabellen-Parsing — siehe usb_msc.c fuer denselben
     * Ansatz und dieselbe Einschraenkung). Schlaegt das Mounten fehl
     * (z.B. kein FAT32 drauf), bleibt der Sektorzugriff trotzdem
     * ueber den Geraete-Manager/blockdev-Eintrag sichtbar. */
    for (char buchstabe = 'D'; buchstabe <= 'Z'; buchstabe++) {
        if (vfs_laufwerk_gemountet(buchstabe)) continue;
        vfs_laufwerk_mounten(buchstabe, ata_drive, 0);
        break;
    }

    treiber_eintragen(name_null, version_null, "eigener Treiber (Blockgeraet)", TR_LAEUFT, TK_EIGENE_TREIBER);
    return 0;
}

/* Rekursiv durch C:\TREIBER\ (und Unterordner) gehen — seit dem
 * Nachtrag zu PHASE8_6_PLAN.md Abschnitt 9 (offener Punkt: Unterordner-
 * Unterstuetzung) unterstuetzt, z.B. um eigene Treiber nach
 * Geraeteklasse in Unterordnern zu sortieren. Jede gefundene DATEI wird
 * wie zuvor einzeln geprueft/geladen, unabhaengig davon, in welchem
 * Unterordner sie liegt — der Anzeigename im Geraete-Manager bleibt
 * bewusst der reine Dateiname (entry.name), nicht der volle Pfad, das
 * reicht fuer die Unterscheidung und bleibt kurz genug fuer die feste
 * Namensspalte dort. */
static void treiber_ordner_durchsuchen(const char* voller_ordner_pfad, int tiefe) {
    if (tiefe > TREIBER_MAX_TIEFE) return;   /* siehe TREIBER_MAX_TIEFE —
        * kein Nutzer-ausgeloester Vorgang, der "scheitern" koennte,
        * einfach eine stille Sicherheitsgrenze, kein Fall fuer
        * Design-Regel 5 */

    int dh = vfs_opendir(voller_ordner_pfad);
    if (dh < 0) return;   /* Ordner existiert nicht — nichts zu tun, kein Fehler */

    struct vfs_dirent entry;
    while (vfs_readdir(dh, &entry) == 0) {
        if (strcmp(entry.name, ".") == 0 || strcmp(entry.name, "..") == 0) continue;

        char voller_pfad[280];
        int plen = strlen(voller_ordner_pfad);
        int nlen = strlen(entry.name);
        if (plen + 1 + nlen >= (int)sizeof(voller_pfad)) continue;
        memcpy(voller_pfad, voller_ordner_pfad, (uint32_t)plen);
        int p = plen;
        if (voller_pfad[p - 1] != '\\') voller_pfad[p++] = '\\';
        memcpy(voller_pfad + p, entry.name, (uint32_t)nlen);
        voller_pfad[p + nlen] = 0;

        if (entry.attributes & VFS_ATTR_DIRECTORY) {
            treiber_ordner_durchsuchen(voller_pfad, tiefe + 1);
            continue;
        }

        if (einzelnen_treiber_laden(voller_pfad, entry.name) != 0) {
            /* Ergebnis IMMER sichtbar machen, auch bei Ablehnung —
             * siehe PHASE8_6_PLAN.md Abschnitt 3 (Tabelle): niemals
             * stillschweigend ignorieren. */
            treiber_eintragen(entry.name, "?",
                              "ungueltige Treiberdatei (Kopf/ABI/Klasse/Pruefsumme)",
                              TR_FEHLER, TK_EIGENE_TREIBER);
        }
    }
    vfs_closedir(dh);
}

void treiber_verzeichnis_laden(void) {
    geladene_anzahl = 0;
    geladene_bloecke_anzahl = 0;

    if (!treiber_eigene_laden_erlaubt()) return;

    treiber_ordner_durchsuchen(TREIBER_ORDNER, 0);
}

void treiber_eigene_poll(void) {
    for (int i = 0; i < geladene_anzahl; i++) {
        struct geladener_treiber* g = &geladene[i];
        if (!g->vm) { g->poll(); continue; }
        if (g->defekt) continue;
        int64_t ret = 0;
        if (mcd_aufruf(g->vm, g->fn_poll, 0, 0, 0, 0, 0, MC_BUDGET_POLL, &ret) != 0) {
            g->defekt = 1;
            mc_defekt_melden(g->name, g->vm);
        }
    }
}
