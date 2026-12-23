/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "gpt.h"
#include "ata.h"
#include "crc32.h"
#include "string.h"
#include "serial.h"
#include "konten.h"
#include "blockdev.h"

/*
 * Siehe gpt.h fuer die Einordnung. Ab Schritt 5 (PHASE9_PLAN.md
 * Abschnitt 3+4) auch Schreiben — siehe gpt_schreiben() am Ende der
 * Datei.
 */

/* Nov 2026: Die Tabelle steht in ECHTEN Sektoren des Datentraegers (512 Byte, bei "4Kn"-Platten 4096 Byte): Kopf in
 * Sektor 1, alle LBA-Felder in dieser Einheit. Nach aussen (gpt_platte, gpt_write_partition, Aufrufer) rechnet diese
 * Datei immer in 512-Byte-Einheiten - wie ata_read_sectors(). g_ss/g_f gelten fuer den gerade bearbeiteten Datentraeger. */
#define GPT_MAX_SEKTOR 4096u
#define GPT_SEKTORGROESSE g_ss
static uint32_t g_ss = 512, g_f = 1;
static void ss_setzen(int drive) {
    uint32_t n = blockdev_nativ_sektor(drive);
    if (n < 512 || n > GPT_MAX_SEKTOR || n % 512) n = 512;
    g_ss = n; g_f = n / 512u;
}
static int n_lesen(int drive, uint64_t nlba, uint32_t n, void* buf) { return ata_read_sectors(drive, nlba * g_f, n * g_f, buf); }
static int n_schreiben(int drive, uint64_t nlba, uint32_t n, const void* buf) { return ata_write_sectors(drive, nlba * g_f, n * g_f, buf); }
#define GPT_SIGNATUR "EFI PART"

/* On-Disk-Layout des GPT-Headers (UEFI-Spezifikation 5.3.2), exakt
 * 92 Byte gueltige Felder + Rest bis Sektorende reserviert/ungenutzt —
 * wir lesen nur einen ganzen 512-Byte-Sektor und werten die ersten
 * 92 Byte davon aus. */
struct gpt_header_roh {
    char     signatur[8];               /* "EFI PART" */
    uint32_t revision;
    uint32_t header_groesse;
    uint32_t header_crc32;
    uint32_t reserviert;
    uint64_t eigene_lba;
    uint64_t alternative_lba;
    uint64_t erster_nutzbarer_lba;
    uint64_t letzter_nutzbarer_lba;
    uint8_t  disk_guid[16];
    uint64_t eintrag_array_lba;
    uint32_t eintrag_anzahl;
    uint32_t eintrag_groesse;
    uint32_t eintrag_array_crc32;
} __attribute__((packed));

/* On-Disk-Layout eines Partitionseintrags (UEFI-Spezifikation 5.3.3),
 * Standardgroesse 128 Byte (eintrag_groesse im Header kann theoretisch
 * abweichen, siehe gpt_lesen()). */
struct gpt_eintrag_roh {
    uint8_t  typ_guid[16];
    uint8_t  eindeutige_guid[16];
    uint64_t start_lba;
    uint64_t end_lba;
    uint64_t attribute;
    uint8_t  name_utf16[72];   /* 36 UTF-16LE-Zeichen als Rohbytes, siehe
                               * name_vereinfachen() fuer den Grund */
} __attribute__((packed));

/*
 * Bekannte Partitions-Typ-GUIDs, siehe PHASE9_PLAN.md Abschnitt 3.
 * Bereits in der On-Disk-Byte-Reihenfolge (gemischt-endian, siehe
 * gpt.h) — die Umrechnung aus der ueblichen Text-Schreibweise steht
 * direkt daneben, damit sie nachvollziehbar/nachpruefbar ist.
 */

/* C12A7328-F81F-11D2-BA4B-00A0C93EC93B (EFI System Partition) */
static const uint8_t GPT_GUID_ESP[16] = {
    0x28, 0x73, 0x2A, 0xC1,   /* C12A7328, little-endian */
    0x1F, 0xF8,               /* F81F, little-endian */
    0xD2, 0x11,               /* 11D2, little-endian */
    0xBA, 0x4B,               /* BA4B, unveraendert */
    0x00, 0xA0, 0xC9, 0x3E, 0xC9, 0x3B   /* 00A0C93EC93B, unveraendert */
};

/* EBD0A0A2-B9E5-4433-87C0-68B6B72699C7 (Microsoft Basic Data) */
static const uint8_t GPT_GUID_MS_BASIC_DATA[16] = {
    0xA2, 0xA0, 0xD0, 0xEB,
    0xE5, 0xB9,
    0x33, 0x44,
    0x87, 0xC0,
    0x68, 0xB6, 0xB7, 0x26, 0x99, 0xC7
};

/* E3C9E316-0B5C-4DB8-817D-F92DF00215AE (Microsoft Reserved) */
static const uint8_t GPT_GUID_MS_RESERVIERT[16] = {
    0x16, 0xE3, 0xC9, 0xE3,
    0x5C, 0x0B,
    0xB8, 0x4D,
    0x81, 0x7D,
    0xF9, 0x2D, 0xF0, 0x02, 0x15, 0xAE
};

/* DE94BBA4-06D1-4D40-A16A-BFD50179D6AC (Windows Recovery) */
static const uint8_t GPT_GUID_WIEDERHERSTELLUNG[16] = {
    0xA4, 0xBB, 0x94, 0xDE,
    0xD1, 0x06,
    0x40, 0x4D,
    0xA1, 0x6A,
    0xBF, 0xD5, 0x01, 0x79, 0xD6, 0xAC
};

/* 0FC63DAF-8483-4772-8E79-3D69D8477DE4 (Linux-Dateisystem) */
static const uint8_t GPT_GUID_LINUX[16] = {
    0xAF, 0x3D, 0xC6, 0x0F,
    0x83, 0x84,
    0x72, 0x47,
    0x8E, 0x79,
    0x3D, 0x69, 0xD8, 0x47, 0x7D, 0xE4
};

