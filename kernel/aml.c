/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "aml.h"
#include "acpi.h"
#include "string.h"
#include "serial.h"

/*
 * Siehe aml.h fuer die Gesamteinordnung. Hier die Bytestrom-Ebene,
 * Opcode-Werte 1:1 aus ACPI 6.5 Kapitel 20 ("AML Byte Stream Byte
 * Values", Tabelle 20.2) uebernommen.
 */

#include "aml_opcodes.h"

/* Kleine Debug-Hilfe fuer Parse-Abbrueche: gibt Opcode + Byte-Position
 * aus, damit ein zukuenftiger Abbruch auf echter Hardware (statt nur
 * "1 TermList-Ebene(n) vorzeitig abgebrochen") konkret sagt, WELCHER
 * Opcode an WELCHER Stelle nicht aufgeloest werden konnte -- direkt
 * verwertbar fuer eine gezielte Opcode-Ergaenzung, ohne erst raten zu
 * muessen (siehe AML_STATUS.md). */
static void aml_abbruch_diagnose(const char* kontext, uint32_t pos, uint8_t op, uint8_t ext) {
    serial_debug_print(kontext);
    serial_debug_print(" Opcode=0x");
    serial_put_hex(COM1, op, 2);
    if (ext != 0xFF) {
        serial_debug_print(" Ext=0x");
        serial_put_hex(COM1, ext, 2);
    }
    serial_debug_print(" Pos=0x");
    serial_put_hex(COM1, pos, 8);
    serial_debug_print("\n");
}

/* ─── Geraetekatalog (Ergebnis) ─── */
static struct aml_geraet g_geraete[AML_MAX_GERAETE];
static int g_geraete_anzahl = 0;

/* ─── Methodentabelle (nur fuer die ArgCount-Aufloesung bei nackten
 * MethodInvocation-Anweisungen gebraucht, siehe aml.h) ─── */
#define AML_MAX_METHODEN 1024   /* Nov 2026: vorher 160 (echte Firmware: weit ueber 1000 Methoden) */
struct aml_methode_eintrag {
    char           pfad[AML_MAX_PFAD_LAENGE];
    uint8_t        arg_anzahl;
    const uint8_t* aml;          /* Tabellenpuffer, in dem der Koerper liegt (fuer Stufe 2) */
    uint32_t       koerper_start;
    uint32_t       koerper_laenge;
};
static struct aml_methode_eintrag g_methoden[AML_MAX_METHODEN];
static int g_methoden_anzahl = 0;

/* ─── Namensvariablen (Stufe 2, siehe aml_exec.c) ───
 * Jede per Name() mit einem EINFACHEN Ganzzahlwert deklarierte
 * Groesse landet hier (nicht nur _HID/_CID/_CRS wie in Stufe 1) --
 * Methoden koennen sie per Store()/Lesezugriff aendern/lesen. Strings/
 * Buffer/Packages werden hier NICHT gefuehrt (siehe aml_exec.h fuer
 * den bewussten Stufe-2-Umfang). */
#define AML_MAX_NAMENSVARIABLEN 768
struct aml_namensvariable {
    char     pfad[AML_MAX_PFAD_LAENGE];
    uint64_t wert;
};
static struct aml_namensvariable g_namensvariablen[AML_MAX_NAMENSVARIABLEN];
static int g_namensvariablen_anzahl = 0;

int aml_namensvariable_lesen(const char* pfad, uint64_t* wert_out) {
    for (int i = 0; i < g_namensvariablen_anzahl; i++) {
        if (strcmp(g_namensvariablen[i].pfad, pfad) == 0) {
            *wert_out = g_namensvariablen[i].wert;
            return 1;
        }
    }
    return 0;
}

int aml_namensvariable_schreiben(const char* pfad, uint64_t wert) {
    for (int i = 0; i < g_namensvariablen_anzahl; i++) {
        if (strcmp(g_namensvariablen[i].pfad, pfad) == 0) {
            g_namensvariablen[i].wert = wert;
            return 1;
        }
    }
    if (g_namensvariablen_anzahl >= AML_MAX_NAMENSVARIABLEN) return 0;
    struct aml_namensvariable* v = &g_namensvariablen[g_namensvariablen_anzahl++];
    size_t n = strlen(pfad);
    if (n >= sizeof(v->pfad)) n = sizeof(v->pfad) - 1;
    memcpy(v->pfad, pfad, n);
    v->pfad[n] = 0;
    v->wert = wert;
    return 1;
}

int aml_methode_suchen(const char* pfad, const uint8_t** aml_out, uint32_t* start_out,
                       uint32_t* laenge_out, uint8_t* argcount_out) {
    for (int i = 0; i < g_methoden_anzahl; i++) {
        if (strcmp(g_methoden[i].pfad, pfad) == 0) {
            *aml_out = g_methoden[i].aml;
            *start_out = g_methoden[i].koerper_start;
            *laenge_out = g_methoden[i].koerper_laenge;
            *argcount_out = g_methoden[i].arg_anzahl;
            return 1;
        }
    }
    return 0;
}

/* ─── Stufe 3: Regionen/Felder (siehe aml.h) ─── */
static struct aml_region g_regionen[AML_MAX_REGIONEN];
static int g_regionen_anzahl = 0;
static struct aml_feld g_felder[AML_MAX_FELDER];
static int g_felder_anzahl = 0;

int aml_region_suchen(const char* pfad, struct aml_region* out) {
    for (int i = 0; i < g_regionen_anzahl; i++) {
        if (strcmp(g_regionen[i].pfad, pfad) == 0) { *out = g_regionen[i]; return 1; }
    }
    return 0;
}

int aml_feld_suchen(const char* pfad, struct aml_feld* out) {
    for (int i = 0; i < g_felder_anzahl; i++) {
        if (strcmp(g_felder[i].pfad, pfad) == 0) { *out = g_felder[i]; return 1; }
    }
    return 0;
}

/* Nur einfache Ganzzahlkonstanten auswerten (Zero/One/Ones/Byte/Word/
 * DWord/QWord) -- fuer RegionOffset/RegionLen, die in echter Firmware
 * so gut wie immer genau das sind. Alles Komplexere: 0 zurueck,
 * *ok_out = 0 (Aufrufer gibt die Region dann nicht in den Katalog). */
/* ─── Scope-Stapel fuer die Pfadaufloesung ─── */
#define AML_MAX_SCOPE_TIEFE 24
struct aml_scope {
    char segmente[AML_MAX_SCOPE_TIEFE][5];   /* je 4 Zeichen + Null */
    int  tiefe;
};

static void scope_pfad_bauen(const struct aml_scope* scope, char* out, uint32_t kap) {
    uint32_t p = 0;
    if (p + 1 < kap) out[p++] = '\\';
    for (int i = 0; i < scope->tiefe; i++) {
        if (p + 1 >= kap) break;
        if (i > 0) out[p++] = '.';
        /* NameSeg ist IMMER 4 Zeichen, kuerzere Namen werden mit
         * '_' aufgefuellt (ACPI 6.5, 20.2.2) -- fuer die Anzeige
         * schoener ohne dieses Auffuellen (z.B. "_SB" statt "_SB_"),
         * rein kosmetisch, aendert nichts an der Aufloesung/dem
         * Vergleich (beide Seiten entstehen gleich). */
        int seglen = 4;
        while (seglen > 1 && scope->segmente[i][seglen - 1] == '_') seglen--;
        for (int j = 0; j < seglen && p + 1 < kap; j++) out[p++] = scope->segmente[i][j];
    }
    out[p] = 0;
}

/* Aktueller Diagnosezaehler: wie oft musste eine TermList-Ebene wegen
 * einer nicht aufloesbaren MethodInvocation vorzeitig abgebrochen
 * werden (siehe aml.h, bewusste Einschraenkung). Rein informativ. */
static int g_abbrueche = 0;

/* ─── PkgLength (ACPI 6.5, 20.2.4) ─── */
static int pkglength_lesen(const uint8_t* aml, uint32_t len, uint32_t pos,
                           uint32_t* wert_out, uint32_t* verbrauch_out) {
    if (pos >= len) return 0;
    uint8_t lead = aml[pos];
    uint32_t folge = (lead >> 6) & 0x03;
    if (pos + folge >= len) return 0;

    uint32_t wert;
    if (folge == 0) {
        wert = lead & 0x3F;
    } else {
        wert = lead & 0x0F;
        for (uint32_t i = 0; i < folge; i++) {
            wert |= ((uint32_t)aml[pos + 1 + i]) << (4 + 8 * i);
        }
    }
    *wert_out = wert;
    *verbrauch_out = 1 + folge;
    return 1;
}

/* ─── NameString (ACPI 6.5, 20.2.2) ───
 * Liest eine NameString ab pos, loest sie gegen den gegebenen Scope
 * auf (RootChar/ParentPrefixChar(s) werden dabei beruecksichtigt) und
 * schreibt das Ergebnis als absoluten, punktgetrennten Pfad nach
 * pfad_out. Gibt die Anzahl gelesener AML-Bytes zurueck, 0 bei
 * Fehler (Ende erreicht oder Tiefenueberlauf). */
