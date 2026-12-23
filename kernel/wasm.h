/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * WebAssembly-Engine (eigene Entwicklung, ohne Bibliothek): Decoder, Validierer, Interpreter.
 *
 * Umfang: Kern 2.0 (MVP, Vorzeichen-Erweiterung, saettigende Float->Int-Umwandlung, Mehrfachwerte, Bulk-Memory,
 * Referenztypen, Tabellen mit mehreren Eintraegen, veraenderliche Globals) und SIMD (v128, ohne "Relaxed SIMD").
 * Nicht enthalten: Threads/Atomics, Memory64, mehrere Speicher, Exceptions, Tail-Calls, GC, Component Model.
 *
 * Die Engine kennt kein JavaScript: Werte sind 64-Bit-Slots (i32/f32 in den unteren 32 Bit, v128 = 2 Slots),
 * Host-Funktionen kommen ueber einen Rueckruf. Die JS-Schnittstelle liegt in qjs_wasm.c.
 * Alle Speicher kommen aus malloc (QuickJS-Heap der Seite; wird beim Seitenwechsel gesammelt freigegeben).
 */
#ifndef WASM_H
#define WASM_H
#include <stdint.h>
#include <stddef.h>

enum { WT_I32 = 0x7F, WT_I64 = 0x7E, WT_F32 = 0x7D, WT_F64 = 0x7C, WT_V128 = 0x7B, WT_FUNCREF = 0x70, WT_EXTERNREF = 0x6F };
enum { WK_FUNC = 0, WK_TABLE = 1, WK_MEM = 2, WK_GLOBAL = 3 };

#define WASM_SEITE 65536u
#define WASM_MAX_SEITEN 16384u          /* 1 GiB; Obergrenze zusaetzlich durch den Heap */

struct wasm_typ { uint32_t np, nr; uint8_t* par; uint8_t* res; };

struct wasm_ausdr {                      /* konstanter Ausdruck */
    uint8_t art;                         /* 0 i32, 1 i64, 2 f32, 3 f64, 4 global.get, 5 ref.null, 6 ref.func, 7 v128 */
    uint8_t typ;                         /* Ergebnistyp */
    uint64_t v, v2;
};

struct wasm_import { char* mod; char* name; uint8_t art; uint32_t typ_idx; uint8_t etyp; uint8_t gtyp, gmut; uint32_t min, max; uint8_t hat_max, geteilt; };
struct wasm_export { char* name; uint8_t art; uint32_t idx; };
struct wasm_tabtyp { uint8_t etyp; uint32_t min, max; uint8_t hat_max; };
struct wasm_globtyp { uint8_t typ, mut; struct wasm_ausdr init; };
struct wasm_elem { uint8_t modus; uint8_t etyp; uint32_t tab; struct wasm_ausdr off; uint32_t n; struct wasm_ausdr* it; };   /* modus 0 aktiv, 1 passiv, 2 deklarativ */
struct wasm_data { uint8_t modus; uint32_t mem; struct wasm_ausdr off; uint32_t n; uint8_t* b; };
struct wasm_funk {                       /* uebersetzter Funktionskoerper */
    uint32_t typ; uint32_t nslots_lok;   /* Slots der Lokalen (Parameter eingeschlossen) */
    uint32_t* code; uint32_t ncode; uint32_t maxstack; uint32_t nlok_decl; uint32_t pslots, rslots;
    const uint8_t* roh; uint32_t roh_n;  /* Rohbytes im Modul-Puffer (Validierung noch offen), sonst 0 */
};
struct wasm_custom { char* name; const uint8_t* b; uint32_t n; };

struct wasm_modul {
    uint8_t* bytes; uint32_t nbytes;
    uint32_t ntyp; struct wasm_typ* typ;
    uint32_t nimp; struct wasm_import* imp;
    uint32_t nfunk_imp, ntab_imp, nmem_imp, nglob_imp;
    uint32_t nfunk;                      /* alle Funktionen inkl. importierte */
    uint32_t* funk_typ;                  /* Typ je Funktionsindex */
    uint32_t ntab; struct wasm_tabtyp* tab;      /* inkl. importierte */
    uint32_t nmem; uint32_t mem_min, mem_max; uint8_t mem_hat_max, mem_geteilt;
    uint32_t nglob; struct wasm_globtyp* glob;   /* inkl. importierte */
    uint32_t nexp; struct wasm_export* exp;
    int32_t start;
    uint32_t nelem; struct wasm_elem* elem;
    uint32_t ndata; struct wasm_data* data;
    int64_t ndata_zaehl;                 /* Wert des Datenzaehler-Abschnitts, -1 = fehlt */
    uint32_t ncode; struct wasm_funk* code;      /* nur eigene Funktionen */
    uint32_t ncustom; struct wasm_custom* custom;
    uint8_t* deklariert;                 /* je Funktionsindex: darf mit ref.func benannt werden */
};