/* 0657FD6D-A4AB-43C4-84E5-0933C84B4F4F (Linux-Auslagerung/Swap) */
static const uint8_t GPT_GUID_LINUX_SWAP[16] = {
    0x6D, 0xFD, 0x57, 0x06,
    0xAB, 0xA4,
    0xC4, 0x43,
    0x84, 0xE5,
    0x09, 0x33, 0xC8, 0x4B, 0x4F, 0x4F
};

static const uint8_t GPT_GUID_LEER[16] = { 0 };

static int guid_gleich(const uint8_t* a, const uint8_t* b) {
    for (int i = 0; i < 16; i++) if (a[i] != b[i]) return 0;
    return 1;
}

static enum gpt_partitionstyp guid_zu_typ(const uint8_t* guid) {
    if (guid_gleich(guid, GPT_GUID_ESP)) return GPT_TYP_ESP;
    if (guid_gleich(guid, GPT_GUID_MS_BASIC_DATA)) return GPT_TYP_MS_BASIC_DATA;
    if (guid_gleich(guid, GPT_GUID_MS_RESERVIERT)) return GPT_TYP_MS_RESERVIERT;
    if (guid_gleich(guid, GPT_GUID_WIEDERHERSTELLUNG)) return GPT_TYP_WINDOWS_WIEDERHERSTELLUNG;
    if (guid_gleich(guid, GPT_GUID_LINUX)) return GPT_TYP_LINUX;
    if (guid_gleich(guid, GPT_GUID_LINUX_SWAP)) return GPT_TYP_LINUX_SWAP;
    return GPT_TYP_UNBEKANNT;
}

/* UTF-16LE (wie im Eintrag abgelegt) auf simples ASCII vereinfachen —
 * nur fuer die Anzeige gedacht (Datentraeger-Auswahl im Installer),
 * keine echte Unicode-Behandlung. Jedes Zeichen ausserhalb 0x20-0x7E
 * wird zu '?', der erste Nullterminator beendet den Namen.
 *
 * Nimmt bewusst rohe Bytes statt eines uint16_t*: das Namensfeld liegt
 * in einem __attribute__((packed))-Struct, ein uint16_t* darauf waere
 * ein "address of packed member"-Zeiger mit potenziell ungerader
 * Adresse (auf x86 harmlos, aber der Compiler kann das nicht beweisen
 * und warnt zu Recht) — byteweises Lesen umgeht das sauber, statt die
 * Warnung nur zu unterdruecken. */
static void name_vereinfachen(const uint8_t* utf16_bytes, int max_zeichen, char* out) {
    int i = 0;
    for (; i < max_zeichen; i++) {
        uint16_t c = (uint16_t)utf16_bytes[i * 2] | ((uint16_t)utf16_bytes[i * 2 + 1] << 8);
        if (c == 0) break;
        out[i] = (c >= 0x20 && c <= 0x7E) ? (char)c : '?';
    }
    out[i] = 0;
}

/* Partitionen nach start_lba sortieren (Einfuegesortierung — bei
 * hoechstens GPT_MAX_PARTITIONEN Eintraegen voellig ausreichend
 * schnell, kein Grund fuer etwas Aufwendigeres). Fuer die
 * Freiflaechen-Berechnung unten muss die Reihenfolge stimmen, echte
 * Partitionstabellen sind nicht garantiert schon sortiert. */
static void partitionen_sortieren(struct gpt_partition* p, int anzahl) {
    for (int i = 1; i < anzahl; i++) {
        struct gpt_partition tmp = p[i];
        int j = i - 1;
        while (j >= 0 && p[j].start_lba > tmp.start_lba) {
            p[j + 1] = p[j];
            j--;
        }
        p[j + 1] = tmp;
    }
}

/* Freie Bereiche zwischen erster_nutzbarer_lba/letzter_nutzbarer_lba
 * und den (bereits sortierten) Partitionen ermitteln — fuer den
 * Installer-Schritt "Freier Speicherplatz" (PHASE9_PLAN.md Abschnitt
 * 1+3). */
static void freie_bereiche_berechnen(struct gpt_platte* platte) {
    platte->anzahl_freie_bereiche = 0;
    uint64_t naechster_frei = platte->erster_nutzbarer_lba;

    for (int i = 0; i < platte->anzahl_partitionen; i++) {
        struct gpt_partition* part = &platte->partitionen[i];
        if (part->start_lba > naechster_frei &&
            platte->anzahl_freie_bereiche < GPT_MAX_PARTITIONEN + 1) {
            struct gpt_freier_bereich* frei =
                &platte->freie_bereiche[platte->anzahl_freie_bereiche++];
            frei->start_lba = naechster_frei;
            frei->end_lba = part->start_lba - 1;
        }
        if (part->end_lba + 1 > naechster_frei) {
            naechster_frei = part->end_lba + 1;
        }
    }

    if (naechster_frei <= platte->letzter_nutzbarer_lba &&
        platte->anzahl_freie_bereiche < GPT_MAX_PARTITIONEN + 1) {
        struct gpt_freier_bereich* frei =
            &platte->freie_bereiche[platte->anzahl_freie_bereiche++];
        frei->start_lba = naechster_frei;
        frei->end_lba = platte->letzter_nutzbarer_lba;
    }
}

/* Eintragstabelle liegt selten (praktisch nie) genau in einem 512-
 * Byte-Sektor — Standard sind 128 Eintraege a 128 Byte = 16384 Byte =
 * 32 Sektoren. Grosszuegige, aber feste Obergrenze statt dynamischer
 * Allokation (passt zum Rest des Projekts, das im Kernel bewusst ohne
 * haeufige Heap-Allokation fuer solche Boot-/Systempfade auskommt). */