static uint32_t namestring_lesen(const uint8_t* aml, uint32_t len, uint32_t pos,
                                 const struct aml_scope* scope,
                                 char* pfad_out, uint32_t pfad_kap) {
    uint32_t start = pos;
    struct aml_scope basis = *scope;

    if (pos < len && aml[pos] == AML_OP_ROOT_CHAR) {
        basis.tiefe = 0;   /* RootChar -- ab der Wurzel, jeder bisherige Scope zaehlt nicht */
        pos++;
    } else {
        while (pos < len && aml[pos] == AML_OP_PARENT_PREFIX) {
            if (basis.tiefe > 0) basis.tiefe--;   /* eine Ebene nach oben; an der Wurzel bleibt's bei 0 */
            pos++;
        }
    }

    if (pos >= len) return 0;
    uint8_t praefix = aml[pos];

    int segment_anzahl = 0;
    const uint8_t* segmente_start = NULL;

    if (praefix == 0x00) {
        /* NullName -- kein NamePath, z.B. bei einem leeren Target */
        pos++;
        segment_anzahl = 0;
    } else if (praefix == AML_OP_DUAL_NAME) {
        pos++;
        if (pos + 8 > len) return 0;
        segmente_start = aml + pos;
        segment_anzahl = 2;
        pos += 8;
    } else if (praefix == AML_OP_MULTI_NAME) {
        pos++;
        if (pos >= len) return 0;
        uint8_t anzahl = aml[pos];
        pos++;
        if (pos + (uint32_t)anzahl * 4 > len) return 0;
        segmente_start = aml + pos;
        segment_anzahl = anzahl;
        pos += (uint32_t)anzahl * 4;
    } else {
        /* Einzelnes NameSeg -- vier Zeichen, ggf. mit '_' aufgefuellt */
        if (pos + 4 > len) return 0;
        segmente_start = aml + pos;
        segment_anzahl = 1;
        pos += 4;
    }

    /* Segmente an den Basis-Scope anhaengen (Tiefenueberlauf wird
     * abgeschnitten statt zum Fehler zu werden -- besser ein
     * gekuerzter Pfad als ein abgebrochener Parse-Lauf). */
    for (int i = 0; i < segment_anzahl && basis.tiefe < AML_MAX_SCOPE_TIEFE; i++) {
        for (int j = 0; j < 4; j++) basis.segmente[basis.tiefe][j] = (char)segmente_start[i * 4 + j];
        basis.segmente[basis.tiefe][4] = 0;
        basis.tiefe++;
    }

    scope_pfad_bauen(&basis, pfad_out, pfad_kap);
    return pos - start;
}

static uint32_t konstante_auswerten(const uint8_t* aml, uint32_t len, uint32_t pos,
                                    uint64_t* wert_out, int* ok_out) {
    *ok_out = 0;
    if (pos >= len) return 0;
    switch (aml[pos]) {
        case AML_OP_ZERO: *wert_out = 0; *ok_out = 1; return pos + 1;
        case AML_OP_ONE:  *wert_out = 1; *ok_out = 1; return pos + 1;
        case AML_OP_ONES: *wert_out = 0xFFFFFFFFFFFFFFFFULL; *ok_out = 1; return pos + 1;
        case AML_OP_BYTE_PREFIX:
            if (pos + 2 > len) return 0;
            *wert_out = aml[pos+1]; *ok_out = 1; return pos + 2;
        case AML_OP_WORD_PREFIX:
            if (pos + 3 > len) return 0;
            *wert_out = (uint64_t)aml[pos+1] | ((uint64_t)aml[pos+2]<<8);
            *ok_out = 1; return pos + 3;
        case AML_OP_DWORD_PREFIX:
            if (pos + 5 > len) return 0;
            *wert_out = (uint64_t)aml[pos+1] | ((uint64_t)aml[pos+2]<<8) |
                       ((uint64_t)aml[pos+3]<<16) | ((uint64_t)aml[pos+4]<<24);
            *ok_out = 1; return pos + 5;
        case AML_OP_QWORD_PREFIX: {
            if (pos + 9 > len) return 0;
            uint64_t w = 0;
            for (int i = 0; i < 8; i++) w |= (uint64_t)aml[pos+1+i] << (8*i);
            *wert_out = w; *ok_out = 1; return pos + 9;
        }
        default:
            return 0;
    }
}

/* Ein 4-Byte-NameSeg fuer die Anzeige mit abgeschnittenen Auffuell-
 * Unterstrichen an "basis" anhaengen (gleiche Regel wie
 * scope_pfad_bauen()) -- fuer Feldnamen innerhalb einer Feldliste. */
static void pfad_anhaengen(char* basis, uint32_t kap, const uint8_t* nameseg4) {
    size_t n = strlen(basis);
    if (n > 0 && n + 1 < kap) basis[n++] = '.';
    int seglen = 4;
    while (seglen > 1 && nameseg4[seglen-1] == '_') seglen--;
    for (int j = 0; j < seglen && n + 1 < kap; j++) basis[n++] = (char)nameseg4[j];
    basis[n] = 0;
}

/* Feldliste (nach FieldFlags) durchgehen und jedes NamedField in den
 * Katalog eintragen -- gemeinsam fuer Field()/IndexField() benutzt.
 * region_oder_index/data_pfad/ist_indexfeld: siehe struct aml_feld. */
static void feldliste_parsen(const uint8_t* aml, uint32_t len, uint32_t pos, uint32_t ende,
                             const char* eigener_pfad, const char* region_oder_index_pfad,
                             const char* data_pfad, int ist_indexfeld, uint8_t start_access_typ,
                             int ist_bankfeld, const char* bank_auswahl_pfad, uint64_t bank_wert) {
    uint32_t bit_offset = 0;
    uint8_t access_typ = start_access_typ;

    while (pos < ende) {
        uint8_t tag = aml[pos];

        if (tag == 0x00) {   /* ReservedField: 0x00 PkgLength(Bitbreite) */
            uint32_t wert, verbrauch;
            if (!pkglength_lesen(aml, len, pos + 1, &wert, &verbrauch)) return;
            bit_offset += wert;
            pos += 1 + verbrauch;
            continue;
        }
        if (tag == 0x01) {   /* AccessField: 0x01 AccessType AccessAttrib */
            if (pos + 3 > ende) return;
            access_typ = aml[pos + 1] & 0x0F;
            pos += 3;
            continue;
        }
        if (tag == 0x03) {   /* ExtendedAccessField: 0x03 AccessType ExtAttrib AccessLength */
            if (pos + 4 > ende) return;
            access_typ = aml[pos + 1] & 0x0F;
            pos += 4;
            continue;
        }
        if (tag == 0x02) {
            /* ConnectField -- GenericSerialBus-Verbindungen, hier
             * bewusst nicht unterstuetzt (siehe aml_field.h). Rest
             * dieser Feldliste aufgeben, bisher Gefundenes bleibt
             * gueltig. */
            return;
        }

        /* NamedField: NameSeg(4) PkgLength(Bitbreite) */
        if (pos + 4 > ende) return;
        uint32_t bit_breite, verbrauch;
        if (!pkglength_lesen(aml, len, pos + 4, &bit_breite, &verbrauch)) return;

        if (g_felder_anzahl < AML_MAX_FELDER) {
            struct aml_feld* f = &g_felder[g_felder_anzahl++];
            memset(f, 0, sizeof(*f));
            size_t n = strlen(eigener_pfad);
            if (n >= sizeof(f->pfad)) n = sizeof(f->pfad) - 1;
            memcpy(f->pfad, eigener_pfad, n);
            f->pfad[n] = 0;
            pfad_anhaengen(f->pfad, sizeof(f->pfad), aml + pos);

            f->ist_indexfeld = ist_indexfeld;
            n = strlen(region_oder_index_pfad);
            if (n >= sizeof(f->region_oder_index_pfad)) n = sizeof(f->region_oder_index_pfad) - 1;
            memcpy(f->region_oder_index_pfad, region_oder_index_pfad, n);
            f->region_oder_index_pfad[n] = 0;
            if (ist_indexfeld) {
                n = strlen(data_pfad);
                if (n >= sizeof(f->data_pfad)) n = sizeof(f->data_pfad) - 1;
                memcpy(f->data_pfad, data_pfad, n);
                f->data_pfad[n] = 0;
            }
            f->bit_offset = bit_offset;
            f->bit_breite = bit_breite;
            f->access_typ = access_typ;

            f->ist_bankfeld = ist_bankfeld;
            if (ist_bankfeld) {
                n = strlen(bank_auswahl_pfad);
                if (n >= sizeof(f->bank_auswahl_pfad)) n = sizeof(f->bank_auswahl_pfad) - 1;
                memcpy(f->bank_auswahl_pfad, bank_auswahl_pfad, n);
                f->bank_auswahl_pfad[n] = 0;
                f->bank_wert = bank_wert;
            }
        }

        bit_offset += bit_breite;
        pos += 4 + verbrauch;
    }
}


/* Methodentabelle durchsuchen (siehe oben). */
static int methode_arg_anzahl_suchen(const char* pfad, uint8_t* anzahl_out) {
    for (int i = 0; i < g_methoden_anzahl; i++) {
        if (strcmp(g_methoden[i].pfad, pfad) == 0) {
            *anzahl_out = g_methoden[i].arg_anzahl;
            return 1;
        }
    }
    return 0;
}

/* Eine Methode in die Tabelle eintragen bzw. einen vorhandenen Eintrag
 * auffrischen. Wird von genau EINER Stelle gebraucht (AML_OP_METHOD
 * unten), existiert als eigene Funktion, weil aml_katalog_aufbauen()
 * jetzt einen Vorlauf-Durchgang macht (siehe aml.h): dieselbe Methode
 * wird dadurch zweimal "gesehen" (einmal im Vorlauf, einmal im
 * echten Durchgang) -- ohne diese Dedupliziernung wuerde die Tabelle
 * unnoetig anwachsen und, bei genug Methoden, deren Kapazitaet
 * (AML_MAX_METHODEN) vorzeitig ausschoepfen. */
