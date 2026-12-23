/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "aml_exec.h"
#include "aml.h"
#include "aml_field.h"
#include "aml_opcodes.h"
#include "string.h"
#include "serial.h"

/*
 * Siehe aml_exec.h fuer die Gesamteinordnung und den bewussten
 * Umfang (nur Ganzzahlen, kein String/Buffer/Package/Feldzugriff).
 */

#define AML_EXEC_MAX_TIEFE     16       /* Verschachtelungstiefe bei Methodenaufrufen */
#define AML_EXEC_MAX_SCHRITTE  200000   /* Sicherheitsnetz gegen Endlosschleifen (While) */
#define AML_MAX_PAKET_ELEMENTE 16       /* fuer Return(Package(){...}), z.B. _BST(4)/_BIF(9) */

/* Ausfuehrungsrahmen einer einzelnen Methodeninstanz -- bei
 * verschachtelten Aufrufen legt jeder rekursive C-Aufruf von
 * termlist_ausfuehren() automatisch einen eigenen auf dem C-Stack an,
 * kein eigener Stapel noetig. */
struct aml_rahmen {
    uint64_t local[8];
    uint64_t arg[8];
    char     eigener_scope[AML_MAX_PFAD_LAENGE];   /* Scope, in dem die Methode selbst deklariert ist */

    int      rueckgabe_gesetzt;
    uint64_t rueckgabe_wert;
    int      rueckgabe_ist_paket;
    uint64_t rueckgabe_paket[AML_MAX_PAKET_ELEMENTE];
    int      rueckgabe_paket_anzahl;
    int      abbruch_schleife;    /* Break getroffen */
    int      naechste_runde;      /* Continue getroffen */
    int      fehler;              /* nicht unterstuetzter/ungueltiger Opcode getroffen */
    int      tiefe;               /* aktuelle Aufruftiefe, fuer die Sicherheitsgrenze */
    uint32_t schritte;             /* Sicherheitszaehler gegen Endlosschleifen, PRO aeusserem Aufruf gemeinsam gezaehlt */
};

/* ─── NameString lesen + gegen den (festen) Methoden-Scope aufloesen ───
 * Vereinfachung gegenueber aml.c: waehrend der AUSFUEHRUNG bleibt der
 * Scope fuer eine ganze Methode fest (der Scope, in dem sie selbst
 * deklariert ist) -- Scope()-Anweisungen INNERHALB eines Methodenkoerpers
 * sind in echter Firmware praktisch nie anzutreffen (schlechter Stil,
 * von keinem gaengigen ASL-Compiler erzeugt) und werden hier bewusst
 * nicht unterstuetzt (siehe aml_exec.h). */
static uint32_t namestring_lesen_aufloesen(const uint8_t* aml, uint32_t len, uint32_t pos,
                                           const char* scope, char* pfad_out, uint32_t pfad_kap) {
    uint32_t start = pos;
    char basis[AML_MAX_PFAD_LAENGE];
    size_t n = strlen(scope);
    if (n >= sizeof(basis)) n = sizeof(basis) - 1;
    memcpy(basis, scope, n);
    basis[n] = 0;

    if (pos < len && aml[pos] == AML_OP_ROOT_CHAR) {
        basis[0] = 0;
        pos++;
    } else {
        while (pos < len && aml[pos] == AML_OP_PARENT_PREFIX) {
            char* letzter_punkt = NULL;
            for (char* s = basis; *s; s++) if (*s == '.') letzter_punkt = s;
            if (letzter_punkt) *letzter_punkt = 0;
            else basis[0] = 0;
            pos++;
        }
    }

    if (pos >= len) return 0;
    uint8_t praefix = aml[pos];

    char segmente[255 * 4];   /* MultiNamePrefix erlaubt bis zu 255 Segmente */
    int segment_anzahl = 0;

    if (praefix == 0x00) {
        pos++;
    } else if (praefix == AML_OP_DUAL_NAME) {
        pos++;
        if (pos + 8 > len) return 0;
        memcpy(segmente, aml + pos, 8);
        segment_anzahl = 2;
        pos += 8;
    } else if (praefix == AML_OP_MULTI_NAME) {
        pos++;
        if (pos >= len) return 0;
        uint8_t anzahl = aml[pos];
        pos++;
        if (pos + (uint32_t)anzahl * 4 > len) return 0;
        memcpy(segmente, aml + pos, (size_t)anzahl * 4);
        segment_anzahl = anzahl;
        pos += (uint32_t)anzahl * 4;
    } else {
        if (pos + 4 > len) return 0;
        memcpy(segmente, aml + pos, 4);
        segment_anzahl = 1;
        pos += 4;
    }

    uint32_t p = 0;
    if (p + n < pfad_kap) { memcpy(pfad_out, basis, n); p = (uint32_t)n; }
    for (int i = 0; i < segment_anzahl; i++) {
        /* Auffuell-Unterstriche am Ende des Segments abschneiden --
         * gleiche kosmetische Regel wie in aml.c, damit dieselben
         * Pfade byteidentisch vergleichbar bleiben. */
        int seglen = 4;
        while (seglen > 1 && segmente[i * 4 + seglen - 1] == '_') seglen--;
        if (p > 0 && p + 1 < pfad_kap) pfad_out[p++] = '.';
        for (int j = 0; j < seglen && p + 1 < pfad_kap; j++) pfad_out[p++] = segmente[i * 4 + j];
    }
    pfad_out[p] = 0;
    return pos - start;
}

/* Vorwaertsdeklarationen -- termarg_auswerten() und termlist_ausfuehren()
 * rufen sich gegenseitig/rekursiv auf (If/While-Koerper enthalten
 * TermLists, die wiederum TermArgs enthalten, die Methodenaufrufe
 * enthalten koennen, die wieder TermLists ausfuehren...). */
static int termarg_auswerten(const uint8_t* aml, uint32_t len, uint32_t* pos,
                             struct aml_rahmen* rahmen, uint64_t* wert_out);
static int termlist_ausfuehren(const uint8_t* aml, uint32_t len, uint32_t pos, uint32_t ende,
                               struct aml_rahmen* rahmen);