#define GPT_EINTRAGSPUFFER_BYTES 65536u   /* reicht fuer 512 Eintraege zu 128 Byte */
#define GPT_EINTRAGSPUFFER_SEKTOREN (GPT_EINTRAGSPUFFER_BYTES / GPT_SEKTORGROESSE)
static uint8_t g_eintragspuffer[GPT_EINTRAGSPUFFER_BYTES]
    __attribute__((aligned(16)));

int gpt_lesen(int drive, struct gpt_platte* out) {
    memset(out, 0, sizeof(*out));
    ss_setzen(drive);

    static uint8_t sektor[GPT_MAX_SEKTOR] __attribute__((aligned(16)));
    if (n_lesen(drive, 1, 1, sektor) != 0) {
        serial_debug_print("[gpt] Header-Sektor (LBA 1) nicht lesbar.\n");
        return 0;
    }

    struct gpt_header_roh* hdr = (struct gpt_header_roh*)sektor;
    if (memcmp(hdr->signatur, GPT_SIGNATUR, 8) != 0) {
        /* Kein Fehler im eigentlichen Sinne — die Platte hat schlicht
         * kein GPT (leer, MBR, oder anderes Dateisystem direkt ab
         * Sektor 0). Kein Log noetig, das ist ein erwarteter Fall
         * (z.B. beim Aufzaehlen aller Datentraeger im Installer). */
        return 0;
    }

    /* Header-CRC32 pruefen: das crc32-Feld selbst zaehlt dabei als 0
     * (UEFI-Spezifikation 5.3.2) — auf einer Kopie rechnen, damit der
     * echte Puffer unveraendert bleibt (diese Funktion liest nur). */
    uint32_t header_groesse = hdr->header_groesse;
    if (header_groesse < sizeof(struct gpt_header_roh) || header_groesse > GPT_SEKTORGROESSE) {
        serial_debug_print("[gpt] Unplausible Header-Groesse.\n");
        return 0;
    }
    static uint8_t header_kopie[GPT_MAX_SEKTOR];
    memcpy(header_kopie, sektor, GPT_SEKTORGROESSE);
    ((struct gpt_header_roh*)header_kopie)->header_crc32 = 0;
    uint32_t header_crc32_ist = crc32_berechnen(header_kopie, header_groesse);
    if (header_crc32_ist != hdr->header_crc32) {
        serial_debug_print("[gpt] Header-CRC32 stimmt nicht - Tabelle beschaedigt oder kein echtes GPT.\n");
        return 0;
    }

    uint32_t eintrag_groesse = hdr->eintrag_groesse;
    uint32_t eintrag_anzahl = hdr->eintrag_anzahl;
    if (eintrag_groesse < sizeof(struct gpt_eintrag_roh)) {
        /* Kleiner als unser eigenes Struct waere unplausibel (der
         * Standardwert ist exakt 128 Byte) — groesser ist dagegen
         * erlaubt (zukuenftige Erweiterungsfelder), wir lesen dann
         * einfach nur den uns bekannten Teil jedes Eintrags. */
        serial_debug_print("[gpt] Unplausible Eintragsgroesse.\n");
        return 0;
    }

    uint64_t tabellen_bytes = (uint64_t)eintrag_groesse * eintrag_anzahl;
    uint64_t tabellen_sektoren = (tabellen_bytes + GPT_SEKTORGROESSE - 1) / GPT_SEKTORGROESSE;
    if (tabellen_sektoren == 0 || tabellen_sektoren > GPT_EINTRAGSPUFFER_SEKTOREN) {
        serial_debug_print("[gpt] Eintragstabelle zu gross fuer den Lesepuffer.\n");
        return 0;
    }

    if (n_lesen(drive, hdr->eintrag_array_lba,
                (uint32_t)tabellen_sektoren, g_eintragspuffer) != 0) {
        serial_debug_print("[gpt] Eintragstabelle nicht lesbar.\n");
        return 0;
    }

    uint32_t eintrag_crc32_ist = crc32_berechnen(g_eintragspuffer, (uint32_t)tabellen_bytes);
    if (eintrag_crc32_ist != hdr->eintrag_array_crc32) {
        serial_debug_print("[gpt] CRC32 der Eintragstabelle stimmt nicht.\n");
        return 0;
    }

    out->gueltig = 1;
    memcpy(out->disk_guid, hdr->disk_guid, 16);
    out->erster_nutzbarer_lba = hdr->erster_nutzbarer_lba * g_f;           /* nach aussen 512-Byte-Einheiten */
    out->letzter_nutzbarer_lba = hdr->letzter_nutzbarer_lba * g_f + g_f - 1;

    out->anzahl_partitionen = 0;
    for (uint32_t i = 0; i < eintrag_anzahl && out->anzahl_partitionen < GPT_MAX_PARTITIONEN; i++) {
        struct gpt_eintrag_roh* e =
            (struct gpt_eintrag_roh*)(g_eintragspuffer + (uint64_t)i * eintrag_groesse);
        if (guid_gleich(e->typ_guid, GPT_GUID_LEER)) continue;   /* unbenutzter Eintrag */

        struct gpt_partition* p = &out->partitionen[out->anzahl_partitionen++];
        p->typ = guid_zu_typ(e->typ_guid);
        p->start_lba = e->start_lba * g_f;
        p->end_lba = e->end_lba * g_f + g_f - 1;
        name_vereinfachen(e->name_utf16, 36, p->name);
    }

    partitionen_sortieren(out->partitionen, out->anzahl_partitionen);
    freie_bereiche_berechnen(out);

    return 1;
}

/* ═══════════════════════════════════════════════════════════
 * Schritt 5 — Schreiben (PHASE9_PLAN.md, Abschnitt 3+4)
 * ═══════════════════════════════════════════════════════════ */