static void methode_registrieren(const char* pfad, uint8_t arg_anzahl, const uint8_t* aml,
                                 uint32_t koerper_start, uint32_t koerper_laenge) {
    for (int i = 0; i < g_methoden_anzahl; i++) {
        if (strcmp(g_methoden[i].pfad, pfad) == 0) {
            g_methoden[i].arg_anzahl = arg_anzahl;
            g_methoden[i].aml = aml;
            g_methoden[i].koerper_start = koerper_start;
            g_methoden[i].koerper_laenge = koerper_laenge;
            return;
        }
    }
    if (g_methoden_anzahl < AML_MAX_METHODEN) {
        struct aml_methode_eintrag* m = &g_methoden[g_methoden_anzahl++];
        size_t n = strlen(pfad);
        if (n >= sizeof(m->pfad)) n = sizeof(m->pfad) - 1;
        memcpy(m->pfad, pfad, n);
        m->pfad[n] = 0;
        m->arg_anzahl = arg_anzahl;
        m->aml = aml;
        m->koerper_start = koerper_start;
        m->koerper_laenge = koerper_laenge;
    }
}

/* ─── Ein einzelnes TermArg ueberspringen ───
 * Deckt die in echter Firmware weit ueberwiegende Praxis ab: einfache
 * Konstanten, Local/ArgX, und die gaengigen Zwei-Operanden-
 * Rechenausdruecke (Add/Subtract/And/Or/...), jeweils rekursiv. Trifft
 * sie auf eine MethodInvocation (nackte NameString), wird die
 * Zielmethode in der bisher aufgebauten Methodentabelle nachgeschlagen
 * (siehe aml.h zur Einschraenkung bei Vorwaertsreferenzen). Gibt die
 * neue Position zurueck, oder 0 bei einem nicht aufloesbaren Fall
 * (0 ist als Position sonst nie gueltig, da pos==0 nur ganz am Anfang
 * der Tabelle vorkommen koennte, was fuer ein TermArg nie zutrifft). */
static uint32_t termarg_ueberspringen(const uint8_t* aml, uint32_t len, uint32_t pos,
                                      const struct aml_scope* scope);

static uint32_t datenobjekt_ueberspringen(const uint8_t* aml, uint32_t len, uint32_t pos,
                                          const struct aml_scope* scope) {
    if (pos >= len) return 0;
    uint8_t op = aml[pos];

    switch (op) {
        case AML_OP_ZERO: case AML_OP_ONE: case AML_OP_ONES:
            return pos + 1;
        case AML_OP_BYTE_PREFIX:
            return (pos + 2 <= len) ? pos + 2 : 0;
        case AML_OP_WORD_PREFIX:
            return (pos + 3 <= len) ? pos + 3 : 0;
        case AML_OP_DWORD_PREFIX:
            return (pos + 5 <= len) ? pos + 5 : 0;
        case AML_OP_QWORD_PREFIX:
            return (pos + 9 <= len) ? pos + 9 : 0;
        case AML_OP_STRING_PREFIX: {
            uint32_t p = pos + 1;
            while (p < len && aml[p] != 0x00) p++;
            return (p < len) ? p + 1 : 0;   /* +1 fuer den NullChar selbst */
        }
        case AML_OP_BUFFER:
        case AML_OP_PACKAGE:
        case AML_OP_VARPACKAGE: {
            /* Alle drei sind PkgLength-verpackt -- als Ganzes ueberspringbar,
             * ohne den Inhalt zu verstehen. */
            uint32_t wert, verbrauch;
            if (!pkglength_lesen(aml, len, pos + 1, &wert, &verbrauch)) return 0;
            uint32_t ende = pos + 1 + wert;
            return (ende <= len) ? ende : 0;
        }
        case AML_OP_EXT_PREFIX:
            if (pos + 1 < len && aml[pos + 1] == AML_EXT_REVISION) return pos + 2;
            return 0;   /* andere Ext-Datenobjekte hier nicht erwartet */
        default:
            /* Kein reines Datenobjekt -- als allgemeiner Ausdruck versuchen. */
            return termarg_ueberspringen(aml, len, pos, scope);
    }
}

static uint32_t termarg_ueberspringen(const uint8_t* aml, uint32_t len, uint32_t pos,
                                      const struct aml_scope* scope) {
    if (pos >= len) return 0;
    uint8_t op = aml[pos];

    /* Local0-7, Arg0-6: je ein Byte, keine weiteren Operanden. */
    if (op >= AML_OP_LOCAL0 && op <= 0x67) return pos + 1;
    if (op >= AML_OP_ARG0 && op <= 0x6E) return pos + 1;

    switch (op) {
        case AML_OP_ZERO: case AML_OP_ONE: case AML_OP_ONES:
        case AML_OP_BYTE_PREFIX: case AML_OP_WORD_PREFIX:
        case AML_OP_DWORD_PREFIX: case AML_OP_QWORD_PREFIX:
        case AML_OP_STRING_PREFIX:
        case AML_OP_BUFFER: case AML_OP_PACKAGE: case AML_OP_VARPACKAGE:
            return datenobjekt_ueberspringen(aml, len, pos, scope);

        /* Zwei Operanden + Ziel (Add/Subtract/Multiply/And/Or/...) --
         * TermArg TermArg Target, Target ist entweder NullName(1 Byte)
         * oder eine SuperName (hier: NameString, das Uebliche). */
        case AML_OP_ADD: case AML_OP_CONCAT: case AML_OP_SUBTRACT:
        case AML_OP_MULTIPLY: case AML_OP_SHL: case AML_OP_SHR:
        case AML_OP_AND: case AML_OP_NAND: case AML_OP_OR: case AML_OP_NOR:
        case AML_OP_XOR: case AML_OP_CONCATRES: case AML_OP_MOD:
        case AML_OP_INDEX: {
            uint32_t p = pos + 1;
            p = termarg_ueberspringen(aml, len, p, scope); if (!p) return 0;
            p = termarg_ueberspringen(aml, len, p, scope); if (!p) return 0;
            /* Target ueberspringen (NullName oder NameString) */
            if (p < len && aml[p] == 0x00) return p + 1;
            char tmp[AML_MAX_PFAD_LAENGE];
            uint32_t verbrauch = namestring_lesen(aml, len, p, scope, tmp, sizeof(tmp));
            return verbrauch ? p + verbrauch : 0;
        }

        /* Ein Operand + Ziel (Not/FindSetLeftBit/FindSetRightBit/ToBCD/...) */
        case AML_OP_NOT: case AML_OP_FINDSETLEFT: case AML_OP_FINDSETRIGHT:
        case AML_OP_TOBUFFER: case AML_OP_TODECSTRING: case AML_OP_TOHEXSTRING:
        case AML_OP_TOINTEGER: {
            uint32_t p = pos + 1;
            p = termarg_ueberspringen(aml, len, p, scope); if (!p) return 0;
            if (p < len && aml[p] == 0x00) return p + 1;
            char tmp[AML_MAX_PFAD_LAENGE];
            uint32_t verbrauch = namestring_lesen(aml, len, p, scope, tmp, sizeof(tmp));
            return verbrauch ? p + verbrauch : 0;
        }

        /* Ein Operand, kein Ziel (LNot) / Vergleich (LEqual/LGreater/LLess) */
        case AML_OP_LNOT: {
            uint32_t p = pos + 1;
            return termarg_ueberspringen(aml, len, p, scope);
        }
        case AML_OP_LAND: case AML_OP_LOR:
        case AML_OP_LEQUAL: case AML_OP_LGREATER: case AML_OP_LLESS: {
            uint32_t p = pos + 1;
            p = termarg_ueberspringen(aml, len, p, scope); if (!p) return 0;
            return termarg_ueberspringen(aml, len, p, scope);
        }

        case AML_OP_DEREFOF: case AML_OP_SIZEOF: case AML_OP_REFOF:
        case AML_OP_INCREMENT: case AML_OP_DECREMENT: case AML_OP_OBJECTTYPE: {
            /* ObjectType(Object) reiht sich hier ein: ein Operand
             * (SuperName, vereinfacht als NullName/NameString/Local/Arg
             * behandelt), kein Target. */
            uint32_t p = pos + 1;
            if (p < len && aml[p] == 0x00) return p + 1;
            if (p < len && aml[p] >= AML_OP_LOCAL0 && aml[p] <= 0x67) return p + 1;
            if (p < len && aml[p] >= AML_OP_ARG0 && aml[p] <= 0x6E) return p + 1;
            char tmp[AML_MAX_PFAD_LAENGE];
            uint32_t verbrauch = namestring_lesen(aml, len, p, scope, tmp, sizeof(tmp));
            return verbrauch ? p + verbrauch : 0;
        }

        /* Match(SearchPkg, MatchOpcode1, Operand1, MatchOpcode2, Operand2,
         * StartIndex) -- SearchPkg/Operand1/Operand2/StartIndex sind
         * TermArgs, die beiden MatchOpcodes sind je ein rohes Byte
         * (kein TermArg, siehe ACPI 6.5, 19.6.74). */
        case AML_OP_MATCH: {
            uint32_t p = pos + 1;
            p = termarg_ueberspringen(aml, len, p, scope); if (!p) return 0;
            if (p >= len) return 0;
            p += 1;   /* MatchOpcode 1 */
            p = termarg_ueberspringen(aml, len, p, scope); if (!p) return 0;
            if (p >= len) return 0;
            p += 1;   /* MatchOpcode 2 */
            p = termarg_ueberspringen(aml, len, p, scope); if (!p) return 0;
            return termarg_ueberspringen(aml, len, p, scope);
        }

        /* Mid(MidObj, TermArg1, TermArg2, Target) -- drei TermArgs plus
         * Target (Buffer/String-Teilstueck, siehe ACPI 6.5, 19.6.75). */
        case AML_OP_MID: {
            uint32_t p = pos + 1;
            p = termarg_ueberspringen(aml, len, p, scope); if (!p) return 0;
            p = termarg_ueberspringen(aml, len, p, scope); if (!p) return 0;
            p = termarg_ueberspringen(aml, len, p, scope); if (!p) return 0;
            if (p < len && aml[p] == 0x00) return p + 1;
            char tmp[AML_MAX_PFAD_LAENGE];
            uint32_t verbrauch = namestring_lesen(aml, len, p, scope, tmp, sizeof(tmp));
            return verbrauch ? p + verbrauch : 0;
        }

        /* ToString(Source, Length, Target) -- zwei TermArgs plus Target. */
        case AML_OP_TOSTRING: {
            uint32_t p = pos + 1;
            p = termarg_ueberspringen(aml, len, p, scope); if (!p) return 0;
            p = termarg_ueberspringen(aml, len, p, scope); if (!p) return 0;
            if (p < len && aml[p] == 0x00) return p + 1;
            char tmp[AML_MAX_PFAD_LAENGE];
            uint32_t verbrauch = namestring_lesen(aml, len, p, scope, tmp, sizeof(tmp));
            return verbrauch ? p + verbrauch : 0;
        }

        /* CopyObject(Source, Destination) -- ein TermArg plus ein
         * SimpleName als Ziel (vereinfacht als NameString/Local/Arg
         * behandelt -- KEIN NullName laut Spec, aber wir tolerieren
         * ihn hier trotzdem defensiv, statt abzubrechen). */
        case AML_OP_COPYOBJECT: {
            uint32_t p = pos + 1;
            p = termarg_ueberspringen(aml, len, p, scope); if (!p) return 0;
            if (p < len && aml[p] == 0x00) return p + 1;
            if (p < len && aml[p] >= AML_OP_LOCAL0 && aml[p] <= 0x67) return p + 1;
            if (p < len && aml[p] >= AML_OP_ARG0 && aml[p] <= 0x6E) return p + 1;
            char tmp[AML_MAX_PFAD_LAENGE];
            uint32_t verbrauch = namestring_lesen(aml, len, p, scope, tmp, sizeof(tmp));
            return verbrauch ? p + verbrauch : 0;
        }

        case AML_OP_EXT_PREFIX: {
            if (pos + 1 >= len) return 0;
            uint8_t ext = aml[pos + 1];
            if (ext == AML_EXT_REVISION) return pos + 2;
            if (ext == AML_EXT_TIMER) return pos + 2;
            if (ext == AML_EXT_DEBUG) return pos + 2;
            if (ext == AML_EXT_COND_REFOF) {
                /* CondRefOf(Source, Target) -- Source ist laut Spec
                 * ein SuperName; hier vereinfacht als NullName/
                 * NameString/Local/Arg behandelt (das Uebliche in der
                 * Praxis: ein Verweis auf ein benanntes Objekt), dann
                 * Target ebenso als NullName/NameString. */
                uint32_t p = pos + 2;
                if (p < len && aml[p] == 0x00) {
                    p += 1;
                } else if (p < len && aml[p] >= AML_OP_LOCAL0 && aml[p] <= 0x67) {
                    p += 1;
                } else if (p < len && aml[p] >= AML_OP_ARG0 && aml[p] <= 0x6E) {
                    p += 1;
                } else {
                    char tmp[AML_MAX_PFAD_LAENGE];
                    uint32_t verbrauch = namestring_lesen(aml, len, p, scope, tmp, sizeof(tmp));
                    if (!verbrauch) return 0;
                    p += verbrauch;
                }
                if (p < len && aml[p] == 0x00) return p + 1;
                char tmp2[AML_MAX_PFAD_LAENGE];
                uint32_t verbrauch2 = namestring_lesen(aml, len, p, scope, tmp2, sizeof(tmp2));
                return verbrauch2 ? p + verbrauch2 : 0;
            }
            /* Andere Ext-Ausdruecke (Acquire/...) hier bewusst nicht
             * unterstuetzt -- selten als TermArg, siehe aml.h. */
            return 0;
        }

        default: {
            /* Vermutlich eine MethodInvocation: NameString gefolgt von
             * so vielen TermArgs, wie die Zielmethode deklariert hat. */
            char pfad[AML_MAX_PFAD_LAENGE];
            uint32_t verbrauch = namestring_lesen(aml, len, pos, scope, pfad, sizeof(pfad));
            if (!verbrauch) return 0;
            uint32_t p = pos + verbrauch;

            uint8_t arg_anzahl;
            if (!methode_arg_anzahl_suchen(pfad, &arg_anzahl)) {
                /* Zielmethode nicht (mehr) bekannt -- siehe aml.h,
                 * bewusste Einschraenkung bei Vorwaertsreferenzen. */
                return 0;
            }
            for (uint8_t i = 0; i < arg_anzahl; i++) {
                p = termarg_ueberspringen(aml, len, p, scope);
                if (!p) return 0;
            }
            return p;
        }
    }
}