static int aml_methode_aufrufen_intern(const char* pfad, const uint64_t* args, int arg_anzahl,
                                       uint64_t* ergebnis_out, int tiefe, uint32_t* schritte,
                                       int* ist_paket_out, uint64_t* paket_out, int paket_kap, int* paket_anzahl_out);

/* Wie viele Bytes ein SuperName-Ziel (Store()-Ziel, arithmetisches
 * drittes Argument, Increment/Decrement-Operand) im AML-Strom belegt
 * -- Local0-7/Arg0-6 sind je EIN Byte, alles andere ist eine
 * NameString. ECHTER FEHLER, hier gefunden und behoben: vorher wurde
 * IMMER direkt namestring_lesen_aufloesen() aufgerufen, ohne vorher
 * auf Local/Arg zu pruefen -- 0x60 (Local0) wurde dadurch als Beginn
 * eines 4-Byte-NameSeg fehlgedeutet und hat drei fremde Bytes mit
 * verschluckt (siehe Chat-Verlauf: TST4-Testfehlschlag). */
static uint32_t supername_verbrauch(const uint8_t* aml, uint32_t len, uint32_t pos, const char* scope) {
    if (pos >= len) return 0;
    uint8_t op = aml[pos];
    if (op >= AML_OP_LOCAL0 && op <= 0x67) return 1;
    if (op >= AML_OP_ARG0 && op <= 0x6E) return 1;
    char tmp[AML_MAX_PFAD_LAENGE];
    return namestring_lesen_aufloesen(aml, len, pos, scope, tmp, sizeof(tmp));
}

/* Ein SuperName-Ziel schreiben (Store()/arithmetische Ziele/
 * Increment/Decrement) -- entweder LocalX/ArgX im aktuellen Rahmen,
 * oder eine Namensvariable (siehe aml.h). NullName (Ziel verworfen,
 * z.B. "Add(a, b)" ohne drittes Argument) wird vom Aufrufer selbst
 * behandelt, kommt hier nicht vor. */
static int ziel_schreiben(const uint8_t* aml, uint32_t len, uint32_t pos, uint32_t verbrauch,
                          struct aml_rahmen* rahmen, uint64_t wert) {
    if (verbrauch == 0) return 0;
    uint8_t op = aml[pos];
    if (op >= AML_OP_LOCAL0 && op <= 0x67) { rahmen->local[op - AML_OP_LOCAL0] = wert; return 1; }
    if (op >= AML_OP_ARG0 && op <= 0x6E)   { rahmen->arg[op - AML_OP_ARG0] = wert; return 1; }

    char zielpfad[AML_MAX_PFAD_LAENGE];
    uint32_t v = namestring_lesen_aufloesen(aml, len, pos, rahmen->eigener_scope, zielpfad, sizeof(zielpfad));
    if (!v) return 0;

    /* Reihenfolge wichtig: aml_namensvariable_schreiben() legt bei
     * Bedarf NEU an und waere damit immer "erfolgreich" -- ein
     * echtes Feld wuerde nie erreicht. Deshalb erst pruefen, was der
     * Name TATSAECHLICH ist (existierende Namensvariable > Feld),
     * und nur wenn beides fehlschlaegt neu als Namensvariable
     * anlegen (Store()-Fallback fuer noch nicht deklarierte Ziele). */
    uint64_t vorhandener_wert;
    if (aml_namensvariable_lesen(zielpfad, &vorhandener_wert)) {
        return aml_namensvariable_schreiben(zielpfad, wert);
    }
    if (aml_feldwert_schreiben(zielpfad, wert)) return 1;
    return aml_namensvariable_schreiben(zielpfad, wert);
}

/* Liest ein SuperName/NameString und den Wert, den es aktuell traegt
 * (LocalX/ArgX oder Namensvariable) -- fuer Lesezugriffe (z.B.
 * Increment braucht den alten Wert, ObjectType-artige Sachen NICHT
 * unterstuetzt siehe aml_exec.h). */
static int ziel_lesen(const uint8_t* aml, uint32_t len, uint32_t pos, uint32_t verbrauch,
                      struct aml_rahmen* rahmen, uint64_t* wert_out) {
    if (verbrauch == 0) return 0;
    uint8_t op = aml[pos];
    if (op >= AML_OP_LOCAL0 && op <= 0x67) { *wert_out = rahmen->local[op - AML_OP_LOCAL0]; return 1; }
    if (op >= AML_OP_ARG0 && op <= 0x6E)   { *wert_out = rahmen->arg[op - AML_OP_ARG0]; return 1; }

    char zielpfad[AML_MAX_PFAD_LAENGE];
    uint32_t v = namestring_lesen_aufloesen(aml, len, pos, rahmen->eigener_scope, zielpfad, sizeof(zielpfad));
    if (!v) return 0;
    if (aml_namensvariable_lesen(zielpfad, wert_out)) return 1;
    return aml_feldwert_lesen(zielpfad, wert_out);
}