/* Standardwerte, wie sie praktisch jedes GPT-Werkzeug verwendet (auch
 * so im Plan-Mockup, Abschnitt 3: "LBA 2-33" = 32 Sektoren fuer die
 * Tabelle). 128 Eintraege a 128 Byte = 16384 Byte = 32 Sektoren. */
#define GPT_SCHREIBEN_EINTRAG_ANZAHL  128u
#define GPT_SCHREIBEN_EINTRAG_GROESSE ((uint32_t)sizeof(struct gpt_eintrag_roh))
#define GPT_SCHREIBEN_TABELLEN_SEKTOREN \
    ((GPT_SCHREIBEN_EINTRAG_ANZAHL * GPT_SCHREIBEN_EINTRAG_GROESSE) / GPT_SEKTORGROESSE)   /* 32 bzw. 4 bei 4Kn */

static const uint8_t* typ_zu_guid(enum gpt_partitionstyp typ) {
    switch (typ) {
    case GPT_TYP_ESP:                      return GPT_GUID_ESP;
    case GPT_TYP_MS_BASIC_DATA:            return GPT_GUID_MS_BASIC_DATA;
    case GPT_TYP_MS_RESERVIERT:            return GPT_GUID_MS_RESERVIERT;
    case GPT_TYP_WINDOWS_WIEDERHERSTELLUNG: return GPT_GUID_WIEDERHERSTELLUNG;
    case GPT_TYP_LINUX:                    return GPT_GUID_LINUX;
    case GPT_TYP_LINUX_SWAP:               return GPT_GUID_LINUX_SWAP;
    default:                                return GPT_GUID_LEER;
    }
}

/* Gegenstueck zu name_vereinfachen(): einfaches ASCII nach UTF-16LE,
 * rechts mit Nullen aufgefuellt. Kein echtes Unicode noetig — Namen
 * fuer unsere eigenen Partitionen sind immer ASCII (siehe Aufrufer in
 * setup.c/installer.c). */
static void ascii_zu_utf16(const char* text, uint8_t* out72) {
    memset(out72, 0, 72);
    if (!text) return;
    for (int i = 0; i < 36 && text[i]; i++) {
        out72[i * 2] = (uint8_t)text[i];
        out72[i * 2 + 1] = 0;
    }
}

/* Zufaellige 128-Bit-GUID — fuer Disk-GUID und die eindeutige GUID
 * jedes Partitionseintrags. konten_zufallszahl() (siehe konten.h)
 * liefert bereits RDRAND-mit-RTC-Fallback, exakt dieselbe Quelle wie
 * fuer Konto-Salts — kein Grund, das hier ein zweites Mal zu bauen.
 * Wie dort dokumentiert kein kryptografischer Zufall, aber fuer eine
 * praktisch eindeutige Kennung reicht das bei weitem. */
static void guid_zufaellig(uint8_t out[16]) {
    uint64_t a = konten_zufallszahl();
    uint64_t b = konten_zufallszahl();
    memcpy(out, &a, 8);
    memcpy(out + 8, &b, 8);
}

/* Baut einen kompletten 512-Byte-Header-Sektor (LBA "eigene_lba",
 * Partner bei "alternative_lba") und berechnet dessen CRC32 (mit dem
 * crc32-Feld selbst auf 0 waehrend der Berechnung, wie es die
 * UEFI-Spezifikation verlangt und gpt_lesen() beim Pruefen genauso
 * handhabt). */
static void header_bauen(uint8_t* out_sektor,
                         uint64_t eigene_lba, uint64_t alternative_lba,
                         uint64_t eintrag_array_lba,
                         uint64_t erster_nutzbarer_lba, uint64_t letzter_nutzbarer_lba,
                         const uint8_t disk_guid[16], uint32_t eintrag_array_crc32) {
    memset(out_sektor, 0, GPT_SEKTORGROESSE);
    struct gpt_header_roh* hdr = (struct gpt_header_roh*)out_sektor;

    memcpy(hdr->signatur, GPT_SIGNATUR, 8);
    hdr->revision = 0x00010000u;
    hdr->header_groesse = (uint32_t)sizeof(struct gpt_header_roh);
    hdr->header_crc32 = 0;   /* waehrend der Berechnung 0, siehe unten */
    hdr->reserviert = 0;
    hdr->eigene_lba = eigene_lba;
    hdr->alternative_lba = alternative_lba;
    hdr->erster_nutzbarer_lba = erster_nutzbarer_lba;
    hdr->letzter_nutzbarer_lba = letzter_nutzbarer_lba;
    memcpy(hdr->disk_guid, disk_guid, 16);
    hdr->eintrag_array_lba = eintrag_array_lba;
    hdr->eintrag_anzahl = GPT_SCHREIBEN_EINTRAG_ANZAHL;
    hdr->eintrag_groesse = GPT_SCHREIBEN_EINTRAG_GROESSE;
    hdr->eintrag_array_crc32 = eintrag_array_crc32;

    hdr->header_crc32 = crc32_berechnen(out_sektor, hdr->header_groesse);
}

