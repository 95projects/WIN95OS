/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef PAR_H
#define PAR_H
/*
 * parallel_fuer: Zeilen-/Spaltenbereiche auf Zusatzkerne verteilen (reine Pixelarbeit).
 *
 * Regeln fuer die Funktion fn(ctx, von, bis) (Bereich [von, bis) einer Zaehlung 0..n):
 *   - schreibt nur Ziele, die zum eigenen Bereich gehoeren; liest nichts, was andere Bereiche schreiben
 *   - ruft NICHTS auf, was die Kernel-Sperre nimmt: kein kmalloc/kfree, keine Ausgabe, kein VFS, kein Fenstersystem
 *   - keine Zeiger auf Stapelspeicher des Aufrufers, die nach dem Rueckkehr noch gebraucht werden (der Aufrufer wartet aber bis alles fertig ist)
 * Der Aufrufer arbeitet selbst mit. Ohne Zusatzkerne, bei zu wenig Arbeit, bei belegtem Gestaenge oder nach einer Zeituebertretung
 * (ein Zusatzkern antwortet nicht) laeuft alles seriell im Aufrufer; nach einer Zeituebertretung bleibt Parallelarbeit abgeschaltet.
 */
typedef void (*par_fn)(void* ctx, int von, int bis);

/* n = Zahl der Einheiten (z.B. Zeilen), chunk = Einheiten je Zuteilung, arbeit = grobe Gesamtzahl Pixeloperationen (Schwelle fuer sich lohnt) */
void par_fuer(int n, int chunk, long arbeit, par_fn fn, void* ctx);
void par_abschalten(int aus);
int  par_bereit(void);              /* Helfer laufen schon (startet nichts) -- fuer Aufrufer, die selbst keine Tasks anlegen duerfen */       /* 1 = immer seriell (Notschalter) */
int  par_kerne(void);               /* Zahl Kerne, die mitrechnen koennen (inkl. Aufrufer); 1 = seriell. Startet die Helfer beim ersten Aufruf. */
#endif