/* Aktuelles Geraet beim Parsen (letztes betretenes Device()) --
 * _HID/_CID/_CRS werden dort eingetragen. NULL ausserhalb eines
 * Device()-Blocks (z.B. direkt in \_SB). */
static struct aml_geraet* g_aktuelles_geraet = NULL;

static struct aml_geraet* geraet_anlegen(const char* pfad) {
    if (g_geraete_anzahl >= AML_MAX_GERAETE) return NULL;
    struct aml_geraet* g = &g_geraete[g_geraete_anzahl++];
    memset(g, 0, sizeof(*g));
    size_t n = strlen(pfad);
    if (n >= sizeof(g->pfad)) n = sizeof(g->pfad) - 1;
    memcpy(g->pfad, pfad, n);
    g->pfad[n] = 0;
    return g;
}

/* Ganzzahl aus einem DWord dekodieren, wie sie ein per EisaId("PNP0501")
 * kompilierter _HID/_CID-Wert im AML traegt (ACPI 6.5, 6.1.5 "_HID"):
 * die drei Buchstaben liegen in den oberen 16 Bit (je 5 Bit, gebiast
 * um 0x40), die vier Hex-Ziffern in den unteren 16 Bit -- beides
 * bytevertauscht zur natuerlichen Lesart. */
static void eisaid_dekodieren(uint32_t wert, char* out /* mind. 8 Byte */) {
    /* Byte-Reihenfolge im DWord ist vertauscht -- die "logische" Form
     * fuer die Dekodierung entsteht durch Vertauschen der Byte-Paare. */
    uint32_t v = ((wert & 0xFF) << 24) | ((wert & 0xFF00) << 8) |
                 ((wert & 0xFF0000) >> 8) | ((wert >> 24) & 0xFF);
    out[0] = (char)('@' + ((v >> 26) & 0x1F));
    out[1] = (char)('@' + ((v >> 21) & 0x1F));
    out[2] = (char)('@' + ((v >> 16) & 0x1F));
    static const char hex[] = "0123456789ABCDEF";
    out[3] = hex[(v >> 12) & 0xF];
    out[4] = hex[(v >> 8) & 0xF];
    out[5] = hex[(v >> 4) & 0xF];
    out[6] = hex[v & 0xF];
    out[7] = 0;
}

/* Liest EINEN DataRefObject-Wert (nach einem NameOp) und traegt ihn,
 * falls "zielname" _HID/_CID/_CRS ist, im aktuellen Geraet ein.
 * Gibt die neue Position zurueck, 0 bei Fehler. */