int gpt_schreiben(int drive, uint64_t gesamt_sektoren,
                  const struct gpt_write_partition* partitionen_512, int anzahl) {
    if (anzahl < 0 || anzahl > GPT_MAX_PARTITIONEN) {
        serial_debug_print("[gpt] gpt_schreiben: zu viele Partitionen.\n");
        return -1;
    }
    /* Aufrufer rechnen in 512-Byte-Einheiten; die Tabelle in echten Sektoren (4Kn: Grenzen auf 4096 Byte) */
    ss_setzen(drive);
    gesamt_sektoren /= g_f;
    struct gpt_write_partition partitionen[GPT_MAX_PARTITIONEN];
    for (int i = 0; i < anzahl; i++) {
        partitionen[i] = partitionen_512[i];
        partitionen[i].start_lba = (partitionen_512[i].start_lba + g_f - 1) / g_f;
        partitionen[i].end_lba = (partitionen_512[i].end_lba + 1) / g_f - 1;
    }

    /* Layout: LBA 0 Protective MBR, LBA 1 primaerer Header, LBA 2..33
     * primaere Tabelle, [Partitionen], letzte 32 Sektoren Sicherungs-
     * tabelle, letzter Sektor Sicherungs-Header — siehe gpt.h und
     * PHASE9_PLAN.md Abschnitt 3. */
    uint64_t primaer_tabelle_lba = 2;
    uint64_t erster_nutzbarer_lba = primaer_tabelle_lba + GPT_SCHREIBEN_TABELLEN_SEKTOREN; /* 34 */
    uint64_t sicherung_header_lba = gesamt_sektoren - 1;
    uint64_t sicherung_tabelle_lba = sicherung_header_lba - GPT_SCHREIBEN_TABELLEN_SEKTOREN;
    uint64_t letzter_nutzbarer_lba = sicherung_tabelle_lba - 1;

    if (gesamt_sektoren < erster_nutzbarer_lba + GPT_SCHREIBEN_TABELLEN_SEKTOREN + 1) {
        serial_debug_print("[gpt] gpt_schreiben: Platte zu klein fuer eine GPT-Tabelle.\n");
        return -1;
    }

    /* Partitionen validieren: muessen im nutzbaren Bereich liegen,
     * duerfen sich nicht ueberlappen. Alles oder nichts — bei einem
     * Fehler wird kein einziges Byte geschrieben. */
    for (int i = 0; i < anzahl; i++) {
        const struct gpt_write_partition* pi = &partitionen[i];
        if (pi->end_lba < pi->start_lba ||
            pi->start_lba < erster_nutzbarer_lba ||
            pi->end_lba > letzter_nutzbarer_lba) {
            serial_debug_print("[gpt] gpt_schreiben: Partition ausserhalb des nutzbaren Bereichs.\n");
            return -1;
        }
        for (int j = i + 1; j < anzahl; j++) {
            const struct gpt_write_partition* pj = &partitionen[j];
            if (pi->start_lba <= pj->end_lba && pj->start_lba <= pi->end_lba) {
                serial_debug_print("[gpt] gpt_schreiben: Partitionen ueberlappen sich.\n");
                return -1;
            }
        }
    }

    /* ─── Eintragstabelle im gemeinsamen Lesepuffer aufbauen ─── */
    uint32_t tabellen_bytes = GPT_SCHREIBEN_EINTRAG_ANZAHL * GPT_SCHREIBEN_EINTRAG_GROESSE;
    memset(g_eintragspuffer, 0, tabellen_bytes);
    for (int i = 0; i < anzahl; i++) {
        struct gpt_eintrag_roh* e =
            (struct gpt_eintrag_roh*)(g_eintragspuffer + (uint64_t)i * GPT_SCHREIBEN_EINTRAG_GROESSE);
        memcpy(e->typ_guid, typ_zu_guid(partitionen[i].typ), 16);
        guid_zufaellig(e->eindeutige_guid);
        e->start_lba = partitionen[i].start_lba;
        e->end_lba = partitionen[i].end_lba;
        e->attribute = 0;
        ascii_zu_utf16(partitionen[i].name, e->name_utf16);
    }
    uint32_t eintrag_array_crc32 = crc32_berechnen(g_eintragspuffer, tabellen_bytes);

    uint8_t disk_guid[16];
    guid_zufaellig(disk_guid);

    /* ─── Protective MBR (LBA 0) ─── */
    static uint8_t mbr[GPT_MAX_SEKTOR];
    memset(mbr, 0, GPT_SEKTORGROESSE);
    uint8_t* eintrag = mbr + 446;
    eintrag[0] = 0x00;                     /* nicht bootfaehig */
    eintrag[1] = 0x00; eintrag[2] = 0x02; eintrag[3] = 0x00;  /* CHS-Start, ueblicher Platzhalter */
    eintrag[4] = 0xEE;                     /* Typ: GPT Protective */
    eintrag[5] = 0xFF; eintrag[6] = 0xFF; eintrag[7] = 0xFF;  /* CHS-Ende, Platzhalter */
    /* LBA-Start = 1, little-endian */
    eintrag[8] = 0x01; eintrag[9] = 0x00; eintrag[10] = 0x00; eintrag[11] = 0x00;
    /* Sektorenanzahl = ganze Platte minus 1, auf 32 Bit begrenzt
     * (bei einer so grossen Platte kaeme es auf dieses eine Feld im
     * Protective MBR ohnehin nicht mehr an — die echte Groesse steht
     * im GPT-Header selbst). */
    uint32_t mbr_sektoren = (gesamt_sektoren - 1 > 0xFFFFFFFFu)
                           ? 0xFFFFFFFFu : (uint32_t)(gesamt_sektoren - 1);
    eintrag[12] = (uint8_t)(mbr_sektoren);
    eintrag[13] = (uint8_t)(mbr_sektoren >> 8);
    eintrag[14] = (uint8_t)(mbr_sektoren >> 16);
    eintrag[15] = (uint8_t)(mbr_sektoren >> 24);
    mbr[510] = 0x55; mbr[511] = 0xAA;

    if (n_schreiben(drive, 0, 1, mbr) != 0) {
        serial_debug_print("[gpt] Protective MBR konnte nicht geschrieben werden.\n");
        return -1;
    }

    /* ─── Sicherungskopie zuerst (siehe gpt.h: bei einem Abbruch soll
     * lieber eine vollstaendige Sicherung ohne primaere Kopie
     * existieren als umgekehrt — die ist von Hand wiederherstellbar,
     * eine fehlende Sicherung faellt sonst erst beim naechsten
     * Pruefwerkzeug auf, siehe Plan-Abschnitt 3) ─── */
    if (n_schreiben(drive, sicherung_tabelle_lba,
                    GPT_SCHREIBEN_TABELLEN_SEKTOREN, g_eintragspuffer) != 0) {
        serial_debug_print("[gpt] Sicherungs-Eintragstabelle konnte nicht geschrieben werden.\n");
        return -1;
    }
    static uint8_t header_sektor[GPT_MAX_SEKTOR];
    header_bauen(header_sektor, sicherung_header_lba, 1, sicherung_tabelle_lba,
                erster_nutzbarer_lba, letzter_nutzbarer_lba, disk_guid, eintrag_array_crc32);
    if (n_schreiben(drive, sicherung_header_lba, 1, header_sektor) != 0) {
        serial_debug_print("[gpt] Sicherungs-Header konnte nicht geschrieben werden.\n");
        return -1;
    }

    /* ─── Primaere Kopie ─── */
    if (n_schreiben(drive, primaer_tabelle_lba,
                    GPT_SCHREIBEN_TABELLEN_SEKTOREN, g_eintragspuffer) != 0) {
        serial_debug_print("[gpt] Primaere Eintragstabelle konnte nicht geschrieben werden.\n");
        return -1;
    }
    header_bauen(header_sektor, 1, sicherung_header_lba, primaer_tabelle_lba,
                erster_nutzbarer_lba, letzter_nutzbarer_lba, disk_guid, eintrag_array_crc32);
    if (n_schreiben(drive, 1, 1, header_sektor) != 0) {
        serial_debug_print("[gpt] Primaerer Header konnte nicht geschrieben werden.\n");
        return -1;
    }

    return 0;
}