struct wasm_funktion;
struct wasm_inst;
typedef int (*wasm_host_fn)(void* nutzer, const uint64_t* arg, uint64_t* res, char* fehler, int fmax);   /* 0 = ok, sonst Falle */

struct wasm_funktion {                   /* Funktionsinstanz */
    struct wasm_inst* inst;              /* 0 bei Host-Funktionen */
    uint32_t idx;                        /* Index in inst->m->code (eigene Nummer) */
    const struct wasm_typ* typ;
    wasm_host_fn host; void* nutzer;
    uint32_t jsid;                       /* frei fuer die Anbindung */
    struct wasm_typ eigener_typ;         /* nur Host-Funktionen */
};
struct wasm_speicher { uint8_t* daten; uint32_t seiten, max; uint8_t hat_max, geteilt; void* js; uint32_t version; };
struct wasm_tabelle { uint8_t etyp; uint32_t n, min, max; uint8_t hat_max; uint64_t* el; uint32_t js; };
struct wasm_global { uint8_t typ, mut; uint64_t v[2]; uint32_t js; };

struct wasm_inst {
    struct wasm_modul* m;
    struct wasm_funktion** funk;         /* Funktionsindexraum */
    struct wasm_funktion* eigene;        /* Instanzen der eigenen Funktionen */
    struct wasm_tabelle** tab;
    struct wasm_speicher* mem;           /* Speicher 0 oder 0 */
    struct wasm_global** glob;
    uint8_t* elem_weg; uint8_t* data_weg;  /* fallengelassene Segmente */
    uint32_t id;
};

/* Laden: Decoder + Validierer. Bei Fehler 0 und Text in fehler. */
struct wasm_modul* wasm_laden(const uint8_t* b, uint32_t n, char* fehler, int fmax);
int wasm_pruefen(const uint8_t* b, uint32_t n);                 /* WebAssembly.validate */

/* Verknuepfung: je Import ein Eintrag (nach Art). */
union wasm_binding { struct wasm_funktion* f; struct wasm_tabelle* t; struct wasm_speicher* m; struct wasm_global* g; };
struct wasm_inst* wasm_instanziieren(struct wasm_modul* m, union wasm_binding* imp, char* fehler, int fmax, int* ist_link_fehler);

/* Aufruf: arg/res sind Slots (v128 nicht am Rand zulaessig). Rueckgabe 0 = ok, sonst Falle mit Text. */
int wasm_aufruf(struct wasm_funktion* f, const uint64_t* arg, uint64_t* res, char* fehler, int fmax);

/* Hilfen */
struct wasm_funktion* wasm_host_neu(const struct wasm_typ* t, wasm_host_fn fn, void* nutzer);
struct wasm_speicher* wasm_speicher_neu(uint32_t min, uint32_t max, int hat_max, int geteilt);
int wasm_speicher_wachsen(struct wasm_speicher* m, uint32_t delta);   /* alte Seitenzahl, -1 = Fehler */
struct wasm_tabelle* wasm_tabelle_neu(uint8_t etyp, uint32_t min, uint32_t max, int hat_max);
int wasm_tabelle_wachsen(struct wasm_tabelle* t, uint32_t delta, uint64_t init);
struct wasm_global* wasm_global_neu(uint8_t typ, int mut);
int wasm_typ_gleich(const struct wasm_typ* a, const struct wasm_typ* b);
const char* wasm_typ_name(uint8_t t);

/* Haelt die Engine bei langen Laeufen an: wird alle paar zehntausend Spruenge gerufen, 1 = abbrechen. */
extern void (*wasm_speicher_hook)(struct wasm_speicher* m);   /* nach jedem Wachsen: Puffer der JS-Seite loesen */
uint64_t wasm_elem_wert(struct wasm_inst* in, uint32_t ei, uint32_t i);
void wasm_laufzeit_frei(void);                                  /* Wertestapel freigeben */
extern int (*wasm_abbruch)(void* nutzer);
extern void* wasm_abbruch_nutzer;
extern uint32_t wasm_aufruf_tiefe_max;

#endif
