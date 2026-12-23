/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef JSNUM_H
#define JSNUM_H

/*
 * 64-Bit-Gleitkomma fuer die JavaScript-Engine. Der Kernel wird ohne SSE gebaut; diese Datei rechnet deshalb mit dem
 * x87-Rechenwerk (long double, Praezision auf 53 Bit gestellt) und reicht Werte nur als Bitmuster (u64) nach aussen.
 * Zahl <-> Text (kuerzeste Darstellung, exaktes Parsen) laufen ueber eine kleine Ganzzahl-Arithmetik und nutzen die FPU nicht.
 * Der Kernel selbst benutzt x87 sonst nirgends; jsnum_init() stellt das Rechenwerk beim Start einer Seite frisch ein.
 */

typedef unsigned long long jn_t;       /* IEEE-754-Binary64-Bitmuster */

void jn_init(void);

jn_t jn_von_i64(long long n);
int  jn_ist_nan(jn_t a);
int  jn_ist_inf(jn_t a);               /* +-Unendlich */
int  jn_ist_negativ(jn_t a);           /* Vorzeichenbit (auch -0) */
/* ganzzahliger Wert im sicheren Bereich (|x| <= 2^53)? dann 1 und *out. -0 zaehlt NICHT (bleibt Gleitkomma). */
int  jn_als_ganzzahl(jn_t a, long long* out);

jn_t jn_add(jn_t a, jn_t b);
jn_t jn_sub(jn_t a, jn_t b);
jn_t jn_mul(jn_t a, jn_t b);
jn_t jn_div(jn_t a, jn_t b);
jn_t jn_mod(jn_t a, jn_t b);           /* wie JS "%" (fmod) */
jn_t jn_neg(jn_t a);
int  jn_lt(jn_t a, jn_t b);            /* false bei NaN */
int  jn_le(jn_t a, jn_t b);
int  jn_gleich(jn_t a, jn_t b);        /* == (0 == -0, NaN != NaN) */

int       jn_zu_int32(jn_t a);         /* ToInt32 */
long long jn_zu_int64(jn_t a);         /* abschneiden, sattigend */

jn_t jn_floor(jn_t a);
jn_t jn_ceil(jn_t a);
jn_t jn_trunc(jn_t a);
jn_t jn_runden(jn_t a);                /* Math.round */
jn_t jn_sqrt(jn_t a);
jn_t jn_sin(jn_t a);
jn_t jn_cos(jn_t a);
jn_t jn_tan(jn_t a);
jn_t jn_atan(jn_t a);
jn_t jn_atan2(jn_t y, jn_t x);
jn_t jn_asin(jn_t a);
jn_t jn_acos(jn_t a);
jn_t jn_exp(jn_t a);
jn_t jn_expm1(jn_t a);
jn_t jn_log(jn_t a);
jn_t jn_log2(jn_t a);
jn_t jn_log10(jn_t a);
jn_t jn_log1p(jn_t a);
jn_t jn_pow(jn_t a, jn_t b);           /* wie JS "**" */
jn_t jn_sinh(jn_t a);
jn_t jn_cosh(jn_t a);
jn_t jn_tanh(jn_t a);
jn_t jn_cbrt(jn_t a);
jn_t jn_hypot(jn_t a, jn_t b);

/* Dezimaltext lesen: "12", "-1.5e3", ".5", "Infinity" (Vorzeichen erlaubt). *benutzt = gelesene Zeichen (0 = nichts Passendes). */
jn_t jn_lesen(const char* s, int* benutzt);
/* Zahl als Text wie JavaScript (Number.prototype.toString). Rueckgabe = Laenge. */
int  jn_text(jn_t a, char* out, int max);
int  jn_text_fest(jn_t a, int stellen, char* out, int max);        /* toFixed */
int  jn_text_praezision(jn_t a, int stellen, char* out, int max);  /* toPrecision */
int  jn_text_exponent(jn_t a, int stellen, char* out, int max);    /* toExponential; stellen < 0 = so viele wie noetig */
int  jn_text_basis(jn_t a, int basis, char* out, int max);         /* toString(basis), basis 2..36, 2..36 */

#endif
