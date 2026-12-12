# Produktivitaets-Welle 1

Neu in C:\Programme: PLOTTER.ELF (Funktionsplotter), TABELLE.ELF (Tabellenkalkulation),
WISSRECHNER.ELF (wissenschaftlicher Rechner).

## Fundament
- FPU/SSE pro Task: task.c sichert beim Kontextwechsel (fxsave/fxrstor, 512 Byte je Task in
  struct task), neue Tasks starten mit sauberem FPU-Zustand (fninit + MXCSR), und
  fpu_kern_init() schaltet CR0.MP/EM/TS und CR4.OSFXSR/OSXMMEXCPT auf JEDEM Kern frei
  (BSP in kmain, APs in ap_long_mode_entry). Der Kernel selbst bleibt -mno-sse.
  Geprueft: 4 gleichzeitige Rechen-Programme mit yield/sleep dazwischen -> alle Ergebnisse
  bitgleich zur ununterbrochenen Rechnung.
- Ring-3-Einsprung: rsp = Stacktop - 8 (ABI: beim Funktionseintritt rsp = 8 mod 16), sonst
  fehlausgerichtete SSE-Zugriffe auf dem Stack.
- Programme werden jetzt mit -msse2 -mfpmath=sse -fno-math-errno gebaut.
- userlib/w95math.h: sin/cos/tan/asin/acos/atan/atan2/sinh/cosh/tanh/exp/ln/log10/log2/pow/
  floor/ceil/fmod, w_dtoa (Zahl->Text), w_strtod. Keine libm; gegen glibc geprueft,
  max. Abweichung ~5e-15.
- userlib/ausdruck.h: Formel-Auswerter (Operatoren, Vergleiche, ~35 Funktionen, Zellbezuege,
  Bereiche, deutsche und englische Namen). Komma/Semikolon trennen Argumente, Dezimalpunkt.

## Tabellenkalkulation
26 Spalten (A-Z) x 200 Zeilen, Formeln mit =, summe/mittel/min/max/anzahl/produkt ueber Bereiche,
wenn(), Zirkelbezug- und Division-durch-0-Erkennung, CSV (Trennzeichen ';', Formeln bleiben
erhalten) ueber Pfadeingabe (Standard C:\TABELLE.CSV). Text zaehlt in Formeln wie leer.
Grenzen: keine Formatierung (Dezimalstellen automatisch), kein Kopieren/Einfuegen von
Zellbereichen, keine Diagramme, CSV max. 128 KB, Zelle max. 63 Zeichen.

## Plotter
4 Funktionen gleichzeitig, Gitter mit 1/2/5-Teilung und Beschriftung, Verschieben (Pfeile/Maus
ziehen), Zoom (+/-), Koordinatenanzeige unter der Maus, Asymptoten werden nicht verbunden.
Grenzen: nur y=f(x) (keine Parameter-/Polarkurven), gleicher Massstab fuer x und y.

## Wissenschaftlicher Rechner
Eingabezeile + Verlauf (32 Eintraege), 'ans' = letztes Ergebnis, Pfeil hoch/runter blaettert.
Winkel im Bogenmass.