/* ═══════════════════════════════════════════════════════════
 * Partition HINZUFUEGEN, ohne die vorhandene Tabelle anzufassen
 *
 * Grund (Windows-Platte): gpt_schreiben() baut die Tabelle von Grund
 * auf neu — neue eindeutige GUIDs fuer JEDE Partition und die Platte,
 * Attribute 0, Typen auf vier bekannte reduziert. Auf einer Platte mit
 * Windows bricht das den Start (der BCD-Store verweist ueber diese
 * GUIDs auf die Partitionen), und Wiederherstellungs-/Versteckt-
 * Attribute gehen verloren. Hier dagegen: vorhandene Eintraege bleiben
 * BYTEGLEICH, es wird genau ein freier Eintrag befuellt; ausser dem
 * Sektor dieses Eintrags (je Kopie), den beiden Header-Sektoren
 * (nur Array-CRC + Header-CRC) wird nichts geschrieben. Protective MBR,
 * Disk-GUID, Tabellengroesse, nutzbarer Bereich: unveraendert.
 * ═══════════════════════════════════════════════════════════ */

static int hdr_pruefen(const uint8_t* sektor) {
    const struct gpt_header_roh* h = (const struct gpt_header_roh*)sektor;
    if (memcmp(h->signatur, GPT_SIGNATUR, 8) != 0) return 0;
    if (h->header_groesse < sizeof(struct gpt_header_roh) ||
        h->header_groesse > GPT_SEKTORGROESSE) return 0;
    static uint8_t kopie[GPT_MAX_SEKTOR];
    memcpy(kopie, sektor, GPT_SEKTORGROESSE);
    ((struct gpt_header_roh*)kopie)->header_crc32 = 0;
    return crc32_berechnen(kopie, h->header_groesse) == h->header_crc32;
}

static void hdr_crc_neu(uint8_t* sektor) {
    struct gpt_header_roh* h = (struct gpt_header_roh*)sektor;
    h->header_crc32 = 0;
    h->header_crc32 = crc32_berechnen(sektor, h->header_groesse);
}

