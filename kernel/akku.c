/* SPDX-License-Identifier: MPL-2.0
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "akku.h"
#include "acpi.h"
#include "io.h"
#include "aml.h"
#include "aml_exec.h"
#include "string.h"
#include "serial.h"

/*
 * Siehe akku.h fuer die Gesamtidee. NEU (Stufe 1-3 des AML-Interpreters,
 * siehe Chat-Verlauf/AML_STATUS.md): der Akku wird jetzt ZUERST ueber
 * den generischen AML-Weg gesucht (_HID "PNP0C0A" = Control-Method-
 * Akku, per Standard definiert, funktioniert auf JEDER echten
 * Hardware) — nur wenn das fehlschlaegt (kein AML-Katalog, kein
 * passendes Geraet, _BST laesst sich nicht erfolgreich aufrufen),
 * faellt der Code auf die alte, QEMU-spezifische "DBST"-Notloesung
 * unten zurueck. Kein Rueckschritt, nur ein zusaetzliches
 * Sicherheitsnetz (siehe Chat-Verlauf zum Fallback-Prinzip).
 *
 * Details zur QEMU-Batterie-Registerstruktur (nicht von uns erfunden,
 * aus den QEMU-Patches "hw/acpi: Introduce the QEMU Battery"
 * rekonstruiert, siehe AKKU_STATUS.md):
 *
 *   OperationRegion("DBST", SystemIO, <port>, 12)
 *   Byte  0-3: Zustand (DWORD) — Bit 0 = Entladen, Bit 1 = Laden
 *   Byte  4-7: Rate (DWORD)    — Lade-/Entladerate, normiert auf
 *                                 0-10000 relativ zur Volladung-
 *                                 Kapazitaet (genau wie Ladung unten)
 *   Byte  8-11: Ladung (DWORD) — aktueller Ladezustand, normiert auf
 *                                 0-10000 = 0.00%-100.00% (0xFFFFFFFF
 *                                 = "unbekannt", BATTERY_VAL_UNKNOWN)
 */

#define AKKU_VOLL_NORMIERT 10000u   /* QEMUs BATTERY_FULL_CAP */
#define AKKU_UNBEKANNT 0xFFFFFFFFu  /* QEMUs BATTERY_VAL_UNKNOWN */
#define AKKU_BIT_ENTLAEDT 0x01u
#define AKKU_BIT_LAEDT    0x02u
/* _BST BatteryState-Bits sind identisch definiert (ACPI 6.5, 10.2.2.3
 * "_BST") -- Zufall, aber praktisch: dieselben Konstanten passen fuer
 * beide Wege. */

/* Duplikat von acpi.c:struct sdt_header — bewusst hier nochmal
 * hingeschrieben statt geteilt (acpi.c haelt sie privat/statisch,
 * siehe der Kommentar bei tcp_segment_pruefsumme() in tcp.c zum
 * selben Prinzip: unabhaengig lesbare Module). Wir brauchen nur die
 * Groesse, um zu den AML-Bytes nach dem Tabellenkopf zu springen. */
struct sdt_header_kopie {
    char     signature[4];
    uint32_t length;
    uint8_t  revision;
    uint8_t  checksum;
    char     oem_id[6];
    char     oem_table_id[8];
    uint32_t oem_revision;
    uint32_t creator_id;
    uint32_t creator_revision;
} __attribute__((packed));

static int g_vorhanden = 0;
static uint16_t g_port = 0;
static const char* g_status = "nicht initialisiert";

/* ─── AML-Weg (neu, siehe oben) ─── */
static int  g_aml_aktiv = 0;
static char g_aml_pfad[AML_MAX_PFAD_LAENGE];        /* z.B. "\_SB.BAT0" */
static uint64_t g_aml_letzte_vollladung = 0;        /* aus _BIF, einmalig gemerkt */

static void pfad_mit_methode(char* ziel, uint32_t kap, const char* geraet_pfad, const char* methode) {
    size_t n = strlen(geraet_pfad);
    if (n >= kap) n = kap - 1;
    memcpy(ziel, geraet_pfad, n);
    size_t m = strlen(methode);
    if (n + m >= kap) m = kap - 1 - n;
    memcpy(ziel + n, methode, m);
    ziel[n + m] = 0;
}