static int termarg_auswerten(const uint8_t* aml, uint32_t len, uint32_t* pos,
                             struct aml_rahmen* rahmen, uint64_t* wert_out) {
    if (rahmen->fehler) return 0;
    if (*pos >= len) { rahmen->fehler = 1; return 0; }
    uint8_t op = aml[*pos];

    if (op >= AML_OP_LOCAL0 && op <= 0x67) { *wert_out = rahmen->local[op - AML_OP_LOCAL0]; (*pos)++; return 1; }
    if (op >= AML_OP_ARG0 && op <= 0x6E)   { *wert_out = rahmen->arg[op - AML_OP_ARG0]; (*pos)++; return 1; }

    switch (op) {
        case AML_OP_ZERO: *wert_out = 0; (*pos)++; return 1;
        case AML_OP_ONE:  *wert_out = 1; (*pos)++; return 1;
        case AML_OP_ONES: *wert_out = 0xFFFFFFFFFFFFFFFFULL; (*pos)++; return 1;
        case AML_OP_BYTE_PREFIX:
            if (*pos + 2 > len) { rahmen->fehler = 1; return 0; }
            *wert_out = aml[*pos + 1]; *pos += 2; return 1;
        case AML_OP_WORD_PREFIX:
            if (*pos + 3 > len) { rahmen->fehler = 1; return 0; }
            *wert_out = (uint64_t)aml[*pos+1] | ((uint64_t)aml[*pos+2]<<8);
            *pos += 3; return 1;
        case AML_OP_DWORD_PREFIX:
            if (*pos + 5 > len) { rahmen->fehler = 1; return 0; }
            *wert_out = (uint64_t)aml[*pos+1] | ((uint64_t)aml[*pos+2]<<8) |
                       ((uint64_t)aml[*pos+3]<<16) | ((uint64_t)aml[*pos+4]<<24);
            *pos += 5; return 1;
        case AML_OP_QWORD_PREFIX: {
            if (*pos + 9 > len) { rahmen->fehler = 1; return 0; }
            uint64_t w = 0;
            for (int i = 0; i < 8; i++) w |= (uint64_t)aml[*pos+1+i] << (8*i);
            *wert_out = w; *pos += 9; return 1;
        }

        /* Zwei Operanden + Ziel */
        case AML_OP_ADD: case AML_OP_SUBTRACT: case AML_OP_MULTIPLY:
        case AML_OP_SHL: case AML_OP_SHR: case AML_OP_AND: case AML_OP_NAND:
        case AML_OP_OR: case AML_OP_NOR: case AML_OP_XOR: case AML_OP_MOD: {
            uint32_t p = *pos + 1;
            uint64_t a, b;
            if (!termarg_auswerten(aml, len, &p, rahmen, &a)) return 0;
            if (!termarg_auswerten(aml, len, &p, rahmen, &b)) return 0;
            uint64_t ergebnis;
            switch (op) {
                case AML_OP_ADD:      ergebnis = a + b; break;
                case AML_OP_SUBTRACT: ergebnis = a - b; break;
                case AML_OP_MULTIPLY: ergebnis = a * b; break;
                case AML_OP_SHL:      ergebnis = (b >= 64) ? 0 : (a << b); break;
                case AML_OP_SHR:      ergebnis = (b >= 64) ? 0 : (a >> b); break;
                case AML_OP_AND:      ergebnis = a & b; break;
                case AML_OP_NAND:     ergebnis = ~(a & b); break;
                case AML_OP_OR:       ergebnis = a | b; break;
                case AML_OP_NOR:      ergebnis = ~(a | b); break;
                case AML_OP_XOR:      ergebnis = a ^ b; break;
                default:              ergebnis = (b == 0) ? 0 : (a % b); break;   /* Mod, Division durch 0 -> 0 statt Absturz */
            }
            if (p < len && aml[p] == 0x00) { p++; }
            else {
                uint32_t v = supername_verbrauch(aml, len, p, rahmen->eigener_scope);
                if (!v) { rahmen->fehler = 1; return 0; }
                if (!ziel_schreiben(aml, len, p, v, rahmen, ergebnis)) { rahmen->fehler = 1; return 0; }
                p += v;
            }
            *pos = p;
            *wert_out = ergebnis;
            return 1;
        }

        case AML_OP_DIVIDE: {
            uint32_t p = *pos + 1;
            uint64_t dividend, divisor;
            if (!termarg_auswerten(aml, len, &p, rahmen, &dividend)) return 0;
            if (!termarg_auswerten(aml, len, &p, rahmen, &divisor)) return 0;
            uint64_t rest = (divisor == 0) ? 0 : (dividend % divisor);
            uint64_t quotient = (divisor == 0) ? 0 : (dividend / divisor);
            for (int i = 0; i < 2; i++) {
                if (p < len && aml[p] == 0x00) { p++; continue; }
                uint32_t v = supername_verbrauch(aml, len, p, rahmen->eigener_scope);
                if (!v) { rahmen->fehler = 1; return 0; }
                ziel_schreiben(aml, len, p, v, rahmen, (i == 0) ? rest : quotient);
                p += v;
            }
            *pos = p;
            *wert_out = quotient;
            return 1;
        }

        case AML_OP_NOT: case AML_OP_FINDSETLEFT: case AML_OP_FINDSETRIGHT: {
            uint32_t p = *pos + 1;
            uint64_t a;
            if (!termarg_auswerten(aml, len, &p, rahmen, &a)) return 0;
            uint64_t ergebnis;
            if (op == AML_OP_NOT) ergebnis = ~a;
            else if (op == AML_OP_FINDSETLEFT) {
                ergebnis = 0;
                for (int b = 63; b >= 0; b--) if (a & (1ULL << b)) { ergebnis = (uint64_t)b + 1; break; }
            } else {
                ergebnis = 0;
                for (int b = 0; b < 64; b++) if (a & (1ULL << b)) { ergebnis = (uint64_t)b + 1; break; }
            }
            if (p < len && aml[p] == 0x00) p++;
            else {
                uint32_t v = supername_verbrauch(aml, len, p, rahmen->eigener_scope);
                if (!v) { rahmen->fehler = 1; return 0; }
                ziel_schreiben(aml, len, p, v, rahmen, ergebnis);
                p += v;
            }
            *pos = p;
            *wert_out = ergebnis;
            return 1;
        }

        case AML_OP_LNOT: {
            /* Sonderfall nach ACPI 6.5, Tabelle 20.2: LNotOp direkt
             * gefolgt von LequalOp/LlessOp/LgreaterOp bildet die
             * zusammengesetzten Vergleiche LNotEqual/LLessEqual/
             * LGreaterEqual (0x92 0x93/0x94/0x95) -- KEIN eigenstaendiges
             * LNot auf ein einzelnes Folgeergebnis. */
            if (*pos + 1 < len && (aml[*pos+1]==AML_OP_LEQUAL || aml[*pos+1]==AML_OP_LLESS || aml[*pos+1]==AML_OP_LGREATER)) {
                uint8_t basis_op = aml[*pos + 1];
                uint32_t p = *pos + 2;
                uint64_t a, b;
                if (!termarg_auswerten(aml, len, &p, rahmen, &a)) return 0;
                if (!termarg_auswerten(aml, len, &p, rahmen, &b)) return 0;
                int basis;
                if (basis_op == AML_OP_LEQUAL) basis = (a == b);
                else if (basis_op == AML_OP_LLESS) basis = (a < b);
                else basis = (a > b);
                *pos = p;
                *wert_out = !basis;
                return 1;
            }
            uint32_t p = *pos + 1;
            uint64_t a;
            if (!termarg_auswerten(aml, len, &p, rahmen, &a)) return 0;
            *pos = p;
            *wert_out = !a;
            return 1;
        }
        case AML_OP_LAND: case AML_OP_LOR:
        case AML_OP_LEQUAL: case AML_OP_LGREATER: case AML_OP_LLESS: {
            uint32_t p = *pos + 1;
            uint64_t a, b;
            if (!termarg_auswerten(aml, len, &p, rahmen, &a)) return 0;
            if (!termarg_auswerten(aml, len, &p, rahmen, &b)) return 0;
            uint64_t ergebnis;
            switch (op) {
                case AML_OP_LAND:     ergebnis = (a && b); break;
                case AML_OP_LOR:      ergebnis = (a || b); break;
                case AML_OP_LEQUAL:   ergebnis = (a == b); break;
                case AML_OP_LGREATER: ergebnis = (a > b); break;
                default:              ergebnis = (a < b); break;
            }
            *pos = p;
            *wert_out = ergebnis;
            return 1;
        }

        case AML_OP_OBJECTTYPE: {
            /* DefObjectType := ObjectTypeOp SuperName -- Rueckgabe der
             * ACPI-Typkonstante (6.5, Tabelle 19.10 der ASL-Grammatik/
             * "Object Type" in 20.3.5.5). BEWUSSTE VEREINFACHUNG:
             * dieser Interpreter fuehrt keine echten Objekttypen, nur
             * Ganzzahlen an Namen -- die Klassifizierung erfolgt daher
             * strukturell (Methode/Feld/Geraet/Namensvariable/
             * Local-Arg), nicht anhand eines gespeicherten Typtags. */
            uint32_t p = *pos + 1;
            uint8_t sop = (p < len) ? aml[p] : 0xFF;
            uint32_t typ = 0;   /* 0 = Uninitialized */
            if ((sop >= AML_OP_LOCAL0 && sop <= 0x67) || (sop >= AML_OP_ARG0 && sop <= 0x6E)) {
                typ = 1;   /* Integer -- Locals/Args sind bei uns immer Ganzzahlen */
                p += 1;
            } else {
                char zielpfad[AML_MAX_PFAD_LAENGE];
                uint32_t v = namestring_lesen_aufloesen(aml, len, p, rahmen->eigener_scope, zielpfad, sizeof(zielpfad));
                if (!v) { rahmen->fehler = 1; return 0; }
                p += v;
                const uint8_t* m_aml; uint32_t m_start, m_laenge; uint8_t m_argc;
                uint64_t dummy; struct aml_feld f_dummy;
                if (aml_methode_suchen(zielpfad, &m_aml, &m_start, &m_laenge, &m_argc)) typ = 8;        /* Method */
                else if (aml_feld_suchen(zielpfad, &f_dummy)) typ = 5;                                  /* FieldUnit */
                else if (aml_namensvariable_lesen(zielpfad, &dummy)) typ = 1;                           /* Integer */
                /* Sonst 0 (Uninitialized) -- z.B. ein noch nicht
                 * deklariertes Ziel, oder eines von einem Typ (Device,
                 * Package, ...), den wir hier nicht unterscheiden. */
            }
            *pos = p;
            *wert_out = typ;
            return 1;
        }

        case AML_OP_SIZEOF: {
            /* DefSizeOf := SizeOfOp SuperName. Fuer String/Buffer waere
             * das die Byte-/Zeichenlaenge, fuer Package die Element-
             * anzahl -- da dieser Interpreter nur Ganzzahlen fuehrt,
             * ist die einzig ehrliche Antwort die Groesse EINER
             * Ganzzahl (8 Byte, siehe _REV=2 oben), NIE geraten fuer
             * String/Buffer/Package (die kennen wir nicht). */
            uint32_t p = *pos + 1;
            uint8_t sop = (p < len) ? aml[p] : 0xFF;
            if ((sop >= AML_OP_LOCAL0 && sop <= 0x67) || (sop >= AML_OP_ARG0 && sop <= 0x6E)) {
                p += 1;
            } else {
                char zielpfad[AML_MAX_PFAD_LAENGE];
                uint32_t v = namestring_lesen_aufloesen(aml, len, p, rahmen->eigener_scope, zielpfad, sizeof(zielpfad));
                if (!v) { rahmen->fehler = 1; return 0; }
                p += v;
                uint64_t dummy;
                if (!aml_namensvariable_lesen(zielpfad, &dummy) && !aml_feldwert_lesen(zielpfad, &dummy)) {
                    rahmen->fehler = 1;
                    return 0;
                }
            }
            *pos = p;
            *wert_out = 8;
            return 1;
        }

        case AML_OP_INCREMENT: case AML_OP_DECREMENT: {
            uint32_t p = *pos + 1;
            uint32_t v = supername_verbrauch(aml, len, p, rahmen->eigener_scope);
            if (!v) { rahmen->fehler = 1; return 0; }
            uint64_t alt;
            if (!ziel_lesen(aml, len, p, v, rahmen, &alt)) { rahmen->fehler = 1; return 0; }
            uint64_t neu = (op == AML_OP_INCREMENT) ? alt + 1 : alt - 1;
            ziel_schreiben(aml, len, p, v, rahmen, neu);
            *pos = p + v;
            *wert_out = neu;
            return 1;
        }

        default: {
            /* Ext-Opcodes (Revision/Timer/Debug -- die einzigen fuer
             * Stufe 2 unterstuetzten, alles andere gilt als Fehler) */
            if (op == AML_OP_EXT_PREFIX) {
                if (*pos + 1 >= len) { rahmen->fehler = 1; return 0; }
                uint8_t ext = aml[*pos + 1];
                if (ext == AML_EXT_REVISION) { *wert_out = 2; *pos += 2; return 1; }   /* ACPI-Revision, 2 = ACPI 2.0+ */
                if (ext == AML_EXT_DEBUG)    { *wert_out = 0; *pos += 2; return 1; }   /* Debug-Objekt -- als Lesequelle 0, siehe aml_exec.h */

                if (ext == AML_EXT_COND_REFOF) {
                    /* DefCondRefOf := CondRefOfOp SuperName Target --
                     * die in echter Firmware sehr haeufige "gibt es
                     * <Name>?"-Abwaertskompatibilitaetspruefung (z.B.
                     * If(CondRefOf(_OSC))). Quelle wird NICHT wie ein
                     * normaler TermArg ausgewertet (ein nicht
                     * existierender Name darf hier gerade NICHT zum
                     * Fehler fuehren) -- nur auf Existenz geprueft. */
                    uint32_t p = *pos + 2;
                    uint32_t sv = supername_verbrauch(aml, len, p, rahmen->eigener_scope);
                    if (!sv) { rahmen->fehler = 1; return 0; }
                    uint8_t sop = aml[p];
                    int gefunden;
                    if ((sop >= AML_OP_LOCAL0 && sop <= 0x67) || (sop >= AML_OP_ARG0 && sop <= 0x6E)) {
                        gefunden = 1;   /* Local/Arg existieren immer */
                    } else {
                        char zielpfad[AML_MAX_PFAD_LAENGE];
                        uint32_t zv = namestring_lesen_aufloesen(aml, len, p, rahmen->eigener_scope, zielpfad, sizeof(zielpfad));
                        if (!zv) { rahmen->fehler = 1; return 0; }
                        const uint8_t* m_aml; uint32_t m_start, m_laenge; uint8_t m_argc;
                        uint64_t dummy; struct aml_feld f_dummy;
                        gefunden = aml_methode_suchen(zielpfad, &m_aml, &m_start, &m_laenge, &m_argc)
                                || aml_namensvariable_lesen(zielpfad, &dummy)
                                || aml_feld_suchen(zielpfad, &f_dummy);
                    }
                    p += sv;
                    if (p < len && aml[p] == 0x00) { p++; }
                    else {
                        uint32_t tv = supername_verbrauch(aml, len, p, rahmen->eigener_scope);
                        if (!tv) { rahmen->fehler = 1; return 0; }
                        ziel_schreiben(aml, len, p, tv, rahmen, gefunden ? 1 : 0);
                        p += tv;
                    }
                    *pos = p;
                    *wert_out = gefunden ? 1 : 0;
                    return 1;
                }

                if (ext == AML_EXT_ACQUIRE) {
                    /* DefAcquire := AcquireOp MutexObject Timeout(Word).
                     * Kein echtes Mutex/keine echte Nebenlaeufigkeit in
                     * diesem Projekt -- wird immer als sofort erfolgreich
                     * erworben behandelt (Rueckgabe 0 = kein Timeout,
                     * siehe ACPI 6.5 19.6.3), siehe aml_exec.h. */
                    uint32_t p = *pos + 2;
                    uint32_t v = supername_verbrauch(aml, len, p, rahmen->eigener_scope);
                    if (!v) { rahmen->fehler = 1; return 0; }
                    p += v;
                    if (p + 2 > len) { rahmen->fehler = 1; return 0; }
                    p += 2;   /* Timeout -- ignoriert */
                    *pos = p;
                    *wert_out = 0;
                    return 1;
                }
                if (ext == AML_EXT_RELEASE || ext == AML_EXT_RESET || ext == AML_EXT_SIGNAL) {
                    /* Release(Mutex)/Reset(Event)/Signal(Event) -- alle
                     * drei nur "MutexObject"/"EventObject" als einziges
                     * Argument, kein Rueckgabewert von Belang. Bewusstes
                     * No-Op (siehe Acquire oben), siehe aml_exec.h. */
                    uint32_t p = *pos + 2;
                    uint32_t v = supername_verbrauch(aml, len, p, rahmen->eigener_scope);
                    if (!v) { rahmen->fehler = 1; return 0; }
                    p += v;
                    *pos = p;
                    *wert_out = 0;
                    return 1;
                }
                if (ext == AML_EXT_WAIT) {
                    /* DefWait := WaitOp EventObject Operand(Timeout) --
                     * bewusstes No-Op, "immer sofort signalisiert"
                     * (Rueckgabe 0 = kein Timeout), siehe aml_exec.h. */
                    uint32_t p = *pos + 2;
                    uint32_t v = supername_verbrauch(aml, len, p, rahmen->eigener_scope);
                    if (!v) { rahmen->fehler = 1; return 0; }
                    p += v;
                    uint64_t dummy;
                    if (!termarg_auswerten(aml, len, &p, rahmen, &dummy)) return 0;
                    *pos = p;
                    *wert_out = 0;
                    return 1;
                }

                rahmen->fehler = 1;
                return 0;
            }

            /* ─── _OSI(String) -- der ACPI-"Sind wir Windows?"-Check ───
             * _OSI ist eine vom Betriebssystem/ACPI-Interpreter
             * bereitgestellte, global unter der Wurzel verfuegbare
             * Pseudo-Methode (ACPI 6.5, 5.7.3) -- kein normales, im
             * DSDT deklariertes Objekt. AML-Code ruft sie ueblicherweise
             * unqualifiziert als "_OSI(<String>)" auf, um zu fragen
             * "unterstuetzt das Betriebssystem Feature X" und verzweigt
             * je nach Antwort oft in einen moderneren vs. einen
             * aelteren/generischen Initialisierungspfad (z.B. fuer
             * Takt-/Power-Setup). Reale Betriebssysteme (Windows UND
             * Linux) beantworten praktisch JEDE "Windows ..."-Anfrage
             * mit "ja" -- eine seit ueber einem Jahrzehnt dokumentierte,
             * bewusste Praxis, um vom Hersteller den best unterstuetzten
             * Codepfad zu bekommen (Linux tut das ausdruecklich in
             * seiner eigenen osi_setup_ids-Tabelle, inkl. des woertlichen
             * Strings "Linux").
             *
             * Ohne diese Antwort haette unser Interpreter JEDEN
             * "If(_OSI(...))"-Zweig als "nicht gefunden" behandelt (kein
             * von uns katalogisiertes Objekt) und die Auswertung
             * abgebrochen -- das koennte _PS0/_INI-Methoden dazu bringen,
             * einen aelteren/generischen statt des vom Hersteller fuer
             * moderne Betriebssysteme vorgesehenen Pfads zu nehmen, mit
             * potenziell fehlender Takt-/Power-Initialisierung (siehe
             * XHCI_REAL_HARDWARE_BUG.md). */
            {
                uint32_t osi_pos = *pos;
                if (osi_pos < len && aml[osi_pos] == AML_OP_ROOT_CHAR) osi_pos++;   /* "\_OSI" ebenfalls erkennen */
                if (osi_pos + 4 <= len && aml[osi_pos] == '_' && aml[osi_pos+1] == 'O' &&
                    aml[osi_pos+2] == 'S' && aml[osi_pos+3] == 'I') {
                    uint32_t p = osi_pos + 4;
                    if (p < len && aml[p] == AML_OP_STRING_PREFIX) {
                        uint32_t start = p + 1;
                        uint32_t sp = start;
                        while (sp < len && aml[sp] != 0x00) sp++;
                        if (sp >= len) { rahmen->fehler = 1; return 0; }
                        uint32_t slen = sp - start;

                        int unterstuetzt = 0;
                        if (slen >= 7 && memcmp(aml + start, "Windows", 7) == 0) unterstuetzt = 1;
                        else if (slen == 5 && memcmp(aml + start, "Linux", 5) == 0) unterstuetzt = 1;

                        *pos = sp + 1;
                        *wert_out = unterstuetzt ? 1 : 0;
                        return 1;
                    }
                }
            }

            /* Vermutlich eine MethodInvocation ODER eine reine
             * Namensvariable (ohne Argumente gelesen). */
            char pfad[AML_MAX_PFAD_LAENGE];
            uint32_t v = namestring_lesen_aufloesen(aml, len, *pos, rahmen->eigener_scope, pfad, sizeof(pfad));
            if (!v) { rahmen->fehler = 1; return 0; }
            uint32_t p = *pos + v;

            const uint8_t* m_aml; uint32_t m_start, m_laenge; uint8_t m_argc;
            if (aml_methode_suchen(pfad, &m_aml, &m_start, &m_laenge, &m_argc)) {
                uint64_t args[7];
                int argc = (m_argc > 7) ? 7 : m_argc;
                for (int i = 0; i < argc; i++) {
                    if (!termarg_auswerten(aml, len, &p, rahmen, &args[i])) return 0;
                }
                if (rahmen->tiefe + 1 > AML_EXEC_MAX_TIEFE) {
                    serial_debug_print("[aml_exec] Maximale Aufruftiefe erreicht -- abgebrochen.\n");
                    rahmen->fehler = 1;
                    return 0;
                }
                uint64_t ergebnis = 0;
                if (!aml_methode_aufrufen_intern(pfad, args, argc, &ergebnis, rahmen->tiefe + 1, &rahmen->schritte,
                                                 NULL, NULL, 0, NULL)) {
                    rahmen->fehler = 1;
                    return 0;
                }
                *pos = p;
                *wert_out = ergebnis;
                return 1;
            }

            uint64_t wert;
            if (aml_namensvariable_lesen(pfad, &wert)) {
                *pos = p;
                *wert_out = wert;
                return 1;
            }
            if (aml_feldwert_lesen(pfad, &wert)) {
                *pos = p;
                *wert_out = wert;
                return 1;
            }

            /* Weder Methode noch bekannte Namensvariable/Feld --
             * nicht unterstuetzt (String/Buffer/Package-
             * Namensvariablen werden in Stufe 2 gar nicht erst
             * gefuehrt, siehe aml_exec.h). */
            rahmen->fehler = 1;
            return 0;
        }
    }
}