static uint32_t datarefobject_lesen_und_merken(const uint8_t* aml, uint32_t len, uint32_t pos,
                                               const char* zielname, const char* voller_pfad) {
    if (pos >= len) return 0;
    uint8_t op = aml[pos];
    int ist_hid = (strcmp(zielname, "_HID") == 0);
    int ist_cid = (strcmp(zielname, "_CID") == 0);
    int ist_crs = (strcmp(zielname, "_CRS") == 0);
    int ist_pr0 = (strcmp(zielname, "_PR0") == 0);

    if (op == AML_OP_DWORD_PREFIX && (ist_hid || ist_cid) && g_aktuelles_geraet) {
        if (pos + 5 > len) return 0;
        uint32_t wert = (uint32_t)aml[pos+1] | ((uint32_t)aml[pos+2]<<8) |
                        ((uint32_t)aml[pos+3]<<16) | ((uint32_t)aml[pos+4]<<24);
        char id[AML_MAX_ID_LAENGE];
        eisaid_dekodieren(wert, id);
        if (ist_hid) {
            memcpy(g_aktuelles_geraet->hid, id, sizeof(id));
        } else if (g_aktuelles_geraet->cid_anzahl < AML_MAX_CID) {
            memcpy(g_aktuelles_geraet->cid[g_aktuelles_geraet->cid_anzahl++], id, sizeof(id));
        }
        return pos + 5;
    }

    if (op == AML_OP_STRING_PREFIX && (ist_hid || ist_cid) && g_aktuelles_geraet) {
        uint32_t p = pos + 1;
        uint32_t start = p;
        while (p < len && aml[p] != 0x00) p++;
        if (p >= len) return 0;
        uint32_t n = p - start;
        if (n >= AML_MAX_ID_LAENGE) n = AML_MAX_ID_LAENGE - 1;
        char id[AML_MAX_ID_LAENGE];
        memcpy(id, aml + start, n);
        id[n] = 0;
        if (ist_hid) {
            memcpy(g_aktuelles_geraet->hid, id, sizeof(id));
        } else if (g_aktuelles_geraet->cid_anzahl < AML_MAX_CID) {
            memcpy(g_aktuelles_geraet->cid[g_aktuelles_geraet->cid_anzahl++], id, sizeof(id));
        }
        return p + 1;
    }

    if (op == AML_OP_PACKAGE && ist_pr0 && g_aktuelles_geraet) {
        /* _PR0: Package aus NameString-Verweisen auf PowerResource-Objekte.
         * Rohbytes merken, aufgeloest wird in acpi_power.c. */
        uint32_t wert, verbrauch;
        if (!pkglength_lesen(aml, len, pos + 1, &wert, &verbrauch)) return 0;
        uint32_t ende = pos + 1 + wert;
        if (ende > len) return 0;
        uint32_t p = pos + 1 + verbrauch;
        if (p >= ende) return 0;
        g_aktuelles_geraet->pr0_anzahl = aml[p];
        g_aktuelles_geraet->pr0_daten = aml + p + 1;
        g_aktuelles_geraet->pr0_laenge = ende - (p + 1);
        return ende;
    }

    if (op == AML_OP_PACKAGE && ist_cid && g_aktuelles_geraet) {
        /* _CID als Liste mehrerer kompatibler IDs -- ACPI 6.5, 6.1.2 */
        uint32_t wert, verbrauch;
        if (!pkglength_lesen(aml, len, pos + 1, &wert, &verbrauch)) return 0;
        uint32_t ende = pos + 1 + wert;
        if (ende > len) return 0;
        uint32_t p = pos + 1 + verbrauch;
        if (p >= len) return 0;
        uint8_t element_anzahl = aml[p];
        p++;
        for (uint8_t i = 0; i < element_anzahl && p < ende; i++) {
            if (g_aktuelles_geraet->cid_anzahl >= AML_MAX_CID) break;
            if (aml[p] == AML_OP_DWORD_PREFIX && p + 5 <= ende) {
                uint32_t w = (uint32_t)aml[p+1] | ((uint32_t)aml[p+2]<<8) |
                            ((uint32_t)aml[p+3]<<16) | ((uint32_t)aml[p+4]<<24);
                eisaid_dekodieren(w, g_aktuelles_geraet->cid[g_aktuelles_geraet->cid_anzahl++]);
                p += 5;
            } else if (aml[p] == AML_OP_STRING_PREFIX) {
                uint32_t s = p + 1, start2 = s;
                while (s < ende && aml[s] != 0x00) s++;
                if (s >= ende) break;
                uint32_t n = s - start2;
                if (n >= AML_MAX_ID_LAENGE) n = AML_MAX_ID_LAENGE - 1;
                memcpy(g_aktuelles_geraet->cid[g_aktuelles_geraet->cid_anzahl], aml + start2, n);
                g_aktuelles_geraet->cid[g_aktuelles_geraet->cid_anzahl][n] = 0;
                g_aktuelles_geraet->cid_anzahl++;
                p = s + 1;
            } else {
                break;   /* unerwartetes Element -- Rest der Liste aufgeben, Gefundenes bleibt gueltig */
            }
        }
        return ende;
    }

    if (op == AML_OP_BUFFER && ist_crs && g_aktuelles_geraet) {
        uint32_t wert, verbrauch;
        if (!pkglength_lesen(aml, len, pos + 1, &wert, &verbrauch)) return 0;
        uint32_t ende = pos + 1 + wert;
        if (ende > len) return 0;
        /* Rohdaten merken (Stufe 4 wertet die Ressourcenbeschreibung
         * aus) -- Aufbau: PkgLength BufferSize(TermArg) ByteList,
         * die eigentlichen Ressourcenbytes beginnen nach BufferSize. */
        uint32_t p = pos + 1 + verbrauch;
        struct aml_scope leer = {0};
        uint32_t p2 = termarg_ueberspringen(aml, len, p, &leer);
        if (p2 && p2 <= ende) {
            g_aktuelles_geraet->crs_daten = aml + p2;
            g_aktuelles_geraet->crs_laenge = ende - p2;
        }
        return ende;
    }

    /* Nicht _HID/_CID/_CRS (oder kein aktuelles Geraet) -- falls es
     * ein einfacher Ganzzahlwert ist, als Namensvariable merken
     * (Stufe 2 braucht das fuer Store()/Lesezugriffe), sonst nur
     * ueberspringen ohne ihn zu deuten (String/Buffer/Package siehe
     * aml_exec.h fuer den bewussten Stufe-2-Umfang). */
    switch (op) {
        case AML_OP_ZERO: aml_namensvariable_schreiben(voller_pfad, 0); return pos + 1;
        case AML_OP_ONE:  aml_namensvariable_schreiben(voller_pfad, 1); return pos + 1;
        case AML_OP_ONES: aml_namensvariable_schreiben(voller_pfad, 0xFFFFFFFFFFFFFFFFULL); return pos + 1;
        case AML_OP_BYTE_PREFIX:
            if (pos + 2 > len) return 0;
            aml_namensvariable_schreiben(voller_pfad, aml[pos+1]);
            return pos + 2;
        case AML_OP_WORD_PREFIX:
            if (pos + 3 > len) return 0;
            aml_namensvariable_schreiben(voller_pfad, (uint64_t)aml[pos+1] | ((uint64_t)aml[pos+2]<<8));
            return pos + 3;
        case AML_OP_DWORD_PREFIX:
            if (pos + 5 > len) return 0;
            aml_namensvariable_schreiben(voller_pfad, (uint64_t)aml[pos+1] | ((uint64_t)aml[pos+2]<<8) |
                                         ((uint64_t)aml[pos+3]<<16) | ((uint64_t)aml[pos+4]<<24));
            return pos + 5;
        case AML_OP_QWORD_PREFIX: {
            if (pos + 9 > len) return 0;
            uint64_t w = 0;
            for (int i = 0; i < 8; i++) w |= (uint64_t)aml[pos+1+i] << (8*i);
            aml_namensvariable_schreiben(voller_pfad, w);
            return pos + 9;
        }
        default: {
            struct aml_scope leer2;
            memset(&leer2, 0, sizeof(leer2));
            return datenobjekt_ueberspringen(aml, len, pos, &leer2);
        }
    }
}

/* Vorwaertsdeklaration -- rekursiv fuer Scope/Device/PowerRes/ThermalZone. */
static uint32_t termlist_parsen(const uint8_t* aml, uint32_t len, uint32_t pos, uint32_t ende,
                                struct aml_scope scope);

/* Ein Scope/Device/PowerResource/ThermalZone betreten: PkgLength lesen,
 * NameString aufloesen (+ ggf. Zusatzfelder ueberspringen), rekursiv
 * in die TermList absteigen. Gibt die Position NACH dem gesamten
 * Konstrukt zurueck, 0 bei Fehler. */
static uint32_t scope_artig_parsen(const uint8_t* aml, uint32_t len, uint32_t pos,
                                   struct aml_scope scope, int ist_device,
                                   uint32_t zusatzbytes_vor_termlist) {
    uint32_t wert, verbrauch;
    if (!pkglength_lesen(aml, len, pos, &wert, &verbrauch)) return 0;
    uint32_t konstrukt_ende = pos + wert;
    if (konstrukt_ende > len) return 0;
    uint32_t p = pos + verbrauch;

    char pfad[AML_MAX_PFAD_LAENGE];
    uint32_t ns_verbrauch = namestring_lesen(aml, len, p, &scope, pfad, sizeof(pfad));
    if (!ns_verbrauch) return 0;
    p += ns_verbrauch;

    p += zusatzbytes_vor_termlist;
    if (p > konstrukt_ende) return 0;

    /* Neuen Scope aus dem aufgeloesten Pfad aufbauen (einfacher, als
     * die einzelnen Segmente aus pfad zurueckzuparsen: wir kennen sie
     * schon aus namestring_lesen() -- daher hier bewusst nochmal aus
     * dem String aufgeteilt, minimal doppelte Arbeit fuer klareren
     * Code). */
    struct aml_scope neuer_scope;
    memset(&neuer_scope, 0, sizeof(neuer_scope));
    {
        /* pfad ist der ANZEIGE-Pfad (Auffuell-Unterstriche schon
         * abgeschnitten, siehe scope_pfad_bauen()) -- deshalb hier
         * NICHT in festen 4er-Schritten lesen, sondern an den
         * Punkten trennen und jedes Segment beim Zurueckschreiben
         * wieder auf 4 Zeichen mit '_' auffuellen. */
        const char* q = pfad;
        if (*q == '\\') q++;
        while (*q && neuer_scope.tiefe < AML_MAX_SCOPE_TIEFE) {
            const char* seg_start = q;
            while (*q && *q != '.') q++;
            int seglen = (int)(q - seg_start);
            if (seglen > 4) seglen = 4;
            int j = 0;
            for (; j < seglen; j++) neuer_scope.segmente[neuer_scope.tiefe][j] = seg_start[j];
            for (; j < 4; j++) neuer_scope.segmente[neuer_scope.tiefe][j] = '_';
            neuer_scope.segmente[neuer_scope.tiefe][4] = 0;
            neuer_scope.tiefe++;
            if (*q == '.') q++;
        }
    }

    struct aml_geraet* voriges_geraet = g_aktuelles_geraet;
    if (ist_device) {
        g_aktuelles_geraet = geraet_anlegen(pfad);
    } else {
        /* Scope() auf ein SCHON katalogisiertes Device: echte Firmware
         * ergaenzt Geraete haeufig per Scope(\_SB.PCI0.XXXX) { Name(_PR0 ..)
         * } (SSDTs!) -- diese Namen gehoeren dann zu DIESEM Geraet. */
        for (int gi = 0; gi < g_geraete_anzahl; gi++) {
            if (strcmp(g_geraete[gi].pfad, pfad) == 0) { g_aktuelles_geraet = &g_geraete[gi]; break; }
        }
    }

    uint32_t ergebnis = termlist_parsen(aml, len, p, konstrukt_ende, neuer_scope);

    g_aktuelles_geraet = voriges_geraet;
    return ergebnis ? konstrukt_ende : 0;
}