static void akku_aml_versuchen(void) {
    const struct aml_geraet* g = aml_geraet_nach_id_suchen("PNP0C0A");   /* Control-Method-Akku, ACPI 6.5 10.2 */
    if (!g) return;

    char pfad_bif[AML_MAX_PFAD_LAENGE];
    pfad_mit_methode(pfad_bif, sizeof(pfad_bif), g->pfad, "._BIF");
    uint64_t werte[16];
    int anzahl;
    if (aml_methode_aufrufen_mehrfach(pfad_bif, NULL, 0, werte, 16, &anzahl) && anzahl >= 3) {
        g_aml_letzte_vollladung = werte[2];   /* LastFullChargeCapacity, siehe ACPI 6.5 10.2.2.2 */
    }

    /* Testweise _BST aufrufen -- nur wenn DAS klappt, gilt der
     * AML-Weg als tragfaehig (die reine _HID-Erkennung allein
     * garantiert noch nicht, dass _BST auch tatsaechlich ausfuehrbar
     * ist, siehe AML_STATUS.md zu OperationRegion/EC-Abhaengigkeiten). */
    char pfad_bst[AML_MAX_PFAD_LAENGE];
    pfad_mit_methode(pfad_bst, sizeof(pfad_bst), g->pfad, "._BST");
    if (!aml_methode_aufrufen_mehrfach(pfad_bst, NULL, 0, werte, 16, &anzahl) || anzahl < 3) {
        serial_debug_print("[akku] AML-Geraet (PNP0C0A) gefunden, aber _BST schlug fehl -- falle auf DBST-Notloesung zurueck.\n");
        return;
    }

    memcpy(g_aml_pfad, g->pfad, sizeof(g_aml_pfad));
    g_aml_pfad[sizeof(g_aml_pfad) - 1] = 0;
    g_aml_aktiv = 1;
    g_vorhanden = 1;
    g_status = "Akku ueber AML-Interpreter gefunden (_HID PNP0C0A, _BST erfolgreich getestet)";
}

static int akku_aml_register_lesen(uint32_t* zustand, uint32_t* rate, uint32_t* ladung) {
    if (!g_aml_aktiv) return 0;
    char pfad_bst[AML_MAX_PFAD_LAENGE];
    pfad_mit_methode(pfad_bst, sizeof(pfad_bst), g_aml_pfad, "._BST");
    uint64_t werte[16];
    int anzahl;
    if (!aml_methode_aufrufen_mehrfach(pfad_bst, NULL, 0, werte, 16, &anzahl) || anzahl < 3) return 0;

    *zustand = (uint32_t)werte[0];
    if (g_aml_letzte_vollladung == 0) {
        /* Keine Vollladungskapazitaet bekannt (_BIF fehlgeschlagen
         * oder lieferte 0) -- koennen nicht sinnvoll normieren. */
        return 0;
    }
    /* _BST liefert echte Einheiten (mAh/mA o.ae.), keine 0-10000-
     * Normierung wie die QEMU-Notloesung -- hier auf dieselbe Skala
     * umrechnen, damit akku_prozent()/akku_restlaufzeit_minuten()
     * unveraendert weiterrechnen koennen. */
    uint64_t present_rate = werte[1];
    uint64_t present_capacity = werte[2];
    if (present_rate == AKKU_UNBEKANNT || present_rate > 0xFFFFFFFFULL) *rate = AKKU_UNBEKANNT;
    else *rate = (uint32_t)((present_rate * AKKU_VOLL_NORMIERT) / g_aml_letzte_vollladung);
    if (present_capacity == AKKU_UNBEKANNT) *ladung = AKKU_UNBEKANNT;
    else {
        uint64_t normiert = (present_capacity * AKKU_VOLL_NORMIERT) / g_aml_letzte_vollladung;
        if (normiert > AKKU_VOLL_NORMIERT) normiert = AKKU_VOLL_NORMIERT;
        *ladung = (uint32_t)normiert;
    }
    return 1;
}

/* AML-Integer-TermArg lesen (ZeroOp/OneOp/Byte-/Word-/DWordPrefix) —
 * dieselbe pragmatische Teilmenge wie acpi.c:parse_dsdt_s5() beim
 * \_S5_-Paket, nur als eigene kleine Funktion, weil wir sie hier
 * ZWEIMAL brauchen (Offset UND Laenge der OperationRegion). NUR noch
 * fuer den DBST-Fallback-Pfad gebraucht, seit es den AML-Weg oben
 * gibt. */
static int aml_termarg_int(const uint8_t* aml, uint32_t aml_len, uint32_t* p, uint32_t* wert_out) {
    if (*p >= aml_len) return 0;
    uint8_t op = aml[*p];

    if (op == 0x00) { *wert_out = 0; (*p) += 1; return 1; }   /* ZeroOp */
    if (op == 0x01) { *wert_out = 1; (*p) += 1; return 1; }   /* OneOp */

    if (op == 0x0A) {   /* BytePrefix */
        if (*p + 1 >= aml_len) return 0;
        *wert_out = aml[*p + 1];
        *p += 2;
        return 1;
    }
    if (op == 0x0B) {   /* WordPrefix */
        if (*p + 2 >= aml_len) return 0;
        *wert_out = (uint32_t)aml[*p + 1] | ((uint32_t)aml[*p + 2] << 8);
        *p += 3;
        return 1;
    }
    if (op == 0x0C) {   /* DWordPrefix */
        if (*p + 4 >= aml_len) return 0;
        *wert_out = (uint32_t)aml[*p + 1] | ((uint32_t)aml[*p + 2] << 8) |
                    ((uint32_t)aml[*p + 3] << 16) | ((uint32_t)aml[*p + 4] << 24);
        *p += 5;
        return 1;
    }

    return 0;   /* komplexere Kodierung (z.B. ein Ausdruck statt einer Konstante) — ausserhalb unserer pragmatischen Abdeckung */
}

