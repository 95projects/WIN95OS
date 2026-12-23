/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef JS_H
#define JS_H

/*
 * Minimale JavaScript-Engine (Browser). Ein Baum-Interpreter, kein Compiler, kein Teil von ECMAScript im Ganzen.
 *
 * Was sie kann: var/let/const (alle wie var), Funktionen, Closures, Pfeilfunktionen, Objekte, Arrays, Strings,
 * Vorlagen-Strings (`..${x}..`), if/for/for-in/while/do/switch/try/catch/finally/throw, new, typeof, instanceof, in,
 * alle ueblichen Operatoren, ein paar Standardobjekte (Math, String-/Array-Methoden, JSON.stringify, parseInt ...).
 *
 * Bewusste Grenzen (stehen auch in BROWSER_STATUS.md):
 *   - Zahlen sind GANZZAHLEN (64 Bit). Der Kernel rechnet nicht mit Gleitkomma. "/" teilt ganzzahlig, "1.5" wird zu 1.
 *     "Keine Zahl" (NaN) gibt es als eigenen Wert.
 *   - Keine regulaeren Ausdruecke, keine Klassen, kein Destructuring/Spread, keine Promises/async, kein Date ausser Date.now().
 *   - Kein Speicher-Aufraeumer: Alles, was ein Skript anlegt, lebt bis die Seite gewechselt wird. Ein festes Limit
 *     (JS_SPEICHER_MAX) beendet ein Skript, das zu viel anlegt. Ebenso ein Limit fuer Rechenschritte und Rekursionstiefe.
 *   - Fehler brechen nur das betroffene Skript ab; der Text steht in js_letzter_fehler() (Browser: hinter "Details >>").
 */

#include <stddef.h>

typedef struct js_ctx js_ctx;
typedef struct js_obj js_obj;

enum { JT_UNDEF, JT_NULL, JT_BOOL, JT_NUM, JT_NAN, JT_STR, JT_OBJ };
typedef struct { int t; union { long long n; const char* s; js_obj* o; } u; } js_val;
typedef js_val (*js_native_fn)(js_ctx* c, js_val self, int argc, js_val* argv);

enum { JC_OBJ, JC_ARR, JC_FUNC, JC_NATIVE, JC_HOST };

#define JS_SPEICHER_MAX  (12 * 1024 * 1024)
#define JS_SCHRITTE_MAX  3000000
#define JS_STACK_MAX     (26 * 1024)

/* Wirtsobjekte (DOM): Hooks fuer Lesen/Schreiben von Eigenschaften. Rueckgabe 1 = behandelt. */
typedef struct {
    int (*lesen)(js_ctx* c, js_obj* o, const char* name, js_val* out);
    int (*schreiben)(js_ctx* c, js_obj* o, const char* name, js_val v);
    void (*protokoll)(const char* zeile);   /* console.log (darf 0 sein) */
    unsigned long long (*zeit_ms)(void);    /* Uhr in Millisekunden fuer Zeitgeber (darf 0 sein) */
    void (*fehler)(const char* text);       /* Fehler in Zeitgebern (darf 0 sein) */
} js_wirt;

js_ctx* js_neu(const js_wirt* wirt);
void    js_frei(js_ctx* c);

/* Quelltext ausfuehren (globaler Bereich). 1 = ok, 0 = Fehler (js_letzter_fehler). self = Wert fuer "this" (oder undefined). */
int  js_ausfuehren(js_ctx* c, const char* quelltext, js_val self);
/* Funktionswert aufrufen (Ereignis-Handler, Zeitgeber). 1 = ok; *ergebnis darf 0 sein. */
int  js_aufrufen(js_ctx* c, js_val fn, js_val self, int argc, js_val* argv, js_val* ergebnis);
const char* js_letzter_fehler(js_ctx* c);
int  js_fehler_anzahl(js_ctx* c);

/* Werte bauen/lesen */
js_val js_undef(void);
js_val js_null(void);
js_val js_bool(int b);
js_val js_zahl(long long n);
js_val js_str(js_ctx* c, const char* s);       /* kopiert */
js_val js_objval(js_obj* o);
js_obj* js_obj_neu(js_ctx* c, int cls);
js_obj* js_array_neu(js_ctx* c);
void    js_array_push(js_ctx* c, js_obj* a, js_val v);
js_val  js_native(js_ctx* c, js_native_fn f);
js_obj* js_wirt_neu(js_ctx* c, void* wirt, int art);
void*   js_wirt_zeiger(js_val v, int* art);
int     js_obj_art(js_obj* o);                 /* Art eines Wirtsobjekts */
void*   js_obj_host(js_obj* o);
void    js_obj_host_setzen(js_obj* o, void* p);    /* 0 wenn kein Wirtsobjekt */
void    js_setzen(js_ctx* c, js_obj* o, const char* name, js_val v);
js_val  js_holen(js_ctx* c, js_obj* o, const char* name);
void    js_global_setzen(js_ctx* c, const char* name, js_val v);
js_val  js_global_holen(js_ctx* c, const char* name);
const char* js_zu_str(js_ctx* c, js_val v);     /* Umwandlung in Text (im Speicher der Engine) */
long long   js_zu_zahl(js_ctx* c, js_val v, int* ok);
int         js_wahr(js_val v);
int         js_ist_funktion(js_val v);
void*       js_mem(js_ctx* c, size_t n);        /* Speicher aus dem Engine-Bereich */

/* Zeitgeber (setTimeout/setInterval): der Browser fragt regelmaessig ab */
int  js_zeitgeber_faellig(js_ctx* c, unsigned long long jetzt_ms);   /* fuehrt faellige aus, 1 = etwas lief */
int  js_zeitgeber_offen(js_ctx* c);

#endif