int gpt_partition_hinzufuegen(int drive, enum gpt_partitionstyp typ,
                              uint64_t start_lba, uint64_t end_lba,
                              const char* name, const char** fehler) {
    static uint8_t prim[GPT_MAX_SEKTOR] __attribute__((aligned(16)));
    static uint8_t sich[GPT_MAX_SEKTOR] __attribute__((aligned(16)));
    static uint8_t sich_tab[GPT_EINTRAGSPUFFER_BYTES]
        __attribute__((aligned(16)));
    ss_setzen(drive);
    const char* dummy;
    if (!fehler) fehler = &dummy;

    if (typ == GPT_TYP_UNBEKANNT) { *fehler = "Unbekannter Partitionstyp."; return -1; }
    /* 512er-Einheiten -> echte Sektoren (4Kn: der Bereich wird auf ganze 4096-Byte-Sektoren eingekuerzt) */
    start_lba = (start_lba + g_f - 1) / g_f;
    end_lba = (end_lba + 1) / g_f; if (end_lba == 0) { *fehler = "Bereich zu klein."; return -1; } end_lba--;

    if (n_lesen(drive, 1, 1, prim) != 0 || !hdr_pruefen(prim)) {
        *fehler = "Primaere GPT unlesbar oder beschaedigt - es wird nichts veraendert.";
        return -1;
    }
    struct gpt_header_roh* ph = (struct gpt_header_roh*)prim;

    uint32_t esz = ph->eintrag_groesse, anz = ph->eintrag_anzahl;
    if (esz < sizeof(struct gpt_eintrag_roh) || esz > GPT_SEKTORGROESSE ||
        (GPT_SEKTORGROESSE % esz) != 0 || anz == 0) {
        *fehler = "Ungewoehnliche Eintragsgroesse - wird aus Sicherheitsgruenden nicht angefasst.";
        return -1;
    }
    uint32_t tab_bytes = esz * anz;
    uint32_t tab_sekt = (tab_bytes + GPT_SEKTORGROESSE - 1) / GPT_SEKTORGROESSE;
    if (tab_sekt > GPT_EINTRAGSPUFFER_SEKTOREN) {
        *fehler = "Eintragstabelle zu gross.";
        return -1;
    }
    if (ph->eigene_lba != 1 || ph->alternative_lba <= ph->letzter_nutzbarer_lba) {
        *fehler = "Unerwartetes GPT-Layout.";
        return -1;
    }
    if (n_lesen(drive, ph->eintrag_array_lba, tab_sekt, g_eintragspuffer) != 0 ||
        crc32_berechnen(g_eintragspuffer, tab_bytes) != ph->eintrag_array_crc32) {
        *fehler = "Primaere Eintragstabelle unlesbar oder CRC falsch - nichts veraendert.";
        return -1;
    }

    /* Sicherungskopie muss intakt UND inhaltsgleich sein, sonst koennten
     * wir sie beim Schreiben nicht sauber nachziehen. */
    if (n_lesen(drive, ph->alternative_lba, 1, sich) != 0 || !hdr_pruefen(sich)) {
        *fehler = "Sicherungs-GPT am Plattenende unlesbar - nichts veraendert.";
        return -1;
    }
    struct gpt_header_roh* sh = (struct gpt_header_roh*)sich;
    if (sh->eintrag_anzahl != anz || sh->eintrag_groesse != esz ||
        sh->eintrag_array_crc32 != ph->eintrag_array_crc32 ||
        sh->eigene_lba != ph->alternative_lba || sh->alternative_lba != 1 ||
        sh->erster_nutzbarer_lba != ph->erster_nutzbarer_lba ||
        sh->letzter_nutzbarer_lba != ph->letzter_nutzbarer_lba ||
        memcmp(sh->disk_guid, ph->disk_guid, 16) != 0) {
        *fehler = "Primaere und Sicherungs-GPT weichen voneinander ab - nichts veraendert.";
        return -1;
    }
    if (n_lesen(drive, sh->eintrag_array_lba, tab_sekt, sich_tab) != 0 ||
        memcmp(sich_tab, g_eintragspuffer, tab_bytes) != 0) {
        *fehler = "Sicherungs-Eintragstabelle weicht ab - nichts veraendert.";
        return -1;
    }

    /* Bereich pruefen: innerhalb des nutzbaren Bereichs, ueberlappungsfrei
     * gegen ALLE Eintraege (nicht nur die ersten GPT_MAX_PARTITIONEN). */
    if (end_lba < start_lba || start_lba < ph->erster_nutzbarer_lba ||
        end_lba > ph->letzter_nutzbarer_lba) {
        *fehler = "Bereich ausserhalb des nutzbaren Plattenbereichs.";
        return -1;
    }
    int frei = -1;
    for (uint32_t i = 0; i < anz; i++) {
        struct gpt_eintrag_roh* e = (struct gpt_eintrag_roh*)(g_eintragspuffer + (uint64_t)i * esz);
        if (guid_gleich(e->typ_guid, GPT_GUID_LEER)) {
            if (frei < 0) frei = (int)i;
            continue;
        }
        if (start_lba <= e->end_lba && e->start_lba <= end_lba) {
            *fehler = "Bereich ueberschneidet eine vorhandene Partition.";
            return -1;
        }
    }
    if (frei < 0) { *fehler = "Kein freier Eintrag in der Partitionstabelle."; return -1; }

    struct gpt_eintrag_roh* ne = (struct gpt_eintrag_roh*)(g_eintragspuffer + (uint64_t)frei * esz);
    memset(ne, 0, esz);
    memcpy(ne->typ_guid, typ_zu_guid(typ), 16);
    guid_zufaellig(ne->eindeutige_guid);
    ne->start_lba = start_lba;
    ne->end_lba = end_lba;
    ne->attribute = 0;
    ascii_zu_utf16(name, ne->name_utf16);

    uint32_t neue_crc = crc32_berechnen(g_eintragspuffer, tab_bytes);

    /* Nur den Sektor schreiben, der den neuen Eintrag enthaelt. */
    uint32_t sek_idx = ((uint32_t)frei * esz) / GPT_SEKTORGROESSE;
    const uint8_t* sek = g_eintragspuffer + (uint64_t)sek_idx * GPT_SEKTORGROESSE;

    /* Reihenfolge wie gpt_schreiben(): erst Sicherung, dann Primaer. */
    if (n_schreiben(drive, (sh->eintrag_array_lba + sek_idx), 1, sek) != 0) {
        *fehler = "Schreiben der Sicherungstabelle fehlgeschlagen."; return -1;
    }
    sh->eintrag_array_crc32 = neue_crc;
    hdr_crc_neu(sich);
    if (n_schreiben(drive, ph->alternative_lba, 1, sich) != 0) {
        *fehler = "Schreiben des Sicherungs-Headers fehlgeschlagen."; return -1;
    }
    if (n_schreiben(drive, (ph->eintrag_array_lba + sek_idx), 1, sek) != 0) {
        *fehler = "Schreiben der primaeren Tabelle fehlgeschlagen."; return -1;
    }
    ph->eintrag_array_crc32 = neue_crc;
    hdr_crc_neu(prim);
    if (n_schreiben(drive, 1, 1, prim) != 0) {
        *fehler = "Schreiben des primaeren Headers fehlgeschlagen."; return -1;
    }
    return 0;
}

/* ═══════════════════════════════════════════════════════════
 * Partition ENTFERNEN (Gegenstueck zu gpt_partition_hinzufuegen)
 *
 * Gleiche Vorsicht: Primaer- UND Sicherungskopie muessen intakt und
 * inhaltsgleich sein, sonst wird nichts veraendert. Es wird genau der
 * eine Eintrag auf Nullen gesetzt (je Kopie nur dessen Sektor), danach
 * ziehen Array-CRC und Header-CRC nach. Alle anderen Eintraege, die
 * Disk-GUID, Attribute und der Protective MBR bleiben byteidentisch —
 * wichtig fuer Platten mit fremden Systemen (siehe oben).
 * Gesucht wird die Partition ueber ihren Start-LBA.
 * ═══════════════════════════════════════════════════════════ */