static int termlist_ausfuehren(const uint8_t* aml, uint32_t len, uint32_t pos, uint32_t ende,
                               struct aml_rahmen* rahmen) {
    while (pos < ende && !rahmen->fehler && !rahmen->rueckgabe_gesetzt &&
          !rahmen->abbruch_schleife && !rahmen->naechste_runde) {
        if (++rahmen->schritte > AML_EXEC_MAX_SCHRITTE) {
            serial_debug_print("[aml_exec] Sicherheitsgrenze erreicht (vermutlich Endlosschleife) -- abgebrochen.\n");
            rahmen->fehler = 1;
            return 0;
        }

        uint8_t op = aml[pos];

        if (op == AML_OP_NOOP || op == AML_OP_BREAKPOINT) { pos++; continue; }
        if (op == AML_OP_BREAK)    { rahmen->abbruch_schleife = 1; return 1; }
        if (op == AML_OP_CONTINUE) { rahmen->naechste_runde = 1; return 1; }

        if (op == AML_OP_RETURN) {
            uint32_t p = pos + 1;

            /* Sonderfall: Return(Package(){...}) mit einfachen
             * Ganzzahlkonstanten als Elementen -- deckt _BST/_BIF und
             * aehnliche Methoden ab, OHNE die volle Package-Sprache
             * zu unterstuetzen (siehe aml_exec.h). Nur eine flache
             * Liste von Konstanten, keine verschachtelten Pakete/
             * Strings/Buffer als Elemente. */
            if (p < ende && aml[p] == AML_OP_PACKAGE) {
                uint32_t pp = p + 1;
                uint8_t lead = aml[pp];
                uint32_t folge = (lead >> 6) & 0x03;
                uint32_t pkgval = (folge == 0) ? (lead & 0x3F) : (lead & 0x0F);
                for (uint32_t i = 0; i < folge; i++) pkgval |= ((uint32_t)aml[pp + 1 + i]) << (4 + 8 * i);
                uint32_t pkg_ende = pp + pkgval;
                pp += 1 + folge;
                if (pp >= len || pkg_ende > ende) { rahmen->fehler = 1; return 0; }

                uint8_t numelem = aml[pp];
                pp++;

                rahmen->rueckgabe_paket_anzahl = 0;
                for (uint8_t i = 0; i < numelem && pp < pkg_ende; i++) {
                    /* String-Elemente (z.B. Modell/Seriennummer in
                     * _BIF) koennen wir als Ganzzahl nicht sinnvoll
                     * auswerten -- statt die GESAMTE Paketauswertung
                     * daran scheitern zu lassen, ueberspringen wir
                     * gezielt nur dieses eine Element (Platzhalter 0)
                     * und machen mit dem naechsten weiter. */
                    if (pp < len && aml[pp] == AML_OP_STRING_PREFIX) {
                        uint32_t sp = pp + 1;
                        while (sp < pkg_ende && aml[sp] != 0x00) sp++;
                        if (sp >= pkg_ende) { rahmen->fehler = 1; return 0; }
                        pp = sp + 1;
                        if (rahmen->rueckgabe_paket_anzahl < AML_MAX_PAKET_ELEMENTE) {
                            rahmen->rueckgabe_paket[rahmen->rueckgabe_paket_anzahl++] = 0;
                        }
                        continue;
                    }

                    uint64_t elemwert;
                    if (!termarg_auswerten(aml, len, &pp, rahmen, &elemwert)) {
                        rahmen->fehler = 1;
                        return 0;
                    }
                    if (rahmen->rueckgabe_paket_anzahl < AML_MAX_PAKET_ELEMENTE) {
                        rahmen->rueckgabe_paket[rahmen->rueckgabe_paket_anzahl++] = elemwert;
                    }
                }

                rahmen->rueckgabe_ist_paket = 1;
                rahmen->rueckgabe_gesetzt = 1;
                rahmen->rueckgabe_wert = (rahmen->rueckgabe_paket_anzahl > 0) ? rahmen->rueckgabe_paket[0] : 0;
                return 1;
            }

            uint64_t wert = 0;
            /* Return() ohne Argument ist erlaubt (naechstes Byte
             * gehoert dann schon nicht mehr zu diesem Statement) --
             * erkennbar daran, dass an dieser Stelle kein gueltiges
             * TermArg beginnt. Wir werten grosszuegig aus: schlaegt
             * die Auswertung fehl UND wir sind schon am Ende der
             * TermList, war es ein leeres Return(). */
            if (p < ende) {
                uint32_t vor_fehler = rahmen->fehler;
                if (!termarg_auswerten(aml, len, &p, rahmen, &wert)) {
                    if (p >= ende) { rahmen->fehler = vor_fehler; wert = 0; }
                    else return 0;
                }
            }
            rahmen->rueckgabe_gesetzt = 1;
            rahmen->rueckgabe_wert = wert;
            return 1;
        }

        if (op == AML_OP_IF) {
            uint32_t p = pos + 1;
            /* PkgLength selbst lesen (dieselbe Kodierung wie in aml.c,
             * hier bewusst minimal dupliziert -- eine gemeinsame
             * Funktion waere fuer nur diese eine Stelle Overkill). */
            uint8_t lead = aml[p];
            uint32_t folge = (lead >> 6) & 0x03;
            uint32_t wert_pkg = (folge == 0) ? (lead & 0x3F) : (lead & 0x0F);
            for (uint32_t i = 0; i < folge; i++) wert_pkg |= ((uint32_t)aml[p+1+i]) << (4+8*i);
            uint32_t if_ende = p + wert_pkg;
            p += 1 + folge;

            uint64_t bedingung;
            if (!termarg_auswerten(aml, len, &p, rahmen, &bedingung)) return 0;

            if (bedingung) {
                if (!termlist_ausfuehren(aml, len, p, if_ende, rahmen)) return 0;
                /* Ein direkt folgendes Else ueberspringen. */
                if (if_ende < ende && aml[if_ende] == AML_OP_ELSE) {
                    uint8_t l2 = aml[if_ende + 1];
                    uint32_t f2 = (l2 >> 6) & 0x03;
                    uint32_t w2 = (f2 == 0) ? (l2 & 0x3F) : (l2 & 0x0F);
                    for (uint32_t i = 0; i < f2; i++) w2 |= ((uint32_t)aml[if_ende+2+i]) << (4+8*i);
                    pos = if_ende + 1 + w2;
                } else {
                    pos = if_ende;
                }
            } else {
                if (if_ende < ende && aml[if_ende] == AML_OP_ELSE) {
                    uint8_t l2 = aml[if_ende + 1];
                    uint32_t f2 = (l2 >> 6) & 0x03;
                    uint32_t w2 = (f2 == 0) ? (l2 & 0x3F) : (l2 & 0x0F);
                    for (uint32_t i = 0; i < f2; i++) w2 |= ((uint32_t)aml[if_ende+2+i]) << (4+8*i);
                    uint32_t else_body_start = if_ende + 1 + f2 + 1;
                    uint32_t else_ende = if_ende + 1 + w2;
                    if (!termlist_ausfuehren(aml, len, else_body_start, else_ende, rahmen)) return 0;
                    pos = else_ende;
                } else {
                    pos = if_ende;
                }
            }
            continue;
        }

        if (op == AML_OP_WHILE) {
            uint32_t p = pos + 1;
            uint8_t lead = aml[p];
            uint32_t folge = (lead >> 6) & 0x03;
            uint32_t wert_pkg = (folge == 0) ? (lead & 0x3F) : (lead & 0x0F);
            for (uint32_t i = 0; i < folge; i++) wert_pkg |= ((uint32_t)aml[p+1+i]) << (4+8*i);
            uint32_t while_ende = p + wert_pkg;
            uint32_t praedikat_start = p + 1 + folge;

            for (;;) {
                if (++rahmen->schritte > AML_EXEC_MAX_SCHRITTE) {
                    serial_debug_print("[aml_exec] Sicherheitsgrenze erreicht (While-Schleife) -- abgebrochen.\n");
                    rahmen->fehler = 1;
                    return 0;
                }
                uint32_t pp = praedikat_start;
                uint64_t bedingung;
                if (!termarg_auswerten(aml, len, &pp, rahmen, &bedingung)) return 0;
                if (!bedingung) break;

                if (!termlist_ausfuehren(aml, len, pp, while_ende, rahmen)) return 0;
                if (rahmen->abbruch_schleife) { rahmen->abbruch_schleife = 0; break; }
                if (rahmen->naechste_runde) { rahmen->naechste_runde = 0; continue; }
                if (rahmen->rueckgabe_gesetzt || rahmen->fehler) return rahmen->fehler ? 0 : 1;
            }
            pos = while_ende;
            continue;
        }

        if (op == AML_OP_ELSE) {
            /* Ein Else ohne vorangehendes If auf dieser Ebene sollte
             * nie vorkommen (das If oben ueberspringt sein Else
             * bereits selbst) -- rein vorsichtshalber sauber
             * ueberspringen statt falsch zu interpretieren. */
            uint8_t lead = aml[pos + 1];
            uint32_t folge = (lead >> 6) & 0x03;
            uint32_t wert_pkg = (folge == 0) ? (lead & 0x3F) : (lead & 0x0F);
            for (uint32_t i = 0; i < folge; i++) wert_pkg |= ((uint32_t)aml[pos+2+i]) << (4+8*i);
            pos = pos + 1 + wert_pkg;
            continue;
        }

        if (op == AML_OP_NOTIFY) {
            /* DefNotify := NotifyOp NotifyObject NotifyValue -- kein
             * Empfaenger vorhanden (kein ACPI-Geraetetreiber-Framework,
             * das auf Notify() reagiert), deshalb bewusstes No-Op:
             * beide Operanden werden korrekt ueberlesen/ausgewertet
             * (damit die TermList danach an der richtigen Stelle
             * weitermacht), der Effekt wird aber verworfen. Siehe
             * aml_exec.h. */
            uint32_t p = pos + 1;
            uint32_t v = supername_verbrauch(aml, len, p, rahmen->eigener_scope);
            if (!v) { rahmen->fehler = 1; return 0; }
            p += v;
            uint64_t wert;
            if (!termarg_auswerten(aml, len, &p, rahmen, &wert)) return 0;
            pos = p;
            continue;
        }

        /* Store() gesondert (statt ueber termarg_auswerten, weil das
         * Ziel hier IMMER eine SuperName ist, kein optionales
         * drittes Argument wie bei Add & Co). */
        if (op == AML_OP_STORE) {
            uint32_t p = pos + 1;
            uint64_t wert;
            if (!termarg_auswerten(aml, len, &p, rahmen, &wert)) return 0;
            if (p < len && aml[p] == 0x00) { pos = p + 1; continue; }
            uint32_t v = supername_verbrauch(aml, len, p, rahmen->eigener_scope);
            if (!v) { rahmen->fehler = 1; return 0; }
            ziel_schreiben(aml, len, p, v, rahmen, wert);
            pos = p + v;
            continue;
        }

        /* Alles Uebrige als Ausdruck auswerten und den Wert verwerfen
         * (Anweisung wegen Nebeneffekt: Increment/Decrement als
         * nackte Anweisung, ein verworfener Methodenaufruf, ...). */
        {
            uint32_t p = pos;
            uint64_t wert;
            if (!termarg_auswerten(aml, len, &p, rahmen, &wert)) return 0;
            pos = p;
        }
    }
    return !rahmen->fehler;
}

