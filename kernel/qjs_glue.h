/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef QJS_GLUE_H
#define QJS_GLUE_H
#include <stddef.h>

/* Anbindung von QuickJS an den Kernel (siehe qjs_glue.c) */
void   qg_init(void);                                   /* x87 fuer jsnum einstellen */
int    qg_aufruf(void (*fn)(void*), void* arg);         /* fn auf dem grossen Stack ausfuehren; 0 = abort() hat zugeschlagen */
void   qg_alles_freigeben(void);                        /* ALLE malloc-Bloecke der Engine zurueckgeben */
size_t qg_belegt(void);
int    qg_aufruf_arena(int arena, void (*fn)(void*), void* arg);   /* Arena 0 = Seite, 1 = Service Worker */
int    qg_arena_aktuell(void);
void   qg_arena_freigeben(int arena);
size_t qg_arena_belegt(int arena);
void   qg_arena_grenze_setzen(int arena, size_t n);
void   qg_grenze_setzen(size_t n);                      /* Speicherlimit (0 = keines) */
void   qg_stack_freigeben(void);
void*  qg_stack_unten(void);
size_t qg_stack_groesse(void);
int    qg_war_abbruch(void);

#endif