int gpt_partition_entfernen(int drive, uint64_t start_lba, const char** fehler) {
    static uint8_t prim[GPT_MAX_SEKTOR] __attribute__((aligned(16)));
    static uint8_t sich[GPT_MAX_SEKTOR] __attribute__((aligned(16)));
    static uint8_t sich_tab[GPT_EINTRAGSPUFFER_BYTES]
        __attribute__((aligned(16)));
    ss_setzen(drive);
    const char* dummy;
    if (!fehler) fehler = &dummy;

    if (start_lba % g_f) { *fehler = "Keine Partition mit diesem Startsektor gefunden."; return -1; }
    start_lba /= g_f;   /* 512er-Einheit -> echter Sektor */
    if (n_lesen(drive, 1, 1, prim) != 0 || !hdr_pruefen(prim)) {
        *fehler = "Primaere GPT unlesbar oder beschaedigt - es wird nichts veraendert.";
        return -1;
    }
    struct gpt_header_roh* ph = (struct gpt_header_roh*)prim;

    uint32_t esz = ph->eintrag_groesse, anz = ph->eintrag_anzahl;
    if (esz < sizeof(struct gpt_eintrag_roh) || esz > GPT_SEKTORGROESSE ||
        (GPT_SEKTORGROESSE % esz) != 0 || anz == 0) {
        *fehler = "Ungewoehnliche Eintragsgroesse - wird aus Sicherheitsgruenden nicht angefasst.";
        return -1;
    }
    uint32_t tab_bytes = esz * anz;
    uint32_t tab_sekt = (tab_bytes + GPT_SEKTORGROESSE - 1) / GPT_SEKTORGROESSE;
    if (tab_sekt > GPT_EINTRAGSPUFFER_SEKTOREN) { *fehler = "Eintragstabelle zu gross."; return -1; }
    if (ph->eigene_lba != 1 || ph->alternative_lba <= ph->letzter_nutzbarer_lba) {
        *fehler = "Unerwartetes GPT-Layout.";
        return -1;
    }
    if (n_lesen(drive, ph->eintrag_array_lba, tab_sekt, g_eintragspuffer) != 0 ||
        crc32_berechnen(g_eintragspuffer, tab_bytes) != ph->eintrag_array_crc32) {
        *fehler = "Primaere Eintragstabelle unlesbar oder CRC falsch - nichts veraendert.";
        return -1;
    }
    if (n_lesen(drive, ph->alternative_lba, 1, sich) != 0 || !hdr_pruefen(sich)) {
        *fehler = "Sicherungs-GPT am Plattenende unlesbar - nichts veraendert.";
        return -1;
    }
    struct gpt_header_roh* sh = (struct gpt_header_roh*)sich;
    if (sh->eintrag_anzahl != anz || sh->eintrag_groesse != esz ||
        sh->eintrag_array_crc32 != ph->eintrag_array_crc32 ||
        sh->eigene_lba != ph->alternative_lba || sh->alternative_lba != 1 ||
        sh->erster_nutzbarer_lba != ph->erster_nutzbarer_lba ||
        sh->letzter_nutzbarer_lba != ph->letzter_nutzbarer_lba ||
        memcmp(sh->disk_guid, ph->disk_guid, 16) != 0) {
        *fehler = "Primaere und Sicherungs-GPT weichen voneinander ab - nichts veraendert.";
        return -1;
    }
    if (n_lesen(drive, sh->eintrag_array_lba, tab_sekt, sich_tab) != 0 ||
        memcmp(sich_tab, g_eintragspuffer, tab_bytes) != 0) {
        *fehler = "Sicherungs-Eintragstabelle weicht ab - nichts veraendert.";
        return -1;
    }

    int ziel = -1;
    for (uint32_t i = 0; i < anz; i++) {
        struct gpt_eintrag_roh* e = (struct gpt_eintrag_roh*)(g_eintragspuffer + (uint64_t)i * esz);
        if (!guid_gleich(e->typ_guid, GPT_GUID_LEER) && e->start_lba == start_lba) { ziel = (int)i; break; }
    }
    if (ziel < 0) { *fehler = "Keine Partition mit diesem Startsektor gefunden."; return -1; }

    memset(g_eintragspuffer + (uint64_t)ziel * esz, 0, esz);
    uint32_t neue_crc = crc32_berechnen(g_eintragspuffer, tab_bytes);
    uint32_t sek_idx = ((uint32_t)ziel * esz) / GPT_SEKTORGROESSE;
    const uint8_t* sek = g_eintragspuffer + (uint64_t)sek_idx * GPT_SEKTORGROESSE;

    /* Reihenfolge wie beim Hinzufuegen: erst Sicherung, dann Primaer. */
    if (n_schreiben(drive, (sh->eintrag_array_lba + sek_idx), 1, sek) != 0) {
        *fehler = "Schreiben der Sicherungstabelle fehlgeschlagen."; return -1;
    }
    sh->eintrag_array_crc32 = neue_crc;
    hdr_crc_neu(sich);
    if (n_schreiben(drive, ph->alternative_lba, 1, sich) != 0) {
        *fehler = "Schreiben des Sicherungs-Headers fehlgeschlagen."; return -1;
    }
    if (n_schreiben(drive, (ph->eintrag_array_lba + sek_idx), 1, sek) != 0) {
        *fehler = "Schreiben der primaeren Tabelle fehlgeschlagen."; return -1;
    }
    ph->eintrag_array_crc32 = neue_crc;
    hdr_crc_neu(prim);
    if (n_schreiben(drive, 1, 1, prim) != 0) {
        *fehler = "Schreiben des primaeren Headers fehlgeschlagen."; return -1;
    }
    return 0;
}