static int aml_methode_aufrufen_intern(const char* pfad, const uint64_t* args, int arg_anzahl,
                                       uint64_t* ergebnis_out, int tiefe, uint32_t* schritte,
                                       int* ist_paket_out, uint64_t* paket_out, int paket_kap, int* paket_anzahl_out) {
    const uint8_t* aml; uint32_t start, laenge; uint8_t argc;
    if (!aml_methode_suchen(pfad, &aml, &start, &laenge, &argc)) return 0;

    struct aml_rahmen rahmen;
    memset(&rahmen, 0, sizeof(rahmen));
    rahmen.tiefe = tiefe;
    rahmen.schritte = *schritte;

    int n = (arg_anzahl < argc) ? arg_anzahl : argc;
    for (int i = 0; i < n; i++) rahmen.arg[i] = args[i];

    /* Eigener Scope der Methode = ihr Pfad ohne den letzten Abschnitt
     * (z.B. "\_SB.LID0" fuer die Methode "\_SB.LID0._LID"). */
    {
        size_t n2 = strlen(pfad);
        if (n2 >= sizeof(rahmen.eigener_scope)) n2 = sizeof(rahmen.eigener_scope) - 1;
        memcpy(rahmen.eigener_scope, pfad, n2);
        rahmen.eigener_scope[n2] = 0;
        char* letzter_punkt = NULL;
        for (char* s = rahmen.eigener_scope; *s; s++) if (*s == '.') letzter_punkt = s;
        if (letzter_punkt) *letzter_punkt = 0; else rahmen.eigener_scope[0] = 0;
    }

    int ok = termlist_ausfuehren(aml, start + laenge, start, start + laenge, &rahmen);
    *schritte = rahmen.schritte;
    if (!ok) return 0;

    *ergebnis_out = rahmen.rueckgabe_gesetzt ? rahmen.rueckgabe_wert : 0;
    if (ist_paket_out) *ist_paket_out = rahmen.rueckgabe_ist_paket;
    if (rahmen.rueckgabe_ist_paket && paket_out) {
        int m = rahmen.rueckgabe_paket_anzahl;
        if (m > paket_kap) m = paket_kap;
        for (int i = 0; i < m; i++) paket_out[i] = rahmen.rueckgabe_paket[i];
        if (paket_anzahl_out) *paket_anzahl_out = m;
    }
    return 1;
}

int aml_methode_aufrufen(const char* pfad, const uint64_t* args, int arg_anzahl,
                         uint64_t* ergebnis_out) {
    uint32_t schritte = 0;
    return aml_methode_aufrufen_intern(pfad, args, arg_anzahl, ergebnis_out, 0, &schritte,
                                       NULL, NULL, 0, NULL);
}

int aml_methode_aufrufen_mehrfach(const char* pfad, const uint64_t* args, int arg_anzahl,
                                  uint64_t* werte_out, int max_werte, int* anzahl_out) {
    uint32_t schritte = 0;
    uint64_t einzelwert;
    int ist_paket = 0;
    *anzahl_out = 0;
    if (!aml_methode_aufrufen_intern(pfad, args, arg_anzahl, &einzelwert, 0, &schritte,
                                     &ist_paket, werte_out, max_werte, anzahl_out)) {
        return 0;
    }
    return ist_paket;
}