void akku_init(void) {
    g_vorhanden = 0;
    g_port = 0;
    g_aml_aktiv = 0;
    g_status = "kein DSDT (ACPI nicht bereit)";

    akku_aml_versuchen();
    if (g_aml_aktiv) return;   /* AML-Weg erfolgreich -- DBST-Notloesung nicht noetig */

    uint64_t dsdt_addr = acpi_get_dsdt();
    if (!dsdt_addr) return;

    struct sdt_header_kopie* dsdt = (struct sdt_header_kopie*)dsdt_addr;
    if (!(dsdt->signature[0] == 'D' && dsdt->signature[1] == 'S' &&
          dsdt->signature[2] == 'D' && dsdt->signature[3] == 'T')) {
        g_status = "DSDT-Signatur ungueltig";
        return;
    }

    uint8_t* aml = (uint8_t*)(dsdt_addr + sizeof(struct sdt_header_kopie));
    uint32_t aml_len = dsdt->length - sizeof(struct sdt_header_kopie);

    for (uint32_t i = 0; i + 6 < aml_len; i++) {
        /* ExtOpPrefix(0x5B) OpRegionOp(0x80) "DBST" — siehe akku.h.
         * "DBST" ist der Name, den die QEMU-Implementierung selbst im
         * AML-Quelltext vergibt (kein Zufallswert), taucht deshalb
         * woertlich im erzeugten Bytecode auf. */
        if (!(aml[i] == 0x5B && aml[i + 1] == 0x80 &&
              aml[i + 2] == 'D' && aml[i + 3] == 'B' &&
              aml[i + 4] == 'S' && aml[i + 5] == 'T')) {
            continue;
        }

        uint32_t p = i + 6;
        if (p >= aml_len) continue;
        uint8_t region_space = aml[p];
        p += 1;
        if (region_space != 0x01) continue;   /* SystemIO erwartet, siehe akku.h */

        uint32_t offset, laenge;
        if (!aml_termarg_int(aml, aml_len, &p, &offset)) continue;
        if (!aml_termarg_int(aml, aml_len, &p, &laenge)) continue;
        if (offset == 0 || offset > 0xFFFF || laenge < 12) continue;

        g_port = (uint16_t)offset;
        g_vorhanden = 1;
        g_status = "Batterie-Register im DSDT gefunden (DBST-Notloesung, kein AML-Geraet PNP0C0A gefunden/nutzbar)";
        break;
    }

    if (!g_vorhanden) {
        g_status = "kein Akku gefunden (weder AML-Geraet PNP0C0A noch DBST-Notloesung)";
    }
}

int akku_vorhanden(void) { return g_vorhanden; }
const char* akku_status_text(void) { return g_status; }

static int akku_register_lesen(uint32_t* zustand, uint32_t* rate, uint32_t* ladung) {
    if (g_aml_aktiv) return akku_aml_register_lesen(zustand, rate, ladung);
    if (!g_vorhanden) return 0;
    *zustand = inl(g_port);
    *rate    = inl((uint16_t)(g_port + 4));
    *ladung  = inl((uint16_t)(g_port + 8));
    return 1;
}

int akku_prozent(void) {
    uint32_t zustand, rate, ladung;
    if (!akku_register_lesen(&zustand, &rate, &ladung)) return -1;
    if (ladung == AKKU_UNBEKANNT) return -1;
    uint32_t prozent = ladung / (AKKU_VOLL_NORMIERT / 100u);
    if (prozent > 100) prozent = 100;
    return (int)prozent;
}

int akku_entlaedt(void) {
    uint32_t zustand, rate, ladung;
    if (!akku_register_lesen(&zustand, &rate, &ladung)) return 0;
    return (zustand & AKKU_BIT_ENTLAEDT) != 0;
}

int akku_laedt(void) {
    uint32_t zustand, rate, ladung;
    if (!akku_register_lesen(&zustand, &rate, &ladung)) return 0;
    return (zustand & AKKU_BIT_LAEDT) != 0;
}

int akku_rate_promille(void) {
    uint32_t zustand, rate, ladung;
    if (!akku_register_lesen(&zustand, &rate, &ladung)) return -1;
    if (rate == AKKU_UNBEKANNT) return -1;
    return (int)rate;
}

int akku_restlaufzeit_minuten(void) {
    uint32_t zustand, rate, ladung;
    if (!akku_register_lesen(&zustand, &rate, &ladung)) return -1;
    if (ladung == AKKU_UNBEKANNT || rate == AKKU_UNBEKANNT || rate == 0) return -1;
    if (zustand & AKKU_BIT_LAEDT) return -1;   /* "Restlaufzeit bis leer" ergibt beim Laden keinen Sinn */

    /* ladung/rate ist in Stunden (beide auf dieselbe Volladung-Skala
     * normiert, siehe akku.h) — *60 fuer Minuten. */
    uint64_t minuten = ((uint64_t)ladung * 60u) / rate;
    if (minuten > 999) minuten = 999;   /* Anzeige-Obergrenze, kein echtes Limit */
    return (int)minuten;
}