static uint32_t termlist_parsen(const uint8_t* aml, uint32_t len, uint32_t pos, uint32_t ende,
                                struct aml_scope scope) {
    while (pos < ende) {
        uint8_t op = aml[pos];

        if (op == AML_OP_SCOPE) {
            uint32_t neu = scope_artig_parsen(aml, len, pos + 1, scope, 0, 0);
            if (!neu) { g_abbrueche++; return pos; }
            pos = neu;
            continue;
        }

        if (op == AML_OP_NAME) {
            char pfad[AML_MAX_PFAD_LAENGE];
            uint32_t p = pos + 1;
            uint32_t verbrauch = namestring_lesen(aml, len, p, &scope, pfad, sizeof(pfad));
            if (!verbrauch) { g_abbrueche++; return pos; }
            p += verbrauch;

            /* Nur das letzte Segment (der eigentliche Name, ohne
             * Pfad) zaehlt fuer den _HID/_CID/_CRS-Vergleich. */
            const char* letztes = pfad;
            for (const char* s = pfad; *s; s++) if (*s == '.') letztes = s + 1;

            uint32_t neu = datarefobject_lesen_und_merken(aml, len, p, letztes, pfad);
            if (!neu) { g_abbrueche++; return pos; }
            pos = neu;
            continue;
        }

        if (op == AML_OP_ALIAS) {
            char tmp[AML_MAX_PFAD_LAENGE];
            uint32_t p = pos + 1;
            uint32_t v1 = namestring_lesen(aml, len, p, &scope, tmp, sizeof(tmp));
            if (!v1) { g_abbrueche++; return pos; }
            p += v1;
            uint32_t v2 = namestring_lesen(aml, len, p, &scope, tmp, sizeof(tmp));
            if (!v2) { g_abbrueche++; return pos; }
            pos = p + v2;
            continue;
        }

        if (op == AML_OP_EXTERNAL) {
            char tmp[AML_MAX_PFAD_LAENGE];
            uint32_t p = pos + 1;
            uint32_t v = namestring_lesen(aml, len, p, &scope, tmp, sizeof(tmp));
            if (!v) { g_abbrueche++; return pos; }
            p += v + 2;   /* + ObjectType(1) + ArgumentCount(1) */
            if (p > ende) { g_abbrueche++; return pos; }
            pos = p;
            continue;
        }

        if (op == AML_OP_METHOD) {
            uint32_t wert, verbrauch;
            if (!pkglength_lesen(aml, len, pos + 1, &wert, &verbrauch)) { g_abbrueche++; return pos; }
            uint32_t methoden_ende = pos + 1 + wert;
            if (methoden_ende > ende) { g_abbrueche++; return pos; }
            uint32_t p = pos + 1 + verbrauch;

            char pfad[AML_MAX_PFAD_LAENGE];
            uint32_t ns = namestring_lesen(aml, len, p, &scope, pfad, sizeof(pfad));
            if (!ns) { g_abbrueche++; return pos; }
            p += ns;
            if (p >= methoden_ende) { g_abbrueche++; return pos; }
            uint8_t flags = aml[p];

            methode_registrieren(pfad, flags & 0x07, aml, p + 1, methoden_ende - (p + 1));
            /* Koerper NICHT betreten (Methodenausfuehrung ist Stufe 2) --
             * per PkgLength komplett ueberspringen. */
            pos = methoden_ende;
            continue;
        }

        if (op == AML_OP_EXT_PREFIX) {
            if (pos + 1 >= len) { g_abbrueche++; return pos; }
            uint8_t ext = aml[pos + 1];

            if (ext == AML_EXT_DEVICE) {
                uint32_t neu = scope_artig_parsen(aml, len, pos + 2, scope, 1, 0);
                if (!neu) { g_abbrueche++; return pos; }
                pos = neu;
                continue;
            }
            if (ext == AML_EXT_POWERRES) {
                /* NameString SystemLevel(1) ResourceOrder(2) TermList */
                uint32_t neu = scope_artig_parsen(aml, len, pos + 2, scope, 0, 3);
                if (!neu) { g_abbrueche++; return pos; }
                pos = neu;
                continue;
            }
            if (ext == AML_EXT_PROCESSOR) {
                /* DefProcessor := ProcessorOp PkgLength NameString
                 * ProcID(1) PblkAddr(4) PblkLen(1) TermList -- veraltet
                 * seit ACPI 6.0 (durch Device()+_HID "ACPI0007"
                 * abgeloest), aber QEMUs eigenes DSDT verwendet es
                 * trotzdem noch fuer seine CPU-Objekte, und genau DAS
                 * war die Ursache des einen dokumentierten Parse-
                 * Abbruchs (siehe XHCI_REAL_HARDWARE_BUG.md/AML_STATUS.md
                 * -- per Diagnose-Ausgabe Ext=0x83 lokalisiert). Nicht
                 * als Geraet katalogisiert (kein _HID/_ADR-Vergleich
                 * dafuer noetig), aber der TermList-Koerper wird jetzt
                 * betreten statt den ganzen Parse-Lauf abzubrechen. */
                uint32_t neu = scope_artig_parsen(aml, len, pos + 2, scope, 0, 6);
                if (!neu) { g_abbrueche++; return pos; }
                pos = neu;
                continue;
            }
            if (ext == AML_EXT_THERMALZONE) {
                uint32_t neu = scope_artig_parsen(aml, len, pos + 2, scope, 0, 0);
                if (!neu) { g_abbrueche++; return pos; }
                pos = neu;
                continue;
            }

            if (ext == AML_EXT_MUTEX || ext == AML_EXT_EVENT) {
                char tmp[AML_MAX_PFAD_LAENGE];
                uint32_t p = pos + 2;
                uint32_t v = namestring_lesen(aml, len, p, &scope, tmp, sizeof(tmp));
                if (!v) { g_abbrueche++; return pos; }
                p += v;
                if (ext == AML_EXT_MUTEX) p += 1;   /* SyncFlags */
                pos = p;
                continue;
            }

            if (ext == AML_EXT_OPREGION) {
                char regionpfad[AML_MAX_PFAD_LAENGE];
                uint32_t p = pos + 2;
                uint32_t v = namestring_lesen(aml, len, p, &scope, regionpfad, sizeof(regionpfad));
                if (!v) { g_abbrueche++; return pos; }
                p += v;
                if (p >= ende) { g_abbrueche++; return pos; }
                uint8_t space = aml[p];
                p += 1;

                int ok1, ok2;
                uint64_t region_offset = 0, region_laenge = 0;
                uint32_t p_nach_offset = konstante_auswerten(aml, len, p, &region_offset, &ok1);
                uint32_t p2 = ok1 ? p_nach_offset : termarg_ueberspringen(aml, len, p, &scope);
                if (!p2) { g_abbrueche++; return pos; }
                uint32_t p_nach_laenge = konstante_auswerten(aml, len, p2, &region_laenge, &ok2);
                uint32_t p3 = ok2 ? p_nach_laenge : termarg_ueberspringen(aml, len, p2, &scope);
                if (!p3) { g_abbrueche++; return pos; }

                if (ok1 && ok2 && g_regionen_anzahl < AML_MAX_REGIONEN) {
                    struct aml_region* r = &g_regionen[g_regionen_anzahl++];
                    size_t n = strlen(regionpfad);
                    if (n >= sizeof(r->pfad)) n = sizeof(r->pfad) - 1;
                    memcpy(r->pfad, regionpfad, n);
                    r->pfad[n] = 0;
                    r->space = space;
                    r->offset = region_offset;
                    r->laenge = region_laenge;
                    if (g_aktuelles_geraet) {
                        size_t gn = strlen(g_aktuelles_geraet->pfad);
                        if (gn >= sizeof(r->geraet_pfad)) gn = sizeof(r->geraet_pfad) - 1;
                        memcpy(r->geraet_pfad, g_aktuelles_geraet->pfad, gn);
                        r->geraet_pfad[gn] = 0;
                    } else {
                        r->geraet_pfad[0] = 0;
                    }
                }
                /* Nicht konstante Offset/Laenge (selten) -- Region
                 * bewusst NICHT katalogisiert (koennte falsch sein),
                 * aber der Parse-Lauf geht trotzdem sauber weiter. */
                pos = p3;
                continue;
            }
            if (ext == AML_EXT_DATAREGION) {
                char tmp[AML_MAX_PFAD_LAENGE];
                uint32_t p = pos + 2;
                uint32_t v = namestring_lesen(aml, len, p, &scope, tmp, sizeof(tmp));
                if (!v) { g_abbrueche++; return pos; }
                p += v;
                for (int i = 0; i < 3; i++) {
                    p = termarg_ueberspringen(aml, len, p, &scope);
                    if (!p) { g_abbrueche++; return pos; }
                }
                pos = p;
                continue;
            }
            if (ext == AML_EXT_FIELD || ext == AML_EXT_INDEXFIELD) {
                uint32_t wert, verbrauch;
                if (!pkglength_lesen(aml, len, pos + 2, &wert, &verbrauch)) { g_abbrueche++; return pos; }
                uint32_t feldende = pos + 2 + wert;
                if (feldende > ende) { g_abbrueche++; return pos; }
                uint32_t p = pos + 2 + verbrauch;

                char pfad1[AML_MAX_PFAD_LAENGE], pfad2[AML_MAX_PFAD_LAENGE];
                uint32_t v1 = namestring_lesen(aml, len, p, &scope, pfad1, sizeof(pfad1));
                if (!v1) { g_abbrueche++; return pos; }
                p += v1;

                pfad2[0] = 0;
                if (ext == AML_EXT_INDEXFIELD) {
                    uint32_t v2 = namestring_lesen(aml, len, p, &scope, pfad2, sizeof(pfad2));
                    if (!v2) { g_abbrueche++; return pos; }
                    p += v2;
                }

                if (p >= feldende) { g_abbrueche++; return pos; }
                uint8_t flags = aml[p];
                p += 1;

                /* Feldnamen sind relativ zum UMSCHLIESSENDEN Scope zu
                 * benennen (die FieldUnits selbst oeffnen KEINEN
                 * eigenen neuen Scope) -- eigener_pfad ist also der
                 * Pfad des aktuellen Scope. */
                char eigener_pfad[AML_MAX_PFAD_LAENGE];
                scope_pfad_bauen(&scope, eigener_pfad, sizeof(eigener_pfad));

                feldliste_parsen(aml, len, p, feldende, eigener_pfad,
                                 pfad1, pfad2, ext == AML_EXT_INDEXFIELD, flags & 0x0F,
                                 0, "", 0);

                pos = feldende;
                continue;
            }
            if (ext == AML_EXT_BANKFIELD) {
                /* BankField() -- wie Field(), nur dass vor jedem
                 * Zugriff ein Bank-Auswahlregister auf einen festen
                 * Wert gesetzt wird (siehe aml.h/aml_field.c). Nur
                 * ein konstanter BankValue wird unterstuetzt -- ein
                 * berechneter Ausdruck waere hier nur mit einer
                 * vollen TermArg-Auswertung (Stufe 2) sauber
                 * aufloesbar, die Stufe 1 bewusst nicht macht. */
                uint32_t wert, verbrauch;
                if (!pkglength_lesen(aml, len, pos + 2, &wert, &verbrauch)) { g_abbrueche++; return pos; }
                uint32_t feldende = pos + 2 + wert;
                if (feldende > ende) { g_abbrueche++; return pos; }
                uint32_t p = pos + 2 + verbrauch;

                char region_pfad[AML_MAX_PFAD_LAENGE], bank_pfad[AML_MAX_PFAD_LAENGE];
                uint32_t v1 = namestring_lesen(aml, len, p, &scope, region_pfad, sizeof(region_pfad));
                if (!v1) { g_abbrueche++; return pos; }
                p += v1;
                uint32_t v2 = namestring_lesen(aml, len, p, &scope, bank_pfad, sizeof(bank_pfad));
                if (!v2) { g_abbrueche++; return pos; }
                p += v2;

                int ok_bank;
                uint64_t bank_wert = 0;
                uint32_t p_nach_bank = konstante_auswerten(aml, len, p, &bank_wert, &ok_bank);
                uint32_t p2 = ok_bank ? p_nach_bank : termarg_ueberspringen(aml, len, p, &scope);
                if (!p2) { g_abbrueche++; return pos; }

                if (p2 >= feldende) { g_abbrueche++; return pos; }
                uint8_t flags = aml[p2];
                p2 += 1;

                char eigener_pfad[AML_MAX_PFAD_LAENGE];
                scope_pfad_bauen(&scope, eigener_pfad, sizeof(eigener_pfad));

                if (ok_bank) {
                    feldliste_parsen(aml, len, p2, feldende, eigener_pfad,
                                     region_pfad, "", 0, flags & 0x0F,
                                     1, bank_pfad, bank_wert);
                }
                /* Nicht-konstanter BankValue: diese Feldliste bleibt
                 * unkatalogisiert (koennte sonst falsch sein), der
                 * Parse-Lauf geht trotzdem sauber weiter. */

                pos = feldende;
                continue;
            }

            if (ext == AML_EXT_CREATE_FIELD) {
                uint32_t p = pos + 2;
                p = termarg_ueberspringen(aml, len, p, &scope); if (!p) { g_abbrueche++; return pos; }
                p = termarg_ueberspringen(aml, len, p, &scope); if (!p) { g_abbrueche++; return pos; }
                p = termarg_ueberspringen(aml, len, p, &scope); if (!p) { g_abbrueche++; return pos; }
                char tmp[AML_MAX_PFAD_LAENGE];
                uint32_t v = namestring_lesen(aml, len, p, &scope, tmp, sizeof(tmp));
                if (!v) { g_abbrueche++; return pos; }
                pos = p + v;
                continue;
            }

            if (ext == AML_EXT_ACQUIRE) {
                char tmp[AML_MAX_PFAD_LAENGE];
                uint32_t p = pos + 2;
                uint32_t v = namestring_lesen(aml, len, p, &scope, tmp, sizeof(tmp));
                if (!v) { g_abbrueche++; return pos; }
                pos = p + v + 2;   /* + Timeout (WordData) */
                continue;
            }
            if (ext == AML_EXT_RELEASE || ext == AML_EXT_RESET || ext == AML_EXT_SIGNAL) {
                char tmp[AML_MAX_PFAD_LAENGE];
                uint32_t p = pos + 2;
                uint32_t v = namestring_lesen(aml, len, p, &scope, tmp, sizeof(tmp));
                if (!v) { g_abbrueche++; return pos; }
                pos = p + v;
                continue;
            }
            if (ext == AML_EXT_WAIT) {
                char tmp[AML_MAX_PFAD_LAENGE];
                uint32_t p = pos + 2;
                uint32_t v = namestring_lesen(aml, len, p, &scope, tmp, sizeof(tmp));
                if (!v) { g_abbrueche++; return pos; }
                p += v;
                p = termarg_ueberspringen(aml, len, p, &scope);
                if (!p) { g_abbrueche++; return pos; }
                pos = p;
                continue;
            }
            if (ext == AML_EXT_STALL || ext == AML_EXT_SLEEP) {
                uint32_t p = termarg_ueberspringen(aml, len, pos + 2, &scope);
                if (!p) { g_abbrueche++; return pos; }
                pos = p;
                continue;
            }
            if (ext == AML_EXT_FROM_BCD || ext == AML_EXT_TO_BCD) {
                uint32_t p = termarg_ueberspringen(aml, len, pos + 2, &scope);
                if (!p) { g_abbrueche++; return pos; }
                if (p < len && aml[p] == 0x00) { pos = p + 1; continue; }
                char tmp[AML_MAX_PFAD_LAENGE];
                uint32_t v = namestring_lesen(aml, len, p, &scope, tmp, sizeof(tmp));
                if (!v) { g_abbrueche++; return pos; }
                pos = p + v;
                continue;
            }
            if (ext == AML_EXT_LOAD) {
                char tmp[AML_MAX_PFAD_LAENGE];
                uint32_t p = pos + 2;
                uint32_t v = namestring_lesen(aml, len, p, &scope, tmp, sizeof(tmp));
                if (!v) { g_abbrueche++; return pos; }
                p += v;
                v = namestring_lesen(aml, len, p, &scope, tmp, sizeof(tmp));
                if (!v) { g_abbrueche++; return pos; }
                pos = p + v;
                continue;
            }
            if (ext == AML_EXT_FATAL) {
                uint32_t p = pos + 2 + 1 + 4;   /* FatalType(1) FatalCode(4) */
                p = termarg_ueberspringen(aml, len, p, &scope);
                if (!p) { g_abbrueche++; return pos; }
                pos = p;
                continue;
            }
            if (ext == AML_EXT_LOADTABLE) {
                uint32_t p = pos + 2;
                for (int i = 0; i < 6; i++) {
                    p = termarg_ueberspringen(aml, len, p, &scope);
                    if (!p) { g_abbrueche++; return pos; }
                }
                pos = p;
                continue;
            }
            if (ext == AML_EXT_DEBUG || ext == AML_EXT_REVISION || ext == AML_EXT_TIMER) {
                pos = pos + 2;
                continue;
            }

            /* Unbekannter Ext-Opcode -- kein sicherer Weg weiterzukommen. */
            aml_abbruch_diagnose("[aml] Abbruch: unbekannter Ext-Opcode.", pos, op, ext);
            g_abbrueche++;
            return pos;
        }

        if (op == AML_OP_IF || op == AML_OP_WHILE) {
            uint32_t wert, verbrauch;
            if (!pkglength_lesen(aml, len, pos + 1, &wert, &verbrauch)) { g_abbrueche++; return pos; }
            uint32_t block_ende = pos + 1 + wert;
            if (block_ende > ende) { g_abbrueche++; return pos; }
            uint32_t p = pos + 1 + verbrauch;
            /* Praedikat (TermArg) NICHT auswerten (Stufe 1 fuehrt
             * nichts aus) -- nur ueberspringen, um an den
             * Blockkoerper heranzukommen. */
            p = termarg_ueberspringen(aml, len, p, &scope);
            if (!p) { g_abbrueche++; return pos; }
            /* In den Blockkoerper absteigen, um darin deklarierte
             * benannte Objekte (Device()/Method()/...) zu
             * katalogisieren -- siehe aml.h. Ein Abbruch INNERHALB
             * dieses Unterblocks bleibt auf ihn beschraenkt (eigener
             * g_abbrueche-Zaehler-Anstieg dort), der Rest dieser
             * TermList-Ebene laeuft danach normal weiter. */
            termlist_parsen(aml, len, p, block_ende, scope);
            pos = block_ende;
            continue;
        }
        if (op == AML_OP_ELSE) {
            uint32_t wert, verbrauch;
            if (!pkglength_lesen(aml, len, pos + 1, &wert, &verbrauch)) { g_abbrueche++; return pos; }
            uint32_t block_ende = pos + 1 + wert;
            if (block_ende > ende) { g_abbrueche++; return pos; }
            uint32_t p = pos + 1 + verbrauch;
            termlist_parsen(aml, len, p, block_ende, scope);
            pos = block_ende;
            continue;
        }

        if (op == AML_OP_RETURN) {
            uint32_t p = termarg_ueberspringen(aml, len, pos + 1, &scope);
            if (!p) { g_abbrueche++; return pos; }
            pos = p;
            continue;
        }
        if (op == AML_OP_NOTIFY) {
            char tmp[AML_MAX_PFAD_LAENGE];
            uint32_t p = pos + 1;
            uint32_t v = namestring_lesen(aml, len, p, &scope, tmp, sizeof(tmp));
            if (!v) { g_abbrueche++; return pos; }
            p += v;
            p = termarg_ueberspringen(aml, len, p, &scope);
            if (!p) { g_abbrueche++; return pos; }
            pos = p;
            continue;
        }
        if (op == AML_OP_STORE) {
            uint32_t p = termarg_ueberspringen(aml, len, pos + 1, &scope);
            if (!p) { g_abbrueche++; return pos; }
            if (p < len && aml[p] == 0x00) { pos = p + 1; continue; }
            char tmp[AML_MAX_PFAD_LAENGE];
            uint32_t v = namestring_lesen(aml, len, p, &scope, tmp, sizeof(tmp));
            if (!v) { g_abbrueche++; return pos; }
            pos = p + v;
            continue;
        }
        if (op == AML_OP_INCREMENT || op == AML_OP_DECREMENT) {
            char tmp[AML_MAX_PFAD_LAENGE];
            uint32_t p = pos + 1;
            uint32_t v = namestring_lesen(aml, len, p, &scope, tmp, sizeof(tmp));
            if (!v) { g_abbrueche++; return pos; }
            pos = p + v;
            continue;
        }

        if (op == AML_OP_NOOP || op == AML_OP_BREAK || op == AML_OP_CONTINUE ||
            op == AML_OP_BREAKPOINT) {
            pos = pos + 1;
            continue;
        }

        if (op == AML_OP_CREATE_DWORD || op == AML_OP_CREATE_WORD ||
            op == AML_OP_CREATE_BYTE || op == AML_OP_CREATE_BIT ||
            op == AML_OP_CREATE_QWORD) {
            uint32_t p = pos + 1;
            p = termarg_ueberspringen(aml, len, p, &scope); if (!p) { g_abbrueche++; return pos; }
            p = termarg_ueberspringen(aml, len, p, &scope); if (!p) { g_abbrueche++; return pos; }
            char tmp[AML_MAX_PFAD_LAENGE];
            uint32_t v = namestring_lesen(aml, len, p, &scope, tmp, sizeof(tmp));
            if (!v) { g_abbrueche++; return pos; }
            pos = p + v;
            continue;
        }

        if (op == AML_OP_BUFFER || op == AML_OP_PACKAGE || op == AML_OP_VARPACKAGE) {
            /* Als nackte Anweisung (Nebeneffekt/verworfener Wert) --
             * z.B. selten, aber erlaubt. Ganz normal ueberspringen. */
            uint32_t p = datenobjekt_ueberspringen(aml, len, pos, &scope);
            if (!p) { g_abbrueche++; return pos; }
            pos = p;
            continue;
        }

        /* Alles Uebrige: vermutlich eine nackte MethodInvocation
         * (Aufruf wegen Nebenwirkung, Rueckgabewert verworfen) --
         * ueber denselben Mechanismus wie in termarg_ueberspringen(). */
        {
            uint32_t p = termarg_ueberspringen(aml, len, pos, &scope);
            if (!p) {
                g_abbrueche++;
                uint8_t ext_falls_vorhanden = (op == AML_OP_EXT_PREFIX && pos + 1 < len) ? aml[pos + 1] : 0xFF;
                aml_abbruch_diagnose("[aml] TermList-Ebene wegen unbekanntem/nicht aufloesbarem Opcode abgebrochen.",
                                     pos, op, ext_falls_vorhanden);
                return pos;
            }
            pos = p;
        }
    }

    return ende;
}

int aml_katalog_aufbauen(void) {
    g_geraete_anzahl = 0;
    g_methoden_anzahl = 0;
    g_aktuelles_geraet = NULL;
    g_abbrueche = 0;

    struct { const uint8_t* aml; uint32_t len; } tabellen[17];
    int tabellen_anzahl = 0;

    struct aml_tabellenkopf { char sig[4]; uint32_t laenge; } __attribute__((packed));

    uint64_t dsdt_addr = acpi_get_dsdt();
    if (dsdt_addr) {
        struct aml_tabellenkopf* kopf = (struct aml_tabellenkopf*)dsdt_addr;
        if (kopf->sig[0]=='D'&&kopf->sig[1]=='S'&&kopf->sig[2]=='D'&&kopf->sig[3]=='T') {
            tabellen[tabellen_anzahl].aml = (const uint8_t*)(dsdt_addr + 36);
            tabellen[tabellen_anzahl].len = kopf->laenge - 36;
            tabellen_anzahl++;
        }
    }

    uint64_t ssdt_adressen[16];
    int ssdt_anzahl = acpi_alle_tabellen_sammeln("SSDT", ssdt_adressen, 16);
    for (int i = 0; i < ssdt_anzahl && tabellen_anzahl < 17; i++) {
        struct aml_tabellenkopf* kopf = (struct aml_tabellenkopf*)ssdt_adressen[i];
        tabellen[tabellen_anzahl].aml = (const uint8_t*)(ssdt_adressen[i] + 36);
        tabellen[tabellen_anzahl].len = kopf->laenge - 36;
        tabellen_anzahl++;
    }

    /* Vorlauf-Durchgang (siehe aml.h): registriert Method()-Namen und
     * -Argumentzahlen ueber ALLE Tabellen hinweg, BEVOR der eigentliche
     * Katalog-Aufbau beginnt -- damit koennen MethodInvocations, die
     * auf eine erst spaeter (im selben oder einem spaeteren SSDT)
     * deklarierte Methode verweisen, im echten Durchgang aufgeloest
     * werden. Nutzt denselben Parser noch einmal (Method-Erfassung ist
     * ohnehin ein Nebeneffekt jedes normalen Durchlaufs) -- baut aber
     * bewusst NICHT den echten Geraete-/Regionen-/Felderkatalog auf,
     * der wird danach von Grund auf neu aufgebaut. Abbrueche in DIESEM
     * Durchgang sind unkritisch (nicht gezaehlt): jede Method()-
     * Deklaration VOR einem Abbruchpunkt wurde trotzdem schon erfasst. */
    for (int t = 0; t < tabellen_anzahl; t++) {
        struct aml_scope wurzel;
        memset(&wurzel, 0, sizeof(wurzel));
        termlist_parsen(tabellen[t].aml, tabellen[t].len, 0, tabellen[t].len, wurzel);
    }

    /* Echter Durchgang -- Geraete-/Regionen-/Felderkatalog von Grund
     * auf neu (die Methodentabelle bleibt bestehen und wird von
     * methode_registrieren() bei Bedarf nur aufgefrischt, nicht
     * verdoppelt). */
    g_geraete_anzahl = 0;
    g_regionen_anzahl = 0;
    g_felder_anzahl = 0;
    g_namensvariablen_anzahl = 0;
    g_aktuelles_geraet = NULL;
    g_abbrueche = 0;

    for (int t = 0; t < tabellen_anzahl; t++) {
        struct aml_scope wurzel;
        memset(&wurzel, 0, sizeof(wurzel));
        termlist_parsen(tabellen[t].aml, tabellen[t].len, 0, tabellen[t].len, wurzel);
    }

    if (g_abbrueche > 0) {
        char meldung[96];
        int p = 0;
        const char* praefix = "[aml] Katalog aufgebaut, ";
        for (int i = 0; praefix[i]; i++) meldung[p++] = praefix[i];
        char ziffern[8]; int zi = 0; int w = g_abbrueche;
        if (w == 0) ziffern[zi++] = '0';
        while (w > 0) { ziffern[zi++] = (char)('0' + w % 10); w /= 10; }
        while (zi > 0) meldung[p++] = ziffern[--zi];
        const char* suffix = " TermList-Ebene(n) vorzeitig abgebrochen (siehe aml.h).\n";
        for (int i = 0; suffix[i]; i++) meldung[p++] = suffix[i];
        meldung[p] = 0;
        serial_debug_print(meldung);
    }

    return g_geraete_anzahl;
}

int aml_geraet_anzahl(void) { return g_geraete_anzahl; }

const struct aml_geraet* aml_geraet_get(int index) {
    if (index < 0 || index >= g_geraete_anzahl) return NULL;
    return &g_geraete[index];
}

const struct aml_geraet* aml_geraet_nach_id_suchen(const char* pnp_id) {
    for (int i = 0; i < g_geraete_anzahl; i++) {
        if (g_geraete[i].hid[0] && strcmp(g_geraete[i].hid, pnp_id) == 0) return &g_geraete[i];
        for (int c = 0; c < g_geraete[i].cid_anzahl; c++) {
            if (strcmp(g_geraete[i].cid[c], pnp_id) == 0) return &g_geraete[i];
        }
    }
    return NULL;
}
